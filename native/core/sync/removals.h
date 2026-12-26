// Copyright 2026 Crescent Authors. MIT License.
// What tells a deletion the person made from a thing that was only lost (docs/plans/removals-without-questions.md, section 7). Pure: no files, no network, no browser types.
//   - The mark (7.10): the position a trashed node carries when its deletion has a marker. It tells every other computer "the person did this" without a question, which deletion, and which Profile.
//   - The evidence (7.7): what the Hub's confirmed state says was removed, so that a thing that is merely absent is never taken for removed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/json.h"

namespace crescent::sync {

// ---- The mark (7.10) ----
// A trashed node's `pos` is "i" unless its deletion has a marker. Then it is "rmark" + the deletion's id in hex + 16 hex digits that name the Profile + "z": a position the reducer accepts (a key of 0-9
// and a-z that does not end in 0, and an older reducer stores it and ignores it), whose key is longer than the 24 characters the position maker ever makes (pos.h: kMaxKey), so no ordinary move or create
// carries one. The deletion's id is 1-20 characters of A-Za-z0-9_- (a marker's own id); the Profile is named by the first 16 hex digits of the SHA-256 of its Hub id (ProfileTag). "" for an id that cannot
// be carried or a Profile that is not known: the node is then not trashed at all (a marker that is refused is kept, and the plan says so).
constexpr size_t kMaxMarkerId = 20;
// The one validator of a marker's own id: 1 to kMaxMarkerId characters of A-Za-z0-9_-, and not "-" (reserved: it never names a deletion). Every place that takes a marker asks this function.
bool ValidMarkerId(const std::string& id);
// An id made of `prefix` and `text` that is never longer than a node id may be (128 characters): `prefix + text` when that fits, else `prefix` and a hash of `text`. The one function for the Spaces made for a Profile.
std::string BoundedId(const std::string& prefix, const std::string& text);
std::string ProfileTag(const std::string& profile_hub_id);
std::string MakeRemovalPos(const std::string& deletion_id, const std::string& profile_hub_id);
// The deletion's id in `pos`, and the Profile's tag; nullopt for any position that is not a mark (every other form).
std::optional<std::string> ReadRemovalPos(const std::string& pos);
std::optional<std::string> RemovalPosProfileTag(const std::string& pos);
inline bool IsRemovalPos(const std::string& pos) { return ReadRemovalPos(pos).has_value(); }

// ---- The evidence (7.7) ----
// What the Hub's CONFIRMED state shows of removals (not this computer's own commands still waiting): the nodes in the Trash or under something that is, the ids that were purged, and the ids of
// open tabs that an operation removed with no trace in the tree (tab.close, tab.forget: the core notes them as it applies the journal, the newest 4096). `known`: a host that has read it.
struct RemovalEvidence {
  bool known = false;
  std::set<std::string> hidden, purged;
  std::map<std::string, std::string> closed;  // -> the computer that closed its own open tab; "" where that is not known (forgotten with the computer's other tabs, or noted by an earlier build)
  std::string device;                         // this computer
  std::set<std::string> others;               // the other computers in the vault now
  // A Space, folder or split in the Trash -> the Profile it was live in when it went there, where its mark says another or it has none (the core saw it in the journal; a computer that began from a snapshot
  // since has no word of it, and goes by the mark).
  std::map<std::string, std::string> trashed_in;
  // THE RULE for a pin and an open tab with one id (a pin keeps the id of the tab it was pinned from, and a tab the id of the pin it was): a pin is gone only when another computer took it for its own open
  // tab, which it can do only by unpinning it. So an open tab counts that another computer in the vault holds now, or closed. A row of this computer's own that ended counts for nothing, nor does one that
  // was forgotten, nor one of a computer that is no longer in the vault: that is what this computer was, if it was removed and is back as another device.
  bool Unpinned(const std::string& id, const std::string& held_by = std::string()) const {
    const auto at = closed.find(id);
    return others.count(!held_by.empty() ? held_by : at != closed.end() ? at->second : std::string()) > 0;
  }
  // For a pin the record says was told: what ended is no row of this computer's own.
  bool ClosedElsewhere(const std::string& id) const {
    const auto at = closed.find(id);
    return at != closed.end() && (at->second.empty() || at->second != device);
  }
  // The open tab of a computer that is no longer in the vault: nobody can write it or take its id over.
  bool LeftBehind(const std::string& held_by) const { return known && !held_by.empty() && held_by != device && !others.count(held_by); }
  bool Removed(const std::string& id) const { return hidden.count(id) > 0 || purged.count(id) > 0 || Unpinned(id); }
};
// RemovalEvidence::trashed_in as JSON: a list of {id, profile} (a node's id can be longer than a key of an object may be).
Json TrashedInToJson(const std::map<std::string, std::string>& trashed_in);
std::map<std::string, std::string> TrashedInOf(const Json& list);
// The evidence in the answer of "tree" (DesktopHub and DesktopReplica add it). known false when the answer has none. Never throws.
RemovalEvidence RemovalEvidenceOfAnswer(const std::string& tree_answer);
RemovalEvidence RemovalEvidenceOf(const Json& tree);

}  // namespace crescent::sync
