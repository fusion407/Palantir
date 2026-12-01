// recinfo: inspects a Palantir recording (.mov, Hap1 + optional PCM sound).
//
//   recinfo FILE.mov            tracks, frame/sample counts and durations
//   recinfo FILE.mov --beats    also measures A/V sync on a beat test: finds
//                               beat onsets in the picture (brightness jumps)
//                               and in the sound (amplitude onsets), and prints
//                               the offset between them.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "media/mov.h"

extern "C" {
#include "hap.h"
}

using namespace palantir;

namespace {

void serial(HapDecodeWorkFunction fn, void* p, unsigned int n, void*) {
  for (unsigned i = 0; i < n; ++i) fn(p, i);
}

// Mean brightness (0..1) of a DXT1 texture, from each block's two endpoint colours.
double dxt1Brightness(const std::vector<uint8_t>& dxt) {
  double sum = 0;
  size_t blocks = dxt.size() / 8;
  for (size_t b = 0; b < blocks; ++b) {
    for (int k = 0; k < 2; ++k) {
      const uint16_t c = static_cast<uint16_t>(dxt[b * 8 + k * 2] | (dxt[b * 8 + k * 2 + 1] << 8));
      const double r = ((c >> 11) & 31) / 31.0, g = ((c >> 5) & 63) / 63.0, bl = (c & 31) / 31.0;
      sum += (r + g + bl) / 3.0;
    }
  }
  return blocks ? sum / (2.0 * blocks) : 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: recinfo FILE.mov [--beats]\n"); return 2; }
  const bool beats = argc > 2 && std::string(argv[2]) == "--beats";
  media::MovReader r;
  std::string err;
  if (!r.open(argv[1], err)) { std::fprintf(stderr, "recinfo: %s\n", err.c_str()); return 1; }
  const auto& v = r.track();
  const double vDur = v.fps > 0 ? v.frameCount() / v.fps : 0;
  std::printf("video: %s %dx%d, %zu frames @ %.3f fps = %.3f s\n", v.codec.c_str(), v.width, v.height, v.frameCount(), v.fps, vDur);
  const auto& a = r.audio();
  if (a.channels == 0) { std::printf("sound: none\n"); return 0; }
  const double aDur = static_cast<double>(a.frames) / a.rate;
  std::printf("sound: %s %d Hz, %d channel(s), %d-bit, %llu sample frames = %.3f s (video - sound = %+.1f ms)\n", a.codec.c_str(),
              a.rate, a.channels, a.bits, static_cast<unsigned long long>(a.frames), aDur, (vDur - aDur) * 1000);
  if (!beats) return 0;

  // Picture: brightness per frame; an onset is a frame much brighter than the one before.
  std::vector<double> bright;
  std::vector<uint8_t> packet, dxt(static_cast<size_t>((v.width + 3) / 4) * ((v.height + 3) / 4) * 8);
  for (size_t f = 0; f < v.frameCount(); ++f) {
    unsigned long used = 0;
    unsigned int fmt = 0;
    if (!r.readFrame(f, packet) ||
        HapDecode(packet.data(), static_cast<unsigned long>(packet.size()), 0, serial, nullptr, dxt.data(),
                  static_cast<unsigned long>(dxt.size()), &used, &fmt) != HapResult_No_Error) {
      bright.push_back(bright.empty() ? 0 : bright.back());
      continue;
    }
    bright.push_back(dxt1Brightness(dxt));
  }
  std::vector<double> videoOnsets;
  for (size_t f = 1; f < bright.size(); ++f)
    if (bright[f] - bright[f - 1] > 0.3) videoOnsets.push_back(f / v.fps);

  // Sound: envelope = loudest sample in a 20 ms window (longer than one cycle of a low kick),
  // stepped every 1 ms. An onset is where it rises past half its peak after being quiet; the
  // onset time is the start of that window.
  std::vector<int16_t> pcm;
  r.readAudio(pcm);
  const size_t hop = static_cast<size_t>(a.rate / 1000), win = static_cast<size_t>(a.rate / 50);
  const size_t frames = pcm.size() / static_cast<size_t>(a.channels);
  std::vector<double> env;
  for (size_t i = 0; i + win <= frames; i += hop) {
    int m = 0;
    for (size_t k = i; k < i + win; ++k)
      for (int c = 0; c < a.channels; ++c) m = std::max(m, std::abs(static_cast<int>(pcm[k * a.channels + c])));
    env.push_back(m / 32768.0);
  }
  const double peak = env.empty() ? 0 : *std::max_element(env.begin(), env.end());
  std::vector<double> audioOnsets;
  bool low = true;
  for (size_t i = 0; i < env.size(); ++i) {
    if (low && env[i] > peak * 0.5) {
      // Refine: the first sample in this window that is already loud.
      size_t s = i * hop;
      while (s < i * hop + win && std::abs(static_cast<int>(pcm[s * a.channels])) < peak * 0.5 * 32768) ++s;
      audioOnsets.push_back(static_cast<double>(s) / a.rate);
      low = false;
    } else if (env[i] < peak * 0.1) {
      low = true;
    }
  }
  // Pair each picture onset with the nearest sound onset.
  std::printf("onsets: %zu in the picture, %zu in the sound\n", videoOnsets.size(), audioOnsets.size());
  double sum = 0, worst = 0;
  int pairs = 0;
  std::vector<double> offsets;
  for (double vt : videoOnsets) {
    double best = 1e9;
    for (double at : audioOnsets) if (std::abs(vt - at) < std::abs(best)) best = vt - at;
    if (std::abs(best) > 0.25) continue;  // no partner
    sum += best;
    worst = std::max(worst, std::abs(best));
    offsets.push_back(best);
    ++pairs;
  }
  std::printf("per beat (ms):");
  for (double o : offsets) std::printf(" %+.0f", o * 1000);
  std::printf("\n");
  if (!offsets.empty()) {
    std::sort(offsets.begin(), offsets.end());
    std::printf("median offset: %+.1f ms\n", offsets[offsets.size() / 2] * 1000);
  }
  if (pairs) std::printf("A/V offset (picture - sound): mean %+.1f ms, worst %.1f ms over %d beats (one frame = %.1f ms)\n",
                         sum / pairs * 1000, worst * 1000, pairs, 1000 / v.fps);
  return 0;
}
