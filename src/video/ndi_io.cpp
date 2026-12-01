#include "video/ndi_io.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#if PALANTIR_HAS_NDI
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <Processing.NDI.Lib.h>
#endif

namespace palantir::video {

#if PALANTIR_HAS_NDI
namespace {

struct Runtime {
  const NDIlib_v6* lib = nullptr;
  std::string error;
  NDIlib_find_instance_t finder = nullptr;
};

// Loads the installed NDI runtime once: NDI_RUNTIME_DIR_V6 first, then next to the executable.
Runtime& runtime() {
  static Runtime rt;
  static std::once_flag once;
  std::call_once(once, [] {
    HMODULE dll = nullptr;
    char dir[MAX_PATH] = {};
    if (GetEnvironmentVariableA(NDILIB_REDIST_FOLDER, dir, MAX_PATH) > 0) {
      const std::string path = std::string(dir) + "\\" + NDILIB_LIBRARY_NAME;
      dll = LoadLibraryA(path.c_str());
    }
    if (!dll) dll = LoadLibraryA(NDILIB_LIBRARY_NAME);
    if (!dll) {
      rt.error = "NDI runtime not found: install NDI Tools or the NDI Runtime (" NDILIB_REDIST_URL ")";
      return;
    }
    using LoadFn = const NDIlib_v6* (*)(void);
    auto load = reinterpret_cast<LoadFn>(reinterpret_cast<void*>(GetProcAddress(dll, "NDIlib_v6_load")));
    const NDIlib_v6* lib = load ? load() : nullptr;
    if (!lib) { rt.error = "the installed NDI runtime is too old (NDI 6 needed)"; return; }
    if (!lib->initialize()) { rt.error = "NDI could not start (unsupported CPU?)"; return; }
    rt.lib = lib;
  });
  return rt;
}

void flipRows(std::vector<unsigned char>& rgba, int w, int h) {
  const size_t row = static_cast<size_t>(w) * 4;
  for (int y = 0; y < h / 2; ++y)
    std::swap_ranges(rgba.begin() + static_cast<std::ptrdiff_t>(y * row), rgba.begin() + static_cast<std::ptrdiff_t>((y + 1) * row),
                     rgba.begin() + static_cast<std::ptrdiff_t>((h - 1 - y) * row));
}

}  // namespace

bool ndiAvailable(std::string* why) {
  Runtime& rt = runtime();
  if (why) *why = rt.error;
  return rt.lib != nullptr;
}

std::vector<std::string> ndiSources() {
  std::vector<std::string> out;
  Runtime& rt = runtime();
  if (!rt.lib) return out;
  if (!rt.finder) {
    NDIlib_find_create_t settings;
    settings.show_local_sources = true;  // include this machine's own senders
    rt.finder = rt.lib->find_create_v2(&settings);
    if (!rt.finder) return out;
  }
  uint32_t n = 0;
  const NDIlib_source_t* sources = rt.lib->find_get_current_sources(rt.finder, &n);
  for (uint32_t i = 0; i < n; ++i)
    if (sources[i].p_ndi_name) out.emplace_back(sources[i].p_ndi_name);
  return out;
}

// ---- sender ----------------------------------------------------------------------

struct NdiSender::Impl {
  NDIlib_send_instance_t send = nullptr;
  std::string name;
  std::vector<unsigned char> pixels;
};

NdiSender::NdiSender() : impl_(std::make_unique<Impl>()) {}
NdiSender::~NdiSender() { release(); }

void NdiSender::release() {
  if (impl_->send) runtime().lib->send_destroy(impl_->send);
  impl_->send = nullptr;
  impl_->name.clear();
}

bool NdiSender::active() const { return impl_->send != nullptr; }

int NdiSender::connections() const {
  return impl_->send ? runtime().lib->send_get_no_connections(impl_->send, 0) : 0;
}

bool NdiSender::sendRGBA(const std::string& name, const unsigned char* rgba, int w, int h, double fps) {
  Runtime& rt = runtime();
  if (!rt.lib || w <= 0 || h <= 0) return false;
  if (impl_->send && impl_->name != name) release();
  if (!impl_->send) {
    NDIlib_send_create_t settings;
    settings.p_ndi_name = name.c_str();
    settings.clock_video = false;  // the render loop sets the pace
    settings.clock_audio = false;
    impl_->send = rt.lib->send_create(&settings);
    if (!impl_->send) return false;
    impl_->name = name;
  }
  NDIlib_video_frame_v2_t frame;
  frame.xres = w;
  frame.yres = h;
  frame.FourCC = NDIlib_FourCC_video_type_RGBA;
  frame.frame_rate_N = static_cast<int>(fps * 1000 + 0.5);
  frame.frame_rate_D = 1000;
  frame.picture_aspect_ratio = static_cast<float>(w) / static_cast<float>(h);
  frame.frame_format_type = NDIlib_frame_format_type_progressive;
  frame.p_data = const_cast<uint8_t*>(rgba);
  frame.line_stride_in_bytes = w * 4;
  rt.lib->send_send_video_v2(impl_->send, &frame);  // synchronous: the pixels may change after this
  return true;
}

bool NdiSender::send(const std::string& name, GLuint tex, int w, int h, double fps) {
  if (!runtime().lib || !tex) return false;
  impl_->pixels.resize(static_cast<size_t>(w) * h * 4);
  GLuint fbo = 0;
  gl::glGenFramebuffers(1, &fbo);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  gl::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
  gl::glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, impl_->pixels.data());
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  gl::glDeleteFramebuffers(1, &fbo);
  flipRows(impl_->pixels, w, h);  // NDI wants the top row first
  return sendRGBA(name, impl_->pixels.data(), w, h, fps);
}

// ---- receiver --------------------------------------------------------------------

struct NdiReceiver::Impl {
  NDIlib_recv_instance_t recv = nullptr;
  std::string source;
  std::vector<unsigned char> pixels;
  GLuint tex = 0;
  int w = 0, h = 0;
  bool hasFrame = false;
};

NdiReceiver::NdiReceiver() : impl_(std::make_unique<Impl>()) {}
NdiReceiver::~NdiReceiver() {
  if (impl_->recv) runtime().lib->recv_destroy(impl_->recv);
  if (impl_->tex) gl::glDeleteTextures(1, &impl_->tex);
}

bool NdiReceiver::receiveRGBA(const std::string& source, std::vector<unsigned char>& rgba, int& w, int& h) {
  Runtime& rt = runtime();
  if (!rt.lib) return false;
  if (!impl_->recv || impl_->source != source) {
    if (impl_->recv) rt.lib->recv_destroy(impl_->recv);
    NDIlib_recv_create_v3_t settings;
    settings.source_to_connect_to.p_ndi_name = source.c_str();
    // BGRA, swizzled below: the runtime's RGBX_RGBA conversion returned bytes as B,A,R,G
    // here (NDI 6 Tools runtime with the 6.3 SDK), while BGRX_BGRA is right.
    settings.color_format = NDIlib_recv_color_format_BGRX_BGRA;
    settings.bandwidth = NDIlib_recv_bandwidth_highest;
    settings.allow_video_fields = false;
    settings.p_ndi_recv_name = "Palantir";
    impl_->recv = rt.lib->recv_create_v3(&settings);
    impl_->source = source;
    if (!impl_->recv) return false;
  }
  // Drain what has arrived and keep only the newest frame.
  bool got = false;
  for (;;) {
    NDIlib_video_frame_v2_t frame;
    const NDIlib_frame_type_e type = rt.lib->recv_capture_v3(impl_->recv, &frame, nullptr, nullptr, 0);
    if (type != NDIlib_frame_type_video) {
      if (type == NDIlib_frame_type_none || type == NDIlib_frame_type_error) break;
      continue;  // status changes, metadata: keep looking
    }
    const bool bgra = frame.FourCC == NDIlib_FourCC_video_type_BGRA || frame.FourCC == NDIlib_FourCC_video_type_BGRX;
    const bool rgbaIn = frame.FourCC == NDIlib_FourCC_video_type_RGBA || frame.FourCC == NDIlib_FourCC_video_type_RGBX;
    if (frame.p_data && (bgra || rgbaIn)) {
      w = frame.xres;
      h = frame.yres;
      const size_t row = static_cast<size_t>(w) * 4;
      rgba.resize(row * h);
      for (int y = 0; y < h; ++y) std::memcpy(&rgba[y * row], frame.p_data + static_cast<size_t>(y) * frame.line_stride_in_bytes, row);
      const bool opaque = frame.FourCC == NDIlib_FourCC_video_type_BGRX || frame.FourCC == NDIlib_FourCC_video_type_RGBX;
      for (size_t i = 0; i < rgba.size(); i += 4) {
        if (bgra) std::swap(rgba[i], rgba[i + 2]);
        if (opaque) rgba[i + 3] = 255;
      }
      got = true;
    }
    rt.lib->recv_free_video_v2(impl_->recv, &frame);
  }
  return got;
}

bool NdiReceiver::receive(const std::string& source) {
  int w = 0, h = 0;
  if (receiveRGBA(source, impl_->pixels, w, h)) {
    if (!impl_->tex) gl::glGenTextures(1, &impl_->tex);
    gl::glBindTexture(GL_TEXTURE_2D, impl_->tex);
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (w != impl_->w || h != impl_->h) {
      gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA8), w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, impl_->pixels.data());
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      impl_->w = w;
      impl_->h = h;
    } else {
      gl::glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, impl_->pixels.data());
    }
    impl_->hasFrame = true;
  }
  return impl_->hasFrame;
}

GLuint NdiReceiver::texture() const { return impl_->tex; }
int NdiReceiver::width() const { return impl_->w; }
int NdiReceiver::height() const { return impl_->h; }

#else  // built without the NDI SDK

bool ndiAvailable(std::string* why) {
  if (why) *why = "built without the NDI SDK";
  return false;
}
std::vector<std::string> ndiSources() { return {}; }

struct NdiSender::Impl {};
NdiSender::NdiSender() : impl_(std::make_unique<Impl>()) {}
NdiSender::~NdiSender() = default;
bool NdiSender::sendRGBA(const std::string&, const unsigned char*, int, int, double) { return false; }
bool NdiSender::send(const std::string&, GLuint, int, int, double) { return false; }
int NdiSender::connections() const { return 0; }
void NdiSender::release() {}
bool NdiSender::active() const { return false; }

struct NdiReceiver::Impl {};
NdiReceiver::NdiReceiver() : impl_(std::make_unique<Impl>()) {}
NdiReceiver::~NdiReceiver() = default;
bool NdiReceiver::receiveRGBA(const std::string&, std::vector<unsigned char>&, int&, int&) { return false; }
bool NdiReceiver::receive(const std::string&) { return false; }
GLuint NdiReceiver::texture() const { return 0; }
int NdiReceiver::width() const { return 0; }
int NdiReceiver::height() const { return 0; }

#endif

}  // namespace palantir::video
