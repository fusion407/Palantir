#include "video/ndi_io.h"

#include <algorithm>
#include <chrono>
#include <cmath>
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

// GPU path: the output is flipped by a blit (NDI wants the top row first) and
// read into a ring of pixel buffers without waiting; a buffer is mapped only
// once its fence says the copy is done, a few frames later. Frames then go to
// NDI's async send, which compresses on NDI's own thread. Two CPU buffers
// alternate because an async frame must stay valid until the next send.
struct NdiSender::Impl {
  NDIlib_send_instance_t send = nullptr;
  std::string name;
  std::vector<unsigned char> pixels;  // sync path (sendRGBA)
  // Async GPU path.
  static constexpr int kSlots = 3;
  struct Slot {
    GLuint pbo = 0;
    GLsync fence = nullptr;
  } slots[kSlots];
  int next = 0;  // slot the next readback goes into
  GLuint srcFbo = 0, flipFbo = 0, flipTex = 0;
  int w = 0, h = 0;
  std::vector<unsigned char> out[2];
  int outIndex = 0;
  bool asyncPending = false;  // NDI holds out[outIndex ^ 1]
  double lastCapture = -1;    // steady-clock seconds of the last readback
  bool haveGl = false;

  void releaseGl() {
    if (!haveGl) return;
    for (auto& s : slots) {
      if (s.fence) gl::glDeleteSync(s.fence);
      if (s.pbo) gl::glDeleteBuffers(1, &s.pbo);
      s = Slot{};
    }
    if (srcFbo) gl::glDeleteFramebuffers(1, &srcFbo);
    if (flipFbo) gl::glDeleteFramebuffers(1, &flipFbo);
    if (flipTex) gl::glDeleteTextures(1, &flipTex);
    srcFbo = flipFbo = flipTex = 0;
    w = h = 0;
    next = 0;
    haveGl = false;
  }
};

NdiSender::NdiSender() : impl_(std::make_unique<Impl>()) {}
NdiSender::~NdiSender() {
  // GL objects need the context: release() is called by the app while it is current.
  if (impl_->send) {
    runtime().lib->send_send_video_async_v2(impl_->send, nullptr);  // NDI lets go of our buffer
    runtime().lib->send_destroy(impl_->send);
  }
}

void NdiSender::release() {
  if (impl_->send) {
    runtime().lib->send_send_video_async_v2(impl_->send, nullptr);
    runtime().lib->send_destroy(impl_->send);
  }
  impl_->send = nullptr;
  impl_->asyncPending = false;
  impl_->name.clear();
  impl_->releaseGl();
}

bool NdiSender::active() const { return impl_->send != nullptr; }

bool NdiSender::sendAudio(const float* interleaved, size_t frames, int channels, int sampleRate) {
  Runtime& rt = runtime();
  if (!rt.lib || !impl_->send || frames == 0 || channels <= 0) return false;
  NDIlib_audio_frame_interleaved_32f_t frame;
  frame.sample_rate = sampleRate;
  frame.no_channels = channels;
  frame.no_samples = static_cast<int>(frames);
  frame.timecode = NDIlib_send_timecode_synthesize;
  frame.p_data = const_cast<float*>(interleaved);
  rt.lib->util_send_send_audio_interleaved_32f(impl_->send, &frame);  // copies: the buffer is ours again
  return true;
}

int NdiSender::connections() const {
  return impl_->send ? runtime().lib->send_get_no_connections(impl_->send, 0) : 0;
}

namespace {
NDIlib_video_frame_v2_t makeFrame(const unsigned char* rgba, int w, int h, double fps) {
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
  return frame;
}

double steadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

bool NdiSender::sendRGBA(const std::string& name, const unsigned char* rgba, int w, int h, double fps) {
  Runtime& rt = runtime();
  if (!rt.lib || w <= 0 || h <= 0) return false;
  if (impl_->send && impl_->name != name) release();
  if (!impl_->send) {
    NDIlib_send_create_t settings;
    settings.p_ndi_name = name.c_str();
    settings.clock_video = false;  // the caller sets the pace
    settings.clock_audio = false;
    impl_->send = rt.lib->send_create(&settings);
    if (!impl_->send) return false;
    impl_->name = name;
  }
  const NDIlib_video_frame_v2_t frame = makeFrame(rgba, w, h, fps);
  rt.lib->send_send_video_v2(impl_->send, &frame);  // synchronous: also releases any async frame
  impl_->asyncPending = false;
  return true;
}

bool NdiSender::send(const std::string& name, GLuint tex, int w, int h, double fps) {
  Runtime& rt = runtime();
  if (!rt.lib || !tex || w <= 0 || h <= 0) return false;
  Impl& s = *impl_;
  if (s.send && s.name != name) release();
  if (!s.send) {
    NDIlib_send_create_t settings;
    settings.p_ndi_name = name.c_str();
    settings.clock_video = false;
    settings.clock_audio = false;
    s.send = rt.lib->send_create(&settings);
    if (!s.send) return false;
    s.name = name;
  }
  // Pace: capture at most `fps` frames a second, whatever the render rate.
  const double now = steadySeconds();
  if (s.lastCapture >= 0 && now - s.lastCapture < 1.0 / fps - 0.002) return true;
  s.lastCapture = (s.lastCapture >= 0 && now - s.lastCapture < 2.0 / fps) ? s.lastCapture + 1.0 / fps : now;

  const size_t bytes = static_cast<size_t>(w) * h * 4;
  if (w != s.w || h != s.h) {
    if (s.asyncPending) { rt.lib->send_send_video_async_v2(s.send, nullptr); s.asyncPending = false; }
    s.releaseGl();
    s.haveGl = true;
    s.w = w;
    s.h = h;
    for (auto& slot : s.slots) {
      gl::glGenBuffers(1, &slot.pbo);
      gl::glBindBuffer(GL_PIXEL_PACK_BUFFER, slot.pbo);
      gl::glBufferData(GL_PIXEL_PACK_BUFFER, static_cast<std::ptrdiff_t>(bytes), nullptr, GL_STREAM_READ);
    }
    gl::glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    gl::glGenTextures(1, &s.flipTex);
    gl::glBindTexture(GL_TEXTURE_2D, s.flipTex);
    gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA8), w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    gl::glGenFramebuffers(1, &s.flipFbo);
    gl::glBindFramebuffer(GL_FRAMEBUFFER, s.flipFbo);
    gl::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.flipTex, 0);
    gl::glGenFramebuffers(1, &s.srcFbo);
    for (auto& o : s.out) o.resize(bytes);
  }

  // 1. Collect the newest finished readback (older finished ones are dropped: lower latency).
  int ready = -1;
  for (int k = 0; k < Impl::kSlots; ++k) {  // oldest first: `next` is the oldest slot
    Impl::Slot& slot = s.slots[(s.next + k) % Impl::kSlots];
    if (!slot.fence) continue;
    const GLenum st = gl::glClientWaitSync(slot.fence, 0, 0);
    if (st != GL_ALREADY_SIGNALED && st != GL_CONDITION_SATISFIED) break;  // later ones are not done either
    if (ready >= 0) { gl::glDeleteSync(s.slots[ready].fence); s.slots[ready].fence = nullptr; }
    ready = (s.next + k) % Impl::kSlots;
  }
  // The slot about to be overwritten must be finished first (only when the GPU is far behind).
  Impl::Slot& target = s.slots[s.next];
  if (target.fence && ready != s.next) {
    gl::glClientWaitSync(target.fence, 0, 100'000'000);  // up to 100 ms
    if (ready >= 0) { gl::glDeleteSync(s.slots[ready].fence); s.slots[ready].fence = nullptr; }
    ready = s.next;
  }
  if (ready >= 0) {
    Impl::Slot& slot = s.slots[ready];
    gl::glBindBuffer(GL_PIXEL_PACK_BUFFER, slot.pbo);
    if (const void* p = gl::glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, static_cast<std::ptrdiff_t>(bytes), GL_MAP_READ_BIT)) {
      std::vector<unsigned char>& buf = s.out[s.outIndex];
      std::memcpy(buf.data(), p, bytes);
      gl::glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
      const NDIlib_video_frame_v2_t frame = makeFrame(buf.data(), w, h, fps);
      rt.lib->send_send_video_async_v2(s.send, &frame);  // NDI now holds buf and frees the other one
      s.asyncPending = true;
      s.outIndex ^= 1;
    }
    gl::glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    gl::glDeleteSync(slot.fence);
    slot.fence = nullptr;
  }

  // 2. Flip the output into flipTex with a blit, then start reading it into the next slot.
  gl::glBindFramebuffer(GL_READ_FRAMEBUFFER, s.srcFbo);
  gl::glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  gl::glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.flipFbo);
  gl::glBlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  gl::glBindFramebuffer(GL_READ_FRAMEBUFFER, s.flipFbo);
  gl::glBindBuffer(GL_PIXEL_PACK_BUFFER, target.pbo);
  gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
  gl::glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);  // into the buffer, asynchronously
  gl::glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  target.fence = gl::glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  s.next = (s.next + 1) % Impl::kSlots;
  return true;
}

// ---- receiver --------------------------------------------------------------------

struct NdiReceiver::Impl {
  NDIlib_recv_instance_t recv = nullptr;
  std::string source;
  std::vector<unsigned char> pixels;
  GLuint tex = 0;
  int w = 0, h = 0;
  bool hasFrame = false;
  AudioStats audio;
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
    NDIlib_audio_frame_v3_t sound;
    const NDIlib_frame_type_e type = rt.lib->recv_capture_v3(impl_->recv, &frame, &sound, nullptr, 0);
    if (type == NDIlib_frame_type_audio) {
      AudioStats& a = impl_->audio;
      a.channels = sound.no_channels;
      a.rate = sound.sample_rate;
      a.frames += static_cast<uint64_t>(std::max(sound.no_samples, 0));
      if (sound.FourCC == NDIlib_FourCC_audio_type_FLTP && sound.p_data)
        for (int c = 0; c < std::min(sound.no_channels, 2); ++c) {
          const auto* ch = reinterpret_cast<const float*>(sound.p_data + static_cast<size_t>(c) * sound.channel_stride_in_bytes);
          for (int i = 0; i < sound.no_samples; ++i) a.peak[c] = std::max(a.peak[c], std::abs(ch[i]));
        }
      rt.lib->recv_free_audio_v3(impl_->recv, &sound);
      continue;
    }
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
NdiReceiver::AudioStats NdiReceiver::audioStats() const { return impl_->audio; }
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
bool NdiSender::sendAudio(const float*, size_t, int, int) { return false; }
int NdiSender::connections() const { return 0; }
void NdiSender::release() {}
bool NdiSender::active() const { return false; }

struct NdiReceiver::Impl {};
NdiReceiver::NdiReceiver() : impl_(std::make_unique<Impl>()) {}
NdiReceiver::~NdiReceiver() = default;
bool NdiReceiver::receiveRGBA(const std::string&, std::vector<unsigned char>&, int&, int&) { return false; }
bool NdiReceiver::receive(const std::string&) { return false; }
GLuint NdiReceiver::texture() const { return 0; }
NdiReceiver::AudioStats NdiReceiver::audioStats() const { return {}; }
int NdiReceiver::width() const { return 0; }
int NdiReceiver::height() const { return 0; }

#endif

}  // namespace palantir::video
