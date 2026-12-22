// Copyright 2026 Crescent Authors. MIT License.
// The last refusals of chrome.crescent for each mod (v0.2 step 7, PR 15; docs/plans/v0.2/themes-boosts-mods.md, B2 "Refusals"): so a person, or an agent reading
// `config-status.json`, can see why a call of a mod did not work. Bounded: at most kModRefusalsPerMod records for a mod (the oldest goes first), and at most kModRefusalMods mods
// are kept (a mod that is not yet in the log when the log is full is not added: a refused call is then only told to its caller). Only a call from a mod is recorded: an extension
// that is not a mod has no entry in `mods[]` to be under.
//
// Pure, C++20, standard library only, no file I/O: the browser holds one log, and the writer of `mods[]` in `config-status.json` reads Recent().
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/mod_api_gate.h"

namespace crescent::config {

inline constexpr size_t kModRefusalsPerMod = 10;
inline constexpr size_t kModRefusalMods = 256;

struct ModRefusalRecord {
  std::string method;      // "spaces.list"
  std::string code;        // "PERMISSION" or "NOT_AVAILABLE"
  std::string permission;  // the permission that was missing; empty for NOT_AVAILABLE
  int64_t time_ms = 0;     // milliseconds since the Unix epoch
};

// The code and the permission of an error text, as kModApiRefusalPattern reads them: "BAD_ARGUMENTS: ..." gives {"BAD_ARGUMENTS", ""}, "PERMISSION(spaces.read): ..." gives
// {"PERMISSION", "spaces.read"}. Empty parts for a text that is not in that form.
struct ModRefusalParts {
  std::string code;
  std::string permission;
};
ModRefusalParts ModApiRefusalParts(std::string_view message);

class ModRefusalLog {
 public:
  ModRefusalLog();
  ~ModRefusalLog();
  ModRefusalLog(const ModRefusalLog&) = delete;
  ModRefusalLog& operator=(const ModRefusalLog&) = delete;

  // Records a refused call of `method` by the mod `mod_id` (its extension id), judged `verdict`. Nothing for an allowed verdict or an empty id.
  void Record(std::string_view mod_id, std::string_view method, const ModApiVerdict& verdict, int64_t now_ms);
  // Records a call that was allowed and then failed (a window that is not there, wrong arguments): `message` is the error text the caller was given, from which the code and the
  // permission are read (ModApiRefusalParts). Nothing for an empty id, or a text that has no code.
  void RecordFailure(std::string_view mod_id, std::string_view method, std::string_view message, int64_t now_ms);
  // The records of `mod_id`, the oldest first. Empty for a mod with none.
  std::vector<ModRefusalRecord> Recent(std::string_view mod_id) const;
  // `callback` runs after each record that was kept, on the caller's thread (the writer of config-status.json asks for it).
  void SetChangedCallback(std::function<void()> callback) { changed_ = std::move(callback); }
  // Drops the records of a mod that is gone.
  void Forget(std::string_view mod_id);
  size_t ModCount() const { return by_mod_.size(); }

 private:
  void Store(std::string_view mod_id, std::string_view method, std::string_view code, std::string_view permission, int64_t now_ms);
  std::map<std::string, std::vector<ModRefusalRecord>, std::less<>> by_mod_;
  std::function<void()> changed_;
};

// ---- How often a mod may act ----

// A mod may make at most this many calls that change something (tabs.open, pins.add, spaces.switch) in any window of this length. A call over the limit is refused and not
// counted, so a mod that keeps trying gets its next call as soon as the oldest of the counted ones is this old.
inline constexpr size_t kModActionsPerWindow = 20;
inline constexpr int64_t kModActionWindowMs = 10000;

// The calls that changed something, of each mod of a Profile. Kept beside the refusals and as long as they are, so turning a mod off and on changes nothing of it.
class ModActionLimit {
 public:
  ModActionLimit();
  ~ModActionLimit();
  ModActionLimit(const ModActionLimit&) = delete;
  ModActionLimit& operator=(const ModActionLimit&) = delete;

  // Whether the mod `mod_id` (its extension id) may change something at `now_ms`, on a clock that never goes back. Counts nothing. No for an empty id, and for a mod that
  // is not yet counted while kModRefusalMods have changed something in the window.
  bool Allows(std::string_view mod_id, int64_t now_ms);
  // A change the mod made at `now_ms`. A call that was refused or changed nothing is not given here.
  void Count(std::string_view mod_id, int64_t now_ms);

 private:
  // Drops the times that are over, and the mods that have none left, so that the table never stays full.
  void Prune(int64_t now_ms);

  std::map<std::string, std::vector<int64_t>, std::less<>> by_mod_;  // the counted times, the oldest first
};

}  // namespace crescent::config
