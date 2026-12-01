#include "core/clock.h"

#include <algorithm>
#include <cmath>

namespace palantir::core {

void Clock::align(double bpm, double beats, double now) {
  bpm_ = std::clamp(bpm, kMinBpm, kMaxBpm);
  reanchor(now, beats);
}

void Clock::setBpm(double bpm, double now) {
  const double b = beatsAt(now);
  bpm_ = std::clamp(bpm, kMinBpm, kMaxBpm);
  reanchor(now, b);
}

void Clock::tap(double now) {
  const double b = beatsAt(now);  // position under the old tempo
  if (!taps_.empty() && now - taps_.back() > 2.0) taps_.clear();
  taps_.push_back(now);
  if (taps_.size() > 5) taps_.erase(taps_.begin());
  if (taps_.size() >= 2) {
    const double avg = (taps_.back() - taps_.front()) / static_cast<double>(taps_.size() - 1);
    if (avg > 1e-3) bpm_ = std::clamp(60.0 / avg, kMinBpm, kMaxBpm);
  }
  // Snap the beat grid so this tap lands exactly on a beat.
  reanchor(now, std::round(b));
}

void Clock::nudge(double beats, double now) { reanchor(now, beatsAt(now) + beats); }

void Clock::resync(double now) {
  const double b = beatsAt(now);
  reanchor(now, std::floor(b / 4.0 + 0.5) * 4.0);
}

}  // namespace palantir::core
