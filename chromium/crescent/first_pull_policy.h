// Copyright 2026 Crescent Authors. MIT License.
// The one-time first pull of a Mac that joins a Hub during Welcome (docs/plans/onboarding-first-pull.md, "Revisions after Astra's design review" A1-A4): what is expected, when it is done,
// what the person sees while it runs and when they may leave it, and what a restart does with it. Pure (no Chromium types), so that mac_sync_smoke checks every rule without a browser.
//
// The pull is measured against ONE saved Hub snapshot. Before any Profile is made, the record below is written: the snapshot (the replica's journal cursor), the Hub's own Profile id and the
// ids of the other Hub Profiles that this Mac will make (at most kFirstJoinProfiles). It is then updated as Profiles are made (the mapping remote id -> local folder, saved after the creation
// callback), as the first-join marker is written (only after every mapping was saved) and as each target Profile is durably applied through the snapshot. It is saved as text (Serialize) in the
// pairing's client folder and read again by the next start.
#ifndef CRESCENT_FIRST_PULL_POLICY_H_
#define CRESCENT_FIRST_PULL_POLICY_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/mac_sync_policy.h"

namespace crescent::first_pull {

// ---- The record ----
// kNone        no pull was begun (a Mac that joined before this build, or has not linked yet)
// kPending     the pull screen is showing (or will, at the next start): the first-run flow is not finished and no browser window is shown
// kEscaped     the person chose "Open the browser now": the pull goes on in the background, exactly as before, and nothing is gated
// kBackground  a join made outside Welcome (Settings, Connect to your Hub): no screen was ever shown, the Hub's other Profiles are made as before
// kDone        every target was applied through the snapshot: nothing is gated and no Profile is made for the Hub again
enum class State { kNone, kPending, kEscaped, kBackground, kDone };

struct Record {
  State state = State::kNone;
  int64_t snapshot_up_to = -1;                 // the replica's journal cursor when the pull was begun; -1: not taken
  std::string hub_profile;                     // the Hub's own Profile: the one that hosts the Hub (the signed-in Profile links to it)
  std::vector<std::string> expected;           // the Hub Profile ids this Mac makes Profiles for or links, the Hub's own first
  std::string joining_folder;                  // the local Profile that is to be linked to the Hub's own Profile (the signed-in one), saved with the record before it is linked: its hidden window is made then
  std::map<std::string, std::string> reserved; // remote Profile id -> the folder reserved for its Profile BEFORE it is made, so that a crash between making it and saving its mapping leaves a Profile that is adopted, never an orphan
  std::map<std::string, std::string> mapped;   // remote Profile id -> local Profile folder, saved after the creation callback (the Hub's own is mapped when it is linked)
  bool marker = false;                         // the first-join marker: written only after every mapping was saved (and the record that holds them is on disk)
  std::map<std::string, int64_t> applied;      // remote Profile id -> the cursor through which everything applicable was durably applied
  // The Keep choice ("Keep them on this Mac only"): the local Profile that stays apart, and (in `reserved[hub_profile]`) the folder reserved for the Hub's own Profile. Both are saved in ONE write, before the
  // exclusion is noted in the replica and before the Profile is made, so that a crash between the two leaves a destination that the next start makes or adopts. Cleared once the Hub's own Profile is linked.
  std::string kept_apart;
  bool operator==(const Record&) const = default;
};

inline const char* StateName(State state) {
  switch (state) {
    case State::kNone: return "none";
    case State::kPending: return "pending";
    case State::kEscaped: return "escaped";
    case State::kBackground: return "background";
    case State::kDone: return "done";
  }
  return "none";
}
inline std::optional<State> StateFromName(std::string_view name) {
  for (State state : {State::kNone, State::kPending, State::kEscaped, State::kBackground, State::kDone}) {
    if (name == StateName(state)) return state;
  }
  return std::nullopt;
}

// Whether the pull still has work to do (and so a record to keep and Profiles to reconcile).
inline bool Running(State state) { return state == State::kPending || state == State::kEscaped || state == State::kBackground; }

// ---- What is expected ----
// The Hub's own Profile first, then the other live Hub Profiles in the order given, each once, at most kFirstJoinProfiles of them.
inline std::vector<std::string> ExpectedProfiles(const std::string& hub_profile, const std::vector<std::string>& live_in_order) {
  std::vector<std::string> out;
  if (hub_profile.empty()) return out;
  out.push_back(hub_profile);
  size_t others = 0;
  for (const std::string& id : live_in_order) {
    if (id == hub_profile || std::find(out.begin(), out.end(), id) != out.end()) continue;
    if (others >= mac_sync::kFirstJoinProfiles) break;
    out.push_back(id);
    ++others;
  }
  return out;
}

// Begins the pull: takes the snapshot and the expected ids once (the caller saves the record and reads it back from disk before anything else is done). A record that was begun keeps its snapshot (one saved Hub snapshot, never moved): false, nothing changed.
// Begun BEFORE the first link is made (the relationship and the screen state are saved first): `joining_folder` is the Profile that will be linked to the Hub's own Profile, so that its hidden window can be
// made while it still waits to be linked. No snapshot (the journal's cursor could not be read): nothing is begun, no Profile is made, and the caller tries again.
inline bool Begin(Record* record, bool with_screen, int64_t snapshot_up_to, const std::string& hub_profile, const std::vector<std::string>& live_in_order, const std::string& joining_folder = std::string()) {
  if (record->state != State::kNone || snapshot_up_to < 0 || hub_profile.empty()) return false;
  record->state = with_screen ? State::kPending : State::kBackground;
  record->snapshot_up_to = snapshot_up_to;
  record->hub_profile = hub_profile;
  record->joining_folder = joining_folder;
  record->expected = ExpectedProfiles(hub_profile, live_in_order);
  record->reserved.clear();
  record->mapped.clear();
  record->applied.clear();
  // The marker is never part of the record that begins the pull: it is written after that record is on disk (and, with other Profiles, after their mappings are), and checked (MarkerReady, NoteMarker).
  record->marker = false;
  return true;
}

// ---- Making the Hub's other Profiles ----
struct CreationFacts {
  std::set<std::string> linked_remotes;       // Hub Profile ids a local Profile is linked to
  std::set<std::string> existing_folders;     // local Profile folders that exist (not marked for deletion)
  std::set<std::string> in_flight;            // Hub Profile ids a Profile is being made for right now (this run)
  std::set<std::string> held_remote_ids;      // Hub Profile ids that a local Profile already holds as its own sync id (it is linked by a later round, never made twice)
  std::map<std::string, std::string> pending; // the replica's own store (pending-links.json): Hub Profile id -> the folder made for it, not linked yet
  std::map<std::string, std::string> marker_of;  // folder -> the Hub Profile id its reservation marker names (only folders whose marker was read and is valid): a folder is OURS for a Hub Profile only when this says so
  bool lists_known = false;                   // a round of the replica's lists was read since start (the pending list and the rejoin pairs): nothing is made for a Hub Profile that a list may still name
  std::vector<std::pair<std::string, std::string>> rejoin_pairs;  // (folder, Hub Profile id) of the pairs a rejoin keeps (relink-profiles.json), due or not
  bool signed_in_linked_elsewhere = false;    // the signed-in Profile is already linked to a Hub Profile other than the Hub's own
  std::map<std::string, std::string> folder_profile_id;  // folder -> the Hub Profile id the folder's own pref (crescent.profile_id) holds, for each existing folder that has one: a rejoin's old Profile is OURS BY ID (OwnedById)
  std::vector<std::pair<std::string, std::string>> pending_all;  // EVERY entry of the replica's pending list as (folder, Hub Profile id), not one per Hub Profile: a rejected entry may sit beside the one that replaced it
};
using PendingLink = std::pair<std::string, std::string>;  // (folder, Hub Profile id)
// What one Hub Profile still needs: kNote: a Profile for it exists (made, then a crash before one of the two stores heard of it): its mapping and its pending link are written again, never a second
// Profile. kCreate: none exists; it is made in `folder` (the one reserved for it), or, when `folder` is empty, a new folder is reserved first (nothing was ever reserved, or the Profile that was
// made was deleted before it was linked).
enum class Step { kNote, kCreate };
struct Reconcile {
  std::string remote;
  Step step = Step::kCreate;
  std::string folder;
  bool operator==(const Reconcile&) const = default;
};
// The Hub's own Profile is made first (the signed-in Profile links to it, or the Keep choice makes it): the others follow once it is linked or has its Profile, so the first link is always the Hub's own.
// The Hub's own Profile has no Profile of this Mac's to be linked to when the signed-in Profile went to ITS OWN Hub Profile (a rejoin: `joining_folder` is empty, BeginJoinBeforeLink names it only for the
// Profile that is linked to the Hub's own). It is then made like the other Hub Profiles, and first, so that the rest follow; without it the pull never finishes.
inline bool HubOwnToBeMade(const Record& record) {
  return Running(record.state) && record.kept_apart.empty() && record.joining_folder.empty() && !record.hub_profile.empty();
}
// A kept rejoin pair names a Hub Profile only while its folder still exists: a pair whose folder is gone (or marked for deletion) is never linked, and holds nothing up.
inline bool RejoinNames(const CreationFacts& facts, const std::string& remote) {
  return std::any_of(facts.rejoin_pairs.begin(), facts.rejoin_pairs.end(), [&](const auto& pair) { return pair.second == remote && facts.existing_folders.contains(pair.first); });
}
inline bool HubProfileReady(const Record& record, const std::set<std::string>& linked_remotes) {
  return linked_remotes.contains(record.hub_profile) || record.mapped.contains(record.hub_profile);
}
// A folder is ours for `remote` when it exists AND its reservation marker names `remote`: a directory name alone (a `Profile 3` that another install, a restore or a leftover made) proves nothing, and a
// Profile that is not ours is never adopted, never noted as pending (the replica would link it), never mapped.
inline bool OwnedFolder(const CreationFacts& facts, const std::string& remote, const std::string& folder) {
  if (folder.empty() || !facts.existing_folders.contains(folder)) return false;
  const auto marker = facts.marker_of.find(folder);
  return marker != facts.marker_of.end() && marker->second == remote;
}
// A folder is the Hub Profile's own BY ID when it exists and its own pref (crescent.profile_id) already IS the Hub Profile's id: a rejoin's old Profile (joining again is by ID, never by name). No marker
// names such a folder, and none is needed: the id is the Hub Profile's, so the folder is its Profile and never one a second Profile is made beside.
inline bool OwnedById(const CreationFacts& facts, const std::string& remote, const std::string& folder) {
  if (remote.empty() || folder.empty() || !facts.existing_folders.contains(folder)) return false;
  const auto held = facts.folder_profile_id.find(folder);
  return held != facts.folder_profile_id.end() && held->second == remote;
}
// Ours for `remote`: by the reservation marker (made by this pull) or by the folder's own id (a rejoin's old Profile).
inline bool OwnedFor(const CreationFacts& facts, const std::string& remote, const std::string& folder) {
  return OwnedFolder(facts, remote, folder) || OwnedById(facts, remote, folder);
}
// The Hub Profile ids this pull has a claim on: the expected ones, the Hub's own, and any it reserved a folder for or mapped.
inline std::set<std::string> ClaimedRemotes(const Record& record) {
  std::set<std::string> remotes(record.expected.begin(), record.expected.end());
  if (!record.hub_profile.empty()) remotes.insert(record.hub_profile);
  for (const auto& [remote, folder] : record.reserved) remotes.insert(remote);
  for (const auto& [remote, folder] : record.mapped) remotes.insert(remote);
  return remotes;
}
// A folder the pull itself made or reserved for `remote` (the record names it): an entry for it is the pull's own.
inline bool PullCreated(const Record& record, const std::string& remote, const std::string& folder) {
  const auto mapped = record.mapped.find(remote);
  const auto reserved = record.reserved.find(remote);
  return (mapped != record.mapped.end() && mapped->second == folder) || (reserved != record.reserved.end() && reserved->second == folder);
}
// A pending link (the replica's list: folder -> Hub Profile id) may be consumed by the linker. Linking a pending entry is an approved merge (the Hub's version wins), so:
//  - an entry for a Hub Profile that already has its Profile (it is linked) is never linked a second time: a replacement that was made and linked leaves a rejected entry behind, and that entry must not
//    become eligible when the pull is over;
//  - an entry for a Hub Profile this pull claims is linkable only when its folder is OURS: it exists and its reservation marker (read off the UI thread) names that Hub Profile. A stale entry for a folder that
//    is foreign now (deleted and re-made as an unrelated Profile, or never ours) is skipped, never merged. This holds while the pull runs AND after it is done, for every entry the pull itself created (its
//    record names the folder): a finished pull does not stop validating its own entries. An entry the pull did not create (a Hub Profile added later by the person) is judged by the rules it always had;
//  - an entry the pull has no claim on (a rejoin's old pair) is judged by the rules it always had, and when no pull was ever begun nothing changes.
inline bool PendingLinkMayRun(const Record& record, const CreationFacts& facts, const std::string& remote, const std::string& folder) {
  if (facts.linked_remotes.contains(remote)) return false;
  if (record.state == State::kNone && record.kept_apart.empty()) return true;
  if (!ClaimedRemotes(record).contains(remote)) return true;
  if (record.state == State::kDone && !PullCreated(record, remote, folder)) return true;
  return OwnedFor(facts, remote, folder);
}
// The entries of the replica's pending list that were REJECTED and must be taken off it: an entry for a Hub Profile this pull claims whose folder is not ours (gone, or its marker names another Hub Profile or
// none), once that is certain (a folder that exists is judged only after its marker was read). Left on disk they would become linkable after setup. After the pull is done only the entries it created itself
// are its to judge (PendingLinkMayRun). Never an entry the pull has no claim on.
inline std::vector<PendingLink> RejectedPendingLinks(const Record& record, const CreationFacts& facts, const std::set<std::string>& markers_read) {
  std::vector<PendingLink> out;
  if (record.state == State::kNone && record.kept_apart.empty()) return out;
  const std::set<std::string> claimed = ClaimedRemotes(record);
  for (const PendingLink& link : facts.pending_all) {
    const auto& [folder, remote] = link;
    if (!claimed.contains(remote) || OwnedFor(facts, remote, folder)) continue;
    if (record.state == State::kDone && !PullCreated(record, remote, folder)) continue;
    if (facts.existing_folders.contains(folder) && !markers_read.contains(folder)) continue;  // (not certain yet: its marker is read first)
    if (std::find(out.begin(), out.end(), link) == out.end()) out.push_back(link);
  }
  return out;
}
// What the record forgets when an entry is rejected: a reservation or a mapping that names the rejected folder for that Hub Profile (it is not ours, so a Profile is made again in a folder that is). True when changed.
inline bool ForgetRejected(Record* record, const PendingLink& link) {
  const auto& [folder, remote] = link;
  bool changed = false;
  if (const auto at = record->reserved.find(remote); at != record->reserved.end() && at->second == folder) changed = record->reserved.erase(remote) > 0 || changed;
  if (const auto at = record->mapped.find(remote); at != record->mapped.end() && at->second == folder) changed = record->mapped.erase(remote) > 0 || changed;
  return changed;
}
// The Profile a pull named as the one to be linked to the Hub's own Profile (`joining_folder`, the signed-in one) is wrong for a REJOIN: when that Profile's own id is another live Hub Profile it belongs to that
// one (joining again is by ID), so the record stops naming it as the Hub's own Profile's folder. True when changed. A folder whose id is not read, is the Hub's own, or is not a live Hub Profile is left.
inline bool ForgetStaleJoin(Record* record, const std::map<std::string, std::string>& folder_profile_id, const std::set<std::string>& live_hub_profiles) {
  if (record->joining_folder.empty()) return false;
  const auto own = folder_profile_id.find(record->joining_folder);
  if (own == folder_profile_id.end() || own->second.empty() || own->second == record->hub_profile || !live_hub_profiles.contains(own->second)) return false;
  record->joining_folder.clear();
  return true;
}
// What one Hub Profile still needs (kNote, kCreate: see Step), or nothing. `require_mapping`: the record must hold the Profile's mapping too (every Profile of a running pull does).
inline std::optional<Reconcile> StepFor(const Record& record, const CreationFacts& facts, const std::string& remote, bool require_mapping) {
  const auto pending = facts.pending.find(remote);
  const auto mapped = record.mapped.find(remote);
  const auto reserved = record.reserved.find(remote);
  auto owned = [&](const std::string& folder) { return OwnedFor(facts, remote, folder); };
  std::string folder;
  if (pending != facts.pending.end() && owned(pending->second)) folder = pending->second;
  else if (mapped != record.mapped.end() && owned(mapped->second)) folder = mapped->second;
  else if (reserved != record.reserved.end() && owned(reserved->second)) folder = reserved->second;
  // A folder that holds the Hub Profile's id and is on no list (or whose pair was never made) is its Profile by ID: it is noted, never made a second time.
  if (folder.empty()) {
    for (const auto& [held_folder, held_id] : facts.folder_profile_id) {
      if (held_id == remote && OwnedById(facts, remote, held_folder)) {
        folder = held_folder;
        break;
      }
    }
  }
  if (!folder.empty()) {
    const bool in_pending = pending != facts.pending.end() && pending->second == folder;
    const bool in_record = mapped != record.mapped.end() && mapped->second == folder;
    if (in_pending && (in_record || !require_mapping)) return std::nullopt;
    return Reconcile{remote, Step::kNote, folder};
  }
  // Nothing of ours exists. A reservation that was never used is used now (a folder that exists and is not ours is not a reservation of ours: a new one is reserved); one whose Profile was made, noted and then
  // deleted before it was linked is dropped and a new folder reserved.
  const bool made_before = (pending != facts.pending.end()) || (mapped != record.mapped.end());
  const bool reservation_free = reserved != record.reserved.end() && !made_before && !facts.existing_folders.contains(reserved->second);
  return Reconcile{remote, Step::kCreate, reservation_free ? reserved->second : std::string()};
}
// Every existing folder, while the pull runs: the id in its own pref is read (with the marker) before anything is made, so that a folder that holds a Hub Profile's id and is on no list is never made again.
inline std::set<std::string> FoldersToReadIds(const Record& record, const CreationFacts& facts) {
  if (!Running(record.state) && record.kept_apart.empty()) return {};
  return facts.existing_folders;
}
// The existing folders that the stores name for a Hub Profile this pull makes: their reservation markers are read (off the UI thread) before StepFor decides anything about them.
inline std::set<std::string> FoldersToVerify(const Record& record, const CreationFacts& facts) {
  std::set<std::string> out;
  auto note = [&](const std::string& folder) {
    if (!folder.empty() && facts.existing_folders.contains(folder)) out.insert(folder);
  };
  for (const std::string& remote : ClaimedRemotes(record)) {
    if (const auto at = facts.pending.find(remote); at != facts.pending.end()) note(at->second);
    if (const auto at = record.mapped.find(remote); at != record.mapped.end()) note(at->second);
    if (const auto at = record.reserved.find(remote); at != record.reserved.end()) note(at->second);
  }
  // Every entry of the pending list for a claimed Hub Profile (a rejected one beside its replacement), and, once the pull is done, the entries it created itself.
  const std::set<std::string> claimed = ClaimedRemotes(record);
  for (const PendingLink& link : facts.pending_all) {
    if (!claimed.contains(link.second)) continue;
    if (record.state == State::kDone && !PullCreated(record, link.second, link.first)) continue;
    note(link.first);
  }
  return out;
}
// Reconciles both stores (the record and the replica's pending list) with what exists on disk. Never one that is linked, being made, or already held. The Keep destination (the Hub's own Profile, when the
// person chose to keep their Profile apart) comes FIRST and alone: a start after a crash between that decision and the Profile it asked for makes or adopts that Profile before any other.
inline std::vector<Reconcile> PlanReconcile(const Record& record, const CreationFacts& facts) {
  std::vector<Reconcile> out;
  auto busy = [&](const std::string& remote) { return facts.linked_remotes.contains(remote) || facts.in_flight.contains(remote) || facts.held_remote_ids.contains(remote); };
  // A Hub Profile that a local Profile holds as its own id (a rejoin's old Profile) is never made again, but its Profile may still need noting (its pending link and mapping): only kCreate is held back.
  auto busy_for_create_only = [&](const std::string& remote) { return facts.linked_remotes.contains(remote) || facts.in_flight.contains(remote); };
  if (!record.kept_apart.empty() && !record.hub_profile.empty() && !busy(record.hub_profile)) {
    if (const auto step = StepFor(record, facts, record.hub_profile, Running(record.state))) {
      out.push_back(*step);
      return out;
    }
  }
  // The Hub's own Profile, when nothing here is linked or going to be linked to it: only once the lists that might name a Profile for it were read, only when the signed-in Profile is ALREADY linked to another Hub
// Profile (an empty `joining_folder` alone proves nothing: the pull's first link may have been another rejoin pair, and the signed-in Profile may still go to the Hub's own), and when no Profile holds its id and
// no rejoin pair whose folder exists names it.
  // A reservation for it that was never used (creation failed, or the browser quit before the mapping) is made even when the signed-in Profile is not linked elsewhere any more: nothing else would retry it. A
  // folder that holds its id and is on no list is noted for it (its pending link and mapping), never made again.
  const bool hub_wanted = facts.signed_in_linked_elsewhere || record.reserved.contains(record.hub_profile);
  if (HubOwnToBeMade(record) && facts.lists_known && hub_wanted && !HubProfileReady(record, facts.linked_remotes) && !busy_for_create_only(record.hub_profile) && !RejoinNames(facts, record.hub_profile)) {
    const auto step = StepFor(record, facts, record.hub_profile, /*require_mapping=*/true);
    if (step && !(step->step == Step::kCreate && busy(record.hub_profile))) {
      out.push_back(*step);
      return out;
    }
  }
  if (!Running(record.state) || !HubProfileReady(record, facts.linked_remotes)) return out;
  for (const std::string& remote : record.expected) {
    if (remote == record.hub_profile || busy_for_create_only(remote)) continue;
    const auto step = StepFor(record, facts, remote, /*require_mapping=*/true);
    if (!step || (step->step == Step::kCreate && busy(remote))) continue;
    out.push_back(*step);
  }
  return out;
}
// The folder reserved for `remote`, saved BEFORE its Profile is made. For an expected id that is not the Hub's own, and for the Hub's own only when the Keep choice was made (NoteKeepApart).
inline bool NoteReserved(Record* record, const std::string& remote, const std::string& folder) {
  if (folder.empty()) return false;
  const bool keep_destination = remote == record->hub_profile && (!record->kept_apart.empty() || HubOwnToBeMade(*record));
  if (!keep_destination && (remote == record->hub_profile || std::find(record->expected.begin(), record->expected.end(), remote) == record->expected.end())) return false;
  record->reserved[remote] = folder;
  record->mapped.erase(remote);  // (a mapping to a Profile that is gone)
  return true;
}
// The Keep choice: `kept_folder` stays on this Mac only and the Hub's own Profile (`hub_profile`) will be made in `hub_folder`: both go in one write. A record that was never begun (a rejoin, an earlier build) takes the Hub's
// Profile id so that the decision is still kept. False when there is no folder or no Hub Profile.
inline bool NoteKeepApart(Record* record, const std::string& hub_profile, const std::string& kept_folder, const std::string& hub_folder) {
  if (kept_folder.empty() || hub_folder.empty() || hub_profile.empty()) return false;
  if (record->hub_profile.empty()) record->hub_profile = hub_profile;
  if (record->hub_profile != hub_profile) return false;
  record->kept_apart = kept_folder;
  record->reserved[hub_profile] = hub_folder;
  record->mapped.erase(hub_profile);
  return true;
}
// Once the Hub's own Profile is linked (and the exclusion is in the replica's own kept file) the decision lives there: the record lets go of it, so that a Hub Profile that is later removed is never made again.
inline bool ClearKeepIfLinked(Record* record, const std::set<std::string>& linked_remotes, bool exclusion_noted) {
  if (record->kept_apart.empty() || !exclusion_noted || !linked_remotes.contains(record->hub_profile)) return false;
  record->kept_apart.clear();
  record->reserved.erase(record->hub_profile);
  return true;
}

// Saves that a Profile was made for `remote` (called after the creation callback). Never for an id that is not expected.
inline bool NoteMapped(Record* record, const std::string& remote, const std::string& folder) {
  if (folder.empty() || std::find(record->expected.begin(), record->expected.end(), remote) == record->expected.end()) return false;
  record->mapped[remote] = folder;
  return true;
}
// The first-join marker may be written once every Hub Profile that is made for this Mac has its mapping saved AND the record that holds them is on disk (the caller checks that). A failed creation has
// none: the marker waits and the next start makes it again. A Hub with no other Profile needs no mapping: its marker is written once the record itself is saved.
inline bool MarkerReady(const Record& record) {
  if (!Running(record.state) || record.marker) return false;
  for (const std::string& remote : record.expected) {
    if (remote != record.hub_profile && !record.mapped.contains(remote)) return false;
  }
  return true;
}
// The marker file was written and read back: the record may say so. Never before MarkerReady.
inline bool NoteMarker(Record* record) {
  if (!MarkerReady(*record)) return false;
  record->marker = true;
  return true;
}

// The marker file is written by the replica's own task. A post the replica REFUSES (it is shutting down, or is being replaced) never runs its reply, so a flag set before the post must be cleared when the
// post is refused, and the write tried again later; otherwise every later attempt finds the flag set and the pull can never complete.
struct MarkerPost {
  bool in_flight = false;
};
// A post may be made: the marker is ready and none is on its way. Sets the flag; the caller then posts, and tells MarkerSubmitted what the post answered.
inline bool MarkerBegin(MarkerPost* post, bool ready) {
  if (post->in_flight || !ready) return false;
  post->in_flight = true;
  return true;
}
// The post was submitted. Refused: no reply will ever come, so the flag is cleared here and the caller schedules a retry (the return value). Accepted: the reply clears it (MarkerReplied).
inline bool MarkerSubmitted(MarkerPost* post, bool accepted) {
  if (!accepted) post->in_flight = false;
  return accepted;
}
inline void MarkerReplied(MarkerPost* post) { post->in_flight = false; }

// ---- Reserved folders: an unregistered directory is never adopted ----
// The storage's own counter can be stale, and `Profile N` may already exist on disk without being registered (another install's, a restore, a leftover). A folder is reserved by CLAIMING it: the directory
// is created with a marker file naming the Hub Profile it is for, in a task that may block (the check is on disk, never only in the Profile Attributes). A later retry adopts a folder only when its
// marker names the same Hub Profile; a folder with none, or with another's, is not ours.
inline std::string ReservationMarker(const std::string& remote) { return "crescent-first-pull-reservation 1\n" + remote + "\n"; }
// The Hub Profile id a reservation marker names, or nullopt for text that is not a marker of this build.
inline std::optional<std::string> ReservationOwner(const std::string& text) {
  constexpr std::string_view head = "crescent-first-pull-reservation 1\n";
  if (text.size() <= head.size() || text.compare(0, head.size(), head) != 0 || text.back() != '\n') return std::nullopt;
  std::string remote = text.substr(head.size(), text.size() - head.size() - 1);
  if (remote.empty() || remote.find('\n') != std::string::npos) return std::nullopt;
  return remote;
}
enum class Claim { kTake, kOwned, kForeign };
// `exists`: the directory is there; `marker`: the marker file's text when it can be read; `exclusive`: a NEW reservation (anything that exists is foreign), as against a retry of one.
inline Claim ClaimOf(bool exists, const std::optional<std::string>& marker, const std::string& remote, bool exclusive) {
  if (!exists) return Claim::kTake;
  if (exclusive) return Claim::kForeign;
  return marker && *marker == ReservationMarker(remote) ? Claim::kOwned : Claim::kForeign;
}
// How many candidate folders a new reservation tries before it gives up until the next round.
inline constexpr int kReserveAttempts = 24;

// ---- Applied through the snapshot ----
// What one apply round left of its plan. `planned` actions were planned; at most `limit` (mac_sync::kActionsAtOnce) were run, the rest are `unrun`; of the ones that ran, `failed` were not made
// (the browser refused or could not make them, or their Profile had no readable window). A failed action is planned again by the next round: it is RETRYABLE, so it holds the pull back. What the
// plan skipped (no parent, not representable), held for the person or refused by name is not here: it is an exception, listed on the screen and never waited on.
struct Outstanding {
  size_t unrun = 0, failed = 0;
  size_t Total() const { return unrun + failed; }
};
inline Outstanding OutstandingAfter(size_t planned, const std::vector<bool>& done, size_t limit) {
  Outstanding left;
  const size_t ran = std::min(planned, limit);
  left.unrun = planned - ran;
  for (size_t i = 0; i < ran; ++i) {
    if (i >= done.size() || !done[i]) ++left.failed;
  }
  return left;
}
// What a round wrote. `ids_written` is the ids file (the first of the round's three writes) and `record_written` the published record (the last); a write that failed, or that was never checked, is
// not durable. Called with what the round did, to decide whether its cursor may be counted.
struct RoundWrites {
  bool ids_written = true;
  bool prefs_written = true;
  bool record_written = true;
  bool Durable() const { return ids_written && prefs_written && record_written; }
};
// A round counts toward the pull only when everything it made is durable AND the plan it made after the last batch was empty: a round that made 150 of 150 actions has not seen what those actions
// uncover (a Space's pins, a folder's children), and a round whose last action failed has not applied anything it can say it did. The plan is made again after each batch, until it is empty.
inline bool CountsAsApplied(const RoundWrites& writes, size_t planned, const Outstanding& left) {
  return writes.Durable() && planned == 0 && left.Total() == 0;
}
// Whether another batch is made at once (the plan is redone with what the last batch made) rather than the next round: some action ran and the rounds so far did not pass `limit_rounds`.
inline bool RedoPlan(size_t planned, size_t made, int applies, int limit_rounds) {
  return planned > 0 && made > 0 && applies < limit_rounds;
}
// Called when an apply round was durably written (ids, prefs, record) and CountsAsApplied.
inline void NoteApplied(Record* record, const std::string& remote, int64_t cursor) {
  if (std::find(record->expected.begin(), record->expected.end(), remote) == record->expected.end()) return;
  int64_t& through = record->applied[remote];
  through = std::max(through, cursor);
}

// ---- Done ----
struct TargetFacts {
  bool linked = false;       // a local Profile is linked to this Hub Profile
  bool covered = false;      // that Profile can be read (a window of it is open)
  size_t actions_left = 0;   // planned actions that are applicable and not made yet (mac_sync::ActionsLeftAfter of its plan)
  size_t listed = 0;         // refused, unplaceable or held items: listed on the screen, never waited on
  bool gone = false;         // deleted on the Hub before it was linked here: nothing is left to bring in
};
inline bool TargetDone(const Record& record, const std::string& remote, const TargetFacts& target) {
  if (target.gone) return true;
  const auto applied = record.applied.find(remote);
  return target.linked && target.covered && target.actions_left == 0 && applied != record.applied.end() && applied->second >= record.snapshot_up_to;
}
inline bool IsDone(const Record& record, const std::map<std::string, TargetFacts>& targets) {
  if (!Running(record.state) || record.snapshot_up_to < 0 || record.expected.empty() || !record.marker) return false;
  for (const std::string& remote : record.expected) {
    const auto target = targets.find(remote);
    if (target == targets.end() || !TargetDone(record, remote, target->second)) return false;
  }
  return true;
}

// ---- What the screen shows ----
enum class RowState { kWaiting, kBringing, kDone };
struct Row {
  std::string remote, name;
  RowState state = RowState::kWaiting;
  int have = 0, total = 0;   // items brought in, of the items this Profile has on the Hub
  size_t listed = 0;
};
inline RowState StateOfRow(const Record& record, const std::string& remote, const TargetFacts& target, int have) {
  if (TargetDone(record, remote, target)) return RowState::kDone;
  return target.linked && (have > 0 || target.covered) ? RowState::kBringing : RowState::kWaiting;
}

// What the person is stuck on, if anything (the sync's phase, mac_sync.h View::Phase, in the screen's terms).
enum class Block { kNone, kChoose, kUpdateHub, kOffline, kSignedOut, kError, kRestricted };
// What the screen offers to get past a block. Every block has one.
enum class Way { kNone, kChoose, kUpdateHubHowTo, kTryAgain, kSignInAgain };
// A target Profile's hidden window cannot be made now (shutdown, a policy that forbids browser windows, forced private mode, a Profile that is being deleted): said on the screen (kRestricted); retrying checks again.
// The creation itself asks the browser first and never reaches the factory that would end the process (profile_handoff.cc: CreateNeverShownWindow).
inline Way WayForward(Block block) {
  switch (block) {
    case Block::kNone: return Way::kNone;
    case Block::kChoose: return Way::kChoose;           // Add this Mac's Spaces to my Hub / Keep them on this Mac only, and Keep making a separate Profile
    case Block::kUpdateHub: return Way::kUpdateHubHowTo;  // "Update Crescent Browser on your Hub Mac", and Check again
    case Block::kOffline: return Way::kTryAgain;        // Try again, on the existing back-off
    case Block::kSignedOut: return Way::kSignInAgain;   // the account was signed out or this Mac was removed: Sign in again
    case Block::kError: return Way::kTryAgain;
    case Block::kRestricted: return Way::kTryAgain;     // "This Mac's settings don't allow a browser window for <Profile> now", and Try again
  }
  return Way::kNone;
}

// "Open the browser now" (owner decision 2026-12-09): after this long without progress, the screen offers it next to Try again and the diagnostics. The pull keeps running in the background.
// The clock starts when the person ENTERS the screen (StartClock), never earlier (Mac settings take as long as they take), and only progress toward the saved snapshot restarts it.
inline constexpr int64_t kEscapeAfterMs = 2 * 60 * 1000;
struct Progress {
  int64_t last_progress_ms = 0;
  uint64_t signature = 0;
  bool started = false;
};
// What counts as progress toward the snapshot: an item brought in (never more than the Hub holds of that Profile), a row done, a mapping saved, a Profile linked, a cursor applied. Every term only grows.
inline uint64_t SignatureOf(const Record& record, int items_have, size_t rows_done, size_t linked) {
  uint64_t sum = static_cast<uint64_t>(std::max(0, items_have)) * 1000003ull + rows_done * 10007ull + record.mapped.size() * 101ull + linked * 7ull + (record.marker ? 3ull : 0ull);
  for (const auto& [remote, cursor] : record.applied) sum += static_cast<uint64_t>(std::max<int64_t>(0, cursor)) * 31ull + 1;
  return sum;
}
// The screen was entered: the two minutes begin here with what is already done.
inline void StartClock(Progress* progress, int64_t now_ms, uint64_t signature) {
  if (progress->started) return;
  progress->started = true;
  progress->last_progress_ms = now_ms;
  progress->signature = signature;
}
// Only a signature that grew is progress; a lower one (an item the person removed) or the same one is not.
inline void NoteProgress(Progress* progress, int64_t now_ms, uint64_t signature) {
  if (signature > progress->signature) {
    progress->signature = signature;
    progress->last_progress_ms = now_ms;
  }
}
inline bool EscapeOffered(const Progress& progress, int64_t now_ms) { return progress.started && now_ms - progress.last_progress_ms >= kEscapeAfterMs; }

struct Screen {
  Block block = Block::kNone;
  Way way = Way::kNone;
  bool try_again = false, diagnostics = false, open_now = false;
};
inline Screen DecideScreen(Block block, const Progress& progress, int64_t now_ms) {
  Screen screen;
  screen.block = block;
  screen.way = WayForward(block);
  const bool slow = EscapeOffered(progress, now_ms);
  screen.try_again = slow || block == Block::kOffline || block == Block::kError || block == Block::kRestricted;
  screen.diagnostics = slow;
  screen.open_now = slow;
  return screen;
}

// ---- Leaving the screen ----
// What the screen's "Open the browser now" does to the record: the pull goes on in the background. Never from kDone, and never from a join that had no screen.
inline bool Escape(Record* record) {
  if (record->state != State::kPending) return false;
  record->state = State::kEscaped;
  return true;
}
// How long a failed round waits while the first pull is still running (any Running state, so also after "Open the browser now") or has not begun on a Mac that has no link yet (`unlinked`: it has
// joined and is waiting for its first pull, which is what Welcome's screen shows). The ordinary back-off doubles to five minutes
// (mac_sync::BackoffMs), and a Hub that was off for a few minutes would then leave a Mac that has just joined on its empty Default Profile for up to five more after the Hub is back,
// with nothing on screen to say so. Only the wait is capped: the same one failed round each time, the connect and the read each give up after four seconds (desktop_transport.cc).
inline constexpr int64_t kPullBackoffCapMs = 30 * 1000;
inline int64_t PullBackoffMs(State state, bool unlinked, int failures) {
  const int64_t wait = mac_sync::BackoffMs(failures);
  return Running(state) || (state == State::kNone && unlinked) ? std::min(wait, kPullBackoffCapMs) : wait;
}
inline bool Finish(Record* record) {
  if (!Running(record->state)) return false;
  record->state = State::kDone;
  return true;
}

// ---- A restart ----
enum class Start { kNormal, kShowPullScreen };
// What the next start does. The Local State flag (`crescent.first_pull_pending`) and the record agree while a pull is pending; a flag whose record is gone or unreadable never traps the person on a
// screen that has nothing to show.
inline Start AtStart(const std::optional<Record>& record) {
  return record && record->state == State::kPending ? Start::kShowPullScreen : Start::kNormal;
}
inline bool FlagFor(const Record& record) { return record.state == State::kPending; }

// ---- Windows while the pull is pending (A2) ----
// Session restore, a Dock click, a menu command, a link or a file from another app, and a notification's settings show no browser window while the pull screen is the only thing to see. Windows of
// target Profiles exist, hidden. `reveal_pending`: the pull is done (or left) and its window is not shown yet: the hold lasts until it is, so nothing slips in between.
// The hold belongs to a LIVE first-run flow (the picker's window, which alone can reveal): `flow_live`. A pending record with no flow (the first run was finished some other way, or the picker is gone) holds
// nothing: it would otherwise hide every regular window of every Profile with nothing to show them again.
inline bool BrowserWindowsMayShow(State state) { return state != State::kPending; }
inline bool HoldsWindows(State state, bool reveal_pending, bool flow_live) { return (state == State::kPending && flow_live) || reveal_pending; }
// A record that says pending, while no first-run flow is open and none will be (Chromium's own first-run flag is clear): nobody can finish the screen. The pull goes on in the background instead, as after
// "Open the browser now"; nothing is gated and nothing is lost.
inline bool OrphanedPending(State state, bool flow_live, bool first_run_flag_set) { return state == State::kPending && !flow_live && !first_run_flag_set; }
// Quitting during the pull (the picker's Quit shortcut, which reports an abandoned flow BEFORE its window closes, or a closed window): setup is not finished. `joined_not_begun`: this Mac has joined a Hub in
// Welcome and the pull has not begun yet. While the pull holds the first-run flow, an abandoned flow does NOT mark first run finished, so the next start opens Welcome on the pull screen again.
inline bool HoldsClose(State state, bool joined_not_begun) { return state == State::kPending || (state == State::kNone && joined_not_begun); }
inline bool AbandonedMarksFinished(State state, bool joined_not_begun) { return !HoldsClose(state, joined_not_begun); }
// The local folder of the Profile a Hub Profile belongs to: the one that is linked to it, else the one made for it, else (the Hub's own Profile, before its link) the one that is to be linked.
inline std::string FolderOfRemote(const Record& record, const std::map<std::string, std::string>& linked_folder_by_remote, const std::string& remote) {
  if (const auto linked = linked_folder_by_remote.find(remote); linked != linked_folder_by_remote.end()) return linked->second;
  if (const auto mapped = record.mapped.find(remote); mapped != record.mapped.end()) return mapped->second;
  if (remote == record.hub_profile) return record.joining_folder;
  return std::string();
}
// The Profile windows to make hidden: one per target Profile that is linked, mapped or about to be linked and has no window yet. (`has_window_by_folder` has an entry only for a Profile that is loaded: a
// folder with no entry is loaded first, see FoldersToLoad.)
inline std::vector<std::string> WindowsToPrepare(const Record& record, const std::map<std::string, bool>& has_window_by_folder, const std::map<std::string, std::string>& linked_folder_by_remote) {
  std::vector<std::string> out;
  if (record.state != State::kPending) return out;
  for (const std::string& remote : record.expected) {
    const std::string folder = FolderOfRemote(record, linked_folder_by_remote, remote);
    if (folder.empty()) continue;
    const auto window = has_window_by_folder.find(folder);
    if (window != has_window_by_folder.end() && !window->second && std::find(out.begin(), out.end(), folder) == out.end()) out.push_back(folder);
  }
  return out;
}
// The folders of target Profiles that exist but are not loaded (a restart): their Profiles are loaded asynchronously, because GetProfileByPath only finds a Profile that is loaded already.
inline std::vector<std::string> FoldersToLoad(const Record& record, const std::map<std::string, std::string>& linked_folder_by_remote, const std::set<std::string>& loaded_folders, const std::set<std::string>& existing_folders) {
  std::vector<std::string> out;
  if (record.state != State::kPending) return out;
  for (const std::string& remote : record.expected) {
    const std::string folder = FolderOfRemote(record, linked_folder_by_remote, remote);
    if (folder.empty() || loaded_folders.contains(folder) || !existing_folders.contains(folder) || std::find(out.begin(), out.end(), folder) != out.end()) continue;
    out.push_back(folder);
  }
  return out;
}

// ---- After "Open the browser now": the Profiles made for the Hub's library are still filled ----
// The pull screen is gone, but a Profile made for a Hub Profile (or the one to be linked to the Hub's own) that is not linked yet can only be read, and so linked and filled, while it has a window. Without one
// it waits until the person happens to open it. So, after an escape, each such Profile keeps getting a window that is never shown (the same kind the pull makes, and handed off hidden like one), until it is
// linked: `waiting_folders` are the folders the link step could not read yet (MacSync's waiting list). Only a Profile this pull owns (a target of `expected`) is in it, never the one the person chose to keep
// apart, and never a linked one. Before the escape the pull's own rules apply (WindowsToPrepare), and after the pull is done nothing is made.
inline std::vector<std::string> AfterEscapeFolders(const Record& record, const std::map<std::string, std::string>& linked_folder_by_remote, const std::vector<std::string>& waiting_folders) {
  std::vector<std::string> out;
  if (record.state != State::kEscaped) return out;
  std::set<std::string> linked_folders;
  for (const auto& [remote, folder] : linked_folder_by_remote) linked_folders.insert(folder);
  for (const std::string& remote : record.expected) {
    const std::string folder = FolderOfRemote(record, linked_folder_by_remote, remote);
    if (folder.empty() || folder == record.kept_apart || linked_folders.contains(folder)) continue;
    if (std::find(waiting_folders.begin(), waiting_folders.end(), folder) == waiting_folders.end()) continue;
    if (std::find(out.begin(), out.end(), folder) == out.end()) out.push_back(folder);
  }
  return out;
}
// The ones of those that are loaded and have no window yet (`has_window_by_folder` has an entry only for a loaded Profile).
inline std::vector<std::string> AfterEscapeWindowsToPrepare(const Record& record, const std::map<std::string, bool>& has_window_by_folder, const std::map<std::string, std::string>& linked_folder_by_remote,
                                                            const std::vector<std::string>& waiting_folders) {
  std::vector<std::string> out;
  for (const std::string& folder : AfterEscapeFolders(record, linked_folder_by_remote, waiting_folders)) {
    const auto window = has_window_by_folder.find(folder);
    if (window != has_window_by_folder.end() && !window->second) out.push_back(folder);
  }
  return out;
}
// The ones that exist on disk but are not loaded (a restart): loaded first, as before the escape.
inline std::vector<std::string> AfterEscapeFoldersToLoad(const Record& record, const std::map<std::string, std::string>& linked_folder_by_remote, const std::set<std::string>& loaded_folders,
                                                         const std::set<std::string>& existing_folders, const std::vector<std::string>& waiting_folders) {
  std::vector<std::string> out;
  for (const std::string& folder : AfterEscapeFolders(record, linked_folder_by_remote, waiting_folders)) {
    if (!loaded_folders.contains(folder) && existing_folders.contains(folder)) out.push_back(folder);
  }
  return out;
}

// ---- The reveal (A1, A2) ----
// On success, the prepared window of the Hub-hosting Profile id is shown; the others stay hidden and are marked handed off, so that a restart restores them hidden, as after a Space switch.
struct Reveal {
  std::string primary;                // the local folder of the Hub's own Profile, "" when it has none (then the first other one is shown, so a window always opens)
  std::vector<std::string> hidden;    // the others
};
inline Reveal PlanReveal(const Record& record, const std::map<std::string, std::string>& linked_folder_by_remote) {
  Reveal reveal;
  std::vector<std::string> folders;
  for (const std::string& remote : record.expected) {
    const std::string folder = FolderOfRemote(record, linked_folder_by_remote, remote);
    if (!folder.empty() && std::find(folders.begin(), folders.end(), folder) == folders.end()) folders.push_back(folder);
    if (remote == record.hub_profile) reveal.primary = folder;
  }
  if (reveal.primary.empty() && !folders.empty()) reveal.primary = folders.front();
  for (const std::string& folder : folders) {
    if (folder != reveal.primary) reveal.hidden.push_back(folder);
  }
  return reveal;
}
// The reveal needs a window to show: the planned primary's or the one of the Profile Welcome ran in, each either open already or one the browser may make now (a policy can forbid browser windows, a Profile can be
// shutting down). When the pull is owed a reveal and there is none, setup does NOT end: first run stays unfinished (its Welcome window stays on the pull screen, which says what is restricted), nothing is
// drained and nothing is lost. "Open the browser now" is refused the same way (it would end setup with no window).
inline bool WindowPossible(bool primary_open, bool primary_may_make, bool fallback_open, bool fallback_may_make) {
  return primary_open || primary_may_make || fallback_open || fallback_may_make;
}
inline bool RevealBlocked(bool reveal_owed, bool window_possible) { return reveal_owed && !window_possible; }
// The Profile folders this pull owns: every window the pull holds belongs to one of these (the Hub's Profiles, as linked or made for it, the Profile that is to be linked, the one kept apart, the folders reserved
// for it, and `extra`: the Profile Welcome runs in). A regular window of any other Profile is not the pull's to hold: it shows and activates as always.
inline std::set<std::string> TargetFolders(const Record& record, const std::map<std::string, std::string>& linked_folder_by_remote, const std::string& extra) {
  std::set<std::string> folders;
  for (const std::string& remote : record.expected) {
    if (const std::string folder = FolderOfRemote(record, linked_folder_by_remote, remote); !folder.empty()) folders.insert(folder);
  }
  for (const auto& [remote, folder] : record.mapped) folders.insert(folder);
  for (const auto& [remote, folder] : record.reserved) folders.insert(folder);
  if (!record.joining_folder.empty()) folders.insert(record.joining_folder);
  if (!record.kept_apart.empty()) folders.insert(record.kept_apart);
  if (!extra.empty()) folders.insert(extra);
  return folders;
}
inline bool HoldsFolder(const Record& record, const std::map<std::string, std::string>& linked_folder_by_remote, const std::string& extra, const std::string& folder) {
  return !folder.empty() && TargetFolders(record, linked_folder_by_remote, extra).contains(folder);
}
// ---- What is asked of the browser while it is held back (A2) ----
// Chromium's original startup requests (the command line's pages, a file, the first-run pages), a link or a file another app opens, a notification's "settings", the Dock icon and the menu's New Tab or
// New Window are all queued while the pull holds the browser's windows, and delivered ONCE, in order, into the window that is revealed. Nothing is dropped and nothing makes a window of its own: a held
// request is a tab in the prepared window (never a Quick Window or a window of its own), in the Profile it named when it named one.
// The order is the order of asking. Chromium's own startup request is the first thing that was asked (the launch itself), but it reaches this queue when the first-run flow ends, after anything asked during
// the pull: it is put in FRONT (PrependStartup), and only by the pull that owns the continuation (the caller's decision, MacSync::TakeRevealOwed).
enum class Intent { kUrl, kNewTab, kNotificationSettings };
struct Request {
  Intent intent = Intent::kUrl;
  std::string url;
  bool untrusted = false;   // the launch came from outside (a file, a link from another app): only a web page is opened for it
  std::string profile;      // the local folder of the Profile the request named (an external link's Profile, the startup Profile); "" when it named none: the revealed window's
  bool operator==(const Request&) const = default;
};
inline constexpr size_t kMaxQueued = 64;
struct Queue {
  std::vector<Request> items;
  bool delivered = false;   // Drain was called: the browser is no longer held, so nothing queues any more
};
inline bool IsWebUrl(const std::string& url) { return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0; }
// Whether a page may be opened for a request: an empty or javascript: address never; one from an untrusted launch only when it is a web page.
inline bool UrlMayOpen(const std::string& url, bool untrusted) {
  if (url.empty() || url.rfind("javascript:", 0) == 0) return false;
  return !untrusted || IsWebUrl(url);
}
// Queues a request while the windows are held: true (queued, the caller opens nothing); false when nothing holds them (the caller opens it as always). The same address twice in a row is one.
inline bool Enqueue(Queue* queue, bool holding, const Request& request) {
  if (!holding || queue->delivered) return false;
  if (queue->items.size() >= kMaxQueued) return true;  // held, and too many to keep: dropped, never opened as a window of its own
  if (!queue->items.empty() && queue->items.back() == request) return true;
  queue->items.push_back(request);
  return true;
}
// Chromium's original startup request goes FIRST: it was asked before anything the person asked during setup. The bound is the same; the oldest are kept.
inline bool PrependStartup(Queue* queue, const std::vector<Request>& startup) {
  if (queue->delivered) return false;
  std::vector<Request> merged;
  for (const Request& request : startup) {
    if (merged.size() >= kMaxQueued) break;
    if (!merged.empty() && merged.back() == request) continue;
    merged.push_back(request);
  }
  for (const Request& request : queue->items) {
    if (merged.size() >= kMaxQueued) break;
    merged.push_back(request);
  }
  queue->items = std::move(merged);
  return true;
}
// What is delivered into the revealed window: the queue in order, pages the launch may not open dropped, every New Tab or New Window one tab, one notification settings page. Once: a second call is empty.
inline std::vector<Request> Drain(Queue* queue) {
  std::vector<Request> out;
  if (std::exchange(queue->delivered, true)) return out;
  bool new_tab = false, settings = false;
  for (const Request& request : queue->items) {
    switch (request.intent) {
      case Intent::kUrl:
        if (UrlMayOpen(request.url, request.untrusted)) out.push_back(request);
        break;
      case Intent::kNewTab:
        if (!std::exchange(new_tab, true)) out.push_back(request);
        break;
      case Intent::kNotificationSettings:
        if (!std::exchange(settings, true)) out.push_back(request);
        break;
    }
  }
  queue->items.clear();
  return out;
}
// No window received the queue (the one that was to be revealed could not be made after all): nothing is dropped. Every page the launch may open is taken out in order, KEEPING the Profile it named ("" when it
// named none), to wait for a window (they are saved in Local State: Defer, SaveWaiting); the held windows are released. New Tab, New Window and notification settings are not pages and are not kept.
inline std::vector<Request> KeepWithoutWindow(Queue* queue) {
  std::vector<Request> out;
  for (const Request& request : Drain(queue)) {
    if (request.intent == Intent::kUrl) out.push_back(request);
  }
  return out;
}
// Where a request goes. A request that named no Profile goes into the revealed (primary) window. One that named a Profile with a prepared window goes into that window. One that named a Profile with NO
// prepared window (the Default Profile the person kept apart, say) is never turned into a tab of another Profile (that page would load with the wrong Profile's cookies and history): it waits, named, until
// that Profile's own ordinary window is ready (kNamed).
enum class Where { kPrimary, kPrepared, kNamed };
struct Placement {
  Where where = Where::kPrimary;
  std::string folder;  // the Profile folder for kPrepared and kNamed
  bool operator==(const Placement&) const = default;
};
inline Placement PlaceRequest(const Request& request, const std::set<std::string>& prepared_folders) {
  if (request.profile.empty()) return {Where::kPrimary, std::string()};
  return {prepared_folders.contains(request.profile) ? Where::kPrepared : Where::kNamed, request.profile};
}
// Requests that wait for a named Profile's window. Bounded like the queue (the oldest are kept); the same request twice in a row is one.
inline bool Defer(std::vector<Request>* waiting, const Request& request) {
  if (waiting->size() >= kMaxQueued) return false;
  if (!waiting->empty() && waiting->back() == request) return true;
  waiting->push_back(request);
  return true;
}
// What becomes of the requests waiting for one Profile folder: kWait (its window is not ready yet: it is loaded and given its window as soon as the browser may make one), kDeliver (its window is ready),
// kDrop (the Profile is gone from disk: nothing can ever open the page there, and it is never opened in another Profile).
enum class Fate { kWait, kDeliver, kDrop };
inline Fate FateOfWaiting(bool profile_exists, bool window_ready) {
  if (!profile_exists) return Fate::kDrop;
  return window_ready ? Fate::kDeliver : Fate::kWait;
}

// ---- The record as text ----
// Lines: "crescent-first-pull 1", "state <name>", "snapshot <n>", "hub <id>", "expect <id>"..., "join <folder>", "reserve <id> <folder>"..., "map <id> <folder>"..., "marker 1", "applied <id> <n>"..., "kept <folder>". A line this build does not know makes the whole record
// unreadable (nullopt): it is then treated as none (AtStart), never as half a pull. Folder names may contain spaces and end the line.
inline std::string Serialize(const Record& record) {
  std::ostringstream out;
  out << "crescent-first-pull 1\n";
  out << "state " << StateName(record.state) << "\n";
  out << "snapshot " << record.snapshot_up_to << "\n";
  out << "hub " << record.hub_profile << "\n";
  for (const std::string& remote : record.expected) out << "expect " << remote << "\n";
  if (!record.joining_folder.empty()) out << "join " << record.joining_folder << "\n";
  for (const auto& [remote, folder] : record.reserved) out << "reserve " << remote << " " << folder << "\n";
  for (const auto& [remote, folder] : record.mapped) out << "map " << remote << " " << folder << "\n";
  if (record.marker) out << "marker 1\n";
  for (const auto& [remote, cursor] : record.applied) out << "applied " << remote << " " << cursor << "\n";
  if (!record.kept_apart.empty()) out << "kept " << record.kept_apart << "\n";
  return out.str();
}
inline std::optional<Record> Parse(std::string_view text) {
  Record record;
  std::istringstream in{std::string(text)};
  std::string line;
  if (!std::getline(in, line) || line != "crescent-first-pull 1") return std::nullopt;
  bool state_seen = false;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    const size_t space = line.find(' ');
    if (space == std::string::npos) return std::nullopt;
    const std::string key = line.substr(0, space), rest = line.substr(space + 1);
    auto number = [](const std::string& value) -> std::optional<int64_t> {
      if (value.empty() || value.size() > 18) return std::nullopt;
      size_t at = 0;
      if (value[0] == '-') at = 1;
      if (at == value.size()) return std::nullopt;
      for (size_t i = at; i < value.size(); ++i) {
        if (value[i] < '0' || value[i] > '9') return std::nullopt;
      }
      return std::stoll(value);
    };
    if (key == "state") {
      const auto state = StateFromName(rest);
      if (!state) return std::nullopt;
      record.state = *state;
      state_seen = true;
    } else if (key == "snapshot") {
      const auto value = number(rest);
      if (!value) return std::nullopt;
      record.snapshot_up_to = *value;
    } else if (key == "hub") {
      record.hub_profile = rest;
    } else if (key == "expect") {
      if (!mac_sync::ValidProfileNodeId(rest)) return std::nullopt;
      record.expected.push_back(rest);
    } else if (key == "join") {
      if (rest.empty()) return std::nullopt;
      record.joining_folder = rest;
    } else if (key == "reserve") {
      const size_t cut = rest.find(' ');
      if (cut == std::string::npos || cut == 0 || cut + 1 >= rest.size()) return std::nullopt;
      record.reserved[rest.substr(0, cut)] = rest.substr(cut + 1);
    } else if (key == "map") {
      const size_t cut = rest.find(' ');
      if (cut == std::string::npos || cut == 0 || cut + 1 >= rest.size()) return std::nullopt;
      record.mapped[rest.substr(0, cut)] = rest.substr(cut + 1);
    } else if (key == "kept") {
      if (rest.empty()) return std::nullopt;
      record.kept_apart = rest;
    } else if (key == "marker") {
      record.marker = rest == "1";
    } else if (key == "applied") {
      const size_t cut = rest.find(' ');
      if (cut == std::string::npos || cut == 0) return std::nullopt;
      const auto value = number(rest.substr(cut + 1));
      if (!value) return std::nullopt;
      record.applied[rest.substr(0, cut)] = *value;
    } else {
      return std::nullopt;
    }
  }
  if (!state_seen) return std::nullopt;
  if (record.state != State::kNone && (record.snapshot_up_to < 0 || record.hub_profile.empty() || record.expected.empty() || record.expected.front() != record.hub_profile)) return std::nullopt;
  return record;
}

}  // namespace crescent::first_pull

#endif  // CRESCENT_FIRST_PULL_POLICY_H_
