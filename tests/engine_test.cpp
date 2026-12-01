#include "core/engine.h"
#include "test.h"

using namespace palantir::core;

namespace {
ClipSource gen(const char* p) { return {SourceKind::Generator, p}; }
}

TEST(trigger_column_starts_clips_and_stops_empty_layers) {
  Engine e(makeDefaultComposition(2, 3));
  CHECK(e.apply(cmd::AssignClip{0, 1, gen("a.fs"), ""}));
  CHECK(e.apply(cmd::AssignClip{1, 0, gen("b.fs"), ""}));
  CHECK(e.apply(cmd::TriggerClip{1, 0}));
  e.setTime(5);
  CHECK(e.apply(cmd::TriggerColumn{1}));
  CHECK(e.composition().layers[0].activeColumn == 1);
  CHECK(e.composition().layers[0].triggeredAt == 5);
  CHECK(e.composition().layers[1].activeColumn == -1);  // empty cell in column 1 stops layer 1
}

TEST(trigger_rejects_empty_cell_and_bad_index) {
  Engine e(makeDefaultComposition(1, 2));
  CHECK(!e.apply(cmd::TriggerClip{0, 0}));
  CHECK(!e.apply(cmd::TriggerClip{3, 0}));
  CHECK(!e.apply(cmd::TriggerColumn{9}));
  CHECK(!e.apply(cmd::AssignClip{0, 5, gen("x.fs"), ""}));
}

TEST(undo_restores_edits_but_not_play_state) {
  Engine e(makeDefaultComposition(1, 2));
  e.apply(cmd::AssignClip{0, 0, gen("a.fs"), ""});
  e.apply(cmd::TriggerClip{0, 0});
  e.apply(cmd::SetLayerBlend{0, BlendMode::Screen});
  CHECK(e.undo());
  CHECK(e.composition().layers[0].blend == BlendMode::Normal);
  CHECK(e.composition().layers[0].activeColumn == 0);  // still playing after undo
  CHECK(e.redo());
  CHECK(e.composition().layers[0].blend == BlendMode::Screen);
}

TEST(undo_of_assign_stops_layer_playing_that_clip) {
  Engine e(makeDefaultComposition(1, 1));
  e.apply(cmd::AssignClip{0, 0, gen("a.fs"), ""});
  e.apply(cmd::TriggerClip{0, 0});
  CHECK(e.undo());
  CHECK(!e.composition().clipAt(0, 0));
  // Undo never stops a playing clip mid-show: it keeps playing as a held clip.
  CHECK(e.composition().layers[0].activeColumn == kHeld);
  CHECK(e.composition().playingClip(e.composition().layers[0]) != nullptr);
}

TEST(opacity_drag_coalesces_into_one_undo_step) {
  Engine e(makeDefaultComposition(1, 1));
  for (int i = 1; i <= 10; ++i) {
    e.setTime(i * 0.016);
    e.apply(cmd::SetLayerOpacity{0, 1.f - i * 0.05f});
  }
  CHECK(e.composition().layers[0].opacity.value[0] < 0.51f);
  CHECK(e.undo());
  CHECK(e.composition().layers[0].opacity.value[0] == 1.f);
  CHECK(!e.canUndo());
}

TEST(move_clip_swaps_cells) {
  Engine e(makeDefaultComposition(2, 2));
  e.apply(cmd::AssignClip{0, 0, gen("a.fs"), ""});
  e.apply(cmd::AssignClip{1, 1, gen("b.fs"), ""});
  CHECK(e.apply(cmd::MoveClip{0, 0, 1, 1}));
  CHECK(e.composition().clipAt(1, 1)->name == "a");
  CHECK(e.composition().clipAt(0, 0)->name == "b");
}

TEST(add_layer_and_column_keep_grid_rectangular) {
  Engine e(makeDefaultComposition(1, 1));
  e.apply(cmd::AddColumn{});
  e.apply(cmd::AddLayer{});
  for (auto& l : e.composition().layers) CHECK(l.clips.size() == 2);
  CHECK(e.composition().layers.size() == 2);
}
