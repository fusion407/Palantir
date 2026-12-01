// BPM clock: maps engine time (seconds) to a beat position. Supports tap
// tempo, BPM edits without a phase jump, nudging and bar resync.
#pragma once

#include <vector>

namespace palantir::core {

class Clock {
 public:
  double bpm() const { return bpm_; }
  double beatsAt(double time) const { return anchorBeats_ + (time - anchorTime_) * bpm_ / 60.0; }
  double timeAtBeat(double beat) const { return anchorTime_ + (beat - anchorBeats_) * 60.0 / bpm_; }

  // Changes tempo while keeping the current beat position continuous.
  void setBpm(double bpm, double now);
  // Tap tempo: averages the last few intervals; taps > 2 s apart start over.
  // Each tap also puts a beat boundary on the tap.
  void tap(double now);
  // Shifts the phase by a fraction of a beat (nudge earlier/later to line up with music).
  void nudge(double beats, double now);
  // Makes `now` the start of a bar (beat 0 of 4).
  void resync(double now);
  // Takes tempo and beat position from an external clock (Ableton Link) at `now`.
  void align(double bpm, double beats, double now);

  static constexpr double kMinBpm = 20, kMaxBpm = 400;

 private:
  void reanchor(double now, double beats) { anchorTime_ = now; anchorBeats_ = beats; }
  double bpm_ = 120, anchorTime_ = 0, anchorBeats_ = 0;
  std::vector<double> taps_;
};

}  // namespace palantir::core
