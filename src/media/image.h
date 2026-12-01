// Still images (PNG, JPEG, BMP, TGA, first frame of GIF) decoded to RGBA8.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace palantir::media {

struct Image {
  int width = 0, height = 0;
  std::vector<unsigned char> rgba;  // top row first
};

bool loadImage(const std::filesystem::path& file, Image& out, std::string& error);

}  // namespace palantir::media
