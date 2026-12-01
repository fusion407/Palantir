#include "core/param.h"

#include <algorithm>
#include <cmath>

namespace palantir::core {

const char* phaseKindName(PhaseKind k) {
  switch (k) {
    case PhaseKind::Manual: return "Manual";
    case PhaseKind::Timeline: return "Timeline";
    case PhaseKind::Bpm: return "BPM";
    case PhaseKind::Audio: return "Audio";
  }
  return "?";
}

const char* shapeName(Shape s) {
  static constexpr const char* n[] = {"Ramp up", "Ramp down", "Triangle", "Sine", "Square", "Pulse"};
  const int i = static_cast<int>(s);
  return i >= 0 && i < static_cast<int>(Shape::Count) ? n[i] : "?";
}

const char* audioBandName(AudioBand b) {
  static constexpr const char* n[] = {"Bass", "Low-mid", "Mid", "High", "Level"};
  const int i = static_cast<int>(b);
  return i >= 0 && i < kAudioBands ? n[i] : "?";
}

Param makeFloatParam(uint64_t id, std::string name, std::string label, float value, float min, float max) {
  Param p;
  p.id = id;
  p.name = std::move(name);
  p.label = std::move(label);
  p.type = ParamType::Float;
  p.value[0] = p.def[0] = value;
  p.min = min;
  p.max = max;
  p.phase.from = min;
  p.phase.to = max;
  return p;
}

float shapeValue(Shape s, double phase) {
  const double p = phase - std::floor(phase);
  constexpr double kTau = 6.283185307179586;
  switch (s) {
    case Shape::RampUp: return static_cast<float>(p);
    case Shape::RampDown: return static_cast<float>(1.0 - p);
    case Shape::Triangle: return static_cast<float>(p < 0.5 ? p * 2.0 : 2.0 - p * 2.0);
    case Shape::Sine: return static_cast<float>(0.5 - 0.5 * std::cos(p * kTau));  // starts at 0, peaks mid-period
    case Shape::Square: return p < 0.5 ? 1.f : 0.f;
    case Shape::Pulse: return static_cast<float>(std::exp(-p * 8.0));  // hit on the beat, fast decay
    default: return 0.f;
  }
}

void evaluate(const Param& p, const ModContext& ctx, float out[4]) {
  for (int i = 0; i < 4; ++i) out[i] = p.value[i];
  if (!p.modulatable() || p.phase.kind == PhaseKind::Manual) return;

  const PhaseSource& s = p.phase;
  float t = 0.f;
  switch (s.kind) {
    case PhaseKind::Timeline:
      t = shapeValue(s.shape, s.seconds > 1e-4f ? ctx.time / s.seconds : 0.0);
      break;
    case PhaseKind::Bpm:
      t = shapeValue(s.shape, s.beats > 1e-4f ? ctx.beats / s.beats : 0.0);
      break;
    case PhaseKind::Audio: {
      const int b = std::clamp(static_cast<int>(s.band), 0, kAudioBands - 1);
      const float level = std::clamp(ctx.bands[static_cast<size_t>(b)] * s.gain, 0.f, 1.f);
      const float th = std::clamp(s.threshold, 0.f, 0.999f);
      t = std::clamp((level - th) / (1.f - th), 0.f, 1.f);
      break;
    }
    default: break;
  }
  float v = s.from + (s.to - s.from) * t;
  v = std::clamp(v, std::min(p.min, p.max), std::max(p.min, p.max));
  if (p.type == ParamType::Int) v = std::round(v);
  if (p.type == ParamType::Bool) v = v >= 0.5f ? 1.f : 0.f;
  out[0] = v;
}

float evaluate1(const Param& p, const ModContext& ctx) {
  float v[4];
  evaluate(p, ctx, v);
  return v[0];
}

}  // namespace palantir::core
