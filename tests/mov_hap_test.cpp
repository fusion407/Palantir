// Round-trip: encode Hap frames → write .mov → read back → decode → compare.
#define STB_DXT_IMPLEMENTATION
#include "stb_dxt.h"

extern "C" {
#include "hap.h"
}

#include <cstring>
#include <filesystem>
#include <vector>

#include "media/hap_player.h"
#include "media/mov.h"
#include "test.h"

using namespace palantir::media;
namespace fs = std::filesystem;

namespace {

std::vector<unsigned char> solidDxt1(int w, int h, unsigned char shade) {
  unsigned char px[64];
  for (int i = 0; i < 16; ++i) { px[i * 4] = shade; px[i * 4 + 1] = 0; px[i * 4 + 2] = 255 - shade; px[i * 4 + 3] = 255; }
  unsigned char block[8];
  stb_compress_dxt_block(block, px, 0, STB_DXT_NORMAL);
  std::vector<unsigned char> tex;
  for (int i = 0; i < (w / 4) * (h / 4); ++i) tex.insert(tex.end(), block, block + 8);
  return tex;
}

void noThreads(HapDecodeWorkFunction fn, void* p, unsigned int n, void*) { for (unsigned i = 0; i < n; ++i) fn(p, i); }

}  // namespace

TEST(mov_hap_round_trip) {
  const int w = 64, h = 32, frames = 5;
  const fs::path path = fs::temp_directory_path() / "palantir_test_roundtrip.mov";
  std::vector<std::vector<unsigned char>> textures;
  {
    MovWriter mw;
    CHECK(mw.open(path, "Hap1", w, h, 25));
    for (int f = 0; f < frames; ++f) {
      textures.push_back(solidDxt1(w, h, static_cast<unsigned char>(f * 50)));
      const void* in = textures.back().data();
      unsigned long len = static_cast<unsigned long>(textures.back().size());
      unsigned int fmt = HapTextureFormat_RGB_DXT1, comp = HapCompressorSnappy, chunks = 1;
      std::vector<unsigned char> enc(HapMaxEncodedLength(1, &len, &fmt, &chunks));
      unsigned long used = 0;
      CHECK(HapEncode(1, &in, &len, &fmt, &comp, &chunks, enc.data(), static_cast<unsigned long>(enc.size()), &used) ==
            HapResult_No_Error);
      mw.addFrame(enc.data(), used);
    }
    CHECK(mw.finish());
  }

  std::string err;
  {
  MovReader r;
  CHECK(r.open(path, err));
  CHECK(r.track().codec == "Hap1");
  CHECK(r.track().width == w && r.track().height == h);
  CHECK(r.track().frameCount() == static_cast<size_t>(frames));
  CHECK(r.track().fps > 24.9 && r.track().fps < 25.1);

  for (int f = 0; f < frames; ++f) {
    std::vector<uint8_t> packet;
    CHECK(r.readFrame(static_cast<size_t>(f), packet));
    std::vector<unsigned char> out(textures[0].size());
    unsigned long used = 0;
    unsigned int fmt = 0;
    CHECK(HapDecode(packet.data(), static_cast<unsigned long>(packet.size()), 0, noThreads, nullptr, out.data(),
                    static_cast<unsigned long>(out.size()), &used, &fmt) == HapResult_No_Error);
    CHECK(fmt == HapTextureFormat_RGB_DXT1);
    CHECK(out == textures[static_cast<size_t>(f)]);
  }
  }  // reader closed before the file is removed

  HapInfo info;
  CHECK(probeHap(path, info, err));
  CHECK(info.kind == HapKind::DXT1 && info.bytesPerFrame == textures[0].size());
  fs::remove(path);
}

TEST(mov_reader_rejects_non_quicktime) {
  const fs::path path = fs::temp_directory_path() / "palantir_test_garbage.mov";
  { std::FILE* f = std::fopen(path.string().c_str(), "wb"); std::fputs("not a movie at all", f); std::fclose(f); }
  std::string err;
  {
    MovReader r;
    CHECK(!r.open(path, err));
    CHECK(!err.empty());
  }
  fs::remove(path);
}
