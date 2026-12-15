// Copyright 2026 Crescent Authors. MIT License.
// Prism design tokens (design/tokens.json v2) and the per-Profile colour mode.
#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include "components/prefs/pref_service.h"
#include <cstdint>

namespace crescent {

// ARGB values compatible with SkColor, without a Skia dependency here: this
// header is also used by preference registration.
using PrismColor = uint32_t;
constexpr PrismColor PrismRGB(uint32_t r, uint32_t g, uint32_t b) {
  return 0xFF000000u | (r << 16) | (g << 8) | b;
}
constexpr PrismColor PrismARGB(uint32_t a, uint32_t r, uint32_t g, uint32_t b) {
  return (a << 24) | (r << 16) | (g << 8) | b;
}

// Profile pref: "spectrum" (default, prismatic, follows Space accents) or
// "mono" (graphite and titanium, no hue).
inline constexpr char kAppearanceModePref[] = "crescent.appearance.mode";
inline constexpr char kAppearanceSpectrum[] = "spectrum";
inline constexpr char kAppearanceMono[] = "mono";
// Onboarding state (Profile prefs).
inline constexpr char kOnboardingCompletedPref[] = "crescent.onboarding.completed";
inline constexpr char kOnboardingNotificationsPref[] = "crescent.onboarding.notifications";
inline constexpr char kOnboardingURL[] = "chrome://crescent-welcome/";
inline constexpr char kOnboardingHost[] = "crescent-welcome";

enum class AppearanceMode { kSpectrum, kMono };

inline AppearanceMode ParseAppearanceMode(std::string_view value) {
  return value == kAppearanceMono ? AppearanceMode::kMono : AppearanceMode::kSpectrum;
}
inline const char* AppearanceModeName(AppearanceMode mode) {
  return mode == AppearanceMode::kMono ? kAppearanceMono : kAppearanceSpectrum;
}
inline AppearanceMode ReadAppearanceMode(const PrefService* prefs) {
  const auto* pref = prefs ? prefs->FindPreference(kAppearanceModePref) : nullptr;
  if (!pref || !pref->GetValue()->is_string()) return AppearanceMode::kSpectrum;
  return ParseAppearanceMode(pref->GetValue()->GetString());
}
// Returns false without writing when the pref is managed or unregistered.
inline bool WriteAppearanceMode(PrefService* prefs, AppearanceMode mode) {
  const auto* pref = prefs ? prefs->FindPreference(kAppearanceModePref) : nullptr;
  if (!pref || !pref->IsUserModifiable()) return false;
  prefs->SetString(kAppearanceModePref, AppearanceModeName(mode));
  return true;
}

// The Profile's own stored colour mode, not the one in effect (settings.toml may set it for every Profile, crescent/file_settings.h). None when the Profile has none.
inline std::optional<AppearanceMode> ReadOwnAppearanceMode(const PrefService* prefs) {
  if (!prefs || !prefs->FindPreference(kAppearanceModePref)) return std::nullopt;
  const base::Value* own = prefs->GetUserPrefValue(kAppearanceModePref);
  if (!own || !own->is_string()) return std::nullopt;
  return ParseAppearanceMode(own->GetString());
}
// Sets the Profile's own colour mode even while settings.toml sets it (an import restores what the Profile had); false when policy, a custodian or an extension
// controls it, or it is unregistered.
inline bool WriteOwnAppearanceMode(PrefService* prefs, AppearanceMode mode) {
  const auto* pref = prefs ? prefs->FindPreference(kAppearanceModePref) : nullptr;
  if (!pref || pref->IsManaged() || pref->IsManagedByCustodian() || pref->IsExtensionControlled()) return false;
  prefs->SetString(kAppearanceModePref, AppearanceModeName(mode));
  return true;
}

// Neutrals (tokens color.void / color.ink).
namespace prism {
inline constexpr PrismColor kVoid0 = PrismRGB(0x06, 0x07, 0x0B);
inline constexpr PrismColor kVoid1 = PrismRGB(0x0B, 0x0D, 0x14);
inline constexpr PrismColor kVoid2 = PrismRGB(0x11, 0x14, 0x1D);
inline constexpr PrismColor kVoid3 = PrismRGB(0x18, 0x1C, 0x28);
inline constexpr PrismColor kVoid4 = PrismRGB(0x22, 0x27, 0x36);
inline constexpr PrismColor kVoid5 = PrismRGB(0x2D, 0x33, 0x45);
// Floating panels (command bar, toasts). Opaque: the HTML tokens pair .94
// with a backdrop blur that native Views do not have, so page text would
// show through.
inline constexpr PrismColor kPanel = PrismRGB(0x0E, 0x10, 0x18);
inline constexpr PrismColor kInk0 = PrismRGB(0xF4, 0xF3, 0xEF);
inline constexpr PrismColor kInk1 = PrismRGB(0xCF, 0xD2, 0xDC);
inline constexpr PrismColor kInk2 = PrismRGB(0x97, 0x9C, 0xAB);
inline constexpr PrismColor kInk3 = PrismRGB(0x68, 0x6D, 0x7C);
// The sidebar's colour wash, Prism's own surface: violet at the top to teal at
// the bottom, or graphite in Mono. Both ends stay near black.
inline constexpr PrismColor kWashTop = PrismRGB(0x1B, 0x17, 0x32);
inline constexpr PrismColor kWashBottom = PrismRGB(0x0D, 0x1C, 0x21);
inline constexpr PrismColor kMonoWashTop = PrismRGB(0x1B, 0x1D, 0x22);
inline constexpr PrismColor kMonoWashBottom = PrismRGB(0x11, 0x13, 0x17);
inline constexpr PrismColor kSpectrumAccent = PrismRGB(0x8B, 0x6C, 0xFF);
inline constexpr PrismColor kMonoAccent = PrismRGB(0xC4, 0xCC, 0xD8);
inline constexpr PrismColor kMonoSpecular = PrismRGB(0xE8, 0xEE, 0xF6);
// Bevel: 1 px light top-left edge, dark bottom-right edge (surface.bevel*).
inline constexpr PrismColor kBevelLight = PrismARGB(0x1F, 0xFF, 0xFF, 0xFF);        // .12
inline constexpr PrismColor kBevelLightStrong = PrismARGB(0x47, 0xFF, 0xFF, 0xFF);  // .28
inline constexpr PrismColor kBevelDark = PrismARGB(0x73, 0x00, 0x00, 0x00);         // .45
inline constexpr PrismColor kBevelDarkStrong = PrismARGB(0x59, 0x00, 0x00, 0x00);   // .35
inline constexpr PrismColor kLine = PrismARGB(0x17, 0xFF, 0xFF, 0xFF);              // .09
inline constexpr int kChamferSmall = 10;
inline constexpr int kChamferLarge = 18;
}  // namespace prism

// Spectrum uses the active Space accent when one exists; Mono has no hue.
inline PrismColor AppearanceAccent(AppearanceMode mode,
                                   std::optional<PrismColor> space_accent = std::nullopt) {
  if (mode == AppearanceMode::kMono) return prism::kMonoAccent;
  return space_accent.value_or(prism::kSpectrumAccent);
}
// Text drawn on an accent-filled surface.
inline PrismColor AppearanceAccentInk(AppearanceMode mode) {
  return mode == AppearanceMode::kMono ? prism::kVoid1 : 0xFFFFFFFFu;
}

}  // namespace crescent
