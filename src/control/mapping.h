// Controller mappings: an input (MIDI note/CC, key, OSC address) bound to an
// action (trigger a clip/column, clear, tempo, or drive a parameter by path).
// Mapping sets belong to the controller rig, not the composition, so they are
// saved as presets on disk and are not part of undo.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace palantir::control {

enum class InputKind { MidiNote, MidiCC, Key, Osc };

struct Binding {
  InputKind kind = InputKind::MidiNote;
  int channel = -1;     // MIDI channel 0-15, -1 = any
  int number = 0;       // note / CC number, or key code
  std::string address;  // OSC address
  bool operator==(const Binding&) const = default;
};

enum class ActionKind { Param, TriggerClip, TriggerColumn, ClearLayer, ClearAll, TapTempo, Resync, NextColumn, PrevColumn, SelectDeck };

struct Action {
  ActionKind kind = ActionKind::TriggerClip;
  int layer = -1, column = -1;  // 0-based
  std::string param;            // core::paths address for ActionKind::Param
  bool operator==(const Action&) const = default;
};

// How a CC's value is read. Endless encoders send a change ("ticks") rather than
// a position, in one of three common encodings.
enum class CcMode {
  Absolute,        // 0..127 is the position
  RelativeTwos,    // two's complement: 1..63 = +1..+63, 127..65 = -1..-63 (Ableton / Arturia "relative 1")
  RelativeOffset,  // 64 = no change: 65.. = +1.., 63.. = -1.. (binary offset, "relative 2")
  RelativeSigned,  // sign bit: 1..63 = +1..+63, 65..127 = -1..-63 ("relative 3")
  Count
};
const char* ccModeName(CcMode m);   // "absolute", "relative-2s", ...
const char* ccModeLabel(CcMode m);  // "Absolute", "Relative (2's complement)", ...
// Ticks encoded by a relative CC value (0 for Absolute).
int relativeTicks(CcMode m, int value);

struct Mapping {
  Binding in;
  Action action;
  CcMode ccMode = CcMode::Absolute;  // MIDI CC only
  float step = 1.f / 128.f;          // relative: change of the normalized value per tick
};

// MIDI note velocities sent back to light pads (APC-style controllers use
// velocity as the LED colour).
struct FeedbackValues {
  int playing = 1, pending = 2, loaded = 5, empty = 0;
};

struct MappingSet {
  std::string name = "Untitled";
  FeedbackValues feedback;
  std::vector<Mapping> mappings;

  // Adds or replaces the mapping for `in`.
  void bind(const Binding& in, const Action& action);
  void remove(size_t index);
};

std::string describe(const Binding& b);   // e.g. "Note 36 ch1", "CC 48", "OSC /x/y"
std::string describe(const Action& a);    // e.g. "Trigger L2 C3", "layers/1/opacity"

bool saveMappings(const MappingSet& set, const std::filesystem::path& file, std::string& error);
bool loadMappings(MappingSet& set, const std::filesystem::path& file, std::string& error);

// Template for 8×8 pad controllers laid out like the APC mini:
// pads (notes 0-63, bottom-left = 0) → clips (row = layer, from the bottom),
// notes 64-71 → column triggers, notes 82-89 → clear layer (top row first),
// faders CC 48-55 → layer opacity 1-8, CC 56 → master, note 98 → tap tempo.
MappingSet makeGridTemplate();

}  // namespace palantir::control
