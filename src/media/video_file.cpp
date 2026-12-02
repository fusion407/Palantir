#include "media/video_file.h"

#include "media/mov.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
#endif

namespace palantir::media {

bool isVideoFileExtension(const std::filesystem::path& p) {
  std::string e = p.extension().string();
  std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (const char* x : {".mp4", ".m4v", ".mov", ".mkv", ".avi", ".wmv", ".webm", ".mpg", ".mpeg", ".ts", ".m2ts"})
    if (e == x) return true;
  return false;
}

#ifdef _WIN32
namespace {

// COM + Media Foundation for the calling thread; MFStartup is reference counted.
struct MfThread {
  bool com = false, mf = false;
  MfThread() {
    com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));  // RPC_E_CHANGED_MODE is fine
    mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
  }
  ~MfThread() {
    if (mf) MFShutdown();
    if (com) CoUninitialize();
  }
};

constexpr DWORD kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

struct Reader {
  ComPtr<IMFSourceReader> reader;
  VideoFileInfo info;
  int bufW = 0, bufH = 0;  // decoded buffer size (may be padded, e.g. 1088 rows)
  LONG stride = 0;
};

std::string hrText(const char* what, HRESULT hr) {
  char buf[96];
  std::snprintf(buf, sizeof buf, "%s (0x%08lX)", what, static_cast<unsigned long>(hr));
  return buf;
}

bool openReader(const std::filesystem::path& path, Reader& r, std::string& error) {
  ComPtr<IMFAttributes> attr;
  MFCreateAttributes(&attr, 2);
  attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);  // decodes and converts to RGB32
  HRESULT hr = MFCreateSourceReaderFromURL(path.wstring().c_str(), attr.Get(), &r.reader);
  if (FAILED(hr)) {
    error = hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE || hr == MF_E_UNSUPPORTED_FORMAT
                ? "Windows can't read this file type"
                : hrText("can't open the video", hr);
    return false;
  }
  r.reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
  if (FAILED(r.reader->SetStreamSelection(kStream, TRUE))) { error = "the file has no video"; return false; }
  ComPtr<IMFMediaType> native;
  if (FAILED(r.reader->GetNativeMediaType(kStream, 0, &native))) { error = "the file has no video"; return false; }
  UINT32 num = 0, den = 0;
  if (SUCCEEDED(MFGetAttributeRatio(native.Get(), MF_MT_FRAME_RATE, &num, &den)) && num && den)
    r.info.fps = static_cast<double>(num) / den;
  ComPtr<IMFMediaType> out;
  MFCreateMediaType(&out);
  out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  hr = r.reader->SetCurrentMediaType(kStream, nullptr, out.Get());
  if (FAILED(hr)) {
    error = "Windows has no decoder for this video's codec";
    return false;
  }
  ComPtr<IMFMediaType> cur;
  r.reader->GetCurrentMediaType(kStream, &cur);
  UINT32 w = 0, h = 0;
  MFGetAttributeSize(cur.Get(), MF_MT_FRAME_SIZE, &w, &h);
  r.bufW = static_cast<int>(w);
  r.bufH = static_cast<int>(h);
  r.stride = static_cast<LONG>(static_cast<INT32>(MFGetAttributeUINT32(cur.Get(), MF_MT_DEFAULT_STRIDE, w * 4)));
  r.info.width = r.bufW;
  r.info.height = r.bufH;
  // The picture may be smaller than the decoded buffer (1080 rows in a 1088-row buffer).
  MFVideoArea area{};
  UINT32 size = 0;
  if (SUCCEEDED(native->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof area, &size)) &&
      size == sizeof area && area.Area.cx > 0 && area.Area.cy > 0) {
    r.info.width = std::min<int>(r.bufW, area.Area.cx);
    r.info.height = std::min<int>(r.bufH, area.Area.cy);
  }
  if (r.info.width <= 0 || r.info.height <= 0) { error = "the video has no picture size"; return false; }
  PROPVARIANT var;
  PropVariantInit(&var);
  if (SUCCEEDED(r.reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var))) {
    const double seconds = static_cast<double>(var.uhVal.QuadPart) / 1e7;
    r.info.frames = static_cast<size_t>(std::max(1.0, std::floor(seconds * r.info.fps + 1e-6)));
  }
  PropVariantClear(&var);
  if (!r.info.frames) r.info.frames = 1;
  return true;
}

}  // namespace

struct VideoFilePlayer::State {
  std::filesystem::path path;
  VideoFileInfo info;
  std::mutex m;
  std::condition_variable cv;
  size_t want = 0;
  bool stop = false;
  std::deque<std::pair<size_t, std::vector<uint8_t>>> ahead;  // decoded, not yet shown
  std::vector<uint8_t> ready;
  size_t readyIdx = SIZE_MAX;
  bool fresh = false;
  std::string error;
  std::thread worker;
};

namespace {

constexpr size_t kAhead = 3;  // frames decoded ahead of the playhead

void run(std::shared_ptr<VideoFilePlayer::State> s) {
  MfThread mf;
  Reader r;
  std::string err;
  if (!openReader(s->path, r, err)) {
    std::lock_guard lk(s->m);
    s->error = err;
    return;
  }
  const double fps = r.info.fps;
  const size_t w = static_cast<size_t>(r.info.width), h = static_cast<size_t>(r.info.height);
  size_t next = 0;          // index of the next frame the decoder returns (estimate)
  bool eof = false;
  bool afterSeek = false;   // show the first frame at or after skipBelow, whatever its index
  size_t skipBelow = 0;
  std::unique_lock lk(s->m);
  while (!s->stop) {
    const size_t want = s->want;
    while (!s->ahead.empty() && s->ahead.front().first <= want) {
      s->ready.swap(s->ahead.front().second);
      s->readyIdx = s->ahead.front().first;
      s->fresh = true;
      s->ahead.pop_front();
    }
    const size_t frontier = s->ahead.empty() ? next : s->ahead.front().first;
    const bool backwards = s->readyIdx != SIZE_MAX ? want < s->readyIdx && !afterSeek : want < frontier;
    const bool farAhead = !eof && want > frontier + static_cast<size_t>(std::max(30.0, fps));
    if (backwards || farAhead) {
      PROPVARIANT pos;
      PropVariantInit(&pos);
      pos.vt = VT_I8;
      pos.hVal.QuadPart = static_cast<LONGLONG>(static_cast<double>(want) / fps * 1e7);
      lk.unlock();
      const HRESULT hr = r.reader->SetCurrentPosition(GUID_NULL, pos);
      lk.lock();
      PropVariantClear(&pos);
      if (FAILED(hr)) { s->error = hrText("seeking failed", hr); break; }
      s->ahead.clear();
      next = want;
      skipBelow = want;
      afterSeek = true;
      eof = false;
      continue;
    }
    if (eof || s->ahead.size() >= kAhead) {
      s->cv.wait(lk, [&] { return s->stop || s->want != want; });
      continue;
    }
    // Decode one frame without holding the lock.
    lk.unlock();
    DWORD index = 0, flags = 0;
    LONGLONG ts = 0;
    ComPtr<IMFSample> sample;
    const HRESULT hr = r.reader->ReadSample(kStream, 0, &index, &flags, &ts, &sample);
    std::vector<uint8_t> pixels;
    size_t idx = 0;
    bool have = false;
    if (SUCCEEDED(hr) && sample) {
      idx = static_cast<size_t>(std::max<LONGLONG>(0, std::llround(static_cast<double>(ts) * fps / 1e7)));
      if (!afterSeek || idx >= skipBelow) {  // before the target after a seek: skip the conversion
        ComPtr<IMFMediaBuffer> buf;
        BYTE* data = nullptr;
        DWORD len = 0;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && SUCCEEDED(buf->Lock(&data, nullptr, &len))) {
          const size_t pitch = static_cast<size_t>(std::abs(r.stride));
          if (len >= pitch * (static_cast<size_t>(r.bufH) - 1) + w * 4) {
            pixels.resize(w * h * 4);
            for (size_t y = 0; y < h; ++y) {  // negative stride: the buffer is bottom-up
              const BYTE* src = data + (r.stride >= 0 ? y : (static_cast<size_t>(r.bufH) - 1 - y)) * pitch;
              std::memcpy(&pixels[y * w * 4], src, w * 4);
            }
            have = true;
          }
          buf->Unlock();
        }
      }
    }
    lk.lock();
    if (FAILED(hr)) { s->error = hrText("decoding failed", hr); break; }
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
      eof = true;
      if (afterSeek && s->ahead.empty()) afterSeek = false;  // sought past the end: keep what is shown
    }
    if (!have) continue;
    next = idx + 1;
    if (afterSeek) {
      if (idx < skipBelow) continue;
      // The frame the jump asked for (or the first one after it): show it now.
      afterSeek = false;
      s->ready = std::move(pixels);
      s->readyIdx = idx;
      s->fresh = true;
      continue;
    }
    if (idx <= s->want && s->ahead.empty()) {
      s->ready = std::move(pixels);
      s->readyIdx = idx;
      s->fresh = true;
    } else {
      s->ahead.emplace_back(idx, std::move(pixels));
    }
  }
}

}  // namespace

namespace {
bool loadAudioMf(const std::filesystem::path& path, PcmTrack& out, std::string& error) {
  MfThread mf;
  ComPtr<IMFSourceReader> reader;
  HRESULT hr = MFCreateSourceReaderFromURL(path.wstring().c_str(), nullptr, &reader);
  if (FAILED(hr)) { error = hrText("can't open the file", hr); return false; }
  constexpr DWORD kAudio = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
  reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
  if (FAILED(reader->SetStreamSelection(kAudio, TRUE))) { error = "no sound track"; return false; }
  ComPtr<IMFMediaType> want;
  MFCreateMediaType(&want);
  want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
  want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
  want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
  if (FAILED(reader->SetCurrentMediaType(kAudio, nullptr, want.Get()))) { error = "Windows has no decoder for this sound"; return false; }
  ComPtr<IMFMediaType> cur;
  reader->GetCurrentMediaType(kAudio, &cur);
  const int rate = static_cast<int>(MFGetAttributeUINT32(cur.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0));
  const int ch = static_cast<int>(MFGetAttributeUINT32(cur.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0));
  if (rate <= 0 || ch <= 0) { error = "the sound track has no format"; return false; }
  out.rate = rate;
  out.channels = std::min(ch, 2);
  out.samples.clear();
  for (;;) {
    DWORD index = 0, flags = 0;
    LONGLONG ts = 0;
    ComPtr<IMFSample> sample;
    hr = reader->ReadSample(kAudio, 0, &index, &flags, &ts, &sample);
    if (FAILED(hr)) { error = hrText("sound decoding failed", hr); return false; }
    if (sample) {
      ComPtr<IMFMediaBuffer> buf;
      BYTE* data = nullptr;
      DWORD len = 0;
      if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && SUCCEEDED(buf->Lock(&data, nullptr, &len))) {
        const auto* s = reinterpret_cast<const int16_t*>(data);
        const size_t frames = len / 2 / static_cast<size_t>(ch);
        for (size_t f = 0; f < frames; ++f)
          for (int c = 0; c < out.channels; ++c) out.samples.push_back(s[f * static_cast<size_t>(ch) + static_cast<size_t>(c)]);
        buf->Unlock();
      }
    }
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
  }
  if (out.samples.empty()) { error = "the sound track is empty"; return false; }
  return true;
}
}  // namespace

bool loadAudioTrack(const std::filesystem::path& path, PcmTrack& out, std::string& error) {
  if (loadAudioMf(path, out, error)) return true;
  // Hap .mov files Windows can't open keep PCM sound that the in-repo reader gets directly.
  MovReader mov;
  std::string movErr;
  const std::string codec = mov.open(path, movErr) ? mov.audio().codec : "";
  if ((codec == "sowt" || codec == "twos") && mov.audio().rate > 0 && mov.audio().bits == 16) {
    std::vector<int16_t> s;
    if (mov.readAudio(s) && !s.empty()) {
      out.rate = mov.audio().rate;
      const int ch = mov.audio().channels;
      out.channels = std::min(ch, 2);
      out.samples.clear();
      for (size_t f = 0; f + static_cast<size_t>(ch) <= s.size(); f += static_cast<size_t>(ch))
        for (int c = 0; c < out.channels; ++c) out.samples.push_back(s[f + static_cast<size_t>(c)]);
      error.clear();
      return true;
    }
  }
  return false;
}

bool probeVideoFile(const std::filesystem::path& path, VideoFileInfo& info, std::string& error) {
  MfThread mf;
  Reader r;
  if (!openReader(path, r, error)) return false;
  info = r.info;
  return true;
}

VideoFilePlayer::VideoFilePlayer() : state_(std::make_shared<State>()) {}

VideoFilePlayer::~VideoFilePlayer() {
  {
    std::lock_guard lk(state_->m);
    state_->stop = true;
  }
  state_->cv.notify_all();
  if (state_->worker.joinable()) state_->worker.join();
}

bool VideoFilePlayer::open(const std::filesystem::path& path, std::string& error) {
  if (!probeVideoFile(path, state_->info, error)) return false;
  state_->path = path;
  state_->worker = std::thread(run, state_);
  return true;
}

const VideoFileInfo& VideoFilePlayer::info() const { return state_->info; }

void VideoFilePlayer::request(size_t frame) {
  {
    std::lock_guard lk(state_->m);
    if (state_->want == frame) return;
    state_->want = frame;
  }
  state_->cv.notify_all();
}

bool VideoFilePlayer::takeReady(std::vector<uint8_t>& bgra, size_t& frame) {
  std::lock_guard lk(state_->m);
  if (!state_->fresh) return false;
  state_->fresh = false;
  bgra.swap(state_->ready);
  frame = state_->readyIdx;
  return true;
}

std::string VideoFilePlayer::error() const {
  std::lock_guard lk(state_->m);
  return state_->error;
}

#else
bool loadAudioTrack(const std::filesystem::path&, PcmTrack&, std::string& error) {
  error = "sound from video files needs Windows Media Foundation";
  return false;
}
bool probeVideoFile(const std::filesystem::path&, VideoFileInfo&, std::string& error) {
  error = "ordinary video files need Windows Media Foundation";
  return false;
}
struct VideoFilePlayer::State { VideoFileInfo info; };
VideoFilePlayer::VideoFilePlayer() : state_(std::make_shared<State>()) {}
VideoFilePlayer::~VideoFilePlayer() = default;
bool VideoFilePlayer::open(const std::filesystem::path& p, std::string& e) { return probeVideoFile(p, state_->info, e); }
const VideoFileInfo& VideoFilePlayer::info() const { return state_->info; }
void VideoFilePlayer::request(size_t) {}
bool VideoFilePlayer::takeReady(std::vector<uint8_t>&, size_t&) { return false; }
std::string VideoFilePlayer::error() const { return {}; }
#endif

}  // namespace palantir::media
