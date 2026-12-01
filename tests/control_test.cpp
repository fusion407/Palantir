// M3: live control — paths, mappings/router/learn/feedback, OSC codec,
// play modes, transitions, autopilot, cue points.
#include <cmath>
#include <filesystem>

#include "control/mapping.h"
#include "control/osc.h"
#include "control/router.h"
#include "core/engine.h"
#include "core/paths.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
using control::ActionKind;
using control::InputKind;
namespace fs = std::filesystem;

namespace {

bool near(double a, double b, double eps = 1e-3) { return std::abs(a - b) <= eps; }

Engine gridEngine(int layers = 2, int cols = 3) {
  Engine e(makeDefaultComposition(layers, cols));
  for (int l = 0; l < layers; ++l)
    for (int c = 0; c < cols; ++c) e.apply(cmd::AssignClip{l, c, {SourceKind::Generator, "g.fs"}, ""});
  return e;
}

void applyAll(Engine& e, const std::vector<Command>& cmds) { for (auto& c : cmds) e.apply(c); }

control::Event note(int n, float v, int ch = 0) { return {InputKind::MidiNote, ch, n, v, {}, {}}; }
control::Event cc(int n, float v, int ch = 0) { return {InputKind::MidiCC, ch, n, v, {}, {}}; }
control::Event oscEv(const std::string& addr, float v) {
  control::Event e;
  e.kind = InputKind::Osc;
  e.address = addr;
  e.args.push_back({'f', v, 0, {}});
  e.value = v;
  return e;
}

}  // namespace

// ---- paths ------------------------------------------------------------------------

TEST(param_paths_resolve_both_ways) {
  Engine e = gridEngine(2, 2);
  const auto& c = e.composition();
  CHECK(resolveParam(c, "composition/master") == &c.master);
  CHECK(resolveParam(c, "layers/2/opacity") == &c.layers[1].opacity);
  CHECK(resolveParam(c, "layers/1/clips/2/speed") == &c.clipAt(0, 1)->speed);
  CHECK(resolveParam(c, "layers/9/opacity") == nullptr);
  CHECK(pathOf(c, c.layers[0].opacity.id) == "layers/1/opacity");
}

// ---- router ------------------------------------------------------------------------

TEST(router_midi_note_triggers_and_cc_sets_param) {
  Engine e = gridEngine();
  control::Router r;
  r.setMappings(control::makeGridTemplate());
  std::vector<Command> out;
  CHECK(r.handle(note(8 + 2, 1.f), e, out));  // row 1 (layer 2), column 3
  CHECK(r.handle(cc(48, 0.5f), e, out));      // layer 1 opacity
  applyAll(e, out);
  CHECK(e.composition().layers[1].activeColumn == 2);
  CHECK(near(e.composition().layers[0].opacity.value[0], 0.5));
  out.clear();
  CHECK(r.handle(note(64 + 1, 1.f), e, out));  // column 2 trigger
  applyAll(e, out);
  CHECK(e.composition().layers[0].activeColumn == 1 && e.composition().layers[1].activeColumn == 1);
  out.clear();
  r.handle(note(10, 0.f), e, out);  // note-off: no trigger
  CHECK(out.empty());
}

TEST(router_learn_binds_next_input) {
  Engine e = gridEngine();
  control::Router r;
  r.learnMode = true;
  r.armLearn({ActionKind::Param, -1, -1, "composition/master"});
  std::vector<Command> out;
  CHECK(r.handle(cc(7, 0.2f, 3), e, out));
  CHECK(out.empty());  // learning consumes the input
  CHECK(r.consumeChanged());
  CHECK(r.mappings().mappings.size() == 1);
  CHECK(r.mappings().mappings[0].in.channel == 3 && r.mappings().mappings[0].in.number == 7);
  r.learnMode = false;
  CHECK(r.handle(cc(7, 0.25f, 3), e, out));
  applyAll(e, out);
  CHECK(near(e.composition().master.value[0], 0.25));
  out.clear();
  CHECK(!r.handle(cc(7, 0.5f, 4), e, out));  // other channel is not mapped
}

TEST(router_bool_param_toggles_on_pad_press) {
  Engine e = gridEngine(1, 1);
  const fs::path fx = fs::temp_directory_path() / "palantir_test_toggle.fs";
  { std::FILE* f = std::fopen(fx.string().c_str(), "wb"); std::fputs(R"(/*{"INPUTS":[{"NAME":"inputImage","TYPE":"image"},{"NAME":"on","TYPE":"bool","DEFAULT":false}]}*/ void main(){})", f); std::fclose(f); }
  e.apply(cmd::AddEffect{Target::ofLayer(0), fx});
  control::Router r;
  r.mappings().bind({InputKind::MidiNote, -1, 5, {}}, {ActionKind::Param, -1, -1, "layers/1/effects/1/on"});
  std::vector<Command> out;
  r.handle(note(5, 1.f), e, out); applyAll(e, out); out.clear();
  CHECK(resolveParam(e.composition(), "layers/1/effects/1/on")->value[0] == 1.f);
  r.handle(note(5, 0.f), e, out); applyAll(e, out); out.clear();  // release: no change
  r.handle(note(5, 1.f), e, out); applyAll(e, out);
  CHECK(resolveParam(e.composition(), "layers/1/effects/1/on")->value[0] == 0.f);
  fs::remove(fx);
}

TEST(router_feedback_lights_pads_and_only_sends_changes) {
  Engine e = gridEngine(2, 2);
  control::Router r;
  r.setMappings(control::makeGridTemplate());
  e.apply(cmd::TriggerClip{0, 1});
  std::vector<control::MidiMessage> out;
  r.midiFeedback(e, out);
  auto velocityOf = [&](int n) {
    for (auto& m : out) if ((m.status & 0xF0) == 0x90 && m.data1 == n) return int(m.data2);
    return -1;
  };
  const auto& fb = r.mappings().feedback;
  CHECK(velocityOf(1) == fb.playing);   // layer 1, column 2 playing
  CHECK(velocityOf(0) == fb.loaded);    // layer 1, column 1 loaded
  CHECK(velocityOf(2) == fb.empty);     // column 3 does not exist
  bool sawFader = false;
  for (auto& m : out) if (m.status == 0xB0 && m.data1 == 48 && m.data2 == 127) sawFader = true;
  CHECK(sawFader);                       // opacity 1.0 -> CC 127
  out.clear();
  r.midiFeedback(e, out);
  for (auto& m : out) CHECK(m.data1 == 98);  // only the beat-flashing tap pad may change
  e.apply(cmd::TriggerClip{0, 0});
  out.clear();
  r.midiFeedback(e, out);
  CHECK(velocityOf(0) == fb.playing && velocityOf(1) == fb.loaded);
}

TEST(router_builtin_osc_address_space) {
  Engine e = gridEngine();
  control::Router r;
  std::vector<Command> out;
  CHECK(r.handle(oscEv("/palantir/layers/2/clips/3/connect", 1.f), e, out));
  CHECK(r.handle(oscEv("/palantir/layers/1/opacity", 0.25f), e, out));
  CHECK(r.handle(oscEv("/palantir/tempo/bpm", 140.f), e, out));
  CHECK(!r.handle(oscEv("/palantir/nope", 1.f), e, out));
  CHECK(!r.handle(oscEv("/other/app", 1.f), e, out));
  applyAll(e, out);
  CHECK(e.composition().layers[1].activeColumn == 2);
  CHECK(near(e.composition().layers[0].opacity.value[0], 0.25));
  CHECK(near(e.clock().bpm(), 140.0));
  std::vector<control::OscMessage> fb;
  r.oscFeedback(e, fb);
  bool connected = false;
  for (auto& m : fb) if (m.address == "/palantir/layers/2/clips/3/connected" && m.args[0].i == 1) connected = true;
  CHECK(connected);
}

TEST(mapping_presets_round_trip) {
  const fs::path f = fs::temp_directory_path() / "palantir_test_map" / "grid.json";
  control::MappingSet s = control::makeGridTemplate();
  s.feedback.playing = 3;
  s.bind({InputKind::Osc, -1, 0, "/my/fader"}, {ActionKind::Param, -1, -1, "composition/master"});
  std::string err;
  CHECK(control::saveMappings(s, f, err));
  control::MappingSet back;
  CHECK(control::loadMappings(back, f, err));
  CHECK(back.mappings.size() == s.mappings.size());
  CHECK(back.feedback.playing == 3);
  CHECK(back.mappings.back().in.address == "/my/fader");
  CHECK(back.mappings.back().action.param == "composition/master");
  fs::remove_all(f.parent_path());
}

// ---- OSC codec ------------------------------------------------------------------------

TEST(osc_encode_decode_round_trip_and_bundle) {
  control::OscMessage m{"/a/b", {}};
  m.add(0.5f).add(int32_t{7}).add(std::string("hi"));
  auto bytes = control::encodeOsc(m);
  CHECK(bytes.size() % 4 == 0);
  std::vector<control::OscMessage> out;
  CHECK(control::decodeOsc(bytes.data(), bytes.size(), out));
  CHECK(out.size() == 1 && out[0].address == "/a/b" && out[0].args.size() == 3);
  CHECK(near(out[0].args[0].f, 0.5) && out[0].args[1].i == 7 && out[0].args[2].s == "hi");

  // Bundle with two messages.
  std::vector<uint8_t> bundle = {'#', 'b', 'u', 'n', 'd', 'l', 'e', 0, 0, 0, 0, 0, 0, 0, 0, 1};
  for (int i = 0; i < 2; ++i) {
    const auto msg = control::encodeOsc(control::OscMessage{"/x", {}}.add(float(i)));
    const uint32_t n = static_cast<uint32_t>(msg.size());
    for (int sh = 24; sh >= 0; sh -= 8) bundle.push_back(static_cast<uint8_t>(n >> sh));
    bundle.insert(bundle.end(), msg.begin(), msg.end());
  }
  out.clear();
  CHECK(control::decodeOsc(bundle.data(), bundle.size(), out));
  CHECK(out.size() == 2 && near(out[1].value(), 1.0));
  const uint8_t junk[8] = {'n', 'o', 0, 0, 1, 2, 3, 4};
  out.clear();
  CHECK(!control::decodeOsc(junk, sizeof junk, out));
}

// ---- play modes -------------------------------------------------------------------------

TEST(movie_frame_play_modes) {
  // 10 frames at 10 fps.
  CHECK(movieFrame(PlayMode::Loop, 1.25, 10, 10, 0) == 2);
  CHECK(movieFrame(PlayMode::Loop, -0.1, 10, 10, 0) == 9);  // reverse wraps
  CHECK(movieFrame(PlayMode::Bounce, 0.95, 10, 10, 0) == 9);
  CHECK(movieFrame(PlayMode::Bounce, 1.05, 10, 10, 0) == 8);  // coming back
  CHECK(movieFrame(PlayMode::Bounce, 1.85, 10, 10, 0) == 0);
  CHECK(movieFrame(PlayMode::OnceHold, 5.0, 10, 10, 0) == 9);
  const size_t a = movieFrame(PlayMode::RandomBeat, 0.0, 10, 10, 3.2);
  CHECK(a == movieFrame(PlayMode::RandomBeat, 7.0, 10, 10, 3.9));  // same beat, same frame
  bool differs = false;
  for (int b = 4; b < 12; ++b) differs |= movieFrame(PlayMode::RandomBeat, 0, 10, 10, b) != a;
  CHECK(differs);
}

// ---- transitions, autopilot, cues ------------------------------------------------------------

TEST(transition_records_outgoing_clip) {
  Engine e = gridEngine(1, 3);
  e.apply(cmd::SetLayerTransition{0, 1.f});
  e.setTime(1);
  e.apply(cmd::TriggerClip{0, 0});
  CHECK(e.composition().layers[0].prevColumn == -1);  // nothing to fade from
  e.setTime(2);
  e.apply(cmd::TriggerClip{0, 2});
  const auto& l = e.composition().layers[0];
  CHECK(l.prevColumn == 0 && near(l.prevTriggeredAt, 1) && near(l.transitionStart, 2) && l.activeColumn == 2);
  e.apply(cmd::SetLayerTransition{0, 0.f});
  e.apply(cmd::TriggerClip{0, 1});
  CHECK(e.composition().layers[0].prevColumn == -1);  // cut
}

TEST(autopilot_next_in_beats_and_seconds) {
  Engine e = gridEngine(1, 3);
  e.apply(cmd::RemoveClip{0, 1});  // next skips empty cells
  e.apply(cmd::SetAutopilot{0, {AutopilotMode::Next, true, 4}});  // 4 beats at 120 BPM = 2 s
  e.setTime(0);
  e.apply(cmd::TriggerClip{0, 0});
  e.tick(1.9);
  CHECK(e.composition().layers[0].activeColumn == 0);
  e.tick(2.05);
  CHECK(e.composition().layers[0].activeColumn == 2);
  CHECK(near(e.composition().layers[0].triggeredAt, 2.0));  // on the boundary, not the late tick
  e.apply(cmd::SetAutopilot{0, {AutopilotMode::Next, false, 0.5f}});
  e.tick(2.6);
  CHECK(e.composition().layers[0].activeColumn == 0);  // wrapped around
}

TEST(autopilot_random_never_repeats_with_choice) {
  Engine e = gridEngine(1, 4);
  e.apply(cmd::SetAutopilot{0, {AutopilotMode::Random, false, 1}});
  e.setTime(0);
  e.apply(cmd::TriggerClip{0, 0});
  int last = 0;
  for (int i = 1; i <= 20; ++i) {
    e.tick(i + 0.01);
    const int now = e.composition().layers[0].activeColumn;
    CHECK(now != last && now >= 0);
    last = now;
  }
}

TEST(cue_points_set_and_jump) {
  Engine e = gridEngine(1, 2);
  CHECK(e.apply(cmd::SetCue{0, 1, 2, 3.5}));
  CHECK(!e.apply(cmd::JumpToCue{0, 1, 0}));  // unset slot
  e.setTime(10);
  CHECK(e.apply(cmd::JumpToCue{0, 1, 2}));
  const auto& l = e.composition().layers[0];
  CHECK(l.activeColumn == 1 && near(l.startOffset, 3.5) && near(l.triggeredAt, 10));
  CHECK(e.undo());  // undo removes the cue but keeps play state
  CHECK(e.composition().clipAt(0, 1)->cues[2] < 0);
  CHECK(e.composition().layers[0].activeColumn == 1);
}

TEST(next_prev_column_steps_and_wraps) {
  Engine e = gridEngine(1, 3);
  e.apply(cmd::NextColumn{});
  CHECK(e.lastColumn() == 0);
  e.apply(cmd::PrevColumn{});
  CHECK(e.lastColumn() == 2 && e.composition().layers[0].activeColumn == 2);
}
