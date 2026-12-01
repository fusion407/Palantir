// Node graphs: model, file format, evaluation order, CPU values, and params on clips/effects.
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#include "core/engine.h"
#include "core/graph.h"
#include "core/serialize.h"
#include "core/sources.h"
#include "test.h"

using namespace palantir::core;
using namespace palantir::core::graph;
namespace fs = std::filesystem;

namespace {
bool near(float a, float b, float eps = 1e-4f) { return std::abs(a - b) < eps; }
fs::path tempGraph(const char* name) { return fs::temp_directory_path() / name; }
}  // namespace

TEST(graph_registry_and_ports) {
  CHECK(findDef("noise") && findDef("noise")->gpu);
  CHECK(findDef("lfo") && !findDef("lfo")->gpu);
  CHECK(!findDef("nope"));
  for (auto& d : nodeDefs()) {
    CHECK(!d.label.empty() && !d.category.empty());
    for (auto& p : d.inputs) CHECK(p.choices.empty() || p.type == PortType::Float);
  }
  Graph g;
  Node& n = g.add("noise");
  CHECK(near(n.input("scale"), 4.f));  // port default
  n.values["scale"] = 9;
  CHECK(near(g.node(n.id)->input("scale"), 9.f));
}

TEST(graph_connect_rules) {
  Graph g;
  const uint64_t t = g.add("time").id, noise = g.add("noise").id, blur = g.add("blur").id, out = g.add("output").id;
  const uint64_t shape = g.add("shape").id;
  std::string err;
  CHECK(g.connect(t, "seconds", noise, "time", &err));
  CHECK(!g.connect(t, "seconds", blur, "image", &err) && !err.empty());   // value -> texture
  CHECK(!g.connect(noise, "image", blur, "radius", &err));                // texture -> value
  CHECK(!g.connect(t, "seconds", shape, "kind", &err));                   // options are not connectable
  CHECK(!g.connect(noise, "bogus", blur, "image", &err));
  CHECK(g.connect(noise, "image", blur, "image"));
  CHECK(g.connect(blur, "image", out, "image"));
  CHECK(!g.connect(blur, "image", noise, "time", &err));  // type
  // A loop is refused...
  const uint64_t col = g.add("color").id;
  CHECK(g.connect(blur, "image", col, "image"));
  CHECK(!g.connect(col, "image", blur, "image", &err) && err.find("loop") != std::string::npos);
  // ...unless it goes through a Feedback node's input (previous frame).
  const uint64_t fb = g.add("feedback").id;
  CHECK(g.connect(fb, "image", blur, "image"));
  CHECK(g.connect(col, "image", fb, "image"));
  // Connecting into a linked input replaces the old link.
  CHECK(g.connect(noise, "image", blur, "image"));
  int into = 0;
  for (auto& l : g.links) into += l.toNode == blur && l.toPort == "image";
  CHECK(into == 1);
  g.remove(blur);
  for (auto& l : g.links) CHECK(l.fromNode != blur && l.toNode != blur);
}

TEST(graph_evaluation_order) {
  Graph g;
  std::string err;
  CHECK(evaluationOrder(g, err).empty() && !err.empty());  // no Output
  const uint64_t out = g.add("output").id, t = g.add("time").id, n = g.add("noise").id, c = g.add("color").id;
  const uint64_t unused = g.add("solid").id;
  g.connect(t, "seconds", n, "time");
  g.connect(n, "image", c, "image");
  g.connect(c, "image", out, "image");
  auto order = evaluationOrder(g, err);
  CHECK(err.empty() && order.size() == 4);
  auto pos = [&](uint64_t id) { return std::find(order.begin(), order.end(), id) - order.begin(); };
  CHECK(pos(t) < pos(n) && pos(n) < pos(c) && pos(c) < pos(out));
  CHECK(pos(unused) == static_cast<long long>(order.size()));  // not feeding the output: skipped
  // Feedback loop: color -> feedback -> color is fine, and every node in it still runs.
  const uint64_t fb = g.add("feedback").id, blend = g.add("blend").id;
  g.connect(c, "image", fb, "image");
  g.connect(fb, "image", blend, "a");
  g.connect(n, "image", blend, "b");
  g.connect(blend, "image", out, "image");
  order = evaluationOrder(g, err);
  CHECK(err.empty());
  CHECK(pos(fb) < pos(blend) && pos(blend) < static_cast<long long>(order.size()));
  CHECK(pos(c) < static_cast<long long>(order.size()));  // reached only through the feedback input
}

TEST(graph_file_round_trip) {
  Graph g = makeStarterGraph(false);
  const uint64_t pid = g.add("param", 10, 20).id;
  g.node(pid)->values["default"] = 0.25f;
  g.node(pid)->values["max"] = 2;
  const uint64_t m = g.add("math").id;
  g.connect(pid, "out", m, "a");
  const fs::path f = tempGraph("palantir_test_roundtrip.pgraph");
  std::string err;
  CHECK(saveGraph(g, f, err));
  Graph back;
  CHECK(loadGraph(f, back, err));
  CHECK(back == g);
  CHECK(back.nextId == g.nextId);
  // Broken files are refused with a message.
  std::ofstream(f) << R"({"format":"palantir-graph","nodes":[{"id":1,"type":"warp-drive"}]})";
  CHECK(!loadGraph(f, back, err) && err.find("warp-drive") != std::string::npos);
  std::ofstream(f) << R"({"format":"something-else"})";
  CHECK(!loadGraph(f, back, err));
  std::ofstream(f) << "not json";
  CHECK(!loadGraph(f, back, err));
  fs::remove(f);
}

TEST(graph_param_names_and_exposed_params) {
  Graph g = makeStarterGraph(true);
  CHECK(g.isEffect() && !makeStarterGraph(false).isEffect());
  const std::string first = g.add("param").name;
  const std::string second = g.add("param").name;
  CHECK(first == "param1" && second == "param2");
  g.nodes.back().values = {{"default", 3.f}, {"min", 1.f}, {"max", 5.f}};
  const auto ex = exposedParams(g);
  CHECK(ex.size() == 2 && ex[1].name == "param2" && near(ex[1].def, 3) && near(ex[1].min, 1) && near(ex[1].max, 5));
}

TEST(graph_value_evaluation) {
  Graph g;
  const uint64_t out = g.add("output").id, solid = g.add("solid").id;
  const uint64_t lfo = g.add("lfo").id, math = g.add("math").id, map = g.add("map").id, beat = g.add("beat").id;
  const uint64_t param = g.add("param").id, smooth = g.add("smooth").id, audio = g.add("audio").id, time = g.add("time").id;
  g.node(lfo)->values = {{"shape", 0.f}, {"beats", 4.f}, {"min", 10.f}, {"max", 20.f}};  // ramp up over 4 beats
  g.node(math)->values = {{"op", 2.f}};                                                  // multiply
  g.node(map)->values = {{"inMin", 0.f}, {"inMax", 1.f}, {"outMin", 100.f}, {"outMax", 200.f}};
  g.node(beat)->values = {{"beats", 2.f}};
  g.node(smooth)->values = {{"seconds", 1.f}};
  g.node(audio)->values = {{"band", 0.f}, {"gain", 2.f}};
  g.node(time)->values = {{"speed", 0.5f}};
  g.connect(lfo, "out", math, "a");
  g.connect(param, "out", math, "b");
  g.connect(beat, "phase", map, "in");
  g.connect(map, "out", smooth, "in");
  g.connect(math, "out", solid, "r");
  g.connect(smooth, "out", solid, "g");
  g.connect(audio, "level", solid, "b");
  g.connect(time, "seconds", solid, "a");
  g.connect(solid, "image", out, "image");
  std::string err;
  const auto order = evaluationOrder(g, err);
  CHECK(err.empty());

  ValueEvaluator ev;
  ModContext mod;
  mod.time = 10;
  mod.beats = 5;  // lfo phase 5/4 -> 0.25; beat phase (5/2) -> 0.5, count 2
  mod.bands[0] = 0.3f;
  ev.evaluate(g, order, mod, [](const std::string& name, float& v) { if (name == "param1") { v = 2; return true; } return false; });
  CHECK(near(ev.output(lfo, "out"), 12.5f));
  CHECK(near(ev.output(math, "out"), 25.f));         // 12.5 * param 2
  CHECK(near(ev.output(beat, "phase"), 0.5f) && near(ev.output(beat, "count"), 2.f));
  CHECK(near(ev.output(map, "out"), 150.f));
  CHECK(near(ev.output(smooth, "out"), 150.f));      // first frame: jumps to the target
  CHECK(near(ev.output(audio, "level"), 0.6f));
  CHECK(near(ev.output(time, "seconds"), 5.f));
  CHECK(near(ev.inputValue(g, *g.node(solid), "r"), 25.f));
  CHECK(near(ev.inputValue(g, *g.node(out), "image"), 0.f));  // no float there: harmless 0
  // One second later the beat phase is 0 -> target 100; smoothing (tau 1 s) moves 1 - 1/e of the way.
  mod.time = 11;
  mod.beats = 6;
  ev.evaluate(g, order, mod, {});
  CHECK(near(ev.output(map, "out"), 100.f));
  CHECK(near(ev.output(smooth, "out"), 150.f - 50.f * (1.f - std::exp(-1.f)), 1e-3f));
  CHECK(near(ev.output(math, "out"), 15.f * 0.5f));  // no lookup: the param's default (0.5)
  // Division by zero yields 0, not inf.
  g.node(math)->values["op"] = 3;
  g.disconnect(math, "b");
  g.node(math)->values["b"] = 0;
  ev.evaluate(g, order, mod, {});
  CHECK(ev.output(math, "out") == 0.f);
}

TEST(graph_params_on_clips_and_effects) {
  // An effect graph with two exposed params.
  Graph fx = makeStarterGraph(true);
  Node& amt = fx.add("param");
  amt.name = "amount";
  amt.values = {{"default", 0.4f}, {"min", 0.f}, {"max", 2.f}};
  const fs::path fxPath = tempGraph("palantir_test_fx.pgraph");
  const fs::path genPath = tempGraph("palantir_test_gen.pgraph");
  std::string err;
  CHECK(saveGraph(fx, fxPath, err));
  CHECK(saveGraph(makeStarterGraph(false), genPath, err));

  Engine e(makeDefaultComposition(1, 2));
  CHECK(!e.apply(cmd::AddEffect{Target::ofLayer(0), genPath}));  // a generator is not an effect
  CHECK(e.apply(cmd::AddEffect{Target::ofLayer(0), fxPath}));
  const Effect& eff = e.composition().layers[0].effects[0];
  CHECK(eff.name == "palantir_test_fx" && eff.params.size() == 1 && eff.params[0].name == "amount");
  CHECK(near(eff.params[0].value[0], 0.4f) && near(eff.params[0].max, 2.f));
  CHECK(e.apply(cmd::AssignClip{0, 1, {SourceKind::Generator, genPath}, ""}));
  CHECK(e.composition().clipAt(0, 1)->params.empty());

  // Edit the value, then the file gains a param and changes the range of the old one.
  const uint64_t pid = eff.params[0].id;
  float v[4] = {1.5f, 0, 0, 0};
  CHECK(e.apply(cmd::SetParam{pid, {v[0], v[1], v[2], v[3]}}));
  fx.nodes.back().values["max"] = 1.f;
  Node& extra = fx.add("param");
  extra.name = "speed";
  CHECK(saveGraph(fx, fxPath, err));
  CHECK(e.apply(cmd::RefreshSourceParams{fxPath}));
  const auto& params = e.composition().layers[0].effects[0].params;
  CHECK(params.size() == 2 && params[0].name == "amount" && params[1].name == "speed");
  CHECK(params[0].id == pid);                  // mappings keep working
  CHECK(near(params[0].value[0], 1.f));        // value kept, clamped into the new range
  CHECK(!e.apply(cmd::RefreshSourceParams{tempGraph("unused.pgraph")}));

  // Saved compositions rebuild graph params on load and restore values by name.
  CompositionFile file{e.composition(), 120};
  const fs::path compPath = tempGraph("palantir_test_graphs.palantir");
  CHECK(saveComposition(file, compPath, err));
  CompositionFile back;
  std::vector<std::string> warnings;
  CHECK(loadComposition(compPath, back, warnings, err));
  const auto& bp = back.comp.layers[0].effects[0].params;
  CHECK(bp.size() == 2 && near(bp[0].value[0], 1.f));
  for (auto& p : {fxPath, genPath, compPath}) fs::remove(p);
}

TEST(graph_bundled_examples_load) {
  const fs::path dir = fs::path(PALANTIR_SOURCE_DIR) / "graphs";
  int count = 0;
  for (auto& entry : fs::directory_iterator(dir)) {
    if (entry.path().extension() != ".pgraph") continue;
    Graph g;
    std::string err;
    CHECK(loadGraph(entry.path(), g, err));
    CHECK(!evaluationOrder(g, err).empty());
    ++count;
  }
  CHECK(count >= 2);
  Graph trails;
  std::string err;
  CHECK(loadGraph(dir / "fx-trails.pgraph", trails, err) && trails.isEffect());
  CHECK(exposedParams(trails).size() == 2);
}

// --- M10: image and sub-graph nodes ---

TEST(graph_subgraph_slots_and_node_files) {
  CHECK(subgraphPort(0) == "p1" && subgraphPort(5) == "p6");
  CHECK(subgraphSlot("p1") == 0 && subgraphSlot("p6") == 5);
  CHECK(subgraphSlot("p7") == -1 && subgraphSlot("image") == -1 && subgraphSlot("p") == -1);
  const NodeDef* sg = findDef("subgraph");
  CHECK(sg && sg->gpu && sg->category == "Graphs" && sg->input("image") && sg->input("p6") && sg->output("image"));
  CHECK(findDef("image") && findDef("image")->outputs.size() == 1);

  const fs::path base = fs::temp_directory_path() / "pal_graphs" / "main.pgraph";
  CHECK(resolveNodeFile(base, "") .empty());
  CHECK(resolveNodeFile(base, "pics/a.png") == (fs::temp_directory_path() / "pal_graphs" / "pics" / "a.png").lexically_normal());
  CHECK(resolveNodeFile(base, "../x.pgraph") == (fs::temp_directory_path() / "x.pgraph").lexically_normal());
  CHECK(relativeNodeFile(base, fs::temp_directory_path() / "pal_graphs" / "pics" / "a.png") == "pics/a.png");
  CHECK(relativeNodeFile(base, fs::temp_directory_path() / "x.pgraph") == "../x.pgraph");
  // The stored relative path resolves back to the chosen file.
  const fs::path chosen = fs::temp_directory_path() / "elsewhere" / "inner.pgraph";
  CHECK(resolveNodeFile(base, relativeNodeFile(base, chosen)) == chosen.lexically_normal());
}

TEST(graph_subgraph_files_info_and_connections) {
  const fs::path dir = fs::temp_directory_path() / "pal_subgraph_test";
  fs::create_directories(dir);
  // Inner effect graph with two params.
  Graph inner = makeStarterGraph(true);
  const uint64_t pa = inner.add("param").id;
  inner.node(pa)->name = "amount";
  inner.node(pa)->values = {{"default", 0.25f}, {"min", 0.f}, {"max", 2.f}};
  inner.add("param").id;  // "param2"
  std::string err;
  CHECK(saveGraph(inner, dir / "inner.pgraph", err));

  SubgraphInfo info = subgraphInfo(dir / "inner.pgraph");
  CHECK(info.ok && info.effect && info.params.size() == 2);
  CHECK(info.params[0].name == "amount" && near(info.params[0].def, 0.25f) && near(info.params[0].max, 2.f));
  CHECK(!subgraphInfo(dir / "missing.pgraph").ok && !subgraphInfo({}).ok);

  // Outer graph: Image -> Sub-graph(image) -> Output, a value into a slot; files survive a round trip.
  Graph outer;
  const uint64_t out = outer.add("output").id;
  const uint64_t img = outer.add("image").id;
  const uint64_t sg = outer.add("subgraph").id;
  const uint64_t k = outer.add("constant").id;
  outer.node(img)->file = "pics/photo.png";
  outer.node(sg)->file = "inner.pgraph";
  CHECK(outer.connect(img, "image", sg, "image"));
  CHECK(outer.connect(k, "out", sg, "p1"));
  CHECK(!outer.connect(k, "out", sg, "image"));  // value into a texture
  CHECK(outer.connect(sg, "image", out, "image"));
  CHECK(saveGraph(outer, dir / "outer.pgraph", err));
  Graph back;
  CHECK(loadGraph(dir / "outer.pgraph", back, err));
  CHECK(back == outer && back.node(sg)->file == "inner.pgraph");
  std::string e2;
  const auto order = evaluationOrder(back, e2);
  CHECK(order.size() == 4 && order.back() == out);
  CHECK(resolveNodeFile(dir / "outer.pgraph", back.node(sg)->file) == (dir / "inner.pgraph").lexically_normal());
  // Sub-graph params stay inside the node: the outer graph exposes none.
  CHECK(exposedParams(back).empty() && !back.isEffect());
  fs::remove_all(dir);
}
