// Parameters and modulation — "everything is a parameter and every parameter
// can move" (docs/plan/01-architecture.md §5).
//
// A Param holds a manual value plus a PhaseSource. Each frame the renderer
// asks evaluate() for the live value, which is either the manual value or a
// value between `from` and `to` driven by time, the BPM clock or audio.
#pragma once

#include <array>
#include <cstdint>
#include <string>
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
};

struct Param {
  uint64_t id = 0;
  std::string name;   // shader uniform / API name
  std::string label;  // UI label
  ParamType type = ParamType::Float;
  float value[4] = {0, 0, 0, 0};
  float def[4] = {0, 0, 0, 0};
  float min = 0.f, max = 1.f;
  PhaseSource phase;

  bool modulatable() const { return type == ParamType::Float || type == ParamType::Int || type == ParamType::Bool; }
};

Param makeFloatParam(uint64_t id, std::string name, std::string label, float value, float min, float max);

// Per-frame inputs to modulation.
struct ModContext {
  double time = 0;   // seconds
  double beats = 0;  // BPM clock position
  double bpm = 120;
  std::array<float, kAudioBands> bands{};  // 0..1 smoothed levels
};

float shapeValue(Shape s, double phase);  // phase in [0,1) -> [0,1]
// Writes the live value (up to 4 components) into `out`.
void evaluate(const Param& p, const ModContext& ctx, float out[4]);
// Convenience for scalar params.
float evaluate1(const Param& p, const ModContext& ctx);

}  // namespace palantir::core
