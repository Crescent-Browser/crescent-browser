// Copyright 2026 Crescent Authors. MIT License.
// What a held mass removal is, and what the person is asked (docs/design/mac-to-mac-sync.md, section 7). Pure: no Chromium types, so that mac_sync_smoke checks the words and the answers.
//
// A Mac holds a removal of more than 25 nodes that is also more than a quarter of a Profile (native/core/sync/publisher.h: IsMassRemoval). It is held in two places:
//   - what the Hub brings in (apply): a Hub, a phone or another Mac removed a mass; this Mac keeps it and asks before it removes it here;
//   - what this Mac would send (send): this Mac's Profile has a mass fewer pages than it last told the Hub, which is what a browser that lost its pages looks like; it asks before it tells the Hub.
// Either way nothing is removed and nothing is sent for the held part, everything else goes on, and the question stays until it is answered (it is asked again after a restart).
#ifndef CRESCENT_MASS_REMOVAL_POLICY_H_
#define CRESCENT_MASS_REMOVAL_POLICY_H_

#include <algorithm>
#include <cstddef>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <native/core/sync/apply.h>
#include <native/core/sync/publisher.h>

#include "crescent/computer_word.h"

namespace crescent::mass_removal {

enum class Direction { kApply, kSend };

struct Held {
  Direction direction = Direction::kApply;
  std::string profile;       // the Profile's node id (the Hub's)
  std::string profile_name;  // what the person calls it, "" when it is not known
  size_t removed = 0, total = 0;
  std::string main_space;  // apply side: the name of the Profile's main Space, where the pages of a Space that goes are kept in the Archive; "" when it is not known
  bool first_that_stays = false;  // apply side: which Space that is is not certain yet, so the question names none (HeldApply)
  std::set<std::string> ids = {};  // the nodes the question is about: "remove" agrees to these and no others. Another set is another question, even with the same numbers.
  bool operator==(const Held&) const = default;
};

// What the person has answered, per Profile and direction. `remove`: go on, it is meant, for the nodes the question was about. `keep`: undo it (the Hub gets the pages back, or this Mac gets them
// back from the Hub): that removes nothing, so it is for the Profile, whatever has been added since.
struct Answers {
  sync::ApprovedRemovals apply_remove, send_remove;
  std::set<std::string> apply_keep, send_keep;
  bool empty() const { return apply_remove.empty() && apply_keep.empty() && send_remove.empty() && send_keep.empty(); }
};
// `shown`: the question as the person had it in front of them.
inline void Answer(Answers* answers, const Held& shown, bool remove) {
  sync::ApprovedRemovals& removing = shown.direction == Direction::kApply ? answers->apply_remove : answers->send_remove;
  std::set<std::string>& keeping = shown.direction == Direction::kApply ? answers->apply_keep : answers->send_keep;
  if (remove) {
    keeping.erase(shown.profile);
    removing[shown.profile] = shown.ids;
  } else {
    removing.erase(shown.profile);
    keeping.insert(shown.profile);
  }
}

// The answers for the Profiles a round or a send looked at (`looked`), which it uses up. One for a Profile it did not look at (no window, resting, its file not written) stays for the round that does.
inline Answers AnswersFor(const Answers& answers, const std::set<std::string>& looked) {
  Answers out;
  for (const std::string& profile : looked) {
    if (const auto ids = answers.apply_remove.find(profile); ids != answers.apply_remove.end()) out.apply_remove.insert(*ids);
    if (const auto ids = answers.send_remove.find(profile); ids != answers.send_remove.end()) out.send_remove.insert(*ids);
    if (answers.apply_keep.count(profile)) out.apply_keep.insert(profile);
    if (answers.send_keep.count(profile)) out.send_keep.insert(profile);
  }
  return out;
}
// The Profiles a snapshot speaks for: those it covers, or (none named) every one it lists.
inline std::set<std::string> SpokenFor(const sync::PublishSnapshot& snapshot) {
  if (!snapshot.covered.empty()) return snapshot.covered;
  std::set<std::string> listed;
  for (const sync::PublishNode& node : snapshot.nodes) if (node.type == "profile") listed.insert(node.id);
  return listed;
}
// The answers a send of `snapshot` uses up. While a Profile is left out nothing is trashed in any (publisher.h: PublishSnapshot::left_out): what the person agreed to remove is still to go.
inline Answers UsedBySend(const Answers& answers, const sync::PublishSnapshot& snapshot) {
  Answers used = AnswersFor(answers, SpokenFor(snapshot));
  if (!snapshot.left_out.empty()) used.send_remove.clear();
  return used;
}
// An apply round's answers used up: those of the Profiles it reached. `answers` is what the person has said by now, `reached` is ApplyPlan::reached.
inline void UseApplyAnswers(Answers* answers, const std::set<std::string>& reached) {
  for (const std::string& profile : reached) {
    answers->apply_remove.erase(profile);
    answers->apply_keep.erase(profile);
  }
}

// The lines in Settings. `who` is what removed them: "your Hub" for a joined Mac, "a phone or another Mac" for a Hub Mac.
inline std::string Plural(size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
// `on_hub_mac`: this Mac IS the Hub, so the send side is not "told your Hub" (a Hub Mac's own Hub is the thing the pages are kept in): it says the Hub still has them.
inline std::string Question(const Held& held, const std::string& who, bool on_hub_mac = false) {
  const std::string name = held.profile_name.empty() ? std::string("this Profile") : held.profile_name;
  if (held.direction == Direction::kApply) {
    std::string archive;
    if (held.first_that_stays) {
      archive = " If a Space is among them, its pages go to the Archive of the first Space that stays.";
    } else if (!held.main_space.empty()) {
      archive = " If a Space is among them, its pages go to the Archive of \xe2\x80\x9c" + held.main_space + "\xe2\x80\x9d.";
    }
    return "Held: " + who + " removed " + Plural(held.removed, "page or folder", "pages and folders") + " from " + name + " since this " CRESCENT_COMPUTER " last synced. Nothing has been removed here." + archive;
  }
  if (on_hub_mac) {
    return "Held: " + name + " has " + Plural(held.removed, "page or folder", "pages and folders") + " fewer on this " CRESCENT_COMPUTER " than your Hub has. Nothing has been changed on your Hub, so your phones and other " CRESCENT_PEER "s still have them.";
  }
  return "Held: " + name + " has " + Plural(held.removed, "page or folder", "pages and folders") + " fewer on this " CRESCENT_COMPUTER " than it last told " + who + ". Nothing has been sent.";
}
inline std::string RemoveLabel(Direction direction) { return direction == Direction::kApply ? "Remove them here" : "Remove them everywhere"; }
inline std::string KeepLabel(Direction direction) { return direction == Direction::kApply ? "Keep them" : "Bring them back here"; }
inline std::string RemoveHint(Direction direction) { return direction == Direction::kApply ? "They are removed on this " CRESCENT_COMPUTER " too." : "They go to the Trash on your Hub and your other devices."; }
inline std::string KeepHint(Direction direction) { return direction == Direction::kApply ? "They stay here and go back to your Hub." : "They come back from your Hub. Nothing is lost."; }

// The Profile's main Space as the snapshot lists it: the first Space under `profile` (the nodes with one parent are in the order the person sees them), nullptr when there is none.
inline const sync::PublishNode* MainSpaceIn(const sync::PublishSnapshot& snapshot, const std::string& profile) {
  for (const sync::PublishNode& node : snapshot.nodes) {
    if (node.type == "space" && node.parent == profile) return &node;
  }
  return nullptr;
}

// Where the pages of the Spaces a pull removed are, by the removed Space's node id: the Profile (its node id), the browser's id and the name of the Space whose Archive has them. A browser's
// Space id is only its Profile's own: two Profiles may have the same one. The host notes each Delete Space as it
// makes it (phone_sync_apply.cc), so the notice names what was really done: without a new order that is the browser's own main Space (workspace_registry.h: MainSpaceExcept), which may be one
// the snapshot leaves out.
struct ArchivedIn {
  std::string profile, space, name;
};
using ArchivedSpaces = std::map<std::string, ArchivedIn>;
// The Space `raw` (node `id`) of the Profile `into.profile` went, its pages into `into`; what an earlier removal of the same pull had put under it moved on with them.
inline void NoteArchived(ArchivedSpaces* archived, const std::string& id, const std::string& raw, const ArchivedIn& into) {
  for (auto& [node, kept] : *archived) {
    if (kept.profile == into.profile && kept.space == raw) kept = into;
  }
  (*archived)[id] = into;
}

// What Settings says after a Space another device deleted went from this Mac too (ApplyOptions::spaces_follow_trash): which, and where its pages are. `who`: "your Hub", "another device".
// `archive_of`: for each name, the main Space whose Archive keeps its pages ("" or missing: not known, the text then says only "the Archive").
inline std::string SpacesRemovedText(const std::vector<std::string>& names, const std::string& who, const std::vector<std::string>& archive_of = {}) {
  std::string list;
  for (size_t i = 0; i < names.size() && i < 3; ++i) list += (i == 0 ? "" : (i + 1 == names.size() ? " and " : ", ")) + std::string("\xe2\x80\x9c") + names[i] + "\xe2\x80\x9d";
  if (names.size() > 3) list += " and " + std::to_string(names.size() - 3) + " more";
  std::string archive = "the Archive";
  bool known = !archive_of.empty() && archive_of.size() >= names.size();  // every one of them, or no Space is named
  for (size_t i = 0; known && i < names.size(); ++i) known = !archive_of[i].empty();
  if (known) {
    bool same = true;
    for (size_t i = 0; i < names.size(); ++i) same = same && archive_of[i] == archive_of.front();
    archive = same ? "the Archive of \xe2\x80\x9c" + archive_of.front() + "\xe2\x80\x9d" : "the Archive of each Profile's main Space";
  }
  return list + (names.size() == 1 ? " was" : " were") + " deleted on " + who + ". " + (names.size() == 1 ? "It is" : "They are") + " gone here too, and the pages " + (names.size() == 1 ? "it" : "they") + " held are in " + archive + ".";
}

// The Spaces ONE round of a joined Mac has removed, over the batches it makes its pull in (mac_sync_policy.h: kActionsAtOnce). mac_sync.cc's Round holds one, and it is told when it is destroyed
// with its round, however that ends (done, an error, Stop, the batch limit); nothing is carried into the next round. A later batch may remove the Space an earlier one put pages in: `archived`
// follows them. A later round cannot change a notice already written.
struct SpacesGone {
  // What the Space `space` (the browser's id) of the Profile `profile` (its node id) is called now, "" when it is not there.
  using NameNow = std::function<std::string(const std::string& profile, const std::string& space)>;
  std::vector<std::string> names, ids;  // the removed Spaces
  ArchivedSpaces archived;              // noted by the host as it makes each removal
  std::function<void(const SpacesGone&)> at_end;  // the host's: tells them. Called once, and only when a Space went.
  SpacesGone();
  SpacesGone(const SpacesGone&) = delete;
  SpacesGone& operator=(const SpacesGone&) = delete;
  ~SpacesGone();
  // What a batch removed: `done[i]` says whether action i of `plan` was made, and `snapshot` is what the browser had before it.
  void Add(const sync::ApplyPlan& plan, const std::vector<bool>& done, const sync::PublishSnapshot& snapshot) {
    for (size_t i = 0; i < plan.actions.size() && i < done.size(); ++i) {
      if (!done[i] || plan.actions[i].kind != sync::ApplyAction::Kind::kRemove || plan.actions[i].type != "space") continue;
      for (const sync::PublishNode& node : snapshot.nodes) {
        if (node.id == plan.actions[i].id) {
          names.push_back(node.name);
          ids.push_back(node.id);
        }
      }
    }
  }
  // The notice (SpacesRemovedText), "" when no Space went. The Spaces that keep the pages are named as `name_now` calls them, not as they were called when the pages were put there.
  std::string Text(const std::string& who, const NameNow& name_now) const {
    std::vector<std::string> archive_of;
    for (const std::string& id : ids) {
      const auto kept = archived.find(id);
      archive_of.push_back(kept == archived.end() ? std::string() : name_now(kept->second.profile, kept->second.space));
    }
    return names.empty() ? std::string() : SpacesRemovedText(names, who, archive_of);
  }
};
inline SpacesGone::SpacesGone() = default;
inline SpacesGone::~SpacesGone() {
  if (at_end && !names.empty()) at_end(*this);
}

// Leaves `profiles` out of what `snapshot` speaks for: nothing of theirs is taken for removed. They stay listed, so that a Space moved into one of them is seen to have moved. False when that is everything: nothing may be sent then (no name in `covered` would speak for every Profile).
inline bool LeaveOut(sync::PublishSnapshot* snapshot, const std::set<std::string>& profiles) {
  if (profiles.empty()) return true;
  std::set<std::string> covered = SpokenFor(*snapshot);
  for (const std::string& id : profiles) {
    covered.erase(id);
    snapshot->emptied.erase(id);  // (a deleted last Space is told whether the Profile is covered or not)
    snapshot->no_open_tabs.erase(id);
  }
  // Its open tabs go too, as those of a Profile that is not read: a pin that became one is unpinned by it, and what the Hub shows of its tabs stays as it is.
  std::set<std::string> spaces;
  for (const sync::PublishNode& node : snapshot->nodes) if (node.type == "space" && profiles.count(node.parent)) spaces.insert("today:" + node.id);
  std::erase_if(snapshot->nodes, [&](const sync::PublishNode& node) { return node.type == "tab" && spaces.count(node.parent) > 0; });
  std::erase_if(snapshot->removed_spaces, [&](const auto& removed) { return profiles.count(removed.second) > 0; });
  snapshot->covered = std::move(covered);
  return !snapshot->covered.empty();
}

// The same for `profiles` whose files could not be written: nothing of theirs is made or changed on the Hub either (publisher.h: PublishSnapshot::left_out).
inline bool LeaveOutUnwritten(sync::PublishSnapshot* snapshot, const std::set<std::string>& profiles) {
  snapshot->left_out = profiles;
  return LeaveOut(snapshot, profiles);
}

// ---- The send side: what a send does about a mass removal ----
struct SendFilter {
  std::vector<Held> held;   // the Profiles whose removal waits for the person (the send leaves them out entirely)
  std::string record;       // the record to send against: the text given, or (the person chose "bring them back here") without the entries of what the browser lost
  bool record_changed = false;
  std::set<std::string> kept;  // the Profiles whose lost pages the record let go of: the Hub keeps them, and the next apply round brings them back
  bool send = true;         // false: nothing is left to send after the held Profiles are left out
};
inline std::string NameIn(const sync::PublishSnapshot& snapshot, const std::string& profile) {
  for (const sync::PublishNode& node : snapshot.nodes) {
    if (node.type == "profile" && node.id == profile) return node.name;
  }
  return std::string();
}
// The line for the removals a pull holds. The Space that would keep a removed Space's pages is named only when what is known now settles it: not when an unfinished Space, which the snapshot
// leaves out, is the first one, not when the one it would name is itself among those to go, and not when the pull also reorders the Profile's Spaces.
inline Held HeldApply(const sync::PublishSnapshot& snapshot, const sync::ApplyPlan::Held& held) {
  Held out{Direction::kApply, held.profile, NameIn(snapshot, held.profile), held.removed, held.total};
  out.ids = held.ids;
  if (const sync::PublishNode* main = MainSpaceIn(snapshot, held.profile)) {
    out.first_that_stays = snapshot.unfinished_first.count(held.profile) || held.reorders_spaces || std::find(held.spaces.begin(), held.spaces.end(), main->id) != held.spaces.end();
    if (!out.first_that_stays) out.main_space = main->name;
  }
  return out;
}
// Looks at what a send would trash (publisher.h: CountDropped) against the person's answers and changes `snapshot` and the record to match: a mass the person confirmed goes as any removal
// does; one they said to keep is let go of in the record (nothing is trashed, the Hub keeps it); one nobody answered is left out of the send (the Profile is not spoken for). Pure.
inline SendFilter FilterSend(sync::PublishSnapshot* snapshot, const std::string& record_text, const Answers& answers, const std::map<std::string, sync::HubNode>* hub = nullptr) {
  SendFilter out;
  out.record = record_text;
  std::set<std::string> held_ids, keep_ids;
  // `hub`: what the Hub already has in the Trash is not a removal this send would make (the browser took it from the Hub).
  for (const sync::DroppedCount& count : sync::CountDropped(*snapshot, sync::Published::Parse(record_text), hub)) {
    if (!count.mass() || sync::RemovalApproved(answers.send_remove, count.profile, count.ids)) continue;
    if (answers.send_keep.count(count.profile)) {
      keep_ids.insert(count.profile);
      continue;
    }
    held_ids.insert(count.profile);
    out.held.push_back({Direction::kSend, count.profile, NameIn(*snapshot, count.profile), count.dropped, count.total});
    out.held.back().ids = count.ids;
  }
  if (!keep_ids.empty()) {
    const sync::ForgetDroppedResult forgotten = sync::ForgetDropped(record_text, *snapshot, keep_ids);
    if (forgotten.error.empty() && forgotten.changed) {
      out.record = forgotten.record;
      out.record_changed = true;
      out.kept = keep_ids;
    }
  }
  if (!held_ids.empty()) {
    out.send = LeaveOut(snapshot, held_ids);
  }
  return out;
}

// What a send leaves behind, whichever path made it (the gate's send on a Hub Mac, the send an answer asks for, a joined Mac's round): the held lines of the send side as the send found them,
// what the person answered used up by a send that went through, and, when they chose "Bring them back here" for a Profile (`kept`), an apply round that brings the pages back from the Hub.
// The Hub Mac's send an answer asks for forgot all three (2026-12-06: "Bring them back here" cleared the question and brought nothing back, and the answer stayed to be used by the next mass removal).
struct SendAftermath {
  bool held_changed = false;
  bool apply_again = false;
};
inline SendAftermath AfterSend(std::vector<Held>* shown, Answers* answers, const std::vector<Held>& held, Answers used, const std::set<std::string>& kept, bool failed);

// The held lines of one direction replaced by a fresh reading (what the last round or send found), the other direction's untouched.
inline std::vector<Held> Replace(std::vector<Held> held, Direction direction, const std::vector<Held>& fresh) {
  std::vector<Held> out;
  for (const Held& h : held) if (h.direction != direction) out.push_back(h);
  for (const Held& h : fresh) out.push_back(h);
  return out;
}

inline SendAftermath AfterSend(std::vector<Held>* shown, Answers* answers, const std::vector<Held>& held, Answers used, const std::set<std::string>& kept, bool failed) {
  SendAftermath out;
  std::vector<Held> next = Replace(*shown, Direction::kSend, held);
  if (next != *shown) {
    *shown = std::move(next);
    out.held_changed = true;
  }
  if (!failed) {
    for (const auto& [profile, ids] : used.send_remove) answers->send_remove.erase(profile);
    for (const std::string& profile : used.send_keep) answers->send_keep.erase(profile);
    out.apply_again = !kept.empty();
  }
  return out;
}

}  // namespace crescent::mass_removal

#endif  // CRESCENT_MASS_REMOVAL_POLICY_H_
