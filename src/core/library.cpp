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

fs::path createLibraryFolder(const fs::path& parent, const std::string& raw, std::string& message) {
  std::string name = raw;
  while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();  // Windows drops these
  while (!name.empty() && name.front() == ' ') name.erase(name.begin());
  if (name.empty()) { message = "Type a name for the folder"; return {}; }
  for (char c : name)
    if (c == '/' || c == 92 || c == ':' || c == '*' || c == '?' || c == 34 || c == '<' || c == '>' || c == '|' ||
        static_cast<unsigned char>(c) < 32) {
      message = "A folder name can't contain / \\ : * ? \" < > |";
      return {};
    }
  if (name == "." || name == "..") { message = "That name can't be used"; return {}; }
  const fs::path dir = parent / fs::path(reinterpret_cast<const char8_t*>(name.c_str()));
  std::error_code ec;
  if (fs::exists(dir, ec)) { message = "\"" + name + "\" already exists"; return {}; }
  if (!fs::create_directories(dir, ec)) { message = "Couldn't make \"" + name + "\": " + ec.message(); return {}; }
  message = "Made folder " + name;
  return dir;
}

fs::path moveIntoFolder(const fs::path& src, const fs::path& dir, std::string& message) {
  std::error_code ec;
  const fs::path dst = dir / src.filename();
  if (fs::equivalent(src.parent_path(), dir, ec)) { message.clear(); return src; }  // already there
  if (fs::exists(dst, ec)) { message = dir.filename().string() + " already has a " + src.filename().string(); return {}; }
  fs::create_directories(dir, ec);
  fs::rename(src, dst, ec);
  if (ec) {
    message = "Couldn't move " + src.filename().string() + ": " + ec.message() + " (is it in use?)";
    return {};
  }
  message = "Moved " + src.filename().string() + " to " + dir.filename().string() + "/";
  return dst;
}

bool removeEmptyFolder(const fs::path& dir, std::string& message) {
  std::error_code ec;
  if (!fs::is_empty(dir, ec)) { message = dir.filename().string() + " isn't empty: move its files out first"; return false; }
  if (!fs::remove(dir, ec)) { message = "Couldn't remove " + dir.filename().string() + ": " + ec.message(); return false; }
  message = "Removed folder " + dir.filename().string();
  return true;
}

}  // namespace palantir::core
