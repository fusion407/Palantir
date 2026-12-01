// Ableton Link: shares tempo and beat phase with other Link apps on the
// local network (DAWs, DJ software, other VJ tools). While enabled, the Link
// session is the clock: Palantir follows its tempo and phase, and local tempo
// changes (typed BPM, tap, MIDI clock) are pushed to the session.
//
// Link is GPLv2+ (github.com/Ableton/link); see the README's Licence section.
#pragma once

#include <memory>

namespace palantir::sync {

class LinkSync {
 public:
  static constexpr double kQuantum = 4;  // beats per bar, for phase alignment

  explicit LinkSync(double bpm = 120);
  ~LinkSync();
  LinkSync(const LinkSync&) = delete;
  LinkSync& operator=(const LinkSync&) = delete;

  void enable(bool on);
  bool enabled() const;
  int peers() const;

  struct State {
    double bpm = 120;
    double beats = 0;  // beat position now, phase-aligned to the session (bar = kQuantum beats)
  };
  // Call once a frame. `localBpm` is Palantir's tempo: if it changed since the
  // last call (the user set it), it is sent to the session first. Returns the
  // session's tempo and beat position now.
  State update(double localBpm);
  // Sets the session tempo now (also what update() does for local changes).
  void setTempo(double bpm);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace palantir::sync
