#include "core/library.h"

namespace palantir::core {

namespace fs = std::filesystem;

fs::path importIntoFolder(const fs::path& src, const fs::path& dir, std::string& message, bool* copied) {
  if (copied) *copied = false;
  std::error_code ec;
  const std::string name = src.filename().string();
  if (!fs::is_regular_file(src, ec)) { message = name + " is not a file"; return {}; }
  fs::create_directories(dir, ec);
  fs::path dst = dir / src.filename();
  if (fs::exists(dst, ec) && (fs::equivalent(src, dst, ec) || fs::file_size(dst, ec) == fs::file_size(src, ec))) {
    message = name + " is already in the library";
    return dst;
  }
  for (int n = 2; fs::exists(dst, ec); ++n)
    dst = dir / (src.stem().string() + " (" + std::to_string(n) + ")" + src.extension().string());
  fs::path part = dst;
  part += ".part";
  if (!fs::copy_file(src, part, fs::copy_options::overwrite_existing, ec)) {
    message = "Couldn't copy " + name + ": " + ec.message();
    fs::remove(part, ec);
    return {};
  }
  fs::rename(part, dst, ec);
  if (ec) {
    message = "Couldn't add " + dst.filename().string() + ": " + ec.message();
    fs::remove(part, ec);
    return {};
  }
  if (copied) *copied = true;
  message = "Added " + dst.filename().string() + " to " + dir.filename().string() + "/";
  return dst;
}

}  // namespace palantir::core
