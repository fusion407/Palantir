// Still-image decoding for graph Image nodes.
#include <cstdio>
#include <filesystem>
#include <vector>

#include "media/image.h"
#include "stb_image_write.h"
#include "test.h"

using namespace palantir;
namespace fs = std::filesystem;

TEST(image_decodes_png_rgba_top_row_first) {
  // 3x2 RGB: top row red, green, blue; bottom row white.
  const unsigned char px[] = {255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
  const fs::path file = fs::temp_directory_path() / "palantir_test_image.png";
  CHECK(stbi_write_png(file.string().c_str(), 3, 2, 3, px, 9) != 0);
  media::Image img;
  std::string err;
  CHECK(media::loadImage(file, img, err));
  CHECK(img.width == 3 && img.height == 2 && img.rgba.size() == 24);
  CHECK(img.rgba[0] == 255 && img.rgba[1] == 0 && img.rgba[3] == 255);    // red, opaque
  CHECK(img.rgba[8] == 0 && img.rgba[10] == 255);                         // blue
  CHECK(img.rgba[12] == 255 && img.rgba[13] == 255 && img.rgba[14] == 255);  // bottom row white
  fs::remove(file);
  CHECK(!media::loadImage(fs::temp_directory_path() / "palantir_no_such_image.png", img, err) && !err.empty());
  const fs::path junk = fs::temp_directory_path() / "palantir_test_junk.png";
  { std::FILE* f = std::fopen(junk.string().c_str(), "wb"); std::fputs("not an image", f); std::fclose(f); }
  CHECK(!media::loadImage(junk, img, err));
  fs::remove(junk);
}
