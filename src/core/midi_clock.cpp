#include "core/midi_clock.h"

#include <algorithm>

namespace palantir::core {

void MidiClockFollower::pulse(double t) {
  if (!pulses_.empty() && (t - pulses_.back() > 0.5 || t < pulses_.back())) pulses_.clear();  // clock stopped or jumped
  pulses_.push_back(t);
  while (pulses_.size() > kWindow) pulses_.pop_front();
}

void MidiClockFollower::start(double) {
  running_ = true;
  startPending_ = true;
}

void MidiClockFollower::cont(double) { running_ = true; }

void MidiClockFollower::stop() { running_ = false; }

double MidiClockFollower::bpm() const {
  if (pulses_.size() < 2) return 0;
  // Least-squares slope of pulse time vs. index: robust against per-pulse jitter.
  const double n = static_cast<double>(pulses_.size());
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (size_t i = 0; i < pulses_.size(); ++i) {
    const double x = static_cast<double>(i), y = pulses_[i] - pulses_.front();
    sx += x; sy += y; sxx += x * x; sxy += x * y;
  }
  const double slope = (n * sxy - sx * sy) / std::max(1e-12, n * sxx - sx * sx);  // seconds per pulse
  return slope > 0 ? 60.0 / (slope * 24.0) : 0;
}

}  // namespace palantir::core
