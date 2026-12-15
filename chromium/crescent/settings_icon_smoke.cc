// Copyright 2026 Crescent Authors. MIT License.
// Shared app icons: the generated catalogue against the embedded PNGs, code resolution, Match Colour Mode,
// fallback for stored values the catalogue does not have, and bounded allocation. Also the Prism painters.
#include "crescent/settings_icons.h"
#include <iterator>
#include "crescent/app_icon_resources.h"
#include "crescent/prism_mark.h"
#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/check.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/image/image_skia_rep.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <set>
#include <string_view>
#include <vector>
#include "ui/gfx/geometry/skia_conversions.h"
uint64_t Fingerprint(const SkBitmap& bitmap) {
  uint64_t value = 14695981039346656037ULL;
  for (int y = 0; y < bitmap.height(); ++y)
    for (int x = 0; x < bitmap.width(); ++x)
      value = (value ^ bitmap.getColor(x, y)) * 1099511628211ULL;
  return value;
}
uint64_t Icon(int style, int size, crescent::AppearanceMode mode) {  // the icon at `size` px (1x), fingerprinted
  return Fingerprint(crescent::BuildAppIcon(style, size, mode).GetRepresentation(1.f).GetBitmap());
}
int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  using crescent::AppearanceMode;

  // The catalogue (generated from branding/app-icons/icons.json) and the embedded PNGs agree.
  const auto& icons = crescent::kAppIcons;
  CHECK_GE(icons.size(), 3u);
  CHECK_EQ(std::size(crescent::app_icons::kResources), icons.size());
  std::set<int> codes;
  std::set<std::string_view> ids, resources;
  std::set<std::u16string_view> names;
  std::set<uint64_t> distinct;
  for (const auto& icon : icons) {
    CHECK_GT(icon.code, 0);  // 0 is Match Colour Mode, not an icon
    CHECK(codes.insert(icon.code).second) << "duplicate code " << icon.code;
    CHECK(ids.insert(icon.id).second) << "duplicate id " << icon.id;
    CHECK(names.insert(icon.name).second) << "duplicate name";
    CHECK(resources.insert(icon.resource).second) << "duplicate resource " << icon.resource;
    CHECK(!icon.meaning.empty());
    CHECK(crescent::FindAppIcon(icon.code) == &icon);  // every code resolves to its own entry
    CHECK(crescent::IsAppIconStyle(icon.code));
    // The PNG is embedded under the catalogue's name and decodes at 512 px.
    const crescent::app_icons::Resource* embedded = nullptr;
    for (const auto& resource : crescent::app_icons::kResources) {
      if (resource.path == icon.resource) embedded = &resource;
    }
    CHECK(embedded) << "no embedded PNG " << icon.resource;
    const SkBitmap decoded = gfx::PNGCodec::Decode(embedded->data);
    CHECK_EQ(decoded.width(), 512);
    CHECK_EQ(decoded.height(), 512);
    // macOS icon-grid margin: transparent outside the 824/1024 plate, opaque inside it.
    CHECK_EQ(SkColorGetA(decoded.getColor(2, 2)), 0u);
    CHECK_EQ(SkColorGetA(decoded.getColor(256, 256)), 255u);
    const SkBitmap decoded_again = crescent::DecodeAppIcon(icon.code);
    CHECK_EQ(Fingerprint(decoded), Fingerprint(decoded_again));
    // Every icon draws at the sizes the UI uses, and no two draw alike.
    for (const int size : {20, 42, 128}) {
      const auto image = crescent::BuildAppIcon(icon.code, size);
      CHECK(!image.isNull());
      const auto& bitmap = image.GetRepresentation(1.f).GetBitmap();
      CHECK_EQ(bitmap.width(), size);
      CHECK_EQ(bitmap.height(), size);
    }
    CHECK(distinct.insert(Icon(icon.code, 96, AppearanceMode::kSpectrum)).second) << icon.id << " draws like another icon";
  }
  CHECK(!crescent::FindAppIcon(crescent::kAppIconMatchMode));
  CHECK(crescent::FindAppIcon(crescent::kAppIconPrism));
  CHECK(crescent::FindAppIcon(crescent::kAppIconMono));
  CHECK(crescent::FindAppIcon(crescent::kAppIconPrism)->id == "prism");
  CHECK(crescent::FindAppIcon(crescent::kAppIconMono)->id == "mono");

  // Match Colour Mode: Prism in Spectrum mode, Mono in Mono mode; a chosen icon ignores the mode.
  CHECK_EQ(crescent::ResolveAppIconCode(0, AppearanceMode::kSpectrum), crescent::kAppIconPrism);
  CHECK_EQ(crescent::ResolveAppIconCode(0, AppearanceMode::kMono), crescent::kAppIconMono);
  CHECK_EQ(Icon(0, 96, AppearanceMode::kSpectrum), Icon(crescent::kAppIconPrism, 96, AppearanceMode::kMono));
  CHECK_EQ(Icon(0, 96, AppearanceMode::kMono), Icon(crescent::kAppIconMono, 96, AppearanceMode::kSpectrum));
  for (const auto& icon : icons) {
    CHECK_EQ(crescent::ResolveAppIconCode(icon.code, AppearanceMode::kSpectrum), icon.code);
    CHECK_EQ(crescent::ResolveAppIconCode(icon.code, AppearanceMode::kMono), icon.code);
  }
  CHECK_NE(Icon(crescent::kAppIconPrism, 96, AppearanceMode::kSpectrum), Icon(crescent::kAppIconMono, 96, AppearanceMode::kSpectrum));
  // Stored values the catalogue does not have fall back to Match Colour Mode.
  CHECK(crescent::IsAppIconStyle(0));
  for (const int bad : {-1, 9999, 1000000}) {
    CHECK(!crescent::IsAppIconStyle(bad));
    CHECK_EQ(crescent::ResolveAppIconCode(bad, AppearanceMode::kMono), crescent::kAppIconMono);
    CHECK_EQ(Icon(bad, 64, AppearanceMode::kMono), Icon(0, 64, AppearanceMode::kMono));
    CHECK_EQ(Icon(bad, 64, AppearanceMode::kSpectrum), Icon(0, 64, AppearanceMode::kSpectrum));
  }
  // Deterministic, and bounded: sizes clamp to 16..512 and a Retina 2x representation exists where the master has the pixels.
  CHECK_EQ(Icon(0, 64, AppearanceMode::kSpectrum), Icon(0, 64, AppearanceMode::kSpectrum));
  CHECK_EQ(crescent::BuildAppIcon(0, 0).width(), 16);
  CHECK_EQ(crescent::BuildAppIcon(0, 99999).width(), 512);
  CHECK_EQ(crescent::BuildAppIcon(0, 42).GetRepresentation(2.f).GetBitmap().width(), 84);
  // Match Colour Mode in the Settings preview draws the Prism icon.
  CHECK_EQ(Fingerprint(crescent::BuildAppIcon(0, 20, AppearanceMode::kSpectrum).GetRepresentation(1.f).GetBitmap()),
           Fingerprint(crescent::BuildAppIcon(crescent::kAppIconPrism, 20).GetRepresentation(1.f).GetBitmap()));

  // The Prism mark itself (favicons): Spectrum carries hue; Mono stays neutral (channel spread stays small).
  int spectrum_hue = 0, mono_hue = 0;
  const auto spectrum = crescent::BuildPrismMarkBitmap(AppearanceMode::kSpectrum, 96, 0);
  const auto mono = crescent::BuildPrismMarkBitmap(AppearanceMode::kMono, 96, 0);
  for (int y = 0; y < 96; ++y)
    for (int x = 0; x < 96; ++x) {
      auto spread = [](SkColor c) {
        if (SkColorGetA(c) < 250) return 0;
        const int r = SkColorGetR(c), g = SkColorGetG(c), b = SkColorGetB(c);
        return std::max({r, g, b}) - std::min({r, g, b});
      };
      spectrum_hue = std::max(spectrum_hue, spread(spectrum.getColor(x, y)));
      mono_hue = std::max(mono_hue, spread(mono.getColor(x, y)));
    }
  CHECK_GT(spectrum_hue, 80);
  CHECK_LT(mono_hue, 48);
  CHECK_EQ(crescent::ParseAppearanceMode("mono"), AppearanceMode::kMono);
  CHECK_EQ(crescent::ParseAppearanceMode("anything"), AppearanceMode::kSpectrum);
  std::cout << "CRESCENT_ICON_VARIANTS_PASS\n";

  // Prism surface painters used by the command bar, toast and sidebar.
  using crescent::prism::kVoid1;
  {
    gfx::Canvas canvas(gfx::Size(100, 60), 1.f, false);
    canvas.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
    const SkColor fill = SkColorSetRGB(0x0E, 0x10, 0x18);
    crescent::PaintPrismPlane(&canvas, gfx::RectF(0, 0, 100, 60), 18, fill,
                              crescent::prism::kBevelLightStrong, crescent::prism::kBevelDarkStrong);
    const auto& bitmap = canvas.GetBitmap();
    CHECK_EQ(SkColorGetA(bitmap.getColor(2, 2)), 0u);    // top-left cut
    CHECK_EQ(SkColorGetA(bitmap.getColor(97, 57)), 0u);  // bottom-right cut
    CHECK_EQ(SkColorGetA(bitmap.getColor(97, 2)), 255u);   // square corners stay
    CHECK_EQ(SkColorGetA(bitmap.getColor(2, 57)), 255u);
    CHECK_EQ(bitmap.getColor(50, 30), fill);
    CHECK_GT(SkColorGetR(bitmap.getColor(50, 0)), SkColorGetR(fill));    // light top bevel
    CHECK_GT(SkColorGetR(bitmap.getColor(0, 30)), SkColorGetR(fill));    // light left bevel
    CHECK_LE(SkColorGetR(bitmap.getColor(50, 59)), SkColorGetR(fill));   // dark bottom bevel
    CHECK_LE(SkColorGetR(bitmap.getColor(99, 30)), SkColorGetR(fill));   // dark right bevel
  }
  {
    gfx::Canvas canvas(gfx::Size(200, 40), 1.f, true);
    const SkColor light = SkColorSetRGB(200, 180, 255), base = SkColorSetRGB(90, 70, 180);
    crescent::PaintFacetSplit(&canvas, SkPath::Rect(SkRect::MakeWH(200, 40)),
                              gfx::RectF(0, 0, 200, 40), light, base);
    CHECK_EQ(canvas.GetBitmap().getColor(20, 20), light);   // top-left facet
    CHECK_EQ(canvas.GetBitmap().getColor(180, 20), base);   // bottom-right facet
    CHECK_EQ(canvas.GetBitmap().getColor(115, 10), base);   // hard 135° stop: x + y > 120
    CHECK_EQ(canvas.GetBitmap().getColor(105, 10), light);
  }
  for (const auto mode : {AppearanceMode::kSpectrum, AppearanceMode::kMono}) {
    gfx::Canvas canvas(gfx::Size(300, 2), 1.f, true);
    crescent::PaintPrismHairline(&canvas, gfx::RectF(0, 0, 300, 2), mode);
    const SkColor left = canvas.GetBitmap().getColor(0, 0), right = canvas.GetBitmap().getColor(299, 0);
    if (mode == AppearanceMode::kSpectrum) {
      CHECK_GT(SkColorGetR(left), 240u);   // #FFE2B8
      CHECK_GT(SkColorGetB(right), 240u);  // #46D9FF
      CHECK_LT(SkColorGetR(right), 100u);
    } else {
      CHECK_LT(std::abs(int(SkColorGetR(right)) - int(SkColorGetB(right))), 24);  // titanium, no hue
    }
  }
  std::vector<uint64_t> fields;
  for (int i = 0; i < 2; ++i) {
    gfx::Canvas field(gfx::Size(240, 320), 1.f, false);
    field.DrawColor(kVoid1, SkBlendMode::kSrc);
    crescent::PaintFacetField(&field, gfx::RectF(0, 0, 240, 320), crescent::prism::kSpectrumAccent,
                              SkColorSetRGB(0x3C, 0xF0, 0xC5), kVoid1, 38, 9, 0.6f, 1.f);
    fields.push_back(Fingerprint(field.GetBitmap()));
  }
  CHECK_EQ(fields.front(), fields.back());  // deterministic (same seed as prism-engine.js)
  std::cout << "PRISM_SURFACE_PAINTERS_PASS\n";

  // Optional painter preview (not a live UI capture): --write-surfaces=DIR
  const auto dir = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("write-surfaces");
  if (!dir.empty()) {
    for (const auto mode : {AppearanceMode::kSpectrum, AppearanceMode::kMono}) {
      const bool is_mono = mode == AppearanceMode::kMono;
      const SkColor accent = crescent::AppearanceAccent(mode);
      gfx::Canvas preview(gfx::Size(900, 360), 1.f, true);
      gfx::Canvas& canvas = preview;
      canvas.DrawColor(SkColorSetRGB(0x2A, 0x2D, 0x36), SkBlendMode::kSrc);
      // Sidebar facet wash on a dark frame.
      crescent::FillPrismRect(&canvas, gfx::RectF(0, 0, 200, 360), SkColorSetRGB(0x1B, 0x1C, 0x22));
      crescent::PaintFacetField(&canvas, gfx::RectF(0, 0, 200, 360),
                                is_mono ? SkColorSetRGB(0x3A, 0x41, 0x50) : SkColor(crescent::prism::kSpectrumAccent),
                                is_mono ? SkColorSetRGB(0x8A, 0x93, 0xA1) : SkColorSetRGB(0x3C, 0xF0, 0xC5),
                                kVoid1, 38, 9, 0.6f, is_mono ? 0.16f : 0.2f);
      // Command bar panel: chamfer, bevel, hairline, facet-split selection.
      const gfx::RectF bar(240, 30, 620, 220);
      crescent::PaintPrismPlane(&canvas, bar, 18, SkColor(crescent::prism::kPanel),
                                crescent::prism::kBevelLightStrong, crescent::prism::kBevelDarkStrong);
      canvas.Save();
      canvas.ClipPath(crescent::PrismChamferPath(bar, 18), true);
      crescent::PaintPrismHairline(&canvas, gfx::RectF(bar.x(), bar.y(), bar.width(), 1.5f), mode);
      canvas.Restore();
      crescent::FillPrismRect(&canvas, gfx::RectF(258, 56, 220, 12), SkColorSetA(SkColor(crescent::prism::kInk0), 0xC0));
      crescent::FillPrismRect(&canvas, gfx::RectF(240, 86, 620, 1), crescent::prism::kLine);
      const gfx::RectF row(246, 94, 608, 46);
      crescent::PaintFacetSplit(&canvas, SkPath::Rect(gfx::RectFToSkRect(row)), row,
                                SkColorSetA(accent, 0x4D), SkColorSetA(accent, 0x2E));
      crescent::FillPrismRect(&canvas, gfx::RectF(row.x(), row.y(), 2, row.height()), accent);
      for (int i = 0; i < 3; ++i) {
        crescent::FillPrismRect(&canvas, gfx::RectF(286, 110 + i * 48, 180 - i * 30, 10), SkColorSetA(SkColor(crescent::prism::kInk0), 0xD0));
        crescent::FillPrismRect(&canvas, gfx::RectF(760, 112 + i * 48, 70, 8), SkColorSetA(SkColor(crescent::prism::kInk2), 0xC0));
      }
      // Toast: small chamfer plane with a facet-split diamond.
      const gfx::RectF toast(600, 280, 250, 48);
      crescent::PaintPrismPlane(&canvas, toast, 10, SkColor(crescent::prism::kPanel),
                                crescent::prism::kBevelLightStrong, crescent::prism::kBevelDarkStrong);
      const SkPath diamond = SkPath::Polygon(std::vector<SkPoint>{
          SkPoint::Make(624, 296), SkPoint::Make(632, 304), SkPoint::Make(624, 312), SkPoint::Make(616, 304)}, true);
      crescent::PaintFacetSplit(&canvas, diamond, gfx::RectF(616, 296, 16, 16),
                                SkColorSetRGB(0xF0, 0xF0, 0xFF), accent);
      crescent::FillPrismRect(&canvas, gfx::RectF(644, 299, 140, 10), SkColorSetA(SkColor(crescent::prism::kInk0), 0xD0));
      const auto png = gfx::PNGCodec::EncodeBGRASkBitmap(canvas.GetBitmap(), false);
      CHECK(png);
      CHECK(base::WriteFile(dir.AppendASCII(is_mono ? "native-surfaces-mono.png" : "native-surfaces-spectrum.png"), *png));
    }
    std::cout << "PRISM_SURFACE_PREVIEW_WRITTEN\n";
  }
}
