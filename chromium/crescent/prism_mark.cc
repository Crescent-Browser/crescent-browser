// Copyright 2026 Crescent Authors. MIT License.
// Port of design/prism-engine.js (crescentMesh, facetColor, drawMark and the
// facet field). Keep the constants and the random sequence in step with it.
#include "crescent/prism_mark.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "base/no_destructor.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "third_party/skia/include/core/SkPoint.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/image/image_skia.h"

namespace crescent {
namespace {

using V3 = std::array<double, 3>;
using RGB = std::array<double, 3>;
constexpr double kPi = 3.14159265358979323846;

V3 Sub(const V3& a, const V3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V3 Cross(const V3& a, const V3& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double Dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3 Norm(const V3& v) {
  double l = std::hypot(v[0], v[1], v[2]);
  if (!l) l = 1;
  return {v[0] / l, v[1] / l, v[2] / l};
}
RGB Mix(const RGB& a, const RGB& b, double t) {
  return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
}
RGB Hex(SkColor c) { return {double(SkColorGetR(c)), double(SkColorGetG(c)), double(SkColorGetB(c))}; }
SkColor ToColor(const RGB& c, SkAlpha alpha = 0xFF) {
  auto channel = [](double v) { return static_cast<U8CPU>(std::clamp(v, 0.0, 255.0)); };
  return SkColorSetARGB(alpha, channel(c[0]), channel(c[1]), channel(c[2]));
}

// mulberry32, bit-for-bit identical to prism-engine.js rand().
class Random {
 public:
  explicit Random(uint32_t seed) : seed_(seed) {}
  double operator()() {
    seed_ += 0x6D2B79F5u;
    uint32_t t = (seed_ ^ (seed_ >> 15)) * (1u | seed_);
    t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
    return static_cast<double>(t ^ (t >> 14)) / 4294967296.0;
  }

 private:
  uint32_t seed_;
};

struct Triangle {
  std::array<V3, 3> p;
  double u;
  int j;
  double k;
};

std::vector<Triangle> CrescentMesh() {
  constexpr int U = 14;
  const double c2x = 0.36, c2y = 0.27, r2 = 0.79, r1 = 1;
  const double phi = std::atan2(c2y, c2x);
  const double d = std::hypot(c2x, c2y);
  const double a = (r1 * r1 - r2 * r2 + d * d) / (2 * d);
  const double alpha = std::acos(a / r1);
  const double t0 = phi + alpha, t1 = phi - alpha + kPi * 2;
  auto beta = [&](double x, double y) { return std::atan2(y - c2y, x - c2x); };
  const double b0 = beta(std::cos(t0), std::sin(t0));
  const double b1 = beta(std::cos(t1), std::sin(t1));
  const double facing = std::atan2(-c2y, -c2x);
  auto wrap = [](double v) { return std::fmod(std::fmod(v, 2 * kPi) + 2 * kPi, 2 * kPi); };
  double span = wrap(b1 - b0);
  if (!(wrap(facing - b0) <= wrap(b1 - b0))) span -= 2 * kPi;
  constexpr std::array<double, 4> rows = {0, 0.3, 0.64, 1};
  constexpr std::array<double, 4> front = {0, 0.5, 0.38, 0};
  constexpr std::array<double, 4> back = {0, -0.24, -0.18, 0};
  Random rnd(11);
  std::vector<std::array<V3, 4>> grid, grid2;
  for (int i = 0; i <= U; ++i) {
    const double u = double(i) / U;
    const double ot = t0 + (t1 - t0) * u;
    const double ox = std::cos(ot), oy = std::sin(ot);
    const double bi = b0 + span * u;
    const double nx = c2x + r2 * std::cos(bi), ny = c2y + r2 * std::sin(bi);
    const double taper = std::pow(std::sin(kPi * u), 0.75);
    const double jitter = 0.85 + rnd() * 0.3;
    std::array<double, 4> vs;
    for (size_t j = 0; j < rows.size(); ++j)
      vs[j] = j == 0 || j == rows.size() - 1 ? rows[j] : rows[j] + (rnd() - 0.5) * 0.12;
    std::array<V3, 4> row, row2;
    for (size_t j = 0; j < rows.size(); ++j) {
      const double x = ox + (nx - ox) * vs[j], y = oy + (ny - oy) * vs[j];
      row[j] = {x, y, front[j] * taper * jitter};
      row2[j] = {x, y, back[j] * taper};
    }
    grid.push_back(row);
    grid2.push_back(row2);
  }
  double minx = 1e9, maxx = -1e9, miny = 1e9, maxy = -1e9;
  for (const auto& row : grid)
    for (const auto& p : row) {
      minx = std::min(minx, p[0]); maxx = std::max(maxx, p[0]);
      miny = std::min(miny, p[1]); maxy = std::max(maxy, p[1]);
    }
  const double cx = (minx + maxx) / 2, cy = (miny + maxy) / 2;
  const double s = 2 / std::max(maxx - minx, maxy - miny);
  auto fix = [&](const V3& p) { return V3{(p[0] - cx) * s, (p[1] - cy) * s, p[2] * s}; };
  std::vector<Triangle> tris;
  auto add = [&](const std::vector<std::array<V3, 4>>& g, bool flip) {
    for (int i = 0; i < U; ++i)
      for (int j = 0; j < 3; ++j) {
        const V3 A = fix(g[i][j]), B = fix(g[i + 1][j]), C = fix(g[i + 1][j + 1]), D = fix(g[i][j + 1]);
        std::array<std::array<V3, 3>, 2> quad = (i + j) % 2
            ? std::array<std::array<V3, 3>, 2>{{{A, B, C}, {A, C, D}}}
            : std::array<std::array<V3, 3>, 2>{{{A, B, D}, {B, C, D}}};
        for (const auto& t : quad) {
          const double area = std::abs(Cross(Sub(t[1], t[0]), Sub(t[2], t[0]))[2]);
          if (area < 1e-5) continue;
          Triangle tri;
          tri.p = flip ? std::array<V3, 3>{t[0], t[2], t[1]} : t;
          tri.u = (i + 0.5) / U;
          tri.j = j;
          tri.k = rnd() * 2 - 1;
          tris.push_back(tri);
        }
      }
  };
  add(grid, false);
  add(grid2, true);
  for (auto& t : tris) {
    const V3 n = Cross(Sub(t.p[1], t.p[0]), Sub(t.p[2], t.p[0]));
    const double zc = (t.p[0][2] + t.p[1][2] + t.p[2][2]) / 3;
    if ((zc >= 0 && n[2] < 0) || (zc < 0 && n[2] > 0)) std::swap(t.p[1], t.p[2]);
  }
  return tris;
}

const std::vector<Triangle>& Mesh() {
  static const base::NoDestructor<std::vector<Triangle>> mesh(CrescentMesh());
  return *mesh;
}

constexpr std::array<SkColor, 6> kSpectrumFacets = {
    SkColorSetRGB(0xFF, 0xE2, 0xB8), SkColorSetRGB(0xFF, 0x9A, 0xB0), SkColorSetRGB(0xC0, 0x8C, 0xFF),
    SkColorSetRGB(0x7A, 0x5C, 0xF0), SkColorSetRGB(0x46, 0xD9, 0xFF), SkColorSetRGB(0x9F, 0xF3, 0xE0)};
constexpr std::array<SkColor, 6> kMonoFacets = {
    SkColorSetRGB(0xF2, 0xF4, 0xF7), SkColorSetRGB(0xD4, 0xD9, 0xE1), SkColorSetRGB(0xAE, 0xB6, 0xC2),
    SkColorSetRGB(0x8A, 0x93, 0xA1), SkColorSetRGB(0xC9, 0xD6, 0xE6), SkColorSetRGB(0xE8, 0xEE, 0xF6)};

RGB FacetColor(const Triangle& t, AppearanceMode mode) {
  const auto& pal = mode == AppearanceMode::kMono ? kMonoFacets : kSpectrumFacets;
  const double x = std::min(0.999, std::max(0.0, t.u)) * (pal.size() - 1);
  const size_t k = static_cast<size_t>(std::floor(x));
  const RGB base = Mix(Hex(pal[k]), Hex(pal[k + 1]), x - k);
  return t.j % 2 ? Mix(base, Hex(pal[(k + 2) % pal.size()]), 0.28) : base;
}

V3 Rotate(const V3& p, double yaw, double pitch, double roll) {
  double x = p[0], y = p[1], z = p[2];
  double c = std::cos(roll), s = std::sin(roll);
  double nx = x * c - y * s, ny = x * s + y * c; x = nx; y = ny;
  c = std::cos(yaw); s = std::sin(yaw);
  nx = x * c + z * s; double nz = -x * s + z * c; x = nx; z = nz;
  c = std::cos(pitch); s = std::sin(pitch);
  ny = y * c - z * s; nz = y * s + z * c; y = ny; z = nz;
  return {x, y, z};
}

SkPath Polygon(std::initializer_list<SkPoint> points) {
  std::vector<SkPoint> list(points);
  return SkPath::Polygon(list, true);
}

}  // namespace

void PaintPrismMark(gfx::Canvas* canvas, const gfx::RectF& bounds,
                    AppearanceMode mode, float scale_fraction, bool edges) {
  const bool mono = mode == AppearanceMode::kMono;
  const double scale = std::min(bounds.width(), bounds.height()) * scale_fraction;
  const double cx = bounds.CenterPoint().x(), cy = bounds.CenterPoint().y(), f = 5.2;
  const double yaw = -0.42, pitch = 0.22, roll = -0.18;
  const V3 light = Norm({-0.45, 0.55, 0.75});
  const V3 half = Norm({light[0], light[1], light[2] + 1});
  struct Face {
    std::array<SkPoint, 3> screen;
    double z;
    SkColor color;
    bool edge;
  };
  std::vector<Face> faces;
  for (const auto& t : Mesh()) {
    std::array<V3, 3> p;
    for (int i = 0; i < 3; ++i) p[i] = Rotate(t.p[i], yaw, pitch, roll);
    const V3 n = Norm(Cross(Sub(p[1], p[0]), Sub(p[2], p[0])));
    if (n[2] <= 0) continue;
    const double lambert = std::max(0.0, Dot(n, light));
    const double spec = std::pow(std::max(0.0, Dot(n, half)), mono ? 18 : 28);
    const RGB base = FacetColor(t, mode);
    const double k = (0.4 + 0.8 * lambert) * (1 + t.k * 0.09);
    const RGB lit = Mix({base[0] * k, base[1] * k, base[2] * k}, {255, 255, 255},
                        std::min(1.0, spec * (mono ? 0.75 : 0.55)));
    Face face;
    for (int i = 0; i < 3; ++i) {
      const double q = f / (f - p[i][2]);
      face.screen[i] = SkPoint::Make(static_cast<float>(cx + p[i][0] * q * scale),
                                     static_cast<float>(cy - p[i][1] * q * scale));
    }
    face.z = (p[0][2] + p[1][2] + p[2][2]) / 3;
    face.color = ToColor(lit);
    face.edge = spec > 0.35;
    faces.push_back(face);
  }
  std::stable_sort(faces.begin(), faces.end(),
                   [](const Face& a, const Face& b) { return a.z < b.z; });
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStrokeJoin(cc::PaintFlags::kMiter_Join);
  for (const auto& face : faces) {
    const SkPath path = Polygon({face.screen[0], face.screen[1], face.screen[2]});
    flags.setColor(face.color);
    flags.setStyle(cc::PaintFlags::kFill_Style);
    canvas->DrawPath(path, flags);
    // Same-colour stroke closes anti-aliasing seams between facets.
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(static_cast<float>(std::max(0.6, scale / 180)));
    canvas->DrawPath(path, flags);
    if (face.edge && edges) {
      flags.setStyle(cc::PaintFlags::kStroke_Style);
      flags.setColor(SkColorSetARGB(140, 255, 255, 255));
      flags.setStrokeWidth(static_cast<float>(std::max(0.5, scale / 260)));
      canvas->DrawPath(path, flags);
    }
  }
}

SkBitmap BuildPrismMarkBitmap(AppearanceMode mode, int size, SkColor background) {
  size = std::clamp(size, 8, 1024);
  gfx::Canvas canvas(gfx::Size(size, size), 1.f, false);
  canvas.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
  if (SkColorGetA(background)) {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(background);
    canvas.DrawRoundRect(gfx::RectF(0, 0, size, size), size * 0.2f, flags);
  }
  PaintPrismMark(&canvas, gfx::RectF(0, 0, size, size), mode, 0.42f, size >= 48);
  return canvas.GetBitmap();
}

void FillPrismRect(gfx::Canvas* canvas, const gfx::RectF& rect, SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kFill_Style);
  flags.setColor(color);
  canvas->DrawRect(rect, flags);
}

SkPath PrismChamferPath(const gfx::RectF& r, float cut) {
  cut = std::clamp(cut, 0.f, std::min(r.width(), r.height()) / 2);
  return Polygon({SkPoint::Make(r.x() + cut, r.y()), SkPoint::Make(r.right(), r.y()),
                  SkPoint::Make(r.right(), r.bottom() - cut),
                  SkPoint::Make(r.right() - cut, r.bottom()), SkPoint::Make(r.x(), r.bottom()),
                  SkPoint::Make(r.x(), r.y() + cut)});
}

void PaintPrismPlane(gfx::Canvas* canvas, const gfx::RectF& bounds, float cut,
                     SkColor fill, SkColor bevel_light, SkColor bevel_dark) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(fill);
  canvas->DrawPath(PrismChamferPath(bounds, cut), flags);
  gfx::RectF r = bounds;
  r.Inset(0.5f);
  cut = std::clamp(cut - 0.2f, 0.f, std::min(r.width(), r.height()) / 2);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1);
  flags.setColor(bevel_light);
  canvas->DrawPath(SkPath::Polygon(
      std::vector<SkPoint>{SkPoint::Make(r.x(), r.bottom()), SkPoint::Make(r.x(), r.y() + cut),
                           SkPoint::Make(r.x() + cut, r.y()), SkPoint::Make(r.right(), r.y())},
      false), flags);
  flags.setColor(bevel_dark);
  canvas->DrawPath(SkPath::Polygon(
      std::vector<SkPoint>{SkPoint::Make(r.right(), r.y()), SkPoint::Make(r.right(), r.bottom() - cut),
                           SkPoint::Make(r.right() - cut, r.bottom()), SkPoint::Make(r.x(), r.bottom())},
      false), flags);
}

void PaintFacetSplit(gfx::Canvas* canvas, const SkPath& shape, const gfx::RectF& b,
                     SkColor light, SkColor base) {
  canvas->Save();
  canvas->ClipPath(shape, true);
  FillPrismRect(canvas, b, base);
  // CSS linear-gradient(135deg, light 0 50%, base 50% 100%): the hard stop is
  // the line x + y = cx + cy through the centre.
  const float s = b.CenterPoint().x() + b.CenterPoint().y();
  const float top = b.y() - 1, bottom = b.bottom() + 1, reach = b.width() + b.height() + 4;
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(light);
  canvas->DrawPath(Polygon({SkPoint::Make(s - top, top), SkPoint::Make(s - bottom, bottom),
                            SkPoint::Make(s - bottom - reach, bottom),
                            SkPoint::Make(s - top - reach, top)}), flags);
  canvas->Restore();
}

void SetPrismHairlineGradient(cc::PaintFlags* flags, float from, float to, AppearanceMode mode, SkAlpha alpha) {
  const float a = alpha / 255.f;
  std::vector<SkColor4f> colors;
  std::vector<SkScalar> positions;
  if (mode == AppearanceMode::kMono) {
    for (SkColor c : {SkColorSetRGB(0xF2, 0xF4, 0xF7), SkColorSetRGB(0x9A, 0xA3, 0xAF),
                      SkColorSetRGB(0xE8, 0xEE, 0xF6)})
      colors.push_back(SkColor4f::FromColor(c).makeOpaque());
    positions = {0, 0.5f, 1};
  } else {
    for (SkColor c : {SkColorSetRGB(0xFF, 0xE2, 0xB8), SkColorSetRGB(0xFF, 0x9A, 0xB0),
                      SkColorSetRGB(0xC0, 0x8C, 0xFF), SkColorSetRGB(0x46, 0xD9, 0xFF)})
      colors.push_back(SkColor4f::FromColor(c));
    positions = {0, 0.3f, 0.6f, 1};
  }
  for (auto& c : colors) c.fA = a;
  const SkPoint points[2] = {SkPoint::Make(from, 0), SkPoint::Make(to, 0)};
  flags->setShader(cc::PaintShader::MakeLinearGradient(points, colors.data(), positions.data(),
                                                       static_cast<int>(colors.size()),
                                                       SkTileMode::kClamp));
}

void PaintPrismHairline(gfx::Canvas* canvas, const gfx::RectF& line, AppearanceMode mode, SkAlpha alpha) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  SetPrismHairlineGradient(&flags, line.x(), line.right(), mode, alpha);
  canvas->DrawRect(line, flags);
}

void PaintFacetField(gfx::Canvas* canvas, const gfx::RectF& bounds, SkColor ca,
                     SkColor cb, SkColor depth, float cell, uint32_t seed, float fade,
                     float strength) {
  const double w = bounds.width(), h = bounds.height();
  if (w < 1 || h < 1 || cell < 4) return;
  Random rnd(seed ? seed : 5);
  const int cols = static_cast<int>(std::ceil(w / cell)) + 2;
  const int rows = static_cast<int>(std::ceil(h / cell)) + 2;
  std::vector<std::vector<V3>> pts(rows);
  for (int y = 0; y < rows; ++y)
    for (int x = 0; x < cols; ++x) {
      const bool edge = x == 0 || y == 0 || x == cols - 1 || y == rows - 1;
      const double jx = edge ? 0 : (rnd() - 0.5) * 0.7;
      const double jy = edge ? 0 : (rnd() - 0.5) * 0.7;
      pts[y].push_back({(x - 1 + jx) * cell, (y - 1 + jy) * cell, rnd() * cell * 0.9});
    }
  const RGB A = Hex(ca), B = Hex(cb), D = Hex(depth);
  const V3 L = Norm({-0.4, 0.5, 0.8}), H = Norm({L[0], L[1], L[2] + 1});
  canvas->Save();
  canvas->ClipRect(bounds);
  canvas->Translate(gfx::Vector2d(static_cast<int>(bounds.x()), static_cast<int>(bounds.y())));
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStrokeWidth(0.8f);
  const SkAlpha alpha = static_cast<SkAlpha>(std::clamp(strength, 0.f, 1.f) * 255);
  for (int y = 0; y < rows - 1; ++y)
    for (int x = 0; x < cols - 1; ++x) {
      const V3 a = pts[y][x], b = pts[y][x + 1], c = pts[y + 1][x + 1], d = pts[y + 1][x];
      std::array<std::array<V3, 3>, 2> pair = (x + y) % 2
          ? std::array<std::array<V3, 3>, 2>{{{a, b, c}, {a, c, d}}}
          : std::array<std::array<V3, 3>, 2>{{{a, b, d}, {b, c, d}}};
      for (const auto& t : pair) {
        V3 n = Norm(Cross(Sub(t[1], t[0]), Sub(t[2], t[0])));
        n[2] = std::abs(n[2]);
        const V3 nn = {n[0], -n[1], n[2]};
        const double lam = std::max(0.0, Dot(nn, L));
        const double sp = std::pow(std::max(0.0, Dot(nn, H)), 30);
        const double mx = (t[0][0] + t[1][0] + t[2][0]) / 3 / w;
        const double my = (t[0][1] + t[1][1] + t[2][1]) / 3 / h;
        const RGB tone = Mix(Mix(A, B, std::min(1.0, std::max(0.0, mx * 0.8 + my * 0.3))), D,
                             std::min(0.85, my * fade));
        const double k = 0.24 + 0.52 * lam;
        const RGB col = Mix({tone[0] * k, tone[1] * k, tone[2] * k}, {255, 255, 255}, sp * 0.22);
        flags.setColor(ToColor(col, alpha));
        const SkPath facet = Polygon({SkPoint::Make(t[0][0], t[0][1]), SkPoint::Make(t[1][0], t[1][1]),
                                      SkPoint::Make(t[2][0], t[2][1])});
        flags.setStyle(cc::PaintFlags::kFill_Style);
        canvas->DrawPath(facet, flags);
        if (alpha == 0xFF) {  // Seam stroke only when opaque (no double blending).
          flags.setStyle(cc::PaintFlags::kStroke_Style);
          canvas->DrawPath(facet, flags);
        }
      }
    }
  canvas->Restore();
}

}  // namespace crescent
