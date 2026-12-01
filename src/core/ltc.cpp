#include "core/ltc.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace palantir::core {
namespace {

// Sync word as transmitted (bits 64..79): 0 0 1 1 1 1 1 1 1 1 1 1 1 1 0 1
constexpr int kSync[16] = {0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1};

void putBcd(std::vector<int>& bits, int at, int value, int width) {
  for (int i = 0; i < width; ++i) bits[static_cast<size_t>(at + i)] = (value >> i) & 1;
}

int getBits(uint64_t lo, int at, int width) {
  return static_cast<int>((lo >> at) & ((1u << width) - 1));
}

}  // namespace

std::string formatTimecode(const Timecode& t) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%02d:%02d:%02d%c%02d", t.hours, t.minutes, t.seconds, t.dropFrame ? ';' : ':', t.frames);
  return buf;
}

std::optional<Timecode> parseTimecode(const std::string& s) {
  Timecode t;
  char sep = ':';
  if (std::sscanf(s.c_str(), "%d:%d:%d%c%d", &t.hours, &t.minutes, &t.seconds, &sep, &t.frames) != 5) return std::nullopt;
  if (t.hours < 0 || t.hours > 23 || t.minutes < 0 || t.minutes > 59 || t.seconds < 0 || t.seconds > 59 || t.frames < 0 || t.frames > 29)
    return std::nullopt;
  t.dropFrame = sep == ';';
  return t;
}

void TimecodeClock::frame(const Timecode& t, double fps, double now) {
  // The frame's last bit just arrived, so the timecode now is the start of the next frame.
  const double measured = t.toSeconds(fps) + 1.0 / fps - now;
  // Relock on a jump (relocate, new show) or after a dropout; otherwise follow slowly.
  if (!locked_ || now - lastAt_ > kDropout || std::abs(measured - offset_) > 0.1) offset_ = measured;
  else offset_ += (measured - offset_) * 0.1;
  locked_ = true;
  lastAt_ = now;
}

std::optional<double> TimecodeClock::seconds(double now) const {
  if (!locked_ || now - lastAt_ > kDropout) return std::nullopt;
  return now + offset_;
}

Timecode timecodeFromSeconds(double sec, int fps) {
  Timecode t;
  long long frames = static_cast<long long>(std::floor(sec * fps + 1e-6));
  t.frames = static_cast<int>(frames % fps);
  frames /= fps;
  t.seconds = static_cast<int>(frames % 60);
  frames /= 60;
  t.minutes = static_cast<int>(frames % 60);
  t.hours = static_cast<int>((frames / 60) % 24);
  return t;
}

std::vector<int> ltcFrameBits(const Timecode& t) {
  std::vector<int> b(80, 0);
  putBcd(b, 0, t.frames % 10, 4);
  putBcd(b, 8, t.frames / 10, 2);
  b[10] = t.dropFrame ? 1 : 0;
  putBcd(b, 16, t.seconds % 10, 4);
  putBcd(b, 24, t.seconds / 10, 3);
  putBcd(b, 32, t.minutes % 10, 4);
  putBcd(b, 40, t.minutes / 10, 3);
  putBcd(b, 48, t.hours % 10, 4);
  putBcd(b, 56, t.hours / 10, 2);
  for (int i = 0; i < 16; ++i) b[static_cast<size_t>(64 + i)] = kSync[i];
  // Bit 27 (biphase correction) keeps the number of zeros even, so every frame starts at the same polarity.
  int zeros = 0;
  for (int v : b) zeros += v == 0;
  if (zeros % 2) b[27] = 1;
  return b;
}

std::vector<float> encodeLtc(const Timecode& start, int frames, int fps, float sampleRate) {
  std::vector<float> out;
  const double cell = sampleRate / (fps * 80.0);
  double pos = 0;
  float level = 0.5f;
  const double startSec = start.toSeconds(fps);
  for (int f = 0; f < frames; ++f) {
    Timecode t = timecodeFromSeconds(startSec + static_cast<double>(f) / fps + 1e-9, fps);
    for (int bitv : ltcFrameBits(t)) {
      const double end = pos + cell, mid = pos + cell / 2;
      level = -level;  // transition at the start of every cell
      while (static_cast<double>(out.size()) < (bitv ? mid : end)) out.push_back(level);
      if (bitv) {
        level = -level;  // extra transition for a 1
        while (static_cast<double>(out.size()) < end) out.push_back(level);
      }
      pos = end;
    }
  }
  return out;
}

void LtcDecoder::reset(float sampleRate) {
  rate_ = sampleRate;
  period_ = sampleRate / (30.0 * 80.0);
  sinceEdge_ = 0;
  level_ = false;
  halfPending_ = false;
  lo_ = 0;
  hi_ = 0;
  maxFrame_ = 0;
}

void LtcDecoder::bit(int b) {
  // Shift the 80-bit window: oldest bit falls off bit 0.
  lo_ = (lo_ >> 1) | (static_cast<uint64_t>(hi_ & 1) << 63);
  hi_ = static_cast<uint16_t>((hi_ >> 1) | (b << 15));
  uint16_t sync = 0;
  for (int i = 0; i < 16; ++i) sync |= static_cast<uint16_t>(kSync[i] << i);
  if (hi_ != sync) return;
  Timecode t;
  t.frames = getBits(lo_, 0, 4) + 10 * getBits(lo_, 8, 2);
  t.dropFrame = getBits(lo_, 10, 1) != 0;
  t.seconds = getBits(lo_, 16, 4) + 10 * getBits(lo_, 24, 3);
  t.minutes = getBits(lo_, 32, 4) + 10 * getBits(lo_, 40, 3);
  t.hours = getBits(lo_, 48, 4) + 10 * getBits(lo_, 56, 2);
  if (t.frames > 29 || t.seconds > 59 || t.minutes > 59 || t.hours > 23) return;  // not a real frame
  maxFrame_ = std::max(maxFrame_, t.frames);
  out_.push_back(t);
}

void LtcDecoder::edge(double interval) {
  // Long interval = a whole cell (bit 0); two short intervals = a bit 1.
  if (interval > period_ * 0.75) {
    if (interval < period_ * 1.5) period_ = period_ * 0.95 + interval * 0.05;
    else if (interval > period_ * 3) { halfPending_ = false; return; }  // silence / dropout
    halfPending_ = false;
    bit(0);
  } else if (interval > period_ * 0.25) {
    period_ = period_ * 0.95 + interval * 2 * 0.05;
    if (halfPending_) { halfPending_ = false; bit(1); }
    else halfPending_ = true;
  }
}

std::vector<Timecode> LtcDecoder::feed(const float* s, size_t n) {
  out_.clear();
  for (size_t i = 0; i < n; ++i) {
    sinceEdge_ += 1;
    // Zero crossings with a little hysteresis against noise.
    const bool lvl = level_ ? s[i] > -0.02f : s[i] > 0.02f;
    if (lvl != level_) {
      level_ = lvl;
      edge(sinceEdge_);
      sinceEdge_ = 0;
      // Re-learn the cell length quickly if the signal's speed changes a lot.
      if (period_ < 2 || period_ > rate_ / 20.0) period_ = rate_ / (30.0 * 80.0);
    }
  }
  return out_;
}

}  // namespace palantir::core
