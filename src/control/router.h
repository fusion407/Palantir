// Router: turns controller input into engine Commands, runs MIDI/OSC learn,
// and computes feedback (pad LEDs over MIDI, state over OSC) from engine state.
//
// Built-in OSC address space (port configurable, values normalized 0..1):
//   /palantir/<param path> f              set a parameter (see core/paths.h)
//   /palantir/layers/N/clips/M/connect    trigger a clip       (N, M 1-based)
//   /palantir/columns/M/connect           trigger a column
//   /palantir/layers/N/clear  /palantir/clear
//   /palantir/next  /palantir/prev        next / previous column
//   /palantir/tempo/tap  /palantir/tempo/resync  /palantir/tempo/bpm f
// Feedback sent: /palantir/<param path> f, /palantir/layers/N/clips/M/connected i,
//   /palantir/tempo/bpm f, /palantir/tempo/beat i.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "control/mapping.h"
#include "control/osc.h"
#include "core/engine.h"

namespace palantir::control {

struct Event {
  InputKind kind = InputKind::MidiNote;
  int channel = 0;      // MIDI channel 0-15
  int number = 0;       // note / CC / key code
  float value = 0.f;    // 0..1 (note velocity, CC value, key down = 1 / up = 0)
  std::string address;  // OSC
  std::vector<OscArg> args;
};

struct MidiMessage {
  uint8_t status, data1, data2;
  bool operator==(const MidiMessage&) const = default;
};

class Router {
 public:
  MappingSet& mappings() { return set_; }
  const MappingSet& mappings() const { return set_; }
  void setMappings(MappingSet s) { set_ = std::move(s); resetFeedback(); }

  // Learn: while enabled, the UI picks a target; the next input binds to it.
  bool learnMode = false;
  void armLearn(const Action& a) { learnTarget_ = a; }
  void cancelLearn() { learnTarget_.reset(); }
  const std::optional<Action>& learnTarget() const { return learnTarget_; }
  const std::string& lastLearned() const { return lastLearned_; }
  // True when the mapping set changed since the last call (for autosave).
  bool consumeChanged() { const bool c = changed_; changed_ = false; return c; }
  // Call after editing mappings() directly (UI delete, preset load).
  void touch() { changed_ = true; resetFeedback(); }

  // Handles one input. Appends commands; returns true if anything matched (or learned).
  bool handle(const Event& e, const core::Engine& engine, std::vector<core::Command>& out);

  // Feedback: only messages whose value changed since they were last sent.
  void midiFeedback(const core::Engine& engine, std::vector<MidiMessage>& out);
  void oscFeedback(const core::Engine& engine, std::vector<OscMessage>& out);
  void resetFeedback() { sentMidi_.clear(); sentOsc_.clear(); }

 private:
  bool handleBuiltinOsc(const Event& e, const core::Engine& engine, std::vector<core::Command>& out);
  bool fire(const Mapping& m, const Event& e, const core::Engine& engine, std::vector<core::Command>& out);

  MappingSet set_;
  std::optional<Action> learnTarget_;
  std::string lastLearned_;
  bool changed_ = false;
  std::map<uint32_t, uint8_t> sentMidi_;      // (status<<8 | data1) -> data2
  std::map<std::string, float> sentOsc_;
  // Relative encoders: several ticks can arrive before the commands are applied, so the
  // last target is kept per param and continued from while the param still has the value
  // it had then (param id -> {value seen, target}).
  std::map<uint64_t, std::pair<float, float>> relative_;
};

}  // namespace palantir::control
