// Engine: owns the Composition, the BPM clock and pending quantized triggers,
// and applies Commands. Every mutation goes through apply(), so UI, MIDI, OSC
// and the future REST API share one path and get undo/redo for free.
//
// Edit commands are undoable (snapshot-based; the model is small). Performance
// commands (trigger/clear/tempo) change only play state and are never undone —
// undo must not stop a playing clip mid-show.
#pragma once

#include <deque>
#include <string>
#include <variant>
#include <vector>

#include "core/clock.h"
#include "core/model.h"

namespace palantir::core {

// Addresses an object that owns an effect chain.
struct Target {
  enum class Kind { Composition, Layer, Clip } kind = Kind::Composition;
  int layer = -1, column = -1;
  static Target composition() { return {}; }
  static Target ofLayer(int l) { return {Kind::Layer, l, -1}; }
  static Target ofClip(int l, int c) { return {Kind::Clip, l, c}; }
  bool operator==(const Target&) const = default;
};

namespace cmd {
// --- performance (not undoable) ---
struct TriggerClip { int layer, column; };
struct TriggerColumn { int column; };
struct ClearLayer { int layer; };
struct ClearAll {};
struct SetBpm { double bpm; };
struct TapTempo {};
struct NudgeBeats { double beats; };
struct Resync {};
struct NextColumn {};   // trigger the column after the last one triggered
struct PrevColumn {};
struct JumpToCue { int layer, column, slot; };  // play the clip from a cue point
// --- edits (undoable) ---
struct AssignClip { int layer, column; ClipSource source; std::string name; };
struct RemoveClip { int layer, column; };
struct MoveClip { int fromLayer, fromColumn, toLayer, toColumn; };
struct SetLayerOpacity { int layer; float value; };
struct SetLayerBlend { int layer; BlendMode mode; };
// An FFGL mixer plugin as the layer's blend mode; an empty path goes back to the built-in mode.
struct SetLayerBlendPlugin { int layer; std::filesystem::path plugin; };
struct SetLayerBypass { int layer; bool bypassed; };
struct SetMasterOpacity { float value; };
struct AddLayer {};
struct AddColumn {};
struct SetParam { uint64_t param; float value[4]; };
struct SetPhase { uint64_t param; PhaseSource phase; };
struct SetModifiers { uint64_t param; std::vector<Modifier> modifiers; };  // replaces the stack
struct AddEffect { Target target; std::filesystem::path path; };
struct RemoveEffect { uint64_t effect; };
struct MoveEffect { uint64_t effect; int delta; };
struct SetEffectBypass { uint64_t effect; bool bypassed; };
struct SetQuantize { Quantize quantize; };
struct SetClipPlayMode { int layer, column; PlayMode mode; };
struct SetClipReverse { int layer, column; bool reverse; };
struct SetCue { int layer, column, slot; double seconds; };
struct SyncClock { double bpm, beats; };
// Points clips and effects that use an old file at a new one (missing media).
struct RelinkMedia { std::map<std::filesystem::path, std::filesystem::path> map; };  // external clock (Ableton Link): tempo and beat position now
struct SetClipChase { int layer, column; bool enabled; Timecode start; };  // follow LTC from `start`  // seconds < 0 clears the cue
struct SetLayerTransition { int layer; float seconds; };
struct SetLayerTransitionStyle { int layer; TransitionStyle style; };
// An FFGL mixer as the layer's transition (empty path = back to transitionStyle). Must be a mixer.
struct SetLayerTransitionPlugin { int layer; std::filesystem::path plugin; };
// A clip's own transition (time and style), used instead of its layer's when `own`.
struct SetClipTransition { int layer, column; bool own; float seconds; TransitionStyle style; std::filesystem::path plugin = {}; };
struct SetAutopilot { int layer; Autopilot autopilot; };
struct SetOutput { OutputSetup output; };
struct SetLayerSolo { int layer; bool solo; };
struct SetLayerCrossfade { int layer; CrossfadeSide side; };
struct SetCrossfadeCurve { CrossfadeCurve curve; };
struct GroupLayers { std::vector<int> layers; std::string name; };  // new group from layers
struct SetLayerGroup { int layer; uint64_t group; };                // 0 = ungroup
struct SetGroupBypass { uint64_t group; bool bypassed; };
struct RemoveGroup { uint64_t group; };
struct AddDeck { std::string name; };          // adds an empty deck (same column count) and switches to it
struct SelectDeck { int deck; };               // playing clips keep playing (held) until replaced
struct RenameDeck { int deck; std::string name; };
struct RemoveDeck { int deck; };
struct SetTimecodeCues { std::vector<TimecodeCue> cues; };
// A source file (graph, ISF) changed: rebuild the params of every clip/effect using it, keeping values by name.
struct RefreshSourceParams { std::filesystem::path path; };  // replaces the whole advanced-output setup; ids of 0 are assigned
}  // namespace cmd

using Command = std::variant<cmd::TriggerClip, cmd::TriggerColumn, cmd::ClearLayer, cmd::ClearAll, cmd::SetBpm,
                             cmd::TapTempo, cmd::NudgeBeats, cmd::Resync, cmd::NextColumn, cmd::PrevColumn,
                             cmd::JumpToCue, cmd::AssignClip, cmd::RemoveClip,
                             cmd::MoveClip, cmd::SetLayerOpacity, cmd::SetLayerBlend, cmd::SetLayerBypass,
                             cmd::SetMasterOpacity, cmd::AddLayer, cmd::AddColumn, cmd::SetParam, cmd::SetPhase,
                             cmd::AddEffect, cmd::RemoveEffect, cmd::MoveEffect, cmd::SetEffectBypass,
                             cmd::SetQuantize, cmd::SetClipPlayMode, cmd::SetClipReverse, cmd::SetCue,
                             cmd::SetLayerTransition, cmd::SetAutopilot, cmd::SetOutput, cmd::SetLayerSolo,
                             cmd::SetLayerCrossfade, cmd::SetCrossfadeCurve, cmd::GroupLayers, cmd::SetLayerGroup,
                             cmd::SetGroupBypass, cmd::RemoveGroup, cmd::AddDeck, cmd::SelectDeck,
                             cmd::RenameDeck, cmd::RemoveDeck, cmd::SetTimecodeCues,
                             cmd::RefreshSourceParams, cmd::SetClipChase, cmd::SyncClock, cmd::RelinkMedia, cmd::SetModifiers, cmd::SetLayerTransitionStyle, cmd::SetClipTransition, cmd::SetLayerBlendPlugin, cmd::SetLayerTransitionPlugin>;

struct PendingTrigger {
  int layer, column;  // column-wide trigger when layer == -1
  double atBeat;
};

class Engine {
 public:
  explicit Engine(Composition c) : comp_(std::move(c)) {}

  const Composition& composition() const { return comp_; }
  const Clock& clock() const { return clock_; }
  double time() const { return time_; }
  double beats() const { return clock_.beatsAt(time_); }
  const std::vector<PendingTrigger>& pending() const { return pending_; }
  int lastColumn() const { return lastColumn_; }

  // Advances engine time and fires quantized triggers that are due.
  void tick(double now);
  void setTime(double t) { time_ = t; }  // without firing (tests, setup)

  // Returns false if the command was invalid (bad index etc.).
  bool apply(const Command& c);
  bool undo();
  bool redo();
  bool canUndo() const { return !undo_.empty(); }
  bool canRedo() const { return !redo_.empty(); }
  // Increments on every successful apply/undo/redo; cheap change detection for views.
  uint64_t revision() const { return revision_; }
  // Increments only on edits (undoable changes, undo, redo): drives the "unsaved" marker.
  uint64_t editRevision() const { return editRevision_; }

  const Param* findParam(uint64_t id) const;
  const Effect* findEffect(uint64_t id) const;
  const std::vector<Effect>* effectsOf(const Target& t) const;

 private:
  struct Snapshot { Composition comp; std::string key; double at; };
  void pushUndo(const std::string& coalesceKey);
  void restoreKeepingPlayState(Composition from);
  bool startClip(int layer, int column, double at, double offset = 0);
  bool startColumn(int column, double at);
  bool queueOrRun(int layer, int column);
  void runAutopilot(double now);
  void switchDeck(int deck);
  int stepColumn(int delta) const;
  Param* findParamMut(uint64_t id);
  std::vector<Effect>* effectsOfMut(const Target& t);
  std::vector<Effect>* chainContaining(uint64_t effectId, size_t& index);

  Composition comp_;
  Clock clock_;
  double time_ = 0;
  uint64_t revision_ = 0, editRevision_ = 0;
  std::vector<PendingTrigger> pending_;
  int lastColumn_ = -1;
  uint64_t rng_ = 0x2545F4914F6CDD1Dull;
  std::deque<Snapshot> undo_, redo_;
  static constexpr size_t kMaxUndo = 200;
};

}  // namespace palantir::core
