// Copyright 2026 Crescent Authors. MIT License.
// What Settings › Mods shows and what its buttons may do (v0.2 step 7, PR 14), the words of the turn-on prompt, and the rules of the source that `crescent mods add` names.
// The browser draws what these say and decides nothing of its own.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/code_item.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/mods_state.h"

namespace crescent::config {

// ---- The page ----

// One mod as the engine knows it.
struct ModPageFacts {
  std::string id, name, version;
  std::vector<ModKind> kinds;
  ModState state = ModState::kOff;
  std::string status;  // the words under its name
  std::string reason;  // why it cannot be loaded, when it cannot
  std::string hash;    // the content hash read now; empty when the folder is not a valid mod
  bool on = false;
  bool held = false;   // a copy of it is being approved
  bool reads_history = false;  // the person allowed it to read history
};

struct ModPageRow {
  std::string id;
  std::string title;    // the name and version, or the id of a mod without a name
  std::string detail;   // "alex.pomodoro · panel, page"
  std::string state;    // ModPageFacts::status
  std::string problem;  // why it cannot be loaded, or why its switch is off; may be empty
  bool switch_on = false;
  bool switch_enabled = false;  // on: it can always be turned off. Off: it opens the turn-on prompt
  bool review = false;          // it changed since it was turned on: the button that opens the same prompt
  bool show_files = true;
  bool open_folder = true;
};
ModPageRow BuildModPageRow(const ModPageFacts& facts);

// ---- The turn-on prompt ----

// One key for each thing a mod asks for: what a later version is compared with, to mark what is new.
std::vector<std::string> ModAskKeys(const CodeItem& item);

struct ModTurnOnView {
  bool ok = false;
  std::string error;  // why it cannot be turned on, when not ok
  std::string hash;   // the content the prompt is about: the only one the button turns on
  std::string title;  // "Turn on “Pomodoro”?"
  std::string kind_line;
  std::string replaces_line;           // set when the mod was turned on before with other content
  std::vector<std::string> can;        // what it may do as soon as it is on; a new one starts with "New: "
  std::vector<std::string> history;    // the strongest ask: what of the history it may ask for, with every site. Empty for a mod that asks for none
  std::vector<std::string> later;      // Chromium's optional permissions, asked when first needed
  std::vector<std::string> not_given;  // chrome.crescent optional permissions other than history, which this version never gives
  std::vector<std::string> stored;     // what the browser already had stored as granted when the prompt was made; more than this at the turn-on refuses it
};
inline constexpr char kModAllowedBefore[] = "Allowed earlier, and allowed again: ";
// `record` is what the Profile keeps of the mod, or null. `stored` is what Chromium holds as granted for the mod's extension id in this Profile (permission names and host
// patterns; a pattern is the text with "://" in it, or "<all_urls>"): it comes back when the mod is turned on, so an optional one among it is shown in `can`, not in `later`.
// Names are shown whole (WholeCodeText), never cut.
ModTurnOnView BuildTurnOnView(const ModReading& reading, const ModRecord* record, const std::vector<std::string>& stored);
// ---- History (row 23) ----

// What the history permissions among `permissions` let a mod see of `hosts`, one sentence each, in the table's order. Empty when none of them is a history permission or no
// site is named. Every site is named whole.
std::vector<std::string> ModHistorySentences(const std::vector<std::string>& permissions, const std::vector<std::string>& hosts);

// The window that asks when a running mod first asks about history.
struct ModHistoryAsk {
  std::string title;                     // "“Feeds” wants to see your history on youtube.com"
  std::vector<std::string> lines;
  std::vector<std::string> permissions;  // what Allow gives
};
// `optional` are the mod's crescent.optional_permissions. `permissions` is empty when there is nothing to ask for.
ModHistoryAsk BuildHistoryAsk(std::string_view name, const std::vector<std::string>& optional, const std::vector<std::string>& hosts);

// Whether `now` holds anything that `shown` does not.
bool HoldsMoreThan(const std::vector<std::string>& now, const std::vector<std::string>& shown);

// ---- The source of `mods add` ----

inline constexpr size_t kMaxModSourceBytes = 1024;
enum class ModSourceKind { kFolder, kGit };
// Why `url` is not an address Crescent clones, or empty: https only, a host, no user name or password, no query, fragment, space or control character.
std::string CheckGitUrl(std::string_view url);
// An absolute folder, or an https address. Why `source` is neither, or empty; `kind` is set only when it is empty.
std::string CheckModSource(std::string_view source, ModSourceKind* kind);

}  // namespace crescent::config
