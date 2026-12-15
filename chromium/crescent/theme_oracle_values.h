// Copyright 2026 Crescent Authors. MIT License.
// What ResolveTheme returned on main when the built-in themes were still constexpr tables in themes.h (commit f4946bd9), recorded before they moved into
// files. theme_oracle.h says what each value covers. Do not regenerate this to make a test pass: a difference means a built-in theme changed.
// kStoredOracle was recorded from the same commit's themes.h: theme_oracle.h's StoredRows(), printed by a temporary program built with that header.
// Changed on purpose since, by the calmer built-in themes (2026-12): Prism's eight digests and four rows (its own surface is the colour wash: sidebar_fill, the two
// sidebar colours, separator, tab_selected and tab_hover), Afterglow's fourteen rows (glow and grain_alpha under the new defaults) and the stored rows' default grain and glow.
// Test-only: included by theme_files_smoke.cc alone.
#pragma once

#include <array>
#include <cstdint>

// Prism with the Facets texture (theme_oracle.h's PrismFacetsDigest), recorded from commit fc220292, before the wash.
inline constexpr uint64_t kPrismFacetsSpectrum = 0x99887a980b702249ull;
inline constexpr uint64_t kPrismFacetsMono = 0x4a652fb98475dfc1ull;

inline constexpr std::array<uint64_t, 100> kOracleDigests = {{
    0x10c1bf50bba2d1e1ull,  // prism/none/spectrum custom 0
    0x10c1bf50bba2d1e1ull,  // prism/none/spectrum custom 1
    0x10c1bf50bba2d1e1ull,  // prism/none/spectrum custom 2
    0x10c1bf50bba2d1e1ull,  // prism/none/spectrum custom 3
    0x38ff0550c1668bb1ull,  // prism/none/mono custom 0
    0x38ff0550c1668bb1ull,  // prism/none/mono custom 1
    0x38ff0550c1668bb1ull,  // prism/none/mono custom 2
    0x38ff0550c1668bb1ull,  // prism/none/mono custom 3
    0xed48c30ec6be35c5ull,  // afterglow/none/spectrum custom 0
    0x8ee6eae559cc8e5ull,  // afterglow/none/spectrum custom 1
    0x588a06c00b09904dull,  // afterglow/none/spectrum custom 2
    0xae1af30d11efc8cdull,  // afterglow/none/spectrum custom 3
    0xed48c30ec6be35c5ull,  // afterglow/sage/spectrum custom 0
    0x8ee6eae559cc8e5ull,  // afterglow/sage/spectrum custom 1
    0x588a06c00b09904dull,  // afterglow/sage/spectrum custom 2
    0xae1af30d11efc8cdull,  // afterglow/sage/spectrum custom 3
    0xa1173c2fb66fa335ull,  // afterglow/dusk/spectrum custom 0
    0x8ee6eae559cc8e5ull,  // afterglow/dusk/spectrum custom 1
    0xf49552c043e9c77dull,  // afterglow/dusk/spectrum custom 2
    0xae1af30d11efc8cdull,  // afterglow/dusk/spectrum custom 3
    0xf52934211d44a465ull,  // afterglow/tide/spectrum custom 0
    0x8ee6eae559cc8e5ull,  // afterglow/tide/spectrum custom 1
    0x98daf17fa094cd6dull,  // afterglow/tide/spectrum custom 2
    0xae1af30d11efc8cdull,  // afterglow/tide/spectrum custom 3
    0x6f7692ba6b9e28e1ull,  // afterglow/rose/spectrum custom 0
    0x8ee6eae559cc8e5ull,  // afterglow/rose/spectrum custom 1
    0x844e5a51ddcca5b9ull,  // afterglow/rose/spectrum custom 2
    0xae1af30d11efc8cdull,  // afterglow/rose/spectrum custom 3
    0x7e64403ab816ed01ull,  // afterglow/graphite/spectrum custom 0
    0x8ee6eae559cc8e5ull,  // afterglow/graphite/spectrum custom 1
    0x90fab1a32b2d9e65ull,  // afterglow/graphite/spectrum custom 2
    0xae1af30d11efc8cdull,  // afterglow/graphite/spectrum custom 3
    0xfe8b226739a58bb5ull,  // afterglow/aurora/spectrum custom 0
    0x8ee6eae559cc8e5ull,  // afterglow/aurora/spectrum custom 1
    0xb4eb722043b776cdull,  // afterglow/aurora/spectrum custom 2
    0xae1af30d11efc8cdull,  // afterglow/aurora/spectrum custom 3
    0x46bae8e2d6bcea55ull,  // lumen/none/spectrum custom 0
    0xfa3668a64570f595ull,  // lumen/none/spectrum custom 1
    0x46bae8e2d6bcea55ull,  // lumen/none/spectrum custom 2
    0xfa3668a64570f595ull,  // lumen/none/spectrum custom 3
    0x46bae8e2d6bcea55ull,  // lumen/blue/spectrum custom 0
    0xfa3668a64570f595ull,  // lumen/blue/spectrum custom 1
    0x46bae8e2d6bcea55ull,  // lumen/blue/spectrum custom 2
    0xfa3668a64570f595ull,  // lumen/blue/spectrum custom 3
    0xecebd48b100cc845ull,  // lumen/green/spectrum custom 0
    0xfa3668a64570f595ull,  // lumen/green/spectrum custom 1
    0xecebd48b100cc845ull,  // lumen/green/spectrum custom 2
    0xfa3668a64570f595ull,  // lumen/green/spectrum custom 3
    0x365e5ff520695fadull,  // lumen/purple/spectrum custom 0
    0xfa3668a64570f595ull,  // lumen/purple/spectrum custom 1
    0x365e5ff520695fadull,  // lumen/purple/spectrum custom 2
    0xfa3668a64570f595ull,  // lumen/purple/spectrum custom 3
    0xbf9df0ab0cc513d5ull,  // lumen/amber/spectrum custom 0
    0xfa3668a64570f595ull,  // lumen/amber/spectrum custom 1
    0xbf9df0ab0cc513d5ull,  // lumen/amber/spectrum custom 2
    0xfa3668a64570f595ull,  // lumen/amber/spectrum custom 3
    0x650ddc3f33fff741ull,  // eclipse/none/spectrum custom 0
    0x536707e60c470ca9ull,  // eclipse/none/spectrum custom 1
    0x650ddc3f33fff741ull,  // eclipse/none/spectrum custom 2
    0x536707e60c470ca9ull,  // eclipse/none/spectrum custom 3
    0x650ddc3f33fff741ull,  // eclipse/ice/spectrum custom 0
    0x536707e60c470ca9ull,  // eclipse/ice/spectrum custom 1
    0x650ddc3f33fff741ull,  // eclipse/ice/spectrum custom 2
    0x536707e60c470ca9ull,  // eclipse/ice/spectrum custom 3
    0x35c4f5a11689245ull,  // eclipse/amber/spectrum custom 0
    0x536707e60c470ca9ull,  // eclipse/amber/spectrum custom 1
    0x35c4f5a11689245ull,  // eclipse/amber/spectrum custom 2
    0x536707e60c470ca9ull,  // eclipse/amber/spectrum custom 3
    0xa0128f57edc8f3adull,  // eclipse/lime/spectrum custom 0
    0x536707e60c470ca9ull,  // eclipse/lime/spectrum custom 1
    0xa0128f57edc8f3adull,  // eclipse/lime/spectrum custom 2
    0x536707e60c470ca9ull,  // eclipse/lime/spectrum custom 3
    0x6aafa0407ed0cc19ull,  // eclipse/white/spectrum custom 0
    0x536707e60c470ca9ull,  // eclipse/white/spectrum custom 1
    0x6aafa0407ed0cc19ull,  // eclipse/white/spectrum custom 2
    0x536707e60c470ca9ull,  // eclipse/white/spectrum custom 3
    0x3555c47321f88ae1ull,  // eclipse/pixel/spectrum custom 0
    0x3513bedc1efa12bdull,  // eclipse/pixel/spectrum custom 1
    0x3555c47321f88ae1ull,  // eclipse/pixel/spectrum custom 2
    0x3513bedc1efa12bdull,  // eclipse/pixel/spectrum custom 3
    0x18805e25fbba6429ull,  // meridian/none/spectrum custom 0
    0x99c7b8041bbb219ull,  // meridian/none/spectrum custom 1
    0x18805e25fbba6429ull,  // meridian/none/spectrum custom 2
    0x99c7b8041bbb219ull,  // meridian/none/spectrum custom 3
    0x18805e25fbba6429ull,  // meridian/slate/spectrum custom 0
    0x99c7b8041bbb219ull,  // meridian/slate/spectrum custom 1
    0x18805e25fbba6429ull,  // meridian/slate/spectrum custom 2
    0x99c7b8041bbb219ull,  // meridian/slate/spectrum custom 3
    0x81d147bc818678b5ull,  // meridian/fog/spectrum custom 0
    0x99c7b8041bbb219ull,  // meridian/fog/spectrum custom 1
    0x81d147bc818678b5ull,  // meridian/fog/spectrum custom 2
    0x99c7b8041bbb219ull,  // meridian/fog/spectrum custom 3
    0xf4cefb4c187b0ee9ull,  // meridian/moss/spectrum custom 0
    0x99c7b8041bbb219ull,  // meridian/moss/spectrum custom 1
    0xf4cefb4c187b0ee9ull,  // meridian/moss/spectrum custom 2
    0x99c7b8041bbb219ull,  // meridian/moss/spectrum custom 3
    0xee4703df9cf827a1ull,  // meridian/plum/spectrum custom 0
    0x99c7b8041bbb219ull,  // meridian/plum/spectrum custom 1
    0xee4703df9cf827a1ull,  // meridian/plum/spectrum custom 2
    0x99c7b8041bbb219ull,  // meridian/plum/spectrum custom 3
}};

// Every ThemeTokens field in declaration order, for each variant at its defaults: system light, then system dark.
inline constexpr std::array<std::array<uint32_t, 44>, 50> kOracleRows = {{
    {0x0,0x1,0x0,0x1,0x0,0xff1b1732,0xff0d1c21,0x0,0x0,0xff0b0d14,0x0,0xff0b0d14,0xff181c28,0xff222736,0xfff4f3ef,0xff979cab,0xffcfd2dc,0xff242a39,0xff181c28,0xfff4f3ef,0xffaeaeaf,0xff2e323c,0xffff8f85,0x0,0xff2e2c59,0xfff4f3ef,0xff202535,0xffcfd2dc,0xff8b6cff,0xffffffff,0xff0e1018,0xff26282f,0xfff4f3ef,0xff979cab,0xff463980,0xfff4f3ef,0xff222736,0x0,0xe,0x1,0x8,0xc,0xff8b6cff,0x0,},
    {0x0,0x1,0x0,0x1,0x0,0xff1b1732,0xff0d1c21,0x0,0x0,0xff0b0d14,0x0,0xff0b0d14,0xff181c28,0xff222736,0xfff4f3ef,0xff979cab,0xffcfd2dc,0xff242a39,0xff181c28,0xfff4f3ef,0xffaeaeaf,0xff2e323c,0xffff8f85,0x0,0xff2e2c59,0xfff4f3ef,0xff202535,0xffcfd2dc,0xff8b6cff,0xffffffff,0xff0e1018,0xff26282f,0xfff4f3ef,0xff979cab,0xff463980,0xfff4f3ef,0xff222736,0x0,0xe,0x1,0x8,0xc,0xff8b6cff,0x0,},
    {0x0,0x1,0x0,0x1,0x0,0xff1b1d22,0xff111317,0x0,0x0,0xff0b0d14,0x0,0xff0b0d14,0xff181c28,0xff222736,0xfff4f3ef,0xff979cab,0xffcfd2dc,0xff26282d,0xff181c28,0xfff4f3ef,0xffaeaeaf,0xff2e323c,0xffff8f85,0x0,0xff393b3f,0xfff4f3ef,0xff222428,0xffcfd2dc,0xffc4ccd8,0xff0b0d14,0xff0e1018,0xff26282f,0xfff4f3ef,0xff979cab,0xff484c55,0xfff4f3ef,0xff222736,0x0,0xe,0x1,0x8,0xc,0xffc4ccd8,0x1,},
    {0x0,0x1,0x0,0x1,0x0,0xff1b1d22,0xff111317,0x0,0x0,0xff0b0d14,0x0,0xff0b0d14,0xff181c28,0xff222736,0xfff4f3ef,0xff979cab,0xffcfd2dc,0xff26282d,0xff181c28,0xfff4f3ef,0xffaeaeaf,0xff2e323c,0xffff8f85,0x0,0xff393b3f,0xfff4f3ef,0xff222428,0xffcfd2dc,0xffc4ccd8,0xff0b0d14,0xff0e1018,0xff26282f,0xfff4f3ef,0xff979cab,0xff484c55,0xfff4f3ef,0xff222736,0x0,0xe,0x1,0x8,0xc,0xffc4ccd8,0x1,},
    {0x1,0x0,0x0,0x1,0x0,0xffd6e5c6,0xffd9c8ec,0x34ffc496,0xd,0xffd9c8ec,0x2,0xffd9c8ec,0xffeae1f5,0xfff0e9f7,0xff1b1d22,0xff636468,0xff4a4c50,0xffc7c6c8,0xfff4f0fa,0xff1b1d22,0xff606167,0xffdedbe4,0xffb31b1b,0x0,0xfff8f8f8,0xff1b1d22,0xffe6e5e6,0xff1b1d22,0xff6f8f4e,0xffffffff,0xff1e1f24,0xff303136,0xfff5f5f7,0xff949598,0xff5d7842,0xffffffff,0xff393a3e,0x0,0xe,0x0,0x8,0xc,0xff6f8f4e,0x0,},
    {0x1,0x1,0x0,0x1,0x0,0xff3d403c,0xff3c3843,0xcd6e5c6,0xd,0xff3c3843,0x2,0xff3c3843,0xff4c4852,0xff53505a,0xfff2f2f4,0xff989998,0xffbfc0c0,0xff4d4f4c,0xff514e58,0xfff2f2f4,0xffc1c1c5,0xff615e68,0xffffada6,0x0,0xff565559,0xfff2f2f4,0xff4b4a4d,0xfff2f2f4,0xff879c7c,0xffffffff,0xff24252a,0xff36363b,0xfff5f5f7,0xff97979b,0xff505f49,0xffffffff,0xff3e3f44,0x0,0xe,0x0,0x8,0xc,0xff6f8f4e,0x0,},
    {0x1,0x0,0x0,0x1,0x0,0xffd6e5c6,0xffd9c8ec,0x34ffc496,0xd,0xffd9c8ec,0x2,0xffd9c8ec,0xffeae1f5,0xfff0e9f7,0xff1b1d22,0xff636468,0xff4a4c50,0xffc7c6c8,0xfff4f0fa,0xff1b1d22,0xff606167,0xffdedbe4,0xffb31b1b,0x0,0xfff8f8f8,0xff1b1d22,0xffe6e5e6,0xff1b1d22,0xff6f8f4e,0xffffffff,0xff1e1f24,0xff303136,0xfff5f5f7,0xff949598,0xff5d7842,0xffffffff,0xff393a3e,0x0,0xe,0x0,0x8,0xc,0xff6f8f4e,0x0,},
    {0x1,0x1,0x0,0x1,0x0,0xff3d403c,0xff3c3843,0xcd6e5c6,0xd,0xff3c3843,0x2,0xff3c3843,0xff4c4852,0xff53505a,0xfff2f2f4,0xff989998,0xffbfc0c0,0xff4d4f4c,0xff514e58,0xfff2f2f4,0xffc1c1c5,0xff615e68,0xffffada6,0x0,0xff565559,0xfff2f2f4,0xff4b4a4d,0xfff2f2f4,0xff879c7c,0xffffffff,0xff24252a,0xff36363b,0xfff5f5f7,0xff97979b,0xff505f49,0xffffffff,0xff3e3f44,0x0,0xe,0x0,0x8,0xc,0xff6f8f4e,0x0,},
    {0x1,0x0,0x0,0x1,0x0,0xfff6d6c4,0xffe9c3d8,0x34ffc496,0xd,0xffe9c3d8,0x2,0xffe9c3d8,0xfff3deea,0xfff6e7ef,0xff1b1d22,0xff6c6063,0xff50494d,0xffddbdbe,0xfff9eef4,0xff1b1d22,0xff626065,0xffe3d9df,0xffb31b1b,0x0,0xfffcf6f6,0xff1b1d22,0xfff5dfdf,0xff1b1d22,0xffc4602f,0xffffffff,0xff1e1f24,0xff303136,0xfff5f5f7,0xff949598,0xffac5429,0xffffffff,0xff393a3e,0x0,0xe,0x0,0x8,0xc,0xffc4602f,0x0,},
    {0x1,0x1,0x0,0x1,0x0,0xff47403f,0xff40373e,0xcf6d6c4,0xd,0xff40373e,0x2,0xff40373e,0xff4f474d,0xff574f55,0xfff2f2f4,0xff9d999a,0xffc2c0c1,0xff564f4e,0xff554d53,0xfff2f2f4,0xffc3c0c3,0xff655e63,0xffffada6,0x0,0xff5c5558,0xfff2f2f4,0xff514a4c,0xfff2f2f4,0xffb8806a,0xffffffff,0xff24252a,0xff36363b,0xfff5f5f7,0xff97979b,0xff744c3c,0xffffffff,0xff3e3f44,0x0,0xe,0x0,0x8,0xc,0xffc4602f,0x0,},
    {0x1,0x0,0x0,0x1,0x0,0xffc9e1f2,0xffd1d6f4,0x34ffc496,0xd,0xffd1d6f4,0x2,0xffd1d6f4,0xffe6e8f9,0xffedeffb,0xff1b1d22,0xff5f6671,0xff484d56,0xffbdcae0,0xfff2f4fc,0xff1b1d22,0xff606268,0xffdddfe6,0xffb31b1b,0x0,0xfff6f9fd,0xff1b1d22,0xffdfe8f7,0xff1b1d22,0xff3b78c4,0xffffffff,0xff1e1f24,0xff303136,0xfff5f5f7,0xff949598,0xff346aac,0xffffffff,0xff393a3e,0x0,0xe,0x0,0x8,0xc,0xff3b78c4,0x0,},
    {0x1,0x1,0x0,0x1,0x0,0xff3d4249,0xff3a3c45,0xcc9e1f2,0xd,0xff3a3c45,0x2,0xff3a3c45,0xff4a4c54,0xff52535b,0xfff2f2f4,0xff989a9f,0xffbfc1c4,0xff4d5158,0xff505159,0xfff2f2f4,0xffc4c4c8,0xff606169,0xffffb1aa,0x0,0xff55585f,0xfff2f2f4,0xff4a4c54,0xfff2f2f4,0xff688ec0,0xffffffff,0xff24252a,0xff36363b,0xfff5f5f7,0xff97979b,0xff3a567b,0xffffffff,0xff3e3f44,0x0,0xe,0x0,0x8,0xc,0xff3b78c4,0x0,},
    {0x1,0x0,0x0,0x1,0x0,0xfff3cfd9,0xffe4cdf0,0x34ffc496,0xd,0xffe4cdf0,0x2,0xffe4cdf0,0xfff0e4f7,0xfff4ebf9,0xff1b1d22,0xff6a606c,0xff4f4953,0xffd9bed3,0xfff7f1fb,0xff1b1d22,0xff616167,0xffe1dce5,0xffb31b1b,0x0,0xfffcf6fa,0xff1b1d22,0xfff3dfee,0xff1b1d22,0xffb8467a,0xffffffff,0xff1e1f24,0xff303136,0xfff5f5f7,0xff949598,0xffa23e6b,0xffffffff,0xff393a3e,0x0,0xe,0x0,0x8,0xc,0xffb8467a,0x0,},
    {0x1,0x1,0x0,0x1,0x0,0xff463f43,0xff3f3a44,0xcf3cfd9,0xd,0xff3f3a44,0x2,0xff3f3a44,0xff4e4a53,0xff56525a,0xfff2f2f4,0xff9c999c,0xffc2c0c2,0xff554e52,0xff545059,0xfff2f2f4,0xffc5c4c8,0xff646069,0xffffb1aa,0x0,0xff5b565c,0xfff2f2f4,0xff504b51,0xfff2f2f4,0xffb17195,0xffffffff,0xff24252a,0xff36363b,0xfff5f5f7,0xff97979b,0xff6f415c,0xffffffff,0xff3e3f44,0x0,0xe,0x0,0x8,0xc,0xffb8467a,0x0,},
    {0x1,0x0,0x0,0x1,0x0,0xffdadbdf,0xffc9cbd2,0x34ffc496,0xd,0xffc9cbd2,0x2,0xffc9cbd2,0xffe1e2e6,0xffe9eaed,0xff1b1d22,0xff616268,0xff494b50,0xffc1c2c8,0xfff0f0f2,0xff1b1d22,0xff5f6165,0xffdbdbdd,0xffb31b1b,0x0,0xfff7f7f8,0xff1b1d22,0xffe2e2e6,0xff1b1d22,0xff55596a,0xffffffff,0xff1e1f24,0xff303136,0xfff5f5f7,0xff949598,0xff4b4e5d,0xffffffff,0xff393a3e,0x0,0xe,0x0,0x8,0xc,0xff55596a,0x0,},
    {0x1,0x1,0x0,0x1,0x0,0xff404144,0xff39393d,0xcdadbdf,0xd,0xff39393d,0x2,0xff39393d,0xff49494d,0xff515154,0xfff2f2f4,0xff999a9c,0xffc0c0c3,0xff4f5053,0xff4f4f52,0xfff2f2f4,0xffc1c1c3,0xff5f5f62,0xffffada6,0x0,0xff56565a,0xfff2f2f4,0xff4b4b4e,0xfff2f2f4,0xff777c8c,0xffffffff,0xff24252a,0xff36363b,0xfff5f5f7,0xff97979b,0xff454955,0xffffffff,0xff3e3f44,0x0,0xe,0x0,0x8,0xc,0xff55596a,0x0,},
    {0x1,0x0,0x0,0x1,0x0,0xff42cfae,0xffaaa2e0,0x34ffc496,0xd,0xffaaa2e0,0x2,0xffaaa2e0,0xffd0ccee,0xffdddaf3,0xff1b1d22,0xff3e5861,0xff32444b,0xff6daab7,0xffe7e5f6,0xff1b1d22,0xff5c5d66,0xffd3d1e1,0xffb31b1b,0x0,0xffe6f2f5,0xff1b1d22,0xffa6d2db,0xff1b1d22,0xff326c70,0xffffffff,0xff1e1f24,0xff303136,0xfff5f5f7,0xff949598,0xff2c5f63,0xffffffff,0xff393a3e,0x0,0xe,0x0,0x8,0xc,0xff326c70,0x0,},
    {0x1,0x1,0x0,0x1,0x0,0xff20453f,0xff26223b,0xc42cfae,0xd,0xff26223b,0x2,0xff26223b,0xff37344b,0xff403d53,0xfff2f2f4,0xff899c9a,0xffb7c2c1,0xff32544e,0xff3e3a51,0xfff2f2f4,0xffb8b7c0,0xff504c61,0xffff8f85,0x0,0xff404e56,0xfff2f2f4,0xff32424b,0xfff2f2f4,0xff638790,0xffffffff,0xff24252a,0xff36363b,0xfff5f5f7,0xff97979b,0xff375158,0xffffffff,0xff3e3f44,0x0,0xe,0x0,0x8,0xc,0xff326c70,0x0,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xff0a6cdc,0xffffffff,0xffdcdce0,0xff1d1d1f,0xff0a72e8,0xffffffff,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xff0a6cdc,0xffffffff,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xff0a72e8,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xff0a6cdc,0xffffffff,0xffdcdce0,0xff1d1d1f,0xff0a72e8,0xffffffff,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xff0a6cdc,0xffffffff,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xff0a72e8,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xff0a6cdc,0xffffffff,0xffdcdce0,0xff1d1d1f,0xff0a72e8,0xffffffff,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xff0a6cdc,0xffffffff,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xff0a72e8,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xff0a6cdc,0xffffffff,0xffdcdce0,0xff1d1d1f,0xff0a72e8,0xffffffff,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xff0a6cdc,0xffffffff,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xff0a72e8,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xff2f9a52,0xff1d1d1f,0xffdcdce0,0xff1d1d1f,0xff2f9a52,0xff1d1d1f,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xff2f9a52,0xff1d1d1f,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xff2f9a52,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xff2f9a52,0xff1d1d1f,0xffdcdce0,0xff1d1d1f,0xff2f9a52,0xff1d1d1f,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xff2f9a52,0xff1d1d1f,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xff2f9a52,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xff8a4fd6,0xffffffff,0xffdcdce0,0xff1d1d1f,0xff8a4fd6,0xffffffff,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xff8a4fd6,0xffffffff,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xff8a4fd6,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xff8a4fd6,0xffffffff,0xffdcdce0,0xff1d1d1f,0xff8a4fd6,0xffffffff,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xff8a4fd6,0xffffffff,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xff8a4fd6,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xffd58a00,0xff1d1d1f,0xffdcdce0,0xff1d1d1f,0xffd58a00,0xff1d1d1f,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xffd58a00,0xff1d1d1f,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xffd58a00,0x1,},
    {0x2,0x0,0x0,0x1,0x0,0xffececee,0xffe6e6e9,0x0,0x0,0xffe9e9ec,0x0,0xfff6f6f7,0xffffffff,0xfffbfbfc,0xff1d1d1f,0xff6e6f75,0xff4a4b50,0xffd9d9dd,0xfff8f8f9,0xff1d1d1f,0xff636365,0xffe2e2e3,0xffb31b1b,0x0,0xffd58a00,0xff1d1d1f,0xffdcdce0,0xff1d1d1f,0xffd58a00,0xff1d1d1f,0xfffafafc,0xffdedee2,0xff1d1d1f,0xff86868b,0xffd58a00,0xff1d1d1f,0xffe9eaee,0x0,0xc,0x0,0x6,0xa,0xffd58a00,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff1e282e,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xff7fd4ff,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff212d33,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xff7fd4ff,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff1e282e,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xff7fd4ff,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff212d33,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xff7fd4ff,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff1e282e,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xff7fd4ff,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff212d33,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xff7fd4ff,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff1e282e,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xff7fd4ff,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff212d33,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xff7fd4ff,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff2e2517,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xffffb547,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff332919,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xffffb547,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff2e2517,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xffffb547,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff332919,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xffffb547,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff252c1c,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xffb6f36a,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff29321e,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xffb6f36a,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff252c1c,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xffb6f36a,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff29321e,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xffb6f36a,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff2c2c2c,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xfff2f2f2,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff313131,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xfff2f2f2,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff000000,0xff000000,0x0,0x0,0xff000000,0x0,0xff000000,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff1a1a1a,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff2c2c2c,0xfff4f4f4,0xff0e0e0e,0xffbdbdbd,0xfff2f2f2,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff313131,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xfff2f2f2,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff141621,0xff141621,0x0,0x0,0xff10121b,0x0,0xff10121b,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff3e3448,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff323744,0xfff4f4f4,0xff282535,0xffbdbdbd,0xff44f28a,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff193123,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xff44f28a,0x1,},
    {0x3,0x1,0x0,0x1,0x0,0xff141621,0xff141621,0x0,0x0,0xff10121b,0x0,0xff10121b,0xff0d0d0d,0xff161616,0xffe8e8e8,0xff7a7a7a,0xffa7a7a7,0xff3e3448,0xff161616,0xffe8e8e8,0xffa5a5a5,0xff2b2b2b,0xffff8f85,0x0,0xff323744,0xfff4f4f4,0xff282535,0xffbdbdbd,0xff44f28a,0xff000000,0xff050505,0xff1f1f1f,0xffededed,0xff6a6a6a,0xff193123,0xfff4f4f4,0xff161616,0x0,0xa,0x1,0x6,0xa,0xff44f28a,0x1,},
    {0x4,0x0,0x0,0x1,0x0,0xffdbe0e6,0xffcdd4dd,0x0,0x0,0xffdbe0e6,0x1,0xffdbe0e6,0xffdbe0e6,0xffedf0f3,0xff17181b,0xff6f7276,0xff4e5054,0xffccd0d6,0xfff5f6f8,0xff17181b,0xff5e5f62,0xffdfe0e2,0xffb31b1b,0x0,0xffffffff,0xff17181b,0xffe7ebef,0xff17181b,0xff5b8fd6,0xffffffff,0xfffcfcfd,0xffe3e3e4,0xff17181b,0xff7e7f81,0xffe8eff9,0xff17181b,0xffeceef2,0x0,0x10,0x0,0x8,0xc,0xff5f7894,0x1,},
    {0x4,0x1,0x0,0x1,0x0,0xff3a4756,0xff2c3642,0x0,0x0,0xff3a4756,0x1,0xff3a4756,0xff3a4756,0xff4a5664,0xffeef0f3,0xff9da4ac,0xffc1c6cc,0xff4a5664,0xff48525f,0xffeff1f4,0xffc0c4ca,0xff59626e,0xffffb1aa,0x0,0xff1b222a,0xffeef0f3,0xff414c59,0xffeef0f3,0xff5b8fd6,0xffffffff,0xff1c1e23,0xff303237,0xfff2f3f5,0xff929397,0xff333539,0xfff2f3f5,0xff37393d,0x0,0x10,0x0,0x8,0xc,0xff5f7894,0x1,},
    {0x4,0x0,0x0,0x1,0x0,0xffdbe0e6,0xffcdd4dd,0x0,0x0,0xffdbe0e6,0x1,0xffdbe0e6,0xffdbe0e6,0xffedf0f3,0xff17181b,0xff6f7276,0xff4e5054,0xffccd0d6,0xfff5f6f8,0xff17181b,0xff5e5f62,0xffdfe0e2,0xffb31b1b,0x0,0xffffffff,0xff17181b,0xffe7ebef,0xff17181b,0xff5b8fd6,0xffffffff,0xfffcfcfd,0xffe3e3e4,0xff17181b,0xff7e7f81,0xffe8eff9,0xff17181b,0xffeceef2,0x0,0x10,0x0,0x8,0xc,0xff5f7894,0x1,},
    {0x4,0x1,0x0,0x1,0x0,0xff3a4756,0xff2c3642,0x0,0x0,0xff3a4756,0x1,0xff3a4756,0xff3a4756,0xff4a5664,0xffeef0f3,0xff9da4ac,0xffc1c6cc,0xff4a5664,0xff48525f,0xffeff1f4,0xffc0c4ca,0xff59626e,0xffffb1aa,0x0,0xff1b222a,0xffeef0f3,0xff414c59,0xffeef0f3,0xff5b8fd6,0xffffffff,0xff1c1e23,0xff303237,0xfff2f3f5,0xff929397,0xff333539,0xfff2f3f5,0xff37393d,0x0,0x10,0x0,0x8,0xc,0xff5f7894,0x1,},
    {0x4,0x0,0x0,0x1,0x0,0xffe3e4e7,0xffd6d9dd,0x0,0x0,0xffe3e4e7,0x1,0xffe3e4e7,0xffe3e4e7,0xfff1f2f3,0xff17181b,0xff737477,0xff505154,0xffd3d4d7,0xfff7f7f8,0xff17181b,0xff5f5f62,0xffe1e1e2,0xffb31b1b,0x0,0xffffffff,0xff17181b,0xffecedef,0xff17181b,0xff6b7380,0xffffffff,0xfffcfcfd,0xffe3e3e4,0xff17181b,0xff7e7f81,0xffeaebed,0xff17181b,0xffeceef2,0x0,0x10,0x0,0x8,0xc,0xff8c8f96,0x1,},
    {0x4,0x1,0x0,0x1,0x0,0xff43454b,0xff3b3e43,0x0,0x0,0xff43454b,0x1,0xff43454b,0xff43454b,0xff525459,0xffeef0f3,0xffa1a3a7,0xffc3c5c9,0xff525459,0xff505156,0xfff0f2f5,0xffc3c4c8,0xff606166,0xffffb1aa,0x0,0xff212328,0xffeef0f3,0xff4c4f54,0xffeef0f3,0xff6b7380,0xffffffff,0xff1c1e23,0xff303237,0xfff2f3f5,0xff929397,0xff333539,0xfff2f3f5,0xff37393d,0x0,0x10,0x0,0x8,0xc,0xff8c8f96,0x1,},
    {0x4,0x0,0x0,0x1,0x0,0xffdee3e0,0xffd1d8d4,0x0,0x0,0xffdee3e0,0x1,0xffdee3e0,0xffdee3e0,0xffeff1f0,0xff17181b,0xff717374,0xff4f5152,0xffced3d0,0xfff6f7f6,0xff17181b,0xff5e5f61,0xffe0e1e0,0xffb31b1b,0x0,0xffffffff,0xff17181b,0xffeaedeb,0xff17181b,0xff5d9a5a,0xffffffff,0xfffcfcfd,0xffe3e3e4,0xff17181b,0xff7e7f81,0xffe8f1e8,0xff17181b,0xffeceef2,0x0,0x10,0x0,0x8,0xc,0xff6f8a6a,0x1,},
    {0x4,0x1,0x0,0x1,0x0,0xff3e4b40,0xff323c34,0x0,0x0,0xff3e4b40,0x1,0xff3e4b40,0xff3e4b40,0xff4d594f,0xffeef0f3,0xff9fa6a2,0xffc2c7c6,0xff4d594f,0xff4b564d,0xfff3f5f6,0xffc3c8c6,0xff5c665e,0xffffb5ae,0x0,0xff1e2422,0xffeef0f3,0xff465148,0xffeef0f3,0xff5d9a5a,0xffffffff,0xff1c1e23,0xff303237,0xfff2f3f5,0xff929397,0xff333539,0xfff2f3f5,0xff37393d,0x0,0x10,0x0,0x8,0xc,0xff6f8a6a,0x1,},
    {0x4,0x0,0x0,0x1,0x0,0xffe1dee6,0xffd5d1dc,0x0,0x0,0xffe1dee6,0x1,0xffe1dee6,0xffe1dee6,0xfff0eff3,0xff17181b,0xff727176,0xff504f54,0xffd1ced6,0xfff7f6f8,0xff17181b,0xff5f5f62,0xffe1e0e2,0xffb31b1b,0x0,0xffffffff,0xff17181b,0xffebeaef,0xff17181b,0xff9a6bc0,0xffffffff,0xfffcfcfd,0xffe3e3e4,0xff17181b,0xff7e7f81,0xfff1eaf6,0xff17181b,0xffeceef2,0x0,0x10,0x0,0x8,0xc,0xff85698f,0x1,},
    {0x4,0x1,0x0,0x1,0x0,0xff4b4054,0xff393140,0x0,0x0,0xff4b4054,0x1,0xff4b4054,0xff4b4054,0xff594f62,0xffeef0f3,0xffa5a1ab,0xffc5c4cb,0xff594f62,0xff5a5162,0xffffffff,0xffcac7cd,0xff6b6272,0xffffb9b2,0x0,0xff221f29,0xffeef0f3,0xff4f4757,0xffeef0f3,0xff9a6bc0,0xffffffff,0xff1c1e23,0xff303237,0xfff2f3f5,0xff929397,0xff333539,0xfff2f3f5,0xff37393d,0x0,0x10,0x0,0x8,0xc,0xff85698f,0x1,},
}};

// What the same code read from each stored dict and wrote back (theme_oracle.h, StoredRows).
inline constexpr auto kStoredOracle = std::to_array<const char*>({
    R"~(prism {} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"nope"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":3} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"Sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"tide"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"rose"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"graphite"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"aurora"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"blue"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"green"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"purple"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"amber"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"ice"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"lime"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"white"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"pixel"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"slate"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"fog"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"moss"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"plum"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"custom1":"#7a3fd1"} => {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"custom2":"#ffe08a"} => {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"custom1":"#7A3FD1","custom2":"#FFE08A","preset":"dusk"} => {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"custom1":"#12345"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"custom1":"red","custom2":"#11223344"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"custom1":7} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"texture":"theme"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"texture":"smooth"} => {"glow":35,"grain":20,"scheme":"auto","texture":"smooth"} | {"glow":35,"grain":20,"scheme":"auto","texture":"smooth","theme":"prism"})~",
    R"~(prism {"texture":"facets"} => {"glow":35,"grain":20,"scheme":"auto","texture":"facets"} | {"glow":35,"grain":20,"scheme":"auto","texture":"facets","theme":"prism"})~",
    R"~(prism {"texture":"dots"} => {"glow":35,"grain":20,"scheme":"auto","texture":"dots"} | {"glow":35,"grain":20,"scheme":"auto","texture":"dots","theme":"prism"})~",
    R"~(prism {"texture":"ripples"} => {"glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"prism"})~",
    R"~(prism {"texture":"waves"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"texture":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"texture":2} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"grain":0,"glow":0} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"grain":55,"glow":60} => {"glow":60,"grain":55,"scheme":"auto"} | {"glow":60,"grain":55,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"grain":100,"glow":100} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"grain":-5,"glow":-1} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"grain":101,"glow":1000} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"grain":2147483647,"glow":-2147483648} => {"glow":0,"grain":100,"scheme":"auto"} | {"glow":0,"grain":100,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"grain":"55","glow":"60"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"grain":5.5,"glow":true} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"scheme":"auto"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"scheme":"light"} => {"glow":35,"grain":20,"scheme":"light"} | {"glow":35,"grain":20,"scheme":"light","theme":"prism"})~",
    R"~(prism {"scheme":"dark"} => {"glow":35,"grain":20,"scheme":"dark"} | {"glow":35,"grain":20,"scheme":"dark","theme":"prism"})~",
    R"~(prism {"scheme":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"scheme":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"scheme":1} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"unknown":"kept?","grain":10} => {"glow":35,"grain":10,"scheme":"auto"} | {"glow":35,"grain":10,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"preset":"aurora","grain":70,"glow":20,"scheme":"dark","texture":"dots"} => {"glow":20,"grain":70,"scheme":"dark","texture":"dots"} | {"glow":20,"grain":70,"scheme":"dark","texture":"dots","theme":"prism"})~",
    R"~(prism {"preset":"pixel","custom1":"#010203","texture":"smooth","scheme":"light"} => {"custom1":"#010203","glow":35,"grain":20,"scheme":"light","texture":"smooth"} | {"custom1":"#010203","glow":35,"grain":20,"scheme":"light","texture":"smooth","theme":"prism"})~",
    R"~(prism {"preset":"moss","custom2":"#abcdef","texture":"ripples"} => {"custom2":"#abcdef","glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"custom2":"#abcdef","glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"prism"})~",
    R"~(prism {"preset":null,"custom1":null,"grain":null,"scheme":null,"texture":null} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(prism {"theme":"lumen","preset":"blue"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"prism"})~",
    R"~(afterglow {} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"nope"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":3} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"Sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"sage"} => {"glow":35,"grain":20,"preset":"sage","scheme":"auto"} | {"glow":35,"grain":20,"preset":"sage","scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"dusk"} => {"glow":35,"grain":20,"preset":"dusk","scheme":"auto"} | {"glow":35,"grain":20,"preset":"dusk","scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"tide"} => {"glow":35,"grain":20,"preset":"tide","scheme":"auto"} | {"glow":35,"grain":20,"preset":"tide","scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"rose"} => {"glow":35,"grain":20,"preset":"rose","scheme":"auto"} | {"glow":35,"grain":20,"preset":"rose","scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"graphite"} => {"glow":35,"grain":20,"preset":"graphite","scheme":"auto"} | {"glow":35,"grain":20,"preset":"graphite","scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"aurora"} => {"glow":35,"grain":20,"preset":"aurora","scheme":"auto"} | {"glow":35,"grain":20,"preset":"aurora","scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"blue"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"green"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"purple"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"amber"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"ice"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"lime"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"white"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"pixel"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"slate"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"fog"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"moss"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"plum"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"custom1":"#7a3fd1"} => {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"custom2":"#ffe08a"} => {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"custom1":"#7A3FD1","custom2":"#FFE08A","preset":"dusk"} => {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"preset":"dusk","scheme":"auto"} | {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"preset":"dusk","scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"custom1":"#12345"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"custom1":"red","custom2":"#11223344"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"custom1":7} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"texture":"theme"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"texture":"smooth"} => {"glow":35,"grain":20,"scheme":"auto","texture":"smooth"} | {"glow":35,"grain":20,"scheme":"auto","texture":"smooth","theme":"afterglow"})~",
    R"~(afterglow {"texture":"facets"} => {"glow":35,"grain":20,"scheme":"auto","texture":"facets"} | {"glow":35,"grain":20,"scheme":"auto","texture":"facets","theme":"afterglow"})~",
    R"~(afterglow {"texture":"dots"} => {"glow":35,"grain":20,"scheme":"auto","texture":"dots"} | {"glow":35,"grain":20,"scheme":"auto","texture":"dots","theme":"afterglow"})~",
    R"~(afterglow {"texture":"ripples"} => {"glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"afterglow"})~",
    R"~(afterglow {"texture":"waves"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"texture":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"texture":2} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"grain":0,"glow":0} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"grain":55,"glow":60} => {"glow":60,"grain":55,"scheme":"auto"} | {"glow":60,"grain":55,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"grain":100,"glow":100} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"grain":-5,"glow":-1} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"grain":101,"glow":1000} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"grain":2147483647,"glow":-2147483648} => {"glow":0,"grain":100,"scheme":"auto"} | {"glow":0,"grain":100,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"grain":"55","glow":"60"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"grain":5.5,"glow":true} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"scheme":"auto"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"scheme":"light"} => {"glow":35,"grain":20,"scheme":"light"} | {"glow":35,"grain":20,"scheme":"light","theme":"afterglow"})~",
    R"~(afterglow {"scheme":"dark"} => {"glow":35,"grain":20,"scheme":"dark"} | {"glow":35,"grain":20,"scheme":"dark","theme":"afterglow"})~",
    R"~(afterglow {"scheme":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"scheme":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"scheme":1} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"unknown":"kept?","grain":10} => {"glow":35,"grain":10,"scheme":"auto"} | {"glow":35,"grain":10,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"preset":"aurora","grain":70,"glow":20,"scheme":"dark","texture":"dots"} => {"glow":20,"grain":70,"preset":"aurora","scheme":"dark","texture":"dots"} | {"glow":20,"grain":70,"preset":"aurora","scheme":"dark","texture":"dots","theme":"afterglow"})~",
    R"~(afterglow {"preset":"pixel","custom1":"#010203","texture":"smooth","scheme":"light"} => {"custom1":"#010203","glow":35,"grain":20,"scheme":"light","texture":"smooth"} | {"custom1":"#010203","glow":35,"grain":20,"scheme":"light","texture":"smooth","theme":"afterglow"})~",
    R"~(afterglow {"preset":"moss","custom2":"#abcdef","texture":"ripples"} => {"custom2":"#abcdef","glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"custom2":"#abcdef","glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"afterglow"})~",
    R"~(afterglow {"preset":null,"custom1":null,"grain":null,"scheme":null,"texture":null} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(afterglow {"theme":"lumen","preset":"blue"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"afterglow"})~",
    R"~(lumen {} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"nope"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":3} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"Sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"tide"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"rose"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"graphite"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"aurora"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"blue"} => {"glow":35,"grain":20,"preset":"blue","scheme":"auto"} | {"glow":35,"grain":20,"preset":"blue","scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"green"} => {"glow":35,"grain":20,"preset":"green","scheme":"auto"} | {"glow":35,"grain":20,"preset":"green","scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"purple"} => {"glow":35,"grain":20,"preset":"purple","scheme":"auto"} | {"glow":35,"grain":20,"preset":"purple","scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"amber"} => {"glow":35,"grain":20,"preset":"amber","scheme":"auto"} | {"glow":35,"grain":20,"preset":"amber","scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"ice"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"lime"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"white"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"pixel"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"slate"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"fog"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"moss"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"plum"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"custom1":"#7a3fd1"} => {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"custom2":"#ffe08a"} => {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"custom1":"#7A3FD1","custom2":"#FFE08A","preset":"dusk"} => {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"custom1":"#12345"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"custom1":"red","custom2":"#11223344"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"custom1":7} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"texture":"theme"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"texture":"smooth"} => {"glow":35,"grain":20,"scheme":"auto","texture":"smooth"} | {"glow":35,"grain":20,"scheme":"auto","texture":"smooth","theme":"lumen"})~",
    R"~(lumen {"texture":"facets"} => {"glow":35,"grain":20,"scheme":"auto","texture":"facets"} | {"glow":35,"grain":20,"scheme":"auto","texture":"facets","theme":"lumen"})~",
    R"~(lumen {"texture":"dots"} => {"glow":35,"grain":20,"scheme":"auto","texture":"dots"} | {"glow":35,"grain":20,"scheme":"auto","texture":"dots","theme":"lumen"})~",
    R"~(lumen {"texture":"ripples"} => {"glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"lumen"})~",
    R"~(lumen {"texture":"waves"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"texture":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"texture":2} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"grain":0,"glow":0} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"grain":55,"glow":60} => {"glow":60,"grain":55,"scheme":"auto"} | {"glow":60,"grain":55,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"grain":100,"glow":100} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"grain":-5,"glow":-1} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"grain":101,"glow":1000} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"grain":2147483647,"glow":-2147483648} => {"glow":0,"grain":100,"scheme":"auto"} | {"glow":0,"grain":100,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"grain":"55","glow":"60"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"grain":5.5,"glow":true} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"scheme":"auto"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"scheme":"light"} => {"glow":35,"grain":20,"scheme":"light"} | {"glow":35,"grain":20,"scheme":"light","theme":"lumen"})~",
    R"~(lumen {"scheme":"dark"} => {"glow":35,"grain":20,"scheme":"dark"} | {"glow":35,"grain":20,"scheme":"dark","theme":"lumen"})~",
    R"~(lumen {"scheme":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"scheme":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"scheme":1} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"unknown":"kept?","grain":10} => {"glow":35,"grain":10,"scheme":"auto"} | {"glow":35,"grain":10,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"preset":"aurora","grain":70,"glow":20,"scheme":"dark","texture":"dots"} => {"glow":20,"grain":70,"scheme":"dark","texture":"dots"} | {"glow":20,"grain":70,"scheme":"dark","texture":"dots","theme":"lumen"})~",
    R"~(lumen {"preset":"pixel","custom1":"#010203","texture":"smooth","scheme":"light"} => {"custom1":"#010203","glow":35,"grain":20,"scheme":"light","texture":"smooth"} | {"custom1":"#010203","glow":35,"grain":20,"scheme":"light","texture":"smooth","theme":"lumen"})~",
    R"~(lumen {"preset":"moss","custom2":"#abcdef","texture":"ripples"} => {"custom2":"#abcdef","glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"custom2":"#abcdef","glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"lumen"})~",
    R"~(lumen {"preset":null,"custom1":null,"grain":null,"scheme":null,"texture":null} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"lumen"})~",
    R"~(lumen {"theme":"lumen","preset":"blue"} => {"glow":35,"grain":20,"preset":"blue","scheme":"auto"} | {"glow":35,"grain":20,"preset":"blue","scheme":"auto","theme":"lumen"})~",
    R"~(eclipse {} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"nope"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":3} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"Sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"tide"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"rose"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"graphite"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"aurora"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"blue"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"green"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"purple"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"amber"} => {"glow":35,"grain":20,"preset":"amber","scheme":"auto"} | {"glow":35,"grain":20,"preset":"amber","scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"ice"} => {"glow":35,"grain":20,"preset":"ice","scheme":"auto"} | {"glow":35,"grain":20,"preset":"ice","scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"lime"} => {"glow":35,"grain":20,"preset":"lime","scheme":"auto"} | {"glow":35,"grain":20,"preset":"lime","scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"white"} => {"glow":35,"grain":20,"preset":"white","scheme":"auto"} | {"glow":35,"grain":20,"preset":"white","scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"pixel"} => {"glow":35,"grain":20,"preset":"pixel","scheme":"auto"} | {"glow":35,"grain":20,"preset":"pixel","scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"slate"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"fog"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"moss"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"plum"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"custom1":"#7a3fd1"} => {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"custom2":"#ffe08a"} => {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"custom1":"#7A3FD1","custom2":"#FFE08A","preset":"dusk"} => {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"custom1":"#12345"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"custom1":"red","custom2":"#11223344"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"custom1":7} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"texture":"theme"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"texture":"smooth"} => {"glow":35,"grain":20,"scheme":"auto","texture":"smooth"} | {"glow":35,"grain":20,"scheme":"auto","texture":"smooth","theme":"eclipse"})~",
    R"~(eclipse {"texture":"facets"} => {"glow":35,"grain":20,"scheme":"auto","texture":"facets"} | {"glow":35,"grain":20,"scheme":"auto","texture":"facets","theme":"eclipse"})~",
    R"~(eclipse {"texture":"dots"} => {"glow":35,"grain":20,"scheme":"auto","texture":"dots"} | {"glow":35,"grain":20,"scheme":"auto","texture":"dots","theme":"eclipse"})~",
    R"~(eclipse {"texture":"ripples"} => {"glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"eclipse"})~",
    R"~(eclipse {"texture":"waves"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"texture":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"texture":2} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"grain":0,"glow":0} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"grain":55,"glow":60} => {"glow":60,"grain":55,"scheme":"auto"} | {"glow":60,"grain":55,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"grain":100,"glow":100} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"grain":-5,"glow":-1} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"grain":101,"glow":1000} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"grain":2147483647,"glow":-2147483648} => {"glow":0,"grain":100,"scheme":"auto"} | {"glow":0,"grain":100,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"grain":"55","glow":"60"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"grain":5.5,"glow":true} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"scheme":"auto"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"scheme":"light"} => {"glow":35,"grain":20,"scheme":"light"} | {"glow":35,"grain":20,"scheme":"light","theme":"eclipse"})~",
    R"~(eclipse {"scheme":"dark"} => {"glow":35,"grain":20,"scheme":"dark"} | {"glow":35,"grain":20,"scheme":"dark","theme":"eclipse"})~",
    R"~(eclipse {"scheme":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"scheme":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"scheme":1} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"unknown":"kept?","grain":10} => {"glow":35,"grain":10,"scheme":"auto"} | {"glow":35,"grain":10,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"preset":"aurora","grain":70,"glow":20,"scheme":"dark","texture":"dots"} => {"glow":20,"grain":70,"scheme":"dark","texture":"dots"} | {"glow":20,"grain":70,"scheme":"dark","texture":"dots","theme":"eclipse"})~",
    R"~(eclipse {"preset":"pixel","custom1":"#010203","texture":"smooth","scheme":"light"} => {"custom1":"#010203","glow":35,"grain":20,"preset":"pixel","scheme":"light","texture":"smooth"} | {"custom1":"#010203","glow":35,"grain":20,"preset":"pixel","scheme":"light","texture":"smooth","theme":"eclipse"})~",
    R"~(eclipse {"preset":"moss","custom2":"#abcdef","texture":"ripples"} => {"custom2":"#abcdef","glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"custom2":"#abcdef","glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"eclipse"})~",
    R"~(eclipse {"preset":null,"custom1":null,"grain":null,"scheme":null,"texture":null} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(eclipse {"theme":"lumen","preset":"blue"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"eclipse"})~",
    R"~(meridian {} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"nope"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":3} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"Sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"sage"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"tide"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"rose"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"graphite"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"aurora"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"blue"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"green"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"purple"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"amber"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"ice"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"lime"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"white"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"pixel"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"slate"} => {"glow":35,"grain":20,"preset":"slate","scheme":"auto"} | {"glow":35,"grain":20,"preset":"slate","scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"fog"} => {"glow":35,"grain":20,"preset":"fog","scheme":"auto"} | {"glow":35,"grain":20,"preset":"fog","scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"moss"} => {"glow":35,"grain":20,"preset":"moss","scheme":"auto"} | {"glow":35,"grain":20,"preset":"moss","scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"plum"} => {"glow":35,"grain":20,"preset":"plum","scheme":"auto"} | {"glow":35,"grain":20,"preset":"plum","scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"custom1":"#7a3fd1"} => {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"custom2":"#ffe08a"} => {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"custom1":"#7A3FD1","custom2":"#FFE08A","preset":"dusk"} => {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto"} | {"custom1":"#7a3fd1","custom2":"#ffe08a","glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"custom1":"#12345"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"custom1":"red","custom2":"#11223344"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"custom1":7} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"texture":"theme"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"texture":"smooth"} => {"glow":35,"grain":20,"scheme":"auto","texture":"smooth"} | {"glow":35,"grain":20,"scheme":"auto","texture":"smooth","theme":"meridian"})~",
    R"~(meridian {"texture":"facets"} => {"glow":35,"grain":20,"scheme":"auto","texture":"facets"} | {"glow":35,"grain":20,"scheme":"auto","texture":"facets","theme":"meridian"})~",
    R"~(meridian {"texture":"dots"} => {"glow":35,"grain":20,"scheme":"auto","texture":"dots"} | {"glow":35,"grain":20,"scheme":"auto","texture":"dots","theme":"meridian"})~",
    R"~(meridian {"texture":"ripples"} => {"glow":35,"grain":20,"scheme":"auto","texture":"ripples"} | {"glow":35,"grain":20,"scheme":"auto","texture":"ripples","theme":"meridian"})~",
    R"~(meridian {"texture":"waves"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"texture":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"texture":2} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"grain":0,"glow":0} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"grain":55,"glow":60} => {"glow":60,"grain":55,"scheme":"auto"} | {"glow":60,"grain":55,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"grain":100,"glow":100} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"grain":-5,"glow":-1} => {"glow":0,"grain":0,"scheme":"auto"} | {"glow":0,"grain":0,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"grain":101,"glow":1000} => {"glow":100,"grain":100,"scheme":"auto"} | {"glow":100,"grain":100,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"grain":2147483647,"glow":-2147483648} => {"glow":0,"grain":100,"scheme":"auto"} | {"glow":0,"grain":100,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"grain":"55","glow":"60"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"grain":5.5,"glow":true} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"scheme":"auto"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"scheme":"light"} => {"glow":35,"grain":20,"scheme":"light"} | {"glow":35,"grain":20,"scheme":"light","theme":"meridian"})~",
    R"~(meridian {"scheme":"dark"} => {"glow":35,"grain":20,"scheme":"dark"} | {"glow":35,"grain":20,"scheme":"dark","theme":"meridian"})~",
    R"~(meridian {"scheme":"dusk"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"scheme":""} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"scheme":1} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"unknown":"kept?","grain":10} => {"glow":35,"grain":10,"scheme":"auto"} | {"glow":35,"grain":10,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"preset":"aurora","grain":70,"glow":20,"scheme":"dark","texture":"dots"} => {"glow":20,"grain":70,"scheme":"dark","texture":"dots"} | {"glow":20,"grain":70,"scheme":"dark","texture":"dots","theme":"meridian"})~",
    R"~(meridian {"preset":"pixel","custom1":"#010203","texture":"smooth","scheme":"light"} => {"custom1":"#010203","glow":35,"grain":20,"scheme":"light","texture":"smooth"} | {"custom1":"#010203","glow":35,"grain":20,"scheme":"light","texture":"smooth","theme":"meridian"})~",
    R"~(meridian {"preset":"moss","custom2":"#abcdef","texture":"ripples"} => {"custom2":"#abcdef","glow":35,"grain":20,"preset":"moss","scheme":"auto","texture":"ripples"} | {"custom2":"#abcdef","glow":35,"grain":20,"preset":"moss","scheme":"auto","texture":"ripples","theme":"meridian"})~",
    R"~(meridian {"preset":null,"custom1":null,"grain":null,"scheme":null,"texture":null} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(meridian {"theme":"lumen","preset":"blue"} => {"glow":35,"grain":20,"scheme":"auto"} | {"glow":35,"grain":20,"scheme":"auto","theme":"meridian"})~",
    R"~(space {} => none)~",
    R"~(space {"look":{}} => none)~",
    R"~(space {"look":{"theme":"nope"}} => none)~",
    R"~(space {"look":{"theme":3}} => none)~",
    R"~(space {"look":"afterglow"} => none)~",
    R"~(space {"look":{"preset":"sage"}} => none)~",
});
