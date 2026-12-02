// M25: expression modifier, hue blending, media inside node graphs, camera modes.
#include <cmath>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "core/engine.h"
#include "core/expr.h"
#include "core/graph.h"
#include "core/media_relink.h"
#include "core/serialize.h"
#include "test.h"
#include "video/camera_io.h"

using namespace palantir;
using namespace palantir::core;
namespace fs = std::filesystem;

namespace {
bool near(double a, double b, double eps = 1e-4) { return std::abs(a - b) <= eps; }
double run(const std::string& src, double x = 0.5, double beat = 0, double bass = 0) {
  std::string err;
  auto e = Expr::compile(src, err);
  if (!e) { std::printf("  (compile error: %s)\n", err.c_str()); return -999; }
  ExprInputs in;
  in[ExprVar::X] = x;
  in[ExprVar::Beat] = beat;
  in[ExprVar::Bass] = bass;
  return e->eval(in);
}
}  // namespace

TEST(expression_language) {
  CHECK(near(run("1 + 2 * 3"), 7) && near(run("(1 + 2) * 3"), 9) && near(run("2 ^ 3 ^ 2"), 512));  // ^ is right-assoc
  CHECK(near(run("-2 ^ 2"), -4) && near(run("2 ^ -1"), 0.5) && near(run("7 % 3"), 1) && near(run("-1 % 3"), 2));
  CHECK(near(run("x * 2", 0.25), 0.5) && near(run("pi"), 3.14159265358979));
  CHECK(near(run("bass > 0.6 ? 1 : x", 0.3, 0, 0.7), 1) && near(run("bass > 0.6 ? 1 : x", 0.3, 0, 0.2), 0.3));
  CHECK(near(run("x < 0.5 && !(x == 0.2) || 0", 0.3), 1) && near(run("1 != 1"), 0));
  CHECK(near(run("clamp(x * 3, 0, 1)", 0.5), 1) && near(run("mix(2, 4, 0.25)"), 2.5) && near(run("smoothstep(0, 1, 0.5)"), 0.5));
  CHECK(near(run("min(3, max(1, 2))"), 2) && near(run("fract(2.75)"), 0.75) && near(run("step(0.5, x)", 0.6), 1));
  CHECK(near(run("sin(beat * pi / 2)", 0, 1), 1));
  CHECK(near(run("1 / 0"), 0) && near(run("sqrt(-1)"), 0) && near(run("log(0)"), 0));  // never NaN or inf
  std::string err;
  CHECK(!Expr::compile("x +", err) && err.find("unexpected end") != std::string::npos);
  CHECK(!Expr::compile("foo(1)", err) && err.find("unknown function 'foo'") != std::string::npos);
  CHECK(!Expr::compile("clamp(1, 2)", err) && err.find("takes 3") != std::string::npos);
  CHECK(!Expr::compile("y * 2", err) && err.find("unknown name 'y'") != std::string::npos);
  CHECK(!Expr::compile("(x", err) && err.find("expected ')'") != std::string::npos);
  CHECK(!Expr::compile("", err));
  CHECK(Expr::cached("x * 0.5") == Expr::cached("x * 0.5"));  // compiled once
}

TEST(expression_modifier_on_a_param) {
  Param p = makeFloatParam(7, "x", "X", 0.4f, 0.f, 2.f);  // 0.4 of 0..2 = 0.2 normalized
  Modifier m = makeModifier(ModifierKind::Expression);
  CHECK(m.expr == "x");
  m.expr = "x * 2 + bass";
  p.modifiers.push_back(m);
  ModContext ctx;
  ctx.bands[0] = 0.1f;
  CHECK(near(evaluate1(p, ctx), 2 * (0.2 * 2 + 0.1), 1e-4));  // (0.4 + 0.1) of the range
  p.modifiers[0].expr = "x * 10";                             // clamped to the range
  CHECK(near(evaluate1(p, ctx), 2.0));
  p.modifiers[0].expr = "x *";  // a mistake: the value passes through
  CHECK(near(evaluate1(p, ctx), 0.4));
  // Saved, and the REST API checks the formula.
  Engine e(makeDefaultComposition(1, 1));
  const uint64_t op = e.composition().layers[0].opacity.id;
  p.modifiers[0].expr = "1 - x";
  CHECK(e.apply(cmd::SetModifiers{op, p.modifiers}));
  CHECK(near(evaluate1(e.composition().layers[0].opacity, {}), 0.0));  // opacity 1 -> 0
  const auto j = modifiersToJson(e.composition().layers[0].opacity.modifiers);
  CHECK(j[0]["kind"] == "Expression" && j[0]["expr"] == "1 - x" && modifiersFromJson(j)[0].expr == "1 - x");
  api::ApiContext ctx2;
  ctx2.engine = &e;
  ctx2.apply = [&](const Command& c) { return e.apply(c); };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/params/layers/1/opacity/modifiers";
  r.body = R"([{"kind":"Expression","expr":"x * (0.5 +"}])";
  const auto bad = api::handleRequest(r, ctx2);
  CHECK(bad.status == 400 && bad.body.find("expr") != std::string::npos);
  r.body = R"([{"kind":"Expression","expr":"x * 0.5"}])";
  CHECK(api::handleRequest(r, ctx2).status == 200 && e.composition().layers[0].opacity.modifiers[0].expr == "x * 0.5");
}

TEST(hue_blend_goes_round_the_colour_wheel) {
  float hsv[3], rgb[3];
  const float red[3] = {1, 0, 0}, cyan[3] = {0, 1, 1};
  rgbToHsv(red, hsv);
  CHECK(near(hsv[0], 0) && near(hsv[1], 1) && near(hsv[2], 1));
  rgbToHsv(cyan, hsv);
  CHECK(near(hsv[0], 0.5));
  const float h[3] = {1.f / 3, 1, 1};  // green
  hsvToRgb(h, rgb);
  CHECK(near(rgb[0], 0) && near(rgb[1], 1) && near(rgb[2], 0));

  Param p;
  p.id = 9;
  p.type = ParamType::Color;
  p.phase.kind = PhaseKind::Timeline;
  p.phase.shape = Shape::RampUp;
  p.phase.seconds = 1.f;
  p.phase.fromV = {1, 0, 0, 1};  // red
  p.phase.toV = {0, 0, 1, 1};    // blue
  ModContext ctx;
  ctx.time = 0.5;  // half way
  float out[4];
  evaluate(p, ctx, out);
  CHECK(near(out[0], 0.5) && near(out[1], 0) && near(out[2], 0.5));  // RGB: a dull purple
  p.phase.hueBlend = true;
  evaluate(p, ctx, out);
  CHECK(near(out[0], 1) && near(out[1], 0) && near(out[2], 1));  // hue: red -> magenta -> blue (the short way)
  p.phase.toV = {0, 1, 0, 1};  // red -> green: through yellow
  evaluate(p, ctx, out);
  CHECK(near(out[0], 1) && near(out[1], 1) && near(out[2], 0));
  p.phase.fromV = {0.5f, 0.5f, 0.5f, 1};  // grey -> green: hue stays green, saturation rises
  evaluate(p, ctx, out);
  CHECK(out[1] > out[0] && near(out[0], out[2]));
  // Over REST, and saved with the composition.
  Engine e(makeDefaultComposition(1, 1));
  api::ApiContext ctx2;
  ctx2.engine = &e;
  ctx2.apply = [&](const Command& c) { return e.apply(c); };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/params/composition/master/phase";
  r.body = R"({"blend":"hue"})";
  CHECK(api::handleRequest(r, ctx2).status == 200 && e.composition().master.phase.hueBlend);
  r.body = R"({"blend":"hsv"})";
  CHECK(api::handleRequest(r, ctx2).status == 400);
  const fs::path file = fs::temp_directory_path() / "palantir_test_hue.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err) && f.comp.master.phase.hueBlend);
  fs::remove(file);
}

TEST(missing_media_inside_node_graphs) {
  const fs::path root = fs::temp_directory_path() / "palantir_graph_relink";
  fs::remove_all(root);
  fs::create_directories(root / "graphs");
  fs::create_directories(root / "new pictures");
  std::ofstream(root / "new pictures" / "logo.png") << "x";
  std::ofstream(root / "new pictures" / "inner.pgraph") << "x";  // a sub-graph that moved too
  // A graph with an image node and a sub-graph node, both pointing where nothing is.
  graph::Graph g = graph::makeStarterGraph(false);
  g.add("image").file = "../old pictures/logo.png";
  g.add("subgraph").file = "inner.pgraph";
  const fs::path gf = root / "graphs" / "show.pgraph";
  std::string err;
  CHECK(graph::saveGraph(g, gf, err));
  Composition c = makeDefaultComposition(1, 1);
  Clip cl;
  cl.id = c.newId();
  cl.source = {SourceKind::Generator, gf};
  cl.speed = makeFloatParam(c.newId(), "speed", "Speed", 1.f, 0.f, 4.f);
  c.layers[0].clips[0] = cl;
  auto missing = findMissingMedia(c);
  CHECK(missing.size() == 2);
  for (auto& m : missing) CHECK(m.graphs.size() == 1 && m.graphs[0] == gf && m.clips == 0);
  // Search a folder and relink: the graph file is rewritten with paths relative to it.
  std::vector<fs::path> paths;
  for (auto& m : missing) paths.push_back(m.path);
  const auto found = searchFolder(paths, root / "new pictures");
  CHECK(found.size() == 2);
  CHECK(relinkGraphFiles(c, found, &err) == 2);
  graph::Graph back;
  CHECK(graph::loadGraph(gf, back, err));
  int fixed = 0;
  for (auto& n : back.nodes)
    if (!n.file.empty()) fixed += fs::exists(graph::resolveNodeFile(gf, n.file));
  CHECK(fixed == 2);
  CHECK(findMissingMedia(c).empty());
  fs::remove_all(root);
}

TEST(camera_mode_choice) {
  CHECK(video::describe(video::CameraMode{}) == "Automatic");
  CHECK(video::describe(video::CameraMode{1280, 720, 30}) == "1280x720 @ 30");
  video::setCameraMode("Test cam", {640, 480, 15});
  CHECK(video::cameraMode("Test cam") == (video::CameraMode{640, 480, 15}));
  bool listed = false;
  for (auto& [dev, m] : video::cameraModes()) listed |= dev == "Test cam";
  CHECK(listed);
  video::setCameraMode("Test cam", {});  // back to automatic: forgotten
  CHECK(video::cameraMode("Test cam").automatic());
  CHECK(!video::cameraStatus("Test cam").open);  // nothing has it open
}
