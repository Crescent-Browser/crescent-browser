// Copyright 2026 Crescent Authors. MIT License.
// Which boost a Zap on a page goes into, and whether it may (v0.2 step 6, PR 7; docs/plans/v0.2/themes-boosts-mods.md, A3 "Zap"). Pure: no Chromium type, no file.
//
// A Zap goes into superboosts/<host>/zap.css. Making it must hide that one thing and turn on nothing else:
//   * a boost of that name that is there must be on, read cleanly, be writable, and be for the page. One that is off is left off (turning it on would turn on all of it),
//     and boost.toml is never edited.
//   * with no such boost, a new folder is made, and a boost.toml only for an http page (a boost takes https pages only).
// A Zap is for the whole site, as a boost is, not for one page, so picking says where it will hide things.
#ifndef CRESCENT_SUPERBOOST_ZAP_POLICY_H_
#define CRESCENT_SUPERBOOST_ZAP_POLICY_H_

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <native/core/config/zap_css.h>

#include "crescent/superboost_plan.h"

namespace crescent {

struct SuperBoostZapTarget {
  SuperBoostZapTarget();
  SuperBoostZapTarget(const SuperBoostZapTarget&);
  SuperBoostZapTarget& operator=(const SuperBoostZapTarget&);
  ~SuperBoostZapTarget();

  std::string block;  // why nothing on this page can be zapped; empty when it can
  std::string id;     // the boost's folder
  bool create = false;      // the folder is not there and is to be made
  bool http_toml = false;   // and it needs a boost.toml that takes http pages
  std::string toml_seen;    // config::BoostFileSeen of the boost.toml the write may go over
  std::string zap_seen;     // and of zap.css
  std::string line;         // where a Zap hides things, for the line in the page: "Hidden on all of example.com"
  std::string more;         // and what else the boost is for, only for the browser's own notice (the page is not told): ", also on a.example"; or empty
};
inline SuperBoostZapTarget::SuperBoostZapTarget() = default;
inline SuperBoostZapTarget::SuperBoostZapTarget(const SuperBoostZapTarget&) = default;
inline SuperBoostZapTarget& SuperBoostZapTarget::operator=(const SuperBoostZapTarget&) = default;
inline SuperBoostZapTarget::~SuperBoostZapTarget() = default;

// The sites of `boost` besides `host` itself, and its frames: ", also on b.example, *.c.example, and in frames". Empty when there are none.
inline std::string SuperBoostZapAlso(std::string_view host, const config::BoostFile& boost) {
  constexpr size_t kNamed = 5;
  std::string names;
  size_t count = 0;
  for (const config::BoostSite& site : boost.sites) {
    if (!site.subdomains && site.host == host) continue;
    if (++count > kNamed) continue;
    names += (names.empty() ? "" : ", ") + std::string(site.subdomains ? "*." : "") + site.host;
  }
  if (count > kNamed) names += " and " + std::to_string(count - kNamed) + " more";
  if (names.empty()) return boost.all_frames ? ", also in frames" : "";
  return ", also on " + names + (boost.all_frames ? ", and in frames" : "");
}

inline std::string SuperBoostZapLine(std::string_view host, const config::BoostFile& boost) {
  if (boost.paths.empty() && boost.exclude.empty()) return "Hidden on all of " + std::string(host);
  return "Hidden on the pages of " + std::string(host) + " that its SuperBoost is for";
}

// What picking does with a press and with Undo: one write at a time, and the Zaps added since picking began, the last on top.
class SuperBoostZapTurns {
 public:
  SuperBoostZapTurns();
  ~SuperBoostZapTurns();

  void Reset() {
    writing_ = false;
    added_.clear();
  }
  bool writing() const { return writing_; }
  // A press: whether its rule is to be written now. While another write is under way it is dropped.
  bool Add() {
    if (writing_) return false;
    writing_ = true;
    return true;
  }
  // Undo: the selector to take out now; none while a write is under way or when there is nothing to undo.
  std::optional<std::string> Undo() {
    if (writing_ || added_.empty()) return std::nullopt;
    writing_ = true;
    return added_.back();
  }
  // The write has ended. `changed` is whether the file holds something else now.
  void Written(const std::string& selector, bool remove, bool changed) {
    writing_ = false;
    if (remove) {
      if (!added_.empty() && added_.back() == selector) added_.pop_back();
    } else if (changed) {
      added_.push_back(selector);
    }
  }

 private:
  bool writing_ = false;
  std::vector<std::string> added_;
};
inline SuperBoostZapTurns::SuperBoostZapTurns() = default;
inline SuperBoostZapTurns::~SuperBoostZapTurns() = default;

// `scheme`, `host`, `path` and `path_and_query` are GURL's. `may_write` is ConfigService::may_change_files(), `write_block` for a boost that is there is its status's.
inline SuperBoostZapTarget SuperBoostZapTargetFor(const SuperBoostSnapshot& snapshot, std::string_view scheme, std::string_view host, std::string_view path,
                                                  std::string_view path_and_query, bool may_write, config::Os os, config::BoostSuffixCheck is_public_suffix) {
  SuperBoostZapTarget target;
  const auto block = [&target](std::string why) {
    target.block = std::move(why);
    return target;
  };
  if (scheme != "http" && scheme != "https") return block("Zap works on web pages.");
  if (config::BoostPageRefused(host, path)) return block("SuperBoosts are not used on the Chrome Web Store.");
  if (!may_write) return block("This copy of Crescent does not write to your config folder.");
  if (!snapshot.folder_error.empty()) return block(snapshot.folder_error);
  target.id = std::string(host);
  if (!config::IsBoostId(target.id)) return block("Crescent cannot name a boost's folder after this site.");
  const std::string shown = std::string(config::kSuperBoostsFolderName) + "/" + target.id;
  if (const SuperBoostEntry* entry = snapshot.Find(target.id)) {
    if (entry->status.state == SuperBoostState::kKept || entry->status.state == SuperBoostState::kNotLoaded)
      return block("Fix " + shown + " first: Crescent cannot read it as it is now.");
    if (!entry->status.write_block.empty()) return block(entry->status.write_block);
    if (!entry->file.enabled) return block(shown + " is off. Turn it on first: a Zap would not show while it is off.");
    if (!config::BoostMatchesPage(entry->file, scheme, host, path_and_query)) return block(shown + " is not for this page, so a Zap there would not hide anything here.");
    target.toml_seen = entry->status.toml_seen;
    target.zap_seen = entry->status.zap_seen;
    target.line = SuperBoostZapLine(host, entry->file);
    target.more = SuperBoostZapAlso(host, entry->file);
    return target;
  }
  for (const SuperBoostStatus& status : snapshot.statuses) {
    if (status.id == target.id) return block("Fix " + shown + " first: Crescent cannot read it as it is now.");
  }
  target.create = true;
  target.http_toml = scheme == "http";
  const std::string toml = target.http_toml ? config::NewZapBoostToml() : std::string();
  const config::BoostFile made =
      config::ReadBoostFile(target.id, target.http_toml ? std::optional<std::string_view>(toml) : std::nullopt, os, is_public_suffix);
  if (!made.ok || !config::BoostMatchesPage(made, scheme, host, path_and_query)) return block("A boost cannot be made for this page.");
  target.toml_seen = config::BoostFileSeen(target.http_toml ? std::optional<std::string>(toml) : std::nullopt);
  target.zap_seen = config::BoostFileSeen(std::nullopt);
  target.line = SuperBoostZapLine(host, made);
  return target;
}

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_ZAP_POLICY_H_
