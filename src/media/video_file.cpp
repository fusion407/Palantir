#include "media/video_file.h"

#include "media/mov.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iterator>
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
#include <strmif.h>  // ICodecAPI
#include <codecapi.h>
#include <d3d11.h>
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

void frameToBgra(const VideoFileInfo& info, const std::vector<uint8_t>& frame, std::vector<uint8_t>& bgra) {
  const size_t w = static_cast<size_t>(info.width), h = static_cast<size_t>(info.height);
  if (info.format == VideoPixelFormat::BGRA) { bgra = frame; return; }
  bgra.assign(w * h * 4, 255);
  if (frame.size() < info.frameBytes()) return;
  const size_t cw = (w + 1) / 2;
  const uint8_t* uvPlane = frame.data() + w * h;
  // Same maths as the GPU shader.
  const float kr = info.yuv709 ? 0.2126f : 0.299f, kb = info.yuv709 ? 0.0722f : 0.114f, kg = 1.f - kr - kb;
  for (size_t y = 0; y < h; ++y)
    for (size_t x = 0; x < w; ++x) {
      float Y = frame[y * w + x] / 255.f;
      const uint8_t* uv = uvPlane + (y / 2) * cw * 2 + (x / 2) * 2;
      float U = uv[0] / 255.f - 0.5f, V = uv[1] / 255.f - 0.5f;
      if (!info.fullRange) { Y = (Y - 16.f / 255.f) * (255.f / 219.f); U *= 255.f / 224.f; V *= 255.f / 224.f; }
      const float R = Y + 2.f * (1.f - kr) * V;
      const float B = Y + 2.f * (1.f - kb) * U;
      const float G = (Y - kr * R - kb * B) / kg;
      uint8_t* o = &bgra[(y * w + x) * 4];
      o[0] = static_cast<uint8_t>(std::clamp(B, 0.f, 1.f) * 255.f + 0.5f);
      o[1] = static_cast<uint8_t>(std::clamp(G, 0.f, 1.f) * 255.f + 0.5f);
      o[2] = static_cast<uint8_t>(std::clamp(R, 0.f, 1.f) * 255.f + 0.5f);
    }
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
  ComPtr<ID3D11Device> device;            // hardware decoding: the decoder's device
  ComPtr<IMFDXGIDeviceManager> manager;
  VideoFileInfo info;
  int bufW = 0, bufH = 0;  // decoded buffer size (may be padded, e.g. 1088 rows)
  LONG stride = 0;
  LONGLONG startTs = 0;  // time stamp of the first frame (often not 0: an edit list, audio priming)
};

std::string hrText(const char* what, HRESULT hr) {
  char buf[96];
  std::snprintf(buf, sizeof buf, "%s (0x%08lX)", what, static_cast<unsigned long>(hr));
  return buf;
}

bool hardwareDecodeAllowed() {
  const char* off = std::getenv("PALANTIR_NO_HW_DECODE");
  return !(off && *off && *off != '0');
}

// A D3D11 device for a hardware decoder, shared with Media Foundation through a device manager.
bool makeDeviceManager(Reader& r) {
  const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &r.device, nullptr, nullptr)))
    return false;
  ComPtr<ID3D10Multithread> mt;
  if (SUCCEEDED(r.device.As(&mt))) mt->SetMultithreadProtected(TRUE);
  UINT token = 0;
  if (FAILED(MFCreateDXGIDeviceManager(&token, &r.manager))) return false;
  return SUCCEEDED(r.manager->ResetDevice(r.device.Get(), token));
}

// Opens the reader: hardware NV12 when the GPU can decode the codec, else software NV12,
// else software RGB32 (codecs whose decoder doesn't give NV12).
bool openReader(const std::filesystem::path& path, Reader& r, std::string& error, bool allowHardware) {
  HRESULT hr = S_OK;
  for (int attempt = allowHardware ? 0 : 1; attempt < 3; ++attempt) {
    const bool hw = attempt == 0;
    r = Reader{};
    if (hw && !makeDeviceManager(r)) continue;
    ComPtr<IMFAttributes> attr;
    MFCreateAttributes(&attr, 3);
    if (hw) {
      attr->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, r.manager.Get());
      attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    } else {
      attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);  // can convert to RGB32 when needed
    }
    hr = MFCreateSourceReaderFromURL(path.wstring().c_str(), attr.Get(), &r.reader);
    if (FAILED(hr)) {
      if (hw) continue;
      error = hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE || hr == MF_E_UNSUPPORTED_FORMAT ? "Windows can't read this file type"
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
    // NV12 is what H.264/HEVC decoders produce: no colour conversion on the CPU, and 1.5 bytes
    // a pixel to upload instead of 4. The GPU converts it to RGB.
    const bool rgbOnly = attempt == 2;
    ComPtr<IMFMediaType> out;
    MFCreateMediaType(&out);
    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out->SetGUID(MF_MT_SUBTYPE, rgbOnly ? MFVideoFormat_RGB32 : MFVideoFormat_NV12);
    hr = r.reader->SetCurrentMediaType(kStream, nullptr, out.Get());
    if (FAILED(hr)) {
      if (attempt < 2) continue;
      error = "Windows has no decoder for this video's codec";
      return false;
    }
    r.info.format = rgbOnly ? VideoPixelFormat::BGRA : VideoPixelFormat::NV12;
    r.info.hardware = hw;
    ComPtr<IMFMediaType> cur;
    r.reader->GetCurrentMediaType(kStream, &cur);
    UINT32 w = 0, h = 0;
    MFGetAttributeSize(cur.Get(), MF_MT_FRAME_SIZE, &w, &h);
    r.bufW = static_cast<int>(w);
    r.bufH = static_cast<int>(h);
    r.stride = static_cast<LONG>(static_cast<INT32>(MFGetAttributeUINT32(cur.Get(), MF_MT_DEFAULT_STRIDE, rgbOnly ? w * 4 : w)));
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
    // Colour: BT.709 for HD, BT.601 for SD unless the file says; limited range unless it says full.
    const UINT32 matrix = MFGetAttributeUINT32(native.Get(), MF_MT_YUV_MATRIX, MFVideoTransferMatrix_Unknown);
    r.info.yuv709 = matrix == MFVideoTransferMatrix_BT709 || (matrix != MFVideoTransferMatrix_BT601 && r.info.height >= 720);
    r.info.fullRange = MFGetAttributeUINT32(native.Get(), MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235) == MFNominalRange_0_255;
    PROPVARIANT var;
    PropVariantInit(&var);
    if (SUCCEEDED(r.reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var))) {
      const double seconds = static_cast<double>(var.uhVal.QuadPart) / 1e7;
      r.info.frames = static_cast<size_t>(std::max(1.0, std::floor(seconds * r.info.fps + 1e-6)));
    }
    PropVariantClear(&var);
    if (!r.info.frames) r.info.frames = 1;
    // Frame 0 is the first frame, whatever its time stamp: read it once, then go back.
    {
      DWORD index = 0, flags = 0;
      LONGLONG ts = 0;
      ComPtr<IMFSample> first;
      if (SUCCEEDED(r.reader->ReadSample(kStream, 0, &index, &flags, &ts, &first)) && first) {
        r.startTs = std::max<LONGLONG>(0, ts);
        r.info.startSeconds = static_cast<double>(r.startTs) / 1e7;
        PROPVARIANT pos;
        PropVariantInit(&pos);
        pos.vt = VT_I8;
        pos.hVal.QuadPart = 0;
        r.reader->SetCurrentPosition(GUID_NULL, pos);
      }
    }
    return true;
  }
  error = "Windows has no decoder for this video's codec";
  return false;
}

std::atomic<uint64_t> gDecodedFrames{0}, gDecodeMicros{0};

// Copies the picture out of a decoded sample into `out` (tightly packed, top-down):
// BGRA rows, or NV12 (the Y plane, then the interleaved UV plane at half size).
bool copyFrame(const Reader& r, IMFSample* sample, std::vector<uint8_t>& out) {
  const size_t w = static_cast<size_t>(r.info.width), h = static_cast<size_t>(r.info.height);
  ComPtr<IMFMediaBuffer> buf;
  if (FAILED(sample->GetBufferByIndex(0, &buf))) return false;
  BYTE* scan0 = nullptr;
  LONG pitch = 0;
  ComPtr<IMF2DBuffer> b2;
  BYTE* flat = nullptr;
  DWORD len = 0;
  ComPtr<IMFMediaBuffer> contiguous;
  if (SUCCEEDED(buf.As(&b2)) && SUCCEEDED(b2->Lock2D(&scan0, &pitch))) {
    // (pitch < 0: bottom-up, scan0 is the top row)
  } else {
    b2.Reset();
    if (FAILED(sample->ConvertToContiguousBuffer(&contiguous)) || FAILED(contiguous->Lock(&flat, nullptr, &len))) return false;
    pitch = r.stride;
    scan0 = pitch >= 0 ? flat : flat + static_cast<size_t>(-pitch) * (static_cast<size_t>(r.bufH) - 1);
  }
  bool ok = true;
  if (r.info.format == VideoPixelFormat::BGRA) {
    out.resize(w * h * 4);
    for (size_t y = 0; y < h; ++y) std::memcpy(&out[y * w * 4], scan0 + static_cast<ptrdiff_t>(y) * pitch, w * 4);
  } else {
    const size_t cw = (w + 1) / 2, ch = (h + 1) / 2;
    out.resize(w * h + cw * ch * 2);
    if (pitch < 0) ok = false;  // NV12 is always top-down
    else {
      for (size_t y = 0; y < h; ++y) std::memcpy(&out[y * w], scan0 + y * static_cast<size_t>(pitch), w);
      const BYTE* uv = scan0 + static_cast<size_t>(pitch) * static_cast<size_t>(r.bufH);
      uint8_t* dst = out.data() + w * h;
      for (size_t y = 0; y < ch; ++y) std::memcpy(dst + y * cw * 2, uv + y * static_cast<size_t>(pitch), cw * 2);
    }
  }
  if (b2) b2->Unlock2D();
  else contiguous->Unlock();
  return ok;
}

}  // namespace

struct VideoFilePlayer::State {
  std::filesystem::path path;
  VideoFileInfo info;
  bool hasInfo = false;
  std::mutex m;
  std::condition_variable cv;
  size_t want = 0;
  bool stop = false;
  std::deque<std::pair<size_t, std::vector<uint8_t>>> ahead;  // decoded, not yet shown
  std::vector<uint8_t> ready;
  size_t readyIdx = SIZE_MAX;
  bool fresh = false;
  // At the end of the file the first frames are decoded again and kept here, so a loop back
  // to the start is handed over at once by request() itself.
  std::vector<std::pair<size_t, std::vector<uint8_t>>> head;
  bool parked = false;
  bool idle = false;     // trimmed: don't decode ahead until asked again
  bool dropped = false;  // trimmed frames the reader had already passed: seek back before going on
  std::string error;
  std::thread worker;
};

namespace {

constexpr size_t kAhead = 3;  // frames decoded ahead of the playhead
constexpr size_t kHead = 3;   // first frames kept decoded at the end, so a loop restarts at once

// A software decoder uses a thread per CPU core by default; several clips at once then
// crowd out the render thread. Each gets a few threads, which keeps up easily.
void limitDecoderThreads(IMFSourceReader* reader) {
  ComPtr<IMFSourceReaderEx> ex;
  if (FAILED(reader->QueryInterface(IID_PPV_ARGS(&ex)))) return;
  for (DWORD i = 0;; ++i) {
    GUID category{};
    ComPtr<IMFTransform> mft;
    if (FAILED(ex->GetTransformForStream(kStream, i, &category, &mft))) break;
    if (category != MFT_CATEGORY_VIDEO_DECODER) continue;
    ComPtr<ICodecAPI> codec;
    if (FAILED(mft.As(&codec))) continue;
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_UI4;
    v.ulVal = std::clamp(cores / 4, 1u, 4u);
    codec->SetValue(&CODECAPI_AVDecNumWorkerThreads, &v);
  }
}

void run(std::shared_ptr<VideoFilePlayer::State> s) {
  // Decoding runs below the render thread: a busy moment (several clips starting) slows
  // decoding a little instead of making the output stutter.
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  MfThread mf;
  Reader r;
  std::string err;
  // The GPU decoder pays off for big pictures (it spares the CPU); for smaller ones the software
  // decoder is quicker per frame (no round trip through the GPU). PALANTIR_HW_DECODE=all uses
  // the GPU for every size, PALANTIR_NO_HW_DECODE=1 never.
  bool hardware = hardwareDecodeAllowed();
  if (hardware) {
    const char* all = std::getenv("PALANTIR_HW_DECODE");
    Reader probe;
    std::string perr;
    if (!(all && std::string(all) == "all") && openReader(s->path, probe, perr, false) &&
        static_cast<long long>(probe.info.width) * probe.info.height < 1920LL * 1080LL)
      hardware = false;
  }
  if (!openReader(s->path, r, err, hardware)) {
    std::lock_guard lk(s->m);
    s->error = err;
    return;
  }
  if (!r.info.hardware) limitDecoderThreads(r.reader.Get());
  {
    std::lock_guard lk(s->m);
    s->info = r.info;
    s->hasInfo = true;
  }
  const double fps = r.info.fps;
  size_t next = 0;          // index of the next frame the decoder returns (estimate)
  bool eof = false;
  bool afterSeek = false;   // show the first frame at or after skipBelow, whatever its index
  size_t skipBelow = 0;
  const bool trace = std::getenv("PALANTIR_TRACE_VIDEO") != nullptr;
  bool& parked = s->parked;  // at the end, with the reader already past the head frames
  auto& head = s->head;

  // Decodes one sample (lock not held). Returns false at the end of the stream or on failure.
  struct Decoded { bool have = false, end = false, failed = false; size_t idx = 0; std::vector<uint8_t> pixels; HRESULT hr = S_OK; };
  auto decodeOne = [&](bool wantPixels, size_t minIdx) {
    Decoded d;
    const auto t0 = std::chrono::steady_clock::now();
    DWORD index = 0, flags = 0;
    LONGLONG ts = 0;
    ComPtr<IMFSample> sample;
    d.hr = r.reader->ReadSample(kStream, 0, &index, &flags, &ts, &sample);
    if (FAILED(d.hr)) { d.failed = true; return d; }
    d.end = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
    if (sample) {
      d.idx = static_cast<size_t>(std::max<LONGLONG>(0, std::llround(static_cast<double>(ts - r.startTs) * fps / 1e7)));
      if (wantPixels && d.idx >= minIdx) {  // before the target after a seek: skip the copy
        d.have = copyFrame(r, sample.Get(), d.pixels);
        gDecodedFrames.fetch_add(1);
        gDecodeMicros.fetch_add(static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count()));
      }
    }
    return d;
  };
  auto seekTo = [&](size_t frame) {
    PROPVARIANT pos;
    PropVariantInit(&pos);
    pos.vt = VT_I8;
    pos.hVal.QuadPart = r.startTs + static_cast<LONGLONG>(static_cast<double>(frame) / fps * 1e7);
    const HRESULT hr = r.reader->SetCurrentPosition(GUID_NULL, pos);
    PropVariantClear(&pos);
    return hr;
  };

  std::unique_lock lk(s->m);
  while (!s->stop) {
    const size_t want = s->want;
    while (!s->ahead.empty() && s->ahead.front().first <= want) {
      s->ready.swap(s->ahead.front().second);
      s->readyIdx = s->ahead.front().first;
      s->fresh = true;
      s->ahead.pop_front();
    }
    if (parked) {
      const size_t headEnd = head.empty() ? 0 : head.back().first + 1;
      // request() may already have shown a head frame (readyIdx inside the head).
      const bool handed = s->readyIdx != SIZE_MAX && s->readyIdx < headEnd && s->readyIdx == want;
      const bool looped = want < headEnd && (handed || s->readyIdx == SIZE_MAX || want < s->readyIdx);
      if (!looped && s->readyIdx != SIZE_MAX && want >= s->readyIdx) {  // still at the end: hold the last frame
        s->cv.wait(lk, [&] { return s->stop || s->want != want; });
        continue;
      }
      parked = false;
      if (looped) {
        // Looped back to the start: the first frames are ready, and the reader continues after them.
        s->ahead.clear();  // (end frames not shown yet)
        for (auto& [i, px] : head)
          if (handed ? i > want : i >= want) s->ahead.emplace_back(i, px);
        next = headEnd;
        eof = false;
        continue;
      }
      eof = false;  // a jump somewhere else: seek below
      next = headEnd;
    }
    const size_t frontier = s->ahead.empty() ? next : s->ahead.front().first;
    const bool backwards = s->readyIdx != SIZE_MAX ? want < s->readyIdx && !afterSeek : want < frontier;
    const bool farAhead = !eof && want > frontier + static_cast<size_t>(std::max(30.0, fps));
    const bool reposition = s->dropped && !s->idle;
    if (backwards || farAhead || reposition) {
      s->dropped = false;
      lk.unlock();
      if (trace) std::printf("[vtrace %p] seek to %zu (want %zu, ready %zu, back %d far %d repos %d)\n", static_cast<void*>(s.get()), want, want, s->readyIdx, backwards, farAhead, reposition);
      const HRESULT hr = seekTo(want);
      lk.lock();
      if (FAILED(hr)) { s->error = hrText("seeking failed", hr); break; }
      s->ahead.clear();
      next = want;
      skipBelow = want;
      afterSeek = true;
      eof = false;
      continue;
    }
    if (eof) {
      // At the end: decode the first frames again now (the reader ends up just after them),
      // so a loop back to the start shows its first frame without waiting for a seek.
      lk.unlock();
      std::vector<std::pair<size_t, std::vector<uint8_t>>> fresh;
      if (trace) std::printf("[vtrace %p] end: decoding the head\n", static_cast<void*>(s.get()));
      bool ok = SUCCEEDED(seekTo(0));
      size_t headNext = 0;
      while (ok && fresh.size() < kHead) {
        Decoded d = decodeOne(true, 0);
        if (d.failed) { ok = false; break; }
        if (d.have) { headNext = d.idx + 1; fresh.emplace_back(d.idx, std::move(d.pixels)); }
        if (d.end) break;
      }
      lk.lock();
      if (!ok || fresh.empty()) {  // can't: wait for a jump, which seeks
        s->cv.wait(lk, [&] { return s->stop || s->want != want; });
        continue;
      }
      if (s->want != want && s->want < fresh.back().first + 1 && s->readyIdx != SIZE_MAX && s->want < s->readyIdx) {
        // The loop came while we were decoding: hand over now.
        head = std::move(fresh);
        parked = true;
        continue;
      }
      head = std::move(fresh);
      (void)headNext;
      parked = true;
      continue;
    }
    // Idle (trimmed): only the frame asked for is decoded (e.g. the start frame, so firing
    // the clip shows it at once), nothing ahead of it.
    const bool needCurrent = afterSeek || s->readyIdx == SIZE_MAX || s->readyIdx < want;
    if (s->ahead.size() >= kAhead || (s->idle && !needCurrent)) {
      s->cv.wait(lk, [&] { return s->stop || s->want != want || (!s->idle && s->ahead.size() < kAhead); });
      continue;
    }
    lk.unlock();
    Decoded d = decodeOne(true, afterSeek ? skipBelow : 0);
    if (trace) std::printf("[vtrace %p] decoded %zu (have %d, want %zu, idle %d, ahead %zu, afterSeek %d)\n", static_cast<void*>(s.get()), d.idx, d.have, s->want, s->idle, s->ahead.size(), afterSeek);
    lk.lock();
    if (d.failed) { s->error = hrText("decoding failed", d.hr); break; }
    if (d.end) {
      eof = true;
      if (afterSeek && s->ahead.empty() && !d.have) afterSeek = false;  // sought past the end: keep what is shown
    }
    if (!d.have) continue;
    next = d.idx + 1;
    if (afterSeek) {
      if (d.idx < skipBelow) continue;
      // The frame the jump asked for (or the first one after it): show it now.
      afterSeek = false;
      s->ready = std::move(d.pixels);
      s->readyIdx = d.idx;
      s->fresh = true;
      continue;
    }
    if (d.idx <= s->want && s->ahead.empty()) {
      s->ready = std::move(d.pixels);
      s->readyIdx = d.idx;
      s->fresh = true;
    } else {
      s->ahead.emplace_back(d.idx, std::move(d.pixels));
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
  bool first = true;
  for (;;) {
    DWORD index = 0, flags = 0;
    LONGLONG ts = 0;
    ComPtr<IMFSample> sample;
    hr = reader->ReadSample(kAudio, 0, &index, &flags, &ts, &sample);
    if (FAILED(hr)) { error = hrText("sound decoding failed", hr); return false; }
    if (sample) {
      if (first) { out.startSeconds = static_cast<double>(std::max<LONGLONG>(0, ts)) / 1e7; first = false; }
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
  if (!openReader(path, r, error, false)) return false;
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
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) { error = "file not found"; return false; }
  // Opening a file can take a while (and more with a hardware decoder): the worker thread
  // does it, so the render thread never waits. info() is ready once hasInfo() is true.
  state_->path = path;
  state_->worker = std::thread(run, state_);
  return true;
}

bool VideoFilePlayer::hasInfo() const {
  std::lock_guard lk(state_->m);
  return state_->hasInfo;
}

VideoFileInfo VideoFilePlayer::info() const {
  std::lock_guard lk(state_->m);
  return state_->info;
}

void VideoFilePlayer::trim(size_t keep) {
  std::lock_guard lk(state_->m);
  state_->idle = true;
  if (keep != SIZE_MAX && state_->want != keep) {  // have this frame ready for the next start
    state_->want = keep;
    state_->cv.notify_all();
  }
  state_->dropped |= !state_->ahead.empty();
  state_->ahead.clear();
  state_->ahead.shrink_to_fit();
  if (!state_->fresh) { state_->ready.clear(); state_->ready.shrink_to_fit(); }  // (already shown)
}

void VideoFilePlayer::request(size_t frame) {
  {
    std::lock_guard lk(state_->m);
    if (state_->idle) {  // in use again: decode ahead
      state_->idle = false;
      state_->cv.notify_all();
    }
    if (state_->want == frame) return;
    state_->want = frame;
    // A frame decoded ahead is handed over right away, so it shows this frame rather than
    // after the decoder thread wakes up (which was one display frame late).
    State& s = *state_;
    if (s.parked && !s.head.empty() && frame <= s.head.back().first && s.readyIdx != SIZE_MAX && frame < s.readyIdx) {
      // Looped back to the start: its first frames were decoded ahead of time.
      for (auto it = s.head.rbegin(); it != s.head.rend(); ++it)
        if (it->first <= frame) { s.ready = it->second; s.readyIdx = it->first; s.fresh = true; break; }
    }
    while (!s.ahead.empty() && s.ahead.front().first <= frame) {
      s.ready.swap(s.ahead.front().second);
      s.readyIdx = s.ahead.front().first;
      s.fresh = true;
      s.ahead.pop_front();
    }
  }
  state_->cv.notify_all();
}

VideoFilePlayer::DecodeStats VideoFilePlayer::takeDecodeStats() {
  const uint64_t n = gDecodedFrames.exchange(0), us = gDecodeMicros.exchange(0);
  return {n, n ? static_cast<double>(us) / 1000.0 / static_cast<double>(n) : 0.0};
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
bool VideoFilePlayer::hasInfo() const { return false; }
VideoFileInfo VideoFilePlayer::info() const { return state_->info; }
VideoFilePlayer::DecodeStats VideoFilePlayer::takeDecodeStats() { return {}; }
void VideoFilePlayer::request(size_t) {}
void VideoFilePlayer::trim(size_t) {}
bool VideoFilePlayer::takeReady(std::vector<uint8_t>&, size_t&) { return false; }
std::string VideoFilePlayer::error() const { return {}; }
#endif

}  // namespace palantir::media
