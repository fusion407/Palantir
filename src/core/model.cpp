#include "core/model.h"

namespace palantir::core {

const char* blendModeName(BlendMode m) {
  static constexpr const char* names[] = {"Normal",     "Add",     "Screen", "Multiply", "Overlay",
                                          "Difference", "Lighten", "Darken", "Subtract"};
  const int i = static_cast<int>(m);
  return (i >= 0 && i < static_cast<int>(BlendMode::Count)) ? names[i] : "?";
}

const char* quantizeName(Quantize q) {
  switch (q) {
    case Quantize::Off: return "Off";
    case Quantize::Beat: return "Beat";
    case Quantize::Bar: return "Bar";
    default: return "?";
  }
}

double quantizeBeats(Quantize q) {
  switch (q) {
    case Quantize::Beat: return 1.0;
    case Quantize::Bar: return 4.0;
    default: return 0.0;
  }
}

const Clip* Composition::clipAt(int layer, int column) const {
  if (layer < 0 || layer >= static_cast<int>(layers.size())) return nullptr;
  const auto& clips = layers[static_cast<size_t>(layer)].clips;
  if (column < 0 || column >= static_cast<int>(clips.size())) return nullptr;
  return clips[static_cast<size_t>(column)] ? &*clips[static_cast<size_t>(column)] : nullptr;
}

Clip* Composition::clipAt(int layer, int column) {
  return const_cast<Clip*>(static_cast<const Composition*>(this)->clipAt(layer, column));
}

std::vector<Param> paramsFromIsf(const IsfMeta& meta, Composition& c) {
  std::vector<Param> out;
  for (auto& in : meta.inputs) {
    Param p;
    switch (in.type) {
      case IsfInputType::Float: p.type = ParamType::Float; break;
      case IsfInputType::Bool:
      case IsfInputType::Event: p.type = ParamType::Bool; break;
      case IsfInputType::Long: p.type = ParamType::Int; break;
      case IsfInputType::Color: p.type = ParamType::Color; break;
      case IsfInputType::Point2D: p.type = ParamType::Point2D; break;
      default: continue;  // images are wired by the renderer, not user params
    }
    p.id = c.newId();
    p.name = in.name;
    p.label = in.label;
    for (int i = 0; i < 4; ++i) p.value[i] = p.def[i] = in.def[i];
    if (p.type == ParamType::Bool) { p.min = 0; p.max = 1; }
    else { p.min = in.min[0]; p.max = in.max[0]; }
    p.phase.from = p.min;
    p.phase.to = p.max;
    out.push_back(std::move(p));
  }
  return out;
}

Layer makeLayer(Composition& c, std::string name, size_t columns) {
  Layer l;
  l.id = c.newId();
  l.name = std::move(name);
  l.opacity = makeFloatParam(c.newId(), "opacity", "Opacity", 1.f, 0.f, 1.f);
  l.clips.resize(columns);
  return l;
}

Composition makeDefaultComposition(int layers, int columns) {
  Composition c;
  c.master = makeFloatParam(c.newId(), "master", "Master", 1.f, 0.f, 1.f);
  for (int i = 0; i < columns; ++i) c.columns.push_back({c.newId(), "Column " + std::to_string(i + 1)});
  for (int i = 0; i < layers; ++i)
    c.layers.push_back(makeLayer(c, "Layer " + std::to_string(i + 1), static_cast<size_t>(columns)));
  return c;
}

}  // namespace palantir::core
