// Engine: owns the Composition and applies Commands. Every mutation goes
// through apply(), so UI, MIDI, OSC and the future REST API share one path
// and get undo/redo for free.
//
// Edit commands are undoable (snapshot-based; the model is small). Performance
// commands (trigger/clear) change only play state and are never undone —
// undo must not stop a playing clip mid-show.
#pragma once

#include <deque>
#include <string>
#include <variant>

#include "core/model.h"

namespace palantir::core {

namespace cmd {
// --- performance (not undoable) ---
struct TriggerClip { int layer, column; };
struct TriggerColumn { int column; };
struct ClearLayer { int layer; };
struct ClearAll {};
// --- edits (undoable) ---
struct AssignClip { int layer, column; ClipSource source; std::string name; };
struct RemoveClip { int layer, column; };
struct MoveClip { int fromLayer, fromColumn, toLayer, toColumn; };
struct SetLayerOpacity { int layer; float value; };
struct SetLayerBlend { int layer; BlendMode mode; };
struct SetLayerBypass { int layer; bool bypassed; };
struct SetMasterOpacity { float value; };
struct AddLayer {};
struct AddColumn {};
}  // namespace cmd

using Command = std::variant<cmd::TriggerClip, cmd::TriggerColumn, cmd::ClearLayer, cmd::ClearAll,
                             cmd::AssignClip, cmd::RemoveClip, cmd::MoveClip, cmd::SetLayerOpacity,
                             cmd::SetLayerBlend, cmd::SetLayerBypass, cmd::SetMasterOpacity, cmd::AddLayer,
                             cmd::AddColumn>;

class Engine {
 public:
  explicit Engine(Composition c) : comp_(std::move(c)) {}

  const Composition& composition() const { return comp_; }
  double time() const { return time_; }
  void setTime(double t) { time_ = t; }

  // Returns false if the command was invalid (bad index etc.).
  bool apply(const Command& c);
  bool undo();
  bool redo();
  bool canUndo() const { return !undo_.empty(); }
  bool canRedo() const { return !redo_.empty(); }
  // Increments on every successful apply/undo/redo; cheap change detection for views.
  uint64_t revision() const { return revision_; }

 private:
  struct Snapshot { Composition comp; std::string key; double at; };
  void pushUndo(const std::string& coalesceKey);
  void restoreKeepingPlayState(Composition from);

  Composition comp_;
  double time_ = 0;
  uint64_t revision_ = 0;
  std::deque<Snapshot> undo_, redo_;
  static constexpr size_t kMaxUndo = 200;
};

}  // namespace palantir::core
