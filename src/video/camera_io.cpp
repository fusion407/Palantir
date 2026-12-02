#include "video/camera_io.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#endif

namespace palantir::video {

#ifdef _WIN32
namespace {
using Microsoft::WRL::ComPtr;

std::string utf8(const wchar_t* w) {
  if (!w) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<size_t>(std::max(n - 1, 0)), '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}

// COM + Media Foundation for the calling thread; MFStartup is reference counted.
struct MfThread {
  bool com = false, mf = false;
  MfThread() {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    com = SUCCEEDED(hr);  // RPC_E_CHANGED_MODE: the thread already has COM, which is fine
    mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
  }
  ~MfThread() {
    if (mf) MFShutdown();
    if (com) CoUninitialize();
  }
};

// Runs `fn` for each video capture device's activation object.
template <class Fn>
void forEachDevice(Fn&& fn) {
  ComPtr<IMFAttributes> attr;
  if (FAILED(MFCreateAttributes(&attr, 1))) return;
  attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  IMFActivate** devices = nullptr;
  UINT32 count = 0;
  if (FAILED(MFEnumDeviceSources(attr.Get(), &devices, &count))) return;
  for (UINT32 i = 0; i < count; ++i) {
    wchar_t* name = nullptr;
    UINT32 len = 0;
    std::string friendly;
    if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len))) {
      friendly = utf8(name);
      CoTaskMemFree(name);
    }
    fn(friendly, devices[i]);
    devices[i]->Release();
  }
  CoTaskMemFree(devices);
}

std::vector<std::string> scanDevices() {
  MfThread mf;
  std::vector<std::string> names;
  forEachDevice([&](const std::string& n, IMFActivate*) { if (!n.empty()) names.push_back(n); });
  return names;
}

struct DeviceList {
  std::mutex m;
  std::vector<std::string> names;
  bool scanned = false;
  std::atomic<bool> scanning{false};
};
DeviceList& deviceList() {
  static DeviceList d;
  return d;
}

// ---- one capture thread per device, shared by its receivers ----

// The capture thread owns its Feed (shared_ptr) and is detached: ReadSample blocks
// until the next frame, so closing never waits on a camera that stopped sending.
std::mutex gModesMutex;
std::map<std::string, CameraMode> gModes;

CameraMode wantedMode(const std::string& device) {
  std::lock_guard lk(gModesMutex);
  auto it = gModes.find(device);
  return it == gModes.end() ? CameraMode{} : it->second;
}

struct Feed : std::enable_shared_from_this<Feed> {
  std::string device;
  CameraMode mode = wantedMode(device);  // what this capture was opened with
  std::shared_ptr<Feed> previous;        // a capture of the same device being replaced: it must let go first
  std::atomic<bool> stop{false}, done{false};
  std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
  mutable std::mutex m;
  std::vector<unsigned char> frame;  // newest frame, RGBA, top row first
  int frameW = 0, frameH = 0;
  uint64_t seq = 0;
  CameraStatus status;

  explicit Feed(std::string name) : device(std::move(name)) {}
  void start() {
    std::thread([self = shared_from_this()] {
      self->run();
      self->done = true;
    }).detach();
  }

  void fail(const std::string& e) {
    std::lock_guard lk(m);
    status.open = false;
    status.error = e;
  }

  void run() {
    if (previous) {  // the device can be open only once: wait (up to 3 s) for the old capture to close it
      for (int i = 0; i < 300 && !previous->done; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
      previous.reset();
    }
    MfThread mf;
    ComPtr<IMFMediaSource> source;
    forEachDevice([&](const std::string& n, IMFActivate* a) {
      if (!source && n == device) a->ActivateObject(IID_PPV_ARGS(&source));
    });
    if (!source) { fail("camera not found: " + device); return; }
    ComPtr<IMFAttributes> attr;
    MFCreateAttributes(&attr, 1);
    attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);  // converts YUV / MJPG to RGB32
    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromMediaSource(source.Get(), attr.Get(), &reader))) {
      source->Shutdown();
      fail("could not open the camera (in use by another app?)");
      return;
    }
    constexpr DWORD kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    // Pick the native format: the chosen mode if the device has it, else the largest frame
    // up to 1920x1080, then the highest frame rate.
    ComPtr<IMFMediaType> best, chosen;
    uint64_t bestScore = 0;
    std::vector<CameraMode> modes;
    for (DWORD i = 0;; ++i) {
      ComPtr<IMFMediaType> t;
      if (FAILED(reader->GetNativeMediaType(kStream, i, &t))) break;
      UINT32 w = 0, h = 0, num = 0, den = 1;
      MFGetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, &w, &h);
      MFGetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, &num, &den);
      const double rate = den ? static_cast<double>(num) / den : 0;
      const CameraMode cm{static_cast<int>(w), static_cast<int>(h), std::round(rate * 100) / 100};
      if (std::find(modes.begin(), modes.end(), cm) == modes.end()) modes.push_back(cm);
      if (!mode.automatic() && !chosen && cm.width == mode.width && cm.height == mode.height && std::abs(cm.fps - mode.fps) < 0.05) chosen = t;
      const uint64_t pixels = std::min<uint64_t>(static_cast<uint64_t>(w) * h, 1920ull * 1080);
      const uint64_t fps = den ? std::min<uint64_t>(num / den, 60) : 0;
      const uint64_t score = pixels * 100 + fps + (static_cast<uint64_t>(w) * h <= 1920ull * 1080 ? 1ull << 40 : 0);
      if (score > bestScore) { bestScore = score; best = t; }
    }
    std::sort(modes.begin(), modes.end(), [](const CameraMode& a, const CameraMode& b) {
      return a.width * a.height != b.width * b.height ? a.width * a.height > b.width * b.height : a.fps > b.fps;
    });
    if (chosen) best = chosen;
    if (best) reader->SetCurrentMediaType(kStream, nullptr, best.Get());
    ComPtr<IMFMediaType> out;
    MFCreateMediaType(&out);
    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(kStream, nullptr, out.Get()))) {
      source->Shutdown();
      fail("the camera's formats can't be converted to RGB");
      return;
    }
    ComPtr<IMFMediaType> cur;
    reader->GetCurrentMediaType(kStream, &cur);
    UINT32 w = 0, h = 0;
    MFGetAttributeSize(cur.Get(), MF_MT_FRAME_SIZE, &w, &h);
    INT32 stride = static_cast<INT32>(MFGetAttributeUINT32(cur.Get(), MF_MT_DEFAULT_STRIDE, w * 4));
    {
      std::lock_guard lk(m);
      status.open = true;
      status.error.clear();
      status.width = static_cast<int>(w);
      status.height = static_cast<int>(h);
      status.modes = modes;
    }
    std::vector<unsigned char> rgba(static_cast<size_t>(w) * h * 4);
    auto rateStart = std::chrono::steady_clock::now();
    uint64_t rateFrames = 0;
    while (!stop) {
      DWORD index = 0, flags = 0;
      LONGLONG ts = 0;
      ComPtr<IMFSample> sample;
      const HRESULT hr = reader->ReadSample(kStream, 0, &index, &flags, &ts, &sample);  // blocks until a frame
      if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
        fail("the camera stopped (unplugged?)");
        break;
      }
      if (!sample) continue;
      ComPtr<IMFMediaBuffer> buf;
      if (FAILED(sample->ConvertToContiguousBuffer(&buf))) continue;
      BYTE* data = nullptr;
      DWORD len = 0;
      if (FAILED(buf->Lock(&data, nullptr, &len))) continue;
      const size_t row = static_cast<size_t>(w) * 4;
      const size_t pitch = static_cast<size_t>(std::abs(stride));
      if (len >= pitch * (h - 1) + row) {
        for (UINT32 y = 0; y < h; ++y) {
          // A negative stride means the buffer is bottom-up.
          const BYTE* src = data + (stride >= 0 ? y : (h - 1 - y)) * pitch;
          unsigned char* dst = &rgba[y * row];
          for (UINT32 x = 0; x < w; ++x) {  // BGRX -> RGBA
            dst[x * 4 + 0] = src[x * 4 + 2];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 0];
            dst[x * 4 + 3] = 255;
          }
        }
      }
      buf->Unlock();
      ++rateFrames;
      const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - rateStart).count();
      std::lock_guard lk(m);
      frame = rgba;
      frameW = static_cast<int>(w);
      frameH = static_cast<int>(h);
      ++seq;
      ++status.frames;
      if (el >= 1.0) {
        status.fps = rateFrames / el;
        rateFrames = 0;
        rateStart = std::chrono::steady_clock::now();
      }
    }
    reader.Reset();
    source->Shutdown();
  }
};

// What receivers hold: when the last handle for a device goes, its capture stops.
struct FeedHandle {
  std::shared_ptr<Feed> feed;
  ~FeedHandle() { feed->stop = true; }
};

std::mutex gFeedsMutex;
std::map<std::string, std::weak_ptr<FeedHandle>> gFeeds;

std::shared_ptr<FeedHandle> feedFor(const std::string& device) {
  std::lock_guard lk(gFeedsMutex);
  if (auto h = gFeeds[device].lock()) {
    // A capture that ended with an error (unplugged, busy) is retried after a few seconds.
    const bool failed = h->feed->done && std::chrono::steady_clock::now() - h->feed->started > std::chrono::seconds(3);
    const bool modeChanged = !(h->feed->mode == wantedMode(device));  // reopen in the new mode
    if (!failed && !modeChanged) return h;
    auto fresh = std::make_shared<Feed>(device);
    h->feed->stop = true;
    fresh->previous = h->feed;
    fresh->start();
    h->feed = fresh;
    return h;
  }
  auto h = std::make_shared<FeedHandle>();
  h->feed = std::make_shared<Feed>(device);
  h->feed->start();
  gFeeds[device] = h;
  return h;
}

}  // namespace

std::string describe(const CameraMode& m) {
  if (m.automatic()) return "Automatic";
  char buf[64];
  std::snprintf(buf, sizeof buf, "%dx%d @ %g", m.width, m.height, m.fps);
  return buf;
}

void setCameraMode(const std::string& device, const CameraMode& mode) {
  std::lock_guard lk(gModesMutex);
  if (mode.automatic()) gModes.erase(device);
  else gModes[device] = mode;
}

CameraMode cameraMode(const std::string& device) { return wantedMode(device); }

std::vector<std::pair<std::string, CameraMode>> cameraModes() {
  std::lock_guard lk(gModesMutex);
  return {gModes.begin(), gModes.end()};
}

CameraStatus cameraStatus(const std::string& device) {
  std::lock_guard lk(gFeedsMutex);
  auto it = gFeeds.find(device);
  if (it == gFeeds.end()) return {};
  auto h = it->second.lock();
  if (!h) return {};
  std::lock_guard lk2(h->feed->m);
  return h->feed->status;
}

std::vector<std::string> cameraDevices() {
  DeviceList& d = deviceList();
  {
    std::lock_guard lk(d.m);
    if (d.scanned) return d.names;
  }
  auto names = scanDevices();
  std::lock_guard lk(d.m);
  d.names = names;
  d.scanned = true;
  return names;
}

void refreshCameraDevices() {
  DeviceList& d = deviceList();
  if (d.scanning.exchange(true)) return;
  std::thread([&d] {
    auto names = scanDevices();
    {
      std::lock_guard lk(d.m);
      d.names = std::move(names);
      d.scanned = true;
    }
    d.scanning = false;
  }).detach();
}

struct CameraReceiver::Impl {
  std::shared_ptr<FeedHandle> handle;
  std::string device;
  std::chrono::steady_clock::time_point lastCheck{};
  uint64_t seq = 0;
  Feed* seen = nullptr;  // feed the seq counter belongs to
  std::vector<unsigned char> pixels;
  GLuint tex = 0;
  int w = 0, h = 0;
  bool hasFrame = false;
};

CameraReceiver::CameraReceiver() : impl_(std::make_unique<Impl>()) {}
CameraReceiver::~CameraReceiver() {
  if (impl_->tex) gl::glDeleteTextures(1, &impl_->tex);
}

bool CameraReceiver::receiveRGBA(const std::string& device, std::vector<unsigned char>& rgba, int& w, int& h) {
  const auto now = std::chrono::steady_clock::now();
  // (Re)acquire the device; a failed capture is retried through feedFor() every few seconds.
  if (!impl_->handle || impl_->device != device ||
      (impl_->handle->feed->done && now - impl_->lastCheck > std::chrono::seconds(3)) ||
      !(impl_->handle->feed->mode == wantedMode(device))) {  // another mode was chosen
    impl_->handle = feedFor(device);
    impl_->device = device;
    impl_->lastCheck = now;
  }
  Feed& f = *impl_->handle->feed;
  if (&f != impl_->seen) { impl_->seen = &f; impl_->seq = 0; }
  std::lock_guard lk(f.m);
  if (f.seq == impl_->seq || f.frame.empty()) return false;
  impl_->seq = f.seq;
  rgba = f.frame;
  w = f.frameW;
  h = f.frameH;
  return true;
}

CameraStatus CameraReceiver::status() const {
  if (!impl_->handle) return {};
  std::lock_guard lk(impl_->handle->feed->m);
  return impl_->handle->feed->status;
}

#else  // not Windows

std::string describe(const CameraMode& m) { return m.automatic() ? "Automatic" : std::to_string(m.width) + "x" + std::to_string(m.height); }
void setCameraMode(const std::string&, const CameraMode&) {}
CameraMode cameraMode(const std::string&) { return {}; }
std::vector<std::pair<std::string, CameraMode>> cameraModes() { return {}; }
CameraStatus cameraStatus(const std::string&) { return {}; }
std::vector<std::string> cameraDevices() { return {}; }
void refreshCameraDevices() {}
struct CameraReceiver::Impl {
  std::vector<unsigned char> pixels;
  GLuint tex = 0;
  int w = 0, h = 0;
  bool hasFrame = false;
};
CameraReceiver::CameraReceiver() : impl_(std::make_unique<Impl>()) {}
CameraReceiver::~CameraReceiver() = default;
bool CameraReceiver::receiveRGBA(const std::string&, std::vector<unsigned char>&, int&, int&) { return false; }
CameraStatus CameraReceiver::status() const { return {}; }

#endif

bool CameraReceiver::receive(const std::string& device) {
  int w = 0, h = 0;
  if (receiveRGBA(device, impl_->pixels, w, h)) {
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

GLuint CameraReceiver::texture() const { return impl_->tex; }
int CameraReceiver::width() const { return impl_->w; }
int CameraReceiver::height() const { return impl_->h; }

}  // namespace palantir::video
