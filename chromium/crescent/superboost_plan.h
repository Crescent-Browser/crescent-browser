// Copyright 2026 Crescent Authors. MIT License.
// SuperBoost CSS in the browser (v0.2 step 6, PR 5; docs/plans/v0.2/themes-boosts-mods.md, A3): what the boosts in superboosts/ are, as the browser holds them, and
// what is to be given to Chromium and to each page. Pure: no Chromium type, no file, no clock. The reader (superboost_read.h) makes entries from files, the service
// (superboost_service.h) gives them to the extension system and to the tabs, and the smoke (superboost_smoke.cc) holds the rules here.
//
// How a boost's CSS reaches a page. Chromium is given the host only (config::BoostMatchPatterns); the core decides `paths` and `exclude` (BoostPageInScope), so:
//   * a boost with no `paths` and no `exclude`, whose sites cannot be the Chrome Web Store, is REGISTERED: one content script of the SuperBoost extension, its CSS
//     inline, at document start. It is on the page before the first paint and no page can remove it or block it. Every page of its hosts is a page it is for. The
//     script also carries exclude patterns for the Web Store (config::BoostRefusedMatchPatterns), which is a second wall: a component extension is not held back by
//     Chromium's own restricted-URL check.
//   * a boost with `paths` or `exclude` is applied PER TAB, after the page has committed, by the browser (a short flash is possible), and taken off again when the tab
//     leaves its scope. Chromium's patterns cannot say its paths. A boost whose sites may be the Web Store ("*.google.com") is of this kind too: the core's
//     check (config::BoostPageInScope) refuses the Web Store on every address, which no pattern can.
//   * `frames = "all"` is honoured by both kinds: a registered script runs in every frame of the pages it is for, and the browser looks at each frame of an open page
//     by that frame's own address.
// Both kinds carry a key (the address given to the CSS), so the browser can take a boost's CSS off an open page, or put a changed one on it, with no reload.
// The theme variables are never registered: they are put into a tab, with the key kSuperBoostThemeKey, only where a boost that applies is for the page.
#ifndef CRESCENT_SUPERBOOST_PLAN_H_
#define CRESCENT_SUPERBOOST_PLAN_H_

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <native/core/config/boost_files.h>
#include <native/core/config/boost_write.h>
#include <native/core/config/zap_css.h>

namespace crescent {

// The component extension's id: a function of the `key` in superboost/extension/manifest.json (tests/superboost_wiring.test.mjs holds the two together).
inline constexpr char kSuperBoostExtensionId[] = "pghoofgodmipoaapiibacekpmjmcicgg";
// Its folder in the browser's resources.
inline constexpr char kSuperBoostResourcesFolder[] = "crescent_superboost";
// The key of the stylesheet that gives a tab the theme variables (user origin).
inline constexpr char kSuperBoostThemeKey[] = "crescent-theme";
// What a registered script's id begins with, after Chromium's own prefix for scripts of this kind. The CSS script of a boost is this and the boost's id.
inline constexpr char kSuperBoostCssScriptIdBase[] = "crescent-superboost.";
// The same for a boost's script.js (PR 10). Not registered by this PR.
inline constexpr char kSuperBoostUserScriptIdBase[] = "crescent-superboost-js.";
// The address every inline stylesheet is given, then "<boost id>/<part>-<hash>.css".
inline constexpr char kSuperBoostCssUrlBase[] = "chrome-extension://pghoofgodmipoaapiibacekpmjmcicgg/crescent-superboost/";

enum class SuperBoostState {
  kOn,         // applies to the pages it is for
  kOff,        // `enabled = false`
  kNoPage,     // loaded, and for no page (no usable site, or no CSS)
  kKept,       // its files stopped reading cleanly: the last version that did is in use
  kNotLoaded,  // its files never read cleanly: it applies to no page
};

struct SuperBoostStatus {
  SuperBoostStatus();
  SuperBoostStatus(const SuperBoostStatus&);
  SuperBoostStatus& operator=(const SuperBoostStatus&);
  SuperBoostStatus(SuperBoostStatus&&);
  SuperBoostStatus& operator=(SuperBoostStatus&&);
  ~SuperBoostStatus();
  bool operator==(const SuperBoostStatus&) const = default;

  std::string id;       // the folder's name; for a folder that was skipped, its name as shown
  std::string name;     // `name`, else the id
  SuperBoostState state = SuperBoostState::kNotLoaded;
  std::string message;  // one plain sentence: why it is not on, or what it does that is worth saying (CSS that loads from a host)
  std::vector<std::string> warnings;  // boost.toml's own
  // Why boost.toml cannot be written (a link, a read-only file: config_service.h CheckBoostWrite); empty when it can. The reader fills it, the switch shows it.
  std::string write_block;
  // What boost.toml was when this was read (config::BoostFileSeen): a switch carries it to the write, which refuses when the file is not that any more.
  std::string toml_seen;
  // The same for zap.css: a Zap is added or taken out only over the file it was looked at.
  std::string zap_seen;
};

// One stylesheet of a boost.
struct SuperBoostCss {
  SuperBoostCss();
  SuperBoostCss(const SuperBoostCss&);
  SuperBoostCss& operator=(const SuperBoostCss&);
  SuperBoostCss(SuperBoostCss&&);
  SuperBoostCss& operator=(SuperBoostCss&&);
  ~SuperBoostCss();
  bool operator==(const SuperBoostCss&) const = default;

  std::string part;  // "vars" ([vars]), "style" (style.css) or "zap" (zap.css), in the order they are applied
  std::string css;
  // The address the inline stylesheet is given (kSuperBoostCssUrlBase, the boost's id, the part and a hash of the text). Chromium injects it under that address, so it
  // is also the key that takes it off a page again. A changed text has another address.
  std::string url;
};

// A boost as the browser holds it.
struct SuperBoostEntry {
  SuperBoostEntry();
  SuperBoostEntry(const SuperBoostEntry&);
  SuperBoostEntry& operator=(const SuperBoostEntry&);
  SuperBoostEntry(SuperBoostEntry&&);
  SuperBoostEntry& operator=(SuperBoostEntry&&);
  ~SuperBoostEntry();

  config::BoostFile file;  // as read (the last good one, for a boost that is kept)
  std::vector<SuperBoostCss> css;
  // script.js, as read with the rest (superboost_script_policy.h decides whether it runs). `script` is empty when the file is not there, and when `script_problem` says
  // why it cannot be used. `script_hash` is the SHA-256 of the bytes that were read, usable or not ("too-large" for a file over the limit); empty when none were read.
  // Both are always of the last read, also for a boost that is kept.
  bool has_script = false;
  std::string script;
  std::string script_hash;
  std::string script_problem;
  std::vector<std::string> zaps;  // the selectors of the Zaps of zap.css, in order (config::ListZaps)
  // Switched on, loaded, for at least one page, and with CSS to give it. The only boosts that touch a page or get the theme variables.
  bool applies = false;
  SuperBoostStatus status;
};

struct SuperBoostSnapshot {
  SuperBoostSnapshot();
  SuperBoostSnapshot(const SuperBoostSnapshot&);
  SuperBoostSnapshot& operator=(const SuperBoostSnapshot&);
  SuperBoostSnapshot(SuperBoostSnapshot&&);
  SuperBoostSnapshot& operator=(SuperBoostSnapshot&&);
  ~SuperBoostSnapshot();

  const SuperBoostEntry* Find(std::string_view id) const;

  std::vector<SuperBoostEntry> boosts;      // every boost that loaded, now or before, in the byte order of its id
  std::vector<SuperBoostStatus> statuses;   // each folder that was looked at, in byte order, then those skipped
  // superboosts/ is there and cannot be listed: this is the last good snapshot, left as it was, and this says why. Empty otherwise.
  std::string folder_error;
};

// ---- Making an entry ----

// What the reader found in one folder. `toml`, `style` and `zap` are none where the file is not there; `problem` is set when one that is there cannot be read
// (a pipe, too large, an I/O error) and names the file.
struct SuperBoostFiles {
  SuperBoostFiles();
  SuperBoostFiles(const SuperBoostFiles&);
  SuperBoostFiles& operator=(const SuperBoostFiles&);
  ~SuperBoostFiles();

  std::string id;
  std::optional<std::string> toml;
  std::optional<std::string> style;
  std::optional<std::string> zap;
  // script.js. A script that cannot be read is `script_problem` and not `problem`: the boost's CSS goes on.
  std::optional<std::string> script;
  std::string script_problem;
  bool script_too_large = false;  // it was looked at and is not the file that was: larger than any script may be
  std::string problem;
};

// The entry for one folder. When the files read cleanly (boost.toml parses and is not for a later version; each CSS file is UTF-8 and not too large) it is made from
// them. When they do not, `before` (this boost's last good entry; null if it never had one) is kept with a status that says why, and with none the boost is not loaded
// and applies to no page. A file that is not there is clean: a boost may have no style.css. `os` and `is_public_suffix` are for config::ReadBoostFile.
SuperBoostEntry MakeSuperBoostEntry(const SuperBoostFiles& files, config::Os os, config::BoostSuffixCheck is_public_suffix, const SuperBoostEntry* before);

// A 16-digit text of a hash of `text` (not a security hash: it only names a version of a stylesheet).
std::string SuperBoostContentHash(std::string_view text);

// Everything about a snapshot that a page, a registration or a person's status line can show, as one text: two snapshots with the same key are the same to every
// reader, so a read that finds the same key changes nothing and tells nobody.
std::string SuperBoostSnapshotKey(const SuperBoostSnapshot& snapshot);

// ---- What Chromium is given ----

// One content script: the CSS of a boost that has no `paths` and no `exclude`.
struct SuperBoostRegistration {
  SuperBoostRegistration();
  SuperBoostRegistration(const SuperBoostRegistration&);
  SuperBoostRegistration& operator=(const SuperBoostRegistration&);
  SuperBoostRegistration(SuperBoostRegistration&&);
  SuperBoostRegistration& operator=(SuperBoostRegistration&&);
  ~SuperBoostRegistration();
  bool operator==(const SuperBoostRegistration&) const = default;

  std::string script_id;  // kSuperBoostCssScriptIdBase and the boost's id; the builder puts Chromium's prefix before it
  std::string boost_id;
  std::vector<std::string> patterns;  // config::BoostMatchPatterns: the host only
  bool all_frames = false;
  std::vector<SuperBoostCss> css;
};

// The registrations of a snapshot, in the order of the boosts: one for each boost that applies and has no `paths` and no `exclude`. None for a boost that is off, not
// loaded, for no page or without CSS: nothing is ever registered with no pattern (Chromium would take it for every page).
std::vector<SuperBoostRegistration> PlanRegistrations(const SuperBoostSnapshot& snapshot);

// Whether the boost's CSS is registered (true) or put on each tab by the browser (false): it has no `paths` and no `exclude`, and no site that may be the Web Store.
// Not meaningful for a boost that does not apply.
bool SuperBoostIsRegistered(const config::BoostFile& file);

// The script.js of a boost as Chromium is given it: a user-script world of its own named for the boost (or the page's own world), at the boost's `run_at`. Whether it
// is given at all is superboost_script_policy.h's to say.
struct SuperBoostUserScript {
  SuperBoostUserScript();
  SuperBoostUserScript(const SuperBoostUserScript&);
  SuperBoostUserScript& operator=(const SuperBoostUserScript&);
  ~SuperBoostUserScript();
  bool operator==(const SuperBoostUserScript&) const = default;

  std::string script_id;  // kSuperBoostUserScriptIdBase and the boost's id; the builder puts Chromium's prefix before it
  std::string world_id;   // the boost's id; empty in the page's own world
  bool main_world = false;
  config::BoostRunAt run_at = config::BoostRunAt::kIdle;
  std::vector<std::string> patterns;
  bool all_frames = false;
};
// None when the boost is off, did not load or is for no page.
std::optional<SuperBoostUserScript> PlanUserScript(const config::BoostFile& file);

// ---- What a page gets ----

// The boosts that apply to a page: switched on, with CSS, and for this scheme ("http" or "https"), host and address (config::BoostMatchesPage, which decides `paths`
// and `exclude` and refuses the Chrome Web Store). `path_and_query` is what follows the host without the fragment. In the order of the snapshot.
std::vector<const SuperBoostEntry*> SuperBoostsForPage(const SuperBoostSnapshot& snapshot, std::string_view scheme, std::string_view host,
                                                       std::string_view path_and_query);
// The same for one frame of a page: the top frame has the boosts that are for the page; another frame has those of them that are for all frames (`frames = "all"`),
// by that frame's own address.
std::vector<const SuperBoostEntry*> SuperBoostsForFrame(const SuperBoostSnapshot& snapshot, std::string_view scheme, std::string_view host,
                                                        std::string_view path_and_query, bool main_frame);

// The boosts a frame's document is to have. `may_add`: it is one the SuperBoost adds to (superboost_service.h SuperBoostMayAct, an HTML page). Another document is to
// have none. Chromium puts a registered stylesheet on by address alone, whatever the type of the document, so such a document may have one: with none wanted, it is
// taken off.
std::vector<const SuperBoostEntry*> SuperBoostsForDocument(const SuperBoostSnapshot& snapshot, std::string_view scheme, std::string_view host,
                                                           std::string_view path_and_query, bool main_frame, bool may_add);

// Every stylesheet those boosts give the page, in order.
std::vector<const SuperBoostCss*> SuperBoostCssForPage(const std::vector<const SuperBoostEntry*>& boosts);

// ---- What one open page has, and what it is to have ----

// What the browser knows of one document (a tab's page) that matters here. A new document starts with SuperBoostTabStateAtCommit.
struct SuperBoostTabState {
  SuperBoostTabState();
  SuperBoostTabState(const SuperBoostTabState&);
  SuperBoostTabState& operator=(const SuperBoostTabState&);
  ~SuperBoostTabState();

  std::set<std::string> applied;    // the urls (keys) of the boost stylesheets the document has, as far as the browser knows
  std::set<std::string> uncertain;  // urls that may be on the document twice or not at all: they were registered while its navigation was under way
  bool theme = false;               // the theme sheet (kSuperBoostThemeKey) is on the document
  std::string theme_css;            // what it holds
  bool theme_uncertain = false;     // a change to the theme sheet was not acknowledged: it may be on the document or not
};

// What Chromium has been given to register for the extension, as far as the browser knows. `confirmed`: scripts the loader acknowledged, no change to them under way.
// `possible`: a version of a script that a pass is changing or removing, or that a pass that did not end well left in an unknown state; each may or may not be
// registered, so a document that began to load then may or may not have had its CSS. A script is in one list or both; never trust `possible` as present.
struct SuperBoostRegisteredSet {
  SuperBoostRegisteredSet();
  SuperBoostRegisteredSet(const SuperBoostRegisteredSet&);
  SuperBoostRegisteredSet& operator=(const SuperBoostRegisteredSet&);
  ~SuperBoostRegisteredSet();
  bool operator==(const SuperBoostRegisteredSet&) const = default;

  std::vector<SuperBoostRegistration> confirmed;
  std::vector<SuperBoostRegistration> possible;
};

// Whether Chromium would put this registered script on a frame at `scheme`, `host` and `path_and_query`: one of its patterns takes the scheme and host, the frame is
// the top one or the script is for all frames, and the page is not one the core refuses (config::BoostPageRefused).
bool SuperBoostRegistrationCovers(const SuperBoostRegistration& registration, std::string_view scheme, std::string_view host, std::string_view path_and_query,
                                  bool main_frame);

// The state of a document (a frame's) that has just committed, at `scheme`, `host` and `path_and_query`. `at_start` is what was registered when its navigation began:
// what was confirmed then and is for the frame is on it, put there by Chromium's own injection. What else may have been registered then or since (`possible` at the
// start, and everything `now` has that was not confirmed at the start) is not known to be on the document or off it, or to be on it twice: uncertain. Reconciling
// against these keys, not against what is wanted, is what takes a stylesheet off a document that Chromium gave one for a boost that was switched off a moment before.
SuperBoostTabState SuperBoostTabStateAtCommit(const SuperBoostRegisteredSet& at_start, const SuperBoostRegisteredSet& now, std::string_view scheme, std::string_view host,
                                              std::string_view path_and_query, bool main_frame);

struct SuperBoostCssOp {
  SuperBoostCssOp();
  SuperBoostCssOp(const SuperBoostCssOp&);
  SuperBoostCssOp& operator=(const SuperBoostCssOp&);
  SuperBoostCssOp(SuperBoostCssOp&&);
  SuperBoostCssOp& operator=(SuperBoostCssOp&&);
  ~SuperBoostCssOp();
  bool operator==(const SuperBoostCssOp&) const = default;

  std::string key;  // the stylesheet's url (kSuperBoostThemeKey for the theme sheet)
  std::string css;  // empty for a removal of a boost's stylesheet
  bool remove = false;
  bool theme = false;  // the theme sheet: user origin, not author
};

struct SuperBoostTabPlan {
  SuperBoostTabPlan();
  SuperBoostTabPlan(const SuperBoostTabPlan&);
  SuperBoostTabPlan& operator=(const SuperBoostTabPlan&);
  ~SuperBoostTabPlan();
  bool operator==(const SuperBoostTabPlan&) const = default;

  // The boosts' stylesheets, removals first, in order; then the theme sheet's removal, then its addition. A stylesheet that may be on the document is removed before it is
  // put on, so it is there once (Blink takes off only one sheet of a key).
  std::vector<SuperBoostCssOp> ops;
  bool empty() const { return ops.empty(); }
};

// What to do to a document so that it has what `boosts` (SuperBoostsForFrame) give the frame, and the theme variables `theme_css` if there is a boost at all, and nothing of
// either if there is none. A stylesheet it has that is no longer wanted is removed; one it lacks is put on; one that is uncertain is removed and put on, so it is there
// once; one that is uncertain and not wanted is removed. The theme sheet is replaced only when its text changed or it is uncertain. `state` is not changed: the
// caller carries the ops out one at a time and tells SuperBoostApplyOp how each ended.
SuperBoostTabPlan PlanSuperBoostTab(const std::vector<const SuperBoostEntry*>& boosts, const SuperBoostTabState& state, const std::string& theme_css);

// How one op ended. kDone: the renderer answered for the document it was sent to, with no error, and the frame was still in scope. kUnknown: no answer, an error, another
// document, or a frame that had left the scope by the time it answered: the op may have been done.
enum class SuperBoostOpResult { kDone, kUnknown };
// Records the end of one op: a boost's stylesheet or the theme sheet is applied, absent, or (kUnknown) uncertain, so that the next plan takes it off before it puts it on.
void SuperBoostApplyOp(const SuperBoostCssOp& op, SuperBoostOpResult result, SuperBoostTabState* state);

// Whether an op that is about to be sent is still wanted: a removal always; an addition only if `boosts` (SuperBoostsForFrame for the frame as it is now) still give that
// stylesheet, or, for the theme sheet, there is a boost and the look is still `theme_css`. Asked again at the moment of sending, and with the address the renderer says
// the frame had when it answered.
bool SuperBoostOpStillWanted(const SuperBoostCssOp& op, const std::vector<const SuperBoostEntry*>& boosts, const std::string& theme_css);

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_PLAN_H_
