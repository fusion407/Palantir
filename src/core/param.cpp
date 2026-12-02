#include "core/param.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "core/expr.h"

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

const char* modifierName(ModifierKind k) {
  static constexpr const char* n[] = {"Smooth", "Envelope", "LFO", "Curve", "Steps", "Invert", "Jitter", "Expression"};
  static_assert(std::size(n) == static_cast<size_t>(ModifierKind::Count), "a name per modifier");
  const int i = static_cast<int>(k);
  return i >= 0 && i < static_cast<int>(ModifierKind::Count) ? n[i] : "?";
}

Modifier makeModifier(ModifierKind k) {
  Modifier m;
  m.kind = k;
  switch (k) {
    case ModifierKind::Smooth: m.a = 0.2f; break;
    case ModifierKind::Envelope: m.a = 0.02f; m.b = 0.4f; break;
    case ModifierKind::Lfo: m.a = 0.2f; m.b = 1.f; m.shape = Shape::Sine; break;
    case ModifierKind::Curve: m.a = 2.f; break;
    case ModifierKind::Steps: m.a = 4.f; break;
    case ModifierKind::Invert: break;
    case ModifierKind::Jitter: m.a = 0.1f; m.b = 8.f; break;
    case ModifierKind::Expression: m.expr = "x"; break;
    default: break;
  }
  return m;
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

namespace {

// Deterministic noise in [-1, 1] for (param, modifier, step).
float hashNoise(uint64_t a, uint64_t b) {
  uint64_t x = a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull);
  x ^= x >> 31;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  return static_cast<float>(static_cast<double>(x >> 11) / static_cast<double>(1ull << 53)) * 2.f - 1.f;
}

// Runs the modifier stack on a normalized value u (0..1).
float applyModifiersU(const Param& p, const ModContext& ctx, float u) {
  u = std::clamp(u, 0.f, 1.f);
  for (size_t i = 0; i < p.modifiers.size() && i < kMaxModifiers; ++i) {
    const Modifier& m = p.modifiers[i];
    if (!m.enabled) continue;
    switch (m.kind) {
      case ModifierKind::Smooth:
      case ModifierKind::Envelope: {
        if (!ctx.state) break;
        auto& e = ctx.state->entries[p.id * 16 + i];
        if (e.t < 0) {
          e.v = u;  // first frame: start at the value, no glide from zero
        } else if (ctx.clock > e.t) {
          const float tau = m.kind == ModifierKind::Smooth ? m.a : (u > e.v ? m.a : m.b);
          const double dt = ctx.clock - e.t;
          const float k = tau > 1e-4f ? static_cast<float>(1.0 - std::exp(-dt / tau)) : 1.f;
          e.v += (u - e.v) * k;
        }
        if (ctx.clock > e.t) e.t = ctx.clock;
        u = e.v;  // the same frame evaluated again gives the same value
        break;
      }
      case ModifierKind::Lfo:
        u += m.a * (shapeValue(m.shape, m.b > 1e-4f ? ctx.beats / m.b : 0.0) - 0.5f);
        break;
      case ModifierKind::Curve:
        u = std::pow(std::clamp(u, 0.f, 1.f), std::max(m.a, 0.01f));
        break;
      case ModifierKind::Steps: {
        const float n = std::max(2.f, std::round(m.a));
        u = std::round(std::clamp(u, 0.f, 1.f) * (n - 1.f)) / (n - 1.f);
        break;
      }
      case ModifierKind::Invert:
        u = 1.f - u;
        break;
      case ModifierKind::Expression: {
        // A mistake in the formula leaves the value as it is.
        if (const auto e = Expr::cached(m.expr)) {
          ExprInputs in;
          in[ExprVar::X] = u;
          in[ExprVar::T] = ctx.clock;
          in[ExprVar::Beat] = ctx.beats;
          in[ExprVar::Bpm] = ctx.bpm;
          for (int b = 0; b < kAudioBands; ++b) in.v[static_cast<int>(ExprVar::Bass) + b] = ctx.bands[static_cast<size_t>(b)];
          u = static_cast<float>(e->eval(in));
        }
        break;
      }
      case ModifierKind::Jitter: {
        const auto step = static_cast<uint64_t>(std::max(0.0, std::floor(ctx.clock * std::max(m.b, 0.01f))));
        u += m.a * 0.5f * hashNoise(p.id * 16 + i, step);
        break;
      }
      default: break;
    }
    u = std::clamp(u, 0.f, 1.f);
  }
  return u;
}

// Runs the modifier stack on value `v` (param units).
float applyModifiers(const Param& p, const ModContext& ctx, float v) {
  const float lo = std::min(p.min, p.max), hi = std::max(p.min, p.max);
  if (hi <= lo) return v;
  return lo + applyModifiersU(p, ctx, (v - lo) / (hi - lo)) * (hi - lo);
}

// The source's 0..1 position (shape of time / beats, or the audio level).
float phasePosition(const PhaseSource& s, const ModContext& ctx) {
  switch (s.kind) {
    case PhaseKind::Timeline: {
      const double t = s.clipTime && ctx.clipTime >= 0 ? ctx.clipTime : ctx.time;
      return shapeValue(s.shape, s.seconds > 1e-4f ? t / s.seconds : 0.0);
    }
    case PhaseKind::Bpm: {
      const double b = s.clipTime && ctx.clipBeats >= 0 ? ctx.clipBeats : ctx.beats;
      return shapeValue(s.shape, s.beats > 1e-4f ? b / s.beats : 0.0);
    }
    case PhaseKind::Audio: {
      const int b = std::clamp(static_cast<int>(s.band), 0, kAudioBands - 1);
      const float level = std::clamp(ctx.bands[static_cast<size_t>(b)] * s.gain, 0.f, 1.f);
      const float th = std::clamp(s.threshold, 0.f, 0.999f);
      return std::clamp((level - th) / (1.f - th), 0.f, 1.f);
    }
    default: return 0.f;
  }
}

}  // namespace

void rgbToHsv(const float rgb[3], float hsv[3]) {
  const float r = rgb[0], g = rgb[1], b = rgb[2];
  const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
  float h = 0.f;
  if (d > 1e-6f) {
    if (mx == r) h = (g - b) / d;
    else if (mx == g) h = 2.f + (b - r) / d;
    else h = 4.f + (r - g) / d;
    h /= 6.f;
    if (h < 0.f) h += 1.f;
  }
  hsv[0] = h;
  hsv[1] = mx > 1e-6f ? d / mx : 0.f;
  hsv[2] = mx;
}

void hsvToRgb(const float hsv[3], float rgb[3]) {
  const float h = (hsv[0] - std::floor(hsv[0])) * 6.f, s = hsv[1], v = hsv[2];
  const int i = static_cast<int>(h) % 6;
  const float f = h - std::floor(h);
  const float p = v * (1 - s), q = v * (1 - s * f), u = v * (1 - s * (1 - f));
  const float table[6][3] = {{v, u, p}, {q, v, p}, {p, v, u}, {p, q, v}, {u, p, v}, {v, p, q}};
  for (int k = 0; k < 3; ++k) rgb[k] = table[i][k];
}

void evaluate(const Param& p, const ModContext& ctx, float out[4]) {
  for (int i = 0; i < 4; ++i) out[i] = p.value[i];
  if (p.isVector()) {
    // Colour / 2D: the source (and modifiers) give a blend amount between fromV and toV.
    if (p.phase.kind == PhaseKind::Manual) return;
    float t = phasePosition(p.phase, ctx);
    if (!p.modifiers.empty()) t = applyModifiersU(p, ctx, t);
    const int n = p.type == ParamType::Point2D ? 2 : 4;
    if (p.type == ParamType::Color && p.phase.hueBlend) {
      float a[3], b[3], h[3];
      rgbToHsv(p.phase.fromV.data(), a);
      rgbToHsv(p.phase.toV.data(), b);
      float dh = b[0] - a[0];
      if (dh > 0.5f) dh -= 1.f;  // the shorter way round
      if (dh < -0.5f) dh += 1.f;
      // A grey end has no hue of its own: take the other end's, so only brightness/saturation change.
      if (a[1] < 1e-4f) a[0] = b[0], dh = 0.f;
      else if (b[1] < 1e-4f) dh = 0.f;
      h[0] = a[0] + dh * t;
      h[0] -= std::floor(h[0]);
      h[1] = a[1] + (b[1] - a[1]) * t;
      h[2] = a[2] + (b[2] - a[2]) * t;
      hsvToRgb(h, out);
      out[3] = p.phase.fromV[3] + (p.phase.toV[3] - p.phase.fromV[3]) * t;
      for (int i = 0; i < 4; ++i) out[i] = std::clamp(out[i], 0.f, 1.f);
      return;
    }
    for (int i = 0; i < n; ++i) out[i] = p.phase.fromV[static_cast<size_t>(i)] + (p.phase.toV[static_cast<size_t>(i)] - p.phase.fromV[static_cast<size_t>(i)]) * t;
    if (p.type == ParamType::Color)
      for (int i = 0; i < 4; ++i) out[i] = std::clamp(out[i], 0.f, 1.f);
    return;
  }
  if (!p.modulatable()) return;
  if (p.phase.kind == PhaseKind::Manual) {
    if (p.modifiers.empty()) return;
    float v = applyModifiers(p, ctx, p.value[0]);
    if (p.type == ParamType::Int) v = std::round(v);
    if (p.type == ParamType::Bool) v = v >= 0.5f ? 1.f : 0.f;
    out[0] = v;
    return;
  }

  const PhaseSource& s = p.phase;
  const float t = phasePosition(s, ctx);
  float v = s.from + (s.to - s.from) * t;
  v = std::clamp(v, std::min(p.min, p.max), std::max(p.min, p.max));
  if (!p.modifiers.empty()) v = applyModifiers(p, ctx, v);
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
