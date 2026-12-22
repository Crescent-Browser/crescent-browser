// Copyright 2026 Crescent Authors. MIT License.
// SuperBoost scripts (docs/plans/v0.2/themes-boosts-mods.md, A3): when the script.js of a boost runs, what the Scripts switch keeps, what a running script may call,
// and the commands and default keys of a boost. Pure: no Chromium type, no file, no clock. The engine (superboost_engine.h) registers what PlanSuperBoostScripts
// says, the tabs put the scripts Chromium cannot register, the service (superboost_service.h) keeps the record of the switch in the Profile, and the core test
// (native/core/config/test/superboost_script_test.cc) holds the rules here.
//
// The rule. A script runs only when all of these hold: the browser is not in safe mode, script.js reads, the boost is loaded, switched on and for some page, and the
// Profile's record for the boost names both the hashed keys of its boost.toml (config::BoostScriptsKey) and the SHA-256 of the very bytes of script.js that were
// read. The bytes hashed are the bytes registered. The record is written by the person's click on the Scripts switch, or by their approval of the boost as code from
// elsewhere. Any change of the script or of a hashed key leaves the record not matching, so the script stops until the person says so again. CSS is not touched.
#ifndef CRESCENT_SUPERBOOST_SCRIPT_POLICY_H_
#define CRESCENT_SUPERBOOST_SCRIPT_POLICY_H_

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <native/core/config/keybindings_map.h>

#include "crescent/superboost_plan.h"

namespace crescent {

// What the switch keeps for one boost.
struct SuperBoostScriptApproval {
  std::string key;   // config::BoostScriptsKey of the boost.toml that was approved
  std::string hash;  // SuperBoostEntry::script_hash of the script.js that was approved
  bool operator==(const SuperBoostScriptApproval&) const = default;
};
using SuperBoostScriptApprovals = std::map<std::string, SuperBoostScriptApproval, std::less<>>;  // by boost id

// What is not in the config folder. With nothing set, no script runs.
struct SuperBoostScriptGate {
  SuperBoostScriptGate();
  SuperBoostScriptGate(const SuperBoostScriptGate&);
  SuperBoostScriptGate& operator=(const SuperBoostScriptGate&);
  ~SuperBoostScriptGate();
  bool operator==(const SuperBoostScriptGate&) const = default;

  bool safe_mode = false;
  bool unsupported = false;  // Windows: code trust is not built there, so no script runs
  SuperBoostScriptApprovals approvals;
  // Worked out from the boosts by SuperBoostFillGate: those left out because too many are for the same pages, and what is said about a key that two ask for.
  std::set<std::string, std::less<>> crowded;
  std::map<std::string, std::string, std::less<>> key_notes;
};

// Chromium keeps ten user script worlds apart in one document and puts the next into the extension's default world. No two boosts may share one, so no more than this
// many boosts whose sites can meet run a script (superboost_script_policy.cc).
inline constexpr size_t kSuperBoostMaxWorlds = 10;
void SuperBoostFillGate(const SuperBoostSnapshot& snapshot, SuperBoostScriptGate* gate);

enum class SuperBoostScriptState {
  kNone,      // no script.js
  kUnsupported,
  kSafeMode,
  kProblem,   // script.js cannot be used
  kUnread,    // the boost's files cannot be read as they are now (only its CSS stays as it was)
  kBoostOff,  // the boost is off, did not load or is for no page
  kOff,       // the Scripts switch is off
  kChanged,   // it was on for another script or other hashed keys
  kTooMany,   // left out: more boosts than kSuperBoostMaxWorlds are for its pages
  kRun,
};

SuperBoostScriptState SuperBoostScriptStateOf(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate);
// One sentence for the popover and Settings; empty for kNone.
std::string SuperBoostScriptStatusText(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate);

// What a click on the switch would record; none when there is no script to approve (none, one that cannot be used, or a boost that did not load).
std::optional<SuperBoostScriptApproval> SuperBoostApprovalFor(const SuperBoostEntry& entry);
// Whether the switch shows on: the record fits what was read. It does not say the script runs (SuperBoostScriptStateOf does).
bool SuperBoostScriptSwitchOn(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate);
// What a row of the switch was drawn from. A click carries it, and is refused when the boost is not that any more.
std::string SuperBoostScriptSeen(const SuperBoostEntry& entry);
// Why the switch cannot be turned on, as one sentence; empty when it can. Turning it off is always possible.
std::string SuperBoostScriptBlock(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate);
// What turning it on allows: where the script runs and what it may do.
std::string SuperBoostScriptSummary(const config::BoostFile& file);

// Whether a read of the boost saw another script or other hashed keys than were approved. The record is then removed, so the script stays off also when the old
// bytes come back. A file that could not be read says nothing.
bool SuperBoostApprovalOutdated(const SuperBoostEntry& entry, const SuperBoostScriptApproval& approval);

// The id of the user script world of a boost's script: the boost's id, "/", and a value that stands for what was approved. A document that ran an earlier version is
// in a world that no call is answered for.
std::string SuperBoostWorldId(std::string_view boost_id, const SuperBoostScriptApproval& approval);
std::string_view SuperBoostWorldBoost(std::string_view world_id);  // the boost's id
// Whether `world_id` is that of an earlier version of a boost whose script is on.
bool SuperBoostWorldIsOld(const SuperBoostSnapshot& snapshot, const SuperBoostScriptGate& gate, std::string_view world_id);

// The record for a boost that was approved as code from elsewhere, from the very bytes that were approved. None without a script, or when they do not read.
std::optional<SuperBoostScriptApproval> SuperBoostApprovalFromFiles(const std::string& id, const std::optional<std::string>& toml, const std::optional<std::string>& script,
                                                                    config::Os os, config::BoostSuffixCheck is_public_suffix);

// ---- What runs ----

struct SuperBoostScriptRun {
  SuperBoostScriptRun();
  SuperBoostScriptRun(const SuperBoostScriptRun&);
  SuperBoostScriptRun& operator=(const SuperBoostScriptRun&);
  SuperBoostScriptRun(SuperBoostScriptRun&&);
  SuperBoostScriptRun& operator=(SuperBoostScriptRun&&);
  ~SuperBoostScriptRun();

  std::string boost_id;
  SuperBoostUserScript script;  // the form (superboost_plan.h)
  std::string shim;             // goes before the code, in the same world; empty in the page's own world, which gets no `crescent` object
  std::string code;             // the approved bytes
  bool registered = false;      // Chromium is given it; else the browser puts it on each document (SuperBoostIsRegistered)
};
// The scripts that are in state kRun, in the order of the boosts.
std::vector<SuperBoostScriptRun> PlanSuperBoostScripts(const SuperBoostSnapshot& snapshot, const SuperBoostScriptGate& gate);
// Whether this boost's script runs on a frame at this address: state kRun, the frame is the top one or the boost says all frames, and the page is one it is for
// (config::BoostMatchesPage: sites, `paths`, `exclude`, never the Chrome Web Store).
bool SuperBoostScriptRunsAt(const SuperBoostEntry& entry, const SuperBoostScriptGate& gate, std::string_view scheme, std::string_view host,
                            std::string_view path_and_query, bool main_frame);
// The permissions a call from the world `world_id`, in a frame at this address, has: that boost's own and no other's. None (the call is refused) for a boost that
// does not run there, for a world of an earlier version, and for one in the page's own world, which has no way to call.
std::optional<std::vector<std::string>> SuperBoostPermissionsAt(const SuperBoostSnapshot& snapshot, const SuperBoostScriptGate& gate, std::string_view world_id,
                                                                std::string_view scheme, std::string_view host, std::string_view path_and_query, bool main_frame);

// ---- Commands and keys ----

struct SuperBoostCommandRow {
  SuperBoostCommandRow();
  SuperBoostCommandRow(const SuperBoostCommandRow&);
  SuperBoostCommandRow& operator=(const SuperBoostCommandRow&);
  SuperBoostCommandRow(SuperBoostCommandRow&&);
  SuperBoostCommandRow& operator=(SuperBoostCommandRow&&);
  ~SuperBoostCommandRow();

  std::string id;  // config::BoostCommandId
  std::string boost_id;
  std::string world_id;
  std::string name;
  std::string title;
  std::string boost_name;
};
// The commands there are while this page is in front: those of the boosts whose script runs in its top frame, in a world of its own.
std::vector<SuperBoostCommandRow> SuperBoostCommandsAt(const SuperBoostSnapshot& snapshot, const SuperBoostScriptGate& gate, std::string_view scheme,
                                                       std::string_view host, std::string_view path_and_query);

struct SuperBoostDefaultKey {
  std::vector<std::string> command_ids;  // every command that asks for the chord, in the order of the boosts
  config::KeyChord chord;
  bool operator==(const SuperBoostDefaultKey&) const = default;
};
// The keys the boosts ask for, of boosts that are on and have a script in a world of their own. Several may ask for one chord: it runs the one of them that is there on
// the page, and none where two are (SuperBoostPickCommand). Whether a key is free of the browser's own and of keybindings.toml is config::DefaultKeyIsFree's to say.
// They do not depend on the Profile's record, so every Profile has the same ones. The page gets such a key first (settings_shortcuts.cc).
std::vector<SuperBoostDefaultKey> SuperBoostDefaultKeys(const SuperBoostSnapshot& snapshot);
// `target` is what a key runs: one command id, or several with a space between. The one of them that is among `rows`; empty when none or more than one is.
std::string SuperBoostPickCommand(std::string_view target, const std::vector<SuperBoostCommandRow>& rows);

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_SCRIPT_POLICY_H_
