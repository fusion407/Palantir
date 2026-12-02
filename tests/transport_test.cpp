// M21: live transport - per-clip transitions and styles, play once & clear,
// restart-with-clip modulation, cue-point preloading.
#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "core/engine.h"
#include "core/serialize.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
namespace fs = std::filesystem;

namespace {
bool near(double a, double b, double eps = 1e-4) { return std::abs(a - b) <= eps; }

Composition twoClips() {
  Composition c = makeDefaultComposition(1, 3);
  for (int col = 0; col < 3; ++col) {
    Clip cl;
    cl.id = c.newId();
    cl.name = "clip" + std::to_string(col);
    cl.source = {SourceKind::Spout, "sender"};
    cl.speed = makeFloatParam(c.newId(), "speed", "Speed", 1.f, 0.f, 4.f);
    c.layers[0].clips[static_cast<size_t>(col)] = cl;
  }
  return c;
}
}  // namespace

TEST(transition_clip_override_and_styles) {
  Engine e(twoClips());
  // Layer: 0.5 s crossfade. Column 2's clip: its own 1.5 s wipe. Column 3's clip: its own cut.
  CHECK(e.apply(cmd::SetLayerTransition{0, 0.5f}));
  CHECK(e.apply(cmd::SetLayerTransitionStyle{0, TransitionStyle::Dip}));
  CHECK(!e.apply(cmd::SetLayerTransitionStyle{0, TransitionStyle::Dip}));  // no change
  CHECK(e.apply(cmd::SetClipTransition{0, 1, true, 1.5f, TransitionStyle::Wipe}));
  CHECK(e.apply(cmd::SetClipTransition{0, 2, true, 0.f, TransitionStyle::Crossfade}));
  CHECK(!e.apply(cmd::SetClipTransition{1, 0, true, 1.f, TransitionStyle::Wipe}));  // no such layer
  e.setTime(1.0);
  CHECK(e.apply(cmd::TriggerClip{0, 0}));
  const Layer& l = e.composition().layers[0];
  CHECK(l.prevColumn == -1);  // nothing was playing: no transition
  e.setTime(2.0);
  CHECK(e.apply(cmd::TriggerClip{0, 1}));  // into the clip with its own wipe
  CHECK(l.prevColumn == 0 && near(l.transitionStart, 2.0) && near(l.fadeSeconds, 1.5) && l.fadeStyle == TransitionStyle::Wipe);
  e.setTime(3.0);
  CHECK(e.apply(cmd::TriggerClip{0, 0}));  // back: the layer's 0.5 s dip
  CHECK(l.prevColumn == 1 && near(l.fadeSeconds, 0.5) && l.fadeStyle == TransitionStyle::Dip);
  e.setTime(4.0);
  CHECK(e.apply(cmd::TriggerClip{0, 2}));  // into the clip whose own transition is a cut
  CHECK(l.prevColumn == -1 && l.transitionStart < 0);
  // Undo keeps what is playing, including a running fade.
  e.setTime(5.0);
  CHECK(e.apply(cmd::TriggerClip{0, 1}));
  CHECK(e.apply(cmd::SetLayerOpacity{0, 0.5f}));
  CHECK(e.undo());
  CHECK(e.composition().layers[0].activeColumn == 1 && e.composition().layers[0].prevColumn == 2);
  CHECK(near(e.composition().layers[0].fadeSeconds, 1.5) && e.composition().layers[0].fadeStyle == TransitionStyle::Wipe);
}

TEST(play_once_and_clear_frames) {
  // Frame mapping is the same as once & hold: the last frame at and after the end.
  CHECK(movieFrame(PlayMode::OnceClear, 0.0, 10, 10.0, 0) == 0);
  CHECK(movieFrame(PlayMode::OnceClear, 0.55, 10, 10.0, 0) == 5);
  CHECK(movieFrame(PlayMode::OnceClear, 5.0, 10, 10.0, 0) == 9);
  CHECK(std::string(playModeName(PlayMode::OnceClear)) == "Play once & clear");
}

TEST(restart_with_clip_uses_clip_time) {
  Param p = makeFloatParam(5, "x", "X", 0.f, 0.f, 1.f);
  p.phase.kind = PhaseKind::Timeline;
  p.phase.shape = Shape::RampUp;
  p.phase.seconds = 10.f;
  ModContext ctx;
  ctx.time = 7.0;       // global
  ctx.clipTime = 2.0;   // the clip was fired 2 s ago
  CHECK(near(evaluate1(p, ctx), 0.7));  // flag off: global time
  p.phase.clipTime = true;
  CHECK(near(evaluate1(p, ctx), 0.2));  // flag on: clip time
  ctx.clipTime = -1;                    // outside a clip (layer / composition): global time
  CHECK(near(evaluate1(p, ctx), 0.7));
  // BPM counts beats since the clip was fired.
  p.phase.kind = PhaseKind::Bpm;
  p.phase.beats = 4.f;
  ctx.beats = 13.0;
  ctx.clipBeats = 1.0;
  CHECK(near(evaluate1(p, ctx), 0.25));
}

TEST(transport_files_and_rest) {
  Engine e(twoClips());
  CHECK(e.apply(cmd::SetLayerTransitionStyle{0, TransitionStyle::Additive}));
  CHECK(e.apply(cmd::SetClipTransition{0, 1, true, 2.f, TransitionStyle::Wipe}));
  CHECK(e.apply(cmd::SetClipPlayMode{0, 1, PlayMode::OnceClear}));
  PhaseSource ph = e.composition().clipAt(0, 1)->speed.phase;
  ph.kind = PhaseKind::Timeline;
  ph.clipTime = true;
  CHECK(e.apply(cmd::SetPhase{e.composition().clipAt(0, 1)->speed.id, ph}));
  const fs::path file = fs::temp_directory_path() / "palantir_test_transport.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  const Clip* c = f.comp.clipAt(0, 1);
  CHECK(f.comp.layers[0].transitionStyle == TransitionStyle::Additive);
  CHECK(c && c->ownTransition && near(c->transitionSeconds, 2) && c->transitionStyle == TransitionStyle::Wipe);
  CHECK(c->playMode == PlayMode::OnceClear && c->speed.phase.clipTime);
  fs::remove(file);
  // REST.
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& cm) { return e.apply(cm); };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/layers/1";
  r.body = R"({"transitionStyle":"wipe"})";
  CHECK(api::handleRequest(r, ctx).status == 200 && e.composition().layers[0].transitionStyle == TransitionStyle::Wipe);
  r.body = R"({"transitionStyle":"spin"})";
  CHECK(api::handleRequest(r, ctx).status == 400);
  r.path = "/api/v1/layers/1/clips/3/transport";
  r.body = R"({"playMode":"once-clear","transition":{"seconds":0.25,"style":"dip"}})";
  CHECK(api::handleRequest(r, ctx).status == 200);
  const Clip* c3 = e.composition().clipAt(0, 2);
  CHECK(c3->playMode == PlayMode::OnceClear && c3->ownTransition && near(c3->transitionSeconds, 0.25) && c3->transitionStyle == TransitionStyle::Dip);
  r.body = R"({"transition":null})";
  CHECK(api::handleRequest(r, ctx).status == 200 && !e.composition().clipAt(0, 2)->ownTransition);
  r.path = "/api/v1/params/layers/1/clips/2/speed/phase";
  r.body = R"({"restartWithClip":false})";
  CHECK(api::handleRequest(r, ctx).status == 200 && !e.composition().clipAt(0, 1)->speed.phase.clipTime);
  r.method = "GET";
  r.path = "/api/v1/composition";
  const auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  CHECK(j["layers"][0]["transitionStyle"] == "wipe" && j["layers"][0]["clips"][1]["transition"]["style"] == "wipe");
  CHECK(j["layers"][0]["clips"][0]["transition"].is_null() && j["layers"][0]["clips"][1]["playMode"] == "once-clear");
}
