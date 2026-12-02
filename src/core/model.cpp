#include "core/model.h"

#include <algorithm>
#include <cmath>

namespace palantir::core {

const char* blendModeName(BlendMode m) {
  static constexpr const char* names[] = {"Normal",     "Add",     "Screen", "Multiply", "Overlay",
                                          "Difference", "Lighten", "Darken", "Subtract"};
  const int i = static_cast<int>(m);
  return (i >= 0 && i < static_cast<int>(BlendMode::Count)) ? names[i] : "?";
}

const char* transitionStyleName(TransitionStyle s) {
  switch (s) {
    case TransitionStyle::Crossfade: return "Crossfade";
    case TransitionStyle::Additive: return "Additive";
    case TransitionStyle::Dip: return "Dip to black";
    case TransitionStyle::Wipe: return "Wipe";
    default: return "?";
  }
}

const char* playModeName(PlayMode m) {
  switch (m) {
    case PlayMode::Loop: return "Loop";
    case PlayMode::Bounce: return "Bounce";
    case PlayMode::OnceHold: return "Play once & hold";
    case PlayMode::OnceClear: return "Play once & clear";
    case PlayMode::RandomBeat: return "Random frame per beat";
    default: return "?";
  }
}

size_t movieFrame(PlayMode mode, double pos, size_t frames, double fps, double beats) {
  if (frames == 0) return 0;
  const long long n = static_cast<long long>(frames);
  const long long f = static_cast<long long>(std::floor(pos * fps));
  auto wrap = [](long long v, long long m) { return ((v % m) + m) % m; };
  switch (mode) {
    case PlayMode::Bounce: {
      if (n < 2) return 0;
      const long long m = wrap(f, 2 * n - 2);
      return static_cast<size_t>(m < n ? m : 2 * n - 2 - m);
    }
    case PlayMode::OnceHold:
    case PlayMode::OnceClear: return static_cast<size_t>(std::clamp<long long>(f, 0, n - 1));
    case PlayMode::RandomBeat: {
      uint64_t x = static_cast<uint64_t>(static_cast<long long>(std::floor(beats))) * 0x9E3779B97F4A7C15ull;
      x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 32;
      return static_cast<size_t>(x % frames);
    }
    default: return static_cast<size_t>(wrap(f, n));
  }
}

const char* autopilotModeName(AutopilotMode m) {
  switch (m) {
    case AutopilotMode::Off: return "Off";
    case AutopilotMode::Next: return "Next clip";
    case AutopilotMode::Random: return "Random clip";
    default: return "?";
  }
}

std::vector<int> cuesBetween(const std::vector<TimecodeCue>& cues, double prev, double cur, double fps) {
  std::vector<int> cols;
  if (fps <= 0 || cur <= prev || cur - prev > 2.0) return cols;
  for (const auto& c : cues) {
    const double t = c.at.toSeconds(fps);
    if (t > prev && t <= cur) cols.push_back(c.column);
  }
  return cols;
}

const char* crossfadeSideName(CrossfadeSide s) {
  switch (s) {
    case CrossfadeSide::A: return "A";
    case CrossfadeSide::B: return "B";
    default: return "-";
  }
}

float crossfadeGain(CrossfadeSide side, CrossfadeCurve curve, float x) {
  x = std::clamp(x, 0.f, 1.f);
  if (side == CrossfadeSide::None) return 1.f;
  const float t = side == CrossfadeSide::A ? x : 1.f - x;  // how far the fader is away from this side
  if (curve == CrossfadeCurve::Linear) return 1.f - t;
  return std::cos(t * 1.57079632679f);  // constant power: equal loudness across the middle
}

const LayerGroup* Composition::groupById(uint64_t id) const {
  for (auto& g : groups) if (g.id == id) return &g;
  return nullptr;
}

const Clip* Composition::playingClip(const Layer& l) const {
  if (l.activeColumn == kHeld) return l.held ? &*l.held : nullptr;
  if (l.activeColumn < 0 || l.activeColumn >= static_cast<int>(l.clips.size())) return nullptr;
  return l.clips[static_cast<size_t>(l.activeColumn)] ? &*l.clips[static_cast<size_t>(l.activeColumn)] : nullptr;
}

bool Composition::anySolo() const {
  for (auto& l : layers) if (l.solo) return true;
  return false;
}

LayerGroup makeGroup(Composition& c, std::string name) {
  LayerGroup g;
  g.id = c.newId();
  g.name = std::move(name);
  g.opacity = makeFloatParam(c.newId(), "opacity", "Group opacity", 1.f, 0.f, 1.f);
  return g;
}

float layerVisibility(const Composition& c, const Layer& l, const ModContext& mod) {
  if (l.bypassed) return 0.f;
  if (c.anySolo() && !l.solo) return 0.f;
  float v = 1.f;
  if (const LayerGroup* g = c.groupById(l.group)) {
    if (g->bypassed) return 0.f;
    v *= evaluate1(g->opacity, mod);
  }
  return v * crossfadeGain(l.crossfade, c.crossfadeCurve, evaluate1(c.crossfader, mod));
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
  l.volume = makeFloatParam(c.newId(), "volume", "Volume", 1.f, 0.f, 1.f);
  l.clips.resize(columns);
  return l;
}

Composition makeDefaultComposition(int layers, int columns) {
  Composition c;
  c.master = makeFloatParam(c.newId(), "master", "Master", 1.f, 0.f, 1.f);
  c.crossfader = makeFloatParam(c.newId(), "crossfader", "Crossfader", 0.5f, 0.f, 1.f);
  c.decks.push_back({c.newId(), "Deck 1", {}, {}});
  for (int i = 0; i < columns; ++i) c.columns.push_back({c.newId(), "Column " + std::to_string(i + 1)});
  for (int i = 0; i < layers; ++i)
    c.layers.push_back(makeLayer(c, "Layer " + std::to_string(i + 1), static_cast<size_t>(columns)));
  return c;
}

}  // namespace palantir::core
