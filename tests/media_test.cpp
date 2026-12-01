// Missing media: finding, searching a folder, relinking (engine command, undo, REST).
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "core/engine.h"
#include "core/media_relink.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
namespace fs = std::filesystem;

namespace {
void touch(const fs::path& p) {
  fs::create_directories(p.parent_path());
  std::ofstream(p) << "x";
}
Clip movie(Composition& c, const fs::path& p) {
  Clip cl;
  cl.id = c.newId();
  cl.name = p.filename().string();
  cl.source = {SourceKind::Movie, p};
  cl.speed = makeFloatParam(c.newId(), "speed", "Speed", 1.f, 0.f, 4.f);
  return cl;
}
std::string u8s(const fs::path& p) { const auto s = p.generic_u8string(); return std::string(s.begin(), s.end()); }
}  // namespace

TEST(missing_media_find_search_and_relink) {
  const fs::path root = fs::temp_directory_path() / "palantir_relink_test";
  fs::remove_all(root);
  const fs::path gone = root / "old drive" / "Show";  // never created: everything here is "missing"
  const fs::path now = root / "new drive" / "Show";
  touch(now / "clips" / "A.MOV");            // different case: names match case-insensitively
  touch(now / "clips" / "b.mov");
  touch(now / "backup" / "old" / "a.mov");   // decoy with the same name, fewer matching parent folders
  touch(now / "fx" / "glow.fs");

  Composition c = makeDefaultComposition(2, 2);
  c.layers[0].clips[0] = movie(c, gone / "clips" / "a.mov");
  c.layers[0].clips[1] = movie(c, gone / "clips" / "b.mov");
  c.layers[1].clips[0] = movie(c, now / "clips" / "b.mov");  // present: not reported
  Clip spout;
  spout.id = c.newId();
  spout.source = {SourceKind::Spout, "Some sender"};  // live sources are never "missing"
  c.layers[1].clips[1] = spout;
  Effect fx;
  fx.id = c.newId();
  fx.path = gone / "fx" / "glow.fs";
  c.layers[1].effects.push_back(fx);
  Deck other;  // an inactive deck using the same movie
  other.id = c.newId();
  other.clips[c.layers[0].id] = {movie(c, gone / "clips" / "a.mov"), std::nullopt};
  c.decks.push_back(other);

  const auto missing = findMissingMedia(c);
  CHECK(missing.size() == 3);
  const MissingFile* a = nullptr;
  for (auto& m : missing) if (m.path.filename() == "a.mov") a = &m;
  CHECK(a && a->clips == 2 && a->effects == 0);

  std::vector<fs::path> paths;
  for (auto& m : missing) paths.push_back(m.path);
  const auto found = searchFolder(paths, root / "new drive");
  CHECK(found.size() == 3);
  CHECK(found.at(gone / "clips" / "a.mov") == now / "clips" / "A.MOV");  // not the backup/old decoy
  CHECK(found.at(gone / "clips" / "b.mov") == now / "clips" / "b.mov");
  CHECK(found.at(gone / "fx" / "glow.fs") == now / "fx" / "glow.fs");
  CHECK(searchFolder(paths, root / "nowhere").empty());

  Engine e(c);
  CHECK(e.apply(cmd::RelinkMedia{found}));
  CHECK(findMissingMedia(e.composition()).empty());
  CHECK(e.composition().layers[0].clips[0]->source.path == now / "clips" / "A.MOV");
  CHECK(e.composition().decks.back().clips.at(c.layers[0].id)[0]->source.path == now / "clips" / "A.MOV");
  CHECK(e.composition().layers[1].effects[0].path == now / "fx" / "glow.fs");
  CHECK(!e.apply(cmd::RelinkMedia{found}));  // nothing left to change
  CHECK(e.undo() && findMissingMedia(e.composition()).size() == 3);

  // REST: list, then relink by searching a folder.
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& cm) { return e.apply(cm); };
  api::HttpRequest r;
  r.method = "GET";
  r.path = "/api/v1/media/missing";
  auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  CHECK(j["missing"].size() == 3);
  r.method = "POST";
  r.path = "/api/v1/media/relink";
  r.body = "{}";
  CHECK(api::handleRequest(r, ctx).status == 400);
  r.body = nlohmann::json{{"folder", u8s(root / "new drive")}}.dump();
  const auto res = api::handleRequest(r, ctx);
  CHECK(res.status == 200);
  j = nlohmann::json::parse(res.body);
  CHECK(j["relinked"].size() == 3 && j["stillMissing"].empty());
  fs::remove_all(root);
}
