#include "media/image.h"

#include <fstream>
#include <iterator>

#include "stb_image.h"

namespace palantir::media {

bool loadImage(const std::filesystem::path& file, Image& out, std::string& error) {
  // Read the bytes ourselves: std::filesystem handles non-ASCII paths on Windows.
  std::ifstream f(file, std::ios::binary);
  if (!f) { error = "cannot open " + file.filename().string(); return false; }
  const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (bytes.empty()) { error = file.filename().string() + " is empty"; return false; }
  int w = 0, h = 0, n = 0;
  unsigned char* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &n, 4);
  if (!px) { error = file.filename().string() + ": " + stbi_failure_reason(); return false; }
  out.width = w;
  out.height = h;
  out.rgba.assign(px, px + static_cast<size_t>(w) * h * 4);
  stbi_image_free(px);
  return true;
}

}  // namespace palantir::media
