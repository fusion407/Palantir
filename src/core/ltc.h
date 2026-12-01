// SMPTE linear timecode (LTC) — a clean-room biphase-mark decoder and encoder.
//
// An LTC frame is 80 bits, LSB first: BCD frame/second/minute/hour fields
// with user bits in between, and a 16-bit sync word (0011 1111 1111 1101)
// at the end. Every bit cell starts with a level transition; a 1 has an
// extra transition in the middle of the cell.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace palantir::core {

struct Timecode {
  int hours = 0, minutes = 0, seconds = 0, frames = 0;
  bool dropFrame = false;
  bool operator==(const Timecode&) const = default;
  // Seconds since 00:00:00:00 at `fps` (frames counted as fractions).
  double toSeconds(double fps) const { return hours * 3600.0 + minutes * 60.0 + seconds + frames / fps; }
};

std::string formatTimecode(const Timecode& t);                     // "HH:MM:SS:FF"
std::optional<Timecode> parseTimecode(const std::string& text);    // "HH:MM:SS:FF" (or ;FF)
Timecode timecodeFromSeconds(double seconds, int fps);

// Packs a timecode into the 80 LTC bits (index 0 is transmitted first).
std::vector<int> ltcFrameBits(const Timecode& t);
// Audio for consecutive frames starting at `start`, at `fps` and `sampleRate` (amplitude ±0.5).
std::vector<float> encodeLtc(const Timecode& start, int frames, int fps, float sampleRate);

// A smooth clock built from decoded frames. LTC arrives 24-30 times a second
// and in bursts (audio buffers), so between frames the clock free-runs, and
// small arrival jitter is filtered out; a chasing playhead then moves evenly.
class TimecodeClock {
 public:
  static constexpr double kDropout = 0.5;  // seconds without a frame before the lock is lost
  // `t` finished decoding at time `now` (seconds on any steady clock); the frame began 1/fps earlier.
  void frame(const Timecode& t, double fps, double now);
  // Current timecode in seconds since 00:00:00:00, or nothing when not locked.
  std::optional<double> seconds(double now) const;
  void reset() { locked_ = false; }

 private:
  bool locked_ = false;
  double offset_ = 0;  // timecode seconds minus clock seconds
  double lastAt_ = 0;
};

class LtcDecoder {
 public:
  explicit LtcDecoder(float sampleRate = 48000.f) { reset(sampleRate); }
  void reset(float sampleRate);
  // Feeds samples; returns the frames completed within them (in order).
  std::vector<Timecode> feed(const float* samples, size_t count);
  // Highest frame number seen + 1 (detects 24/25/30 fps), 0 until known.
  int detectedFps() const { return maxFrame_ >= 23 ? maxFrame_ + 1 : 0; }

 private:
  void edge(double interval);
  void bit(int b);
  float rate_ = 48000.f;
  double period_ = 20.0;        // samples per bit cell (adapts)
  double sinceEdge_ = 0;
  bool level_ = false, halfPending_ = false;
  uint64_t lo_ = 0;             // bits 0..63 of the window
  uint16_t hi_ = 0;             // bits 64..79
  int maxFrame_ = 0;
  std::vector<Timecode> out_;
};

}  // namespace palantir::core
