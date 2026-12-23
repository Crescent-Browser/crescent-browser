// Copyright 2026 Crescent Authors. MIT License.
// The browsers Crescent can import from, in one table (port plan PR 11, U10).
// Reading the data folder, favicons, the sandboxed parser, the import sheet's
// picker and the welcome page all look sources up here, so a browser is added
// or described in one place.
//
// `name` is also the importer's name for the source: it is stored with every
// import (`source_browser`) and feeds the import's identity, so an existing
// name must never change.
#pragma once
#include <string_view>

namespace crescent {

enum class ImportFamily {
  kArc,       // Arc's sidebar file plus Chromium Profiles under "User Data".
  kChromium,  // Chromium's Profile layout: Local State, Bookmarks, Sessions.
  kGecko,     // Firefox's layout: profiles.ini, compressed session files.
  kCrescent,  // One file: Crescent's own export (Settings › Advanced › Export).
};

// Where a source keeps its data on Windows: a folder under %LOCALAPPDATA% or
// %APPDATA% (browser_import_files.h resolves it).
enum class ImportWinBase {
  kNone,     // Not known: never detected on a PC, still chosen by hand.
  kLocal,    // %LOCALAPPDATA%
  kRoaming,  // %APPDATA%
};
struct ImportWinFolder {
  ImportWinBase base = ImportWinBase::kNone;
  std::string_view folder;  // Written with "/".
  // A packaged app: `folder` is inside %LOCALAPPDATA%\Packages\<the folder
  // whose name starts with this>. The rest of that name is found, never guessed.
  std::string_view package = {};
};

struct ImportSourceInfo {
  std::string_view id;      // Stable lowercase id (welcome page).
  std::string_view name;    // Display and importer name (never changes).
  ImportFamily family;
  std::string_view folder;  // Usual data folder under ~/Library/Application Support (macOS).
  std::string_view marker;  // A file in that folder that proves it is this browser's.
  // The person picks one file (a Crescent export), not a data folder: never
  // detected, and `folder`/`marker` are empty.
  bool file = false;
  std::string_view tags;    // What comes across, '|' separated (welcome page).
  std::string_view brings;  // The same as a sentence (import sheet).
  std::string_view left_out;     // What does not come across, or empty.
  std::string_view color;        // Welcome page tile.
  bool primary = false;          // Listed on the welcome page even when not found.
  bool favicons = false;         // Reads each Profile's Favicons database.
  // Opera before version 104 kept its only Profile in the data folder itself
  // rather than in "Default".
  bool profile_in_root = false;
  // A tab store in each Profile that Crescent cannot read (reported, never opened).
  std::string_view opaque_tab_store;
  // The Keychain account holding the key for the Profile files the browser
  // encrypts ("<account> Safe Storage"); see source_safe_storage.h. Empty for
  // browsers that encrypt none of the files Crescent reads.
  std::string_view safe_storage;
  ImportWinFolder windows = {};  // Usual data folder on Windows.
};

namespace internal {
inline constexpr std::string_view kChromiumTags = "Bookmarks|Open tabs|Extensions to review";
inline constexpr std::string_view kChromiumBrings =
    "bookmarks, tabs from the last session, and extensions to review";
inline constexpr std::string_view kGeckoLeftOut =
    "Bookmarks and history stay behind: they are kept in a database Crescent does not open.";
constexpr ImportWinFolder Local(std::string_view folder) { return {ImportWinBase::kLocal, folder}; }
constexpr ImportWinFolder Roaming(std::string_view folder) { return {ImportWinBase::kRoaming, folder}; }
}  // namespace internal

// Order is the picker's order.
inline constexpr ImportSourceInfo kImportSources[] = {
    {.id = "arc", .name = "Arc", .family = ImportFamily::kArc, .folder = "Arc",
     .marker = "StorableSidebar.json", .tags = "Spaces|Pinned & folders|Favorites|Extensions to review",
     .brings = "Spaces with their icons and looks, folders, pinned pages, Favorites and extensions to review",
     .left_out = "Easels are skipped. A pinned split view of two pages stays a split view; a split of three or four pages "
                 "keeps its first two as a split view, and the others become pins beside it.",
     .color = "#ff4f7a", .primary = true, .favicons = true, .safe_storage = "Arc",
     .windows = {ImportWinBase::kLocal, "LocalCache/Local/Arc", "TheBrowserCompany.Arc_"}},
    {.id = "chrome", .name = "Chrome", .family = ImportFamily::kChromium, .folder = "Google/Chrome",
     .marker = "Local State", .tags = internal::kChromiumTags, .brings = internal::kChromiumBrings,
     .color = "#1a73e8", .primary = true, .favicons = true, .safe_storage = "Chrome",
     .windows = internal::Local("Google/Chrome/User Data")},
    {.id = "chrome-beta", .name = "Chrome Beta", .family = ImportFamily::kChromium,
     .folder = "Google/Chrome Beta", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .color = "#1a73e8", .favicons = true, .safe_storage = "Chrome",
     .windows = internal::Local("Google/Chrome Beta/User Data")},
    {.id = "chrome-dev", .name = "Chrome Dev", .family = ImportFamily::kChromium,
     .folder = "Google/Chrome Dev", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .color = "#1a73e8", .favicons = true, .safe_storage = "Chrome",
     .windows = internal::Local("Google/Chrome Dev/User Data")},
    {.id = "chrome-canary", .name = "Chrome Canary", .family = ImportFamily::kChromium,
     .folder = "Google/Chrome Canary", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .color = "#f4b400", .favicons = true, .safe_storage = "Chrome",
     .windows = internal::Local("Google/Chrome SxS/User Data")},
    {.id = "dia", .name = "Dia", .family = ImportFamily::kChromium, .folder = "Dia/User Data",
     .marker = "Local State", .tags = internal::kChromiumTags, .brings = internal::kChromiumBrings,
     .left_out = "Tabs kept only in Dia's own tab store can't be counted or imported.",
     .color = "#2a2a33", .primary = true, .favicons = true, .opaque_tab_store = "tabs.db", .safe_storage = "Dia"},
    {.id = "brave", .name = "Brave", .family = ImportFamily::kChromium,
     .folder = "BraveSoftware/Brave-Browser", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .color = "#fb542b", .favicons = true, .safe_storage = "Brave",
     .windows = internal::Local("BraveSoftware/Brave-Browser/User Data")},
    {.id = "brave-beta", .name = "Brave Beta", .family = ImportFamily::kChromium,
     .folder = "BraveSoftware/Brave-Browser-Beta", .marker = "Local State",
     .tags = internal::kChromiumTags, .brings = internal::kChromiumBrings, .color = "#fb542b",
     .favicons = true, .safe_storage = "Brave",
     .windows = internal::Local("BraveSoftware/Brave-Browser-Beta/User Data")},
    {.id = "brave-nightly", .name = "Brave Nightly", .family = ImportFamily::kChromium,
     .folder = "BraveSoftware/Brave-Browser-Nightly", .marker = "Local State",
     .tags = internal::kChromiumTags, .brings = internal::kChromiumBrings, .color = "#fb542b",
     .favicons = true, .safe_storage = "Brave",
     .windows = internal::Local("BraveSoftware/Brave-Browser-Nightly/User Data")},
    {.id = "edge", .name = "Microsoft Edge", .family = ImportFamily::kChromium,
     .folder = "Microsoft Edge", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .left_out = "Workspaces and Collections stay behind.",
     .color = "#0c59a4", .favicons = true, .safe_storage = "Microsoft Edge",
     .windows = internal::Local("Microsoft/Edge/User Data")},
    {.id = "edge-beta", .name = "Microsoft Edge Beta", .family = ImportFamily::kChromium,
     .folder = "Microsoft Edge Beta", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .left_out = "Workspaces and Collections stay behind.",
     .color = "#0c59a4", .favicons = true, .safe_storage = "Microsoft Edge",
     .windows = internal::Local("Microsoft/Edge Beta/User Data")},
    {.id = "edge-dev", .name = "Microsoft Edge Dev", .family = ImportFamily::kChromium,
     .folder = "Microsoft Edge Dev", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .left_out = "Workspaces and Collections stay behind.",
     .color = "#0c59a4", .favicons = true, .safe_storage = "Microsoft Edge",
     .windows = internal::Local("Microsoft/Edge Dev/User Data")},
    {.id = "edge-canary", .name = "Microsoft Edge Canary", .family = ImportFamily::kChromium,
     .folder = "Microsoft Edge Canary", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .left_out = "Workspaces and Collections stay behind.",
     .color = "#0c59a4", .favicons = true, .safe_storage = "Microsoft Edge",
     .windows = internal::Local("Microsoft/Edge SxS/User Data")},
    {.id = "vivaldi", .name = "Vivaldi", .family = ImportFamily::kChromium, .folder = "Vivaldi",
     .marker = "Local State", .tags = internal::kChromiumTags, .brings = internal::kChromiumBrings,
     .left_out = "Workspaces, tab stacks and web panels stay behind.", .color = "#ef3939",
     .favicons = true, .safe_storage = "Vivaldi",
     .windows = internal::Local("Vivaldi/User Data")},
    {.id = "opera", .name = "Opera", .family = ImportFamily::kChromium,
     .folder = "com.operasoftware.Opera", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .left_out = "Workspaces and the sidebar's messengers stay behind.",
     .color = "#ff1b2d", .favicons = true, .profile_in_root = true, .safe_storage = "Opera",
     .windows = internal::Roaming("Opera Software/Opera Stable")},
    {.id = "opera-gx", .name = "Opera GX", .family = ImportFamily::kChromium,
     .folder = "com.operasoftware.OperaGX", .marker = "Local State", .tags = internal::kChromiumTags,
     .brings = internal::kChromiumBrings, .left_out = "Workspaces and the sidebar's messengers stay behind.",
     .color = "#fa1e4e", .favicons = true, .profile_in_root = true, .safe_storage = "Opera GX",
     .windows = internal::Roaming("Opera Software/Opera GX Stable")},
    {.id = "comet", .name = "Comet", .family = ImportFamily::kChromium, .folder = "Comet",
     .marker = "Local State", .tags = internal::kChromiumTags, .brings = internal::kChromiumBrings,
     .color = "#20808d", .favicons = true, .safe_storage = "Comet"},
    // Also the choice for any other Chromium-based browser: pick its folder.
    {.id = "chromium", .name = "Chromium", .family = ImportFamily::kChromium, .folder = "Chromium",
     .marker = "Local State", .tags = internal::kChromiumTags, .brings = internal::kChromiumBrings,
     .color = "#4f86ec", .favicons = true, .safe_storage = "Chromium",
     .windows = internal::Local("Chromium/User Data")},
    {.id = "zen", .name = "Zen", .family = ImportFamily::kGecko, .folder = "zen",
     .marker = "profiles.ini", .tags = "Workspaces|Pinned tabs|Open tabs",
     .brings = "workspaces, pinned tabs and open tabs", .left_out = internal::kGeckoLeftOut,
     .color = "#3a3a48", .primary = true,
     .windows = internal::Roaming("zen")},
    {.id = "firefox", .name = "Firefox", .family = ImportFamily::kGecko, .folder = "Firefox",
     .marker = "profiles.ini", .tags = "Open tabs", .brings = "open tabs",
     .left_out = internal::kGeckoLeftOut, .color = "#ff7a1a", .primary = true,
     .windows = internal::Roaming("Mozilla/Firefox")},
    // Crescent's own export file, for moving a Profile to another Mac or
    // restoring it (crescent/crescent_export.h).
    {.id = "crescent", .name = "Crescent", .family = ImportFamily::kCrescent,
     .file = true, .tags = "Spaces & looks|Pinned & folders|Favorites|Open tabs|Settings",
     .brings = "Spaces with their icons, colours and looks, folders, pinned pages and Favorites, "
               "open tabs, the theme and Crescent's settings",
     .left_out = "Cookies, passwords, history, site data and extensions aren't in an export.",
     .color = "#7c5cff"},
};

// Browsers that can't be imported at all, said plainly rather than left out.
inline constexpr std::string_view kUnsupportedImportSources =
    "Safari and other browsers that aren't based on Chromium or Firefox can't be imported yet.";

inline const ImportSourceInfo* FindImportSource(std::string_view name) {
  for (const auto& source : kImportSources)
    if (source.name == name) return &source;
  return nullptr;
}

inline const ImportSourceInfo* FindImportSourceById(std::string_view id) {
  for (const auto& source : kImportSources)
    if (source.id == id) return &source;
  return nullptr;
}

// Calls `f` with each '|' separated tag.
template <typename F>
void ForEachImportTag(const ImportSourceInfo& source, F f) {
  std::string_view tags = source.tags;
  while (!tags.empty()) {
    const auto end = tags.find('|');
    f(tags.substr(0, end));
    if (end == std::string_view::npos) break;
    tags.remove_prefix(end + 1);
  }
}

}  // namespace crescent
