// M7d: ISF size expressions and multi-pass metadata.
#include <cmath>
#include <filesystem>
#include <fstream>

#include "core/isf_meta.h"
#include "test.h"

using namespace palantir::core;
namespace fs = std::filesystem;

TEST(isf_size_expressions) {
  CHECK(evalIsfExpr("$WIDTH/2", 1920, 1080, -1) == 960);
  CHECK(evalIsfExpr("floor($HEIGHT * 0.33)", 1920, 1080, -1) == 356);
  CHECK(evalIsfExpr("max($WIDTH, $HEIGHT) - 20", 640, 480, -1) == 620);
  CHECK(evalIsfExpr("(1 + 2) * -3", 0, 0, -1) == -9);
  CHECK(evalIsfExpr("", 10, 10, 77) == 77);
  CHECK(evalIsfExpr("$DEPTH", 10, 10, 5) == 5);     // unknown variable
  CHECK(evalIsfExpr("2 +", 10, 10, 5) == 5);        // malformed
  CHECK(evalIsfExpr("sqrt(4)", 10, 10, 5) == 5);    // unsupported function
}

TEST(isf_multipass_metadata) {
  const fs::path p = fs::temp_directory_path() / "palantir_test_passes.fs";
  std::ofstream(p) << R"(/*{ "INPUTS":[{"NAME":"inputImage","TYPE":"image"}],
    "PASSES":[{"TARGET":"half","WIDTH":"$WIDTH/2","HEIGHT":"$HEIGHT/2"},
              {"TARGET":"accum","PERSISTENT":true,"FLOAT":1},{}] }*/ void main(){})";
  IsfMeta m;
  std::string err;
  CHECK(parseIsf(p, m, err));
  CHECK(m.isEffect && m.passes.size() == 3);
  CHECK(m.passes[0].target == "half" && m.passes[0].width == "$WIDTH/2" && !m.passes[0].persistent);
  CHECK(m.passes[1].target == "accum" && m.passes[1].persistent && m.passes[1].floatBuffer);
  CHECK(m.passes[2].target.empty());
  fs::remove(p);
}
