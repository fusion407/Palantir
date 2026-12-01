// M7b: decks.
#include <filesystem>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "control/router.h"
#include "core/engine.h"
#include "core/serialize.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;
namespace fs = std::filesystem;

namespace {
ClipSource gen(const char* p) { return {SourceKind::Generator, p}; }
}

TEST(decks_switch_keeps_playing_clip_held) {
  Engine e(makeDefaultComposition(2, 2));
  e.apply(cmd::AssignClip{0, 0, gen("a.fs"), "A"});
  e.apply(cmd::AssignClip{1, 1, gen("b.fs"), "B"});
  e.apply(cmd::TriggerClip{0, 0});
  const uint64_t playingId = e.composition().clipAt(0, 0)->id;
  CHECK(e.apply(cmd::AddDeck{"Second"}));
  const auto& c = e.composition();
  CHECK(c.decks.size() == 2 && c.activeDeck == 1 && c.decks[1].name == "Second");
  CHECK(!c.clipAt(0, 0) && !c.clipAt(1, 1) && c.columns.size() == 2);  // a fresh grid
  CHECK(c.layers[0].activeColumn == kHeld && c.playingClip(c.layers[0])->id == playingId);  // still playing
  e.apply(cmd::AssignClip{0, 1, gen("c.fs"), "C"});
  CHECK(e.apply(cmd::TriggerClip{0, 1}));
  CHECK(e.composition().layers[0].activeColumn == 1 && !e.composition().layers[0].held);  // replaced
  CHECK(e.apply(cmd::SelectDeck{0}));
  CHECK(e.composition().clipAt(0, 0)->name == "A" && e.composition().clipAt(1, 1)->name == "B");
  CHECK(e.composition().playingClip(e.composition().layers[0])->name == "C");  // C held over from deck 2
  CHECK(e.apply(cmd::SelectDeck{1}));
  CHECK(e.composition().clipAt(0, 1)->name == "C");
  CHECK(!e.apply(cmd::SelectDeck{5}));
}

TEST(decks_rename_remove_undo) {
  Engine e(makeDefaultComposition(1, 1));
  e.apply(cmd::AssignClip{0, 0, gen("a.fs"), "A"});
  e.apply(cmd::AddDeck{""});
  CHECK(e.composition().decks[1].name == "Deck 2");
  CHECK(e.apply(cmd::RenameDeck{1, "Drop"}) && e.composition().decks[1].name == "Drop");
  CHECK(e.apply(cmd::RemoveDeck{1}));
  CHECK(e.composition().decks.size() == 1 && e.composition().activeDeck == 0 && e.composition().clipAt(0, 0)->name == "A");
  CHECK(!e.apply(cmd::RemoveDeck{0}));  // never remove the last deck
  CHECK(e.undo());
  CHECK(e.composition().decks.size() == 2 && e.composition().activeDeck == 1);
}

TEST(decks_save_and_load) {
  Engine e(makeDefaultComposition(2, 2));
  e.apply(cmd::AssignClip{0, 0, gen("a.fs"), "A"});
  e.apply(cmd::AddDeck{"Chorus"});
  e.apply(cmd::AssignClip{1, 1, gen("b.fs"), "B"});
  e.apply(cmd::AddColumn{});
  e.apply(cmd::SelectDeck{0});
  const fs::path file = fs::temp_directory_path() / "palantir_test_decks.palantir";
  std::string err;
  CHECK(saveComposition({e.composition(), 120}, file, err));
  CompositionFile f;
  std::vector<std::string> warnings;
  CHECK(loadComposition(file, f, warnings, err));
  Engine l(f.comp);
  CHECK(l.composition().decks.size() == 2 && l.composition().activeDeck == 0 && l.composition().decks[1].name == "Chorus");
  CHECK(l.composition().clipAt(0, 0)->name == "A" && l.composition().columns.size() == 2);
  CHECK(l.apply(cmd::SelectDeck{1}));
  CHECK(l.composition().columns.size() == 3 && l.composition().clipAt(1, 1)->name == "B" && !l.composition().clipAt(0, 0));
  fs::remove(file);
}

TEST(decks_over_rest_and_osc) {
  Engine engine(makeDefaultComposition(1, 1));
  api::ApiContext ctx;
  ctx.engine = &engine;
  ctx.apply = [&](const Command& c) { return engine.apply(c); };
  auto call = [&](const std::string& m, const std::string& path, const std::string& body = "") {
    api::HttpRequest r;
    r.method = m;
    r.path = path;
    r.body = body;
    return api::handleRequest(r, ctx);
  };
  CHECK(call("POST", "/api/v1/decks", R"({"name":"B side"})").status == 201 && engine.composition().activeDeck == 1);
  CHECK(call("POST", "/api/v1/decks/1/select").status == 200 && engine.composition().activeDeck == 0);
  CHECK(call("PUT", "/api/v1/decks/2", R"({"name":"Encore"})").status == 200 && engine.composition().decks[1].name == "Encore");
  const auto s = nlohmann::json::parse(call("GET", "/api/v1/composition").body);
  CHECK(s["decks"].size() == 2 && s["activeDeck"] == 1);
  CHECK(call("POST", "/api/v1/decks/9/select").status == 404);
  control::Router r;
  std::vector<Command> out;
  control::Event ev;
  ev.kind = control::InputKind::Osc;
  ev.address = "/palantir/decks/2/select";
  ev.value = 1;
  CHECK(r.handle(ev, engine, out) && out.size() == 1);
  for (auto& c : out) engine.apply(c);
  CHECK(engine.composition().activeDeck == 1);
}
