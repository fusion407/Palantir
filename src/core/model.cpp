#include "core/model.h"

namespace palantir::core {

const char* blendModeName(BlendMode m) {
  static constexpr const char* names[] = {"Normal",     "Add",     "Screen", "Multiply", "Overlay",
                                          "Difference", "Lighten", "Darken", "Subtract"};
  const int i = static_cast<int>(m);
  return (i >= 0 && i < static_cast<int>(BlendMode::Count)) ? names[i] : "?";
}

const Clip* Composition::clipAt(int layer, int column) const {
  if (layer < 0 || layer >= static_cast<int>(layers.size())) return nullptr;
  const auto& clips = layers[static_cast<size_t>(layer)].clips;
  if (column < 0 || column >= static_cast<int>(clips.size())) return nullptr;
  return clips[static_cast<size_t>(column)] ? &*clips[static_cast<size_t>(column)] : nullptr;
}

Composition makeDefaultComposition(int layers, int columns) {
  Composition c;
  for (int i = 0; i < columns; ++i) c.columns.push_back({c.newId(), "Column " + std::to_string(i + 1)});
  for (int i = 0; i < layers; ++i) {
    Layer l;
    l.id = c.newId();
    l.name = "Layer " + std::to_string(i + 1);
    l.clips.resize(static_cast<size_t>(columns));
    c.layers.push_back(std::move(l));
  }
  return c;
}

}  // namespace palantir::core
