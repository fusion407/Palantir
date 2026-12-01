// Node graphs (.pgraph): user-built generators and effects.
//
// A graph is a set of nodes joined by links. Ports are typed: Float values
// are computed on the CPU each frame (time, beat, LFOs, audio, math, params);
// Texture values are rendered on the GPU (noise, shapes, blur, blend, ...).
// A graph with an "Input" node is an effect (it receives the image it is
// applied to); without one it is a generator. "Param" nodes become ordinary
// Palantir parameters on the clip or effect that uses the graph, so they can
// be modulated, mapped to MIDI and set over OSC / the API.
//
// Two node types refer to files (stored relative to the graph file): "image"
// shows a picture, and "subgraph" runs another .pgraph as one node — its
// Param nodes become the inputs p1..p6 (in file order) and, if it is an
// effect, its Input node receives the sub-graph node's "image" input.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/param.h"

namespace palantir::core::graph {

enum class PortType { Float, Texture };

struct PortDef {
  std::string name;
  PortType type = PortType::Float;
  float def = 0, min = 0, max = 1;
  std::vector<std::string> choices;  // non-empty: an option (index), shown as a combo, not connectable
};

struct NodeDef {
  std::string type, label, category;
  std::vector<PortDef> inputs, outputs;
  bool gpu = false;  // renders a texture
  const PortDef* input(const std::string& n) const;
  const PortDef* output(const std::string& n) const;
};

const std::vector<NodeDef>& nodeDefs();
const NodeDef* findDef(const std::string& type);

struct Node {
  uint64_t id = 0;
  std::string type;
  float x = 0, y = 0;                    // editor position
  std::map<std::string, float> values;   // constants for unconnected inputs and options
  std::string name;                      // Param nodes: the parameter name
  std::string file;                      // Image / Sub-graph nodes: file, relative to the graph file
  float input(const std::string& port) const;  // stored value or the port default
  bool operator==(const Node&) const = default;
};

struct Link {
  uint64_t fromNode = 0;
  std::string fromPort;
  uint64_t toNode = 0;
  std::string toPort;
  bool operator==(const Link&) const = default;
};

struct Graph {
  std::vector<Node> nodes;
  std::vector<Link> links;
  uint64_t nextId = 1;

  Node& add(const std::string& type, float x = 0, float y = 0);
  const Node* node(uint64_t id) const;
  Node* node(uint64_t id);
  const Link* linkInto(uint64_t node, const std::string& port) const;
  // Connects from -> to, replacing any link into that input. False if the
  // types differ, a port is unknown, or it would create a cycle (except
  // through a Feedback node's input, which reads the previous frame).
  bool connect(uint64_t fromNode, const std::string& fromPort, uint64_t toNode, const std::string& toPort, std::string* error = nullptr);
  void disconnect(uint64_t toNode, const std::string& toPort);
  void remove(uint64_t node);
  bool isEffect() const;  // has an Input node
  bool operator==(const Graph&) const = default;
};

// Evaluation order for everything feeding the Output node (empty + error if
// there is no Output or a cycle). Feedback inputs do not count as dependencies.
std::vector<uint64_t> evaluationOrder(const Graph& g, std::string& error);

struct ExposedParam {
  std::string name;
  float def = 0, min = 0, max = 1;
};
std::vector<ExposedParam> exposedParams(const Graph& g);

// Sub-graph nodes expose at most this many of the inner graph's params, as ports p1..p6.
constexpr int kSubgraphSlots = 6;
std::string subgraphPort(int slot);  // "p1".."p6"
int subgraphSlot(const std::string& port);  // 0-based, -1 if not a slot port
// Absolute path of a node's file (relative paths are next to `graphFile`).
std::filesystem::path resolveNodeFile(const std::filesystem::path& graphFile, const std::string& file);
// How a node stores `chosen`: relative to the graph's folder when possible, '/'-separated.
std::string relativeNodeFile(const std::filesystem::path& graphFile, const std::filesystem::path& chosen);

// What a sub-graph node shows of the graph it uses.
struct SubgraphInfo {
  bool ok = false;
  std::string error;
  bool effect = false;
  std::vector<ExposedParam> params;  // at most kSubgraphSlots
};
SubgraphInfo subgraphInfo(const std::filesystem::path& file);

bool loadGraph(const std::filesystem::path& file, Graph& g, std::string& error);
bool saveGraph(const Graph& g, const std::filesystem::path& file, std::string& error);
// New graphs: a generator (Noise -> Output) or an effect (Input -> Color -> Output).
Graph makeStarterGraph(bool effect);

// CPU side of evaluation: computes every Float output in order, keeping the
// state of stateful nodes (Smooth) between frames.
class ValueEvaluator {
 public:
  using ParamLookup = std::function<bool(const std::string& name, float& value)>;
  void evaluate(const Graph& g, const std::vector<uint64_t>& order, const ModContext& mod, const ParamLookup& params);
  // Value reaching a node's Float input (linked output, else its constant).
  float inputValue(const Graph& g, const Node& n, const std::string& port) const;
  float output(uint64_t node, const std::string& port) const;

 private:
  std::map<std::pair<uint64_t, std::string>, float> outputs_;
  std::map<uint64_t, float> smooth_;
  double lastTime_ = -1;
};

}  // namespace palantir::core::graph
