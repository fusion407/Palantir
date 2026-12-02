// Parameters and modulation — "everything is a parameter and every parameter
// can move" (docs/plan/01-architecture.md §5).
//
// A Param holds a manual value plus a PhaseSource. Each frame the renderer
// asks evaluate() for the live value, which is either the manual value or a
// value between `from` and `to` driven by time, the BPM clock or audio. An
// ordered list of Modifiers then shapes that value (smooth, envelope, LFO,
// curve, steps, invert, jitter), working in the param's normalized range.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace palantir::core {

enum class ParamType { Float, Bool, Int, Color, Point2D };

enum class PhaseKind { Manual, Timeline, Bpm, Audio };
const char* phaseKindName(PhaseKind k);

// Waveform applied to a 0..1 phase.
enum class Shape { RampUp, RampDown, Triangle, Sine, Square, Pulse, Count };
const char* shapeName(Shape s);

enum class AudioBand { Bass, LowMid, Mid, High, Level, Count };
const char* audioBandName(AudioBand b);
constexpr int kAudioBands = static_cast<int>(AudioBand::Count);

struct PhaseSource {
  PhaseKind kind = PhaseKind::Manual;
  Shape shape = Shape::Sine;
  float seconds = 2.f;   // Timeline period
  float beats = 1.f;     // Bpm period (0.25 = 1/16 note at 4/4, 4 = one bar)
  AudioBand band = AudioBand::Bass;
  float gain = 1.f;      // Audio: level multiplier
  float threshold = 0.f; // Audio: levels below this map to `from`
  float from = 0.f, to = 1.f;  // output range (param units)
  // Timeline / BPM on a clip's params: count from when the clip was fired, not global time.
  bool clipTime = false;
  // Colour / 2D params: the source blends from fromV to toV (RGBA, or x, y).
  std::array<float, 4> fromV{0.f, 0.f, 0.f, 1.f}, toV{1.f, 1.f, 1.f, 1.f};
  // Colour: blend through the hue wheel (the shorter way round) instead of straight across RGB.
  bool hueBlend = false;
};
// Colour conversion used by the hue blend (all components 0..1; hue 0..1 around the wheel).
void rgbToHsv(const float rgb[3], float hsv[3]);
void hsvToRgb(const float hsv[3], float rgb[3]);

enum class ModifierKind { Smooth, Envelope, Lfo, Curve, Steps, Invert, Jitter, Expression, Count };
const char* modifierName(ModifierKind k);

// One step in a param's modifier stack. `a` and `b` mean, per kind:
//   Smooth   a = time constant (s)          Envelope a = attack (s), b = release (s)
//   Lfo      a = depth (share of the range), b = period (beats), shape = waveform
//   Curve    a = gamma (<1 lifts, >1 sinks)  Steps    a = number of levels
//   Jitter   a = amount (share of the range), b = rate (Hz)        Invert: none
//   Expression  expr = a formula of x (the value so far, 0..1), t, beat, bpm and the
//               audio bands (see core/expr.h); its result, clamped to 0..1, is the new value
struct Modifier {
  ModifierKind kind = ModifierKind::Smooth;
  bool enabled = true;
  float a = 0.2f, b = 0.5f;
  Shape shape = Shape::Sine;
  std::string expr;  // Expression only
  bool operator==(const Modifier&) const = default;
};
Modifier makeModifier(ModifierKind k);  // with sensible defaults
constexpr size_t kMaxModifiers = 8;

struct Param {
  uint64_t id = 0;
  std::string name;   // shader uniform / API name
  std::string label;  // UI label
  ParamType type = ParamType::Float;
  float value[4] = {0, 0, 0, 0};
  float def[4] = {0, 0, 0, 0};
  float min = 0.f, max = 1.f;
  PhaseSource phase;
  std::vector<Modifier> modifiers;  // applied in order after the phase source

  bool modulatable() const { return type == ParamType::Float || type == ParamType::Int || type == ParamType::Bool; }
  bool isVector() const { return type == ParamType::Color || type == ParamType::Point2D; }
  // Can have a source and modifiers: numbers, colours and 2D points.
  bool animatable() const { return modulatable() || isVector(); }
};

Param makeFloatParam(uint64_t id, std::string name, std::string label, float value, float min, float max);

// Memory of stateful modifiers (Smooth, Envelope) between frames. A param may be
// evaluated several times a frame; each entry advances only when the clock moves.
struct ModState {
  struct Entry {
    double t = -1;  // clock time of the last update
    float v = 0;    // current normalized value
  };
  std::unordered_map<uint64_t, Entry> entries;  // key: param id * 16 + modifier index
};

// Per-frame inputs to modulation.
struct ModContext {
  double time = 0;   // seconds (generators get their clip time here)
  double beats = 0;  // BPM clock position
  double bpm = 120;
  std::array<float, kAudioBands> bands{};  // 0..1 smoothed levels
  double clock = 0;           // engine seconds, never replaced by clip time: drives Smooth / Envelope / Jitter
  ModState* state = nullptr;  // null: Smooth and Envelope pass the value through
  // While a clip and its effects render: seconds and beats since it was fired (else < 0).
  double clipTime = -1, clipBeats = -1;
};

float shapeValue(Shape s, double phase);  // phase in [0,1) -> [0,1]
// Writes the live value (up to 4 components) into `out`.
void evaluate(const Param& p, const ModContext& ctx, float out[4]);
// Convenience for scalar params.
float evaluate1(const Param& p, const ModContext& ctx);

}  // namespace palantir::core
