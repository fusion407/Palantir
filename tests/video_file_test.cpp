// Ordinary video files (H.264 .mp4) through Media Foundation. The test encodes its own
// clip with the H.264 encoder that ships with Windows: 60 frames at 30 fps, red for the
// first second and blue for the second.
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>

#include "audio/audio_output.h"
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

// With `withSound`, also an AAC track: a 440 Hz tone for the first second, then silence.
bool writeTestMp4(const fs::path& file, bool withSound = false) {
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
      DWORD sound = 0;
      bool haveSound = false;
      const bool videoOk = SUCCEEDED(writer->AddStream(out.Get(), &stream)) && SUCCEEDED(writer->SetInputMediaType(stream, in.Get(), nullptr));
      if (videoOk && withSound) {
        ComPtr<IMFMediaType> aout, ain;
        MFCreateMediaType(&aout);
        aout->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        aout->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        aout->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        aout->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        aout->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        aout->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
        MFCreateMediaType(&ain);
        ain->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        ain->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        ain->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        ain->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        ain->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        ain->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        ain->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000);
        haveSound = SUCCEEDED(writer->AddStream(aout.Get(), &sound)) && SUCCEEDED(writer->SetInputMediaType(sound, ain.Get(), nullptr));
        if (!haveSound) return false;
      }
      if (videoOk && SUCCEEDED(writer->BeginWriting())) {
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
          if (ok && haveSound) {  // 1600 stereo frames per video frame
            constexpr UINT32 kN = 48000 / kFps;
            ComPtr<IMFMediaBuffer> ab;
            MFCreateMemoryBuffer(kN * 4, &ab);
            BYTE* ap = nullptr;
            ab->Lock(&ap, nullptr, nullptr);
            auto* pcm = reinterpret_cast<int16_t*>(ap);
            for (UINT32 i = 0; i < kN; ++i) {
              const double t = static_cast<double>(f * kN + i) / 48000.0;
              const int16_t v = f < kFps ? static_cast<int16_t>(16000 * std::sin(6.283185307 * 440.0 * t)) : 0;
              pcm[i * 2] = pcm[i * 2 + 1] = v;
            }
            ab->Unlock();
            ab->SetCurrentLength(kN * 4);
            ComPtr<IMFSample> as;
            MFCreateSample(&as);
            as->AddBuffer(ab.Get());
            as->SetSampleTime(dur * f);
            as->SetSampleDuration(dur);
            ok = SUCCEEDED(writer->WriteSample(sound, as.Get()));
          }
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

TEST(video_file_sound_track_and_mixer) {
#ifdef _WIN32
  const fs::path file = fs::temp_directory_path() / "palantir_test_sound.mp4";
  if (!writeTestMp4(file, true)) {
    std::printf("  (skipped: this Windows has no AAC encoder)\n");
    return;
  }
  auto pcm = std::make_shared<media::PcmTrack>();
  std::string err;
  CHECK(media::loadAudioTrack(file, *pcm, err));
  CHECK(pcm->rate == 48000 && pcm->channels == 2);
  CHECK(pcm->seconds() > 1.9 && pcm->seconds() < 2.2);
  auto rms = [&](double from, double to) {
    double sum = 0;
    size_t n = 0;
    for (size_t i = static_cast<size_t>(from * pcm->rate) * 2; i < static_cast<size_t>(to * pcm->rate) * 2 && i < pcm->samples.size(); ++i, ++n)
      sum += (pcm->samples[i] / 32768.0) * (pcm->samples[i] / 32768.0);
    return n ? std::sqrt(sum / n) : 0.0;
  };
  CHECK(rms(0.2, 0.8) > 0.25 && rms(1.3, 1.8) < 0.02);  // the tone (0.49 peak, ~0.35 RMS), then silence
  // A video without sound says so.
  const fs::path silent = fs::temp_directory_path() / "palantir_test_silent.mp4";
  if (writeTestMp4(silent)) {
    media::PcmTrack none;
    CHECK(!media::loadAudioTrack(silent, none, err) && !err.empty());
    fs::remove(silent);
  }
  fs::remove(file);

  // The mixer, without a sound card: level, fades, jumps and following the playhead.
  audio::AudioOutput out;
  std::vector<float> buf(2 * 4800);
  auto peakOf = [&] { float p = 0; for (float v : buf) p = std::max(p, std::abs(v)); return p; };
  audio::Voice v;
  v.key = 1;
  v.pcm = pcm;
  v.position = 0.2;
  out.setVoices({v});
  out.mix(buf.data(), 4800);  // 0.1 s: fades in over 10 ms, then the tone
  CHECK(peakOf() > 0.4 && peakOf() < 0.55);
  v.gain = 0.5f;
  out.setVoices({v});  // same play-through, 0.1 s behind: within the drift window, no jump
  out.mix(buf.data(), 4800);
  float tail = 0;  // after the 10 ms ramp down
  for (size_t i = buf.size() / 2; i < buf.size(); ++i) tail = std::max(tail, std::abs(buf[i]));
  CHECK(tail > 0.2 && tail < 0.3);
  v.position = 1.5;  // a jump into the silent part
  out.setVoices({v});
  out.mix(buf.data(), 4800);
  CHECK(peakOf() < 0.03);
  v.position = 0.5;
  v.gain = 1;
  out.setVoices({v});
  out.mix(buf.data(), 4800);
  CHECK(peakOf() > 0.4);
  out.setMasterGain(0.f);  // muted: silent output, the meter still sees the clip
  out.takePeak();
  out.mix(buf.data(), 4800);
  CHECK(peakOf() == 0.f && out.takePeak() > 0.4f);
  out.setMasterGain(1.f);
  out.setVoices({});  // the clip stops: fades out, then nothing
  out.mix(buf.data(), 4800);
  out.mix(buf.data(), 4800);
  CHECK(peakOf() == 0.f);
  v.speed = -1;  // reverse plays silently
  out.setVoices({v});
  out.mix(buf.data(), 4800);
  CHECK(peakOf() == 0.f);
#endif
}
