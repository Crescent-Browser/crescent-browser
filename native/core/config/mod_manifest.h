// Copyright 2026 Crescent Authors. MIT License.
// Mods (v0.2 step 7, PR 12): the portable half. A mod is a folder `mods/<id>/` in the config folder that holds an ordinary MV3 extension and one extra key in its
// manifest.json, `crescent`. This reads and checks that manifest, says which of a mod's files it names, turns it into the code item whose hash a person's approval
// names (code_item.h), and holds the rules a loader needs before it stages and loads a mod. The browser does not read the folders yet (PR 13 and later); the
// command-line tool's `mods validate`, `mods list` and `mods new` use exactly these functions, so the tool and the browser cannot disagree.
// Design: docs/plans/v0.2/themes-boosts-mods.md, B1 (the manifest), B2 (the permissions) and B3 (the slots).
//
//   {
//     "manifest_version": 3, "name": "Pomodoro", "version": "0.1.0", "description": "A timer in a side panel.",
//     "permissions": ["crescent", "sidePanel", "storage", "alarms"],
//     "side_panel": { "default_path": "panel.html" },
//     "background": { "service_worker": "worker.js" },
//     "crescent": {
//       "v": 1,
//       "id": "alex.pomodoro",
//       "kinds": ["panel", "sidebar_widget"],
//       "entries": {
//         "panel": { "title": "Pomodoro", "icon": "icons/timer.svg" },
//         "sidebar_widget": [{ "id": "timer", "title": "Pomodoro", "on_click": "panel" }],
//         "start_page": { "path": "start.html" },
//         "page": [{ "id": "stats", "path": "stats.html", "title": "Focus stats" }]
//       },
//       "permissions": ["spaces.read", "spaces.switch", "widgets"],
//       "optional_permissions": ["history.visited"],
//       "history_hosts": ["youtube.com"]
//     }
//   }
//
// The rules (each refusal has a code, which the command-line tool prints, and a key, which the message names):
//   MANIFEST     manifest.json is there, is JSON (no comment, no repeated key, nothing after the closing brace), at most 256 KiB, and says manifest_version 3.
//                name (1 to 200 bytes of plain text), version (Chromium's 1 to 4 numbers), description (at most 400 bytes) and every key this file reads have the
//                type given here. `crescent` is there.
//   ID           crescent.v is 1 (a later number is "needs a newer Crescent": nothing more is read), crescent.id is <user>.<name> (code_item.h), is the folder's
//                name and does not start with "crescent." (those are the mods that ship with Crescent).
//   ENTRY        kinds are panel, sidebar_widget, start_page and page, once each, and each has its entry and no entry is without its kind. A panel has its
//                title, side_panel.default_path and the sidePanel permission. A widget has an id and a title and at most 8 are allowed; a page has an id, a path and a
//                title and at most 16 are allowed. Every file the manifest names (the service worker, the side panel's page, a popup, an options page, the files of a
//                content script, a panel's icon, a start page and a page) is one of the mod's files.
//   PERMISSION   "crescent" is in permissions. Every crescent permission is in mod_permissions.h, none that may only be asked for later is in
//                crescent.permissions, none is in both lists. No host pattern is written in permissions (host_permissions has them).
//   REFUSED_KEY  chrome_url_overrides, externally_connectable, update_url, key, oauth2, sandbox, the permissions nativeMessaging and debugger, and a
//                content_security_policy that lets a page run remote script or eval.
//   FILES        code_item.h's rules for a mod's files: no link, no node_modules, no compiled program, no path Windows or a case-folding disk cannot keep, at most
//                2,000 files and 20 MiB, and the patterns of host_permissions and content_scripts that Chromium reads.
//   HISTORY      history_hosts are host names, never "*". A mod that asks about history, or names hosts for it, has no host permissions (optional ones too), no
//                content scripts, no tabs.open or pins.write, and no webRequest or declarativeNetRequest permission.
// Anything else is a warning: the mod loads, and the warning says what was ignored.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock, no thread. The caller lists the folder's files and passes what it found; this never
// reads a file.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/code_item.h"
#include "native/core/config/mod_permissions.h"

namespace crescent::config {

// ---- Names and limits ----

inline constexpr char kModsFolderName[] = "mods";
inline constexpr char kModManifestFileName[] = "manifest.json";
inline constexpr int kModFormatVersion = 1;  // crescent.v

inline constexpr size_t kMaxMods = 64;                // read, the first by name
inline constexpr size_t kMaxModFolderEntries = 1024;  // entries of mods/ that the caller looks at
inline constexpr size_t kMaxModEntriesVisited = 5000;  // entries a caller looks at in one mod's folder, folders and hidden ones included: it stops there
inline constexpr size_t kMaxModManifestBytes = 256u * 1024;
inline constexpr size_t kMaxModNameBytes = 200;
inline constexpr size_t kMaxModDescriptionBytes = 400;
inline constexpr size_t kMaxModTitleBytes = 100;  // a panel's, a widget's, a start page's or a page's
inline constexpr size_t kMaxModWidgets = 8;
inline constexpr size_t kMaxModPages = 16;
inline constexpr size_t kMaxModHistoryHosts = 20;
inline constexpr size_t kMaxModOpenAddressBytes = 2048;  // a widget's {"open": ...}
inline constexpr size_t kMaxModCspBytes = 4096;
inline constexpr size_t kMaxSkippedModFolders = 16;  // folders skipped for their names that are listed one by one

// The content_security_policy.extension_pages the loader writes into the staged copy of a mod that asks about history (B2): the pages of such a mod cannot
// reach the network. It narrows that channel; it does not close it.
inline constexpr char kModHistoryCsp[] = "default-src 'self'; connect-src 'none'; img-src 'self' data:; frame-src 'none'; form-action 'none'";

// ---- Folders ----

// <user>.<name>, each 1 to 32 of a-z, 0-9 and "-", starting with a letter or digit. A reserved id ("crescent.") has this shape too; see IsReservedModId.
bool IsModId(std::string_view id);
// The mods that ship with Crescent have ids that start with "crescent.". A mod of the person's, or one that came from elsewhere, may not.
bool IsReservedModId(std::string_view id);

struct ModFolderSkip {
  std::string name;  // as shown (ShownText); empty for a line about several folders or about mods/ itself
  std::string reason;
  bool operator==(const ModFolderSkip&) const = default;
};

struct ModFolders {
  std::vector<std::string> read;  // mod ids, in byte order
  std::vector<ModFolderSkip> skipped;
};

// Which of the folders in mods/ are read. `names` are the entries, in any order; hidden ones (a leading dot) are passed over in silence. A name that is not a mod's
// id, and one that is reserved, is skipped with its reason (the first kMaxSkippedModFolders, then one line for the rest); of the others the first kMaxMods in byte
// order are read. `cut_short`: mods/ has more than kMaxModFolderEntries entries and not all were looked at.
ModFolders SelectModFolders(std::vector<std::string> names, bool cut_short = false);

// ---- The kinds of slot ----

enum class ModKind { kPanel, kSidebarWidget, kStartPage, kPage };  // the order of the enum is the order kinds are listed in
std::string_view ModKindName(ModKind kind);  // "panel", "sidebar_widget", "start_page", "page"
std::optional<ModKind> ModKindFromName(std::string_view name);

// ---- Problems ----

enum class ModProblemCode { kManifest, kId, kEntry, kPermission, kRefusedKey, kFiles, kHistory };
std::string_view ModProblemCodeName(ModProblemCode code);  // "MANIFEST", "ID", "ENTRY", "PERMISSION", "REFUSED_KEY", "FILES", "HISTORY"

struct ModProblem {
  ModProblemCode code = ModProblemCode::kManifest;
  bool warning = false;  // the mod loads; the line says what was ignored
  std::string key;       // the key or file it is about, as written ("crescent.entries.panel.title", "permissions[2]"); empty when it is about none
  std::string message;   // a sentence without a full stop, which names the key
  bool operator==(const ModProblem&) const = default;
};

// ---- What a manifest says ----

struct ModPanelEntry {
  std::string title;
  std::string icon;  // a file of the mod, or empty
  bool operator==(const ModPanelEntry&) const = default;
};

// What a click on a widget does: "event" sends widgets.onClicked, "panel" opens the mod's panel, {"open": address} opens a page.
enum class ModWidgetClick { kEvent, kPanel, kOpen };

struct ModWidgetEntry {
  std::string id;  // 1 to 32 of a-z, 0-9 and "-", starting with a letter or digit
  std::string title;
  ModWidgetClick click = ModWidgetClick::kEvent;
  std::string open;  // an http or https address, for kOpen
  bool operator==(const ModWidgetEntry&) const = default;
};

struct ModStartPageEntry {
  std::string path;
  std::string title;  // optional, else empty
  bool operator==(const ModStartPageEntry&) const = default;
};

struct ModPageEntry {
  std::string id;
  std::string path;
  std::string title;
  bool operator==(const ModPageEntry&) const = default;
};

// A file the manifest names: the key it is written under and its path as the folder holds it (a leading "/" taken off).
struct ModFileRef {
  std::string key;
  std::string path;
  bool operator==(const ModFileRef&) const = default;
};

struct ModManifest {
  std::string name, version, description;
  std::string id;
  int v = kModFormatVersion;
  std::vector<ModKind> kinds;  // once each, in the order of the enum
  std::optional<ModPanelEntry> panel;
  std::vector<ModWidgetEntry> widgets;
  std::optional<ModStartPageEntry> start_page;
  std::vector<ModPageEntry> pages;
  // Chromium's own lists, in the order written, without repeats: manifest.json's permissions (with "crescent"), optional_permissions, host_permissions and
  // optional_host_permissions.
  std::vector<std::string> permissions, optional_permissions, host_permissions, optional_host_permissions;
  // The crescent key's lists.
  std::vector<std::string> crescent_permissions, crescent_optional_permissions, history_hosts;
  std::vector<ContentScript> content_scripts;
  std::string side_panel_path;  // side_panel.default_path, or empty
  std::vector<ModFileRef> file_refs;  // every file the manifest names, in the order met; ReadModFolder checks that each is one of the mod's files
};

struct ModParse {
  bool ok = false;           // no error (warnings may be listed); `manifest` is filled for every parse that got as far as reading the keys
  bool needs_newer = false;  // crescent.v is a later number than this Crescent reads: the mod is listed as "needs a newer Crescent", and nothing else was read
  std::optional<ModManifest> manifest;
  std::vector<ModProblem> problems;  // at most kMaxCodeProblems
  size_t more_problems = 0;
  // Every problem found, however many were kept: whether the mod is valid never depends on what the list could hold.
  size_t error_count = 0, warning_count = 0;
  bool HasErrors() const { return error_count > 0; }
};

// Reads manifest.json's text. `folder_name` is the mod's folder, which crescent.id must be. It does not know the folder's files: file_refs is for the caller (or
// ReadModFolder) to check.
ModParse ParseModManifest(std::string_view text, std::string_view folder_name);

// Reads the manifest of a STAGED copy (StagedManifestText), which is what Chromium loads and what the browser's manifest handler sees: the same rules as
// ParseModManifest, over the manifest without the two keys staging writes, which are held to exactly what staging writes (`key` is ModExtensionKey(folder_name),
// `externally_connectable` is {"ids": [], "matches": []}); `incognito` is "not_allowed" as ever. A staged manifest that says anything else there is an error
// (a copy someone changed), so a folder that is not a staged mod never reads as one. `folder_name` is the mod's id: the folder above the content hash.
ModParse ParseStagedModManifest(std::string_view text, std::string_view folder_name);

// ---- Building the code item ----

// The permission set a person approves, from the manifest: manifest.json's permissions (with "crescent", as written), host_permissions, content_scripts (in the
// words of Crescent: start, end, idle, isolated, main), the optional lists, and the crescent key's lists. History hosts stay in `history_hosts`.
CodePermissions ModCodePermissions(const ModManifest& manifest);

// The item of a mod: its files (every one, none of them ever run: `exec` is false whatever the caller says, because the staged copy is never executable) and
// ModCodePermissions. The files have to pass code_item.h's rules; the problems are BuildCodeItem's.
CodeItemResult BuildModCodeItem(const ModManifest& manifest, std::vector<CodeFileInput> files);

// ---- A whole folder ----

struct ModFolderInput {
  std::string folder_name;           // the mod's folder: the id it must have
  std::vector<CodeFileInput> files;  // every file under the folder, as the caller found it, hidden ones too; manifest.json has its `bytes`
};

struct ModReading {
  bool ok = false;           // no error; `manifest`, `item` and `hash` are there
  bool needs_newer = false;  // see ModParse
  std::optional<ModManifest> manifest;
  std::optional<CodeItem> item;
  std::string hash;  // the item's content hash
  std::vector<ModProblem> problems;  // errors and warnings, in the order found; at most kMaxCodeProblems
  size_t more_problems = 0;
  // Every problem found, kept or not. `ok` and HasErrors come from these, not from the list, which warnings can fill before an error is found.
  size_t error_count = 0, warning_count = 0;
  size_t hidden_files = 0;  // files with a name that starts with a dot, passed over: they are not part of the mod
  bool HasErrors() const { return error_count > 0; }
};

// Every check of the rules above on one folder, and the item and its hash when none of them is an error. A hidden file is left out first (IsHiddenCodePath), as
// the loader leaves it out. Without manifest.json, or with one that has no `bytes`, nothing else is looked at.
ModReading ReadModFolder(const ModFolderInput& input);

// ---- What a loader needs of the staged copy ----

// What PR 13 adds to the manifest of the staged copy: `key` (so the extension's id is the same on every computer and does not change when files do) and, for a mod
// that asks about history, the content security policy of its pages.
struct ModStageAdditions {
  std::string key;
  std::string extension_pages_csp;  // empty: the manifest's own stays
  // Always "not_allowed": a mod does not run in a private window, whatever its manifest says (it may not say anything: `incognito` is allowed only as "not_allowed").
  std::string incognito;
};
ModStageAdditions StageAdditionsFor(const ModManifest& manifest);
// The text of the staged copy's manifest.json: the mod's manifest (strict JSON, as ReadModFolder read it) with what StageAdditionsFor says written over it, and, always,
//   "incognito": "not_allowed"
//   "externally_connectable": {"ids": [], "matches": []}
// that is, no other extension and no web page may talk to the mod. The manifest itself may have neither key with another value (externally_connectable is refused, incognito
// is only "not_allowed"), so staging is their only source, and whatever the text says, it is these that are written. Canonical JSON (keys sorted, no spaces). Not
// verified against the pinned Chromium (PR 13's first test): that an empty "ids" and "matches" is accepted as "nobody". Nothing when the text is not an object or is not
// canonical JSON (a number that is not an integer): the loader then stages nothing.
std::optional<std::string> StagedManifestText(std::string_view manifest_text, const ModManifest& manifest);
// The value of the manifest's "key" for a mod: the base64 of a SHA-256 of the id, so it depends on nothing else. (Not verified: that Chromium takes it for an
// unpacked extension's key. It is PR 13's first test; if it refuses, only this function changes.)
std::string ModExtensionKey(std::string_view id);

// ---- A new mod ----

struct ModSkeletonFile {
  std::string path;
  std::string text;
  bool operator==(const ModSkeletonFile&) const = default;
};

// The files of a small working mod that fills the slot of `kind` (a panel, a widget line, a start page or a page), for `crescent mods new`: manifest.json, the
// page or the worker it names, and crescent-theme.js, which gives a page Crescent's theme variables. Every one passes ReadModFolder without a warning. Empty for
// an id that IsModId or IsReservedModId refuses.
std::vector<ModSkeletonFile> ModSkeleton(std::string_view id, ModKind kind);
// A name for a mod from its id's second part: "alex.pomodoro-timer" gives "Pomodoro timer".
std::string ModNameFromId(std::string_view id);

// Whether a mod asks about history: it holds a history permission, required or optional, or names history_hosts.
bool ModAsksAboutHistory(const ModManifest& manifest);

// A host name that history_hosts may hold: lower-case ASCII labels of 1 to 63 of a-z, 0-9 and "-" (not at either end), at least two, 253 bytes at most, and not an
// address of the internet. No port, path, wildcard or scheme. Empty when it may, else why not.
std::string CheckModHistoryHost(std::string_view host);

// Why a content_security_policy.extension_pages value lets a page run remote script or eval, or empty. Only 'self', 'none' and 'wasm-unsafe-eval' may be a source
// of default-src, script-src, script-src-elem, script-src-attr, worker-src and object-src.
std::string CheckModCsp(std::string_view csp);

}  // namespace crescent::config
