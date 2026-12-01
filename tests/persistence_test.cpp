// M4: composition files, FFGL plugin metadata, recorder encoding.
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <vector>

extern "C" {
#include "hap.h"
}

#include "core/engine.h"
#include "core/ffgl_meta.h"
#include "core/paths.h"
#include "core/serialize.h"
#include "media/recorder.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
namespace fs = std::filesystem;

namespace {

bool near(double a, double b, double eps = 1e-3) { return std::abs(a - b) <= eps; }

fs::path writeFile(const fs::path& p, const char* text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p) << text;
  return p;
}

}  // namespace

TEST(composition_round_trip_keeps_edits_and_modulation) {
  const fs::path dir = fs::temp_directory_path() / "palantir_test_comp";
  fs::remove_all(dir);
  const fs::path gen = writeFile(dir / "shaders" / "gen.fs",
                                 R"(/*{"INPUTS":[{"NAME":"scale","TYPE":"float","DEFAULT":2,"MIN":0,"MAX":10}]}*/ void main(){})");
  const fs::path fx = writeFile(dir / "effects" / "fx.fs",
                                R"(/*{"INPUTS":[{"NAME":"inputImage","TYPE":"image"},{"NAME":"amount","TYPE":"float","DEFAULT":0.5}]}*/ void main(){})");
  Engine e(makeDefaultComposition(2, 3));
  e.apply(cmd::AssignClip{1, 2, {SourceKind::Generator, gen}, "My gen"});
  e.apply(cmd::AddEffect{Target::ofClip(1, 2), fx});
  e.apply(cmd::AddEffect{Target::composition(), fx});
  const Clip* c = e.composition().clipAt(1, 2);
  e.apply(cmd::SetParam{c->params[0].id, {7.f, 0, 0, 0}});
  PhaseSource ph;
  ph.kind = PhaseKind::Bpm;
  ph.shape = Shape::Pulse;
  ph.beats = 2;
  ph.from = 1;
  ph.to = 9;
  e.apply(cmd::SetPhase{c->params[0].id, ph});
  e.apply(cmd::SetCue{1, 2, 1, 4.25});
  e.apply(cmd::SetClipPlayMode{1, 2, PlayMode::Bounce});
  e.apply(cmd::SetLayerBlend{1, BlendMode::Screen});
  e.apply(cmd::SetLayerTransition{1, 0.75f});
  e.apply(cmd::SetAutopilot{0, {AutopilotMode::Random, false, 3.f}});
  e.apply(cmd::SetQuantize{Quantize::Bar});
  e.apply(cmd::SetMasterOpacity{0.8f});
  e.apply(cmd::AssignClip{0, 0, {SourceKind::Spout, fs::path("Other App")}, "Spout: Other App"});

  const fs::path file = dir / "show.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 128.0}, file, err));

  // Move the whole project folder: relative paths must still resolve.
  const fs::path moved = fs::temp_directory_path() / "palantir_test_comp_moved";
  fs::remove_all(moved);
  fs::rename(dir, moved);
  CompositionFile f;
  std::vector<std::string> warnings;
  const bool loaded = loadComposition(moved / "show.palantir", f, warnings, err);
  if (!loaded) std::printf("  load error: %s\n", err.c_str());
  CHECK(loaded);
  if (!loaded) return;
  CHECK(warnings.empty());
  CHECK(near(f.bpm, 128.0));
  const Composition& l = f.comp;
  CHECK(l.layers.size() == 2 && l.columns.size() == 3);
  CHECK(l.quantize == Quantize::Bar && near(l.master.value[0], 0.8));
  const Clip* lc = l.clipAt(1, 2);
  CHECK(lc && lc->name == "My gen" && lc->source.path == (moved / "shaders" / "gen.fs").lexically_normal());
  CHECK(lc->params.size() == 1 && near(lc->params[0].value[0], 7.0));
  CHECK(lc->params[0].phase.kind == PhaseKind::Bpm && lc->params[0].phase.shape == Shape::Pulse && near(lc->params[0].phase.to, 9));
  CHECK(near(lc->cues[1], 4.25) && lc->cues[0] < 0 && lc->playMode == PlayMode::Bounce);
  CHECK(lc->effects.size() == 1 && lc->effects[0].params.size() == 1);
  CHECK(l.effects.size() == 1);
  CHECK(l.layers[1].blend == BlendMode::Screen && near(l.layers[1].transitionSeconds, 0.75));
  CHECK(l.layers[0].autopilot.mode == AutopilotMode::Random && !l.layers[0].autopilot.inBeats);
  const Clip* sp = l.clipAt(0, 0);
  CHECK(sp && sp->source.kind == SourceKind::Spout && sp->source.path == fs::path("Other App"));
  // Ids are fresh and unique.
  Composition copy = l;
  std::vector<uint64_t> ids;
  forEachParam(copy, [&](Param& p) { ids.push_back(p.id); });
  std::sort(ids.begin(), ids.end());
  CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
  CHECK(resolveParam(l, "layers/2/clips/3/params/scale") != nullptr);
  fs::remove_all(moved);
}

TEST(composition_load_reports_missing_media_and_bad_files) {
  const fs::path dir = fs::temp_directory_path() / "palantir_test_comp2";
  fs::remove_all(dir);
  Engine e(makeDefaultComposition(1, 1));
  e.apply(cmd::AssignClip{0, 0, {SourceKind::Movie, dir / "gone.mov"}, ""});
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, dir / "a.palantir", err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(dir / "a.palantir", f, warnings, err));
  CHECK(warnings.size() == 1 && warnings[0].find("missing media") != std::string::npos);
  CHECK(f.comp.clipAt(0, 0) != nullptr);  // kept, so the user can relocate it later
  writeFile(dir / "b.palantir", "{\"format\":\"something-else\"}");
  CHECK(!loadComposition(dir / "b.palantir", f, warnings, err));
  writeFile(dir / "c.palantir", "not json");
  CHECK(!loadComposition(dir / "c.palantir", f, warnings, err));
  fs::remove_all(dir);
}

#ifdef PALANTIR_TEST_PLUGIN
TEST(ffgl_plugin_metadata_and_effect) {
  FfglInfo info;
  std::string err;
  CHECK(queryFfgl(PALANTIR_TEST_PLUGIN, info, err));
  CHECK(info.name == "Test Invert" && info.type == ffgl::FF_EFFECT && info.apiMajor == 2);
  CHECK(info.params.size() == 1 && info.params[0].name == "Amount" && near(info.params[0].def, 1.0));
  Engine e(makeDefaultComposition(1, 1));
  CHECK(e.apply(cmd::AddEffect{Target::composition(), PALANTIR_TEST_PLUGIN}));
  const auto& fx = e.composition().effects;
  CHECK(fx.size() == 1 && fx[0].name == "Test Invert" && fx[0].params.size() == 1);
  CHECK(resolveParam(e.composition(), "composition/effects/1/Amount") != nullptr);
  CHECK(!queryFfgl(fs::temp_directory_path() / "no_such_plugin.dll", info, err));
}
#endif

#ifdef PALANTIR_TEST_SOURCE
// M17: FFGL source (generator) plugins are clips, not effects.
TEST(ffgl_source_plugin_as_clip) {
  FfglInfo info;
  std::string err;
  CHECK(queryFfgl(PALANTIR_TEST_SOURCE, info, err));
  CHECK(info.name == "Test Gradient" && info.type == ffgl::FF_SOURCE);
  CHECK(info.params.size() == 1 && info.params[0].name == "Red" && near(info.params[0].def, 0.25));
  Engine e(makeDefaultComposition(1, 2));
  CHECK(e.apply(cmd::AssignClip{0, 0, {SourceKind::Generator, PALANTIR_TEST_SOURCE}, ""}));
  const Clip* c = e.composition().clipAt(0, 0);
  CHECK(c && c->params.size() == 1 && c->params[0].name == "Red");
  CHECK(!e.apply(cmd::AddEffect{Target::composition(), PALANTIR_TEST_SOURCE}));  // a source is not an effect
  // Saved and loaded with its params.
  const fs::path file = fs::temp_directory_path() / "palantir_test_ffgl_source.palantir";
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  const Clip* back = f.comp.clipAt(0, 0);
  CHECK(back && back->source.kind == SourceKind::Generator && back->params.size() == 1 && warnings.empty());
  fs::remove(file);
}
#endif

TEST(recorder_encodes_decodable_hap_frames) {
  const int w = 32, h = 16;
  std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t* p = &rgba[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = y < h / 2 ? 255 : 0;  // bottom half red in GL (bottom-up) order
      p[1] = 0;
      p[2] = y < h / 2 ? 0 : 255;  // top half blue
      p[3] = 255;
    }
  const auto frame = media::Recorder::encodeHap1(rgba.data(), w, h);
  CHECK(!frame.empty());
  std::vector<uint8_t> dxt(static_cast<size_t>(w / 4) * (h / 4) * 8);
  unsigned long used = 0;
  unsigned int fmt = 0;
  auto serial = [](HapDecodeWorkFunction fn, void* p, unsigned int n, void*) { for (unsigned i = 0; i < n; ++i) fn(p, i); };
  CHECK(HapDecode(frame.data(), static_cast<unsigned long>(frame.size()), 0, serial, nullptr, dxt.data(),
                  static_cast<unsigned long>(dxt.size()), &used, &fmt) == HapResult_No_Error);
  CHECK(fmt == HapTextureFormat_RGB_DXT1 && used == dxt.size());
  // First DXT block row is the top of the image (Hap is top-down): blue. Colour 0 is RGB565.
  const uint16_t c0 = static_cast<uint16_t>(dxt[0] | (dxt[1] << 8));
  CHECK((c0 & 0x1F) > 20 && (c0 >> 11) < 4);
}

TEST(recorder_writes_a_playable_movie) {
  const fs::path p = fs::temp_directory_path() / "palantir_test_rec.mov";
  media::Recorder r;
  std::string err;
  CHECK(r.start(p, 64, 32, 30, err));
  for (int i = 0; i < 10; ++i) r.push(std::vector<uint8_t>(64 * 32 * 4, static_cast<uint8_t>(i * 20)), i / 30.0);
  CHECK(r.stop());
  CHECK(r.framesWritten() + r.framesDropped() == 10);
  CHECK(r.framesWritten() > 0);
  {
    media::MovReader reader;
    CHECK(reader.open(p, err));
    CHECK(reader.track().codec == "Hap1" && reader.track().width == 64);
    CHECK(reader.track().frameCount() == r.framesWritten());
  }
  fs::remove(p);
}

// --- M18: recording with sound ---

TEST(mov_writer_sound_track_round_trip) {
  const fs::path p = fs::temp_directory_path() / "palantir_test_sound.mov";
  media::MovWriter w;
  CHECK(w.open(p, "Hap1", 64, 32, 30));
  w.enableAudio(48000, 1);
  std::vector<int16_t> tone(1600);  // one video frame of audio at 30 fps
  int sample = 0;
  for (int f = 0; f < 30; ++f) {
    const uint8_t frame[16] = {static_cast<uint8_t>(f)};
    if (f % 3 == 2) w.repeatFrame(); else w.addFrame(frame, sizeof frame);
    for (auto& s : tone) { s = static_cast<int16_t>(std::lround(10000 * std::sin(sample * 2 * 3.14159265 * 440 / 48000))); ++sample; }
    w.addAudio(tone.data(), tone.size());
  }
  CHECK(w.finish());
  {
  media::MovReader r;
  std::string err;
  CHECK(r.open(p, err));
  CHECK(r.track().frameCount() == 30 && std::abs(r.track().fps - 30) < 0.01);
  // Repeated frames point at the previous frame's data.
  std::vector<uint8_t> a, b;
  CHECK(r.readFrame(1, a) && r.readFrame(2, b) && a == b && a[0] == 1);
  CHECK(r.readFrame(3, b) && b[0] == 3);
  const auto& au = r.audio();
  CHECK(au.codec == "sowt" && au.rate == 48000 && au.channels == 1 && au.bits == 16);
  CHECK(au.frames == 30u * 1600u);  // exactly one second, like the video
  std::vector<int16_t> pcm;
  CHECK(r.readAudio(pcm) && pcm.size() == 48000);
  bool same = true;
  for (int i = 0; i < 48000; ++i)
    same &= pcm[static_cast<size_t>(i)] == static_cast<int16_t>(std::lround(10000 * std::sin(i * 2 * 3.14159265 * 440 / 48000)));
  CHECK(same);
  }  // reader closed
  fs::remove(p);
}

TEST(recorder_keeps_time_with_gaps_and_sound) {
  const fs::path p1 = fs::temp_directory_path() / "palantir_test_rec_a.mov";
  const fs::path p2 = fs::temp_directory_path() / "palantir_test_rec_b.mov";
  media::Recorder rec;
  std::string err;
  CHECK(rec.start(p1, 32, 16, 30, err));
  rec.enableAudio(48000, 1);
  CHECK(rec.hasAudio());
  // Frames at slots 0, 1 and 6 (slots 2..5 missed: the render was slow): 7 frames in the file.
  for (double t : {0.0, 1.0 / 30, 6.0 / 30}) {
    rec.push(std::vector<uint8_t>(32 * 16 * 4, static_cast<uint8_t>(t * 300)), t);
    std::vector<float> s(1600, 0.25f);
    rec.pushAudio(s.data(), s.size());
  }
  CHECK(rec.stop());
  CHECK(rec.framesDropped() == 4);
  {
  media::MovReader r;
  CHECK(r.open(p1, err));
  CHECK(r.track().frameCount() == 7);
  std::vector<uint8_t> f1, f4;
  CHECK(r.readFrame(1, f1) && r.readFrame(4, f4) && f1 == f4);  // gap shows the last frame
  CHECK(r.audio().frames == 3u * 1600u);
  std::vector<int16_t> pcm;
  CHECK(r.readAudio(pcm) && pcm[100] == static_cast<int16_t>(std::lround(0.25 * 32767)));
  }
  // The same recorder again: the second file holds only its own frames (and no sound now).
  CHECK(rec.start(p2, 32, 16, 30, err));
  CHECK(!rec.hasAudio());
  rec.push(std::vector<uint8_t>(32 * 16 * 4, 9), 0.0);
  rec.push(std::vector<uint8_t>(32 * 16 * 4, 9), 1.0 / 30);
  CHECK(rec.stop());
  {
  media::MovReader r2;
  CHECK(r2.open(p2, err));
  CHECK(r2.track().frameCount() == 2 && r2.audio().channels == 0);
  }
  fs::remove(p1);
  fs::remove(p2);
}
