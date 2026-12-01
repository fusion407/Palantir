#include "core/graph.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <set>

#include <nlohmann/json.hpp>

namespace palantir::core::graph {
namespace {

using nlohmann::json;

PortDef f(const char* name, float def, float min, float max) { return {name, PortType::Float, def, min, max, {}}; }
PortDef tex(const char* name) { return {name, PortType::Texture, 0, 0, 1, {}}; }
PortDef choice(const char* name, std::vector<std::string> options, float def = 0) {
  return {name, PortType::Float, def, 0, static_cast<float>(options.size()) - 1, std::move(options)};
}

std::vector<NodeDef> buildDefs() {
  std::vector<NodeDef> d;
  // ---- values (CPU) ----
  d.push_back({"constant", "Constant", "Values", {f("value", 0.5f, 0, 1)}, {f("out", 0, 0, 1)}, false});
  d.push_back({"param", "Param", "Values", {f("default", 0.5f, 0, 1), f("min", 0, -10, 10), f("max", 1, -10, 10)}, {f("out", 0, 0, 1)}, false});
  d.push_back({"time", "Time", "Values", {f("speed", 1, -4, 4)}, {f("seconds", 0, 0, 1)}, false});
  d.push_back({"beat", "Beat", "Values", {f("beats", 1, 0.25f, 16)}, {f("phase", 0, 0, 1), f("count", 0, 0, 1)}, false});
  d.push_back({"lfo", "LFO", "Values",
               {choice("shape", {"Ramp up", "Ramp down", "Triangle", "Sine", "Square", "Pulse"}, 3), f("beats", 1, 0.25f, 16),
                f("min", 0, -10, 10), f("max", 1, -10, 10)},
               {f("out", 0, 0, 1)}, false});
  d.push_back({"audio", "Audio", "Values", {choice("band", {"Bass", "Low-mid", "Mid", "High", "Level"}), f("gain", 1, 0, 4)},
               {f("level", 0, 0, 1)}, false});
  d.push_back({"math", "Math", "Values",
               {choice("op", {"Add", "Subtract", "Multiply", "Divide", "Min", "Max", "Power", "Sine"}, 2), f("a", 0, -10, 10), f("b", 1, -10, 10)},
               {f("out", 0, 0, 1)}, false});
  d.push_back({"map", "Map range", "Values",
               {f("in", 0, 0, 1), f("inMin", 0, -10, 10), f("inMax", 1, -10, 10), f("outMin", 0, -10, 10), f("outMax", 1, -10, 10)},
               {f("out", 0, 0, 1)}, false});
  d.push_back({"smooth", "Smooth", "Values", {f("in", 0, 0, 1), f("seconds", 0.2f, 0, 5)}, {f("out", 0, 0, 1)}, false});
  // ---- textures (GPU) ----
  d.push_back({"input", "Input", "Textures", {}, {tex("image")}, true});
  d.push_back({"output", "Output", "Textures", {tex("image")}, {}, true});
  d.push_back({"solid", "Solid color", "Textures", {f("r", 1, 0, 1), f("g", 1, 0, 1), f("b", 1, 0, 1), f("a", 1, 0, 1)}, {tex("image")}, true});
  d.push_back({"gradient", "Gradient", "Textures", {f("hue", 0, 0, 1), f("spread", 0.5f, 0, 2), f("angle", 0, 0, 1), f("offset", 0, -1, 1)}, {tex("image")}, true});
  d.push_back({"noise", "Noise", "Textures", {f("scale", 4, 0.5f, 32), f("time", 0, 0, 100), f("detail", 4, 1, 8), f("contrast", 1, 0, 4)}, {tex("image")}, true});
  d.push_back({"shape", "Shape", "Textures",
               {choice("kind", {"Circle", "Ring", "Rectangle", "Triangle"}), f("size", 0.3f, 0, 1), f("thickness", 0.05f, 0, 0.5f),
                f("softness", 0.01f, 0, 0.5f), f("x", 0.5f, 0, 1), f("y", 0.5f, 0, 1)},
               {tex("image")}, true});
  d.push_back({"transform", "Transform", "Textures",
               {tex("image"), f("x", 0, -1, 1), f("y", 0, -1, 1), f("rotate", 0, -1, 1), f("scale", 1, 0.05f, 8),
                choice("edges", {"Clamp", "Repeat", "Mirror"})},
               {tex("image")}, true});
  d.push_back({"blur", "Blur", "Textures", {tex("image"), f("radius", 4, 0, 40)}, {tex("image")}, true});
  d.push_back({"blend", "Blend", "Textures",
               {tex("a"), tex("b"), choice("mode", {"Mix", "Add", "Multiply", "Screen", "Difference", "Mask (b alpha)"}), f("amount", 0.5f, 0, 1)},
               {tex("image")}, true});
  d.push_back({"color", "Color adjust", "Textures",
               {tex("image"), f("brightness", 0, -1, 1), f("contrast", 1, 0, 3), f("saturation", 1, 0, 3), f("hue", 0, -1, 1)},
               {tex("image")}, true});
  d.push_back({"kaleido", "Kaleidoscope", "Textures", {tex("image"), f("segments", 6, 2, 24), f("rotate", 0, -1, 1)}, {tex("image")}, true});
  d.push_back({"displace", "Displace", "Textures", {tex("image"), tex("map"), f("amount", 0.05f, -0.5f, 0.5f)}, {tex("image")}, true});
  d.push_back({"threshold", "Threshold", "Textures", {tex("image"), f("level", 0.5f, 0, 1), f("softness", 0.05f, 0, 0.5f)}, {tex("image")}, true});
  d.push_back({"image", "Image file", "Textures", {choice("fit", {"Fit", "Fill", "Stretch"})}, {tex("image")}, true});
  d.push_back({"subgraph", "Sub-graph", "Graphs",
               {tex("image"), f("p1", 0.5f, 0, 1), f("p2", 0.5f, 0, 1), f("p3", 0.5f, 0, 1), f("p4", 0.5f, 0, 1),
                f("p5", 0.5f, 0, 1), f("p6", 0.5f, 0, 1)},
               {tex("image")}, true});
  // ---- machine learning (ONNX Runtime; results lag the image by the inference time) ----
  d.push_back({"depth", "Depth (AI)", "AI", {tex("image"), f("gamma", 1, 0.2f, 4)}, {tex("image")}, true});
  d.push_back({"segment", "Segment (AI)", "AI",
               {tex("image"), choice("output", {"Mask", "Cut out"}), f("threshold", 0.5f, 0, 1), f("softness", 0.4f, 0, 1)},
               {tex("image")}, true});
  d.push_back({"feedback", "Feedback", "Textures",
               {tex("image"), f("decay", 0.9f, 0, 1), f("zoom", 1.01f, 0.9f, 1.1f), f("rotate", 0, -0.05f, 0.05f)},
               {tex("image")}, true});
  return d;
}

}  // namespace

const PortDef* NodeDef::input(const std::string& n) const {
  for (auto& p : inputs) if (p.name == n) return &p;
  return nullptr;
}
const PortDef* NodeDef::output(const std::string& n) const {
  for (auto& p : outputs) if (p.name == n) return &p;
  return nullptr;
}

const std::vector<NodeDef>& nodeDefs() {
  static const std::vector<NodeDef> defs = buildDefs();
  return defs;
}

const NodeDef* findDef(const std::string& type) {
  for (auto& d : nodeDefs()) if (d.type == type) return &d;
  return nullptr;
}

float Node::input(const std::string& port) const {
  if (auto it = values.find(port); it != values.end()) return it->second;
  const NodeDef* d = findDef(type);
  const PortDef* p = d ? d->input(port) : nullptr;
  return p ? p->def : 0.f;
}

Node& Graph::add(const std::string& t, float x, float y) {
  Node n;
  n.id = nextId++;
  n.type = t;
  n.x = x;
  n.y = y;
  if (t == "param") {
    int k = 1;
    auto taken = [&](const std::string& nm) { for (auto& o : nodes) if (o.type == "param" && o.name == nm) return true; return false; };
    while (taken("param" + std::to_string(k))) ++k;
    n.name = "param" + std::to_string(k);
  }
  nodes.push_back(std::move(n));
  return nodes.back();
}

const Node* Graph::node(uint64_t id) const {
  for (auto& n : nodes) if (n.id == id) return &n;
  return nullptr;
}
Node* Graph::node(uint64_t id) { return const_cast<Node*>(static_cast<const Graph*>(this)->node(id)); }

const Link* Graph::linkInto(uint64_t n, const std::string& port) const {
  for (auto& l : links) if (l.toNode == n && l.toPort == port) return &l;
  return nullptr;
}

namespace {
// True if `to` (transitively) feeds `from` through non-feedback edges.
bool reaches(const Graph& g, uint64_t start, uint64_t target) {
  std::vector<uint64_t> stack{start};
  std::set<uint64_t> seen;
  while (!stack.empty()) {
    const uint64_t n = stack.back();
    stack.pop_back();
    if (n == target) return true;
    if (!seen.insert(n).second) continue;
    for (auto& l : g.links) {
      if (l.fromNode != n) continue;
      const Node* to = g.node(l.toNode);
      if (to && to->type == "feedback" && l.toPort == "image") continue;  // previous frame: no dependency
      stack.push_back(l.toNode);
    }
  }
  return false;
}
}  // namespace

bool Graph::connect(uint64_t fromNode, const std::string& fromPort, uint64_t toNode, const std::string& toPort, std::string* error) {
  auto fail = [&](const char* m) { if (error) *error = m; return false; };
  const Node* a = node(fromNode);
  const Node* b = node(toNode);
  if (!a || !b || fromNode == toNode) return fail("unknown node");
  const NodeDef* da = findDef(a->type);
  const NodeDef* db = findDef(b->type);
  const PortDef* out = da ? da->output(fromPort) : nullptr;
  const PortDef* in = db ? db->input(toPort) : nullptr;
  if (!out || !in) return fail("unknown port");
  if (!in->choices.empty()) return fail("options cannot be connected");
  if (out->type != in->type) return fail("a value can only connect to a value, a texture to a texture");
  const bool viaFeedback = b->type == "feedback" && toPort == "image";
  if (!viaFeedback && reaches(*this, toNode, fromNode)) return fail("that would make a loop (use a Feedback node)");
  disconnect(toNode, toPort);
  links.push_back({fromNode, fromPort, toNode, toPort});
  return true;
}

void Graph::disconnect(uint64_t toNode, const std::string& toPort) {
  std::erase_if(links, [&](const Link& l) { return l.toNode == toNode && l.toPort == toPort; });
}

void Graph::remove(uint64_t id) {
  std::erase_if(links, [&](const Link& l) { return l.fromNode == id || l.toNode == id; });
  std::erase_if(nodes, [&](const Node& n) { return n.id == id; });
}

bool Graph::isEffect() const {
  return std::any_of(nodes.begin(), nodes.end(), [](const Node& n) { return n.type == "input"; });
}

std::vector<uint64_t> evaluationOrder(const Graph& g, std::string& error) {
  std::vector<uint64_t> order;
  const Node* out = nullptr;
  for (auto& n : g.nodes) if (n.type == "output") out = &n;
  if (!out) { error = "the graph has no Output node"; return order; }
  // Depth-first post-order from Output; Feedback inputs are visited as separate roots afterwards.
  std::map<uint64_t, int> state;  // 1 = visiting, 2 = done
  std::vector<uint64_t> feedbackRoots;
  std::function<bool(uint64_t)> visit = [&](uint64_t id) -> bool {
    if (state[id] == 2) return true;
    if (state[id] == 1) { error = "the graph has a loop (use a Feedback node)"; return false; }
    state[id] = 1;
    const Node* n = g.node(id);
    for (auto& l : g.links) {
      if (l.toNode != id) continue;
      if (n->type == "feedback" && l.toPort == "image") { feedbackRoots.push_back(l.fromNode); continue; }
      if (!visit(l.fromNode)) return false;
    }
    state[id] = 2;
    order.push_back(id);
    return true;
  };
  if (!visit(out->id)) return {};
  // Nodes that only feed a Feedback input still need to run (after everything else is fine too).
  for (size_t i = 0; i < feedbackRoots.size(); ++i)
    if (!visit(feedbackRoots[i])) return {};
  error.clear();
  return order;
}

std::vector<ExposedParam> exposedParams(const Graph& g) {
  std::vector<ExposedParam> out;
  for (auto& n : g.nodes)
    if (n.type == "param" && !n.name.empty()) out.push_back({n.name, n.input("default"), n.input("min"), n.input("max")});
  return out;
}

std::string subgraphPort(int slot) { return "p" + std::to_string(slot + 1); }

int subgraphSlot(const std::string& port) {
  if (port.size() != 2 || port[0] != 'p' || port[1] < '1' || port[1] > '0' + kSubgraphSlots) return -1;
  return port[1] - '1';
}

std::filesystem::path resolveNodeFile(const std::filesystem::path& graphFile, const std::string& file) {
  if (file.empty()) return {};
  const std::filesystem::path p(reinterpret_cast<const char8_t*>(file.c_str()));
  if (p.is_absolute() || graphFile.empty()) return p.lexically_normal();
  return (graphFile.parent_path() / p).lexically_normal();
}

std::string relativeNodeFile(const std::filesystem::path& graphFile, const std::filesystem::path& chosen) {
  std::filesystem::path out = chosen;
  if (!graphFile.empty()) {
    const auto rel = chosen.lexically_normal().lexically_relative(graphFile.parent_path().lexically_normal());
    if (!rel.empty()) out = rel;
  }
  const auto u8 = out.generic_u8string();
  return std::string(reinterpret_cast<const char*>(u8.c_str()), u8.size());
}

SubgraphInfo subgraphInfo(const std::filesystem::path& file) {
  SubgraphInfo info;
  Graph g;
  if (file.empty()) { info.error = "choose a .pgraph file"; return info; }
  if (!loadGraph(file, g, info.error)) return info;
  info.ok = true;
  info.effect = g.isEffect();
  info.params = exposedParams(g);
  if (info.params.size() > static_cast<size_t>(kSubgraphSlots)) info.params.resize(kSubgraphSlots);
  return info;
}

bool saveGraph(const Graph& g, const std::filesystem::path& file, std::string& error) {
  json j = {{"format", "palantir-graph"}, {"version", 1}, {"nodes", json::array()}, {"links", json::array()}};
  for (auto& n : g.nodes) {
    json jn = {{"id", n.id}, {"type", n.type}, {"x", n.x}, {"y", n.y}, {"values", n.values}};
    if (!n.name.empty()) jn["name"] = n.name;
    if (!n.file.empty()) jn["file"] = n.file;
    j["nodes"].push_back(jn);
  }
  for (auto& l : g.links) j["links"].push_back({{"from", {l.fromNode, l.fromPort}}, {"to", {l.toNode, l.toPort}}});
  std::ofstream f(file, std::ios::binary);
  if (!f) { error = "cannot write " + file.string(); return false; }
  f << j.dump(2);
  return true;
}

bool loadGraph(const std::filesystem::path& file, Graph& g, std::string& error) {
  std::ifstream f(file, std::ios::binary);
  if (!f) { error = "cannot open " + file.string(); return false; }
  try {
    const json j = json::parse(f);
    if (j.value("format", "") != "palantir-graph") { error = "not a Palantir graph"; return false; }
    Graph out;
    for (auto& jn : j.at("nodes")) {
      Node n;
      n.id = jn.at("id").get<uint64_t>();
      n.type = jn.at("type").get<std::string>();
      if (!findDef(n.type)) { error = "unknown node type '" + n.type + "'"; return false; }
      n.x = jn.value("x", 0.f);
      n.y = jn.value("y", 0.f);
      if (jn.contains("values")) n.values = jn["values"].get<std::map<std::string, float>>();
      n.name = jn.value("name", "");
      n.file = jn.value("file", "");
      out.nextId = std::max(out.nextId, n.id + 1);
      out.nodes.push_back(std::move(n));
    }
    for (auto& jl : j.value("links", json::array()))
      if (!out.connect(jl["from"][0].get<uint64_t>(), jl["from"][1].get<std::string>(), jl["to"][0].get<uint64_t>(),
                       jl["to"][1].get<std::string>(), &error)) {
        error = "bad link: " + error;
        return false;
      }
    g = std::move(out);
    return true;
  } catch (const std::exception& e) {
    error = std::string("graph file: ") + e.what();
    return false;
  }
}

Graph makeStarterGraph(bool effect) {
  Graph g;
  Node& o = g.add("output", 520, 120);
  const uint64_t outId = o.id;
  if (effect) {
    const uint64_t in = g.add("input", 40, 120).id;
    const uint64_t col = g.add("color", 280, 100).id;
    g.connect(in, "image", col, "image");
    g.connect(col, "image", outId, "image");
  } else {
    const uint64_t t = g.add("time", 40, 60).id;
    const uint64_t n = g.add("noise", 280, 100).id;
    g.connect(t, "seconds", n, "time");
    g.connect(n, "image", outId, "image");
  }
  return g;
}

// ---- CPU evaluation -------------------------------------------------------------

float ValueEvaluator::output(uint64_t node, const std::string& port) const {
  auto it = outputs_.find({node, port});
  return it == outputs_.end() ? 0.f : it->second;
}

float ValueEvaluator::inputValue(const Graph& g, const Node& n, const std::string& port) const {
  if (const Link* l = g.linkInto(n.id, port)) return output(l->fromNode, l->fromPort);
  return n.input(port);
}

void ValueEvaluator::evaluate(const Graph& g, const std::vector<uint64_t>& order, const ModContext& mod, const ParamLookup& params) {
  const double dt = lastTime_ < 0 ? 0 : std::max(0.0, mod.time - lastTime_);
  lastTime_ = mod.time;
  for (uint64_t id : order) {
    const Node* n = g.node(id);
    if (!n) continue;
    auto in = [&](const char* p) { return inputValue(g, *n, p); };
    auto set = [&](const char* p, float v) { outputs_[{id, p}] = std::isfinite(v) ? v : 0.f; };
    const std::string& t = n->type;
    if (t == "constant") set("out", in("value"));
    else if (t == "param") {
      float v = in("default");
      if (params) params(n->name, v);
      set("out", v);
    } else if (t == "time") set("seconds", static_cast<float>(mod.time * in("speed")));
    else if (t == "beat") {
      const double per = std::max(0.01f, in("beats"));
      const double b = mod.beats / per;
      set("phase", static_cast<float>(b - std::floor(b)));
      set("count", static_cast<float>(std::floor(b)));
    } else if (t == "lfo") {
      const int s = std::clamp(static_cast<int>(in("shape")), 0, static_cast<int>(Shape::Count) - 1);
      const double ph = mod.beats / std::max(0.01f, in("beats"));
      const float u = shapeValue(static_cast<Shape>(s), ph - std::floor(ph));
      set("out", in("min") + (in("max") - in("min")) * u);
    } else if (t == "audio") {
      const int b = std::clamp(static_cast<int>(in("band")), 0, kAudioBands - 1);
      set("level", std::clamp(mod.bands[static_cast<size_t>(b)] * in("gain"), 0.f, 1.f));
    } else if (t == "math") {
      const float a = in("a"), b = in("b");
      float v = 0;
      switch (static_cast<int>(in("op"))) {
        case 0: v = a + b; break;
        case 1: v = a - b; break;
        case 2: v = a * b; break;
        case 3: v = b != 0 ? a / b : 0; break;
        case 4: v = std::min(a, b); break;
        case 5: v = std::max(a, b); break;
        case 6: v = std::pow(std::abs(a), b); break;
        case 7: v = std::sin(a * 6.2831853f) * b; break;
      }
      set("out", v);
    } else if (t == "map") {
      const float lo = in("inMin"), hi = in("inMax");
      const float u = hi != lo ? (in("in") - lo) / (hi - lo) : 0.f;
      set("out", in("outMin") + (in("outMax") - in("outMin")) * std::clamp(u, 0.f, 1.f));
    } else if (t == "smooth") {
      const float target = in("in"), tau = in("seconds");
      auto [it, fresh] = smooth_.try_emplace(id, target);
      if (!fresh && tau > 0) it->second += (target - it->second) * static_cast<float>(1.0 - std::exp(-dt / tau));
      else it->second = target;
      set("out", it->second);
    }
  }
}

}  // namespace palantir::core::graph
