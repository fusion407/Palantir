// M23: audio - ISF audio inputs, the full spectrum, stereo recording.
#include <cmath>
#include <filesystem>
#include <fstream>

#include "audio/analyzer.h"
#include "core/isf_meta.h"
#include "core/model.h"
#include "media/mov.h"
#include "media/recorder.h"
#include "test.h"

using namespace palantir;
namespace fs = std::filesystem;

TEST(isf_audio_inputs_parse_and_are_not_user_params) {
  const std::string src = R"(/*{
    "ISFVSN": "2",
    "INPUTS": [
      {"NAME": "wave", "TYPE": "audio", "MAX": 256},
      {"NAME": "fft", "TYPE": "audioFFT"},
      {"NAME": "gain", "TYPE": "float", "DEFAULT": 1, "MIN": 0, "MAX": 4}
    ]
  }*/
  void main() { gl_FragColor = IMG_NORM_PIXEL(wave, vec2(isf_FragNormCoord.x, 0.0)) * gain; })";
  const fs::path file = fs::temp_directory_path() / "palantir_test_audio.fs";
  { std::ofstream(file) << src; }
  core::IsfMeta m;
  std::string err;
  CHECK(core::parseIsf(file, m, err));
  fs::remove(file);
  CHECK(m.inputs.size() == 3 && m.inputs[0].type == core::IsfInputType::Audio && m.inputs[1].type == core::IsfInputType::AudioFFT);
  CHECK(!m.isEffect);
  core::Composition c = core::makeDefaultComposition(1, 1);
  const auto params = core::paramsFromIsf(m, c);
  CHECK(params.size() == 1 && params[0].name == "gain");  // the audio inputs are wired by the renderer
}

TEST(analyzer_full_spectrum_bins) {
  audio::BandAnalyzer a;
  CHECK(a.bins().size() == audio::BandAnalyzer::kFftSize / 2);
  // A 3 kHz sine at 48 kHz: bin width 23.4 Hz, so the peak is at bin 128.
  std::vector<float> s(audio::BandAnalyzer::kFftSize);
  for (size_t i = 0; i < s.size(); ++i) s[i] = 0.5f * static_cast<float>(std::sin(2 * 3.14159265358979 * 3000.0 * static_cast<double>(i) / 48000.0));
  a.process(s.data(), s.size(), 48000.f, 1.0 / 60);
  const auto& b = a.bins();
  size_t peak = 0;
  for (size_t k = 1; k < b.size(); ++k) if (b[k] > b[peak]) peak = k;
  CHECK(peak == 128);
  CHECK(b[peak] > 0.8f && b[peak] <= 1.f);  // -6 dB on a 60 dB scale
  CHECK(b[400] < 0.2f);                      // far from the tone: near the floor
  a.process(nullptr, 0, 0.f, 1.0 / 60);      // no input: silence
  CHECK(a.bins()[128] == 0.f);
}

TEST(recorder_writes_stereo_sound) {
  const fs::path p = fs::temp_directory_path() / "palantir_test_stereo.mov";
  {
    media::Recorder rec;
    std::string err;
    CHECK(rec.start(p, 32, 16, 30, err));
    rec.enableAudio(48000, 2);
    rec.push(std::vector<uint8_t>(32 * 16 * 4, 7), 0.0);
    std::vector<float> s(2 * 1600);
    for (size_t i = 0; i < 1600; ++i) { s[2 * i] = 0.5f; s[2 * i + 1] = -0.25f; }  // left, right
    rec.pushAudio(s.data(), s.size());
    CHECK(rec.stop());
  }
  {
  media::MovReader r;
  std::string err;
  CHECK(r.open(p, err));
  CHECK(r.audio().channels == 2 && r.audio().frames == 1600u && r.audio().rate == 48000);
  std::vector<int16_t> pcm;
  CHECK(r.readAudio(pcm) && pcm.size() == 3200);
  CHECK(pcm[200] == static_cast<int16_t>(std::lround(0.5 * 32767)) && pcm[201] == static_cast<int16_t>(std::lround(-0.25 * 32767)));
  }
  fs::remove(p);
}
