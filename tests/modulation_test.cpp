// M2: parameters, modulation, clock, quantized launch, effect chains, audio analysis.
#include <cmath>
#include <filesystem>
#include <fstream>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "audio/analyzer.h"
#include "core/serialize.h"
#include "core/engine.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
namespace fs = std::filesystem;

namespace {

bool near(double a, double b, double eps = 1e-3) { return std::abs(a - b) <= eps; }

Param modulated(PhaseKind kind, Shape shape) {
  Param p = makeFloatParam(1, "x", "X", 0.5f, 0.f, 10.f);
  p.phase.kind = kind;
  p.phase.shape = shape;
  p.phase.from = 2.f;
  p.phase.to = 6.f;
  return p;
}

fs::path writeEffect(const char* name) {
  const fs::path p = fs::temp_directory_path() / name;
  std::ofstream f(p);
  f << R"(/*{ "INPUTS": [ {"NAME":"inputImage","TYPE":"image"},
       {"NAME":"amount","TYPE":"float","DEFAULT":0.25,"MIN":0,"MAX":1},
       {"NAME":"on","TYPE":"bool","DEFAULT":true} ] }*/
void main(){ gl_FragColor = IMG_THIS_PIXEL(inputImage) * amount; })";
  return p;
}

}  // namespace

// ---- shapes & evaluation -------------------------------------------------------

TEST(shapes_cover_expected_values) {
  CHECK(near(shapeValue(Shape::RampUp, 0.25), 0.25));
  CHECK(near(shapeValue(Shape::RampDown, 0.25), 0.75));
  CHECK(near(shapeValue(Shape::Triangle, 0.5), 1.0));
  CHECK(near(shapeValue(Shape::Sine, 0.0), 0.0));
  CHECK(near(shapeValue(Shape::Sine, 0.5), 1.0));
  CHECK(near(shapeValue(Shape::Square, 0.25), 1.0) && near(shapeValue(Shape::Square, 0.75), 0.0));
  CHECK(near(shapeValue(Shape::Pulse, 0.0), 1.0) && shapeValue(Shape::Pulse, 0.9) < 0.01f);
  CHECK(near(shapeValue(Shape::RampUp, 3.25), 0.25));  // wraps
}

TEST(manual_param_returns_its_value) {
  Param p = makeFloatParam(1, "x", "X", 0.7f, 0.f, 1.f);
  CHECK(near(evaluate1(p, {}), 0.7));
}

TEST(bpm_phase_source_follows_beats) {
  Param p = modulated(PhaseKind::Bpm, Shape::RampUp);
  p.phase.beats = 4;
  ModContext ctx;
  ctx.beats = 2.0;  // halfway through a 4-beat ramp
  CHECK(near(evaluate1(p, ctx), 4.0));  // 2 + (6-2)*0.5
  ctx.beats = 4.0;
  CHECK(near(evaluate1(p, ctx), 2.0));  // wrapped
}

TEST(timeline_phase_source_follows_seconds) {
  Param p = modulated(PhaseKind::Timeline, Shape::Triangle);
  p.phase.seconds = 2;
  ModContext ctx;
  ctx.time = 1.0;  // triangle peak
  CHECK(near(evaluate1(p, ctx), 6.0));
}

TEST(audio_phase_source_applies_gain_and_threshold) {
  Param p = modulated(PhaseKind::Audio, Shape::Sine);
  p.phase.band = AudioBand::Bass;
  p.phase.threshold = 0.5f;
  ModContext ctx;
  ctx.bands[0] = 0.4f;
  CHECK(near(evaluate1(p, ctx), 2.0));  // below threshold -> from
  ctx.bands[0] = 0.75f;
  CHECK(near(evaluate1(p, ctx), 4.0));  // (0.75-0.5)/0.5 = 0.5 of the range
  p.phase.gain = 4.f;
  CHECK(near(evaluate1(p, ctx), 6.0));  // gain saturates
}

TEST(int_and_bool_params_quantize_modulated_values) {
  Param i = modulated(PhaseKind::Bpm, Shape::RampUp);
  i.type = ParamType::Int;
  ModContext ctx;
  ctx.beats = 0.3;  // 2 + 4*0.3 = 3.2 -> 3
  CHECK(near(evaluate1(i, ctx), 3.0));
  Param b = makeFloatParam(2, "b", "B", 0, 0, 1);
  b.type = ParamType::Bool;
  b.phase = {PhaseKind::Bpm, Shape::Square, 2, 1, AudioBand::Bass, 1, 0, 0, 1};
  ctx.beats = 0.25;
  CHECK(near(evaluate1(b, ctx), 1.0));
  ctx.beats = 0.75;
  CHECK(near(evaluate1(b, ctx), 0.0));
}

// ---- clock -----------------------------------------------------------------------

TEST(clock_bpm_change_keeps_phase_continuous) {
  Clock c;  // 120 BPM: 2 beats per second
  CHECK(near(c.beatsAt(1.0), 2.0));
  c.setBpm(60, 1.0);
  CHECK(near(c.beatsAt(1.0), 2.0));
  CHECK(near(c.beatsAt(2.0), 3.0));
}

TEST(clock_tap_tempo_sets_bpm_and_phase) {
  Clock c;
  for (int i = 0; i < 4; ++i) c.tap(10.0 + i * 0.5);  // 120 BPM taps
  CHECK(near(c.bpm(), 120.0, 0.01));
  const double b = c.beatsAt(11.5);
  CHECK(near(b - std::round(b), 0.0));  // last tap lands on a beat
  c.tap(20.0);  // > 2 s later starts a new tap sequence; tempo kept
  CHECK(near(c.bpm(), 120.0, 0.01));
}

TEST(clock_resync_and_nudge) {
  Clock c;
  c.resync(3.3);
  CHECK(near(std::fmod(c.beatsAt(3.3), 4.0), 0.0));
  const double before = c.beatsAt(5.0);
  c.nudge(0.25, 5.0);
  CHECK(near(c.beatsAt(5.0), before + 0.25));
}

// ---- quantized launch ----------------------------------------------------------------

TEST(quantized_trigger_waits_for_next_beat) {
  Engine e(makeDefaultComposition(1, 2));
  e.apply(cmd::AssignClip{0, 0, {SourceKind::Generator, "a.fs"}, ""});
  e.apply(cmd::SetQuantize{Quantize::Beat});
  e.setTime(0.2);  // 120 BPM -> beat 0.4
  CHECK(e.apply(cmd::TriggerClip{0, 0}));
  CHECK(e.composition().layers[0].activeColumn == -1);
  CHECK(e.pending().size() == 1);
  e.tick(0.45);  // beat 0.9: not yet
  CHECK(e.composition().layers[0].activeColumn == -1);
  e.tick(0.52);  // beat 1.04: fires, start time snapped to the beat (0.5 s)
  CHECK(e.composition().layers[0].activeColumn == 0);
  CHECK(near(e.composition().layers[0].triggeredAt, 0.5));
  CHECK(e.pending().empty());
}

TEST(quantized_bar_and_clear_cancels_pending) {
  Engine e(makeDefaultComposition(1, 1));
  e.apply(cmd::AssignClip{0, 0, {SourceKind::Generator, "a.fs"}, ""});
  e.apply(cmd::SetQuantize{Quantize::Bar});
  e.setTime(0.1);
  e.apply(cmd::TriggerColumn{0});
  CHECK(near(e.pending().front().atBeat, 4.0));
  e.apply(cmd::ClearAll{});
  CHECK(e.pending().empty());
}

// ---- params & effects in the engine --------------------------------------------------

TEST(set_param_clamps_and_undoes) {
  Engine e(makeDefaultComposition(1, 1));
  const uint64_t id = e.composition().layers[0].opacity.id;
  CHECK(e.apply(cmd::SetParam{id, {5.f, 0, 0, 0}}));
  CHECK(near(e.findParam(id)->value[0], 1.0));
  CHECK(e.undo());
  CHECK(near(e.findParam(id)->value[0], 1.0));
  PhaseSource ph;
  ph.kind = PhaseKind::Bpm;
  CHECK(e.apply(cmd::SetPhase{id, ph}));
  CHECK(e.findParam(id)->phase.kind == PhaseKind::Bpm);
  CHECK(!e.apply(cmd::SetParam{999999, {0, 0, 0, 0}}));
}

TEST(generator_clip_gets_params_from_isf) {
  const fs::path gen = fs::temp_directory_path() / "palantir_test_gen.fs";
  { std::ofstream f(gen); f << R"(/*{"INPUTS":[{"NAME":"speed","TYPE":"float","DEFAULT":2,"MIN":0,"MAX":4},{"NAME":"tint","TYPE":"color","DEFAULT":[1,0,0,1]}]}*/ void main(){})"; }
  Engine e(makeDefaultComposition(1, 1));
  e.apply(cmd::AssignClip{0, 0, {SourceKind::Generator, gen}, ""});
  const Clip* c = e.composition().clipAt(0, 0);
  CHECK(c && c->params.size() == 2);
  CHECK(c->params[0].name == "speed" && near(c->params[0].value[0], 2.0) && near(c->params[0].max, 4.0));
  CHECK(c->params[1].type == ParamType::Color && near(c->params[1].value[0], 1.0));
  fs::remove(gen);
}

TEST(effect_chain_add_move_bypass_remove_undo) {
  const fs::path fx = writeEffect("palantir_test_fx.fs");
  Engine e(makeDefaultComposition(1, 1));
  CHECK(e.apply(cmd::AddEffect{Target::ofLayer(0), fx}));
  CHECK(e.apply(cmd::AddEffect{Target::ofLayer(0), fx}));
  const auto* chain = e.effectsOf(Target::ofLayer(0));
  CHECK(chain->size() == 2);
  CHECK((*chain)[0].params.size() == 2);  // image input is not a user param
  CHECK(near((*chain)[0].mix.value[0], 1.0));
  const uint64_t first = (*chain)[0].id, second = (*chain)[1].id;
  CHECK(e.apply(cmd::MoveEffect{second, -1}));
  CHECK(e.effectsOf(Target::ofLayer(0))->front().id == second);
  CHECK(!e.apply(cmd::MoveEffect{second, -1}));  // already first
  CHECK(e.apply(cmd::SetEffectBypass{first, true}));
  CHECK(e.findEffect(first)->bypassed);
  CHECK(e.apply(cmd::RemoveEffect{first}));
  CHECK(e.effectsOf(Target::ofLayer(0))->size() == 1);
  CHECK(e.undo());
  CHECK(e.effectsOf(Target::ofLayer(0))->size() == 2);
  // Effect params are addressable like any other param.
  const uint64_t amount = e.effectsOf(Target::ofLayer(0))->front().params[0].id;
  CHECK(e.apply(cmd::SetParam{amount, {0.5f, 0, 0, 0}}));
  CHECK(near(e.findParam(amount)->value[0], 0.5));
  fs::remove(fx);
}

TEST(add_effect_rejects_generators_and_bad_targets) {
  const fs::path gen = fs::temp_directory_path() / "palantir_test_notfx.fs";
  { std::ofstream f(gen); f << R"(/*{"INPUTS":[]}*/ void main(){})"; }
  Engine e(makeDefaultComposition(1, 1));
  CHECK(!e.apply(cmd::AddEffect{Target::ofLayer(0), gen}));   // no inputImage
  CHECK(!e.apply(cmd::AddEffect{Target::ofClip(0, 0), gen}));  // empty cell
  CHECK(!e.apply(cmd::AddEffect{Target::ofLayer(7), gen}));
  fs::remove(gen);
}

// ---- audio analysis ---------------------------------------------------------------------

namespace {
std::vector<float> sine(double hz, float amp, float rate, size_t n) {
  std::vector<float> s(n);
  for (size_t i = 0; i < n; ++i) s[i] = amp * static_cast<float>(std::sin(6.283185307 * hz * i / rate));
  return s;
}
}  // namespace

TEST(analyzer_routes_tones_to_bands) {
  audio::BandAnalyzer a;
  auto bass = sine(80, 0.8f, 48000, 4096);
  a.process(bass.data(), bass.size(), 48000, 1.0);
  CHECK(a.bands()[0] > 0.9f);   // bass
  CHECK(a.bands()[3] < 0.3f);   // high
  audio::BandAnalyzer b;
  auto high = sine(4000, 0.8f, 48000, 4096);
  b.process(high.data(), high.size(), 48000, 1.0);
  CHECK(b.bands()[3] > 0.9f);
  CHECK(b.bands()[0] < 0.3f);
}

TEST(analyzer_releases_smoothly_after_silence) {
  audio::BandAnalyzer a;
  auto bass = sine(80, 0.8f, 48000, 4096);
  a.process(bass.data(), bass.size(), 48000, 0.016);
  const float peak = a.bands()[0];
  a.process(nullptr, 0, 48000, 0.05);  // silence
  CHECK(a.bands()[0] < peak && a.bands()[0] > peak * 0.5f);
  for (int i = 0; i < 100; ++i) a.process(nullptr, 0, 48000, 0.05);
  CHECK(a.bands()[0] < 0.01f);
}

TEST(fft_finds_a_pure_tone_bin) {
  std::vector<std::complex<float>> v(64);
  for (size_t i = 0; i < v.size(); ++i) v[i] = {static_cast<float>(std::cos(6.283185307 * 5 * i / 64.0)), 0.f};
  audio::fft(v);
  size_t best = 0;
  for (size_t i = 1; i < 32; ++i) if (std::abs(v[i]) > std::abs(v[best])) best = i;
  CHECK(best == 5);
}

// --- M19: modifier stack ---

namespace {
Param withMods(std::vector<Modifier> mods, float value = 0.5f, float lo = 0.f, float hi = 1.f) {
  Param p = makeFloatParam(42, "x", "X", value, lo, hi);
  p.modifiers = std::move(mods);
  return p;
}
ModContext at(double clock, ModState* st = nullptr, double beats = 0) {
  ModContext c;
  c.clock = c.time = clock;
  c.beats = beats;
  c.state = st;
  return c;
}
}  // namespace

TEST(modifier_smooth_and_envelope) {
  ModState st;
  Param p = withMods({makeModifier(ModifierKind::Smooth)}, 0.f);  // a = 0.2 s
  CHECK(near(evaluate1(p, at(1.0, &st)), 0.0));                   // first frame starts at the value
  p.value[0] = 1.f;                                               // a step to 1
  CHECK(near(evaluate1(p, at(1.2, &st)), 1.0 - std::exp(-1.0)));  // one time constant later: 63%
  CHECK(near(evaluate1(p, at(1.2, &st)), 1.0 - std::exp(-1.0)));  // same frame again: no extra step
  CHECK(near(evaluate1(p, at(1.2, nullptr)), 1.0));               // no state: passes through
  // Envelope: fast attack, slow release.
  ModState es;
  Param e = withMods({makeModifier(ModifierKind::Envelope)}, 0.f);  // attack 0.02 s, release 0.4 s
  evaluate1(e, at(0.0, &es));
  e.value[0] = 1.f;
  CHECK(evaluate1(e, at(0.1, &es)) > 0.99f);  // 5 attack constants
  e.value[0] = 0.f;
  const float after = evaluate1(e, at(0.2, &es));  // 0.1 s into a 0.4 s release
  CHECK(near(after, (1.0 - std::exp(-5.0)) * std::exp(-0.25), 1e-4));  // from 99.3% (after the attack)
}

TEST(modifier_lfo_curve_steps_invert_order_and_range) {
  Modifier lfo = makeModifier(ModifierKind::Lfo);  // depth 0.2, 1 beat, sine
  lfo.a = 0.4f;
  Param p = withMods({lfo}, 0.5f);
  CHECK(near(evaluate1(p, at(0, nullptr, 0.0)), 0.3));  // sine starts at 0: 0.5 - 0.2
  CHECK(near(evaluate1(p, at(0, nullptr, 0.5)), 0.7));  // and peaks mid-beat
  Modifier curve = makeModifier(ModifierKind::Curve);   // gamma 2
  CHECK(near(evaluate1(withMods({curve}, 0.5f), at(0)), 0.25));
  Modifier steps = makeModifier(ModifierKind::Steps);   // 4 levels: 0, 1/3, 2/3, 1
  CHECK(near(evaluate1(withMods({steps}, 0.4f), at(0)), 1.0 / 3));
  const Modifier inv = makeModifier(ModifierKind::Invert);
  CHECK(near(evaluate1(withMods({inv}, 0.2f), at(0)), 0.8));
  // Order matters: curve then invert != invert then curve.
  CHECK(near(evaluate1(withMods({curve, inv}, 0.5f), at(0)), 0.75));
  CHECK(near(evaluate1(withMods({inv, curve}, 0.4f), at(0)), 0.36));
  // Disabled modifiers do nothing.
  Modifier off = inv;
  off.enabled = false;
  CHECK(near(evaluate1(withMods({off}, 0.2f), at(0)), 0.2));
  // They work in the param's own range: 10..20, value 15, curve -> 12.5.
  CHECK(near(evaluate1(withMods({curve}, 15.f, 10.f, 20.f), at(0)), 12.5));
  // On top of a phase source, and an Int param still rounds.
  Param bpm = withMods({inv}, 0.f, 0.f, 10.f);
  bpm.type = ParamType::Int;
  bpm.phase.kind = PhaseKind::Bpm;
  bpm.phase.shape = Shape::RampUp;
  bpm.phase.from = 0;
  bpm.phase.to = 10;
  CHECK(near(evaluate1(bpm, at(0, nullptr, 0.26)), 7.0));  // ramp 2.6 -> inverted 7.4 -> 7
}

TEST(modifier_jitter_is_steady_within_a_step) {
  Modifier j = makeModifier(ModifierKind::Jitter);  // amount 0.1, 8 Hz
  const Param p = withMods({j}, 0.5f);
  const float a = evaluate1(p, at(1.00)), b = evaluate1(p, at(1.10));  // same 1/8 s step
  CHECK(a == b);
  CHECK(std::abs(a - 0.5f) <= 0.05f + 1e-6f);
  bool moved = false;
  for (int k = 1; k < 20; ++k) moved |= evaluate1(p, at(1.0 + k * 0.125)) != a;
  CHECK(moved);
}

TEST(modifier_engine_files_and_rest) {
  Engine e(makeDefaultComposition(1, 1));
  const Param& op = e.composition().layers[0].opacity;
  const uint64_t id = op.id;
  CHECK(e.apply(cmd::SetModifiers{id, {makeModifier(ModifierKind::Envelope), makeModifier(ModifierKind::Curve)}}));
  CHECK(!e.apply(cmd::SetModifiers{id, e.composition().layers[0].opacity.modifiers}));  // no change
  CHECK(!e.apply(cmd::SetModifiers{id, std::vector<Modifier>(9, makeModifier(ModifierKind::Invert))}));  // too many
  CHECK(e.composition().layers[0].opacity.modifiers.size() == 2);
  // Saved and loaded with the composition.
  const auto file = std::filesystem::temp_directory_path() / "palantir_test_mods.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  const auto& mods = f.comp.layers[0].opacity.modifiers;
  CHECK(mods.size() == 2 && mods[0].kind == ModifierKind::Envelope && near(mods[0].b, 0.4) && mods[1].kind == ModifierKind::Curve);
  std::filesystem::remove(file);
  CHECK(e.undo() && e.composition().layers[0].opacity.modifiers.empty());
  // REST.
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& c) { return e.apply(c); };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/params/layers/1/opacity/modifiers";
  r.body = R"([{"kind":"Smooth","a":0.5},{"kind":"Steps","a":3}])";
  CHECK(api::handleRequest(r, ctx).status == 200);
  CHECK(e.composition().layers[0].opacity.modifiers.size() == 2 && near(e.composition().layers[0].opacity.modifiers[0].a, 0.5));
  r.body = R"([{"kind":"Wobble"}])";
  CHECK(api::handleRequest(r, ctx).status == 400);
  r.method = "GET";
  r.path = "/api/v1/params/layers/1/opacity";
  const auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  CHECK(j["modifiers"].size() == 2 && j["modifiers"][1]["kind"] == "Steps");
}

// --- M20: colour and 2D modulation ---

namespace {
Param colourParam() {
  Param p;
  p.id = 77;
  p.name = "tint";
  p.label = "Tint";
  p.type = ParamType::Color;
  p.value[0] = 0.2f; p.value[1] = 0.4f; p.value[2] = 0.6f; p.value[3] = 1.f;
  p.phase.kind = PhaseKind::Bpm;
  p.phase.shape = Shape::RampUp;
  p.phase.beats = 1.f;
  p.phase.fromV = {1, 0, 0, 1};  // red
  p.phase.toV = {0, 0, 1, 1};    // blue
  return p;
}
}  // namespace

TEST(colour_and_point_modulation) {
  Param c = colourParam();
  CHECK(c.animatable() && c.isVector() && !c.modulatable());
  float v[4];
  evaluate(c, at(0, nullptr, 0.25), v);  // a quarter of the ramp
  CHECK(near(v[0], 0.75) && near(v[1], 0) && near(v[2], 0.25) && near(v[3], 1));
  // Steps (2 levels) snaps to one colour or the other.
  c.modifiers = {makeModifier(ModifierKind::Steps)};
  c.modifiers[0].a = 2;
  evaluate(c, at(0, nullptr, 0.3), v);
  CHECK(near(v[0], 1) && near(v[2], 0));
  evaluate(c, at(0, nullptr, 0.7), v);
  CHECK(near(v[0], 0) && near(v[2], 1));
  // Smooth glides the blend amount.
  ModState st;
  c.modifiers = {makeModifier(ModifierKind::Smooth)};  // 0.2 s
  evaluate(c, at(1.0, &st, 0.0), v);                   // starts at red
  evaluate(c, at(1.2, &st, 0.999), v);                 // the ramp jumped near blue: 63% of the way
  CHECK(near(v[2], (1.0 - std::exp(-1.0)) * 0.999, 2e-3));
  // Manual: the value itself; modifiers wait for a source.
  c.phase.kind = PhaseKind::Manual;
  evaluate(c, at(2.0, &st, 0.5), v);
  CHECK(near(v[0], 0.2) && near(v[1], 0.4) && near(v[2], 0.6));
  // Colours are clamped to 0..1.
  Param wild = colourParam();
  wild.phase.toV = {2, -1, 0, 1};
  evaluate(wild, at(0, nullptr, 0.99), v);
  CHECK(v[0] <= 1.f && v[1] >= 0.f);
  // A 2D point blends both coordinates.
  Param pt = colourParam();
  pt.type = ParamType::Point2D;
  pt.phase.fromV = {0, 0, 0, 0};
  pt.phase.toV = {1, 0.5f, 0, 0};
  evaluate(pt, at(0, nullptr, 0.5), v);
  CHECK(near(v[0], 0.5) && near(v[1], 0.25));
}

TEST(colour_modulation_files_and_rest) {
  // A tiny ISF effect with a colour input.
  const auto dir = std::filesystem::temp_directory_path() / "palantir_colour_mod";
  std::filesystem::create_directories(dir);
  const auto fs = dir / "tint.fs";
  std::ofstream(fs) << R"(/*{ "ISFVSN": "2", "INPUTS": [ {"NAME": "inputImage", "TYPE": "image"},
    {"NAME": "tint", "TYPE": "color", "DEFAULT": [0.2, 0.4, 0.6, 1.0]} ] }*/
void main() { gl_FragColor = IMG_THIS_PIXEL(inputImage) * tint; })";
  Engine e(makeDefaultComposition(1, 1));
  CHECK(e.apply(cmd::AddEffect{Target::composition(), fs}));
  CHECK(e.composition().effects.size() == 1 && e.composition().effects[0].params.size() == 1);
  CHECK(e.composition().effects[0].params[0].type == ParamType::Color);
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& cm) { return e.apply(cm); };
  ModContext mod;
  mod.beats = 0.5;
  ctx.modContext = [&] { return mod; };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/params/composition/effects/1/tint/phase";
  r.body = R"({"kind":"bpm","shape":"ramp-up","beats":1,"fromValue":[0,1,0,1],"toValue":[1,1,1,1]})";
  CHECK(api::handleRequest(r, ctx).status == 200);
  r.body = R"({"fromValue":"red"})";
  CHECK(api::handleRequest(r, ctx).status == 400);
  r.method = "GET";
  r.path = "/api/v1/params/composition/effects/1/tint";
  auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  CHECK(j["phase"]["kind"] == "bpm" && j["phase"]["fromValue"][1] == 1.0);
  CHECK(j["live"].size() == 4 && near(j["live"][0].get<double>(), 0.5) && near(j["live"][1].get<double>(), 1.0));
  // Modifiers are accepted on colours now.
  r.method = "PUT";
  r.path = "/api/v1/params/composition/effects/1/tint/modifiers";
  r.body = R"([{"kind":"Smooth","a":0.3}])";
  CHECK(api::handleRequest(r, ctx).status == 200);
  // Saved and loaded with the composition.
  const auto file = dir / "c.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  const Param& back = f.comp.effects[0].params[0];
  CHECK(back.phase.kind == PhaseKind::Bpm && near(back.phase.fromV[1], 1) && near(back.phase.toV[0], 1) && back.modifiers.size() == 1);
  std::filesystem::remove_all(dir);
}
