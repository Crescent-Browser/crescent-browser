// Copyright 2026 Crescent Authors. MIT License.
// The rules of a joined Mac's sync (crescent/mac_sync.cc; docs/design/mac-to-mac-sync.md), pure so that mac_sync_smoke can check them without a browser: whether the loop may run, when a
// round runs, when it may send, the order things are written in, how much is made at once, how long a failure waits, and which Profile is a starter Profile that links with no question.
// No Chromium types.
#ifndef CRESCENT_MAC_SYNC_POLICY_H_
#define CRESCENT_MAC_SYNC_POLICY_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/computer_word.h"

namespace crescent::mac_sync {

// ---- Whether the loop runs at all ----
struct Eligibility {
  bool replica_past_first_pull = false;  // the replica's phase is one of selectProfile, projectProfile, profileMissing, ready (cloud_account_policy.h: ReplicaFirstPullDone)
  bool joined = false;                   // the joined fact: this Mac finished its first full pull from the Hub it holds (CloudAccount::ReplicaJoined)
  bool saved_replica_is_this_accounts = false;
  bool join_paused = false;              // the manual QA enrollment's own Stop only: a signed-in Mac has no way to stop (2026-12-06, see "Leaving the Hub" below)
  bool revoked = false;                  // the Hub removed this Mac
  bool shut_down = false;
  bool forgetting = false;               // the replica's folder is being deleted
  bool qa = false;                       // the manual QA enrollment (--crescent-join-hub-qa): no account stands behind it
};
inline bool MayRun(const Eligibility& e) {
  if (e.shut_down || e.forgetting || e.revoked || !e.replica_past_first_pull) return false;
  if (e.qa) return !e.join_paused;  // (the QA enrollment has no account: its own Stop is `join_paused`)
  return e.joined && e.saved_replica_is_this_accounts;  // a signed-in Mac cannot be stopped: `join_paused` is not looked at
}

// Whether the Hub that the manual QA enrollment paired with is a test Hub. The enrollment's flag alone does not say so: a developer's build can pair with their own Hub. A test Hub is on this computer
// (a loopback `host`), or said it is one when this computer paired with it (native/core/sync/tools/dev_hub.cc; `said`).
inline bool IsTestHub(std::string_view host, bool said) {
  return said || host.starts_with("127.");
}
// Whether a test run may make its edits (--crescent-mac-sync-qa-edits) in the library that is open, and write what is in it to its trace: only a test library, never a person's. That is a test Hub of the
// manual QA enrollment (`test_hub`), or a hosted library whose sync service is the one on this computer that this run named (`run_origin`, empty when it named none).
inline bool MayEditForTest(bool test_hub, std::string_view open_hosted_origin, std::string_view run_origin) {
  return test_hub || (!run_origin.empty() && open_hosted_origin == run_origin);
}

// ---- Which card Settings > Account shows for the sync of this Mac ----
// A Mac that joined a Hub shows the joined Mac's card (JoinHubCard), which has the sync's rows. (Until 2026-12-06 it also had "Stop syncing this Mac" and, once stopped, the words and a Connect
// button; a Mac signed in to an account that has a Hub cannot stop any more, so that state no longer exists.)
struct SyncCardFacts {
  bool qa = false;                       // the manual QA enrollment
  bool has_account_replica = false;      // this account's pairing is open on this Mac and it is a joining Mac now
  // The Settings page is of a Profile that is not the signed-in account's but that this Mac keeps in step with its Hub (one that "Add" made, or a Profile of its own that was linked): the Hub Mac's
  // card says "This directory belongs to a Hub client. Reopen it in client mode." there, which is not true of anything, so the joined Mac's card (what this Mac syncs, and Stop) is shown.
  bool profile_linked_here = false;
  // The Hub Mac removed this Mac: its pairing is still saved (and open), so the joined Mac's card is the one that says so, not the Hub Mac's "Phone sync" (J16). A removed Mac is signed out as
  // soon as it learns it (RemovedMacStep below), so this is the short time before that.
  bool replica_revoked = false;
};
inline bool ShowsJoinedMacCard(const SyncCardFacts& f) {
  return f.qa || f.has_account_replica || f.profile_linked_here || f.replica_revoked;
}

// ---- A Profile that is not signed in itself on a Mac where another Profile is (an "added" Profile) ----
// Signing in a second Profile on one Mac is refused by the sync (one account per Mac), so a Profile of this Mac that is not signed in must never be offered a sign-in when the Mac's account is
// signed in on another Profile and the Mac syncs through it. Settings > Account and Welcome use that account (Welcome step 11 reads "Your Hub is on this Mac." / "Your Hub is here." as for the
// signed-in Profile). Found on two real Macs, 2026-12-06: both said "Sign in or create an account…" for an added Profile.
//   kOwn               the Profile is on its own (it may sign in itself)
//   kThroughMacAccount this Mac's account keeps the Profile's Spaces, folders and pins in step (the Hub Mac hosts every Profile; on a joined Mac, a Profile linked to a Hub Profile)
//   kNotSynced         the Mac syncs through that account but this Profile is not kept in step (a joined Mac's Profile that was let go, e.g. after the Hub Mac deleted its Profile;
//                      on the Hub Mac one that holds another account's library)
enum class ProfileAccountLine { kOwn, kThroughMacAccount, kNotSynced };
struct SignedOutProfileFacts {
  bool regular = true;                  // a regular Profile (not private, not Guest)
  bool another_profile_signed_in = false;  // exactly one other Profile of this browser is signed in, and this one is not
  bool hub_mac = false;                 // that account hosts this Mac's Hub
  bool joined_mac = false;              // that account's pairing with a Hub on another Mac is saved here
  bool linked = false;                  // (joined Mac) this Profile is linked to a Hub Profile
  bool kept_from_hub = false;           // (Hub Mac) it holds another account's library, which this Hub leaves alone (synced_accounts.h)
};
inline ProfileAccountLine AccountLineOf(const SignedOutProfileFacts& f) {
  if (!f.regular || !f.another_profile_signed_in) return ProfileAccountLine::kOwn;
  if (f.hub_mac) return f.kept_from_hub ? ProfileAccountLine::kNotSynced : ProfileAccountLine::kThroughMacAccount;
  if (f.joined_mac) return f.linked ? ProfileAccountLine::kThroughMacAccount : ProfileAccountLine::kNotSynced;
  return ProfileAccountLine::kOwn;
}

// ---- Leaving the Hub (owner decision 2026-12-06) ----
// The Hub is the single source of truth for an account: every Crescent signed in to an account that has a Hub is on that Hub. A joined Mac cannot stop syncing or "go on without multi-device
// sync"; the only way out is signing out of the account, and everything on the Mac stays, local only. Signing in again to the same account goes back onto the Hub with the pairing and the
// Profile links this Mac kept (CloudAccount::Forget closes the pairing, keeps it on disk; UseAccountRelationship opens it again). An account with NO Hub yet may still be used without sync.
// Moving a working Hub to another computer is a separate piece of work (issue #274).

// What the Hub Mac's Remove does to the removed Mac, the next time that Mac learns it (its pairing says DEVICE_REVOKED):
//   kSignOutAndTell  signed in, and the Hub removed this Mac: it is signed out of the account in every Profile, and says so in plain words (kSignedOutByHubText);
//   kRejoin          a person signed in again after that, in this Profile: the removed pairing is set aside (never deleted; the Profile links are kept, see Relink below) and the join starts as a new Mac;
//   kNothing         not removed, or not signed in.
// There is no "signed in, account without a Hub" state for a removed Mac: its account has a Hub.
enum class RemovedMacStep { kNothing, kSignOutAndTell, kRejoin };
// THE ONE RULE: a computer that was removed never comes back without a real sign-in by a person. A session that was saved before the removal is no sign-in, in whatever Profile it is and whatever brought it back
// (a start, a crash, an update, another try). `signed_in_since`: a person signed in, in this Profile, after the removal was known here.
inline RemovedMacStep StepForRemovedMac(bool signed_in, bool pairing_revoked, bool signed_in_since) {
  if (!signed_in || !pairing_revoked) return RemovedMacStep::kNothing;
  return signed_in_since ? RemovedMacStep::kRejoin : RemovedMacStep::kSignOutAndTell;
}
// What the removed Mac is told, in Settings (the sign-in card) and in Welcome (welcome.js has the same words). Never the raw code "DEVICE_REVOKED", and never a promise it cannot keep.
inline constexpr std::string_view kSignedOutByHubText =
    "Your " CRESCENT_HUB_COMPUTER " signed this " CRESCENT_COMPUTER " out. Everything on this " CRESCENT_COMPUTER " stays here. Sign in again to rejoin your Hub.";
// While the removed Mac has learned it but is not signed out yet (a few seconds), and for a QA enrollment that has no account.
inline constexpr std::string_view kRemovedByHubText =
    "Your " CRESCENT_HUB_COMPUTER " removed this " CRESCENT_COMPUTER ", so it no longer syncs. Everything on this " CRESCENT_COMPUTER " stays as it is, and nothing more is sent to or taken from your Hub.";

// A computer that hosts the account's Hub cannot sign out of the account: every other device would lose its Hub. The way to give a working Hub up is to move it to another computer of the
// account (issue #274; hub_move_policy.h): once that one is the Hub, this one is a joined computer and signs out as any joined computer does. With no second computer the answer stays "it stays
// signed in".
// Two Profiles of one computer can be signed in to the same account (the Hub computer's Default and a second Profile). The computer then still has a Profile signed in to the Hub's account
// when one of them signs out, and that other Profile keeps the Hub: only the LAST Profile signed in to the Hub's account is held (owner rule 2026-12-12: the Hub computer keeps at least one
// Profile signed in to the Hub's account). `profiles_signed_in_to_account` counts the Profiles of this computer signed in to this account, this one included; the default (1) is "this one only".
inline bool MaySignOut(bool hosts_hub, int profiles_signed_in_to_account = 1) { return !hosts_hub || profiles_signed_in_to_account >= 2; }

// A linked Profile's NAME is synced both ways on a joined Mac, under the rule every synced name has (docs/design/mac-to-mac-sync.md section 5; owner decision 2026-12-07): the Hub's name
// is taken when this Mac has not changed its own since it last told the Hub; a rename made here is sent; both renamed: this Mac's stands and is sent, and the one the Hub got last ends up on
// both Macs (the Hub's order decides, never a clock). The core does all of it (native/core/sync/apply.h: ApplyOptions::profile_names and adopt_profile_names; publisher.h:
// Published::Entry::name_synced); this Mac sets both options, and only a Profile that is open is renamed (its prefs are the name). A Profile linked by an earlier build, or just linked, first
// takes the Hub's name (the record is marked), so that the name an older build left different from the Hub's is never sent over it. A Profile kept on this Mac only is not linked and keeps
// its own name.
inline constexpr std::string_view kHubMacSignOutBlockedText =
    "This computer is your Hub, so it stays signed in: your other devices sync through it. To sign out, first make another computer your Hub in its Settings › Account.";

// ---- Phone sync's Turn Off on the Hub Mac (owner decision 2026-12-06) ----
// Turning the Hub off stops it for every device of the account: the joined Macs and the phones sync through it. A Mac that hosts an account's Hub therefore has no Turn Off (Settings > Account, in
// the running card, the error card and the Recovery Kit card; the Hub still starts and stops with the browser, and Undo Hub setup / retiring an old Hub still stop it through their own paths).
//   hosts_hub_here   the signed-in account's Hub is on this Mac (CloudAccount::HostsHubHere: the account service named this Mac the host, or Local State records the account as the owner)
//   hub_owner_here   Local State names an account as the owner of the Hub on this Mac (crescent.hub_owner), signed in or not: a session that ended does not make the Hub a loose one
// A Mac with neither (no account has a Hub on it: phone sync turned on by hand with nobody signed in) keeps Turn Off: no other device's only source of truth stops with it.
inline bool OffersTurnOff(bool hosts_hub_here, bool hub_owner_here) { return !hosts_hub_here && !hub_owner_here; }

// Whether the Hub starts when the browser starts. Normally it does when the Mac's `enabled` mark is there (written by the first Turn On). An earlier build's Turn Off deleted the mark and left
// the Hub's vault on disk, so a Hub that belongs to an account (hub_owner_here) and still has its vault (vault_on_disk) starts again without the mark, and the start writes the mark back.
// A Mac with no account's Hub on it stays off until the person turns it on.
inline bool StartsHubAtLaunch(bool enabled_mark, bool hub_owner_here, bool vault_on_disk) { return enabled_mark || (hub_owner_here && vault_on_disk); }

// A Mac that an earlier build left "stopped" (Settings > Stop syncing this Mac, or "Use without multi-device sync" on the connecting step: the pref crescent.sync_join_paused) is not stopped
// by this build. On the next start the mark is cleared and the Mac connects to its Hub like any signed-in Mac: one that had joined resumes with its kept pairing and links; one that had not
// finished joining is brought back to the connecting step (Welcome opens again when it had been finished without the Hub).
enum class LegacyStop { kNone, kResume, kResumeAndReopenWelcome };
inline LegacyStop TreatLegacyStop(bool mark_set, bool signed_in, bool account_known, bool joined_hub, bool welcome_finished) {
  if (!mark_set || !signed_in) return LegacyStop::kNone;
  return (welcome_finished && account_known && !joined_hub) ? LegacyStop::kResumeAndReopenWelcome : LegacyStop::kResume;
}

// ---- Joining again by ID, never by name (owner decision 2026-12-06) ----
// When a removed Mac joins again its old client folder is set aside whole, and the links it held (local Profile folder -> Hub Profile id; nothing secret) go to the next join's own folder
// (kRelinkFile). Right after that pairing, before any question is asked, every old pair whose local Profile still exists and whose Hub Profile is still a live Profile of the Hub is
// linked again, seeded like a first link (the Hub's version wins; nothing is removed on either side). What is left goes through the usual questions, so no Profile is made twice.
struct LinkPair {
  std::string folder, remote;  // the local Profile's folder name, the Hub Profile's id
  bool operator==(const LinkPair&) const = default;
};
// Who `hub.mac` may name: the Hub ids of the Profiles signed in as the Hub's host (`hosts`: folder -> id) that the Hub does not leave out (say Default still holding another
// account's library), by folder name. HubMacProfile takes the first of them that the tree has.
inline std::vector<std::string> HubMacCandidates(const std::map<std::string, std::string>& hosts, const std::set<std::string>& excluded) {
  std::vector<std::string> out;
  for (const auto& [folder, id] : hosts) {
    if (!excluded.contains(folder)) out.push_back(id);
  }
  return out;
}

inline constexpr char kRelinkFile[] = "relink-profiles.json";  // {"links":[{"folder","remote"}]} in the new pairing's client folder
inline std::vector<LinkPair> RelinkablePairs(const std::vector<LinkPair>& old_pairs, const std::set<std::string>& local_folders_present, const std::set<std::string>& live_hub_profiles,
                                              const std::set<std::string>& linked_folders, const std::set<std::string>& taken_remotes) {
  std::vector<LinkPair> out;
  std::set<std::string> folders = linked_folders, remotes = taken_remotes;
  for (const LinkPair& pair : old_pairs) {
    if (pair.folder.empty() || pair.remote.empty()) continue;
    if (!local_folders_present.contains(pair.folder) || !live_hub_profiles.contains(pair.remote)) continue;
    if (folders.contains(pair.folder) || remotes.contains(pair.remote)) continue;  // a Profile and a Hub Profile are linked once, to each other
    folders.insert(pair.folder);
    remotes.insert(pair.remote);
    out.push_back(pair);
  }
  return out;
}

// ---- The signed-in Profile's first link: which Hub Profile it belongs to ----
// The Profile the account is signed in on is linked to the Hub Mac's own Profile (and asked about, when it has a library of its own) only when it has no Hub Profile of its own. A rejoin's Profile already
// belongs to one: its own id (crescent.profile_id) IS a live Hub Profile's id, or its pair is on the pending list or kept for a rejoin (relink-profiles.json). Such a Profile is linked to its own Hub Profile
// like any pair, with no question, and is never offered a merge into the Hub Mac's Profile.
struct SignedInTarget {
  enum class Kind {
    kHubsOwn,   // the usual first link: to the Hub Mac's own Profile
    kItsOwnId,  // `remote`: the live Hub Profile whose id the Profile holds; linked like a pending pair
    kWait,      // its pair is on the pending or rejoin list: that pair links it, nothing is asked here
  };
  Kind kind = Kind::kHubsOwn;
  std::string remote;
};
// `taken_remotes`: the Hub Profiles another Profile here has or is waiting for (linked, on another folder's pending pair or rejoin pair, or reserved, mapped or being made for by the first pull): two Profiles never take one. `rejoin_remotes`: the Hub Profiles this
// Profile's own rejoin pairs name. Such a pair holds the Profile back only while its Hub Profile is live (it is linked once due): a pair whose Hub Profile is gone from the Hub never will be, and the Profile
// goes the usual way at once, not after the pair has been looked at ten times.
// The Hub Profiles that the pairs of OTHER folders (the pending list, the rejoin pairs) take: only a pair whose folder still exists counts. A pair whose folder is gone (deleted, or marked for deletion) is never
// linked and takes nothing: it must not hold the signed-in Profile back until the pair is dropped.
inline std::set<std::string> RemotesTakenByPairs(const std::vector<std::pair<std::string, std::string>>& pairs, const std::string& except_folder, const std::set<std::string>& existing_folders) {
  std::set<std::string> out;
  for (const auto& [folder, remote] : pairs) {
    if (folder != except_folder && existing_folders.contains(folder)) out.insert(remote);
  }
  return out;
}
inline SignedInTarget SignedInTargetOf(const std::string& own_id, const std::string& hub_profile, const std::set<std::string>& live_hub_profiles, const std::set<std::string>& taken_remotes,
                                       bool on_pending_list, const std::set<std::string>& rejoin_remotes) {
  if (on_pending_list) return {SignedInTarget::Kind::kWait, std::string()};
  for (const std::string& remote : rejoin_remotes) {
    if (live_hub_profiles.contains(remote)) return {SignedInTarget::Kind::kWait, std::string()};
  }
  // (Another Profile already has or waits for that Hub Profile: the usual rules decide.)
  if (!own_id.empty() && own_id != hub_profile && live_hub_profiles.contains(own_id) && !taken_remotes.contains(own_id)) return {SignedInTarget::Kind::kItsOwnId, own_id};
  // The Hub Mac's own Profile is taken (linked, or on another folder's pair, or a Profile is being made for it): two Profiles never take one, so nothing is linked or asked for this one.
  if (taken_remotes.contains(hub_profile)) return {SignedInTarget::Kind::kWait, std::string()};
  return {SignedInTarget::Kind::kHubsOwn, hub_profile};
}

// ---- A folder that holds a Hub Profile's id and is not linked ----
// THE INVARIANT (2026-12-11; found on two real Macs when a Hub moved to a Mac that had joined as a client): A folder holding a Hub Profile id that is neither linked nor Hub-owned (a PENDING pair or a
// REJOIN pair) is never collected, applied, deleted-to-Hub, or linked at demotion.
// A Profile this Mac made for a Hub Profile (MacSync::OnNewProfile) is "pending" until it can be read and linked: once its pending note is on disk it holds the Hub Profile's id, so that nothing that
// reads its id can make up another one (profile_id_service.h makes an id only for a folder with no reservation marker). The pending pairs (pending-links.json) and the pairs a rejoin kept (relink-profiles.json) are lists of the
// pairing's client folder; when this Mac becomes the Hub they go with it into the Hub's own folder under the same names (hub_move.cc), and come back to the new client folder when it is demoted:
// pending pairs as pending pairs, a rejoin's pairs as a rejoin's pairs (so that RelinkablePairs and JudgeRelinks judge them again, live and taken, and nothing is linked on a stale list). "Never
// collected" is the folder exclusion of phone_sync::CollectPublishSnapshot; "never applied" is the same exclusion in the id -> Profile map of ApplyToBrowser; "never deleted-to-Hub" is the Hub's list of
// deleted Profiles (a deleted folder of this kind sends no id); "never linked at demotion" is hub_move.cc LinksOfHub. The Hub links an empty one, once the Hub Profile is live, without publishing it first (hub_link_policy.h); a folder that already holds a minted id is left to that repair, and only when the minted copy is still just the made-up Home.
// KEPT-APART folders (kept-apart.json) are NOT excluded (owner decision D4: they "will sync once this computer is your Hub"): the Hub collects them like its own Profiles, and at demotion one it
// collected may become a link like any other Hub-collected folder, and is not written back to kept-apart.json. The list still goes to the Hub, for one guard only: a kept-apart folder whose current
// crescent.profile_id equals a held pair's Hub Profile id is a second claim of a Hub Profile that a pending or rejoin pair owns, so it is excluded as well (GuardedKeptFolders), is not a link at
// demotion, and goes back to kept-apart.json.
// A list that cannot be read, or is not what this code wrote (held_folders.h), is not guessed at: the Hub still publishes the folders it knows (profiles.json: linked or Hub-owned ones) and holds the
// unknown, unlinked ones until the list can be read (the narrowest behaviour that cannot publish a held folder). A Hub that was promoted before this change has no lists: a one-time carry (only on a Hub that came from a promotion: its folder has staged.complete; and only once its profiles.json can be read) from its
// newest retired client folder (CarryFromRetiredClient) brings the pairs whose folder still holds no id or the pair's own; a folder that already holds ANOTHER (a minted) id is not held by this change
// and is left to the repair that comes later.
inline constexpr char kPendingFile[] = "pending-links.json";  // {"links":[{"folder","remote"}]}: Profiles made for the Hub's library that are not linked yet (they have no window)
inline constexpr char kKeptFile[] = "kept-apart.json";       // {"folders":[...]}: Profiles the person chose to keep on this Mac only
// The folders a Hub keeps out of what it collects, applies and links: the pending pairs' and the rejoin pairs'.
inline std::set<std::string> HeldFolderNames(const std::vector<LinkPair>& pending, const std::vector<LinkPair>& relink) {
  std::set<std::string> held;
  for (const std::vector<LinkPair>* pairs : {&pending, &relink}) {
    for (const LinkPair& pair : *pairs) {
      if (!pair.folder.empty()) held.insert(pair.folder);
    }
  }
  return held;
}
// The Hub Profile ids those pairs own.
inline std::set<std::string> HeldRemotes(const std::vector<LinkPair>& pending, const std::vector<LinkPair>& relink) {
  std::set<std::string> remotes;
  for (const std::vector<LinkPair>* pairs : {&pending, &relink}) {
    for (const LinkPair& pair : *pairs) {
      if (!pair.folder.empty() && !pair.remote.empty()) remotes.insert(pair.remote);
    }
  }
  return remotes;
}
// The kept-apart folders a Hub still keeps out: the ones whose crescent.profile_id is the Hub Profile id of a held pair (`claims`: id -> the folders that carry it), and the ones whose id cannot be told
// (`unknown`: not read yet, or unreadable). Every other kept-apart folder is collected like a Hub Profile.
inline std::set<std::string> GuardedKeptFolders(const std::vector<std::string>& kept, const std::set<std::string>& held_remotes, const std::map<std::string, std::set<std::string>>& claims,
                                                const std::set<std::string>& unknown) {
  std::set<std::string> guarded;
  if (held_remotes.empty()) return guarded;  // nothing is held: nothing to clash with
  for (const std::string& folder : kept) {
    if (folder.empty()) continue;
    if (unknown.contains(folder)) {
      guarded.insert(folder);
      continue;
    }
    for (const std::string& remote : held_remotes) {
      const auto found = claims.find(remote);
      if (found != claims.end() && found->second.contains(folder)) guarded.insert(folder);
    }
  }
  return guarded;
}
// The folders a Hub keeps out because the id they hold is one the Hub DELETED (`deleted`: the ids on its list of deleted Profiles that are still in its Trash: not waiting for the person's yes, and not
// purged yet: a purged id is given another by the purge itself). A kept-apart folder is the case: a Profile the Hub deleted stays on a joined Mac for good, and that Mac gives it an id of its own
// when it lets go (MacSync::ReleaseGone), but a folder kept apart by an earlier build, or one whose id could not be changed, still holds the deleted id; the Hub that this Mac becomes would
// publish it under that id (owner decision D4 collects kept-apart folders) and undo the deletion. `claims`: id -> the folders that carry it.
inline std::set<std::string> FoldersHoldingDeletedIds(const std::set<std::string>& deleted, const std::map<std::string, std::set<std::string>>& claims) {
  std::set<std::string> held;
  for (const std::string& id : deleted) {
    const auto found = claims.find(id);
    if (found != claims.end()) held.insert(found->second.begin(), found->second.end());
  }
  return held;
}
// A Hub Profile's id as a Profile can keep it in crescent.profile_id (a lowercase UUID: what ProfileSyncIdOf accepts without making another).
inline bool IsStorableProfileId(std::string_view id) {
  if (id.size() != 36) return false;
  for (size_t i = 0; i < id.size(); ++i) {
    const char c = id[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}
// The id a Profile made (or found waiting) for the Hub Profile `remote` is given: `remote` itself, when the Profile has no id yet and no other Profile here holds it (two Profiles never hold one id).
// nullopt: leave the Profile as it is. A Profile that already holds the id, or another one (a random id an earlier build made up: hub_link_policy.h repairs an empty one), is left alone.
inline std::optional<std::string> IdForPendingProfile(std::string_view current_id, std::string_view remote, bool another_profile_holds_remote) {
  if (!IsStorableProfileId(remote) || !current_id.empty() || another_profile_holds_remote) return std::nullopt;
  return std::string(remote);
}
// Whether the id a link changed goes back to what the Profile had when the link did not complete: only while the Profile still holds the Hub Profile's id, and only when it held another one before. A
// pending Profile that held the Hub Profile's id all along (old_id == remote) keeps it.
inline bool RestoresLinkId(std::string_view current_id, std::string_view old_id, std::string_view remote) {
  return !old_id.empty() && current_id == remote && old_id != remote;
}

// ---- Pairs kept for a rejoin until the Hub Profile is live ----
// relink-profiles.json holds the pairs the next join may make again by ID. A pair whose Hub Profile is not live yet is kept (the Hub's tree may not hold it yet), and dropped only after it was
// looked at kRelinkMaxReads times against a Hub tree that had Profiles in it (JudgeRelinks counts a read only when `live_hub_profiles` is not empty, once per kRelinkReadGapMs, so that the rounds of a few minutes do not use them up) or when kRelinkMaxAgeMs
// has passed since it was first seen, whichever comes first. A pair whose folder is linked already, or whose Hub Profile another folder holds, is done and goes at once.
struct RelinkEntry {
  LinkPair pair;
  int reads = 0;
  int64_t first_seen_ms = 0, last_read_ms = 0;  // wall-clock milliseconds; 0: not seen yet
  bool operator==(const RelinkEntry&) const = default;
};
inline constexpr int kRelinkMaxReads = 10;
inline constexpr int64_t kRelinkReadGapMs = 5 * 60 * 1000;
inline constexpr int64_t kRelinkMaxAgeMs = 7ll * 24 * 60 * 60 * 1000;
struct RelinkVerdict {
  std::vector<LinkPair> due;      // to the pending list: linked next
  std::vector<RelinkEntry> keep;  // stay in relink-profiles.json, with their counts
};
inline RelinkVerdict JudgeRelinks(const std::vector<RelinkEntry>& entries, const std::set<std::string>& local_folders_present, const std::set<std::string>& live_hub_profiles,
                                  const std::set<std::string>& linked_folders, const std::set<std::string>& taken_remotes, int64_t now_ms) {
  RelinkVerdict out;
  std::vector<LinkPair> pairs;
  for (const RelinkEntry& entry : entries) pairs.push_back(entry.pair);
  out.due = RelinkablePairs(pairs, local_folders_present, live_hub_profiles, linked_folders, taken_remotes);
  for (RelinkEntry entry : entries) {
    if (entry.pair.folder.empty() || entry.pair.remote.empty()) continue;
    if (std::find(out.due.begin(), out.due.end(), entry.pair) != out.due.end()) continue;  // due: on the pending list from now on
    if (linked_folders.contains(entry.pair.folder) || taken_remotes.contains(entry.pair.remote)) continue;  // done already
    if (entry.first_seen_ms <= 0) entry.first_seen_ms = now_ms;
    // (A read counts only against a Hub tree that has Profiles in it: a read of an empty tree says nothing of whether this pair's Hub Profile is live.)
    if (!live_hub_profiles.empty() && (entry.last_read_ms <= 0 || now_ms - entry.last_read_ms >= kRelinkReadGapMs)) {
      ++entry.reads;
      entry.last_read_ms = now_ms;
    }
    if (entry.reads >= kRelinkMaxReads || now_ms - entry.first_seen_ms >= kRelinkMaxAgeMs) continue;  // given up
    // (a pair already kept with the same two ends is not kept twice)
    if (std::any_of(out.keep.begin(), out.keep.end(), [&](const RelinkEntry& kept) { return kept.pair == entry.pair; })) continue;
    out.keep.push_back(std::move(entry));
  }
  return out;
}

// ---- A Profile whose send is refused ----
// The Hub (or this Mac's own guard) refuses a command of one Profile: that Profile is left out of the sends for this long and then tried again, and the other Profiles are sent as usual.
// A refusal is almost always a plan that is wrong for that Profile until something changes (its next change, the Hub's), so trying again every round would only repeat it; never trying again would
// leave the Profile unsynced for ever.
constexpr int64_t kRefusedRetryMs = 5 * 60 * 1000;
// The Profiles still resting at `now_ms` (and the others dropped from `until`): returned in `resting`.
inline std::set<std::string> RestingProfiles(std::map<std::string, int64_t>* until, int64_t now_ms) {
  std::set<std::string> resting;
  for (auto it = until->begin(); it != until->end();) {
    if (it->second <= now_ms) {
      it = until->erase(it);
    } else {
      resting.insert(it->first);
      ++it;
    }
  }
  return resting;
}

// ---- Which Profile links with no question ----
// The facts about a Profile that tell a starter Profile from one that has its own library: the test Settings made for "an empty local Profile" (EmptyProfileForJoin), kept here whole.
struct ProfileFacts {
  bool may_be_published = false;       // regular, not restoring, not marked for deletion, not ephemeral (phone_sync::ProfileMayBePublished)
  bool registry_valid = false;         // the Space registry reads
  bool has_import_library = false;     // an Arc / Chrome / Zen import left its library in the Profile
  size_t spaces = 0;                   // Spaces in the registry
  bool space_customized = false;       // a Space of the registry is not as the browser made it (workspace_registry.h: IsUntouchedSpaceRecord)
  bool folders_known = false;          // the folders record reads
  size_t folders = 0;                  // sidebar folders (the Welcome folder excluded)
  bool pins_known = false;             // the pins can be counted (a window is open)
  size_t pins = 0, favorites = 0;
};
// A starter Profile that links to a Hub Profile with no Space (its last one was deleted on another computer) keeps its own first Space only as a place to open pages in: a stand-in, not sent to the Hub (so the
// Hub's Profile stays with none on every computer) until the person renames it, gives it an icon, or puts a pin or a folder in it (workspace_registry.h: kSpaceStandInKey). Only when it is the starter's own first
// Space, with nothing of the person's in it; a Hub Profile that has a Space gives the starter that one to bind to.
inline bool StarterSpaceIsStandIn(bool starter, bool hub_has_a_space, size_t spaces, size_t pins, size_t folders) {
  return starter && !hub_has_a_space && spaces <= 1 && pins == 0 && folders == 0;
}
inline bool IsStarterProfile(const ProfileFacts& p) {
  return p.may_be_published && p.registry_valid && !p.has_import_library && p.spaces <= 1 && !p.space_customized && p.folders_known && p.folders == 0 && p.pins_known && p.pins == 0 && p.favorites == 0;
}
// A Profile with Spaces, folders or pins of its own (what the choice in Welcome step 11 is about). Not one that cannot be read yet.
inline bool HasOwnLibrary(const ProfileFacts& p) {
  return p.may_be_published && p.registry_valid && p.folders_known && p.pins_known && !IsStarterProfile(p);
}

// ---- What to do about linking ----
enum class LinkStep {
  kNothing,         // linked already, or no Profile to link
  kWaitForHubMac,   // the Hub's record of itself has not arrived yet (the pull is not done, or not yet in the vault)
  kUpdateHubMac,    // the Hub Mac's build does not write the record: "Update Crescent Browser on your Hub Mac to sync this Mac."
  kWaitForProfile,  // the Profile cannot be read yet (no window, restoring)
  kLinkNow,         // a starter Profile, or one the person chose to merge
  kAsk,             // a Profile with its own library: one choice is shown, nothing is linked until it is made
  kKeepApart,       // the person chose to keep this Profile on this Mac only: a new Profile gets the Hub's library
};
enum class Choice { kNone, kMerge, kKeep };
// `synced_for`: the account whose library this computer's Profile has synced (Local State, kSyncedAccountsPref), "" for none.
inline bool HoldsAnotherAccountsLibrary(std::string_view synced_for, std::string_view account) {
  return !synced_for.empty() && !account.empty() && synced_for != account;
}
// `another_accounts`: the Profile holds what another account's library put there. It is never merged into this one's, and the person is not asked: the Hub's library gets a new Profile.
inline LinkStep NextLinkStep(bool already_linked, bool hub_mac_known_absent, bool hub_mac_present, bool profile_readable, bool starter, bool has_own_library, Choice choice,
                             bool another_accounts = false) {
  if (already_linked) return LinkStep::kNothing;
  if (!hub_mac_present) return hub_mac_known_absent ? LinkStep::kUpdateHubMac : LinkStep::kWaitForHubMac;
  if (!profile_readable) return LinkStep::kWaitForProfile;
  if (starter) return LinkStep::kLinkNow;
  if (!has_own_library) return LinkStep::kWaitForProfile;
  if (another_accounts) return LinkStep::kKeepApart;
  switch (choice) {
    case Choice::kMerge: return LinkStep::kLinkNow;
    case Choice::kKeep: return LinkStep::kKeepApart;
    case Choice::kNone: return LinkStep::kAsk;
  }
  return LinkStep::kAsk;
}

// ---- A link that is cut short ----
// A link changes the Profile's own sync id to the Hub Profile's BEFORE it is durable (the preference write, then the replica's link). When the round that holds the id it had is let go of first (the
// pairing is closed or forgotten, the round's watchdog fires, a write could not be queued), the Profile must not keep the Hub's id for a link that never completed (two Profiles here would then
// hold it). What to do: nothing when the id was not changed, or the link was committed; the old id goes back at once when the replica's link task has not been asked for (nothing can complete it);
// and when that task is already queued or running, its own answer decides (a cancelled task answers false, a finished one true).
enum class LinkCancel { kNothingToUndo, kRestoreNow, kRestoreByResult };
inline LinkCancel LinkCutShort(bool id_changed, bool committed, bool task_asked) {
  if (!id_changed || committed) return LinkCancel::kNothingToUndo;
  return task_asked ? LinkCancel::kRestoreByResult : LinkCancel::kRestoreNow;
}
// The answer of a link task that outlived its round: the old id goes back unless the link was made.
inline bool RestoreIdAfterLinkTask(bool link_made) { return !link_made; }

// ---- "Keep them on this Mac only", whoever asked ----
// The new Profile for the Hub's library needs a window to be read and filled. Welcome answers step 11 from the first-run Profile picker, whose window has no tab strip and so no browser window to
// give (found on two real Macs, 2026-12-06: the keep was dropped and the choice stayed). The choice must work with no window at all: the asking window if there is one, else the window of any
// other normal Profile that is showing, else the new Profile opens one of its own.
enum class KeepWindow { kAsking, kMostRecent, kOpenNew };
inline KeepWindow WindowForKeptLibrary(bool asking_window, bool other_normal_window) {
  if (asking_window) return KeepWindow::kAsking;
  return other_normal_window ? KeepWindow::kMostRecent : KeepWindow::kOpenNew;
}

// ---- When a round runs ----
inline constexpr int64_t kPullEveryMs = 10 * 1000;          // the Hub is asked for what is new this often while it answers
// Crescent Cloud says when something changed over its socket (hosted_watch_socket.h), so it is asked seldom while the socket is open.
inline constexpr int64_t kHostedReconcileMs = 5 * 60 * 1000;
inline constexpr int64_t kHostedFallbackMs = 30 * 1000;
inline constexpr int64_t HostedPullEveryMs(bool watch_open) { return watch_open ? kHostedReconcileMs : kHostedFallbackMs; }
inline constexpr int64_t kLookEveryMs = 5 * 1000;           // the browser is looked at this often (the Hub Mac's own interval)
inline constexpr int64_t kMaxBackoffMs = 5 * 60 * 1000;
inline constexpr size_t kActionsAtOnce = 150;               // what one round makes in the browser; the rest is planned again at once
// What of a plan of `planned` actions is still to be made before this Mac may send: only what the limit left unrun. An action the browser refused or could not make is planned
// again by a later round and the record does not take it, so a send cannot read it as deleted; counting it here would stop this Mac sending for good.
inline size_t ActionsLeftAfter(size_t planned) {
  return planned > kActionsAtOnce ? planned - kActionsAtOnce : 0;
}
// A batch that made nothing of a plan that has more actions than a batch holds: it makes no progress, and planning it again at once changes nothing.
inline constexpr bool NoProgress(size_t planned, size_t made) { return planned > kActionsAtOnce && made == 0; }
// Whether a round used the person's answers to a held mass removal (they are then forgotten): the plan ran whole. A confirmed removal larger than the limit is finished under the
// same answer, not held and asked about again for what is left of it.
inline bool AnswersUsedBy(bool plan_ok, size_t planned) {
  return plan_ok && planned <= kActionsAtOnce;
}

enum class RoundReason { kNone, kPull, kLocalChange, kRequested, kOwed, kCoverage };
// Whether a round of this kind was to send what is here, not only to bring in what is new. One that failed before it could is owed (MacSync::EndRound).
inline bool SendsWhatIsHere(RoundReason reason) { return reason != RoundReason::kNone && reason != RoundReason::kPull; }
struct RoundFacts {
  bool busy = false;                  // a round is under way (never two at once)
  int64_t now_ms = 0, last_pull_ms = -1, not_before_ms = 0;
  int64_t pull_every_ms = kPullEveryMs;
  bool pull_pending = false;          // Crescent Cloud said something changed, or a round was interrupted
  bool requested = false;             // Sync now
  bool send_owed = false;             // the record says something is still to be answered
  bool local_change_ready = false;    // the gate (PublishGate) says the browser's state has held still and is to be sent
  bool coverage_due = false;          // a linked Profile became readable since the last apply
  bool paused = false;                // this Mac is being made the Hub (hub_move.h): the replica holds still, whatever was asked (the person's Sync now too)
};
// A round for a send that is owed can end without one (a record that cannot be read, a question that is open, only a managed Profile linked). It is made again after this, not at every tick: each is a whole pull.
inline constexpr int64_t kOwedAgainMs = 60 * 1000;
inline RoundReason NextRound(const RoundFacts& f) {
  if (f.busy || f.paused) return RoundReason::kNone;
  if (f.requested) return RoundReason::kRequested;  // the person asked: not held back by a back-off
  if (f.now_ms < f.not_before_ms) return RoundReason::kNone;
  if (f.coverage_due) return RoundReason::kCoverage;
  if (f.send_owed) return RoundReason::kOwed;
  if (f.local_change_ready) return RoundReason::kLocalChange;
  if (f.pull_pending || f.last_pull_ms < 0 || f.now_ms - f.last_pull_ms >= f.pull_every_ms) return RoundReason::kPull;
  return RoundReason::kNone;
}
// How long after the n-th failure in a row the next try waits: 10 s doubling to 5 minutes.
inline int64_t BackoffMs(int failures) {
  if (failures <= 0) return 0;
  int64_t wait = kPullEveryMs;
  for (int i = 1; i < failures && wait < kMaxBackoffMs; ++i) wait *= 2;
  return std::min(wait, kMaxBackoffMs);
}

// ---- How often the browser is looked at ----
// A look builds the whole publish snapshot of the linked Profiles on the UI thread, so a big library must not be read every 5 s: after a look that took `cost_ms`, the next waits at least 100 times
// that (the look then takes no more than 1% of the UI thread), and never less than kLookEveryMs. The cost is what the thread itself worked (base::ThreadTicks): on a busy computer, or one that slept, the clock says
// far more. And never more than a minute: a person's change is not to wait for longer than that.
inline constexpr int64_t kMaxLookGapMs = 60 * 1000;
inline int64_t LookGapMs(int64_t cost_ms) { return std::clamp<int64_t>(std::max<int64_t>(0, cost_ms) * 100, kLookEveryMs, kMaxLookGapMs); }

// ---- Whether a device asks to be let in, looked at because the person is here ----
// The sync service tells the computers of a library at once when a device asks (hosted_watch_socket.h: "joining"). A laptop that slept, or has just got its network back, has no connection to be told over; its person
// walks to it from the new device to press Allow. So the list is asked for when somebody begins to use this computer after a while, every ten seconds for two minutes, and then every half minute while it is used.
// Nobody at the computer: nothing is asked for here (the account's own look, once a minute, goes on).
inline constexpr int kAwaySeconds = 60;
inline constexpr int64_t kBackForMs = 2 * 60 * 1000, kDeviceLookBackMs = 10 * 1000, kDeviceLookMs = 30 * 1000;
struct DeviceLook {
  bool away = true;
  int64_t came_ms = 0, last_ms = -1;
};
// `idle_seconds`: since the last key or movement of the mouse.
inline bool DeviceLookDue(DeviceLook* look, int64_t now_ms, int idle_seconds) {
  if (idle_seconds >= kAwaySeconds) {
    look->away = true;
    return false;
  }
  if (look->away) {
    look->away = false;
    look->came_ms = now_ms;
  }
  const int64_t gap = now_ms - look->came_ms < kBackForMs ? kDeviceLookBackMs : kDeviceLookMs;
  if (look->last_ms >= 0 && now_ms - look->last_ms < gap) return false;
  look->last_ms = now_ms;
  return true;
}

// ---- Wake sources ----
// What starts a round besides the 10 s interval: the Hub's long poll (`changed`), a network change, the Mac waking from sleep, and a person's Sync now. A wake forgets the back-off (the network that
// failed is not the network now) and asks for a pull at once; the long poll's answer only asks for the pull (the Hub is answering).
enum class Wake { kLongPoll, kNetworkChange, kResume };
struct WakeEffect {
  bool pull_now = true;       // the next look starts a pull round whatever the interval says
  bool clear_backoff = false;
};
inline WakeEffect EffectOf(Wake wake) {
  switch (wake) {
    case Wake::kLongPoll: return {true, false};
    case Wake::kNetworkChange: return {true, true};
    case Wake::kResume: return {true, true};
  }
  return {};
}
// Whether a long poll may be started now: the loop runs, nothing else is going on, nothing waits out a back-off, the first pull has been made, and a Profile is linked.
struct WatchFacts {
  bool busy = false, watching = false, linked = false, pulled_once = false;
  bool hosted = false;  // Crescent Cloud has its own socket: no long poll
  int64_t now_ms = 0, not_before_ms = 0;
};
inline bool MayWatch(const WatchFacts& f) { return !f.hosted && !f.busy && !f.watching && f.linked && f.pulled_once && f.now_ms >= f.not_before_ms; }

// ---- The sweep of unused saved pages ----
// Crescent Cloud cannot read what names its saved pages, so a Mac with a library there tells it now and then (SPEC 8.8). The first look comes some minutes after start; each look says when to come
// back, which is kept within these bounds. Times are the wall clock's, so that a Mac that slept looks soon after it wakes.
inline constexpr int64_t kSweepAfterStartMs = 10 * 60 * 1000;
inline constexpr int64_t kSweepSoonestMs = 10 * 60 * 1000;
inline constexpr int64_t kSweepLatestMs = 6 * 60 * 60 * 1000;
inline constexpr int64_t kSweepFailedAgainMs = 60 * 60 * 1000;
struct SweepFacts {
  bool busy = false;        // a look is under way, or the replica must hold still
  bool hosted = false;      // the library is on Crescent Cloud
  bool up_to_date = false;  // the last round reached it and brought in all there was
  int64_t now_ms = 0, due_ms = 0;
};
// (A due time further off than the latest a look can ask for means the clock was set back.)
inline bool MaySweep(const SweepFacts& f) { return f.hosted && f.up_to_date && !f.busy && (f.now_ms >= f.due_ms || f.due_ms - f.now_ms > kSweepLatestMs); }
inline int64_t SweepNextMs(bool answered, int64_t again_in_ms) { return answered ? std::clamp(again_in_ms, kSweepSoonestMs, kSweepLatestMs) : kSweepFailedAgainMs; }

// ---- What a round may send ----
// Only right after a pull that reached the Hub in this very round (nothing is queued while the Hub is off), with the record and the ids readable, and not while actions of the Hub's are still
// to be made here (they come first: what the browser has not got yet must not read as deleted).
inline bool MaySend(bool pull_reached_hub, bool record_readable, bool ids_readable, bool actions_left, bool gate_allows) {
  return pull_reached_hub && record_readable && ids_readable && !actions_left && gate_allows;
}

// ---- The order of writes ----
// An apply round changes the browser, and three things must follow in this order: the ids of what was made (ids.json), the Profiles' prefs (committed to disk), and last the record. A
// crash before the record means the next round plans the same actions and finds them made; a record written ahead of the prefs would, after a crash, read the lost changes as deletions.
enum class Write { kIds, kPrefs, kRecord };
inline constexpr std::array<Write, 3> kWriteOrder = {Write::kIds, Write::kPrefs, Write::kRecord};
inline bool WriteOrderOk(const std::vector<Write>& seen) {
  auto at = kWriteOrder.begin();
  for (Write write : seen) {
    at = std::find(at, kWriteOrder.end(), write);
    if (at == kWriteOrder.end()) return false;
    ++at;
  }
  return true;
}

// ---- Notices: what the person is told and keeps until they dismiss it ----
// Kept in notices.json beside the pairing's other files. An id is the kind and what it is about, so that the same thing is not told twice. At most 12; the oldest go first.
struct Notice {
  std::string id, text;
  bool operator==(const Notice&) const = default;
};
inline constexpr size_t kMaxNotices = 12;
inline std::vector<Notice> AddNotice(std::vector<Notice> notices, Notice notice) {
  notices.erase(std::remove_if(notices.begin(), notices.end(), [&](const Notice& n) { return n.id == notice.id; }), notices.end());
  notices.push_back(std::move(notice));
  while (notices.size() > kMaxNotices) notices.erase(notices.begin());
  return notices;
}
inline std::vector<Notice> DropNotice(std::vector<Notice> notices, const std::string& id) {
  notices.erase(std::remove_if(notices.begin(), notices.end(), [&](const Notice& n) { return n.id == id; }), notices.end());
  return notices;
}
// "Work was deleted on your Hub. It stays on this Mac, with everything in it, and no longer syncs."
inline Notice ProfileDeletedOnHub(const std::string& profile_id, const std::string& name) {
  const std::string quoted = name.empty() ? std::string("A Profile") : std::string("\xe2\x80\x9c") + name + "\xe2\x80\x9d";
  return {"profile-deleted-on-hub:" + profile_id, quoted + " was deleted on your Hub. It stays on this " CRESCENT_COMPUTER ", with everything in it, and no longer syncs."};
}
// A Profile whose link ended because it was signed in to another account, which may have been a mistake: nothing else says so, and it would be missed only when something is not on the other computers.
inline Notice SyncEndedByAnotherAccount(const std::string& profile_id, const std::string& name) {
  const std::string quoted = name.empty() ? std::string("A Profile") : std::string("\xe2\x80\x9c") + name + "\xe2\x80\x9d";
  return {"signed-in-elsewhere:" + profile_id, quoted + " was signed in to a different account, so it no longer syncs with your Hub. Everything in it is still here. To sync it again, sign out in it and choose Add in Settings > Account."};
}
// Its id is a hash of the whole text (FNV-1a, 64 bits): the same notice again replaces itself, and two that only begin alike (Spaces of one name in two Profiles) are both kept.
inline Notice SpacesRemoved(const std::string& text) {
  uint64_t hash = 14695981039346656037ull;
  for (const char c : text) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
  constexpr std::string_view kHex = "0123456789abcdef";
  std::string id = "spaces-removed:";
  for (int shift = 60; shift >= 0; shift -= 4) id += kHex.at((hash >> shift) & 0xf);
  return {id, text};
}

// ---- What the Hub's Profiles offer ----
// A Hub Profile a joined Mac has no local Profile for. At the first join each one (at most kFirstJoinProfiles) is made as a new local Profile of the Hub's name, and one that comes to the library
// later is made the same way by itself (see "The whole library on every Mac" below). What is not made by itself is an "Add" row in Settings > Account.
inline constexpr size_t kFirstJoinProfiles = 8;

// ---- The whole library on every Mac (owner decision 2026-12-19) ----
// An import makes one Profile for each Profile of the source browser, and the sidebar's Space row shows the Spaces of all of them. On Crescent Cloud only the Profile the account is signed in on was
// linked, so the other computers got that Profile's Spaces and none of the others'. Two rules, each one step at a time between rounds (MacSync::KeepLibraryWhole):
//   1. On Crescent Cloud a local Profile that may sync is put in the library by itself. (A Hub Mac has always published all of its Profiles.) A Mac that joined a library that was there already keeps
//      the Profiles it had then to itself: they have "Sync this Profile" in their own Settings.
//   2. On every joined Mac a Profile of the library that has no Profile here is made by itself, unless the person deleted it here.
struct LibraryMemory {                // Local State, per vault (kLibraryProfilesPref)
  bool known = false;                 // `local_only` was decided
  std::set<std::string> local_only;   // folders this Mac keeps to itself
  std::set<std::string> let_go;       // Profiles of the library (their ids) the person deleted on this Mac
};
// The Profiles a Mac keeps to itself, decided once: none on the Mac that made the library, on any other the unlinked ones it had when it joined.
inline std::set<std::string> KeptToItself(bool made_the_library, const std::set<std::string>& unlinked_folders) {
  return made_the_library ? std::set<std::string>() : unlinked_folders;
}

struct LibraryMoment {
  bool linked = false;         // the first link is made
  bool lists_known = false;    // a round of this pairing read what is pending
  bool up_to_date = false;
  bool round = false;          // a round is under way, or one is owed
  bool paused = false;
  bool pull_running = false;   // the first pull has its screen up: it makes its own Profiles and their windows
  bool welcome_open = false;   // an import in Welcome may still be writing
  bool working = false;        // a step of this is under way
};
inline bool MayKeepLibraryWhole(const LibraryMoment& m) {
  return m.linked && m.lists_known && m.up_to_date && !m.round && !m.paused && !m.pull_running && !m.welcome_open && !m.working;
}

// The local Profiles that go into the library by themselves, in the order given. `held`: folders linked, waiting to be linked, kept apart, spoken for by a rejoin, an organization's, or refused a moment ago.
inline std::vector<std::string> ProfilesToSync(bool hosted, const std::vector<std::string>& folders, const std::set<std::string>& held, const LibraryMemory& memory) {
  std::vector<std::string> out;
  if (!hosted || !memory.known) return out;
  for (const std::string& folder : folders) {
    if (!folder.empty() && !held.contains(folder) && !memory.local_only.contains(folder)) out.push_back(folder);
  }
  return out;
}
// The Profiles of the library that are made here by themselves, at most 8 beside the first. `held`: the ones a Profile is being made for, or whose making failed a moment ago.
inline std::vector<std::string> ProfilesToBringIn(const std::vector<std::string>& addable, const std::set<std::string>& held, const LibraryMemory& memory, size_t linked_or_waiting) {
  std::vector<std::string> out;
  for (const std::string& remote : addable) {
    if (linked_or_waiting + out.size() >= 1 + kFirstJoinProfiles) break;
    if (!held.contains(remote) && !memory.let_go.contains(remote)) out.push_back(remote);
  }
  return out;
}
// A step that failed rests: 15 s, then twice as long each time, at most 10 minutes.
inline int64_t LibraryRestMs(int failures) { return std::min<int64_t>(600'000, int64_t{15'000} << std::clamp(failures - 1, 0, 6)); }
// A Profile is read and filled through a window. One that never had a window gets one that is never shown; one that had one keeps its saved tabs for when the person opens it (a second window made
// here would stand in their place).
inline bool WantsNeverShownWindow(bool linked_or_waiting, bool has_window, bool had_one_before) { return linked_or_waiting && !has_window && !had_one_before; }

// ---- What the Hub Mac says about itself ----
// The `settings` record `hub.mac`: {v:1, profile:<id of the Profile that hosts the Hub>, name:<the computer's name>}. Both are cut to what a reader accepts (a Profile's id, 1-64 bytes of name).
inline std::string HubMacName(std::string_view computer_name) {
  std::string name;
  for (char c : computer_name) {
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) continue;
    name.push_back(c);
  }
  while (name.size() > 64) {  // cut at a character, not in the middle of one
    size_t cut = 64;
    while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xc0) == 0x80) --cut;
    name.resize(cut);
  }
  const auto first = name.find_first_not_of(' ');
  if (first == std::string::npos) return std::string();
  name.erase(0, first);
  name.erase(name.find_last_not_of(' ') + 1);
  return name;
}
inline bool ValidProfileNodeId(std::string_view id) {
  if (id.empty() || id.size() > 128 || id == "root" || id == "trash") return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-'; });
}

// What the Hub Mac writes (collection "settings", key "hub.mac", scope all): nullopt when there is nothing valid to say (no Profile id the core would accept, no name).
struct HubMacValue {
  std::string profile, name;
};
inline std::optional<HubMacValue> MakeHubMacValue(std::string_view profile_id, std::string_view computer_name) {
  const std::string name = HubMacName(computer_name);
  if (!ValidProfileNodeId(profile_id) || name.empty()) return std::nullopt;
  return HubMacValue{std::string(profile_id), name};
}

// A Profile the Hub's tree has (`hub`: sync::HubNodes): what hub.mac may name (phone_sync.cc: PublishHubMac), and what a joined computer can link a Profile to.
template <typename Nodes>
bool IsLiveHubProfile(const Nodes& hub, const std::string& id) {
  const auto found = hub.find(id);
  return found != hub.end() && found->second.type == "profile" && found->second.parent == "root";
}

// The first of the candidates that the Hub's tree has: one that is never sent (say a Default whose Spaces cannot be read) does not stand in the way of the next. "" when the
// tree has none of them yet: nothing is said, and the next look asks again.
template <class Nodes>
std::string HubMacProfile(const std::vector<std::string>& candidates, const Nodes& hub) {
  for (const std::string& id : candidates) {
    if (IsLiveHubProfile(hub, id)) return id;
  }
  return std::string();
}

// ---- What Settings > Account says of each Profile, and of a failure (docs/plans/all-profiles-sync.md, step 6) ----
// Every Profile of this computer is listed with what is true of it, in a few words. "Computer", never "Mac".
enum class ProfileSyncState { kSynced, kSyncing, kSentOnly, kWaitingForWindow, kOnlyHere, kNotSynced };
struct ProfileSyncFacts {
  bool linked = false;                // this computer keeps it in step with the library (a Hub Profile is linked to it, or the Hub computer reads it)
  bool has_window = false;
  bool read_without_window = false;   // its preferences give what a send needs (PublishSnapshot::windowless)
  bool kept_apart = false;            // the person keeps it to this computer (it was here before this computer joined)
  bool managed = false;               // an organization manages it
  bool other_account = false;         // it is signed in to a different account
  bool temporary = false;             // it goes when its last window closes
  bool refused = false;               // the last send of it was refused, and it rests a few minutes
  bool not_all_here = false;          // the library has pages that it cannot show yet
  bool stopped = false;               // nothing is going to or from the library just now (it does not answer, or sync hit a fault: the card says which)
  bool sent = false;                  // a send that spoke for it has gone through in this run
  bool change_pending = false;        // something changed here has not been sent yet
  bool held = false;                  // something of it that looks changed here waits to be settled (a Profile with no window)
  bool cannot_save = false;           // a sync file could not be written (removals.json): what was deleted here waits for it
  bool accounts_differ = false;       // the Profiles of this computer are signed in to different accounts: nothing syncs
  bool was_elsewhere = false;         // it was signed in to a different account since it was put in this library: its link has ended
};
struct ProfileSyncLine {
  ProfileSyncState state = ProfileSyncState::kOnlyHere;
  std::string summary;  // a few words: "Synced", "Updates when you open it"
  std::string detail;   // a short sentence when there is something to add, else ""
};
inline std::string Capital(std::string_view text) {
  std::string out(text);
  if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') out[0] = static_cast<char>(out[0] - 'a' + 'A');
  return out;
}
// "Synced" and "Your changes are sent" are said only of a Profile that a send has spoken for and that has nothing left to send.
inline ProfileSyncLine ProfileSyncLineOf(const ProfileSyncFacts& f, std::string_view library) {
  using S = ProfileSyncState;
  if (f.temporary) return {S::kNotSynced, "Not synced", "It is removed when its last window closes."};
  if (f.managed) return {S::kNotSynced, "Not synced", "An organization manages it."};
  if (f.other_account) return {S::kNotSynced, "Not synced", "It is signed in to a different account."};
  if (f.accounts_differ) return {S::kNotSynced, "Not synced", ""};  // (why is said once, with the Profiles' names: AccountsDifferText)
  if (f.was_elsewhere) return {S::kOnlyHere, "Only on this computer", "It was signed in to a different account."};
  if (f.kept_apart || !f.linked) return {S::kOnlyHere, "Only on this computer", ""};
  if (f.stopped) return {S::kNotSynced, "Waiting for " + std::string(library), ""};
  if (f.refused) return {S::kNotSynced, "Not synced just now", Capital(library) + " refused the last change. It tries again in a few minutes."};
  if (f.cannot_save) return {S::kNotSynced, "Not synced just now", "This computer cannot save its sync files. Is the disk full?"};
  const bool settled = f.sent && !f.change_pending && !f.held;
  if (f.has_window) {
    if (!settled) return {S::kSyncing, "Syncing", ""};
    return {S::kSynced, "Synced", f.not_all_here ? "Some pages do not fit here yet." : ""};
  }
  if (f.read_without_window && settled) return {S::kSentOnly, "Updates when you open it", "Your changes are sent. New ones arrive when you open it."};
  return {S::kWaitingForWindow, "Updates when you open it", f.read_without_window ? "Open it to finish syncing." : "Open it to bring in your library."};
}

// Profiles of this computer are signed in to different accounts: nothing syncs, and Settings says why and what ends it. `signed_in`: each signed-in Profile's name and its account ("" when not known).
inline std::string AccountsDifferText(const std::vector<std::pair<std::string, std::string>>& signed_in) {
  std::string who;
  for (size_t i = 0; i < signed_in.size(); ++i) {
    if (i) who += i + 1 == signed_in.size() ? " and " : ", ";
    who += signed_in[i].first + (signed_in[i].second.empty() ? std::string() : " (" + signed_in[i].second + ")");
  }
  return "Sync is stopped: " + who + " are signed in to different accounts. Sign out in one of them to go on.";
}

// The reason a pull failed, said as it is. "Unreachable" is for a request that got no answer; a refusal or a fault of this computer says what it was. `error` is the code the sync core gave.
inline std::string PullFailureLine(std::string_view error, std::string_view library) {
  const std::string who(library);
  if (error == "NOT_THIS_HUB") return "The computer that answered is not the one that holds your library. This computer keeps its changes and looks again.";
  if (error == "HUB_TOO_OLD") return "Update Crescent Browser on the computer that holds your library.";
  if (error == "DEVICE_REVOKED") return "This computer was removed from your library.";
  if (error == "STORAGE_FULL") return who + " has no room left for your library.";
  if (error == "NOT_READY" || error == "INTERNAL" || error == "STORE_UNREADABLE" || error == "CRYPTO" || error == "BAD_CONFIG") return "This computer could not read its own sync files just now. It tries again.";
  if (error.empty() || error == "NO_ANSWER" || error == "UNAVAILABLE") return who + " is unreachable. This computer keeps its changes and tries again.";
  return who + " answered, but this computer could not use the answer (" + std::string(error) + "). It tries again.";
}

}  // namespace crescent::mac_sync

#endif  // CRESCENT_MAC_SYNC_POLICY_H_
