// Ordinary video files (H.264 .mp4) through Media Foundation. The test encodes its own
// clip with the H.264 encoder that ships with Windows: 60 frames at 30 fps, red for the
// first second and blue for the second.
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>

#include "core/library.h"
#include "media/video_file.h"
#include "test.h"

#ifdef _WIN32
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
#endif

using namespace palantir;
namespace fs = std::filesystem;

#ifdef _WIN32
namespace {

constexpr UINT32 kW = 320, kH = 240, kFps = 30, kFrames = 60;

bool writeTestMp4(const fs::path& file) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return false;
  bool ok = false;
  {
    ComPtr<IMFSinkWriter> writer;
    if (SUCCEEDED(MFCreateSinkWriterFromURL(file.wstring().c_str(), nullptr, nullptr, &writer))) {
      ComPtr<IMFMediaType> out, in;
      MFCreateMediaType(&out);
      out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
      out->SetUINT32(MF_MT_AVG_BITRATE, 2000000);
      out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
      MFSetAttributeSize(out.Get(), MF_MT_FRAME_SIZE, kW, kH);
      MFSetAttributeRatio(out.Get(), MF_MT_FRAME_RATE, kFps, 1);
      MFSetAttributeRatio(out.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
      DWORD stream = 0;
      MFCreateMediaType(&in);
      in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
      in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
      MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, kW, kH);
      MFSetAttributeRatio(in.Get(), MF_MT_FRAME_RATE, kFps, 1);
      MFSetAttributeRatio(in.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
      if (SUCCEEDED(writer->AddStream(out.Get(), &stream)) && SUCCEEDED(writer->SetInputMediaType(stream, in.Get(), nullptr)) &&
          SUCCEEDED(writer->BeginWriting())) {
        ok = true;
        const LONGLONG dur = 10000000 / kFps;
        for (UINT32 f = 0; f < kFrames && ok; ++f) {
          ComPtr<IMFMediaBuffer> buf;
          MFCreateMemoryBuffer(kW * kH * 4, &buf);
          BYTE* p = nullptr;
          buf->Lock(&p, nullptr, nullptr);
          for (UINT32 i = 0; i < kW * kH; ++i) {  // BGRX
            p[i * 4 + 0] = f < kFps ? 0 : 255;
            p[i * 4 + 1] = 0;
            p[i * 4 + 2] = f < kFps ? 255 : 0;
            p[i * 4 + 3] = 255;
          }
          buf->Unlock();
          buf->SetCurrentLength(kW * kH * 4);
          ComPtr<IMFSample> s;
          MFCreateSample(&s);
          s->AddBuffer(buf.Get());
          s->SetSampleTime(dur * f);
          s->SetSampleDuration(dur);
          ok = SUCCEEDED(writer->WriteSample(stream, s.Get()));
        }
        ok = ok && SUCCEEDED(writer->Finalize());
      }
    }
  }
  MFShutdown();
  return ok;
}

// Waits up to 5 s for `frame` to be decoded; returns the centre pixel (B, G, R).
bool frameAt(media::VideoFilePlayer& v, size_t frame, size_t& got, std::array<int, 3>& bgr) {
  std::vector<uint8_t> px;
  v.request(frame);
  for (int i = 0; i < 500; ++i) {
    if (v.takeReady(px, got) && got == frame) {
      const auto& info = v.info();
      const size_t at = (static_cast<size_t>(info.height / 2) * info.width + info.width / 2) * 4;
      bgr = {px[at], px[at + 1], px[at + 2]};
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

}  // namespace
#endif

TEST(video_file_mp4_playback) {
  CHECK(media::isVideoFileExtension("a.MP4") && media::isVideoFileExtension("b.mkv") && !media::isVideoFileExtension("c.fs"));
#ifdef _WIN32
  const fs::path file = fs::temp_directory_path() / "palantir_test_h264.mp4";
  if (!writeTestMp4(file)) {
    std::printf("  (skipped: this Windows has no H.264 encoder)\n");
    return;
  }
  media::VideoFileInfo info;
  std::string err;
  CHECK(media::probeVideoFile(file, info, err));
  CHECK(info.width == 320 && info.height == 240);
  CHECK(info.fps > 29.9 && info.fps < 30.1);
  CHECK(info.frames >= 59 && info.frames <= 61);
  {
    media::VideoFilePlayer v;
    CHECK(v.open(file, err));
    size_t got = 0;
    std::array<int, 3> c{};
    // In order, then a jump forward, then back to the start (a seek), like a loop.
    CHECK(frameAt(v, 0, got, c) && c[2] > 200 && c[0] < 50);
    CHECK(frameAt(v, 1, got, c) && c[2] > 200);
    CHECK(frameAt(v, 45, got, c) && c[0] > 200 && c[2] < 50);
    CHECK(frameAt(v, 5, got, c) && c[2] > 200 && c[0] < 50);
    CHECK(frameAt(v, 40, got, c) && c[0] > 200);
    CHECK(v.error().empty());
  }
  // Not a video: a clear error, no crash.
  const fs::path bad = fs::temp_directory_path() / "palantir_test_not_video.mp4";
  { std::FILE* f = std::fopen(bad.string().c_str(), "wb"); std::fputs("not a video", f); std::fclose(f); }
  media::VideoFilePlayer nv;
  CHECK(!nv.open(bad, err) && !err.empty());
  fs::remove(bad);
  fs::remove(file);
#endif
}

TEST(library_import_copies_into_folder) {
  const fs::path root = fs::temp_directory_path() / "palantir_test_import";
  fs::remove_all(root);
  fs::create_directories(root / "src");
  auto write = [](const fs::path& p, const char* text) { std::FILE* f = std::fopen(p.string().c_str(), "wb"); std::fputs(text, f); std::fclose(f); };
  write(root / "src" / "clip.mp4", "first");
  std::string msg;
  bool copied = false;
  const fs::path a = core::importIntoFolder(root / "src" / "clip.mp4", root / "media", msg, &copied);
  CHECK(copied && a == root / "media" / "clip.mp4" && fs::file_size(a) == 5 && msg.find("Added clip.mp4") == 0);
  CHECK(!fs::exists(root / "media" / "clip.mp4.part"));
  // The same file again: already there, nothing copied.
  CHECK(core::importIntoFolder(root / "src" / "clip.mp4", root / "media", msg, &copied) == a && !copied);
  CHECK(msg.find("already in the library") != std::string::npos);
  // A different file with the same name: kept apart.
  write(root / "src" / "clip.mp4", "second one");
  CHECK(core::importIntoFolder(root / "src" / "clip.mp4", root / "media", msg, &copied) == root / "media" / "clip (2).mp4" && copied);
  CHECK(core::importIntoFolder(root / "src" / "missing.mp4", root / "media", msg, &copied).empty() && !copied);
  fs::remove_all(root);
}
