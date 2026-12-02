// FFGL mixer plugins as layer blend modes, and routing a layer group to an output slice.
#include <filesystem>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "core/engine.h"
#include "core/ffgl_meta.h"
#include "core/paths.h"
#include "core/serialize.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
namespace fs = std::filesystem;

TEST(ffgl_mixer_as_layer_blend) {
#ifdef PALANTIR_TEST_MIXER
  const fs::path mixer = PALANTIR_TEST_MIXER;
  FfglInfo info;
  std::string err;
  CHECK(queryFfgl(mixer, info, err));
  CHECK(info.type == ffgl::FF_MIXER && info.name == "Test Mixer" && info.params.size() == 1 && info.params[0].name == "Balance");

  Engine e(makeDefaultComposition(2, 1));
  CHECK(e.apply(cmd::SetLayerBlendPlugin{1, mixer}));
  CHECK(!e.apply(cmd::SetLayerBlendPlugin{1, mixer}));  // no change
  const Layer& l = e.composition().layers[1];
  CHECK(l.blendPlugin == mixer && l.blendParams.size() == 1 && l.blendParams[0].name == "Balance" && l.blendParams[0].value[0] == 0.5f);
  // Its parameter is a normal parameter: by path (OSC, MIDI, REST) and modulatable.
  const Param* bal = resolveParam(e.composition(), "layers/2/blend/Balance");
  CHECK(bal && bal->id == l.blendParams[0].id && e.findParam(bal->id) == bal);
  CHECK(e.apply(cmd::SetParam{bal->id, {0.25f, 0, 0, 0}}));
  // Effects and sources are refused as mixers; undo and clearing work.
  CHECK(!e.apply(cmd::SetLayerBlendPlugin{0, PALANTIR_TEST_PLUGIN}));
  CHECK(!e.apply(cmd::SetLayerBlendPlugin{0, "C:/no/such/mixer.dll"}));
  // Saved with the composition, parameter values included.
  const fs::path file = fs::temp_directory_path() / "palantir_test_mixer.palantir";
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  CHECK(f.comp.layers[1].blendPlugin == mixer && f.comp.layers[1].blendParams.size() == 1 && f.comp.layers[1].blendParams[0].value[0] == 0.25f);
  CHECK(warnings.empty());
  fs::remove(file);
  CHECK(e.apply(cmd::SetLayerBlendPlugin{1, {}}));
  CHECK(e.composition().layers[1].blendPlugin.empty() && e.composition().layers[1].blendParams.empty());
  CHECK(e.undo() && e.composition().layers[1].blendPlugin == mixer);
  // REST.
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& c) { return e.apply(c); };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/layers/1";
  r.body = nlohmann::json{{"blendPlugin", reinterpret_cast<const char*>(mixer.generic_u8string().c_str())}}.dump();
  CHECK(api::handleRequest(r, ctx).status == 200 && e.composition().layers[0].blendPlugin == mixer);
  r.body = R"({"blendPlugin":"C:/no/such.dll"})";
  CHECK(api::handleRequest(r, ctx).status == 400);
  r.body = R"({"blendPlugin":null})";
  CHECK(api::handleRequest(r, ctx).status == 200 && e.composition().layers[0].blendPlugin.empty());
  r.method = "GET";
  r.path = "/api/v1/composition";
  const auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  CHECK(j["layers"][0]["blendPlugin"].is_null() && j["layers"][1]["blendPlugin"].is_string());
#else
  std::printf("  (skipped: no test mixer plugin on this platform)\n");
#endif
}

TEST(slice_routes_a_layer_group) {
  Engine e(makeDefaultComposition(3, 1));
  CHECK(e.apply(cmd::GroupLayers{{0}, "Front"}));
  CHECK(e.apply(cmd::GroupLayers{{2}, "Back"}));
  const uint64_t g2 = e.composition().groups[1].id;
  CHECK(e.composition().layers[2].group == g2);
  OutputSetup o;
  Screen sc;
  sc.slices.push_back(Slice{});
  sc.slices[0].sourceGroup = g2;
  resetWarp(sc.slices[0], 1, 1);
  o.screens.push_back(sc);
  CHECK(e.apply(cmd::SetOutput{o}));
  // Saved by group, not by the id of this session: after loading it names the same group.
  const fs::path file = fs::temp_directory_path() / "palantir_test_group_route.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  CHECK(f.comp.groups.size() == 2 && f.comp.output.screens.size() == 1);
  CHECK(f.comp.output.screens[0].slices[0].sourceGroup == f.comp.groups[1].id);
  CHECK(f.comp.layers[2].group == f.comp.groups[1].id);
  fs::remove(file);
}
