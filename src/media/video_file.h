// Playback of ordinary video files (H.264 / HEVC .mp4, .mkv, .avi, .wmv, non-Hap .mov)
// through Windows Media Foundation, which is part of Windows (no extra codec licence).
// A worker thread decodes frames to BGRA in order, seeking only on jumps, so the render
// thread just uploads the newest frame it asked for.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace palantir::media {

// How decoded frames are laid out (always top-down, tightly packed).
enum class VideoPixelFormat {
  BGRA,  // width × height × 4 bytes
  NV12,  // a width × height Y plane, then a half-size plane of interleaved U,V (what decoders produce)
};

struct VideoFileInfo {
  int width = 0, height = 0;
  double fps = 30;
  size_t frames = 0;  // duration × fps
  VideoPixelFormat format = VideoPixelFormat::BGRA;
  bool yuv709 = true;     // NV12: BT.709 colours (HD), else BT.601 (SD)
  bool fullRange = false; // NV12: 0-255 levels, else 16-235
  bool hardware = false;  // decoded by the GPU
  double startSeconds = 0;  // the first frame's time in the file (frame 0 is shown at clip time 0)
  size_t frameBytes() const {
    const size_t w = static_cast<size_t>(width), h = static_cast<size_t>(height);
    return format == VideoPixelFormat::BGRA ? w * h * 4 : w * h + ((w + 1) / 2) * ((h + 1) / 2) * 2;
  }
};

// Converts a decoded frame to top-down BGRA on the CPU (tests and tools; playback converts on the GPU).
void frameToBgra(const VideoFileInfo& info, const std::vector<uint8_t>& frame, std::vector<uint8_t>& bgra);

// File extensions the library offers as ordinary video (".mov" is tried as Hap first).
bool isVideoFileExtension(const std::filesystem::path& p);

// Opens the file just to read its size, rate and length.
bool probeVideoFile(const std::filesystem::path& path, VideoFileInfo& info, std::string& error);

// A whole sound track in memory: interleaved 16-bit samples, 1 or 2 channels.
struct PcmTrack {
  int rate = 0, channels = 0;
  double startSeconds = 0;  // the first sample's time in the file (for lip sync with the picture)
  std::vector<int16_t> samples;
  double seconds() const { return rate && channels ? static_cast<double>(samples.size()) / channels / rate : 0.0; }
};

// Decodes a file's sound track (anything Windows reads; Hap .mov with PCM sound too).
// More than two channels keep the first two. False with `error` when there is no sound.
bool loadAudioTrack(const std::filesystem::path& path, PcmTrack& out, std::string& error);

class VideoFilePlayer {
 public:
  VideoFilePlayer();
  ~VideoFilePlayer();
  // Starts opening the file in the background (false only if it doesn't exist). Decoding
  // problems show in error(); size, rate and format are in info() once hasInfo().
  bool open(const std::filesystem::path& path, std::string& error);
  bool hasInfo() const;
  VideoFileInfo info() const;
  // Render thread: ask for a frame. Non-blocking.
  void request(size_t frame);
  // If a frame newer than the last taken one is ready, swaps its pixels (laid out as
  // info().format says) into `pixels` and returns true.
  bool takeReady(std::vector<uint8_t>& pixels, size_t& frame);
  // Frees the frames decoded ahead (a clip that isn't drawn); decoding ahead resumes with the
  // next request(). With `keep`, that frame is decoded and kept ready (where the clip starts),
  // so the next request() for it shows it at once.
  void trim(size_t keep = SIZE_MAX);
  // Why decoding stopped ("" while fine).
  std::string error() const;
  // Frames decoded by all players since the last call, and the average time each took
  // (decoding + converting + copying, on the players' own threads).
  struct DecodeStats { uint64_t frames = 0; double ms = 0; };
  static DecodeStats takeDecodeStats();

  struct State;

 private:
  std::shared_ptr<State> state_;
};

}  // namespace palantir::media
