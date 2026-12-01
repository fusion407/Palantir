// NDI(R) send -> discover -> receive on this machine (skipped without the NDI runtime).
#include <chrono>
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
}
