// Follows an external MIDI clock (24 pulses per quarter note, Start/Stop/
// Continue) and estimates its tempo from pulse timing.
#pragma once

#include <deque>

namespace palantir::core {

class MidiClockFollower {
 public:
  void pulse(double t);  // 0xF8 timing clock at time t (seconds)
  void start(double t);  // 0xFA
  void cont(double t);   // 0xFB
  void stop();           // 0xFC

  bool running() const { return running_; }
  bool hasTempo() const { return pulses_.size() >= 12; }  // half a beat of pulses
  double bpm() const;
  // True once after a Start message (the caller resyncs its beat grid to it).
  bool consumeStart() { const bool s = startPending_; startPending_ = false; return s; }

 private:
  std::deque<double> pulses_;
  bool running_ = false, startPending_ = false;
  static constexpr size_t kWindow = 96;  // 4 beats of pulses
};

}  // namespace palantir::core
