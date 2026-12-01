// Composition data model — pure data, no GL. Mirrors the shape documented in
// docs/plan/01-architecture.md §3 (Composition → Layers × Columns → Clips).
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace palantir::core {

enum class BlendMode : int {
  Normal, Add, Screen, Multiply, Overlay, Difference, Lighten, Darken, Subtract, Count
};
const char* blendModeName(BlendMode m);

enum class SourceKind { Generator, Movie };

struct ClipSource {
  SourceKind kind = SourceKind::Generator;
  std::filesystem::path path;  // .fs ISF shader or .mov Hap movie
};

struct Clip {
  uint64_t id = 0;
  std::string name;
  ClipSource source;
  float speed = 1.0f;
};

struct Layer {
  uint64_t id = 0;
  std::string name;
  float opacity = 1.0f;
  BlendMode blend = BlendMode::Normal;
  bool bypassed = false;
  std::vector<std::optional<Clip>> clips;  // one slot per column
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
  float masterOpacity = 1.0f;
  std::vector<Layer> layers;  // index 0 = bottom layer
  std::vector<Column> columns;
  uint64_t nextId = 1;

  uint64_t newId() { return nextId++; }
  const Clip* clipAt(int layer, int column) const;
};

Composition makeDefaultComposition(int layers, int columns);

}  // namespace palantir::core
