// Art-Net discovery: ArtPoll / ArtPollReply packets and a loopback discovery.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include <nlohmann/json.hpp>

#include "api/rest_api.h"
#include "control/artnet.h"
#include "core/engine.h"
#include "test.h"

using namespace palantir;
using namespace palantir::control;

TEST(artpoll_packet_layout) {
  const auto p = artPollPacket();
  CHECK(p.size() == 14);
  CHECK(std::memcmp(p.data(), "Art-Net\0", 8) == 0);
  CHECK(p[8] == 0x00 && p[9] == 0x20);   // OpPoll 0x2000, little-endian
  CHECK(p[10] == 0 && p[11] == 14);      // protocol 14
  CHECK(isArtPoll(p.data(), p.size()));
  CHECK(!isArtPoll(p.data(), 8));
}

TEST(artpollreply_round_trip_and_universes) {
  ArtNode n;
  n.ip = "192.168.1.50";
  n.shortName = "PixLite";
  n.longName = "A long name that is exactly what the node reports";
  n.style = 0;
  n.bindIndex = 1;
  n.outputs = {0x123, 0x124, 0x125, 0x126};  // Net 1, Sub-Net 2, universes 3..6
  const uint8_t mac[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
  const auto p = artPollReplyPacket(n, mac);
  CHECK(p.size() == 239);
  CHECK(p[8] == 0x00 && p[9] == 0x21);   // OpPollReply
  CHECK(p[10] == 192 && p[13] == 50);
  CHECK(p[14] == 0x36 && p[15] == 0x19); // port 6454 little-endian
  CHECK(p[18] == 1 && p[19] == 2);       // Net, Sub-Net
  ArtNode back;
  CHECK(parseArtPollReply(p.data(), p.size(), back));
  CHECK(back.ip == "192.168.1.50" && back.shortName == "PixLite" && back.longName == n.longName);
  CHECK(back.outputs == n.outputs && back.inputs.empty());
  CHECK(back.mac == "02:11:22:33:44:55" && back.bindIndex == 1);
  // Over-long names are cut, never unterminated.
  n.shortName = std::string(40, 'x');
  CHECK(parseArtPollReply(artPollReplyPacket(n, mac).data(), 239, back) && back.shortName.size() == 17);
  // Rejects other opcodes and truncated packets; accepts an older, shorter reply (to the MAC).
  CHECK(!parseArtPollReply(p.data(), 100, back));
  CHECK(!parseArtPollReply(artPollPacket().data(), 14, back));
  CHECK(parseArtPollReply(p.data(), 207, back) && back.bindIndex == 0);
}

TEST(artnet_discovery_loopback) {
  // Two discoverers in one process share port 6454: A polls, B answers as a controller.
  ArtNetDiscovery a, b;
  std::string err;
  if (!a.start(err) || !b.start(err)) { std::printf("  (skipped: %s)\n", err.c_str()); return; }
  const auto t0 = std::chrono::steady_clock::now();
  auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  bool found = false;
  while (!found && secs() < 5) {
    a.update(secs());
    b.update(secs());
    for (auto& n : a.nodes()) found |= n.shortName == "Palantir" && n.style == 1;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  std::printf("  A sent %llu poll(s), B sent %llu repl(ies); A sees %zu node(s) after %.2f s\n",
              static_cast<unsigned long long>(a.pollsSent()), static_cast<unsigned long long>(b.repliesSent()), a.nodes().size(), secs());
  CHECK(found);
  for (auto& n : a.nodes()) CHECK(n.mac != "" && n.outputs.empty());
  // Nodes are forgotten after the timeout.
  a.update(secs() + ArtNetDiscovery::kTimeout + 1);
  bool stillThere = false;
  for (auto& n : a.nodes()) stillThere |= n.lastSeen < secs();
  CHECK(!stillThere);
}

TEST(rest_artnet_nodes) {
  core::Engine e(core::makeDefaultComposition(1, 1));
  api::ApiContext ctx;
  ctx.engine = &e;
  ctx.apply = [&](const core::Command& c) { return e.apply(c); };
  api::HttpRequest r;
  r.method = "GET";
  r.path = "/api/v1/output/artnet";
  CHECK(api::handleRequest(r, ctx).status == 404);  // not wired
  bool on = false;
  ArtNode n;
  n.ip = "10.0.0.7";
  n.shortName = "Strip ctl";
  n.outputs = {5};
  ctx.setArtnetDiscovery = [&](bool v) { on = v; };
  ctx.artnetRunning = [&] { return on; };
  ctx.artnetNodes = [&] { return std::vector<ArtNode>{n}; };
  r.method = "PUT";
  r.body = R"({"discover":true})";
  const auto res = api::handleRequest(r, ctx);
  CHECK(res.status == 200 && on);
  const auto j = nlohmann::json::parse(res.body);
  CHECK(j["discover"] == true && j["nodes"][0]["ip"] == "10.0.0.7" && j["nodes"][0]["outputs"][0] == 5);
  r.body = "{}";
  CHECK(api::handleRequest(r, ctx).status == 400);
}
