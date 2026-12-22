// Copyright 2026 Crescent Authors. MIT License.
// SuperBoost folders (v0.2 step 6, PR 4): the portable half. A boost is a folder `superboosts/<id>/` in the config folder with an optional boost.toml,
// style.css, zap.css and script.js. This reads and checks boost.toml, says which pages a boost is for, finds what a stylesheet would load, and makes the key
// that the Scripts switch is kept with. The browser reads them in chromium/crescent/superboost_read.cc. Design: docs/plans/v0.2/themes-boosts-mods.md, A3.
//
//   # superboosts/mail.google.com/boost.toml
//   v = 1
//   name = "Compact Gmail"
//   enabled = true
//   sites = ["mail.google.com"]     # "*.google.com" covers google.com and its subdomains; https only unless http = true
//   paths = ["/mail/*"]             # default: every page
//   exclude = ["/mail/u/*/popout*"]
//   frames = "top"                  # or "all"
//   run_at = "idle"                 # script.js: "start", "end" or "idle"
//   world = "isolated"              # or "main"
//   permissions = ["tabs.open"]
//   [command.snooze-monday]
//   title = "Snooze to Monday"
//   key = "Mod+Shift+M"
//   [vars]
//   density = "compact"
//
// A file that does not parse, is larger than kMaxBoostFileBytes or says it is for a later version gives `ok == false` and a boost that applies to no page (the
// caller keeps the last good one). A mistake never makes a boost run in more places than its file says:
//   - a key at the top that is not one of the above: the boost applies to no page, and so does `sites`, `paths`, `exclude` or `enabled` written under a [table];
//   - `sites` or `paths` written and empty, or with nothing in it that can be used: the boost applies to no page (only a key left out takes its default);
//   - `exclude` that cannot be used whole (not a list, a bad item, too many): the boost applies to no page;
//   - `enabled` that is not true or false: the boost is off.
// Anything else wrong is a warning, and that key, or that item of a list, is ignored.
// A boost that is off or applies to no page has no match patterns. Chromium takes a script or stylesheet registered with no match pattern to be for every page:
// never register one for such a boost.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/keybindings_map.h"  // KeyChord, ParseKeyChord, Os

namespace crescent::config {

// ---- Names and limits ----

inline constexpr char kSuperBoostsFolderName[] = "superboosts";
inline constexpr char kBoostFileName[] = "boost.toml";
inline constexpr char kBoostStyleFileName[] = "style.css";
inline constexpr char kBoostZapFileName[] = "zap.css";
inline constexpr char kBoostScriptFileName[] = "script.js";

// The plan's limits.
inline constexpr size_t kMaxSuperBoosts = 200;               // boosts read, the first by name
inline constexpr size_t kMaxSuperBoostFolderEntries = 1024;  // entries of superboosts/ that the caller looks at
inline constexpr size_t kMaxBoostIdBytes = 64;
inline constexpr size_t kMaxBoostFileBytes = 64u * 1024;
inline constexpr size_t kMaxBoostCssBytes = 256u * 1024;  // style.css and zap.css each
inline constexpr size_t kMaxBoostScriptBytes = 512u * 1024;

// Limits the plan does not give. They bound what one boost can make the browser register.
inline constexpr size_t kMaxBoostSites = 50;
inline constexpr size_t kMaxBoostPaths = 50;  // `paths` and `exclude` each
inline constexpr size_t kMaxBoostPathBytes = 1024;
inline constexpr size_t kMaxBoostAddressBytes = 32768;  // of the path or of the query of a page that BoostPageInScope looks through
inline constexpr size_t kMaxBoostNameBytes = 200;
inline constexpr size_t kMaxBoostCommands = 20;
inline constexpr size_t kMaxBoostVars = 50;
inline constexpr size_t kMaxBoostVarNameBytes = 48;
inline constexpr size_t kMaxBoostVarValueBytes = 1024;
inline constexpr size_t kMaxBoostWarnings = 20;
inline constexpr size_t kMaxSkippedBoostFolders = 16;  // folders skipped for their names that are listed one by one
inline constexpr size_t kMaxBoostCssLoads = 20;        // loads of one stylesheet that are listed, and hosts that are named

// ---- Folders ----

// 1 to 64 of a-z, 0-9, "." and "-", starting with a letter or a digit.
bool IsBoostId(std::string_view id);

struct BoostFolderSkip {
  std::string name;    // as shown (ShownText); empty for a line about several folders or about superboosts/ itself
  std::string reason;
  bool operator==(const BoostFolderSkip&) const = default;
};

struct BoostFolders {
  std::vector<std::string> read;  // boost ids, in byte order
  std::vector<BoostFolderSkip> skipped;
};

// Which of the folders in superboosts/ are read. `names` are the folder names, in any order; hidden ones (a leading dot) are passed over in silence. A name that
// is not a boost id is skipped with its reason (the first kMaxSkippedBoostFolders, then one line for the rest); of the others the first kMaxSuperBoosts in byte
// order are read. `cut_short`: superboosts/ has more than kMaxSuperBoostFolderEntries entries and not all were looked at.
BoostFolders SelectBoostFolders(std::vector<std::string> names, bool cut_short = false);

// ---- boost.toml ----

// Whether `host` is a public suffix, under which anyone can register a name ("co.uk", "github.io"): "*." before one is refused. `host` is lowercase ASCII with
// at least one dot, and no IP address. The browser answers with Chromium's registry, private registries included (true also for a host it cannot read):
//   net::registry_controlled_domains::GetDomainAndRegistry(host, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES).empty()
// Without Chromium there is no full list, and a short one would accept what the browser refuses. A caller that has none passes a null function, and then no site
// with "*." is accepted: its warning says that the browser checks it.
using BoostSuffixCheck = bool (*)(std::string_view host);

struct BoostSite {
  std::string host;  // lowercase ASCII, without "*." and without a trailing dot
  bool subdomains = false;
  bool operator==(const BoostSite&) const = default;
};

enum class BoostRunAt { kStart, kEnd, kIdle };
enum class BoostWorld { kIsolated, kMain };

// The chrome.crescent permissions a boost's script may ask for, in byte order. History, widgets and pages are for mods only.
inline constexpr std::string_view kBoostPermissions[] = {"folders.read", "pins.read",     "pins.write", "spaces.read",
                                                         "spaces.switch", "tabs.open", "tabs.read"};

struct BoostCommand {
  std::string name;  // IsEntryId: no dot
  std::string title;
  std::optional<KeyChord> key;  // the default key on the system the file was read for; keybindings.toml wins over it
  bool operator==(const BoostCommand&) const = default;
};

enum class BoostVarKind { kText, kNumber, kBool };

struct BoostVar {
  std::string name;   // [A-Za-z][A-Za-z0-9_-]{0,47}
  std::string value;  // as CSS has it; a number or true or false as text
  BoostVarKind kind = BoostVarKind::kText;
  bool operator==(const BoostVar&) const = default;
};

// ---- What a stylesheet loads ----

enum class CssLoadKind {
  kUrl,       // url(...)
  kImport,    // @import
  kImageSet,  // a text in image-set(), -webkit-image-set() or src()
  kVariable,  // var(), env(), attr(), inherit() or an @function where an image or another resource is taken, so the address cannot be known
  kProperty,  // a custom property that holds a web address as text, which another rule's image-set() can load
};

struct CssLoad {
  CssLoadKind kind = CssLoadKind::kUrl;
  std::string address;  // as the stylesheet writes it, escapes read; cut at kMaxBoostPathBytes. Empty for kVariable
  std::string host;     // the host it names, lowercase; "<scheme>:" for another kind of address; empty: the page's own site; "?": not known (kVariable)
  size_t line = 0;      // 1-based
  // The declaration it is in: the property's name in lowercase, without "-webkit-" or "-moz-" (a "--" name as written). Empty: in none, as for @import.
  std::string property;
  bool operator==(const CssLoad&) const = default;
};

struct BoostCssCheck {
  std::string problem;  // not empty: the file is not to be used (too large, or not UTF-8), and nothing else is filled
  std::vector<CssLoad> loads;  // the first kMaxBoostCssLoads
  size_t more_loads = 0;
  std::vector<std::string> hosts;  // each load's `host` once, in the order met, at most kMaxBoostCssLoads
  // Using this stylesheet would fetch something: a remote url() or @import, or any address that is not in the stylesheet itself (a relative one too, which the
  // page's own site answers). Such CSS is code, not data.
  bool loads_from_network() const { return !loads.empty(); }
};

// Reads the CSS as a browser's tokenizer does (comments, strings, escapes, any capitals) and lists what it would fetch: every url() and @import, the texts of
// image-set() and src(), an @import of a data: address (a stylesheet that can import more), and every var(), env() or attr() in a property that takes an image
// or another resource, because the page decides what they hold. An empty address is listed too: it is the page's own. Not listed: data:, blob: and about:
// addresses elsewhere, @namespace's address, and url(#id) as the whole direct value of filter, clip-path, marker, marker-start, marker-mid, marker-end, fill
// or stroke, which name an element of the page. It errs toward listing: a url() in a rule the browser would drop is listed.
BoostCssCheck CheckBoostCss(std::string_view css);

// "loads from fonts.example and the page's own site"; empty when the check loads nothing.
std::string BoostLoadsText(const BoostCssCheck& check);

// Empty when script.js may be used; else why not (too large, or not UTF-8).
std::string BoostScriptProblem(std::string_view script);

// ---- One boost ----

struct BoostFile {
  bool ok = false;    // false: not loaded; `error` says why
  std::string error;
  std::string id;     // the folder's name
  std::string name;   // `name`, else the id
  bool enabled = true;
  bool http = false;             // `http`: http pages too
  std::vector<BoostSite> sites;  // empty: applies to no page
  std::vector<std::string> paths;    // the globs to register, as written; empty: every path
  std::vector<std::string> exclude;  // likewise; empty: nothing
  bool all_frames = false;           // `frames = "all"`
  BoostRunAt run_at = BoostRunAt::kIdle;
  BoostWorld world = BoostWorld::kIsolated;
  std::vector<std::string> permissions;  // of kBoostPermissions, in the file's order, no repeats
  std::vector<BoostCommand> commands;    // in the file's order
  std::vector<BoostVar> vars;            // in the file's order
  std::vector<CssLoad> var_loads;        // what BoostVarsCss would fetch; not empty makes the boost code, as a stylesheet that loads something does
  std::vector<std::string> warnings;     // at most kMaxBoostWarnings
  size_t more_warnings = 0;
  bool operator==(const BoostFile&) const = default;
};

// Reads one boost. `id` is the folder's name (one SelectBoostFolders chose), `text` its boost.toml, none when it has none: then the folder's name is the site
// and everything else is the default. So is the site when the file leaves `sites` out. `os` is the system the commands' keys are for, and `is_public_suffix`
// (or null) is asked about each "*." host.
BoostFile ReadBoostFile(std::string_view id, std::optional<std::string_view> text, Os os, BoostSuffixCheck is_public_suffix);

// The stylesheet that gives [vars] to the page's CSS: ":root {" with one "--boost-<name>: <value>;" line for each, or empty when there are none. A value is
// checked to stand on its own, so none can end the rule or start another.
std::string BoostVarsCss(const BoostFile& file);

// ---- Which pages ----

// The match patterns to register in Chromium, for the host only: "https://<host>/*" (and "http://" with `http`) for each site, "*." before a host that covers
// subdomains. The path is always "/*", because Chromium is not asked about the path or the query. Empty: the boost is off, not loaded or applies to no page,
// and nothing may be registered for it. Do not use include_globs, or exclude patterns for `paths` and `exclude` (BoostRefusedMatchPatterns below is the one use): for a user script Chromium takes a page that matches a glob OR a
// pattern, and it compares a path unescaped, falls back to the raw text and lets "*" run from the path into the query.
std::vector<std::string> BoostMatchPatterns(const BoostFile& file);

// **The browser must call this at injection, before it applies anything** (a stylesheet, a zap, a script or a command), and check `enabled`, which this does
// not look at. Give it the page's host() and GURL's canonical path() and query() (the query without its "?"). It decides `paths` and `exclude`, and refuses the
// Chrome Web Store, whatever the sites say. False for a boost that did not load or has no site. It does not check the scheme or the site: Chromium's host
// patterns did, or BoostMatchesPage, which calls this, does.
// A glob is split at its first "?" into a path part and a query part. The path part is matched to the path, the query part to the query, and "*" does not cross
// from one to the other. A glob without "?" takes any query; one that ends "?" takes only an empty query. A path part that ends "/*" also takes the path without
// it, matched as a glob too ("/a*/*" takes "/abc"). The address is read in units, one character or one whole "%XX": the escape of an unreserved character
// (A-Z a-z 0-9 - . _ ~) is the character, in any case, and any other escape is a unit that no glob character matches, so "/A*22" does not take "/A%22" and
// "/pay.html" takes "/pay%2Ehtml". A character of a glob matches only the same single character, and "*" any run of units. An address of more than
// kMaxBoostAddressBytes in either part is in no scope.
bool BoostPageInScope(const BoostFile& file, std::string_view host, std::string_view path, std::string_view query);

// Whether a boost is refused this page whatever its sites say: the Chrome Web Store (chromewebstore.google.com, and the first part of the path "/webstore" on
// chrome.google.com, however it is written). The browser asks it before it puts anything on a page, so a page that BoostPageInScope refuses is refused on every path.
// `host` is the address's host(), `path` GURL's canonical path().
bool BoostPageRefused(std::string_view host, std::string_view path);

// The match patterns (Chromium's) of what BoostPageRefused refuses, for the exclude patterns of a script that is registered. They may refuse more than it does
// (a path they do not read in units), never less for a host they name.
std::vector<std::string> BoostRefusedMatchPatterns();

// Whether any site of the boost may be a host that BoostPageRefused refuses on some path ("*.google.com" is: chromewebstore.google.com is under it). A boost like that
// is not registered with Chromium: its pages are looked at one by one (BoostPageInScope), where the refusal is complete.
bool BoostSitesMayBeRefused(const BoostFile& file);

// Whether the boost is for this page: its scheme, its sites, and BoostPageInScope (which refuses the Chrome Web Store). `enabled` is not looked at: this is
// also what shows the switch of a boost that is off. `scheme` is "https" or "http", `host` the address's host, `path_and_query` what follows it without the
// fragment (GURL's scheme(), host() and PathForRequest(), which is path() "?" query()): it is split at its first "?". Never for another scheme.
bool BoostMatchesPage(const BoostFile& file, std::string_view scheme, std::string_view host, std::string_view path_and_query);

// ---- Commands ----

// "boost.<boost id>.<name>", the command's id in the command bar and in keybindings.toml.
std::string BoostCommandId(std::string_view boost_id, std::string_view name);
struct BoostCommandRef {
  std::string boost_id;
  std::string name;
  bool operator==(const BoostCommandRef&) const = default;
};
// The reverse; none for anything that is not such an id. The name has no dot, so the boost's id is everything between "boost." and the last dot.
std::optional<BoostCommandRef> ParseBoostCommandId(std::string_view command_id);

// ---- The Scripts switch ----

// What the switch is kept with: a version number and a SHA-256 for each of `sites` (with the schemes), `paths`, `exclude`, `frames`, `world` and
// `permissions`. The order a list is written in does not change it. It is stored in the Profile, so its form must not change between releases.
std::string BoostScriptsKey(const BoostFile& file);
// Empty while `stored` (a BoostScriptsKey) still fits the boost. Else why Scripts is off again: "Scripts is off again: boost.toml changed sites and permissions".
std::string BoostScriptsOffReason(std::string_view stored, const BoostFile& file);

}  // namespace crescent::config
