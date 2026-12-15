// Copyright 2026 Crescent Authors. MIT License.
// The Hub fills a Profile folder that was made for another computer's Profile (mac_sync_policy.h: a held pending pair), and repairs an empty copy an earlier build published under a minted id.
// Pure: no browser, no windows. The host (phone_sync.cc) does the writes this names, in this order, and does not let the folder publish until the library is on disk and the record is seeded.
//
// A windowless Profile cannot take an apply round today (phone_sync_apply.cc: Places() only sees a normal window; ApplyRoundMayRun refuses a snapshot that covers nothing; CreatePin with no window
// would report the pin made and write nothing). Pins of a Profile with no window are not in what it publishes (phone_sync_collect.h: a listed Profile that is not covered contributes its Spaces
// only), and the publisher does not trash what it does not speak for (publisher.h: covered). So the host writes the Hub Profile's Spaces and folders into the registry first, seeds the record the
// way a client links (LinkBaseline: nodes both sides have are not created again and not removed), and only then lets the folder publish. Pins wait for the first apply round that covers the Profile,
// which runs before that round's send (phone_sync.cc: ApplyCoverage). The host never opens a window.
//
// A folder the Hub already published under a minted id is repaired only when that id's tree is still just the made-up Home (no pin, folder or Today tab, including a phone's) and the folder's own
// library is empty. Anything else is left alone. Match is by the id a retired client folder recorded, never by name.
//
// The write is recorded before it is made: the job moves to kWriting with the exact Space and folder ids it is about to write, and only then does the host touch the registry. A crash after the
// registry is on disk and before the job advances resumes at kWriting, finds a library that is a subset of the plan (ClassifyLibrary: kOurs) and finishes it; it is never rolled back to the minted id,
// which would let the folder publish X's Spaces under it. A library the plan did not produce rolls back; one that mixes the plan's ids with others, or whose pins cannot be counted, stays held.
//
// Second review (PR #361): the first send after a link sends no change of X's name, emoji or theme (AdoptProfileText marks X's record entry as just taken from the Hub, and the write step gives the
// folder X's name and emoji); a Preferences file that cannot be read blocks nothing unless a step needs it (ActionNeedsClaims); the repair does not hang on profiles.json alone
// (CollectedUnderMinted); the minted id is looked at again and recorded as gone before it is deleted, and once the record has forgotten it that is final (kMintedForgotten, NextForgetStep); a step
// that was running when the Hub stopped or moved does nothing (GateStep, WriteStateIfPresent); a rollback gives the folder its old id back at every phase (IdAfterRollback).
//
// Follow-up: the seed gives X's record entry the browser's form of the Hub's text, read at the seed from the folder (SeedBrowserText), not the plain mark (AdoptProfileText): a rename on either side after
// the write step still syncs.
#ifndef CRESCENT_HUB_LINK_POLICY_H_
#define CRESCENT_HUB_LINK_POLICY_H_

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/file_enumerator.h"
#include "base/files/important_file_writer.h"
#include "base/hash/sha1.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "crescent/held_folders.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/profile_node_name.h"
#include <native/core/sync/publisher.h>

namespace crescent::hub_link {

inline constexpr char kStateFile[] = "hub-link.json";  // the Hub's own folder: the repair and the link, so a crash resumes the step it names
inline constexpr char kMadeUpHomePrefix[] = "home-";    // phone_sync_collect.cc: MadeUpHomeId (the smoke checks the two agree)

// Where one link is. The host does the step, then advances. It does not skip.
enum class Phase {
  kNone = 0,        // not started
  kHeld,            // the folder is excluded, so it cannot publish
  kPref,            // its crescent.profile_id is the Hub Profile's id
  kWriting,         // the Space and folder ids about to be written are on record (Job::planned_*); the registry may or may not be written yet
  kWritten,         // its Spaces and folders are the Hub Profile's, and the id bindings are on disk
  kSeeded,          // the record was seeded (LinkBaseline), so the next send neither adds a made-up Home nor drops the Hub's Spaces
  kLinked,          // it is in profiles.json under the Hub Profile's id, and no longer held: it may publish
  kMintedGone,      // the minted id was looked at again and is to be deleted (recorded BEFORE the deleted list and the record are touched). A pending link that had no minted id ends at kLinked.
  kMintedKept,      // the minted id gained a pin, folder or Today tab before it was forgotten: it is left as it is, the folder stays linked to the Hub Profile, and nothing is retried
  kMintedForgotten, // the record has forgotten the minted id (it is marked deleted there, or the Hub no longer has it live): final, never run again at a start
};
enum class Action {
  kNone,           // nothing to do (done, or waiting)
  kHold,           // exclude the folder
  kSetPref,        // give it the Hub Profile's id
  kPlanLibrary,    // record which Space and folder ids will be written (nothing is written)
  kWriteLibrary,   // write Spaces, folders and id bindings (the ids are on record)
  kSeed,           // LinkBaseline
  kLink,           // profiles.json, drop the hold
  kForgetMinted,   // look at the minted id's tree again and record that it is to be deleted (kMintedGone), then it goes through the deleted-Profile path
  kFinishForget,   // the minted id is recorded as gone: see to it that the record forgot it (NextForgetStep), then record kMintedForgotten
  kKeepMinted,     // the minted id was touched since the repair began: leave it (MintedAction)
  kRollback,       // the Hub Profile is no longer live and nothing of it was written: put the old id back and drop the job
};

struct Job {
  std::string folder, remote, minted, previous_id;  // minted and previous_id are "" when this is a pending link, not a repair
  Phase phase = Phase::kNone;
  // The ids in the folder's own files (raw ids) of every Space and folder the write may have put there. Sorted, without repeats. Empty until kWriting.
  std::vector<std::string> planned_spaces, planned_folders;
  bool operator==(const Job&) const = default;
};
struct State {
  std::vector<Job> jobs;
  bool operator==(const State&) const = default;
  const Job* Find(const std::string& folder) const {
    for (const Job& job : jobs) {
      if (job.folder == folder) return &job;
    }
    return nullptr;
  }
};

// One node of the Hub's tree, as the host read it. `name` and `icon` are the meta group's ("" when it has none).
struct TreeNode {
  std::string id, type, parent, pos, name, icon, held_device;
};

// What the folder's own library is, from its Preferences. `known` false: the file is not a Preferences document (fail closed).
struct LocalLibrary {
  bool known = false;
  std::string id;
  int spaces = 0, folders = 0;
  int imports = 0;  // pages an import brought and has not made into pins yet (crescent.imported_library: nodes)
};
inline int ImportedNodes(const base::DictValue& library) {
  const base::ListValue* nodes = library.FindList("nodes");
  return nodes ? static_cast<int>(nodes->size()) : 0;
}
inline LocalLibrary ReadLocalLibrary(std::string_view preferences) {
  LocalLibrary out;
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(preferences, base::JSON_PARSE_RFC);
  if (!parsed) return out;
  out.known = true;
  if (const std::string* id = parsed->FindStringByDottedPath("crescent.profile_id")) out.id = *id;
  if (const base::DictValue* registry = parsed->FindDictByDottedPath("crescent.workspace_registry")) {
    if (const base::ListValue* spaces = registry->FindList("spaces")) out.spaces = static_cast<int>(spaces->size());
  }
  if (const base::DictValue* folders = parsed->FindDictByDottedPath("crescent.sidebar_folders")) {
    if (const base::ListValue* list = folders->FindList("folders")) out.folders = static_cast<int>(list->size());
  }
  if (const base::DictValue* imported = parsed->FindDictByDottedPath("crescent.imported_library")) out.imports = ImportedNodes(*imported);
  return out;
}

// The name and icon a Hub node's meta group carries.
inline void ReadMeta(std::string_view meta, std::string* name, std::string* icon) {
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(meta, base::JSON_PARSE_RFC);
  if (!parsed) return;
  if (const std::string* found = parsed->FindString("name")) *name = *found;
  if (const std::string* found = parsed->FindString("icon")) *icon = *found;
}

inline std::string MadeUpHomeId(const std::string& profile) { return std::string(kMadeUpHomePrefix) + profile; }

// The Profile a node sits in, walking parents (a Favorite's "fav:" and a Today's "today:" count as their Profile or Space). "" when it cannot be told.
inline std::string ProfileOf(const std::string& id, const std::map<std::string, TreeNode>& tree) {
  std::string at = id;
  for (size_t step = 0; step <= tree.size() + 1; ++step) {
    const auto found = tree.find(at);
    if (found == tree.end()) return std::string();
    if (found->second.type == "profile") return at;
    std::string parent = found->second.parent;
    for (const char* prefix : {"fav:", "today:", "archive:"}) {
      const std::string p(prefix);
      if (parent.compare(0, p.size(), p) == 0) parent = parent.substr(p.size());
    }
    at = parent;
  }
  return std::string();
}

inline bool RemoteIsLive(const std::string& remote, const std::map<std::string, TreeNode>& tree) {
  const auto found = tree.find(remote);
  return found != tree.end() && found->second.type == "profile" && found->second.parent == "root";
}

// The minted id's tree is untouched: nothing but the Profile and, at most, the one made-up Home. A pin, a folder, another Space, or a Today tab (a phone's included: it is a tab, or a node a device holds) is not.
inline bool MintedSubtreeUntouched(const std::string& minted, const std::map<std::string, TreeNode>& tree) {
  if (!RemoteIsLive(minted, tree)) return false;
  const std::string home = MadeUpHomeId(minted);
  bool saw_home = false;
  for (const auto& [id, node] : tree) {
    if (id == minted) continue;
    if (ProfileOf(id, tree) != minted && !(node.parent == "today:" + home || node.parent == "today:" + minted)) continue;
    if (node.type == "tab" || !node.held_device.empty()) return false;
    if (node.type == "pin" || node.type == "folder") return false;
    if (node.type == "space") {
      if (id != home || node.parent != minted || saw_home) return false;
      saw_home = true;
      continue;
    }
    if (node.type != "profile") return false;
  }
  return true;
}

// The browser's own id for a Hub node, stable across a retry (the same rule NodeIds::Adopt uses for an id that is not already "<profile>_<uuid>").
inline std::string RawFor(const std::string& profile, const std::string& hub_id) {
  const std::string prefix = profile + "_";
  if (hub_id.size() > prefix.size() && hub_id.compare(0, prefix.size(), prefix) == 0) {
    const std::string raw = hub_id.substr(prefix.size());
    if (base::Uuid::ParseLowercase(raw).is_valid()) return raw;
  }
  if (base::Uuid::ParseLowercase(hub_id).is_valid()) return hub_id;
  const std::string hex = base::ToLowerASCII(base::HexEncode(base::SHA1HashString("crescent/phone-sync/" + profile + "/" + hub_id + "#0")));
  std::string shaped = hex;
  if (shaped.size() >= 32) {
    shaped[12] = '5';
    shaped[16] = '8';
    return shaped.substr(0, 8) + "-" + shaped.substr(8, 4) + "-" + shaped.substr(12, 4) + "-" + shaped.substr(16, 4) + "-" + shaped.substr(20, 12);
  }
  return std::string();
}

// A Space or folder the host writes. `raw` is the id in the Profile's own files; `hub_id` is the node on the Hub; `parent_raw` is the Space or folder it sits in ("" for a Space).
struct LibraryNode {
  std::string hub_id, raw, parent_hub, parent_raw, space_raw, type, name, icon;  // space_raw: the Space it is in (a Space's own raw)
  bool operator==(const LibraryNode&) const = default;
};
struct Binding {
  std::string raw, hub_id;  // NodeIds::Keep, when the browser's own id of `raw` would not already be `hub_id`
  bool operator==(const Binding&) const = default;
};
struct LibraryPlan {
  bool ok = false;
  std::vector<LibraryNode> nodes;
  std::vector<Binding> bindings;
  int spaces = 0, folders = 0;
  int skipped = 0;  // folders of the Profile that cannot be placed (their parent is not a live Space or folder of it: a Favorites list, the Archive, a folder that is gone); the apply does not place them either
  bool operator==(const LibraryPlan&) const = default;
};

// A name the registry will keep (the browser's own check, without its Unicode trim: the host still runs NormalizeSpaceName before it writes).
inline bool PlainName(const std::string& name) {
  if (name.empty() || name.size() > 256 || !base::IsStringUTF8(name)) return false;
  if (name.front() == ' ' || name.back() == ' ') return false;
  for (const char c : name) {
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return false;
  }
  return true;
}

// Every live Space of `remote`, then every live folder whose parent is one of those (or a folder already placed), in the Hub's order (pos, then id). Fails closed (ok false, nothing to write) when a
// Space or folder that can be placed cannot be named: a partial library would publish fewer Spaces than the Hub has. A folder that cannot be placed (its parent is a Favorites list, the Archive, or
// is not a live Space or folder of this Profile) is skipped and counted, as phone_sync_apply.cc leaves it unplaced, and the rest of the plan stands; the pins under it arrive through the normal apply.
// The plan does not invent a Home, and does not take the Hub's pristine Home for a Space (IsPristineHome); a Home somebody renamed, gave an icon or put something in is one of the Spaces and is bound.
// The applier's rule (native/core/sync/apply.h: IsPristineHome), on this file's nodes: a "home-<profile>" named Home, with no icon and nothing in it, under it in Today or in its Archive, is a Home an older build made up
// for a Profile with no Space: never bound to a Space of the browser and never made one. (The theme is not in a TreeNode; a Home somebody gave a theme has its theme only: that is the one thing this cannot see.)
inline bool IsPristineHome(const std::string& id, const std::map<std::string, TreeNode>& tree) {
  const auto found = tree.find(id);
  if (found == tree.end() || found->second.type != "space" || found->second.name != "Home" || !found->second.icon.empty()) return false;
  for (const auto& [other, node] : tree) {
    if (node.parent == id || node.parent == "today:" + id || node.parent == "archive:" + id) return false;
  }
  return true;
}

inline LibraryPlan PlanLibrary(const std::string& remote, const std::map<std::string, TreeNode>& tree) {
  LibraryPlan plan;
  if (!RemoteIsLive(remote, tree)) return plan;
  std::vector<const TreeNode*> spaces, folders;
  for (const auto& [id, node] : tree) {
    if (node.type == "space" && node.parent == remote && !(id == MadeUpHomeId(remote) && IsPristineHome(id, tree))) spaces.push_back(&node);
    else if (node.type == "folder" && ProfileOf(id, tree) == remote) folders.push_back(&node);
  }
  auto by_pos = [](const TreeNode* a, const TreeNode* b) { return std::make_pair(a->pos, a->id) < std::make_pair(b->pos, b->id); };
  std::sort(spaces.begin(), spaces.end(), by_pos);
  std::sort(folders.begin(), folders.end(), by_pos);
  std::map<std::string, std::string> raw_of, space_of;
  auto add = [&](const TreeNode* node, const std::string& parent_hub, const std::string& parent_raw, const std::string& space_raw, const char* fallback) {
    LibraryNode one;
    one.hub_id = node->id;
    one.raw = RawFor(remote, node->id);
    one.parent_hub = parent_hub;
    one.parent_raw = parent_raw;
    one.space_raw = node->type == "space" ? one.raw : space_raw;
    one.type = node->type;
    one.name = PlainName(node->name) ? node->name : fallback;
    one.icon = node->icon;
    if (one.raw.empty() || !base::Uuid::ParseLowercase(one.raw).is_valid() || !PlainName(one.name)) return false;
    if (one.type == "folder" && (one.space_raw.empty() || !base::Uuid::ParseLowercase(one.space_raw).is_valid())) return false;
    if (remote + "_" + one.raw != one.hub_id) plan.bindings.push_back({one.raw, one.hub_id});
    raw_of[one.hub_id] = one.raw;
    space_of[one.hub_id] = one.space_raw;
    plan.nodes.push_back(std::move(one));
    return true;
  };
  for (const TreeNode* space : spaces) {
    if (!add(space, remote, std::string(), std::string(), "Home")) return LibraryPlan();
    ++plan.spaces;
  }
  std::set<std::string> placed;
  for (const TreeNode* space : spaces) placed.insert(space->id);
  bool progressed = true;
  while (progressed) {
    progressed = false;
    for (const TreeNode* folder : folders) {
      if (placed.contains(folder->id) || !placed.contains(folder->parent)) continue;
      const auto parent = raw_of.find(folder->parent);
      const auto space = space_of.find(folder->parent);
      const bool parent_is_space = std::any_of(spaces.begin(), spaces.end(), [&](const TreeNode* space_node) { return space_node->id == folder->parent; });
      if (parent == raw_of.end() || space == space_of.end() || !add(folder, folder->parent, parent_is_space ? std::string() : parent->second, space->second, "Folder")) return LibraryPlan();
      placed.insert(folder->id);
      ++plan.folders;
      progressed = true;
    }
  }
  for (const TreeNode* folder : folders) {
    if (!placed.contains(folder->id)) ++plan.skipped;  // a parent that is not a live Space or folder of this Profile
  }
  plan.ok = true;
  return plan;
}

// Records the Space and folder ids `plan` would write, together with those already on record (a plan made again after a crash can have more nodes than the one that was recorded, and every id
// that may be on disk must be on record before it is written). True when the record changed.
inline bool RecordPlan(Job* job, const LibraryPlan& plan) {
  std::set<std::string> spaces(job->planned_spaces.begin(), job->planned_spaces.end());
  std::set<std::string> folders(job->planned_folders.begin(), job->planned_folders.end());
  for (const LibraryNode& node : plan.nodes) (node.type == "space" ? spaces : folders).insert(node.raw);
  const std::vector<std::string> next_spaces(spaces.begin(), spaces.end());
  const std::vector<std::string> next_folders(folders.begin(), folders.end());
  const bool changed = next_spaces != job->planned_spaces || next_folders != job->planned_folders;
  job->planned_spaces = next_spaces;
  job->planned_folders = next_folders;
  return changed;
}

// What the folder's own files hold, as the host read them. Ids are the raw ids in the Profile's registry and sidebar folders.
struct FoundLibrary {
  std::set<std::string> spaces, folders;
  bool pins_known = false;  // the pins could be counted (see Facts::pins_known)
  int pins = 0, imports = 0;
};
inline void ReadLibraryIds(const base::DictValue& registry, const base::DictValue& sidebar, FoundLibrary* found) {
  if (const base::ListValue* spaces = registry.FindList("spaces")) {
    for (const base::Value& one : *spaces) {
      const base::DictValue* dict = one.GetIfDict();
      const std::string* id = dict ? dict->FindString("id") : nullptr;
      found->spaces.insert(id ? *id : std::string());  // an entry without an id still counts as something there
    }
  }
  if (const base::ListValue* folders = sidebar.FindList("folders")) {
    for (const base::Value& one : *folders) {
      const base::DictValue* dict = one.GetIfDict();
      const std::string* id = dict ? dict->FindString("id") : nullptr;
      found->folders.insert(id ? *id : std::string());
    }
  }
}

enum class LibraryKind {
  kEmpty,    // nothing there, and the pins are known to be none: the plan may be written
  kOurs,     // every Space and folder there is one the plan names (a write that was cut short, or finished): write it again, the same
  kForeign,  // something there that the plan did not produce, and none of the plan's ids: the write was never begun. Roll back.
  kMixed,    // the plan's ids and others: not told apart from a library written from the Hub Profile with something added. Stay held.
  kUnknown,  // no Space or folder, and the pins cannot be counted: treated as something having appeared. Roll back.
};
inline LibraryKind ClassifyLibrary(const Job& job, const FoundLibrary& found) {
  if (found.spaces.empty() && found.folders.empty()) {
    if (!found.pins_known) return LibraryKind::kUnknown;
    return found.pins > 0 || found.imports > 0 ? LibraryKind::kForeign : LibraryKind::kEmpty;
  }
  const std::set<std::string> spaces(job.planned_spaces.begin(), job.planned_spaces.end());
  const std::set<std::string> folders(job.planned_folders.begin(), job.planned_folders.end());
  size_t ours = 0, others = 0;
  for (const std::string& id : found.spaces) (spaces.contains(id) ? ours : others)++;
  for (const std::string& id : found.folders) (folders.contains(id) ? ours : others)++;
  if (others == 0) return LibraryKind::kOurs;
  return ours == 0 ? LibraryKind::kForeign : LibraryKind::kMixed;
}

// Pins that could be on disk for a folder that has no window and no kept list of pins in this run: the browser's session files (Sessions/, or the older files beside Preferences). A Profile that never
// had a window has none of these, and has no pins; one that has them may have pins that cannot be read without opening it. Blocks.
inline bool SessionMayHoldPins(const base::FilePath& folder_dir) {
  base::FileEnumerator sessions(folder_dir.AppendASCII("Sessions"), /*recursive=*/false, base::FileEnumerator::FILES);
  if (!sessions.Next().empty()) return true;
  for (const char* name : {"Current Session", "Current Tabs", "Last Session", "Last Tabs"}) {
    if (base::PathExists(folder_dir.AppendASCII(name))) return true;
  }
  return false;
}

// What to do with the minted id once the folder is linked: forget it (the ordinary gone path), or keep it because a pin, folder, another Space or a Today tab (a phone's included) has been added
// to it since the repair began. A minted id the Hub no longer has at all has nothing to protect.
inline Action MintedAction(const Job& job, const std::map<std::string, TreeNode>& tree) {
  if (job.minted.empty()) return Action::kNone;
  if (!tree.contains(job.minted) || MintedSubtreeUntouched(job.minted, tree)) return Action::kForgetMinted;
  return Action::kKeepMinted;
}

// Whether the folder may be published. False until the link step: the library is on disk and the record is seeded before that, and the hold is what stops the publish.
inline bool MayPublish(Phase phase) { return phase == Phase::kLinked || phase == Phase::kMintedGone || phase == Phase::kMintedKept || phase == Phase::kMintedForgotten; }

inline const char* PhaseName(Phase phase) {
  switch (phase) {
    case Phase::kNone: return "none";
    case Phase::kHeld: return "held";
    case Phase::kPref: return "pref";
    case Phase::kWriting: return "writing";
    case Phase::kWritten: return "written";
    case Phase::kSeeded: return "seeded";
    case Phase::kLinked: return "linked";
    case Phase::kMintedGone: return "minted-gone";
    case Phase::kMintedKept: return "minted-kept";
    case Phase::kMintedForgotten: return "minted-forgotten";
  }
  return "none";
}
inline std::optional<Phase> PhaseOf(std::string_view name) {
  for (Phase phase : {Phase::kNone, Phase::kHeld, Phase::kPref, Phase::kWriting, Phase::kWritten, Phase::kSeeded, Phase::kLinked, Phase::kMintedGone, Phase::kMintedKept, Phase::kMintedForgotten}) {
    if (name == PhaseName(phase)) return phase;
  }
  return std::nullopt;
}

// What the host does next. `remote_live` false before the library is planned rolls the job back (the old id returns, and the folder stays as it was). From kWriting on, the folder stays held until
// the Hub Profile is live again: a half-written link is never published. The record must be readable to seed it; until then the folder stays held.
inline Action Next(const Job& job, bool remote_live, bool record_readable) {
  if (job.folder.empty() || job.remote.empty() || job.phase == Phase::kMintedKept || job.phase == Phase::kMintedForgotten) return Action::kNone;
  if (job.phase == Phase::kMintedGone) return job.minted.empty() ? Action::kNone : Action::kFinishForget;
  if (job.phase == Phase::kLinked) return job.minted.empty() ? Action::kNone : Action::kForgetMinted;
  if (!remote_live && (job.phase == Phase::kNone || job.phase == Phase::kHeld || job.phase == Phase::kPref)) return job.phase == Phase::kNone ? Action::kNone : Action::kRollback;
  if (!remote_live) return Action::kNone;
  switch (job.phase) {
    case Phase::kNone: return Action::kHold;
    case Phase::kHeld: return Action::kSetPref;
    case Phase::kPref: return Action::kPlanLibrary;
    case Phase::kWriting: return Action::kWriteLibrary;  // the Hub Profile gone at this point is not a rollback (above): the registry may already hold the plan, so the folder stays held
    case Phase::kWritten: return record_readable ? Action::kSeed : Action::kNone;
    case Phase::kSeeded: return Action::kLink;
    default: return Action::kNone;
  }
}

// The job after `action` succeeded. Unchanged when `action` is not the one Next would ask for (a retry does not skip).
inline Job Advance(const Job& job, Action action, bool remote_live, bool record_readable) {
  const Action expected = Next(job, remote_live, record_readable);
  if (expected != action && !(action == Action::kKeepMinted && (expected == Action::kForgetMinted || expected == Action::kFinishForget))) return job;  // keeping the minted id stands in for forgetting it, before or after it was recorded as gone (if the deleted list does not have it yet)
  Job next = job;
  switch (action) {
    case Action::kHold: next.phase = Phase::kHeld; break;
    case Action::kSetPref: next.phase = Phase::kPref; break;
    case Action::kPlanLibrary: next.phase = Phase::kWriting; break;
    case Action::kWriteLibrary: next.phase = Phase::kWritten; break;
    case Action::kSeed: next.phase = Phase::kSeeded; break;
    case Action::kLink: next.phase = Phase::kLinked; break;
    case Action::kForgetMinted: next.phase = Phase::kMintedGone; break;
    case Action::kKeepMinted: next.phase = Phase::kMintedKept; break;
    case Action::kFinishForget: next.phase = Phase::kMintedForgotten; break;
    case Action::kRollback: next.phase = Phase::kNone; break;
    case Action::kNone: break;
  }
  return next;
}

// A deletion of the minted id excludes the folder only while the folder still holds that id (FoldersHoldingDeletedIds reads the id the folder claims now). Once the pref is the Hub Profile's id,
// the folder is not the deleted Profile, and ExistenceOf says the deleted one is gone.
inline bool MintedDeletionExcludesFolder(const std::string& current_id, const std::string& minted, bool minted_is_deleted) {
  return minted_is_deleted && !minted.empty() && current_id == minted;
}


// ---- Second review (PR #361) ----

// The first send after a link must not change X's name, emoji or theme. The Hub's collector lists the folder under the folder's own name and emoji and has no theme, while the record entry the
// link seeds for X holds the Hub's text (publisher.cc: LinkBaseline), so the plain first send would write the folder's text over X's (a setMeta without the emoji and theme: checked against the
// core, link_test-style). The core's own mark for "the browser has just taken this from the Hub" (Published::Entry::adopt, 1 = its text) says the browser's form of it is what the browser has, and
// sends nothing for it; a later rename on this computer is then sent as the name alone, over the Hub's emoji and theme. Applies only to X's own Profile entry, only while the record has no form of
// the browser's for it yet. Returns `record_text` unchanged (byte for byte) when there is nothing to mark.
inline std::string AdoptProfileText(const std::string& record_text, const std::string& remote) {
  crescent::sync::Published record = crescent::sync::Published::Parse(record_text);
  const auto found = record.entries.find(remote);
  if (found == record.entries.end() || found->second.type != "profile" || found->second.gone_at != 0) return record_text;
  crescent::sync::Published::Entry& entry = found->second;
  if ((entry.adopt & 1) != 0 || !entry.seen_meta.empty()) return record_text;
  entry.adopt |= 1;
  return record.Serialize();
}

// The seed's own form of the same mark (follow-up to #361). AdoptProfileText leaves it to the first plan that settles X to decide what the browser's form is, so a rename made on this computer between
// the link and that plan became the form and was never sent, and a name that a phone changed between the write step and the seed was taken for the form of the folder's old one (the apply round
// then saw no difference and this computer kept the old name for good). Here the form is read at the seed from what the folder has NOW, which the host has just made the Hub's (the write step, run
// again at the seed), by the core's own AdoptBrowserForms over a snapshot of the folder's name and emoji: X's entry gets `seen_meta` = that form (the Hub's text without its theme, when the folder has
// none), `adopt` cleared. Then the first send sees the browser's text as the form it was given and sends nothing, a rename after the link is a change from it (sent as the name alone, over the Hub's
// emoji and theme), and the theme is never sent as removed (SettleGroup merges a change over the Hub's text field by field). The same entries are left alone as AdoptProfileText leaves them. If the
// core does not settle it (it should: X is in the snapshot) the plain mark is what the entry gets, as before. Returns `record_text` byte for byte when there is nothing to mark.
// `name` and `icon` are the Profile's form as the COLLECTOR reports it (phone_sync_collector.h: CollectedProfileForm: the same name source, the same stand-in for a blank name, the same emoji
// pref), not a pref the host reads for itself: the two can differ where nothing was written (a name the browser's default-name migration changed, a name the attributes storage keeps), and the
// first send, which is the collector's, would then put its name over X's.
// A rename made on this computer between the write step and the seed is NOT kept: the host writes the Hub's text into the folder again at the seed (the text is written a second time, so
// a phone's rename is taken), and what this computer typed in between is replaced by the Hub's name there. Only a rename after the seed is sent.
inline std::string SeedBrowserText(const std::string& record_text, const std::string& remote, const std::string& name, const std::string& icon) {
  crescent::sync::Published record = crescent::sync::Published::Parse(record_text);
  const auto found = record.entries.find(remote);
  if (found == record.entries.end() || found->second.type != "profile" || found->second.gone_at != 0) return record_text;
  if ((found->second.adopt & 1) != 0 || !found->second.seen_meta.empty()) return record_text;
  crescent::sync::PublishSnapshot now;
  now.covered.insert(remote);
  crescent::sync::PublishNode node;
  node.id = remote;
  node.type = "profile";
  node.parent = "root";
  node.name = crescent::phone_sync::ProfileNodeName(name);  // (the collector's own stand-in for a Profile with no name, blank ones included)
  node.icon = icon;
  now.nodes.push_back(std::move(node));
  found->second.adopt |= 1;
  const crescent::sync::Published settled = crescent::sync::AdoptBrowserForms(now, record);
  const auto after = settled.entries.find(remote);
  if (after != settled.entries.end() && after->second.adopt == 0) return settled.Serialize();
  return record.Serialize();  // not settled: the plain mark (adopt = 1) stays
}

// The name and emoji the Hub has for the Profile, which the write step gives the folder so that what the browser collects of it is the Hub Profile's own text. `name` empty: nothing to write.
struct ProfileText {
  std::string name, icon;
};
inline ProfileText TextToWrite(std::string_view hub_meta) {
  ProfileText out;
  ReadMeta(hub_meta, &out.name, &out.icon);
  if (!PlainName(out.name)) out.name.clear();
  return out;
}

// Whether this folder is the one the Hub published under the minted id. profiles.json says so when it names the folder for the id; it does not have to: a folder whose own id is the minted one, while the
// Hub has that Profile live and no other folder is recorded for it or claims it, is the copy that was published (the Hub's own claims are the folder's Preferences, read from disk).
inline bool CollectedUnderMinted(const std::string& folder, const std::string& current_id, const std::string& minted, const std::string& recorded_folder, bool minted_live, bool claimed_by_other) {
  if (folder.empty() || minted.empty()) return false;
  if (!recorded_folder.empty() && recorded_folder != folder) return false;
  if (recorded_folder == folder) return true;
  return current_id == minted && minted_live && !claimed_by_other;
}

// Reading a folder's Preferences that could not be read yet (ProfileClaims::unknown) is needed by the steps that start to give a folder a Hub Profile's id, and by nothing else: the later steps
// do not look at who claims the id. A look that has nothing to do, or only later steps, must not be held up by a file that cannot be read (that blocked every send of the Hub).
inline bool ActionNeedsClaims(Action action) { return action == Action::kHold || action == Action::kSetPref; }
inline bool ClaimsBlockStep(bool has_unknown_claims, Action action) { return has_unknown_claims && ActionNeedsClaims(action); }

// A job at kWritten with a record that cannot be read waits for the record: it is looked at again in half a minute, not at the hourly look.
inline bool WaitsForRecord(const Job& job, bool remote_live, bool record_readable) { return job.phase == Phase::kWritten && remote_live && !record_readable; }

// The id a folder is given back when the job is rolled back, or nullopt for none to give back (the folder does not hold the Hub Profile's id, or already held it before the job began). "" is no id at
// all: the folder had none when the job began, and a held pending folder that keeps the Hub Profile's id while no job holds it would publish X's id with no library.
inline std::optional<std::string> IdAfterRollback(const Job& job, const std::string& current_id) {
  if (current_id != job.remote || job.previous_id == job.remote) return std::nullopt;
  return job.previous_id;
}

// What to do about a minted id that is recorded as gone (kMintedGone), at a look.
enum class ForgetStep {
  kWait,  // the record cannot be read, or the delete and forget were already asked for in this start: look again later
  kRun,   // put the id on the deleted list and forget it in the record (once per start)
  kDone,  // the record has forgotten it: record kMintedForgotten, and never do any of it again
};
// "Forgotten": the Hub no longer has the minted Profile live (purged, or never there), or the record has it marked as deleted (ForgetDeletedProfile). A record entry that is gone after a purge is not
// forgotten again: running the forget on an id the record has dropped would write a new mark for a Profile that has been purged.
inline bool MintedForgotten(const std::string& minted, const std::map<std::string, TreeNode>& tree, const std::string& record_text) {
  if (minted.empty() || !RemoteIsLive(minted, tree)) return true;
  const crescent::sync::Published record = crescent::sync::Published::Parse(record_text);
  const auto found = record.entries.find(minted);
  return found != record.entries.end() && found->second.deleted_profile;
}
inline ForgetStep NextForgetStep(const Job& job, const std::map<std::string, TreeNode>& tree, const std::string& record_text, bool record_readable, bool asked_in_this_start) {
  if (job.phase != Phase::kMintedGone || job.minted.empty()) return ForgetStep::kWait;
  if (!record_readable) return ForgetStep::kWait;
  if (MintedForgotten(job.minted, tree, record_text)) return ForgetStep::kDone;
  return asked_in_this_start ? ForgetStep::kWait : ForgetStep::kRun;
}

// A step of the link that was begun under one run of the Hub (a start, a stop, a move) and finds another, or the Hub stopping, does nothing: it neither writes nor frees the step flag of a run
// that is not its own. `step_generation` is the run's number when the step began; the host raises the current one at every start, stop, shutdown and when a step is given up on (the watchdog).
enum class StepGate {
  kAct,           // the same run, the Hub on: go on
  kDrop,          // another run owns the step flag now: return, touching nothing
  kResetAndStop,  // the same run, but the Hub is stopping or gone: free the flag, do nothing else, look again later
};
inline StepGate GateStep(uint64_t step_generation, uint64_t current_generation, bool hub_on, bool stopping) {
  if (step_generation != current_generation) return StepGate::kDrop;
  if (!hub_on || stopping) return StepGate::kResetAndStop;
  return StepGate::kAct;
}
// A step whose answer has not come in this long is given up on: the job stays held and is tried again (a lost Profile load or pref commit must not stop the link for ever).
inline constexpr int kStepWatchdogSeconds = 60;
inline bool StepStuck(base::TimeDelta running) { return running >= base::Seconds(kStepWatchdogSeconds); }

struct Facts {
  bool folder_exists = false;
  bool id_known = false;
  std::string current_id;
  int spaces = 0, pins = 0, folders = 0;
  int imports = 0;               // pages an import brought that are not pins yet
  bool pins_known = false;       // the pins could be counted. False reads as "not empty": a Profile that is not loaded or has no window keeps none that can be told (ReadPins in phone_sync.cc)
  bool remote_live = false;
  bool remote_taken = false;       // some other folder is linked to the Hub Profile, or holds its id
  bool minted_untouched = false;   // repair only
  bool collected = false;          // repair only: this folder is the one published under the minted id
};
struct Candidate {
  std::string folder, remote, minted;  // minted "" for a pending pair
};

inline bool LibraryEmpty(const Facts& facts) { return facts.pins_known && facts.spaces == 0 && facts.pins == 0 && facts.folders == 0 && facts.imports == 0; }

// A job to start, or nullopt when a guard fails or this folder already has one (a finished one included: running it again does nothing).
inline std::optional<Job> Begin(const Candidate& candidate, const Facts& facts, const State& state) {
  if (candidate.folder.empty() || candidate.remote.empty() || state.Find(candidate.folder)) return std::nullopt;
  if (!facts.folder_exists || !facts.id_known || !facts.remote_live || facts.remote_taken || !LibraryEmpty(facts)) return std::nullopt;
  if (!crescent::mac_sync::IsStorableProfileId(candidate.remote)) return std::nullopt;
  if (candidate.minted.empty()) {
    if (!facts.current_id.empty() && facts.current_id != candidate.remote) return std::nullopt;  // a minted id is the repair's, not this path's
    Job job;
    job.folder = candidate.folder;
    job.remote = candidate.remote;
    job.previous_id = facts.current_id;
    return job;
  }
  if (candidate.minted == candidate.remote || facts.current_id != candidate.minted || !facts.minted_untouched || !facts.collected) return std::nullopt;
  if (!crescent::mac_sync::IsStorableProfileId(candidate.minted)) return std::nullopt;
  Job job;
  job.folder = candidate.folder;
  job.remote = candidate.remote;
  job.minted = candidate.minted;
  job.previous_id = facts.current_id;
  return job;
}

// Pairs from retired client folders. A folder named twice with two different Hub Profiles is skipped (there is nothing to choose by id).
inline std::vector<mac_sync::LinkPair> UniquePairs(const std::vector<mac_sync::LinkPair>& pairs) {
  std::map<std::string, std::string> remote_of;
  std::set<std::string> conflict;
  for (const mac_sync::LinkPair& pair : pairs) {
    if (pair.folder.empty() || pair.remote.empty()) continue;
    const auto found = remote_of.find(pair.folder);
    if (found == remote_of.end()) remote_of.emplace(pair.folder, pair.remote);
    else if (found->second != pair.remote) conflict.insert(pair.folder);
  }
  std::vector<mac_sync::LinkPair> out;
  for (const auto& [folder, remote] : remote_of) {
    if (!conflict.contains(folder)) out.push_back({folder, remote});
  }
  return out;
}

inline std::string SerializeState(const State& state) {
  base::ListValue jobs;
  for (const Job& job : state.jobs) {
    base::ListValue planned_spaces, planned_folders;
    for (const std::string& id : job.planned_spaces) planned_spaces.Append(id);
    for (const std::string& id : job.planned_folders) planned_folders.Append(id);
    jobs.Append(base::DictValue()
                    .Set("folder", job.folder)
                    .Set("remote", job.remote)
                    .Set("minted", job.minted)
                    .Set("previous", job.previous_id)
                    .Set("phase", PhaseName(job.phase))
                    .Set("planned_spaces", std::move(planned_spaces))
                    .Set("planned_folders", std::move(planned_folders)));
  }
  return base::WriteJson(base::DictValue().Set("v", 1).Set("jobs", std::move(jobs))).value_or("");
}
// nullopt: the file is there and is not one this code wrote (the host holds unknown folders and tries again). An empty text is no file yet: an empty state.
inline std::optional<State> ParseState(std::string_view text) {
  if (text.empty()) return State();
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!parsed || parsed->FindInt("v") != 1) return std::nullopt;
  const base::ListValue* jobs = parsed->FindList("jobs");
  if (!jobs) return std::nullopt;
  State state;
  for (const base::Value& value : *jobs) {
    const base::DictValue* one = value.GetIfDict();
    if (!one) return std::nullopt;
    const std::string* folder = one->FindString("folder");
    const std::string* remote = one->FindString("remote");
    const std::string* phase_name = one->FindString("phase");
    const std::optional<Phase> phase = phase_name ? PhaseOf(*phase_name) : std::nullopt;
    if (!folder || !remote || folder->empty() || remote->empty() || !phase || *phase == Phase::kNone) return std::nullopt;
    Job job;
    job.folder = *folder;
    job.remote = *remote;
    job.phase = *phase;
    if (const std::string* minted = one->FindString("minted")) job.minted = *minted;
    if (const std::string* previous = one->FindString("previous")) job.previous_id = *previous;
    // (a file an earlier build wrote has no lists: it is at kPref or before, where nothing was planned; one written at kWritten or later does not need them)
    for (const auto& [key, out] : {std::make_pair("planned_spaces", &job.planned_spaces), std::make_pair("planned_folders", &job.planned_folders)}) {
      const base::ListValue* list = one->FindList(key);
      if (!list) continue;
      for (const base::Value& id : *list) {
        if (!id.is_string()) return std::nullopt;
        out->push_back(id.GetString());
      }
    }
    state.jobs.push_back(std::move(job));
  }
  return state;
}

// The state file. nullopt: it is there and cannot be read, or is damaged. An absent file is an empty state. Blocks.
inline std::optional<State> ReadState(const base::FilePath& hub_dir) {
  const base::FilePath file = hub_dir.AppendASCII(kStateFile);
  if (!base::PathExists(file)) return State();
  std::string text;
  if (!base::ReadFileToString(file, &text)) return std::nullopt;
  return ParseState(text);
}
inline bool WriteState(const base::FilePath& hub_dir, const State& state) {
  if (!base::CreateDirectory(hub_dir)) return false;
  const std::string text = SerializeState(state);
  if (text.empty()) return false;
  return base::ImportantFileWriter::WriteFileAtomically(hub_dir.AppendASCII(kStateFile), text, "CrescentHubLink");
}

// The same, for a step that may be late: writes only where the Hub's folder is (a Hub that was stopped or moved has none, and a late write must not make it again, as WriteState would).
inline bool WriteStateIfPresent(const base::FilePath& hub_dir, const State& state) {
  if (!base::DirectoryExists(hub_dir)) return false;
  return WriteState(hub_dir, state);
}

// The folders a state keeps out of publishing: every job that has not reached the link step.
inline std::set<std::string> HeldByState(const State& state) {
  std::set<std::string> held;
  for (const Job& job : state.jobs) {
    if (!MayPublish(job.phase)) held.insert(job.folder);
  }
  return held;
}

}  // namespace crescent::hub_link

#endif  // CRESCENT_HUB_LINK_POLICY_H_
