// Camera / capture-device clip sources. Opening a real device is opt-in:
// set PALANTIR_TEST_CAMERA to a device name. That test reports numbers only
// (size, rate, brightness) and keeps no image.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "core/engine.h"
#include "core/serialize.h"
#include "test.h"
#include "video/camera_io.h"

using namespace palantir;
using namespace palantir::core;

TEST(camera_clips_engine_files_and_rest) {
  CHECK(isLiveSource(SourceKind::Camera));
  Engine e(makeDefaultComposition(1, 2));
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& c) { return e.apply(c); };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/layers/1/clips/2";
  r.body = R"({"kind":"camera","sender":"Some Webcam 5000"})";
  CHECK(api::handleRequest(r, ctx).status == 201);
  const Clip* c = e.composition().clipAt(0, 1);
  CHECK(c && c->source.kind == SourceKind::Camera && c->source.path.u8string() == u8"Some Webcam 5000");
  CHECK(c->params.empty());

  const auto file = std::filesystem::temp_directory_path() / "palantir_test_camera.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  const Clip* back = f.comp.clipAt(0, 1);
  CHECK(back && back->source.kind == SourceKind::Camera && back->source.path.u8string() == u8"Some Webcam 5000");
  CHECK(warnings.empty());  // a live source is not a missing file
  std::filesystem::remove(file);

  r.method = "GET";
  r.path = "/api/v1/composition";
  const auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  CHECK(j["layers"][0]["clips"][1]["kind"] == "camera");
}

TEST(camera_devices_list_and_optional_capture) {
  const auto devices = video::cameraDevices();
  std::printf("  %zu capture device(s)\n", devices.size());
  for (auto& d : devices) std::printf("    %s\n", d.c_str());
  // An unknown device reports an error instead of hanging.
  {
    video::CameraReceiver none;
    std::vector<unsigned char> px;
    int w = 0, h = 0;
    const auto t0 = std::chrono::steady_clock::now();
    while (none.status().error.empty() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5)) {
      none.receiveRGBA("No Such Camera 123", px, w, h);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(none.status().error.find("not found") != std::string::npos);
  }
  const char* want = std::getenv("PALANTIR_TEST_CAMERA");
  if (!want || !*want) { std::printf("  (set PALANTIR_TEST_CAMERA=<name> to test capture)\n"); return; }
  video::CameraReceiver cam;
  std::vector<unsigned char> px;
  int w = 0, h = 0, got = 0;
  double mean = 0;
  const auto t0 = std::chrono::steady_clock::now();
  while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(4)) {
    if (cam.receiveRGBA(want, px, w, h)) {
      ++got;
      double sum = 0;
      for (size_t i = 0; i < px.size(); i += 4) sum += (px[i] + px[i + 1] + px[i + 2]) / 3.0;
      mean = sum / (px.size() / 4);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const auto st = cam.status();
  std::printf("  %s: %dx%d, %.1f fps captured, %d new frames seen, mean brightness %.0f/255, error \"%s\"\n", want, w, h, st.fps, got,
              mean, st.error.c_str());
  CHECK(st.error.empty() && got > 10 && w > 0 && h > 0);

  // M25: the device's modes are listed, and choosing another one reopens it in that mode.
  const auto shared = video::cameraStatus(want);
  std::printf("  %zu mode(s) offered:", shared.modes.size());
  for (auto& m : shared.modes) std::printf(" %s;", video::describe(m).c_str());
  std::printf("\n");
  CHECK(!shared.modes.empty());
  video::CameraMode other;
  for (auto& m : shared.modes)
    if (m.width != w || m.height != h) { other = m; break; }
  if (other.automatic()) { std::printf("  (only one frame size offered: mode switch not tested)\n"); return; }
  video::setCameraMode(want, other);
  int w2 = 0, h2 = 0;
  const auto t1 = std::chrono::steady_clock::now();
  while (!(w2 == other.width && h2 == other.height) && std::chrono::steady_clock::now() - t1 < std::chrono::seconds(8)) {
    cam.receiveRGBA(want, px, w2, h2);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  std::printf("  switched to %s: now %dx%d\n", video::describe(other).c_str(), w2, h2);
  CHECK(w2 == other.width && h2 == other.height);
  video::setCameraMode(want, {});
}
