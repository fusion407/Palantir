// M7a: crossfader A/B, solo, layer groups, MIDI clock following.
#include <cmath>
#include <filesystem>
#include <random>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "core/engine.h"
#include "core/midi_clock.h"
#include "core/paths.h"
#include "core/serialize.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
namespace fs = std::filesystem;

namespace {
bool near(double a, double b, double eps = 1e-3) { return std::abs(a - b) <= eps; }
}

TEST(crossfade_gains_and_curves) {
  CHECK(near(crossfadeGain(CrossfadeSide::A, CrossfadeCurve::Linear, 0), 1) && near(crossfadeGain(CrossfadeSide::A, CrossfadeCurve::Linear, 1), 0));
  CHECK(near(crossfadeGain(CrossfadeSide::B, CrossfadeCurve::Linear, 0.25f), 0.25));
  CHECK(near(crossfadeGain(CrossfadeSide::None, CrossfadeCurve::Linear, 0.9f), 1));
  // Constant power: A² + B² = 1 everywhere.
  for (float x = 0; x <= 1.001f; x += 0.1f) {
    const float a = crossfadeGain(CrossfadeSide::A, CrossfadeCurve::ConstantPower, x);
    const float b = crossfadeGain(CrossfadeSide::B, CrossfadeCurve::ConstantPower, x);
    CHECK(near(a * a + b * b, 1.0));
  }
}

TEST(layer_visibility_solo_groups_bypass_crossfader) {
  Engine e(makeDefaultComposition(3, 1));
  ModContext mod;
  auto vis = [&](int l) { return layerVisibility(e.composition(), e.composition().layers[static_cast<size_t>(l)], mod); };
  CHECK(near(vis(0), 1) && near(vis(1), 1));
  e.apply(cmd::SetLayerSolo{1, true});
  CHECK(near(vis(0), 0) && near(vis(1), 1) && near(vis(2), 0));
  e.apply(cmd::SetLayerSolo{1, false});
  CHECK(e.apply(cmd::GroupLayers{{0, 2}, "Backs"}));
  const LayerGroup& g = e.composition().groups[0];
  CHECK(e.composition().layers[0].group == g.id && e.composition().layers[2].group == g.id && e.composition().layers[1].group == 0);
  e.apply(cmd::SetParam{g.opacity.id, {0.5f, 0, 0, 0}});
  CHECK(near(vis(0), 0.5) && near(vis(1), 1));
  e.apply(cmd::SetGroupBypass{g.id, true});
  CHECK(near(vis(2), 0));
  e.apply(cmd::SetGroupBypass{e.composition().groups[0].id, false});
  e.apply(cmd::SetLayerCrossfade{1, CrossfadeSide::A});
  e.apply(cmd::SetCrossfadeCurve{CrossfadeCurve::Linear});
  e.apply(cmd::SetParam{e.composition().crossfader.id, {0.75f, 0, 0, 0}});
  CHECK(near(vis(1), 0.25));
  CHECK(resolveParam(e.composition(), "groups/1/opacity") != nullptr);
  CHECK(resolveParam(e.composition(), "composition/crossfader") != nullptr);
  CHECK(e.apply(cmd::RemoveGroup{e.composition().groups[0].id}));
  CHECK(e.composition().groups.empty() && e.composition().layers[0].group == 0);
  CHECK(!e.apply(cmd::SetLayerGroup{0, 12345}));
}

TEST(groups_and_crossfade_survive_save_and_load) {
  Engine e(makeDefaultComposition(3, 1));
  e.apply(cmd::GroupLayers{{1, 2}, "Front"});
  e.apply(cmd::SetParam{e.composition().groups[0].opacity.id, {0.3f, 0, 0, 0}});
  e.apply(cmd::SetLayerCrossfade{0, CrossfadeSide::B});
  e.apply(cmd::SetLayerSolo{2, true});
  e.apply(cmd::SetParam{e.composition().crossfader.id, {0.2f, 0, 0, 0}});
  const fs::path file = fs::temp_directory_path() / "palantir_test_groups.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  const Composition& c = f.comp;
  CHECK(c.groups.size() == 1 && c.groups[0].name == "Front" && near(c.groups[0].opacity.value[0], 0.3));
  CHECK(c.layers[1].group == c.groups[0].id && c.layers[2].group == c.groups[0].id && c.layers[0].group == 0);
  CHECK(c.layers[0].crossfade == CrossfadeSide::B && c.layers[2].solo && near(c.crossfader.value[0], 0.2));
  fs::remove(file);
}

TEST(midi_clock_follower_estimates_tempo_through_jitter) {
  MidiClockFollower f;
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> jitter(-0.002, 0.002);  // ±2 ms per pulse
  const double spp = 60.0 / (128.0 * 24.0);
  CHECK(!f.hasTempo());
  f.start(0);
  for (int i = 0; i < 96; ++i) f.pulse(i * spp + jitter(rng));
  CHECK(f.hasTempo() && f.running());
  CHECK(near(f.bpm(), 128.0, 0.3));
  CHECK(f.consumeStart() && !f.consumeStart());
  // Tempo change: after a full window of new pulses the estimate follows.
  const double t0 = 96 * spp, spp2 = 60.0 / (90.0 * 24.0);
  for (int i = 1; i <= 96; ++i) f.pulse(t0 + i * spp2);
  CHECK(near(f.bpm(), 90.0, 0.2));
  f.stop();
  CHECK(!f.running());
  f.pulse(t0 + 96 * spp2 + 2.0);  // a long gap restarts the estimate
  CHECK(!f.hasTempo());
}

TEST(rest_groups_solo_and_crossfade) {
  Engine engine(makeDefaultComposition(3, 1));
  api::ApiContext ctx;
  ctx.engine = &engine;
  ctx.apply = [&](const Command& c) { return engine.apply(c); };
  auto call = [&](const std::string& m, const std::string& path, const std::string& body = "") {
    api::HttpRequest r;
    r.method = m;
    r.path = path;
    r.body = body;
    return api::handleRequest(r, ctx);
  };
  CHECK(call("POST", "/api/v1/groups", R"({"layers":[1,2],"name":"Pair"})").status == 201);
  CHECK(call("PUT", "/api/v1/layers/3", R"({"solo":true,"crossfade":"b","group":1})").status == 200);
  const auto& l3 = engine.composition().layers[2];
  CHECK(l3.solo && l3.crossfade == CrossfadeSide::B && l3.group == engine.composition().groups[0].id);
  CHECK(call("PUT", "/api/v1/params/groups/1/opacity", R"({"value":0.4})").status == 200);
  CHECK(call("PUT", "/api/v1/groups/1", R"({"bypassed":true})").status == 200 && engine.composition().groups[0].bypassed);
  const auto s = nlohmann::json::parse(call("GET", "/api/v1/composition").body);
  CHECK(s["groups"].size() == 1 && s["layers"][2]["crossfade"] == "b" && s["layers"][2]["group"] == 1);
  CHECK(call("DELETE", "/api/v1/groups/1").status == 200 && engine.composition().groups.empty());
  CHECK(call("PUT", "/api/v1/layers/1", R"({"group":5})").status == 400);
}
