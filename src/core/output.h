// Advanced output (docs/research feature map §9): the composition is mapped
// onto Screens made of Slices, and sampled onto LED fixtures.
//
//   Slice: input rect (composition, or one layer) -> warp grid on the screen,
//          with soft-edge blending for overlapping projectors.
//   LED fixture: pixels sampled along a line, or over a cols x rows matrix,
//          in the composition, sent as DMX over Art-Net or sACN.
//
// Coordinates are normalized with a top-left origin (y down), like the UI.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace palantir::core {

struct Vec2 {
  float x = 0, y = 0;
  bool operator==(const Vec2&) const = default;
};

struct SoftEdge {
  float left = 0, right = 0, top = 0, bottom = 0;  // blend widths, fraction of the slice
  float power = 2.f;   // curve steepness (1 = linear ramp)
  float gamma = 2.2f;  // projector gamma, so overlapping light adds up to 1
  bool operator==(const SoftEdge&) const = default;
};

struct Slice {
  uint64_t id = 0;
  std::string name = "Slice";
  bool enabled = true;
  int sourceLayer = -1;  // -1 = whole composition, else a layer index (0-based)
  uint64_t sourceGroup = 0;  // a LayerGroup id: just that group's layers, blended (wins over sourceLayer)
  float inX = 0, inY = 0, inW = 1, inH = 1;  // input rect in the composition
  int gridCols = 1, gridRows = 1;            // warp grid cells
  std::vector<Vec2> points;                  // (cols+1)*(rows+1), row-major from the top-left
  bool smooth = false;                       // Catmull-Rom between grid points instead of straight lines
  SoftEdge edge;
  float brightness = 1.f;
  std::vector<Vec2> mask;   // polygon on the screen (top-left origin); fewer than 3 points = no mask
  bool maskInvert = false;  // show only outside the polygon
  float maskFeather = 0.f;  // soft mask edge, fraction of the screen height (0 = hard edge)
  float blackLevel = 0.f;   // lift outside the soft-edge blend zones, so blacks match where projectors overlap
  bool operator==(const Slice&) const = default;
};

struct Screen {
  uint64_t id = 0;
  std::string name = "Screen";
  bool enabled = true;
  int width = 1920, height = 1080;
  int monitor = -1;  // -1 = windowed, else fullscreen on that monitor
  std::vector<Slice> slices;
  bool operator==(const Screen&) const = default;
};

enum class DmxProtocol : int { ArtNet, Sacn, Count };
enum class LedLayout : int { Line, Matrix, Count };
// Where pixel 0 of a matrix is wired.
enum class MatrixStart : int { TopLeft, TopRight, BottomLeft, BottomRight, Count };
const char* matrixStartName(MatrixStart s);
enum class ColorOrder : int { RGB, GRB, BRG, RBG, GBR, BGR, Count };
const char* dmxProtocolName(DmxProtocol p);
const char* colorOrderName(ColorOrder o);

struct LedFixture {
  uint64_t id = 0;
  std::string name = "LED strip";
  bool enabled = true;
  DmxProtocol protocol = DmxProtocol::ArtNet;
  std::string host = "255.255.255.255";  // Art-Net broadcast; for sACN empty = multicast
  int universe = 0;
  int startChannel = 1;  // 1-based
  int pixels = 60;                  // line: pixel count (a matrix uses cols * rows)
  Vec2 from{0.1f, 0.5f}, to{0.9f, 0.5f};  // line: ends; matrix: top-left and bottom-right corners
  LedLayout layout = LedLayout::Line;
  int cols = 16, rows = 16;         // matrix size
  MatrixStart start = MatrixStart::TopLeft;
  bool vertical = false;            // wired column by column instead of row by row
  bool snake = true;                // every other row (column) runs back (zig-zag wiring)
  ColorOrder order = ColorOrder::RGB;
  float brightness = 1.f;
  bool operator==(const LedFixture&) const = default;
};

struct OutputSetup {
  std::vector<Screen> screens;
  std::vector<LedFixture> fixtures;
  bool empty() const { return screens.empty() && fixtures.empty(); }
  bool operator==(const OutputSetup&) const = default;
};

// Sets a slice's warp grid to cols×rows and lays its points out over `outRect`
// (normalized screen rect; default = full screen).
void resetWarp(Slice& s, int cols, int rows, Vec2 outMin = {0, 0}, Vec2 outMax = {1, 1});
// Position on the screen of slice-local (u, v) in [0,1]², through the warp grid.
Vec2 warpPoint(const Slice& s, float u, float v);
// Even-odd point-in-polygon test (concave polygons supported).
bool pointInPolygon(const std::vector<Vec2>& poly, Vec2 p);
constexpr size_t kMaxMaskPoints = 32;

// Soft-edge output factor (gamma-encoded) for slice-local (u, v).
float softEdgeFactor(const SoftEdge& e, float u, float v);
// Mask factor at screen point p (top-left origin): 0 hidden, 1 shown, fading over
// `feather` (fraction of the screen height) on the shown side. aspect = width / height.
// Fewer than 3 points = no mask (1). Mirrors the slice shader.
float maskFactor(const std::vector<Vec2>& poly, bool invert, float feather, Vec2 p, float aspect);
// Black-level lift at slice-local (u, v): `level` outside every blend zone, 0 inside one.
float blackLift(const SoftEdge& e, float level, float u, float v);

// N projectors side by side over the composition, each overlapping its
// neighbours by `overlap` (fraction of one projector's width), soft-edged.
OutputSetup makeProjectorBlend(int projectors, float overlap, int width, int height);

// Number of pixels a fixture drives (line: pixels; matrix: cols * rows).
int fixturePixelCount(const LedFixture& f);
// Composition-space sample points of a fixture, in wiring order (pixel centres
// along its line, or across its matrix following start corner / direction / snake).
std::vector<Vec2> fixturePoints(const LedFixture& f);
// One universe's worth of DMX data for a fixture.
struct DmxFrame {
  int universe;
  std::vector<uint8_t> data;  // up to 512 channels
};
// `rgb` holds 3 bytes per fixture pixel (in fixture order). Pixels never straddle
// universes: each universe carries floor((512 - start) / 3) pixels, and the next
// universe continues at channel 1.
std::vector<DmxFrame> fixtureDmx(const LedFixture& f, const std::vector<uint8_t>& rgb);

}  // namespace palantir::core
