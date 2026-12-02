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

struct VideoFileInfo {
  int width = 0, height = 0;
  double fps = 30;
  size_t frames = 0;  // duration × fps
};

// File extensions the library offers as ordinary video (".mov" is tried as Hap first).
bool isVideoFileExtension(const std::filesystem::path& p);

// Opens the file just to read its size, rate and length.
bool probeVideoFile(const std::filesystem::path& path, VideoFileInfo& info, std::string& error);

// A whole sound track in memory: interleaved 16-bit samples, 1 or 2 channels.
struct PcmTrack {
  int rate = 0, channels = 0;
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
  bool open(const std::filesystem::path& path, std::string& error);
  const VideoFileInfo& info() const;
  // Render thread: ask for a frame. Non-blocking.
  void request(size_t frame);
  // If a frame newer than the last taken one is ready, swaps its top-down BGRA pixels
  // (width × height × 4) into `bgra` and returns true.
  bool takeReady(std::vector<uint8_t>& bgra, size_t& frame);
  // Why decoding stopped ("" while fine).
  std::string error() const;

  struct State;

 private:
  std::shared_ptr<State> state_;
};

}  // namespace palantir::media
