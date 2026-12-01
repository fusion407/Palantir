// M6: advanced output — warp, soft edges, projector preset, LED/DMX, persistence.
#include <cmath>
#include <cstring>

#include <nlohmann/json.hpp>

#include "control/dmx.h"
#include "core/engine.h"
#include "core/output.h"
#include "core/serialize.h"
#include "test.h"

using namespace palantir;
using namespace palantir::core;

namespace {
bool near(double a, double b, double eps = 1e-3) { return std::abs(a - b) <= eps; }
}

TEST(warp_identity_quad_and_moved_corner) {
  Slice s;
  resetWarp(s, 1, 1);
  CHECK(s.points.size() == 4);
  const Vec2 m = warpPoint(s, 0.25f, 0.75f);
  CHECK(near(m.x, 0.25) && near(m.y, 0.75));
  s.points[3] = {1.2f, 1.2f};  // drag the bottom-right corner out
  const Vec2 c = warpPoint(s, 1, 1);
  CHECK(near(c.x, 1.2) && near(c.y, 1.2));
  const Vec2 mid = warpPoint(s, 0.5f, 0.5f);
  CHECK(near(mid.x, (0 + 1 + 0 + 1.2) / 4) && near(mid.y, (0 + 0 + 1 + 1.2) / 4));
}

TEST(warp_smooth_grid_passes_through_points) {
  Slice s;
  resetWarp(s, 3, 2);
  s.smooth = true;
  s.points[5] = {0.4f, 0.6f};  // an interior point (row 1, col 1)
  const Vec2 p = warpPoint(s, 1.f / 3, 0.5f);
  CHECK(near(p.x, 0.4, 1e-4) && near(p.y, 0.6, 1e-4));  // Catmull-Rom interpolates its control points
  const Vec2 corner = warpPoint(s, 0, 0);
  CHECK(near(corner.x, 0) && near(corner.y, 0));
}

TEST(soft_edges_sum_to_one_in_linear_light) {
  SoftEdge left, right;
  right.right = 0.2f;  // projector A's right edge
  left.left = 0.2f;    // projector B's left edge
  for (int i = 0; i <= 20; ++i) {
    const float t = i / 20.f;  // position across the overlap
    const float a = std::pow(softEdgeFactor(right, 0.8f + 0.2f * t, 0.5f), 2.2f);
    const float b = std::pow(softEdgeFactor(left, 0.2f * t, 0.5f), 2.2f);
    CHECK(near(a + b, 1.0, 1e-3));
  }
  CHECK(near(softEdgeFactor(SoftEdge{}, 0.5f, 0.5f), 1.0));
}

TEST(projector_blend_preset_covers_composition) {
  const OutputSetup o = makeProjectorBlend(3, 0.2f, 1280, 720);
  CHECK(o.screens.size() == 3);
  const Slice& a = o.screens[0].slices[0];
  const Slice& c = o.screens[2].slices[0];
  CHECK(near(a.inX, 0) && near(c.inX + c.inW, 1));
  CHECK(near(a.edge.left, 0) && near(a.edge.right, 0.2) && near(c.edge.right, 0));
  const Slice& b = o.screens[1].slices[0];
  CHECK(near(a.inX + a.inW - b.inX, 0.2 * a.inW));  // overlap = 20% of one projector
}

TEST(led_fixture_points_and_dmx_universes) {
  LedFixture f;
  f.pixels = 200;
  f.universe = 4;
  f.startChannel = 1;
  f.order = ColorOrder::GRB;
  f.from = {0, 0};
  f.to = {1, 0};
  const auto pts = fixturePoints(f);
  CHECK(pts.size() == 200 && near(pts.front().x, 0) && near(pts.back().x, 1));
  std::vector<uint8_t> rgb(600);
  for (int i = 0; i < 200; ++i) { rgb[i * 3] = static_cast<uint8_t>(i); rgb[i * 3 + 1] = 200; rgb[i * 3 + 2] = 7; }
  const auto frames = fixtureDmx(f, rgb);
  CHECK(frames.size() == 2 && frames[0].universe == 4 && frames[1].universe == 5);
  CHECK(frames[0].data.size() == 510 && frames[1].data.size() == 90);  // 170 px, then 30 px
  CHECK(frames[0].data[0] == 200 && frames[0].data[1] == 0 && frames[0].data[2] == 7);   // GRB of pixel 0
  CHECK(frames[1].data[0] == 200 && frames[1].data[1] == 170);                             // pixel 170 starts universe 5
  f.brightness = 0.5f;
  CHECK(fixtureDmx(f, rgb)[0].data[0] == 100);
}

TEST(artnet_and_sacn_packet_layout) {
  const std::vector<uint8_t> data = {1, 2, 3};
  const auto a = control::artDmxPacket(0x123, 9, data);
  CHECK(a.size() == 18 + 4);  // padded to even
  CHECK(std::string(reinterpret_cast<const char*>(a.data())) == "Art-Net");
  CHECK(a[8] == 0x00 && a[9] == 0x50 && a[11] == 14 && a[12] == 9);
  CHECK(a[14] == 0x23 && a[15] == 0x01 && a[16] == 0 && a[17] == 4);
  CHECK(a[18] == 1 && a[20] == 3 && a[21] == 0);
  std::array<uint8_t, 16> cid{};
  cid[0] = 0xAB;
  const auto s = control::sacnPacket(300, 5, data, cid, "Palantir");
  CHECK(s.size() == 126 + 3);
  CHECK(std::memcmp(&s[4], "ASC-E1.17", 9) == 0);
  CHECK(((s[16] << 8) | s[17]) == (0x7000 | (110 + 3)));
  CHECK(s[22] == 0xAB && s[111] == 5 && ((s[113] << 8) | s[114]) == 300);
  CHECK(((s[123] << 8) | s[124]) == 4 && s[125] == 0 && s[126] == 1 && s[128] == 3);
  CHECK(control::sacnMulticastAddress(300) == "239.255.1.44");
}

TEST(set_output_assigns_ids_undoes_and_serializes) {
  Engine e(makeDefaultComposition(1, 1));
  OutputSetup o = makeProjectorBlend(2, 0.1f, 800, 600);
  LedFixture f;
  f.protocol = DmxProtocol::Sacn;
  f.order = ColorOrder::BGR;
  f.pixels = 12;
  o.fixtures.push_back(f);
  CHECK(e.apply(cmd::SetOutput{o}));
  const auto& out = e.composition().output;
  CHECK(out.screens.size() == 2 && out.screens[0].id != 0 && out.screens[1].slices[0].id != 0 && out.fixtures[0].id != 0);
  const nlohmann::json j = outputToJson(out);
  const OutputSetup back = outputFromJson(j);
  CHECK(back.screens.size() == 2 && near(back.screens[1].slices[0].edge.left, 0.1));
  CHECK(back.fixtures.size() == 1 && back.fixtures[0].protocol == DmxProtocol::Sacn && back.fixtures[0].order == ColorOrder::BGR);
  CHECK(back.screens[0].slices[0].points == out.screens[0].slices[0].points);
  CHECK(e.undo());
  CHECK(e.composition().output.empty());
}

TEST(polygon_masks_point_test_and_persistence) {
  // Concave "L" shape.
  const std::vector<Vec2> l = {{0.1f, 0.1f}, {0.4f, 0.1f}, {0.4f, 0.6f}, {0.9f, 0.6f}, {0.9f, 0.9f}, {0.1f, 0.9f}};
  CHECK(pointInPolygon(l, {0.2f, 0.2f}) && pointInPolygon(l, {0.8f, 0.8f}));
  CHECK(!pointInPolygon(l, {0.8f, 0.3f}) && !pointInPolygon(l, {0.95f, 0.95f}));
  CHECK(!pointInPolygon({}, {0.5f, 0.5f}));
  OutputSetup o = makeProjectorBlend(1, 0, 640, 360);
  o.screens[0].slices[0].mask = l;
  o.screens[0].slices[0].maskInvert = true;
  const OutputSetup back = outputFromJson(outputToJson(o));
  CHECK(back.screens[0].slices[0].mask == l && back.screens[0].slices[0].maskInvert);
}
