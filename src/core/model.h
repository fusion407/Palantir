// Composition data model — pure data, no GL. Mirrors the shape documented in
// docs/plan/01-architecture.md §3 (Composition → Layers × Columns → Clips).
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/isf_meta.h"
#include "core/param.h"

namespace palantir::core {

enum class BlendMode : int {
  Normal, Add, Screen, Multiply, Overlay, Difference, Lighten, Darken, Subtract, Count
};
const char* blendModeName(BlendMode m);

enum class Quantize : int { Off, Beat, Bar, Count };
const char* quantizeName(Quantize q);
double quantizeBeats(Quantize q);  // grid size in beats (0 = off)

enum class SourceKind { Generator, Movie };

struct ClipSource {
  SourceKind kind = SourceKind::Generator;
  std::filesystem::path path;  // .fs ISF shader or .mov Hap movie
};

// An ISF filter in a chain. Output is mixed with the input by `mix` (dry/wet).
struct Effect {
  uint64_t id = 0;
  std::string name;
  std::filesystem::path path;
  bool bypassed = false;
  Param mix;
  std::vector<Param> params;
};

struct Clip {
  uint64_t id = 0;
  std::string name;
  ClipSource source;
  float speed = 1.0f;
  std::vector<Param> params;  // generator inputs (ISF); empty for movies
  std::vector<Effect> effects;
};

struct Layer {
  uint64_t id = 0;
  std::string name;
  Param opacity;
  BlendMode blend = BlendMode::Normal;
  bool bypassed = false;
  std::vector<std::optional<Clip>> clips;  // one slot per column
  std::vector<Effect> effects;
  int activeColumn = -1;                   // -1 = nothing playing
  double triggeredAt = 0;                  // engine time when the active clip started
};

struct Column {
  uint64_t id = 0;
  std::string name;
};

struct Composition {
  std::string name = "Untitled";
  int width = 1920, height = 1080;
  Param master;
  Quantize quantize = Quantize::Off;
  std::vector<Layer> layers;  // index 0 = bottom layer
  std::vector<Column> columns;
  std::vector<Effect> effects;
  uint64_t nextId = 1;

  uint64_t newId() { return nextId++; }
  const Clip* clipAt(int layer, int column) const;
  Clip* clipAt(int layer, int column);
};

// Builds Params for an ISF file's non-image inputs, allocating ids from `c`.
std::vector<Param> paramsFromIsf(const IsfMeta& meta, Composition& c);
Layer makeLayer(Composition& c, std::string name, size_t columns);
Composition makeDefaultComposition(int layers, int columns);

// Visits every Param in the composition (layer opacity, master, clip, effect params).
template <class Fn>
void forEachParam(Composition& c, Fn&& fn) {
  auto effects = [&](std::vector<Effect>& fx) {
    for (auto& e : fx) { fn(e.mix); for (auto& p : e.params) fn(p); }
  };
  fn(c.master);
  effects(c.effects);
  for (auto& l : c.layers) {
    fn(l.opacity);
    effects(l.effects);
    for (auto& slot : l.clips)
      if (slot) { for (auto& p : slot->params) fn(p); effects(slot->effects); }
  }
}

}  // namespace palantir::core
