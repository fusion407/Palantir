// M7c: LTC timecode decode/encode and timecode cues.
#include <cmath>
#include <filesystem>
#include <random>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "core/engine.h"
#include "core/ltc.h"
#include "core/serialize.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;

TEST(timecode_format_parse_and_seconds) {
  const auto t = parseTimecode("01:02:03:04");
  CHECK(t && t->hours == 1 && t->minutes == 2 && t->seconds == 3 && t->frames == 4 && !t->dropFrame);
  CHECK(formatTimecode(*t) == "01:02:03:04");
  CHECK(parseTimecode("00:00:10;12")->dropFrame);
  CHECK(!parseTimecode("25:00:00:00") && !parseTimecode("nope"));
  CHECK(std::abs(t->toSeconds(25) - (3723 + 4 / 25.0)) < 1e-9);
  CHECK(timecodeFromSeconds(3723.16, 25) == *t);
}

TEST(ltc_frame_bits_have_sync_word) {
  const auto bits = ltcFrameBits(*parseTimecode("12:34:56:12"));
  CHECK(bits.size() == 80);
  const int sync[16] = {0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1};
  for (int i = 0; i < 16; ++i) CHECK(bits[static_cast<size_t>(64 + i)] == sync[i]);
  int zeros = 0;
  for (int b : bits) zeros += b == 0;
  CHECK(zeros % 2 == 0);  // polarity correction bit keeps it even
}

TEST(ltc_round_trip_at_common_rates) {
  for (int fps : {24, 25, 30})
    for (float rate : {44100.f, 48000.f}) {
      const Timecode start = *parseTimecode("10:59:58:00");
      std::vector<float> audio = encodeLtc(start, fps * 3, fps, rate);  // 3 seconds, crossing an hour
      LtcDecoder dec(rate);
      // Feed in uneven chunks, like audio callbacks.
      std::vector<Timecode> got;
      for (size_t i = 0; i < audio.size(); i += 517) {
        const auto out = dec.feed(audio.data() + i, std::min<size_t>(517, audio.size() - i));
        got.insert(got.end(), out.begin(), out.end());
      }
      CHECK(got.size() >= static_cast<size_t>(fps * 3 - 2));
      bool ordered = true;
      for (size_t k = 1; k < got.size(); ++k)
        if (std::abs(got[k].toSeconds(fps) - got[k - 1].toSeconds(fps) - 1.0 / fps) > 1e-6) ordered = false;
      CHECK(ordered);
      // The final frame of a finite signal completes only with the next cell's edge (half-bit latency),
      // so the last decoded frame is the second-to-last one sent.
      CHECK(!got.empty() && formatTimecode(got.back()) == "11:00:00:" + std::string(fps - 2 < 10 ? "0" : "") + std::to_string(fps - 2));
      CHECK(dec.detectedFps() == fps);
    }
}

TEST(ltc_decodes_through_noise_gain_and_inversion) {
  std::vector<float> audio = encodeLtc(*parseTimecode("00:10:00:00"), 50, 25, 48000.f);
  std::mt19937 rng(3);
  std::normal_distribution<float> noise(0.f, 0.03f);
  for (auto& s : audio) s = -s * 0.3f + noise(rng);  // inverted, quieter, noisy
  LtcDecoder dec(48000.f);
  const auto got = dec.feed(audio.data(), audio.size());
  CHECK(got.size() >= 48);
  CHECK(!got.empty() && formatTimecode(got.back()) == "00:10:01:23");
}

TEST(timecode_cues_fire_only_on_forward_play) {
  std::vector<TimecodeCue> cues = {{1, *parseTimecode("00:00:10:00"), 2, "a"}, {2, *parseTimecode("00:00:10:10"), 4, "b"}};
  CHECK(cuesBetween(cues, 9.9, 10.0, 25) == std::vector<int>{2});
  CHECK(cuesBetween(cues, 10.0, 10.5, 25) == std::vector<int>{4});
  CHECK(cuesBetween(cues, 9.0, 10.5, 25) == (std::vector<int>{2, 4}));
  CHECK(cuesBetween(cues, 5.0, 10.5, 25).empty());   // a jump: nothing fires
  CHECK(cuesBetween(cues, 10.5, 9.0, 25).empty());   // backwards
}

TEST(timecode_cues_engine_files_and_rest) {
  Engine e(makeDefaultComposition(1, 3));
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& c) { return e.apply(c); };
  ctx.timecodeNow = [] { return std::string("00:00:05:00"); };
  ctx.timecodeFps = [] { return 25; };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/timecode/cues";
  r.body = R"([{"at":"00:01:00:00","column":3,"name":"late"},{"at":"00:00:30:00","column":1}])";
  CHECK(api::handleRequest(r, ctx).status == 200);
  CHECK(e.composition().timecodeCues.size() == 2 && e.composition().timecodeCues[0].column == 0);  // sorted
  r.body = R"([{"at":"bad"}])";
  CHECK(api::handleRequest(r, ctx).status == 400);
  r.method = "GET";
  r.path = "/api/v1/timecode";
  const auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  CHECK(j["locked"] == true && j["timecode"] == "00:00:05:00" && j["cues"].size() == 2);
  const auto file = std::filesystem::temp_directory_path() / "palantir_test_tc.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  CHECK(f.comp.timecodeCues.size() == 2 && formatTimecode(f.comp.timecodeCues[1].at) == "00:01:00:00" && f.comp.timecodeCues[1].column == 2);
  std::filesystem::remove(file);
  CHECK(e.undo() && e.composition().timecodeCues.empty());
}

// --- M9: clips that chase timecode ---

TEST(timecode_clock_free_runs_filters_and_drops_out) {
  TimecodeClock clk;
  CHECK(!clk.seconds(0));
  const Timecode t = *parseTimecode("01:00:00:00");
  clk.frame(t, 25, 10.0);  // frame 01:00:00:00 finished at t=10: timecode is 3600.04 now
  CHECK(std::abs(*clk.seconds(10.0) - 3600.04) < 1e-9);
  CHECK(std::abs(*clk.seconds(10.2) - 3600.24) < 1e-9);  // free-runs between frames
  // A frame arriving 20 ms late moves the clock only a little (jitter is filtered).
  clk.frame(timecodeFromSeconds(3600.0 + 4 / 25.0, 25), 25, 10.18);
  const double s = *clk.seconds(10.18);
  CHECK(s > 3600.215 && s < 3600.22);  // free-run says .22, the late frame says .20
  CHECK(!clk.seconds(10.18 + TimecodeClock::kDropout + 0.01));  // signal lost
  // A jump (relocate) relocks at once.
  clk.frame(*parseTimecode("02:00:00:00"), 25, 11.0);
  CHECK(std::abs(*clk.seconds(11.0) - 7200.04) < 1e-9);
}

TEST(timecode_chase_position_engine_files_and_rest) {
  const Timecode start = *parseTimecode("01:00:10:00");
  CHECK(std::abs(chasePosition(start, 3600 + 12.5, 25) - 2.5) < 1e-9);
  CHECK(chasePosition(start, 3600 + 5, 25) == 0);  // before the start: first frame

  Composition comp = makeDefaultComposition(1, 2);
  Clip cl;
  cl.id = comp.newId();
  cl.name = "show";
  cl.source = {SourceKind::Spout, "sender"};
  cl.speed = makeFloatParam(comp.newId(), "speed", "Speed", 1.f, 0.f, 4.f);
  comp.layers[0].clips[1] = cl;
  Engine e(std::move(comp));
  CHECK(!e.apply(cmd::SetClipChase{0, 0, true, start}));  // empty cell
  CHECK(e.apply(cmd::SetClipChase{0, 1, true, start}));
  CHECK(!e.apply(cmd::SetClipChase{0, 1, true, start}));  // no change
  CHECK(e.composition().clipAt(0, 1)->chaseTimecode && e.composition().clipAt(0, 1)->chaseStart == start);

  const auto file = std::filesystem::temp_directory_path() / "palantir_test_chase.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  CHECK(f.comp.clipAt(0, 1)->chaseTimecode && formatTimecode(f.comp.clipAt(0, 1)->chaseStart) == "01:00:10:00");
  std::filesystem::remove(file);

  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& c) { return e.apply(c); };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/layers/1/clips/2/transport";
  r.body = R"({"chaseStart":"bad"})";
  CHECK(api::handleRequest(r, ctx).status == 400);
  r.body = R"({"chaseStart":"00:00:30:00"})";
  CHECK(api::handleRequest(r, ctx).status == 200);
  CHECK(e.composition().clipAt(0, 1)->chaseTimecode && formatTimecode(e.composition().clipAt(0, 1)->chaseStart) == "00:00:30:00");
  r.body = R"({"chaseTimecode":false})";
  CHECK(api::handleRequest(r, ctx).status == 200);
  CHECK(!e.composition().clipAt(0, 1)->chaseTimecode);
  r.method = "GET";
  r.path = "/api/v1/composition";
  const auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  const auto& jc = j["layers"][0]["clips"][1];
  CHECK(jc["chaseTimecode"] == false && jc["chaseStart"] == "00:00:30:00");
  CHECK(e.undo() && e.composition().clipAt(0, 1)->chaseTimecode);
}
