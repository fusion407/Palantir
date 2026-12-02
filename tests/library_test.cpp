// Library folders: making, moving into and removing them.
#include <cstdio>
#include <filesystem>

#include "core/library.h"
#include "test.h"

using namespace palantir;
namespace fs = std::filesystem;

TEST(library_folders_make_move_remove) {
  const fs::path root = fs::temp_directory_path() / "palantir_test_folders";
  fs::remove_all(root);
  fs::create_directories(root);
  std::string msg;
  // Making folders: names are checked.
  const fs::path live = core::createLibraryFolder(root, "  Live set 1 ", msg);
  CHECK(live == root / "Live set 1" && fs::is_directory(live));
  CHECK(core::createLibraryFolder(root, "Live set 1", msg).empty() && msg.find("already exists") != std::string::npos);
  CHECK(core::createLibraryFolder(root, "a/b", msg).empty());
  CHECK(core::createLibraryFolder(root, "what?", msg).empty());
  CHECK(core::createLibraryFolder(root, "   ", msg).empty());
  CHECK(core::createLibraryFolder(root, "..", msg).empty());
  const fs::path nested = core::createLibraryFolder(live, "Intros", msg);
  CHECK(nested == live / "Intros");
  // Moving a file in, refusing to overwrite, moving back out.
  { std::FILE* f = std::fopen((root / "clip.mp4").string().c_str(), "wb"); std::fputs("x", f); std::fclose(f); }
  const fs::path moved = core::moveIntoFolder(root / "clip.mp4", nested, msg);
  CHECK(moved == nested / "clip.mp4" && fs::exists(moved) && !fs::exists(root / "clip.mp4"));
  { std::FILE* f = std::fopen((root / "clip.mp4").string().c_str(), "wb"); std::fputs("y", f); std::fclose(f); }
  CHECK(core::moveIntoFolder(root / "clip.mp4", nested, msg).empty() && msg.find("already has") != std::string::npos);
  CHECK(core::moveIntoFolder(moved, nested, msg) == moved);  // already there: nothing to do
  // Removing: only when empty.
  CHECK(!core::removeEmptyFolder(nested, msg) && fs::exists(nested));
  fs::remove(moved);
  CHECK(core::removeEmptyFolder(nested, msg) && !fs::exists(nested));
  fs::remove_all(root);
}
