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

// M16: read-ahead. After a frame is shown, the next ones in the direction of
// play are decoded in the background, so asking for them is answered at once.
TEST(player_reads_ahead_in_the_direction_of_play) {
  std::vector<std::vector<unsigned char>> alpha;
  const fs::path p = writeHapM("palantir_test_readahead.mov", 8, alpha);
  {
    HapPlayer player;
    std::string err;
    CHECK(player.open(p, err));
    std::vector<uint8_t> buf;
    size_t got = 0;
    // Forward: 2, then 3 establishes the direction; 4 and 5 get decoded ahead.
    player.request(2);
    CHECK(waitFrame(player, 2, buf));
    player.request(3);
    CHECK(waitFrame(player, 3, buf));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // let the read-ahead finish
    player.request(4);
    CHECK(player.takeReady(buf, got) && got == 4);  // immediately: no waiting
    player.request(5);
    CHECK(player.takeReady(buf, got) && got == 5);
    // Wrapping at the end of a loop: 7 -> 0 is "forward".
    player.request(6);
    CHECK(waitFrame(player, 6, buf));
    player.request(7);
    CHECK(waitFrame(player, 7, buf));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    player.request(0);
    CHECK(player.takeReady(buf, got) && got == 0);
    // Backwards (reverse playback): 5, 4 -> 3 and 2 are decoded ahead.
    player.request(5);
    CHECK(waitFrame(player, 5, buf));
    player.request(4);
    CHECK(waitFrame(player, 4, buf));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    player.request(3);
    CHECK(player.takeReady(buf, got) && got == 3);
    // A frame ahead of the playhead is never shown early: going back to 4 after 3
    // shows 4 (cached) rather than anything newer.
    player.request(4);
    CHECK(waitFrame(player, 4, buf));
  }
  fs::remove(p);
}

TEST(player_without_read_ahead_and_trim) {
  std::vector<std::vector<unsigned char>> alpha;
  const fs::path p = writeHapM("palantir_test_trim.mov", 8, alpha);
  {
    HapPlayer player;
    std::string err;
    CHECK(player.open(p, err));
    std::vector<uint8_t> buf;
    size_t got = 0;
    // A thumbnail-style request decodes only that frame (playback would decode 1 + 4 ahead).
    HapPlayer::takeDecodeStats();  // reset the counters
    player.request(0, false);
    CHECK(waitFrame(player, 0, buf));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(HapPlayer::takeDecodeStats().frames == 1);
    player.request(1);  // playback: 1 plus four ahead
    CHECK(waitFrame(player, 1, buf));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(HapPlayer::takeDecodeStats().frames == 5);
    CHECK(!player.takeReady(buf, got));  // nothing newer than what is shown
    // After trim, playback starts cold but still works.
    player.trim();
    player.request(2);
    CHECK(waitFrame(player, 2, buf));
  }
  fs::remove(p);
}

// Preload: an idle clip's start frame is primed and kept, so firing it shows frame 0 at once.
TEST(player_prime_keeps_the_start_frame) {
  std::vector<std::vector<unsigned char>> alpha;
  const fs::path p = writeHapM("palantir_test_prime.mov", 8, alpha);
  {
    HapPlayer player;
    std::string err;
    CHECK(player.open(p, err));
    std::vector<uint8_t> buf;
    size_t got = 0;
    // Play a little, stop at 5.
    for (size_t f = 3; f <= 5; ++f) { player.request(f); CHECK(waitFrame(player, f, buf)); }
    // Idle: prime the start frame, then trim (the idle cleanup) - the start frame survives.
    player.prime({0});
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    player.trim();
    HapPlayer::takeDecodeStats();
    // Fire: frame 0 is there immediately, without another decode of it.
    player.request(0);
    CHECK(player.takeReady(buf, got) && got == 0);
    CHECK(!buf.empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(HapPlayer::takeDecodeStats().frames == 4);  // only the read-ahead 1..4
    // Priming again while it is already there decodes nothing.
    player.prime({0});
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(HapPlayer::takeDecodeStats().frames == 0);
  }
  fs::remove(p);
}

// M21: cue frames are preloaded too, so a jump to a cue is answered at once.
TEST(player_prime_preloads_cue_frames) {
  std::vector<std::vector<unsigned char>> alpha;
  const fs::path p = writeHapM("palantir_test_cues.mov", 40, alpha);
  {
    HapPlayer player;
    std::string err;
    CHECK(player.open(p, err));
    std::vector<uint8_t> buf;
    size_t got = 0;
    player.prime({0, 30, 35});  // start frame + two cue frames
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    player.request(30);  // jump to a cue
    CHECK(player.takeReady(buf, got) && got == 30);
    player.trim();  // idle cleanup keeps the preloads
    player.request(35);
    CHECK(player.takeReady(buf, got) && got == 35);
    // A far-away preloaded frame (0 is 20 behind, 30 is ahead) is never shown as a stand-in
    // for a frame still decoding: either frame 20 itself, or nothing new.
    player.request(20);
    size_t got2 = 99;
    if (player.takeReady(buf, got2)) CHECK(got2 == 20);
  }
  fs::remove(p);
}
