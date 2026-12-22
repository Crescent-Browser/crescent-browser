// Copyright 2026 Crescent Authors. MIT License.
// What the page bar's SuperBoost button, its popover, the command and Settings show (v0.2 step 6, PR 6; docs/plans/v0.2/themes-boosts-mods.md, A3 "The page-bar switch").
// Pure: no Chromium type, no file. The views are crescent/superboost_site.cc, page_bar.cc and settings_view.cc; the smoke (superboost_smoke.cc) holds the rules here.
//
// The button shows on a page some boost is for, switched on or off, and on no other page. Whether a boost is for a page is config::BoostMatchesPage (its sites, `paths`,
// `exclude` and the Chrome Web Store), which does not look at `enabled`. A boost that never loaded has no sites, so it is for no page: only Settings shows it.
#ifndef CRESCENT_SUPERBOOST_POLICY_H_
#define CRESCENT_SUPERBOOST_POLICY_H_

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/superboost_plan.h"
#include "crescent/superboost_script_policy.h"

namespace crescent {

// The Scripts switch of one boost, in the popover and in Settings. `shown` only for a boost with a script.js.
struct SuperBoostScriptRow {
  SuperBoostScriptRow();
  SuperBoostScriptRow(const SuperBoostScriptRow&);
  SuperBoostScriptRow& operator=(const SuperBoostScriptRow&);
  SuperBoostScriptRow(SuperBoostScriptRow&&);
  SuperBoostScriptRow& operator=(SuperBoostScriptRow&&);
  ~SuperBoostScriptRow();
  bool operator==(const SuperBoostScriptRow&) const = default;

  bool shown = false;
  bool on = false;      // what was approved is what was read
  std::string block;    // why it cannot be turned on; empty when it can. It can always be turned off.
  std::string status;   // whether the script runs, and why not
  std::string summary;  // what turning it on allows
  std::string seen;     // SuperBoostScriptSeen: a click carries it
};
inline SuperBoostScriptRow::SuperBoostScriptRow() = default;
inline SuperBoostScriptRow::SuperBoostScriptRow(const SuperBoostScriptRow&) = default;
inline SuperBoostScriptRow& SuperBoostScriptRow::operator=(const SuperBoostScriptRow&) = default;
inline SuperBoostScriptRow::SuperBoostScriptRow(SuperBoostScriptRow&&) = default;
inline SuperBoostScriptRow& SuperBoostScriptRow::operator=(SuperBoostScriptRow&&) = default;
inline SuperBoostScriptRow::~SuperBoostScriptRow() = default;

inline SuperBoostScriptRow SuperBoostScriptRowFor(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate) {
  SuperBoostScriptRow row;
  if (!entry.has_script) return row;
  row.shown = true;
  row.on = SuperBoostScriptSwitchOn(entry, gate);
  row.block = SuperBoostScriptBlock(entry, gate);
  row.status = SuperBoostScriptStatusText(entry, gate);
  row.summary = SuperBoostScriptSummary(entry.file);
  row.seen = SuperBoostScriptSeen(entry);
  return row;
}

// One boost of the popover.
struct SuperBoostRow {
  SuperBoostRow();
  SuperBoostRow(const SuperBoostRow&);
  SuperBoostRow& operator=(const SuperBoostRow&);
  SuperBoostRow(SuperBoostRow&&);
  SuperBoostRow& operator=(SuperBoostRow&&);
  ~SuperBoostRow();
  bool operator==(const SuperBoostRow&) const = default;

  std::string id;
  std::string name;
  bool on = false;          // `enabled` in the file the boost was read from
  std::string block;        // why the switch is off and cannot be moved; empty when it can
  std::string status_line;  // why the boost is not what its files say (it kept its last good version); empty otherwise
  std::string seen;         // SuperBoostStatus::toml_seen: the switch of this row writes only over that file
  std::string zap_seen;     // SuperBoostStatus::zap_seen: taking a Zap out writes only over that file
  std::vector<std::string> zaps;  // SuperBoostEntry::zaps
  SuperBoostScriptRow script;
};
inline SuperBoostRow::SuperBoostRow() = default;
inline SuperBoostRow::SuperBoostRow(const SuperBoostRow&) = default;
inline SuperBoostRow& SuperBoostRow::operator=(const SuperBoostRow&) = default;
inline SuperBoostRow::SuperBoostRow(SuperBoostRow&&) = default;
inline SuperBoostRow& SuperBoostRow::operator=(SuperBoostRow&&) = default;
inline SuperBoostRow::~SuperBoostRow() = default;

// Whether a document is one the SuperBoost acts on and offers its switch for: an HTML page at an http or https address, neither an error page nor the source view of
// one. The browser's frames are asked through SuperBoostMayAct (superboost_service.h). The Chrome Web Store is refused by config::BoostMatchesPage.
inline bool SuperBoostDocumentEligible(std::string_view scheme, std::string_view host, std::string_view mime, bool error_page, bool view_source) {
  if (error_page || view_source || host.empty()) return false;
  return (scheme == "http" || scheme == "https") && (mime == "text/html" || mime == "application/xhtml+xml");
}

// Why the switch of `entry` cannot be moved, as one sentence; empty when it can. `may_write` is ConfigService::may_change_files(). While superboosts/ cannot be listed no
// switch of `snapshot` moves. A boost that is not read as its files
// are now is not switched: the write would change a file Crescent is not reading, and the switch would not move.
inline std::string SuperBoostSwitchBlock(const SuperBoostSnapshot& snapshot, const SuperBoostEntry& entry, bool may_write) {
  if (!snapshot.folder_error.empty()) return snapshot.folder_error;
  if (!may_write) return "This copy of Crescent does not write to your config folder.";
  if (entry.status.state == SuperBoostState::kKept || entry.status.state == SuperBoostState::kNotLoaded)
    return "Fix the files first: Crescent cannot read this boost as it is now.";
  if (!entry.status.write_block.empty()) return entry.status.write_block;
  if (entry.file.sites.empty()) return "This boost is for no page.";
  return std::string();
}

// The boosts that are for the page at `scheme`, `host` and `path_and_query` (GURL's scheme(), host() and PathForRequest()), in the snapshot's order.
inline std::vector<SuperBoostRow> SuperBoostRows(const SuperBoostSnapshot& snapshot, std::string_view scheme, std::string_view host, std::string_view path_and_query,
                                                 bool may_write, const SuperBoostScriptGate& gate = SuperBoostScriptGate()) {
  std::vector<SuperBoostRow> rows;
  for (const SuperBoostEntry& entry : snapshot.boosts) {
    if (!entry.file.ok || !config::BoostMatchesPage(entry.file, scheme, host, path_and_query)) continue;
    SuperBoostRow row;
    row.id = entry.file.id;
    row.name = entry.status.name;
    row.on = entry.file.enabled;
    row.block = SuperBoostSwitchBlock(snapshot, entry, may_write);
    row.seen = entry.status.toml_seen;
    row.zap_seen = entry.status.zap_seen;
    row.zaps = entry.zaps;
    row.script = SuperBoostScriptRowFor(entry, gate);
    if (entry.status.state == SuperBoostState::kKept || entry.status.state == SuperBoostState::kNotLoaded) row.status_line = entry.status.message;
    rows.push_back(std::move(row));
  }
  return rows;
}

// What the command does on a page with these rows: nothing with none, toggles the one boost that can be, else opens the popover (which shows why it cannot, or which
// boost to switch).
enum class SuperBoostCommandAction { kNone, kToggle, kOpenPopover };
inline SuperBoostCommandAction DecideSuperBoostCommand(const std::vector<SuperBoostRow>& rows) {
  if (rows.empty()) return SuperBoostCommandAction::kNone;
  return rows.size() == 1 && rows.front().block.empty() ? SuperBoostCommandAction::kToggle : SuperBoostCommandAction::kOpenPopover;
}

// The command's name for the page.
inline const char16_t* SuperBoostCommandTitle(const std::vector<SuperBoostRow>& rows) {
  if (rows.size() > 1) return u"SuperBoosts on This Site…";
  if (rows.size() == 1) return rows.front().on ? u"Turn Off SuperBoost on This Site" : u"Turn On SuperBoost on This Site";
  return u"Toggle SuperBoost on This Site";
}

// Whether the button is drawn as off: every boost for the page is off.
inline bool SuperBoostAllOff(const std::vector<SuperBoostRow>& rows) {
  for (const SuperBoostRow& row : rows)
    if (row.on) return false;
  return !rows.empty();
}

// The button's name: what it is, and how many of the page's boosts are on.
inline std::u16string SuperBoostButtonName(const std::vector<SuperBoostRow>& rows) {
  if (rows.empty()) return u"SuperBoosts";
  if (rows.size() == 1) return rows.front().on ? u"SuperBoost, on" : u"SuperBoost, off";
  return SuperBoostAllOff(rows) ? u"SuperBoosts, all off" : u"SuperBoosts, on";
}

// What a boost's sites say, as Settings lists them: "mail.google.com, *.example.com".
inline std::string SuperBoostSitesText(const config::BoostFile& file) {
  std::string text;
  for (const config::BoostSite& site : file.sites) {
    if (!text.empty()) text += ", ";
    if (site.subdomains) text += "*.";
    text += site.host;
  }
  return text.empty() ? "No site" : text;
}

inline const char* SuperBoostStateText(SuperBoostState state) {
  switch (state) {
    case SuperBoostState::kOn: return "On";
    case SuperBoostState::kOff: return "Off";
    case SuperBoostState::kNoPage: return "For no page";
    case SuperBoostState::kKept: return "Using its last good version";
    case SuperBoostState::kNotLoaded: return "Not loaded";
  }
}

// The popover's Zap rows by what each names: its selector, and which of the same it is. A row keeps its view across a refresh by this.
inline std::vector<std::pair<std::string, size_t>> SuperBoostZapKeys(const std::vector<std::string>& zaps) {
  std::vector<std::pair<std::string, size_t>> keys;
  for (const std::string& selector : zaps) {
    size_t before = 0;
    for (const auto& key : keys) before += key.first == selector ? 1 : 0;
    keys.emplace_back(selector, before);
  }
  return keys;
}

// Where the focus goes when the row at `focused` of `before` had it: the same row if it is still there, else the next that is, else the one before. None when no row is left.
inline std::optional<size_t> SuperBoostZapFocusAfter(const std::vector<std::pair<std::string, size_t>>& before, const std::vector<std::pair<std::string, size_t>>& after,
                                                     size_t focused) {
  const auto now = [&after](const std::pair<std::string, size_t>& key) -> std::optional<size_t> {
    for (size_t i = 0; i < after.size(); ++i) {
      if (after[i] == key) return i;
    }
    return std::nullopt;
  };
  for (size_t i = focused; i < before.size(); ++i) {
    if (const std::optional<size_t> at = now(before[i])) return at;
  }
  for (size_t i = focused < before.size() ? focused : before.size(); i > 0; --i) {
    if (const std::optional<size_t> at = now(before[i - 1])) return at;
  }
  return std::nullopt;
}

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_POLICY_H_
