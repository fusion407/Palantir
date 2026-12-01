// ML graph nodes: the ONNX models run on the worker thread (skipped when built without ONNX Runtime).
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

#include "core/graph.h"
#include "ml/model_runner.h"
#include "test.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace palantir;
namespace fs = std::filesystem;

namespace {
// Model files sit next to the test executable (copied by the build).
void useLocalModels() {
#ifdef _WIN32
  wchar_t buf[1024];
  GetModuleFileNameW(nullptr, buf, 1024);
  ml::setModelDir(fs::path(buf).parent_path() / "models");
#endif
}
}  // namespace

TEST(ml_nodes_are_registered) {
  using namespace core::graph;
  CHECK(findDef("depth") && findDef("depth")->category == "AI" && findDef("depth")->input("image"));
  CHECK(findDef("segment") && findDef("segment")->input("output") && !findDef("segment")->input("output")->choices.empty());
}

TEST(ml_segment_finds_a_disc_and_depth_runs) {
  if (!ml::available()) { std::printf("  (skipped: built without ONNX Runtime)\n"); return; }
  useLocalModels();
  {
    ml::ModelRunner seg(ml::ModelKind::Segment);
    CHECK(seg.waitIdle(60));
    CHECK(seg.ready() && seg.error().empty());
    const int w = seg.inputWidth(), h = seg.inputHeight();
    CHECK(w == 320 && h == 320);
    // A bright disc on a dark, slightly noisy background.
    std::vector<unsigned char> img(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        unsigned char* p = &img[(static_cast<size_t>(y) * w + x) * 4];
        const bool in = std::hypot(x - w / 2.0, y - h / 2.0) < w * 0.25;
        const unsigned char bg = static_cast<unsigned char>(20 + (x * 7 + y * 13) % 17);
        p[0] = in ? 240 : bg; p[1] = in ? 200 : bg; p[2] = in ? 60 : bg; p[3] = 255;
      }
    seg.submit(img.data(), w, h);
    CHECK(seg.waitIdle(60));
    ml::MapResult r;
    CHECK(seg.poll(r) && r.width == 320 && r.height == 320 && r.frame == 1);
    double inside = 0, outside = 0;
    int ni = 0, no = 0;
    for (int y = 0; y < r.height; ++y)
      for (int x = 0; x < r.width; ++x) {
        const double d = std::hypot(x - r.width / 2.0, y - r.height / 2.0);
        const float v = r.values[static_cast<size_t>(y) * r.width + x];
        if (d < r.width * 0.18) { inside += v; ++ni; }
        else if (d > r.width * 0.35) { outside += v; ++no; }
      }
    inside /= ni;
    outside /= no;
    std::printf("  segment on %s: %.0f ms, inside %.2f outside %.2f\n", seg.device().c_str(), r.seconds * 1000, inside, outside);
    CHECK(inside > 0.7 && outside < 0.2);
    CHECK(!seg.poll(r));  // one result per frame
  }
  {
    ml::ModelRunner depth(ml::ModelKind::Depth);
    CHECK(depth.waitIdle(60));
    CHECK(depth.ready() && depth.inputWidth() == 256);
    std::vector<unsigned char> img(256 * 256 * 4);
    for (size_t i = 0; i < img.size(); ++i) img[i] = static_cast<unsigned char>((i * 31) % 251);
    depth.submit(img.data(), 256, 256);
    CHECK(depth.waitIdle(60));
    ml::MapResult r;
    CHECK(depth.poll(r) && r.width == 256 && r.height == 256);
    float lo = 1, hi = 0;
    for (float v : r.values) { lo = std::min(lo, v); hi = std::max(hi, v); CHECK(std::isfinite(v)); }
    CHECK(lo == 0.f && hi == 1.f);  // normalized
    std::printf("  depth on %s: %.0f ms\n", depth.device().c_str(), r.seconds * 1000);
  }
  // A missing model reports an error instead of hanging.
  ml::setModelDir(fs::temp_directory_path() / "palantir_no_models");
  ml::ModelRunner missing(ml::ModelKind::Depth);
  CHECK(missing.waitIdle(10) && !missing.ready() && missing.error().find("missing") != std::string::npos);
  useLocalModels();
}
