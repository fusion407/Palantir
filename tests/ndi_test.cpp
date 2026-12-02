// NDI(R) send -> discover -> receive on this machine (skipped without the NDI runtime).
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "core/model.h"
#include "test.h"
#include "video/ndi_io.h"

using namespace palantir;

TEST(ndi_source_kind) {
  CHECK(core::isLiveSource(core::SourceKind::Ndi) && core::isLiveSource(core::SourceKind::Spout));
  CHECK(!core::isLiveSource(core::SourceKind::Movie));
}

TEST(ndi_loopback_send_find_receive) {
  std::string why;
  if (!video::ndiAvailable(&why)) { std::printf("  (skipped: %s)\n", why.c_str()); return; }
  const int w = 320, h = 180;
  std::vector<unsigned char> pattern(static_cast<size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      unsigned char* p = &pattern[(static_cast<size_t>(y) * w + x) * 4];
      // Smooth ramps (NDI compresses video, so sharp edges would blur); distinct per channel.
      p[0] = static_cast<unsigned char>(x * 255 / (w - 1)); p[1] = static_cast<unsigned char>(y * 255 / (h - 1)); p[2] = 60; p[3] = 255;
    }
  // Unique per run: a sender from a previous run can linger in discovery for a few seconds.
  const std::string name = "Palantir loopback test " +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 100000);
  video::NdiSender sender;
  CHECK(sender.sendRGBA(name, pattern.data(), w, h, 30));
  CHECK(sender.active());

  // Discover it (this machine's senders are listed as "MACHINE (name)").
  std::string found;
  const auto t0 = std::chrono::steady_clock::now();
  while (found.empty() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(10)) {
    for (auto& s : video::ndiSources())
      if (s.find("(" + name + ")") != std::string::npos) found = s;
    sender.sendRGBA(name, pattern.data(), w, h, 30);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  std::printf("  found \"%s\" after %.1f s\n", found.c_str(),
              std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  CHECK(!found.empty());
  if (found.empty()) return;

  video::NdiReceiver receiver;
  std::vector<unsigned char> got;
  int gw = 0, gh = 0;
  bool ok = false;
  const auto t1 = std::chrono::steady_clock::now();
  while (!ok && std::chrono::steady_clock::now() - t1 < std::chrono::seconds(10)) {
    sender.sendRGBA(name, pattern.data(), w, h, 30);
    ok = receiver.receiveRGBA(found, got, gw, gh);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  }
  CHECK(ok && gw == w && gh == h);
  if (!ok) return;
  // NDI compresses video, so compare with a tolerance.
  int worst = 0;
  for (size_t i = 0; i < got.size(); ++i) worst = std::max(worst, std::abs(int(got[i]) - int(pattern[i])));
  std::printf("  received %dx%d, largest channel difference %d\n", gw, gh, worst);
  CHECK(worst <= 24);
  CHECK(sender.connections() >= 1);
  // Sound with the picture (M23): a stereo tone, 0.5 on the left, 0.25 on the right.
  std::vector<float> tone(2 * 800);
  for (size_t i = 0; i < 800; ++i) {
    const float s = static_cast<float>(std::sin(2 * 3.14159265358979 * 440.0 * static_cast<double>(i) / 48000.0));
    tone[2 * i] = 0.5f * s;
    tone[2 * i + 1] = 0.25f * s;
  }
  const auto t2 = std::chrono::steady_clock::now();
  while (receiver.audioStats().frames < 48000 && std::chrono::steady_clock::now() - t2 < std::chrono::seconds(10)) {
    sender.sendRGBA(name, pattern.data(), w, h, 60);
    CHECK(sender.sendAudio(tone.data(), 800, 2, 48000));
    receiver.receiveRGBA(found, got, gw, gh);
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }
  const auto a = receiver.audioStats();
  std::printf("  received sound: %d channel(s) at %d Hz, %llu frames, peaks %.3f / %.3f\n", a.channels, a.rate,
              static_cast<unsigned long long>(a.frames), a.peak[0], a.peak[1]);
  CHECK(a.channels == 2 && a.rate == 48000 && a.frames >= 48000);
  CHECK(std::abs(a.peak[0] - 0.5f) < 0.02f && std::abs(a.peak[1] - 0.25f) < 0.02f);
}
