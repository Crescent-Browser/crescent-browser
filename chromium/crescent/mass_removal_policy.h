// Copyright 2026 Crescent Authors. MIT License.
// What a held mass removal is, and what the person is asked (docs/design/mac-to-mac-sync.md, section 7). Pure: no Chromium types, so that mac_sync_smoke checks the words and the answers.
//
// A Mac holds a removal of more than 25 nodes that is also more than a quarter of a Profile (native/core/sync/publisher.h: IsMassRemoval) when what the Hub brings in (apply) removes it with no mark that the
// person made it (an older version, a phone, a purged id nobody can tell about): this Mac keeps it and asks before it removes it here. What the person deletes on this computer is not asked about, of any size
// (docs/plans/removals-without-questions.md, 7.10): it has a marker, and goes at once. What is merely missing is brought back, and asks nothing.
// Nothing is removed for the held part, everything else goes on, and the question stays until it is answered (it is asked again after a restart).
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

namespace crescent::mass_removal {

struct Held {
  std::string profile;       // the Profile's node id (the Hub's)
  std::string profile_name;  // what the person calls it, "" when it is not known
  size_t removed = 0, total = 0;
  std::string main_space;  // apply side: the name of the Profile's main Space, where the pages of a Space that goes are kept in the Archive; "" when it is not known
  bool first_that_stays = false;  // apply side: which Space that is is not certain yet, so the question names none (HeldApply)
  std::set<std::string> ids = {};  // the nodes the question is about: "remove" agrees to these and no others. Another set is another question, even with the same numbers.
  bool operator==(const Held&) const = default;
};

// What the person has answered, per Profile. `remove`: go on, it is meant, for the nodes the question was about. `keep`: keep them: that removes nothing, so it is for the Profile, whatever has been removed since.
struct Answers {
  sync::ApprovedRemovals apply_remove;
  std::set<std::string> apply_keep;
  bool empty() const { return apply_remove.empty() && apply_keep.empty(); }
};
// `shown`: the question as the person had it in front of them.
inline void Answer(Answers* answers, const Held& shown, bool remove) {
  if (remove) {
    answers->apply_keep.erase(shown.profile);
    answers->apply_remove[shown.profile] = shown.ids;
  } else {
    answers->apply_remove.erase(shown.profile);
    answers->apply_keep.insert(shown.profile);
  }
}

// The Profiles a snapshot speaks for: those it covers, or (none named) every one it lists.
inline std::set<std::string> SpokenFor(const sync::PublishSnapshot& snapshot) {
  if (!snapshot.covered.empty()) return snapshot.covered;
  std::set<std::string> listed;
  for (const sync::PublishNode& node : snapshot.nodes) if (node.type == "profile") listed.insert(node.id);
  return listed;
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
inline std::string Question(const Held& held, const std::string& who) {
  const std::string name = held.profile_name.empty() ? std::string("this Profile") : held.profile_name;
  std::string archive;
  if (held.first_that_stays) {
    archive = " If a Space is among them, its pages go to the Archive of the first Space that stays.";
  } else if (!held.main_space.empty()) {
    archive = " If a Space is among them, its pages go to the Archive of \xe2\x80\x9c" + held.main_space + "\xe2\x80\x9d.";
  }
  return "Held: " + who + " removed " + Plural(held.removed, "page or folder", "pages and folders") + " from " + name + " since this Mac last synced. Nothing has been removed here." + archive;
}
inline std::string RemoveLabel() { return "Remove them here"; }
inline std::string KeepLabel() { return "Keep them"; }
inline std::string RemoveHint() { return "They are removed on this Mac too."; }
inline std::string KeepHint() { return "They stay here and go back to your Hub."; }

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
  // Whether an action takes a Space away (a Space deleted as it is, or one that is removed when it is empty: both are told).
  static bool IsSpaceRemoval(const sync::ApplyAction& action) {
    return (action.kind == sync::ApplyAction::Kind::kRemove || action.kind == sync::ApplyAction::Kind::kRemoveEmpty) && action.type == "space";
  }
  // What a batch removed: `done[i]` says whether action i of `plan` was made, and `snapshot` is what the browser had before it.
  void Add(const sync::ApplyPlan& plan, const std::vector<bool>& done, const sync::PublishSnapshot& snapshot) {
    for (size_t i = 0; i < plan.actions.size() && i < done.size(); ++i) {
      if (!done[i] || !IsSpaceRemoval(plan.actions[i])) continue;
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

// Takes every deletion of `profiles` out of `snapshot`: what the person deleted from them is not told. This is the one place that lists what a snapshot holds of a Profile's deletions (the markers, the
// pin and Space notes, the emptied and tab-less Profiles, their open tabs): whoever adds another such field adds it here, and mac_sync_smoke's LeaveOut check sets each one.
// A marker is honoured by the planner for a Profile that is not covered too, so leaving the Profile out of `covered` alone would still send its markers.
inline void DropDeletionsOf(sync::PublishSnapshot* snapshot, const std::set<std::string>& profiles) {
  for (const std::string& id : profiles) {
    snapshot->emptied.erase(id);  // (a deleted last Space is told whether the Profile is covered or not)
    snapshot->no_open_tabs.erase(id);
    snapshot->removed_pins.erase(id);
  }
  // Its open tabs go too, as those of a Profile that is not read: a pin that became one is unpinned by it, and what the Hub shows of its tabs stays as it is.
  std::set<std::string> spaces;
  for (const sync::PublishNode& node : snapshot->nodes) if (node.type == "space" && profiles.count(node.parent)) spaces.insert("today:" + node.id);
  std::erase_if(snapshot->nodes, [&](const sync::PublishNode& node) { return node.type == "tab" && spaces.count(node.parent) > 0; });
  std::erase_if(snapshot->removed_spaces, [&](const auto& removed) { return profiles.count(removed.second) > 0; });
  std::erase_if(snapshot->removals, [&](const auto& removal) { return profiles.count(removal.second.profile) > 0; });
}

// Leaves `profiles` out of what is sent, whole: no node of theirs is in the snapshot any more (not a name, not a pin), nothing of theirs is taken for removed, and none of their deletions is told. False when
// nothing is left to speak for: nothing may be sent then (no name in `covered` would speak for every Profile).
inline bool LeaveOut(sync::PublishSnapshot* snapshot, const std::set<std::string>& profiles) {
  if (profiles.empty()) return true;
  snapshot->covered = SpokenFor(*snapshot);
  std::set<std::string> stay;
  for (const sync::PublishNode& node : snapshot->nodes) if (node.type == "profile" && !profiles.count(node.id)) stay.insert(node.id);
  for (const std::string& id : snapshot->covered) if (!profiles.count(id)) stay.insert(id);  // (a deleted Profile is covered with nothing in it)
  DropDeletionsOf(snapshot, profiles);
  if (std::none_of(snapshot->covered.begin(), snapshot->covered.end(), [&](const std::string& id) { return stay.count(id) > 0; })) return false;
  *snapshot = sync::SnapshotOfProfiles(*snapshot, stay);
  return true;
}

// An action of a plan as the next round knows it again: its kind, type and id.
inline std::string ActionKey(const sync::ApplyAction& action) { return std::to_string(static_cast<int>(action.kind)) + action.type + ":" + action.id + "@" + action.parent; }  // (a reordering of a list names the list, not an id)
// A round makes the first batch of its plan, in an order of its own: what the last round TRIED and could not make (`not_done`: the keys of the actions it ran and reported "not done"; never those it did not reach)
// goes to the END, so that the actions behind them reach this computer too. The others keep their order. A container is removed after its contents, so every removal of a container goes behind them as well
// while any is put back. Returns the indexes of the plan's actions in the order they are run: the plan itself stays as it is (what was made is recorded by its own indexes).
inline std::vector<size_t> ExecutionOrder(const std::vector<sync::ApplyAction>& actions, const std::set<std::string>& not_done) {
  std::vector<size_t> order(actions.size());
  for (size_t i = 0; i < order.size(); ++i) order[i] = i;
  if (not_done.empty()) return order;
  const auto is_container_removal = [](const sync::ApplyAction& a) {
    return (a.kind == sync::ApplyAction::Kind::kRemoveEmpty || a.kind == sync::ApplyAction::Kind::kRemove) && (a.type == "space" || a.type == "folder");
  };
  const auto put_back = [&](size_t i) { return not_done.count(ActionKey(actions[i])) > 0; };
  std::stable_partition(order.begin(), order.end(), [&](size_t i) { return !put_back(i) && !is_container_removal(actions[i]); });
  const auto rest = std::find_if(order.begin(), order.end(), [&](size_t i) { return put_back(i) || is_container_removal(actions[i]); });
  std::stable_partition(rest, order.end(), [&](size_t i) { return !put_back(i); });
  return order;
}
// The keys of the actions of a round that were TRIED and not made: the first `tried` of its run order whose result is false. `made_in_run_order[i]` is the result of the i-th action run.
inline std::set<std::string> TriedAndFailed(const std::vector<sync::ApplyAction>& actions, const std::vector<size_t>& order, const std::vector<bool>& made_in_run_order, size_t tried) {
  std::set<std::string> out;
  for (size_t i = 0; i < order.size() && i < tried && i < made_in_run_order.size(); ++i)
    if (!made_in_run_order[i]) out.insert(ActionKey(actions[order[i]]));
  return out;
}

// What the rounds remember of what failed: the keys of the actions that were tried and could not be made, kept until everything that is outstanding has had its turn, then a new pass begins (else 300 that fail
// would take turns of 150 for ever and the deletion behind them never run). What was made, or is no longer in the plan, is forgotten.
inline void UpdateNotDone(const std::vector<sync::ApplyAction>& actions, const std::vector<size_t>& order, const std::vector<bool>& made_in_run_order, size_t tried, std::set<std::string>* failed) {
  std::set<std::string> present;
  for (const sync::ApplyAction& action : actions) present.insert(ActionKey(action));
  std::erase_if(*failed, [&](const std::string& key) { return !present.count(key); });
  for (const std::string& key : TriedAndFailed(actions, order, made_in_run_order, tried)) failed->insert(key);
  // (A key of an action that was made now is not in the plan next time: it goes then.)
  if (std::ranges::all_of(present, [&](const std::string& key) { return failed->count(key) > 0; })) failed->clear();  // every one has had its turn: a new pass
}

// The one way a round takes a tree it has read: the nodes and the removal evidence come from the same answer, so that a removal is never judged against the evidence of another tree.
inline void TakeTree(std::map<std::string, sync::HubNode>* hub, sync::RemovalEvidence* evidence, const std::string& tree) {
  *hub = sync::HubNodesOfAnswer(tree);
  *evidence = sync::RemovalEvidenceOfAnswer(tree);
}

// Rescuing the orphans of a deleted container (docs/plans/removals-without-questions.md, 7.4): which Profiles it speaks for, when it may start, and when it asks again.
struct LoadedProfile {
  std::string id, folder;  // the id of a Profile that is loaded now, and its folder
};
// The Profiles this computer holds NOW: loaded, with the id the Hub knows them by (`known`: id -> the folder it was published from), in that folder, and not kept out. A Profile that was let go of or deleted
// (`known` remembers them) is not one.
inline std::set<std::string> RescueProfiles(const std::vector<LoadedProfile>& loaded, const std::map<std::string, std::string>& known, const std::set<std::string>& kept_out) {
  std::set<std::string> out;
  for (const LoadedProfile& profile : loaded) {
    const auto found = known.find(profile.id);
    if (found != known.end() && found->second == profile.folder && !kept_out.count(profile.folder)) out.insert(profile.id);
  }
  return out;
}
// Not while one is running, nor while an apply round's record waits for the Profiles' files: the rescue reads the record from disk and would read the one from before that round.
inline bool RescueMayStart(bool running, bool record_commit_pending) { return !running && !record_commit_pending; }
// The least time between two rescue passes: not after every look, the orphans wait a minute anyway.
inline constexpr int kRescueThrottleSeconds = 10;
// When the pass asked for `again_seconds` after is made: not before the throttle has passed (a pass asked for earlier would find the throttle shut, run nothing, and ask for nothing again).
inline constexpr int RescueDelaySeconds(int again_seconds) { return again_seconds > kRescueThrottleSeconds ? again_seconds : kRescueThrottleSeconds; }
// Seconds until the next round after a rescue: 5 when it moved something, 30 when something waits or it failed (a refused command, a sync that did not go through: nothing else would ask), 0 for none.
inline int RescueAgainInSeconds(size_t commands, size_t waiting, bool failed) {
  if (commands > 0) return 5;
  return waiting > 0 || failed ? 30 : 0;
}

inline std::string NameIn(const sync::PublishSnapshot& snapshot, const std::string& profile) {
  for (const sync::PublishNode& node : snapshot.nodes) {
    if (node.type == "profile" && node.id == profile) return node.name;
  }
  return std::string();
}
// The line for the removals a pull holds. The Space that would keep a removed Space's pages is named only when what is known now settles it: not when an unfinished Space, which the snapshot
// leaves out, is the first one, not when the one it would name is itself among those to go, and not when the pull also reorders the Profile's Spaces.
inline Held HeldApply(const sync::PublishSnapshot& snapshot, const sync::ApplyPlan::Held& held) {
  Held out{held.profile, NameIn(snapshot, held.profile), held.removed, held.total};
  out.ids = held.ids;
  if (const sync::PublishNode* main = MainSpaceIn(snapshot, held.profile)) {
    out.first_that_stays = snapshot.unfinished_first.count(held.profile) || held.reorders_spaces || std::find(held.spaces.begin(), held.spaces.end(), main->id) != held.spaces.end();
    if (!out.first_that_stays) out.main_space = main->name;
  }
  return out;
}
}  // namespace crescent::mass_removal

#endif  // CRESCENT_MASS_REMOVAL_POLICY_H_
