#include "core/output.h"

#include <algorithm>
#include <cmath>

namespace palantir::core {

const char* dmxProtocolName(DmxProtocol p) {
  return p == DmxProtocol::Sacn ? "sACN (E1.31)" : "Art-Net";
}

const char* colorOrderName(ColorOrder o) {
  static constexpr const char* n[] = {"RGB", "GRB", "BRG", "RBG", "GBR", "BGR"};
  const int i = static_cast<int>(o);
  return i >= 0 && i < static_cast<int>(ColorOrder::Count) ? n[i] : "RGB";
}

void resetWarp(Slice& s, int cols, int rows, Vec2 outMin, Vec2 outMax) {
  s.gridCols = std::clamp(cols, 1, 16);
  s.gridRows = std::clamp(rows, 1, 16);
  s.points.clear();
  for (int r = 0; r <= s.gridRows; ++r)
    for (int c = 0; c <= s.gridCols; ++c)
      s.points.push_back({outMin.x + (outMax.x - outMin.x) * c / s.gridCols, outMin.y + (outMax.y - outMin.y) * r / s.gridRows});
}

namespace {

Vec2 gridAt(const Slice& s, int c, int r) {
  c = std::clamp(c, 0, s.gridCols);
  r = std::clamp(r, 0, s.gridRows);
  return s.points[static_cast<size_t>(r) * (s.gridCols + 1) + c];
}

// Catmull-Rom; end points are extrapolated so edges stay straight-ish.
float cr(float p0, float p1, float p2, float p3, float t) {
  const float t2 = t * t, t3 = t2 * t;
  return 0.5f * (2 * p1 + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (-p0 + 3 * p1 - 3 * p2 + p3) * t3);
}

Vec2 crRow(const Slice& s, int r, int c, float t) {
  auto at = [&](int cc) {
    if (cc < 0) { const Vec2 a = gridAt(s, 0, r), b = gridAt(s, 1, r); return Vec2{2 * a.x - b.x, 2 * a.y - b.y}; }
    if (cc > s.gridCols) {
      const Vec2 a = gridAt(s, s.gridCols, r), b = gridAt(s, s.gridCols - 1, r);
      return Vec2{2 * a.x - b.x, 2 * a.y - b.y};
    }
    return gridAt(s, cc, r);
  };
  const Vec2 p0 = at(c - 1), p1 = at(c), p2 = at(c + 1), p3 = at(c + 2);
  return {cr(p0.x, p1.x, p2.x, p3.x, t), cr(p0.y, p1.y, p2.y, p3.y, t)};
}

}  // namespace

Vec2 warpPoint(const Slice& s, float u, float v) {
  if (s.points.size() != static_cast<size_t>((s.gridCols + 1) * (s.gridRows + 1))) return {u, v};
  const float fu = std::clamp(u, 0.f, 1.f) * s.gridCols, fv = std::clamp(v, 0.f, 1.f) * s.gridRows;
  const int c = std::min(static_cast<int>(fu), s.gridCols - 1), r = std::min(static_cast<int>(fv), s.gridRows - 1);
  const float tu = fu - c, tv = fv - r;
  if (!s.smooth || (s.gridCols < 2 && s.gridRows < 2)) {
    const Vec2 a = gridAt(s, c, r), b = gridAt(s, c + 1, r), d = gridAt(s, c, r + 1), e = gridAt(s, c + 1, r + 1);
    const float x = (a.x * (1 - tu) + b.x * tu) * (1 - tv) + (d.x * (1 - tu) + e.x * tu) * tv;
    const float y = (a.y * (1 - tu) + b.y * tu) * (1 - tv) + (d.y * (1 - tu) + e.y * tu) * tv;
    return {x, y};
  }
  // Smooth: Catmull-Rom along rows, then across the four neighbouring rows.
  Vec2 rows[4];
  for (int k = 0; k < 4; ++k) {
    const int rr = r - 1 + k;
    if (rr < 0) { const Vec2 a = crRow(s, 0, c, tu), b = crRow(s, 1, c, tu); rows[k] = {2 * a.x - b.x, 2 * a.y - b.y}; }
    else if (rr > s.gridRows) {
      const Vec2 a = crRow(s, s.gridRows, c, tu), b = crRow(s, s.gridRows - 1, c, tu);
      rows[k] = {2 * a.x - b.x, 2 * a.y - b.y};
    } else rows[k] = crRow(s, rr, c, tu);
  }
  return {cr(rows[0].x, rows[1].x, rows[2].x, rows[3].x, tv), cr(rows[0].y, rows[1].y, rows[2].y, rows[3].y, tv)};
}

bool pointInPolygon(const std::vector<Vec2>& poly, Vec2 p) {
  bool inside = false;
  for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
    const Vec2 a = poly[i], b = poly[j];
    if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) inside = !inside;
  }
  return inside;
}

float softEdgeFactor(const SoftEdge& e, float u, float v) {
  // Ramp in linear light: f(x) = x^p / (x^p + (1-x)^p), so two overlapping
  // ramps sum to exactly 1; then gamma-encode for the projector.
  auto ramp = [&](float x) {
    x = std::clamp(x, 0.f, 1.f);
    const float a = std::pow(x, e.power), b = std::pow(1.f - x, e.power);
    return a + b > 0 ? a / (a + b) : 1.f;
  };
  float f = 1.f;
  if (e.left > 0) f *= ramp(u / e.left);
  if (e.right > 0) f *= ramp((1.f - u) / e.right);
  if (e.top > 0) f *= ramp(v / e.top);
  if (e.bottom > 0) f *= ramp((1.f - v) / e.bottom);
  return std::pow(f, 1.f / std::max(0.1f, e.gamma));
}

OutputSetup makeProjectorBlend(int projectors, float overlap, int width, int height) {
  OutputSetup o;
  projectors = std::clamp(projectors, 1, 16);
  overlap = std::clamp(overlap, 0.f, 0.9f);
  // Total width in projector units: n - (n-1)*overlap.
  const float span = projectors - (projectors - 1) * overlap;
  const float w = 1.f / span;            // one projector's width in composition units
  const float step = w * (1.f - overlap);
  for (int i = 0; i < projectors; ++i) {
    Screen sc;
    sc.name = "Projector " + std::to_string(i + 1);
    sc.width = width;
    sc.height = height;
    Slice sl;
    sl.name = "Slice";
    sl.inX = i * step;
    sl.inW = w;
    sl.inY = 0;
    sl.inH = 1;
    resetWarp(sl, 1, 1);
    if (i > 0) sl.edge.left = overlap;
    if (i + 1 < projectors) sl.edge.right = overlap;
    sc.slices.push_back(sl);
    o.screens.push_back(sc);
  }
  return o;
}

const char* matrixStartName(MatrixStart s) {
  switch (s) {
    case MatrixStart::TopLeft: return "top-left";
    case MatrixStart::TopRight: return "top-right";
    case MatrixStart::BottomLeft: return "bottom-left";
    case MatrixStart::BottomRight: return "bottom-right";
    default: return "top-left";
  }
}

namespace {
float segmentDistance(Vec2 p, Vec2 a, Vec2 b) {
  const float dx = b.x - a.x, dy = b.y - a.y;
  const float len2 = dx * dx + dy * dy;
  float t = len2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2 : 0.f;
  t = std::clamp(t, 0.f, 1.f);
  const float ex = a.x + dx * t - p.x, ey = a.y + dy * t - p.y;
  return std::sqrt(ex * ex + ey * ey);
}
}  // namespace

float maskFactor(const std::vector<Vec2>& poly, bool invert, float feather, Vec2 p, float aspect) {
  if (poly.size() < 3) return 1.f;
  if (pointInPolygon(poly, p) == invert) return 0.f;
  if (feather <= 0.f) return 1.f;
  // Distance to the outline in screen-height units (x scaled by the aspect ratio).
  float d = 1e9f;
  for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
    d = std::min(d, segmentDistance({p.x * aspect, p.y}, {poly[i].x * aspect, poly[i].y}, {poly[j].x * aspect, poly[j].y}));
  const float t = std::clamp(d / feather, 0.f, 1.f);
  return t * t * (3.f - 2.f * t);  // smoothstep
}

float blackLift(const SoftEdge& e, float level, float u, float v) {
  const bool inBlend = (e.left > 0 && u < e.left) || (e.right > 0 && u > 1.f - e.right) ||
                       (e.top > 0 && v < e.top) || (e.bottom > 0 && v > 1.f - e.bottom);
  return inBlend ? 0.f : std::max(0.f, level);
}

int fixturePixelCount(const LedFixture& f) {
  return f.layout == LedLayout::Matrix ? std::max(0, f.cols) * std::max(0, f.rows) : std::max(0, f.pixels);
}

std::vector<Vec2> fixturePoints(const LedFixture& f) {
  std::vector<Vec2> pts;
  if (f.layout == LedLayout::Matrix) {
    const int cols = std::max(0, f.cols), rows = std::max(0, f.rows);
    for (int k = 0; k < cols * rows; ++k) {
      int r, c;
      if (!f.vertical) {
        r = k / cols; c = k % cols;
        if (f.snake && r % 2 == 1) c = cols - 1 - c;
      } else {
        c = k / rows; r = k % rows;
        if (f.snake && c % 2 == 1) r = rows - 1 - r;
      }
      if (f.start == MatrixStart::TopRight || f.start == MatrixStart::BottomRight) c = cols - 1 - c;
      if (f.start == MatrixStart::BottomLeft || f.start == MatrixStart::BottomRight) r = rows - 1 - r;
      pts.push_back({f.from.x + (c + 0.5f) / cols * (f.to.x - f.from.x), f.from.y + (r + 0.5f) / rows * (f.to.y - f.from.y)});
    }
    return pts;
  }
  const int n = std::max(0, f.pixels);
  for (int i = 0; i < n; ++i) {
    const float t = n == 1 ? 0.5f : static_cast<float>(i) / (n - 1);
    pts.push_back({f.from.x + (f.to.x - f.from.x) * t, f.from.y + (f.to.y - f.from.y) * t});
  }
  return pts;
}

std::vector<DmxFrame> fixtureDmx(const LedFixture& f, const std::vector<uint8_t>& rgb) {
  static constexpr int kOrder[][3] = {{0, 1, 2}, {1, 0, 2}, {2, 0, 1}, {0, 2, 1}, {1, 2, 0}, {2, 1, 0}};
  const int* ord = kOrder[std::clamp(static_cast<int>(f.order), 0, 5)];
  std::vector<DmxFrame> frames;
  std::vector<size_t> used;
  int universe = f.universe, channel = std::clamp(f.startChannel, 1, 512) - 1;
  const int n = std::min<int>(fixturePixelCount(f), static_cast<int>(rgb.size() / 3));
  for (int p = 0; p < n; ++p) {
    if (channel + 3 > 512) { ++universe; channel = 0; }
    if (frames.empty() || frames.back().universe != universe) frames.push_back({universe, std::vector<uint8_t>(512, 0)});
    auto& d = frames.back().data;
    for (int k = 0; k < 3; ++k) {
      const float v = rgb[static_cast<size_t>(p) * 3 + ord[k]] * std::clamp(f.brightness, 0.f, 1.f);
      d[static_cast<size_t>(channel + k)] = static_cast<uint8_t>(std::lround(v));
    }
    channel += 3;
    used.resize(frames.size(), 0);
    used.back() = static_cast<size_t>(channel);
  }
  // Send up to the last channel the fixture uses in each universe (even length: Art-Net requires it).
  for (size_t i = 0; i < frames.size(); ++i) frames[i].data.resize(std::min<size_t>(512, used[i] + (used[i] % 2)));
  return frames;
}

}  // namespace palantir::core
