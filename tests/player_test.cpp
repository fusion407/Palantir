// M7d: Hap player through the shared decode pool, including Hap Q Alpha.
#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>

#include "stb_dxt.h"

extern "C" {
#include "hap.h"
}

#include "media/hap_player.h"
#include "media/mov.h"
#include "test.h"

using namespace palantir::media;
namespace fs = std::filesystem;

namespace {

// Writes a Hap Q Alpha movie whose alpha plane encodes the frame number.
fs::path writeHapM(const char* name, int frames, std::vector<std::vector<unsigned char>>& alphaPlanes) {
  const int w = 32, h = 16, blocks = (w / 4) * (h / 4);
  const fs::path p = fs::temp_directory_path() / name;
  MovWriter mov;
  mov.open(p, "HapM", w, h, 30);
  for (int f = 0; f < frames; ++f) {
    std::vector<unsigned char> color(static_cast<size_t>(blocks) * 16), alpha(static_cast<size_t>(blocks) * 8);
    unsigned char px[64], a[16];
    for (int i = 0; i < 16; ++i) { px[i * 4] = 128; px[i * 4 + 1] = 128; px[i * 4 + 2] = 0; px[i * 4 + 3] = 200; a[i] = static_cast<unsigned char>(f * 20); }
    for (int b = 0; b < blocks; ++b) {
      stb_compress_dxt_block(&color[static_cast<size_t>(b) * 16], px, 1, STB_DXT_NORMAL);
      stb_compress_bc4_block(&alpha[static_cast<size_t>(b) * 8], a);
    }
    alphaPlanes.push_back(alpha);
    const void* in[2] = {color.data(), alpha.data()};
    unsigned long len[2] = {static_cast<unsigned long>(color.size()), static_cast<unsigned long>(alpha.size())};
    unsigned int fmt[2] = {HapTextureFormat_YCoCg_DXT5, HapTextureFormat_A_RGTC1}, comp[2] = {HapCompressorSnappy, HapCompressorSnappy}, chunks[2] = {1, 1};
    std::vector<unsigned char> enc(HapMaxEncodedLength(2, len, fmt, chunks));
    unsigned long used = 0;
    HapEncode(2, in, len, fmt, comp, chunks, enc.data(), static_cast<unsigned long>(enc.size()), &used);
    mov.addFrame(enc.data(), used);
  }
  mov.finish();
  return p;
}

bool waitFrame(HapPlayer& p, size_t want, std::vector<uint8_t>& buf) {
  for (int i = 0; i < 400; ++i) {
    size_t got = 0;
    if (p.takeReady(buf, got) && got == want) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

}  // namespace

TEST(hap_q_alpha_decodes_both_planes) {
  std::vector<std::vector<unsigned char>> alpha;
  const fs::path p = writeHapM("palantir_test_hapm.mov", 4, alpha);
  {
    HapInfo info;
    std::string err;
    CHECK(probeHap(p, info, err));
    CHECK(info.kind == HapKind::YCoCgAlpha && info.alphaBytes == alpha[0].size() && info.alphaGlFormat == 0x8DBB);
    HapPlayer player;
    CHECK(player.open(p, err));
    std::vector<uint8_t> buf;
    player.request(2);
    CHECK(waitFrame(player, 2, buf));
    CHECK(buf.size() == info.bytesPerFrame + info.alphaBytes);
    CHECK(std::equal(alpha[2].begin(), alpha[2].end(), buf.begin() + static_cast<std::ptrdiff_t>(info.bytesPerFrame)));
  }
  fs::remove(p);
}

TEST(decode_pool_serves_many_players) {
  std::vector<std::vector<unsigned char>> alpha;
  const fs::path p = writeHapM("palantir_test_pool.mov", 6, alpha);
  {
    CHECK(HapPlayer::poolThreads() >= 2);
    std::vector<std::unique_ptr<HapPlayer>> players;
    std::string err;
    for (int i = 0; i < 24; ++i) {  // more players than pool threads
      players.push_back(std::make_unique<HapPlayer>());
      CHECK(players.back()->open(p, err));
      players.back()->request(static_cast<size_t>(i % 6));
    }
    bool all = true;
    for (int i = 0; i < 24; ++i) {
      std::vector<uint8_t> buf;
      all &= waitFrame(*players[static_cast<size_t>(i)], static_cast<size_t>(i % 6), buf);
    }
    CHECK(all);
    // Destroying a player with a frame still queued must be safe.
    auto doomed = std::make_unique<HapPlayer>();
    doomed->open(p, err);
    doomed->request(5);
    doomed.reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  fs::remove(p);
}
