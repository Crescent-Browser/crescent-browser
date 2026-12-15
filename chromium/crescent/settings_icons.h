// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <string_view>
#include "crescent/settings_icon_policy.h"
#include "third_party/skia/include/core/SkBitmap.h"
namespace gfx { class ImageSkia; }
class Profile;
namespace crescent {
// The 512 px PNG of the icon with this code, decoded from the embedded copy of
// branding/app-icons (the master inside the macOS plate). Empty for a code the
// catalogue does not have. Portable: it uses no platform API.
SkBitmap DecodeAppIcon(int code);
// The shared app icon (macOS plate, transparent margin) for a stored style,
// `size` px square (16 to 512), downscaled from the 512 px PNG with Lanczos
// filtering. "Match Colour Mode" uses `profile_mode`.
gfx::ImageSkia BuildAppIcon(int style, int size,
                            AppearanceMode profile_mode = AppearanceMode::kSpectrum);
// The logo of a VPN provider id ("tailscale", "zerotier", "netbird", "warp", "wireguard"), 28 px tall or wide at most, sharp on a 2x screen (decoded
// from the embedded 56 px PNG once). Empty for any other id.
gfx::ImageSkia VpnProviderLogo(std::string_view provider);

// macOS implementation changes the running application's Dock icon; it does
// not alter the signed app bundle or any browser Profile data. Prism shows the
// bundle's own icon; any other icon is set from its embedded PNG.
void ApplyAppIcon(int code);
// Applies the effective Dock icon for `profile` (Local State style plus that
// Profile's colour mode) when it differs from the one last applied.
void UpdateDockIcon(Profile* profile);
}
