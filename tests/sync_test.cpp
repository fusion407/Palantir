// Ableton Link: clock alignment, the engine command, the wrapper and REST.
#include <cmath>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "core/engine.h"
#include "sync/link_sync.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;

TEST(clock_align_takes_external_tempo_and_phase) {
  Clock c;
  c.setBpm(100, 0);
  c.align(128, 33.5, 10.0);
  CHECK(c.bpm() == 128 && std::abs(c.beatsAt(10.0) - 33.5) < 1e-9);
  CHECK(std::abs(c.beatsAt(10.5) - (33.5 + 128.0 / 120.0)) < 1e-9);
  c.align(1000, 0, 11);  // clamped
  CHECK(c.bpm() == Clock::kMaxBpm);
}

TEST(sync_clock_counts_as_a_change_only_when_tempo_moves) {
  Engine e(makeDefaultComposition(1, 1));
  e.setTime(5.0);
  const auto rev = e.revision();
  CHECK(e.apply(cmd::SyncClock{140, 12.25}));  // tempo changed
  CHECK(e.clock().bpm() == 140 && std::abs(e.beats() - 12.25) < 1e-9);
  const auto rev2 = e.revision();
  CHECK(rev2 > rev);
  CHECK(!e.apply(cmd::SyncClock{140, 12.5}));  // phase only: no state change, but applied
  CHECK(e.revision() == rev2 && std::abs(e.beats() - 12.5) < 1e-9);
  CHECK(!e.canUndo());
}

TEST(link_wrapper_pushes_local_tempo) {
  sync::LinkSync link(120);  // not enabled: a local session only, no network
  CHECK(!link.enabled() && link.peers() == 0);
  auto s = link.update(120);
  CHECK(std::abs(s.bpm - 120) < 1e-6);
  s = link.update(133);  // a local edit goes to the session
  CHECK(std::abs(s.bpm - 133) < 1e-6);
  const double b0 = link.update(133).beats;
  const double b1 = link.update(133).beats;
  CHECK(b1 >= b0);  // the beat moves forward
}

TEST(rest_tempo_link_field) {
  Engine e(makeDefaultComposition(1, 1));
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const Command& c) { return e.apply(c); };
  api::HttpRequest r;
  r.method = "PUT";
  r.path = "/api/v1/tempo";
  r.body = R"({"link":true})";
  CHECK(api::handleRequest(r, ctx).status == 400);  // not available
  bool on = false;
  ctx.setLink = [&](bool v) { on = v; };
  ctx.linkPeers = [&] { return on ? 2 : -1; };
  CHECK(api::handleRequest(r, ctx).status == 200 && on);
  r.method = "GET";
  auto j = nlohmann::json::parse(api::handleRequest(r, ctx).body);
  CHECK(j["link"]["enabled"] == true && j["link"]["peers"] == 2);
  r.method = "PUT";
  r.body = R"({})";
  CHECK(api::handleRequest(r, ctx).status == 400);
}
