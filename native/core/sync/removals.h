// Copyright 2026 Crescent Authors. MIT License.
// What tells a deletion the person made from a thing that was only lost (docs/plans/removals-without-questions.md, section 7). Pure: no files, no network, no browser types.
//   - The mark (7.10): the position a trashed node carries when its deletion has a marker. It tells every other computer "the person did this" without a question, and says which deletion.
//   - The watch (7.4): what a computer keeps of a Space or folder it threw away, to repair a page that arrives under it later.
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
// A trashed node's `pos` is "i" unless its deletion has a marker. Then it is "rmark" + the deletion's id in hex + "z": a position the reducer accepts (a key of 0-9 and a-z that does not end
// in 0, and an older reducer stores it and ignores it), whose key is longer than the 24 characters the position maker ever makes (pos.h: kMaxKey), so no ordinary move or create carries one.
// The deletion's id is 1-29 characters of A-Za-z0-9_- (a marker's own id). "" for an id that cannot be carried: the node is then trashed unmarked, and the question stays.
std::string MakeRemovalPos(const std::string& deletion_id);
// The deletion's id in `pos`; nullopt for any position that is not a mark (every other form).
std::optional<std::string> ReadRemovalPos(const std::string& pos);
inline bool IsRemovalPos(const std::string& pos) { return ReadRemovalPos(pos).has_value(); }

// ---- The watch (7.4) ----
// A Space or folder this computer threw away with its own plan, which the Hub has in the Trash (or will, when the command waiting in the outbox is delivered) with `went` under it. What the person
// deleted goes whole; what somebody else put in it, and this computer never had (a stranger), moves to the nearest place that is left. A stranger whose command comes late lands under the root
// in the Trash after the fact: RepairRemovals finds it and moves it out, one step at a time.
struct RemovalWatch {
  std::string root;      // the Space or folder (its Hub id)
  std::string deletion;  // the id of this deletion (the marker's own): carried in the root's Trash position
  std::string profile;   // the Profile the root is in
  std::vector<std::string> chain;  // the places above the root, nearest first, up to the Profile: where a stranger goes (brought up to date from the confirmed tree while the trash is on its way)
  std::set<std::string> went;  // the Hub ids under it that the record had and the deletion meant: never a stranger, also when moving it out failed
  bool in_trash = false;       // RepairRemovals has seen the root in the Trash with this deletion's mark in the confirmed state
  int64_t at = 0;              // when (milliseconds, the snapshot's now_ms; 0 when it had none): the host may let go of a watch that old (30 days) when nothing under it is waiting to be placed
};
std::string WatchesToJson(const std::vector<RemovalWatch>& watches);
// Whatever of `text` can be read (an empty list for text that is not one). Never throws.
std::vector<RemovalWatch> WatchesFromJson(const std::string& text);

// ---- The evidence (7.7) ----
// What the Hub's CONFIRMED state shows of removals (not this computer's own commands still waiting): the nodes in the Trash or under something that is, the ids that were purged, and the ids
// that an operation of another device removed with no trace in the tree (tab.close, tab.forget: the core notes them as it applies the journal, the newest 4096). `known`: a host that has read it.
// Without it (known false) a node that is merely absent from the Hub's tree is taken as removed, as before.
struct RemovalEvidence {
  bool known = false;
  std::set<std::string> hidden, purged, closed;
  bool Removed(const std::string& id) const { return hidden.count(id) > 0 || purged.count(id) > 0 || closed.count(id) > 0; }
};
// The evidence in the answer of "tree" (DesktopHub and DesktopReplica add it). known false when the answer has none. Never throws.
RemovalEvidence RemovalEvidenceOfAnswer(const std::string& tree_answer);
RemovalEvidence RemovalEvidenceOf(const Json& tree);

}  // namespace crescent::sync
