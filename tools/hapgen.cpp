// hapgen — writes procedural Hap test clips (original content, free to use).
//
//   hapgen [out-dir] [--size WxH] [--frames N] [--fps N]
//
// Produces: bars_hap.mov (Hap / DXT1), swirl_hapq.mov (Hap Q / YCoCg-DXT5),
//           orb_hapalpha.mov (Hap Alpha / DXT5), ring_hapqalpha.mov (Hap Q Alpha).

#include "stb_dxt.h"

extern "C" {
#include "hap.h"
}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "media/mov.h"

namespace fs = std::filesystem;
using Pixel = std::function<void(int x, int y, int frame, unsigned char rgba[4])>;

namespace {

constexpr float kPi = 3.14159265f;

unsigned char u8(float v) { return static_cast<unsigned char>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); }

enum class Kind { DXT1, DXT5, YCoCg, YCoCgAlpha };

bool writeClip(const fs::path& path, Kind kind, int w, int h, int frames, int fps, const Pixel& pixel) {
  const int bw = (w + 3) / 4, bh = (h + 3) / 4;
  const size_t blockBytes = kind == Kind::DXT1 ? 8 : 16;
  const bool twoPlanes = kind == Kind::YCoCgAlpha;
  std::vector<unsigned char> tex(size_t(bw) * bh * blockBytes), alphaTex(twoPlanes ? size_t(bw) * bh * 8 : 0);
  unsigned long texLen[2] = {static_cast<unsigned long>(tex.size()), static_cast<unsigned long>(alphaTex.size())};
  unsigned int format[2] = {static_cast<unsigned int>(kind == Kind::DXT1 ? HapTextureFormat_RGB_DXT1
                                                    : kind == Kind::DXT5 ? HapTextureFormat_RGBA_DXT5
                                                                         : HapTextureFormat_YCoCg_DXT5),
                            static_cast<unsigned int>(HapTextureFormat_A_RGTC1)};
  unsigned int compressor[2] = {HapCompressorSnappy, HapCompressorSnappy}, chunks[2] = {1, 1};
  const unsigned planes = twoPlanes ? 2 : 1;
  const unsigned long maxOut = HapMaxEncodedLength(planes, texLen, format, chunks);
  std::vector<unsigned char> encoded(maxOut);

  palantir::media::MovWriter mov;
  const char* fourcc = kind == Kind::DXT1 ? "Hap1" : kind == Kind::DXT5 ? "Hap5" : twoPlanes ? "HapM" : "HapY";
  if (!mov.open(path, fourcc, w, h, static_cast<uint32_t>(fps))) return false;

  unsigned char block[16 * 4], alphaBlock[16];
  for (int f = 0; f < frames; ++f) {
    for (int by = 0; by < bh; ++by) {
      for (int bx = 0; bx < bw; ++bx) {
        for (int py = 0; py < 4; ++py) {
          for (int px = 0; px < 4; ++px) {
            unsigned char* p = block + (py * 4 + px) * 4;
            const int x = std::min(bx * 4 + px, w - 1), y = std::min(by * 4 + py, h - 1);
            pixel(x, y, f, p);
            alphaBlock[py * 4 + px] = p[3];
            if (kind == Kind::YCoCg || twoPlanes) {
              // Scaled YCoCg with scale = 1: R = Co + 0.5, G = Cg + 0.5, B = 0, A = Y.
              const float r = p[0] / 255.f, g = p[1] / 255.f, b = p[2] / 255.f;
              const float Y = (r + 2 * g + b) / 4, Co = (r - b) / 2, Cg = (-r + 2 * g - b) / 4;
              p[0] = u8(Co + 128.f / 255.f);
              p[1] = u8(Cg + 128.f / 255.f);
              p[2] = 0;
              p[3] = u8(Y);
            }
          }
        }
        stb_compress_dxt_block(tex.data() + (size_t(by) * bw + bx) * blockBytes, block,
                               kind == Kind::DXT1 ? 0 : 1, STB_DXT_HIGHQUAL);
        if (twoPlanes) stb_compress_bc4_block(alphaTex.data() + (size_t(by) * bw + bx) * 8, alphaBlock);
      }
    }
    const void* in[2] = {tex.data(), alphaTex.data()};
    unsigned long used = 0;
    if (HapEncode(planes, in, texLen, format, compressor, chunks, encoded.data(), maxOut, &used) !=
        HapResult_No_Error) {
      std::fprintf(stderr, "HapEncode failed on frame %d\n", f);
      return false;
    }
    mov.addFrame(encoded.data(), used);
  }
  return mov.finish();
}

}  // namespace

int main(int argc, char** argv) {
  fs::path out = "media/test";
  int w = 960, h = 540, frames = 90, fps = 30;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &w, &h);
    else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
    else if (a == "--fps" && i + 1 < argc) fps = std::atoi(argv[++i]);
    else out = a;
  }
  fs::create_directories(out);

  // 1. Scrolling colour bars with a sweeping white line (Hap / DXT1).
  Pixel bars = [&](int x, int y, int f, unsigned char p[4]) {
    const float t = float(f) / frames;
    const float u = float(x) / w + t;
    const int bar = int(std::floor(u * 8)) & 7;
    float r = (bar & 1) ? 1.f : 0.15f, g = (bar & 2) ? 1.f : 0.15f, b = (bar & 4) ? 1.f : 0.15f;
    const float sweep = std::abs(float(y) / h - t);
    if (sweep < 0.01f) r = g = b = 1.f;
    p[0] = u8(r); p[1] = u8(g); p[2] = u8(b); p[3] = 255;
  };
  // 2. Rotating hue swirl (Hap Q / YCoCg-DXT5).
  Pixel swirl = [&](int x, int y, int f, unsigned char p[4]) {
    const float cx = float(x) / w - 0.5f, cy = (float(y) / h - 0.5f) * h / w;
    const float a = std::atan2(cy, cx) + 2 * kPi * f / frames;
    const float d = std::sqrt(cx * cx + cy * cy);
    const float hue = a + d * 18.f;
    p[0] = u8(0.5f + 0.5f * std::cos(hue));
    p[1] = u8(0.5f + 0.5f * std::cos(hue + 2.094f));
    p[2] = u8(0.5f + 0.5f * std::cos(hue + 4.189f));
    p[3] = 255;
  };
  // 3. Soft glowing orb on transparent background (Hap Alpha / DXT5).
  Pixel orb = [&](int x, int y, int f, unsigned char p[4]) {
    const float t = 2 * kPi * f / frames;
    const float ox = 0.5f + 0.3f * std::cos(t), oy = 0.5f + 0.25f * std::sin(2 * t);
    const float dx = float(x) / w - ox, dy = (float(y) / h - oy) * h / w;
    const float d = std::sqrt(dx * dx + dy * dy);
    const float alpha = std::clamp(1.f - d / 0.18f, 0.f, 1.f);
    p[0] = u8(1.f); p[1] = u8(0.55f + 0.45f * alpha); p[2] = u8(0.2f + 0.8f * alpha * alpha);
    p[3] = u8(alpha * alpha);
  };

  // 4. Pulsing ring on transparent background (Hap Q Alpha: YCoCg colour + separate alpha plane).
  Pixel ring = [&](int x, int y, int f, unsigned char p[4]) {
    const float cx = float(x) / w - 0.5f, cy = (float(y) / h - 0.5f) * h / w;
    const float d = std::sqrt(cx * cx + cy * cy);
    const float r = 0.18f + 0.06f * std::sin(2 * kPi * f / frames);
    const float a = std::clamp(1.f - std::abs(d - r) / 0.035f, 0.f, 1.f);
    const float hue = std::atan2(cy, cx);
    p[0] = u8(0.5f + 0.5f * std::cos(hue));
    p[1] = u8(0.5f + 0.5f * std::cos(hue + 2.094f));
    p[2] = u8(0.5f + 0.5f * std::cos(hue + 4.189f));
    p[3] = u8(a);
  };

  struct Job { const char* name; Kind kind; Pixel* fn; } jobs[] = {
      {"bars_hap.mov", Kind::DXT1, &bars},
      {"swirl_hapq.mov", Kind::YCoCg, &swirl},
      {"orb_hapalpha.mov", Kind::DXT5, &orb},
      {"ring_hapqalpha.mov", Kind::YCoCgAlpha, &ring},
  };
  for (auto& j : jobs) {
    const fs::path p = out / j.name;
    const bool ok = writeClip(p, j.kind, w, h, frames, fps, *j.fn);
    std::printf("%s %s (%dx%d, %d frames @ %d fps)\n", ok ? "wrote" : "FAILED", p.string().c_str(), w, h, frames, fps);
    if (!ok) return 1;
  }
  return 0;
}
