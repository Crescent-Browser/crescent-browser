// Copyright 2026 Crescent Authors. MIT License.
// Theme folders (issue #281): the portable half. A theme is a folder with an optional crescent.toml (everything Crescent-specific) and an optional colors.toml
// (Omarchy's palette). This reads and checks the text of both; the browser half (chromium/crescent/theme_files.*) finds the folders and turns the result into
// what the browser draws. See README.md ("Theme folders").
//
// A theme is data only: nothing in either file can run, load or name a file. Reading never fails hard: a crescent.toml that does not parse or is too large gives
// `ok == false` with the reason, and anything wrong inside a file that parses becomes a warning and is ignored.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crescent::config {

inline constexpr char kThemesFolderName[] = "themes";
inline constexpr char kThemeFileName[] = "crescent.toml";
inline constexpr char kThemePaletteFileName[] = "colors.toml";

// What a see-through frame is laid over, one fixed colour on every system: white, as a Crescent window looks on macOS with the glass frame off (the window
// is opaque and Chromium clears an opaque window to white). On Windows and Linux the window may differ for a see-through frame (Desktop Aura clears an opaque
// window to the frame's own colour). The theme preview and the theme templates both lay the frame over this, so that they agree and the export is the same
// everywhere.
inline constexpr uint32_t kWindowBackdrop = 0xFFFFFFFFu;

inline constexpr size_t kMaxThemeFileBytes = 64u * 1024;
inline constexpr size_t kMaxThemeShades = 32;
inline constexpr size_t kMaxThemeIdBytes = 32;
inline constexpr size_t kMaxThemeNameBytes = 40;
inline constexpr size_t kMaxThemeSummaryBytes = 120;
// How many warnings are kept for one file; the ones left out are counted.
inline constexpr size_t kMaxThemeWarnings = 20;

// How many theme folders of a person's own are read, and how many themes a theme's `base` may lead through.
inline constexpr size_t kMaxUserThemes = 64;
inline constexpr size_t kMaxThemeBaseDepth = 4;
// How many folders skipped for their names are listed one by one, and how many entries of the themes folder are looked at.
inline constexpr size_t kMaxSkippedThemeStatuses = 16;
inline constexpr size_t kMaxThemeFolderEntries = 1024;

// A theme folder's name, and a shade's id: [a-z0-9][a-z0-9-]{0,31}.
bool IsThemeId(std::string_view id);
// One of the five themes that come with Crescent: also its rule set's name, and not a name for a theme of one's own.
bool IsShippedThemeId(std::string_view id);

// "Follow Omarchy": the theme Crescent makes from Omarchy's current colors.toml (chromium/crescent/theme_files.h), offered where Omarchy is installed. Its id is
// reserved like those of the themes that come with Crescent, and its file below is read beside that colors.toml as a theme folder's would be.
inline constexpr char kOmarchyThemeId[] = "omarchy";
inline constexpr char kOmarchyThemeFile[] = "name = \"Follow Omarchy\"\nsummary = \"The colours of your Omarchy theme, as you switch it\"\n";
// A name no theme folder of one's own may have.
bool IsReservedThemeId(std::string_view id);
// "#rrggbb" or "#rrggbbaa" as 0xAARRGGBB; none for anything else.
std::optional<uint32_t> ParseThemeColor(std::string_view text);
// A piece of a person's text as a message may show it: in quotes, a character that moves or hides text made a space, and a long text cut. `text` is UTF-8.
std::string QuoteThemeText(std::string_view text);

// ---- [tokens] ----

// The browser's ThemeTokens fields a theme may set, by name (test/theme_files_test.cc checks this list against the struct in chromium/crescent/themes.h).
enum class TokenKind { kColor, kNumber, kBool, kWord, kDecimal, kColors };
// How many colours a kColors token holds at most (at least one).
inline constexpr size_t kMaxTokenColors = 3;
struct TokenSpec {
  std::string_view name;
  TokenKind kind;
  int minimum = 0, maximum = 0;  // kNumber; kDecimal: in hundredths
  std::string_view words = {};   // kWord: the allowed words, separated by spaces
  // Carried by a Space's own texture, grain and glow controls: [tokens] may not set it (the top-level texture, grain and glow keys do).
  bool space_owned = false;
};
// Every token, in the order ThemeTokens declares them.
const std::vector<TokenSpec>& ThemeTokenSpecs();
const TokenSpec* FindThemeToken(std::string_view name);

// A kDecimal's number as a file writes it: 150 is "1.5", 100 is "1".
std::string DecimalTokenText(int hundredths);
// Whether a kind holds colours: what a look's own colours win over.
inline constexpr bool IsColourToken(TokenKind kind) { return kind == TokenKind::kColor || kind == TokenKind::kColors; }

struct TokenValue {
  std::string name;
  TokenKind kind = TokenKind::kColor;
  uint32_t color = 0;  // kColor, 0xAARRGGBB
  int number = 0;      // kNumber, clamped; kDecimal: whole hundredths (1.5 is 150), clamped
  bool flag = false;   // kBool
  std::string word;    // kWord
  std::vector<uint32_t> colors = {};  // kColors, 1 to kMaxTokenColors of them, in the file's order
  bool operator==(const TokenValue&) const = default;
};

// ---- crescent.toml ----

// One [shades.<id>] table. A colour that is not written is none; those written are opaque.
struct ThemeShade {
  std::string id;
  std::string name;  // the id when the file gives none
  std::optional<uint32_t> primary, secondary, tertiary, accent;
  // A theme of one's own: the theme that comes with Crescent whose shade this is, inherited as it is written there. Empty for a shade a person wrote.
  std::string shipped = {};
  bool operator==(const ThemeShade&) const = default;
};

struct ThemeFile {
  bool ok = false;     // false: the file is not loaded at all; `error` says why
  std::string error;
  std::string name;         // empty: not written (or refused)
  std::string summary;      // likewise
  std::string shade_label;  // likewise
  std::string rules;        // the built-in rule set that turns the data into tokens: "prism", "afterglow", "lumen", "eclipse", "meridian" or "palette"; else empty
  std::string rules_error;  // `rules` is written but is none of those: why (also a warning)
  std::string base;         // the theme this one inherits from, by folder name; else empty
  std::string base_error;   // `base` is written but is no folder name: why (also a warning)
  std::string default_shade;  // the id of the shade that is the default; empty: the first shade
  std::string scheme;       // "auto", "light" or "dark", else empty
  std::string texture;      // "theme", "smooth", "facets", "dots" or "ripples", else empty
  std::optional<int> grain, glow;  // 0..100
  std::vector<ThemeShade> shades;  // in the file's order
  std::vector<TokenValue> tokens, dark_tokens, light_tokens;  // [tokens], [tokens.dark], [tokens.light]
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};

// Reads the text of a crescent.toml. A shade is left out, with a warning, when a colour of it is not opaque ("#rrggbb", or "#rrggbbaa" ending in ff) or it
// lacks a colour its rules need (afterglow: primary, secondary and accent; meridian: primary and accent; lumen and eclipse: primary; without rules:
// primary). Prism has no shades, and a palette theme's shades come from its colors.toml, so neither reads any. `inherited_rules`: the rules of the theme's base,
// which decide that when the file writes none of its own.
ThemeFile ReadThemeFile(std::string_view text, std::string_view inherited_rules = {});

// ---- colors.toml ----

// The keys read from an Omarchy colors.toml (Omarchy 4, commit 8351a14, with the older names it still accepts). Every other key is ignored without a warning.
// `mode` (or the older `theme_type`) is "light" or "dark" and is not a colour.
const std::vector<std::string_view>& PaletteColorKeys();

struct ThemePalette {
  bool ok = false;
  std::string error;
  bool light = false;
  // Every colour that is written or can be filled in from the others, 0xAARRGGBB, by its canonical or older name.
  std::map<std::string, uint32_t, std::less<>> colors;
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
  std::optional<uint32_t> color(std::string_view key) const;
};

// Reads the text of a colors.toml and fills in what it leaves out, the way Omarchy's omarchy-theme-color does. `has_light_mode_file`: the folder holds a
// file named light.mode (Omarchy's older way to say a theme is light).
ThemePalette ReadPalette(std::string_view text, bool has_light_mode_file = false);

// What Omarchy's omarchy-theme-color fills in: every name it can have from the colours in `colors`, which keep their values except color0, color7, cursor and
// the older short names, which follow the names they stand for.
void FillPaletteColors(std::map<std::string, uint32_t, std::less<>>* colors);

// Omarchy's mix: `percent` of the way from a to b, each channel rounded; the result is opaque.
uint32_t MixThemeColor(uint32_t a, uint32_t b, int percent);
// The same mix, `part` of `whole` of the way (12.5% is 125 of 1000). `whole` is not 0, `part` is at most `whole`, and `whole` is at most 10^15.
uint32_t MixThemeColorParts(uint32_t a, uint32_t b, uint64_t part, uint64_t whole);

// What a window takes from a palette (see theme_palette.h), every colour opaque.
struct PaletteTheme {
  bool light = false;
  uint32_t background = 0, dark_background = 0, darker_background = 0, lighter_background = 0;
  uint32_t foreground = 0, dark_foreground = 0, light_foreground = 0, bright_foreground = 0;
  uint32_t selection = 0, muted = 0, accent = 0;
  std::vector<std::pair<std::string, uint32_t>> hues;  // by colors.toml key, in kPaletteHues order; those there are
  // The other names of the filled palette whose colour FillPaletteColors would not give from the ones above (brown, color8, selection_foreground and the like,
  // as the file writes them), in the order of their names. Templates read them (theme_template.h); the window does not.
  std::vector<std::pair<std::string, uint32_t>> others = {};
  bool operator==(const PaletteTheme&) const = default;
};

// ---- config-status.json ----

// One theme as config-status.json lists it.
struct ThemeStatus {
  std::string id;
  std::string name;   // for the Settings status line; may be empty
  std::string error;  // empty: loaded
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
  bool user = false;                   // one of the person's own (the config folder's themes folder); else it comes with Crescent
  std::vector<std::string> base = {};  // a person's theme: the themes it is based on, the nearest first
  bool skipped = false;                // a person's folder that is not read at all (its name, or too many folders)
  size_t more_folders = 0;             // how many further folders this one status stands for
  bool followed = false;               // Follow Omarchy: neither one of the person's folders nor one that comes with Crescent
  bool kept = false;                   // it did not load this time (`error`), and the version that last did is still in use
  bool operator==(const ThemeStatus&) const = default;
};
// The JSON array under "themes".
std::string BuildThemesJson(const std::vector<ThemeStatus>& themes);
// The Settings status line for the first shipped theme that did not load; empty when all did.
std::string ThemeProblemLine(const std::vector<ThemeStatus>& themes);
// The Settings status line for the person's own themes: the first that did not load, else the first warning, with how many more problems there are.
struct UserThemeProblem {
  bool failed = false;  // `text` names a theme that did not load (else a warning)
  std::string text;     // empty: nothing to say
};
UserThemeProblem FindUserThemeProblem(const std::vector<ThemeStatus>& themes);
// The line the theme pickers show while a theme's last good version stands in for it (`kept`): the theme `prefer` where it is one, else the first, with how many
// more there are. Empty: none.
std::string KeptThemeLine(const std::vector<ThemeStatus>& themes, std::string_view prefer);

// ---- A person's own themes ----

// Which of the folders in the themes folder are read. `names` are the folder names, in any order; hidden ones (a leading dot) are passed over in silence.
// A folder whose name is not a theme id, or is the name of a theme that comes with Crescent, is skipped with a status that says why (the first
// kMaxSkippedThemeStatuses of them, then one status for the rest); of the others the first kMaxUserThemes in byte order are read, and one status says how many
// are left out. `cut_short`: the themes folder has more than kMaxThemeFolderEntries entries and not all were looked at; a status with no id says so.
struct ThemeFolders {
  std::vector<std::string> read;     // in byte order
  std::vector<std::string> over;     // the usable names past the first kMaxUserThemes
  std::vector<ThemeStatus> skipped;  // in byte order of the folder names, then the summaries
};
ThemeFolders SelectThemeFolders(std::vector<std::string> names, bool cut_short = false);

// One folder to read: its name and the text of its crescent.toml (empty when it has none and has a colors.toml), or why there is nothing to read.
struct ThemeSource {
  std::string id;
  std::string text;
  std::string error;
  std::optional<std::string> palette = std::nullopt;  // the text of its colors.toml
  bool light_mode_file = false;                       // it holds a file named light.mode
  std::string palette_error = {};                     // it has a colors.toml that cannot be read: why
};

// One of the person's themes with its base chain applied. `theme` is what to draw when `status.error` is empty: rules, name, shades and the rest, the base's
// where the theme writes none of its own (never its name or summary); `theme.rules` is then one of the five, or "palette", and `palette` is set.
struct UserThemeResult {
  ThemeStatus status;
  ThemeFile theme;
  std::optional<PaletteTheme> palette = std::nullopt;
};

// Resolves `own` (the folders SelectThemeFolders chose), in their order. `shipped` holds the parsed files of the themes that come with Crescent, by name; one
// that could not be read is simply not there. `over`: ThemeFolders::over, so that a base among them is named as such. Each file's TOML is parsed once.
//
// Inherited: rules, shade_label, default_shade, scheme, texture, grain, glow, the shades and the three token tables, key by key with the theme's own winning. The
// base's shades come first, in its order; a shade of the same id takes its place, new ones follow. An inherited default_shade that is not among them is dropped
// without a word. A theme fails (is not loaded) when its file cannot be read or parsed, it
// has no name, its rules are not one of the five or neither it nor its base has any, or its base is missing, itself fails, goes round in a circle or leads
// through more than kMaxThemeBaseDepth themes. Anything else wrong is a warning and is left out.
//
// Palette themes: a folder with a colors.toml whose crescent.toml is absent, or names neither rules nor a base, has the rules "palette". Under those rules the
// shades are the palette's hues (theme_palette.h; [shades], default_shade and shade_label are warned about and ignored), the nearest colors.toml in the chain
// is the one drawn, a missing name is made from the folder's and a missing summary says where the colours come from. Such a theme fails when its colors.toml
// cannot be read or lacks a background or a foreground, or there is none at all. Under other rules a colors.toml is not read.
std::vector<UserThemeResult> ResolveUserThemes(const std::vector<ThemeSource>& own, const std::map<std::string, ThemeFile, std::less<>>& shipped,
                                              const std::vector<std::string>& over = {});

// The sources that ResolveUserThemes needs for the theme `id` alone: its own, then its base's, that one's base's, and so on. `read` gives the source of a theme, or none when there is
// none (or the caller wants no more). It is asked for no other theme, for none twice, and for at most kMaxThemeBaseDepth bases; never for a theme that comes with Crescent.
// The first result of ResolveUserThemes for these is the one it would have among all the themes. Empty when there is no `id`.
std::vector<ThemeSource> ReadThemeChain(const std::string& id, const std::function<std::optional<ThemeSource>(const std::string&)>& read);

// ---- Follow Omarchy ----

// How Omarchy's colors.toml was read: the browser (chromium/crescent/theme_files.cc) and the command-line tool each read the file and say which of these happened.
enum class OmarchyPaletteRead { kOk, kAbsent, kTooLarge, kUnreadable };

// The theme "Follow Omarchy" and its status, from what was read of Omarchy's current colors.toml. `light_mode_file`: the theme's folder holds a file named light.mode.
// The status has its name, `followed` set and `user` unset; `theme` and `palette` are filled when `status.error` is empty. A missing colors.toml is an error here (the
// callers decide whether a missing one is worth saying anything about).
UserThemeResult ResolveOmarchyTheme(OmarchyPaletteRead read, std::string colors, bool light_mode_file, const std::map<std::string, ThemeFile, std::less<>>& shipped);

}  // namespace crescent::config
