// Copyright 2026 Crescent Authors. MIT License.
// What the browser has, as the publisher takes it: a Profile's Spaces, folders and pins (plain values read from its prefs and windows) become the nodes of a PublishSnapshot
// (native/core/sync/publisher.h). The reading of prefs and windows is crescent/phone_sync_collector.cc; the choices made here (a Favorite is under its Profile's Favorites, a pin
// in a folder is under the folder, a Profile with no Space yet gets a made-up Home, what a pin is called) are pure and have a smoke.
#ifndef CRESCENT_PHONE_SYNC_COLLECT_H_
#define CRESCENT_PHONE_SYNC_COLLECT_H_

#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <native/core/sync/apply.h>
#include <native/core/sync/publisher.h>

#include "base/functional/function_ref.h"
#include "base/json/json_reader.h"
#include "base/values.h"

#include "base/files/file_path.h"
#include "crescent/phone_sync_snooze.h"
#include "crescent/removal_file.h"
#include "crescent/removal_markers.h"
#include "crescent/profile_node_name.h"

namespace base {
class DictValue;
}

namespace crescent::phone_sync {

struct CollectedSpace {
  std::string id, name, icon;
  bool stand_in = false;  // a Space kept only as a place to open pages in (workspace_registry.h: kSpaceStandInKey): not published until a pin, a folder, a name or an icon of the person's is in it
  std::set<std::string> inherited_pins;  // a stand-in's pins that the browser put in it because their own Space was lost (workspace_registry.h: kSpaceStandInPinsKey): none of them makes it the person's
  std::string hub_id;  // the Hub's Space it was bound to when it was linked, as its own record keeps it (workspace_registry.h: kSpaceHubIdKey), "" for any other
};
struct CollectedFolder {
  std::string id, name;
  std::string space;   // the Space it is in (as the folder record says)
  std::string parent;  // the folder it is in, or "" for one at the top of its Space
  // Where it sits among the pins of its list (crescent/sidebar_outline.h): before the pin with this identity ("" for after them all), or at this place in the list.
  std::optional<std::string> before_pin;
  std::optional<int> slot;
  bool local_welcome = false;
};
struct CollectedPin {
  std::string identity;  // the pin's identity: its node id
  std::string url;       // the saved address (or the page it is on, when it has none)
  std::string title;     // the page's title
  std::string name;      // what the person called the pin ("" for the page's own title)
  std::string space, folder;
  bool favorite = false;
  bool imported = false;  // an import brought it as a pin (MarkImportedPins)
  // Its snooze (phone_sync_snooze.h: PinSnooze): 0 awake, else the wake time in milliseconds since the Unix epoch (a due pin keeps its time); not set when the browser cannot read it.
  std::optional<int64_t> snooze;
  // The start put it where it is because its own folder or Space was gone (window_pins.h: PinIsPutElsewhere): not where the Hub has it, and not a move the person made.
  bool put_elsewhere = false;
};
// An open Today tab (docs/device-open-tabs.md): a page that is open in a window, not pinned. Its identity is the node id's source, as a pin's is, so a tab that is pinned (Cmd+D) is the same
// node. Only what is shown to the other computers: the address, the title and the Space; `viewed_ms` (0 for not known) is when it was last in front, for the limits' sake.
struct CollectedTab {
  std::string identity;
  std::string url;    // the committed address, or the one the tab is loading or will load (a discarded tab)
  std::string title;  // the page's own title, "" when it has none yet: the planner keeps a known one
  std::string space;  // the Space it is in
  int64_t viewed_ms = 0;
};
// The title a tab or pin is collected with, from the title its page holds: that title, unless it is none or only the address shown as one (`shown_address`: the address as the browser shows a page
// with no title). A page that has loaded holds its own; a placeholder, or a tab that is unloaded or discarded, holds the one it was made with or last had, and a tab made from a pin holds the pin's
// ("Alpha travel notes"): that is a real title, and is published as it is, so that a tab made from a pin is never called by its address (#334 round 15). Only the address is no title.
inline std::string TitleUnlessAddress(const std::string& held_title, const std::string& shown_address) {
  if (held_title.empty() || held_title == shown_address) return std::string();
  return held_title;
}
// Which reads of an unloaded Profile's Preferences file may be used (RefreshWindowlessProfiles). A read is of the Profile as it was: once the Profile loads, what was read of it before is thrown away;
// a read that was begun before that is not kept when it comes back; and after it unloads nothing of it is used until what it last wrote is on disk and has been read again.
class ReadGenerations {
 public:
  ReadGenerations();
  ~ReadGenerations();
  uint64_t Begin(const std::string& profile) const {
    const auto found = generation_.find(profile);
    return found == generation_.end() ? 0 : found->second;
  }
  bool MayRead(const std::string& profile) const {
    const auto found = writing_.find(profile);
    return found == writing_.end() || found->second == 0;
  }
  bool MayKeep(const std::string& profile, uint64_t begun) const { return MayRead(profile) && Begin(profile) == begun; }
  void Loaded(const std::string& profile) { ++generation_[profile]; }
  void Unloading(const std::string& profile) {
    ++generation_[profile];
    ++writing_[profile];
  }
  // One write is on disk. (A Profile that unloads, loads and unloads again has two on their way: nothing is read until both are.)
  void Written(const std::string& profile) {
    ++generation_[profile];
    --writing_[profile];
  }

 private:
  std::map<std::string, uint64_t> generation_;
  std::map<std::string, int> writing_;  // the last writes of the Profile that are not on disk yet
};
inline ReadGenerations::ReadGenerations() = default;
inline ReadGenerations::~ReadGenerations() = default;

// A pin of a Profile's kept list as its Preferences file has it (crescent/kept_pins.h), before the browser turns it into a CollectedPin (its address as published, its title, its snooze).
struct KeptPinRead {
  std::string identity, url, title, name, space, folder;
  bool favorite = false;
  bool put_elsewhere = false;  // the kept pin remembers a Space or folder it belongs in (own_space, own_folder)
  int64_t snooze_until_ms = 0;
};
struct CollectedProfile {
  std::string id;     // the Profile's stable id (a pref of its own)
  std::string name;   // the Profile's name
  std::string emoji;  // its emoji, or ""
  std::vector<CollectedSpace> spaces;  // the registry's, a draft left out; empty when the Profile has none yet
  bool unfinished_first = false;       // the registry's first Space is a draft, so the first of `spaces` is not the Profile's main Space
  std::vector<CollectedFolder> folders;
  std::vector<CollectedPin> pins;  // in the order they are shown
  // The open Today tabs of the Profile's windows, the most recently used window's first and each window's in the order its strip has them (so a Space's tabs are in the order the sidebar
  // shows). Only a Profile that is read has any.
  std::vector<CollectedTab> tabs;
  // A Profile that is listed and not read, and whose last window the person closed while the browser went on running (not a window that is still being restored, nor one that has not been
  // opened yet): it has no open tabs, which is not the same as not knowing them (PublishSnapshot::no_open_tabs).
  bool closed_all_windows = false;
  // The person deleted the Profile's last Space (kProfileSpacesRemovedPref): its registry is empty on purpose. Read from the Profile's own prefs, or from its Preferences file when it is not loaded.
  bool emptied_on_purpose = false;
  // The Spaces (comma-separated, newest last) the person deleted from the Profile (kProfileTrashedSpacePref), whether the Profile has a Space again, a window open or neither: PublishSnapshot::removed_spaces.
  std::string removed_space;
  // The identities of the pins removed from the Profile here (kRemovedPinsPref): PublishSnapshot::removed_pins. Only a Profile that is read needs them.
  std::set<std::string> removed_pins;
  // The deletions the person made here that sync has not finished with (crescent/removal_markers.h), those of pins not yet written included. Read for a Profile with a window or not.
  std::vector<crescent::removals::Marker> markers;
  // What its preferences say of themselves (kSyncMarksPref): whether they and the record are of one time (PublishSnapshot::stamps).
  crescent::sync::ProfileStamp stamp;
  // Read from the Profile's preferences with no window open (the folders and the kept pins), so that a send may speak for it (PublishSnapshot::windowless). Set only for a Profile with a Space, whose kept list
  // is there; `kept_read` is what a Preferences file gave, which the browser turns into `pins` (the loaded read fills `pins` itself).
  bool windowless_read = false;
  std::vector<KeptPinRead> kept_read;
};

// A registry record of a Space as the collector reads it (both readers, the open window's and the Preferences file's, use this one): its id, name, icon and whether it is a stand-in.
CollectedSpace CollectedSpaceOf(const base::DictValue& record);
// Whether a stand-in Space (workspace_registry.h: kSpaceStandInKey) has become the person's: a pin or a folder of theirs is in it. A Favorite is the Profile's; Welcome's own guide pins and its folder are the
// browser's, not the person's. (A rename or an icon takes the flag off in the registry itself.)
bool StandInIsClaimed(const CollectedProfile& profile, const CollectedSpace& space);

// A Profile that is listed with no window, whose last Space the person deleted: its registry is empty on purpose, so the Spaces the Hub still holds of it, with their folders, pins and Today rows, were the person's to delete and go to
// the Trash (PublishSnapshot::emptied). The Profile is NOT covered, because a window is what reads the rest of it: its Favorites belong to the Profile and survive the Space (a Space takes none: PinsGoneWith), and an uncovered Profile
// keeps what the Hub holds that is not in a Space. A Profile with no Space that was NOT emptied on purpose (new, not read yet, damaged) is never listed this way.
inline bool EmptiedOnPurpose(const CollectedProfile& profile) {
  return profile.emptied_on_purpose && profile.spaces.empty() && !profile.unfinished_first;
}

// How many pins a Profile has that a move of its Spaces carries, and how many Favorites it has. Favorites are per Profile (owner's decision for this build): no move carries them and none is
// forgotten with a Space, so they are counted apart and never count as something a move left behind.
struct PinCounts {
  size_t pins = 0, favorites = 0;
  std::set<std::string> pin_ids;  // the identities of the pins counted in `pins` (not the Favorites)
};
PinCounts CountPins(const std::vector<CollectedPin>& pins);

// Marks the pins an import made, which the Hub is told when it first hears of them (publisher.h: PublishNode::imported): those whose identity is a page the Profile's
// import library (crescent/imported_state.h) brought as a pin or a Favorite, made into a tab yet or not. A page the import brought as a Today tab and the person pinned is
// the person's, and so is any pin with an identity of its own.
void MarkImportedPins(const base::DictValue& library, CollectedProfile* profile);

// The id an older build gave the Space it made up for a Profile that had none ("home-<profile>"). Nothing is made up now (AppendProfile); the id is still known, to bind a real Space to it and to leave it on the Hub.
std::string MadeUpHomeId(const std::string& profile_id);

// ---- The Hub's ids of what a phone made ----
// The Hub's id for a Space, folder or pin of a Profile is "<profile id>_<its id>" (its id in the browser being a lowercase UUID). A node a phone made has an id of the phone's choosing (an
// uppercase UUID, say): the browser makes it with an id of its own, and keeps which Hub id that stands for, so that it is published under the phone's id and not as a second node.
// Kept between runs as text (crescent sync's ids.json).
// The browser's id for a node the Hub made as `hub_id`, when its own (a UUID) cannot be used: the same text always gives the same id (NodeIds::Adopt takes the first `salt` that is free).
std::string AdoptedRawId(const std::string& profile, const std::string& hub_id, int salt);

class NodeIds {
 public:
  NodeIds();
  NodeIds(const NodeIds&);
  NodeIds(NodeIds&&);
  NodeIds& operator=(const NodeIds&);
  NodeIds& operator=(NodeIds&&);
  ~NodeIds();

  static NodeIds Parse(const std::string& text);  // anything that is not one: none
  // The ids kept as `text`: none for "" (nothing kept yet), nullopt for text that is not whole. Taken for none, what a phone made would be published under other ids, as
  // second nodes, and the phone's own moved to the Trash.
  static std::optional<NodeIds> Read(const std::string& text);
  std::string Serialize() const;

  // The Hub's id for the browser's `raw` id in Profile `profile`.
  std::string HubId(const std::string& profile, const std::string& raw) const;
  // Whether `raw` of `profile` has an id of its own on the Hub (one a phone gave it, or a moved Space kept) and not the one the browser makes from it.
  bool IsBound(const std::string& profile, const std::string& raw) const { return hub_of_.contains(profile + "_" + raw); }
  // The browser's id for the Hub's `hub_id` in Profile `profile`: nullopt when it is not one of that Profile's (or was never made in the browser).
  std::optional<std::string> RawId(const std::string& profile, const std::string& hub_id) const;
  // The id the browser gives a node a phone made (`hub_id`, in Profile `profile`): the phone's own when it is a UUID (lowercased) that `taken` says the Profile does not use, else one made
  // from it; remembered from now on. An id of the form "<profile>_<raw>" (one the browser had, coming back) is that raw id.
  std::string Adopt(const std::string& profile, const std::string& hub_id, const std::function<bool(const std::string& raw)>& taken);

  // The node the browser has as `raw` in Profile `profile` is the Hub's `hub_id` (a Space moved to another Profile keeps the id it had: docs/plans/profile-delete-and-snooze-integration.md,
  // step 2). Whatever `profile`'s `raw` was bound to is let go, and so is whatever `hub_id` was bound to: one Hub id, one node.
  void Keep(const std::string& profile, const std::string& raw, const std::string& hub_id);

  // The ids could not be read and are being made again from the Hub and the record (RecoverLostIds): what they say of a thing is a guess until then. The collector binds no marker to a guessed id and sends none (finding 8).
  bool lost() const { return lost_; }
  void set_lost(bool lost) { lost_ = lost; }
  // The Profiles (the Hub's ids) whose ids are still to be made again after the ids were lost: they could not be read then. Kept with the ids; nothing of theirs is sent from a read with no window,
  // and they are recovered when a window of theirs is read. True when it changed.
  const std::set<std::string>& unrecovered() const { return unrecovered_; }
  bool SetUnrecovered(std::set<std::string> profiles) {
    if (profiles == unrecovered_) return false;
    unrecovered_ = std::move(profiles);
    Changed();
    return true;
  }

  bool empty() const { return hub_of_.empty(); }
  size_t size() const { return hub_of_.size(); }
  uint64_t revision() const { return revision_; }  // changes whenever an id is added: the text is to be kept again
  // Kept with the ids, one higher with every change of them. The record notes the one it was written with (PublishSnapshot::ids_number): a file with a lower one is an old copy, and no better than none.
  uint64_t number() const { return number_; }
  // They were lost and have been made again: from now on they are newer than the record that says so, or each read would take them for an old copy again. True when that changed them.
  bool Outgrow(uint64_t record_number) {
    if (number_ >= record_number) return false;
    number_ = record_number;
    Changed();
    return true;
  }

 private:
  void Bind(const std::string& key, const std::string& hub_id);
  void Changed() { ++revision_; ++number_; }
  uint64_t revision_ = 0, number_ = 0;
  bool lost_ = false;
  std::set<std::string> unrecovered_;
  std::map<std::string, std::string> hub_of_;  // "<profile>_<raw>" -> the Hub's id, only where they differ
  std::map<std::string, std::string> key_of_;  // the other way
};

// ids.json is kept twice (docs/plans/removals-without-questions.md, 7.8): the second copy is written first, with the same call, and is read when the first is missing, empty, unreadable or not whole. Blocks.
// Both written or the call says false; the text read is "" when neither file is there, nullopt when one is there and none can be read.
bool WriteIdsFile(const base::FilePath& file, const std::string& text);
std::optional<std::string> ReadIdsFile(const base::FilePath& file);
// Which of the two texts the ids are read from: the first when it is whole (and not empty), else the second when that is, else the first as it was read.
std::optional<std::string> ChooseIdsText(const std::optional<std::string>& first, const std::optional<std::string>& second);

// ---- A Profile with no window ----
// Every Profile that exists is listed, whether it has a window or not (docs/plans/profile-delete-and-snooze-integration.md, step 1): a Profile with no window is a Profile node with its Spaces
// as its registry tells them, and not one of the Profiles the snapshot speaks for (its pages cannot be read, and speaking for it would trash them as closed). Without it a Space moved to
// such a Profile ("Move its Spaces", when a Profile is deleted) is a Space the person closed, as far as the core can tell, and a deletion that is called off cannot take the Profile out of
// the Trash.
// `id`, `emoji` and `registry` are the Profile's own prefs (crescent.profile_id, crescent.profile_emoji, crescent.workspace_registry): nullopt when the Profile has no usable id (it was never
// read for the Hub: nothing to list) or its registry is there and cannot be read (damaged, or from a newer version: not "no Spaces", so nothing is listed); a registry that is empty or
// missing is a Profile with no Space yet (it gets the made-up Home, as any Profile does).
std::optional<CollectedProfile> ProfileFromRegistry(const std::string& id, const std::string& name, const std::string& emoji, const base::DictValue* registry);
// The same, from the text of the Profile's Preferences file (a Profile that is not loaded); `name` is the Profile's name as the browser keeps it. nullopt for text that is not a
// Preferences file or has no usable id.
std::optional<CollectedProfile> ParseWindowlessProfile(std::string_view preferences, const std::string& name);
// The id the text of a Preferences file claims (its crescent.profile_id) and nothing else: read whether or not the Spaces' registry beside it can be read, and whatever the id looks like. A
// Profile folder whose registry is damaged, or from a newer version, still carries its id (a restored copy of a Profile does), so it still claims it. "" when the text is not a Preferences
// file or has no id.
std::string ParseProfileIdClaim(std::string_view preferences);
// The same, telling "not a Preferences document" apart from "a Preferences document with no id": nullopt for text that is not a JSON object at all (a file that is cut short, empty or damaged: it
// MAY carry an id, so it is no answer), "" for an object with no id.
std::optional<std::string> ReadProfileIdClaim(std::string_view preferences);

// Adds the Profile's nodes, and names it among the Profiles the snapshot speaks for. The ids of its Spaces, folders and pins are made from its own id and theirs (a Space imported
// into two Profiles from one source has one id in both), or are the ones `ids` says a phone gave them, the Spaces and the Favorites list aside; the pins and folders of one list are in
// the order the sidebar shows them.
// `covered` false lists a Profile that is not read (no window): its node and Spaces only, whatever `profile` holds besides, and it is not named among the Profiles the snapshot speaks for.
// `noted` (null: the snapshot does not note removals, and a thing the browser lacks is trashed as it always was): the record of deletions for this vault. With `on`, the snapshot notes removals
// (PublishSnapshot::removals_noted), a thing that is lost is brought back and not trashed, and the markers that are unfinished and made for this vault become PublishSnapshot::removals; what the markers
// came to is told in `noted`.
// A marker of `profile` that this snapshot cannot use says so (PublishSnapshot::set_aside, ::awaited): what it points to must not be taken for lost, or for done.
void SetAside(const crescent::removals::Marker& marker, const std::string& profile, const NodeIds* ids, crescent::sync::PublishSnapshot* snapshot);
void AppendProfile(const CollectedProfile& profile, crescent::sync::PublishSnapshot* snapshot, const NodeIds* ids = nullptr, bool covered = true, crescent::removals::Noted* noted = nullptr);

// ---- Sharing this computer's open tabs (docs/device-open-tabs.md) ----
// What the person chose in Settings, kept in `share.json` (kShareFolder): on by default (no file is the default), and this computer's name as the others call it ("" for the default: the name the system has
// for this computer).
struct ShareSettings {
  bool open_tabs = true;
  std::string name;
  std::string system_name{};  // what the system calls this computer ("Study Mac mini"), read once a run: a new name is taken at the next start. Never in the file.
};
inline constexpr char kShareFile[] = "share.json";
// The file's text as settings: "" (no file) is the defaults, and so is nothing else but a file that says so; nullopt for text that is not whole (damaged), which leaves the settings as they are.
std::optional<ShareSettings> ParseShareSettings(std::string_view text);
std::string SerializeShareSettings(const ShareSettings& settings);
// The name as it is sent and shown: the typed one, else the system's, else "Computer". One line, at most 64 bytes (cut at a character).
std::string ShownComputerName(std::string_view typed, std::string_view system_name = {});
// Where the choice is kept: <user data>/Crescent Share/share.json, OUTSIDE `Crescent Sync/` on purpose. A move of the Hub swaps that whole folder (promotion sets the old one aside, demotion
// archives the Hub's), and a choice kept in it came back as "on" on the computer that had turned it off. The choice is the computer's, whichever role it has.
inline constexpr char kShareFolder[] = "Crescent Share";

// The one truth about the choice while the browser runs (docs/device-open-tabs.md). The file is read once (`OnRead`), and the person's choices after that are what counts: a read that comes
// back after a choice never undoes it (the owner turned sharing off, a late read of the old file turned it on again on a joined computer: #334 round 3). Each choice returns the whole file to
// write, in order (the store writes them on one sequence), and the result of the last write says whether Settings has to tell the person it was not kept.
class ShareState {
 public:
  bool loaded() const { return loaded_; }
  const ShareSettings& settings() const { return settings_; }
  // The person has chosen since the file was read.
  bool chosen() const { return chosen_; }
  // The file was there and could not be read: sharing is off for this run, and nothing is written over the file until the person chooses.
  bool unreadable() const { return unreadable_; }
  // The last write failed: the choice holds for this run, and the next start would read the old one.
  bool write_failed() const { return write_failed_; }
  // The file's text (`nullopt`: it could not be read). Ignored when the state is loaded already, and after a choice. True when what is shown changed.
  bool OnRead(const std::optional<std::string>& text) {
    if (loaded_) return false;
    const std::optional<ShareSettings> read = text ? ParseShareSettings(*text) : std::nullopt;
    settings_ = read ? *read : ShareSettings{/*open_tabs=*/false, /*name=*/""};
    unreadable_ = !read;
    loaded_ = true;
    return true;
  }
  // A choice. Nothing until the file has been read (the controls are off until then). The text to write, or nullopt when nothing changed (and the file is readable).
  std::optional<std::string> ChooseOpenTabs(bool open_tabs) {
    if (!loaded_ || (settings_.open_tabs == open_tabs && !unreadable_)) return std::nullopt;
    settings_.open_tabs = open_tabs;
    return Chosen();
  }
  std::optional<std::string> ChooseName(std::string_view typed) {
    std::string kept;
    const std::string_view trimmed = Trim(typed);
    kept.assign(trimmed.data(), trimmed.size());
    if (!loaded_ || (settings_.name == kept && !unreadable_)) return std::nullopt;
    settings_.name = kept;
    return Chosen();
  }
  // The outcome of the latest write.
  void OnWritten(bool ok) { write_failed_ = !ok; }

 private:
  static std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) s.remove_suffix(1);
    return s;
  }
  std::string Chosen() {
    chosen_ = true;
    unreadable_ = false;
    return SerializeShareSettings(settings_);
  }
  ShareSettings settings_;
  bool loaded_ = false, chosen_ = false, unreadable_ = false, write_failed_ = false;
};
// "macos", "windows" or "linux".
std::string ThisPlatform();
// Whether a snapshot speaks for this computer's open tabs, and what it calls itself: `open_tabs` is exactly what the person chose. With it off the plan is today's, and whatever an earlier send
// left on the Hub is removed once.
//
// `saved` (what the record and the Hub had saved for this computer's rows when the host last read them: crescent::sync::OpenTabSavedRows) is for a look only: the gate's key names the tabs a send
// would publish, and a row's saved title and page are part of its size in that choice (PublishedOpenTabIds), as they are for the plan. Null (a send, an apply round: the plan reads the Hub itself)
// leaves it empty.
void SetOpenTabFields(const ShareSettings& settings, crescent::sync::PublishSnapshot* snapshot, const std::map<std::string, crescent::sync::OpenTabSaved>* saved = nullptr);

// Tells two snapshots apart: the same value for the same nodes in the same order. `with_pin_titles` false leaves the titles of pins and of open tabs out: a page title can change at every look, and
// what has to hold still before a snapshot is sent is the structure (what is where), not those. An open tab's address is structure (a redirect and a quick navigation settle into the last one,
// and a person browsing steadily is sent once they pause), and so is this computer's name and whether it shares; when a tab was last in front is not in it.
// `with_open_tabs` false leaves out everything of the open tabs too: what is left is the library (Profiles, Spaces, folders, pins, deletions).
uint64_t SnapshotKey(const crescent::sync::PublishSnapshot& snapshot, bool with_pin_titles = true, bool with_open_tabs = true);
// The library of each Profile a snapshot speaks for, as one number: its Spaces, folders and pins, their order and places, and what was deleted. Not the titles of pages nor the open tabs: those change all the time, and
// are nothing a person waits for. What Settings tells of a Profile ("Synced", "Syncing") rests on it.
std::map<std::string, uint64_t> LibraryKeys(const crescent::sync::PublishSnapshot& snapshot);
// The Profiles of `now` whose library is not the one that was last sent.
std::set<std::string> UnsentLibraries(const std::map<std::string, uint64_t>& now, const std::map<std::string, uint64_t>& sent);

// A Space moved to another Profile, as the ids say (crescent/space_menu.cc): the Hub's id of each node stays, so that the move is a move and not a Space closed in one Profile and made in
// another (docs/plans/profile-delete-and-snooze-integration.md, step 2). The ids of the receiving Profile are the browser's own (a Space and folders keep theirs unless taken there; the
// pins keep theirs).
struct MovedSpace {
  std::string from_profile, to_profile;  // their crescent.profile_id
  std::string space_from, space_to;
  std::vector<std::pair<std::string, std::string>> folders;  // the folder's id there, its id here
  std::vector<std::string> pins;                              // the identities of the pins that moved
  // The Hub id each node had in the old Profile when the move began (by the node's id there: the Space's, each folder's, each pin's), resolved once from the ids as they were (ResolveMovedHubs) and
  // written in the journal. With it the transfer is an assignment ("the receiving Profile's node is this Hub id"), which gives the same ids however often it is applied, whatever the old Profile's
  // own ids say by then (a Space that goes A, B, A has no binding left to look at). Empty for a move whose ids could not be read: the transfer then looks at the ids as they are.
  std::map<std::string, std::string> hubs;
  // On a computer that joined a Hub: the folder of the pairing whose ids these are (replica_slots.h), looked up when the move began, so that they never go into another pairing's. "" for a Hub's own, and when no
  // pairing was known. `pairing_hub`: which Hub it was paired with then (the folder's "account" file), "" for one without an account.
  std::string pairing, pairing_hub;
};
// Fills `moved.hubs` from `ids` as they are now: the Hub id of the Space, its folders and its pins in the old Profile.
void ResolveMovedHubs(MovedSpace* moved, const NodeIds& ids);
// Binds the receiving Profile's node ids to the Hub ids the Space, its folders and its pins had in the Profile they came from (whatever those were: the browser's own, or a phone's). The made-up
// Home of a Profile with no Space (home-<id>) cannot keep its id and is left. True when something was bound.
// Idempotent: with `hubs` the transfer is an assignment (the receiving Profile's node has this Hub id, whoever else had it lets go), so a replay after a crash that landed the ids and not the
// journal's clearing changes nothing, also when the Space went A, B, A and the Hub id is the one A would make. Without `hubs` (a move whose ids were not read) a node that already has an id of its
// own on the Hub is left as it is. True when something was bound.
bool KeepMovedSpace(const MovedSpace& moved, NodeIds* ids);
// The same move the other way, each node back under the Hub id it had: for a move taken back because the ids could not be saved (crescent/space_menu.cc). It needs `hubs`.
MovedSpace ReversedMove(const MovedSpace& moved);
// Whether `ids` already holds everything `moved` would bind: applying it again changes nothing (the ids file, read back, holds the move).
bool MovedSpaceHolds(const MovedSpace& moved, const NodeIds& ids);
// ids.json as it is on disk, through its two copies only (ReadIdsFile, WriteIdsFile): whether it holds every one of `moves` (read back, so that a move's entry is cleared only when it is there), and the
// moves put into it when phone sync is off (what is read of the two copies, with the moves added, written to both). False when the file cannot be read, or the moves are not in it after. Blocks.
bool IdsFileHolds(const base::FilePath& file, const std::vector<MovedSpace>& moves);
bool KeepMovedSpacesInFile(const base::FilePath& file, const std::vector<MovedSpace>& moves);
// The same, saying why not. kLost: no copy gives the ids while the record (`record_file`) has things, or cannot say: they are made again from the Hub and the record (RecoverLostIds) before anything is sent, and
// nothing may be written meanwhile, or what is written would pass for all the ids there are. kUnreadable: they cannot be read, and there is nothing to make them again from. Blocks.
// ResolveMovedHubs from the ids on disk, when they say what is which: lost ids (as below) and ids that cannot be read leave `moved` without them, and its transfer then looks at the ids as they are, made again
// by then. Blocks.
void ResolveMovedHubsIn(const base::FilePath& ids_file, const base::FilePath& record_file, MovedSpace* moved);
// Who comes first for a move's ids: the one that writes them, or the one that has waited long enough. Asked from any sequence; one of the two answers true, once.
class MoveClaim {
 public:
  bool Begin() { return Take(1); }
  bool GiveUp() { return Take(2); }
  bool begun() const { return state_ == 1; }
  bool given_up() const { return state_ == 2; }

 private:
  bool Take(int as) {
    int none = 0;
    return state_.compare_exchange_strong(none, as);
  }
  std::atomic<int> state_{0};
};
enum class KeptMoves { kKept, kNotKept, kLost, kUnreadable };
// Which pairing's ids a move on a joined computer is about: a client folder's name, "" when there is none (nothing was ever sent), nullopt when nothing says whose. The one written down with the move
// (`recorded`), when it is still there (`recorded_there`); else the one in use (`in_use`: open, or the signed-in account's); else, with nobody signed in, the only one on this computer that has ids (`with_ids`).
std::optional<std::string> PairingOfAMove(const std::string& recorded, bool recorded_there, const std::optional<std::string>& in_use, bool signed_in, const std::vector<std::string>& with_ids);
KeptMoves KeepMovedSpacesIn(const base::FilePath& ids_file, const base::FilePath& record_file, const std::vector<MovedSpace>& moves);
// The moves put into the ids `text` (as they are in memory, with a Hub running) and written to `file`, in one go with their claims: `begun` says which were not given up, and `saved` whether the file, read back, holds
// those. A folder that is not there (the Hub has moved away) is not made again. Blocks.
struct WrittenMoves {
  std::vector<bool> begun;
  bool saved = false;
};
WrittenMoves WriteMovedSpaces(const base::FilePath& file, const std::string& text, const std::vector<MovedSpace>& moves, const std::vector<std::shared_ptr<MoveClaim>>& claims);
// A small file of the sync data (removals.json: what has come of the person's deletions) goes with the Hub when it moves from one computer to another within the same vault: the whole file, kept as it is. True
// when `from_folder` has none, or it was written to `to_folder` and reads back the same; false when it is there and cannot be read or written (the move waits). A file of another vault does no harm (the ledger
// ignores it). Blocks.
bool CarrySyncFile(const base::FilePath& from_folder, const base::FilePath& to_folder, const char* name);
// The same as text, for the journal of a move (Local State): the ids go with the Space only when the move is final, and a crash right after must not lose them.
std::string MovedSpaceToJson(const MovedSpace& moved);
std::optional<MovedSpace> MovedSpaceFromJson(std::string_view text);

// The ids of the Profiles the record (published.json, as text) shows as LIVE at its last send: not marked as deleted, not dropped (`gone_at`), not in the Trash. Only those can have had their folder
// removed without the host being told. A Profile the record already shows dropped or trashed was deleted before this feature shipped and is left alone, in the Hub's Trash, never purged (owner's
// decision: "Profiles deleted before shipping: leave them").
std::set<std::string> RecordProfileIds(const std::string& record_text);

// Whether `node` is a real Space of the browser: not the Home the host made up, and not a stand-in (an untouched starter Space of a Profile that lost its Spaces, which is a node of the snapshot the
// publisher never sends). The one question every reader of the snapshot asks, so that a stand-in counts as no Space everywhere: when a Profile has a real Space, when a Hub Space may be bound to the stand-in,
// when something is a node the Hub does not have.
inline bool IsRealSpace(const crescent::sync::PublishSnapshot& snapshot, const crescent::sync::PublishNode& node) {
  return node.type == "space" && !snapshot.made_up_spaces.contains(node.id) && !snapshot.stand_in_spaces.contains(node.id);
}

// ids.json says which of this browser's things is which on the Hub, where the two differ (NodeIds). When it is lost, or a day old, a thing the record says this computer has on the Hub (live, its own, no mark
// that the person deleted it) is one the browser has no node for, and the browser has a node the Hub has not: the same thing under the id it adopted it with. They are matched by that id and by nothing else (the
// id the browser gave it when it adopted the Hub's: the Hub's own when that is a UUID, else the one made from it: AdoptedRawId). A name, an address or being the only one left says nothing about a thing the person
// may have made since: such a node stays separate (it is sent as a new thing, and the Hub's own comes back here as at a first join; at worst a second copy, never two things taken for one). A round in which the
// ids were not lost matches nothing, since no node of the browser has the id of a thing the Hub has. Nothing is changed in the browser, nothing is sent: the caller saves `ids` and ends the round
// (docs/plans/removals-without-questions.md, 7.8). `snapshot` is the browser as it reads now (covered Profiles only), `profiles` the Hub Profiles this computer speaks for. True when `ids` changed.
// `unsure`, when given, gets the Profiles of which something the record has was not found again while something here is unknown: that may be the same thing under another id (not a thing
// with an id of this browser's own making, while the ids are there). Of a Profile that is only listed the Spaces are looked at.
bool RecoverLostIds(const crescent::sync::PublishSnapshot& snapshot, const std::set<std::string>& profiles, NodeIds& ids, const std::map<std::string, crescent::sync::HubNode>& hub, const std::string& record,
                    const std::map<std::string, std::set<std::string>>& marked_things, base::FunctionRef<void(base::DictValue)> trace, std::set<std::string>* unsure = nullptr);
// RecoverLostIds, Profile by Profile, in every round: ids.json may be lost, or a day old (a copy that was put back). `all`: everything that can be read, with or without a window (once in each run, and while
// the ids are lost or a Profile waits; else what a window reads); `windowed`: what a window reads. A Profile that `all` does not have when the ids are lost is remembered (NodeIds::unrecovered), and so is one
// with no window that is unsure (sent, it could be made twice): it waits for its window. True when the ids changed (they are then to be kept again).
bool RecoverIdsByProfile(const crescent::sync::PublishSnapshot& all, const std::set<std::string>& windowed, const std::set<std::string>& profiles, NodeIds& ids,
                         const std::map<std::string, crescent::sync::HubNode>& hub, const std::string& record_text, const std::map<std::string, std::set<std::string>>& marked_things,
                         base::FunctionRef<void(base::DictValue)> trace);
// The things (by Profile id, the browser's ids of pins, folders and Spaces) that an open deletion marker names and that are bound to no Hub id yet: a thing the person deleted has no node to match, so recovery
// matches these as well (RecoverLostIds). From the preferences of every Profile, loaded or read from the disk, and the pin removals not yet written.
std::map<std::string, std::set<std::string>> UnboundMarkedThings();
// Ids lost: a Space whose own record names the Hub's Space it was bound to (workspace_registry.h: kSpaceHubIdKey) is bound to it again, when the Hub still has that Space live under the Profile and nothing else is bound to it.
// Exact only. True when anything was bound.
bool RestoreSpaceBindings(NodeIds& ids, const std::map<std::string, crescent::sync::HubNode>& hub);
// Whether the ids that were read cannot be trusted, so that they are made again before anything is sent (NodeIds::lost): there is no file, or none that can be read (`ids` null or `missing`), or it is an older copy than
// the record was written with. With no file, only when there is something they were for: a record that has things, or (`linked`) a Profile that belongs to the library already. The first time there is nothing to lose.
bool IdsAreLost(const NodeIds* ids, bool missing, const std::string& record, bool linked);
// A Profile's marks as its preferences keep them (kSyncMarksPref).
crescent::sync::ProfileStamp StampFromPref(const base::DictValue& marks);
base::DictValue StampToPref(const crescent::sync::ProfileStamp& stamp);
// The marks a record was made with, by Profile (publisher.h: Published::Entry::made_with).
std::map<std::string, std::string> RecordMarks(const std::string& record);

// Each node of the snapshot -> the Profile it is in (walking up through folders and Favorites lists), for telling whose a node was.
std::map<std::string, std::string> ProfilesOfNodes(const crescent::sync::PublishSnapshot& snapshot);

// Whether a Profile is read at all: with no list of folders every Profile is (the Hub Mac); with one (a joined Mac) only the Profiles linked to the Hub's, by the name of their folder in the
// user data directory, and any other is neither read, listed, nor given a sync id.
// `excluded_folders` (every caller passes one, nullptr for none) are the folders that hold a Hub Profile's id and are neither linked nor Hub-owned (mac_sync_policy.h: the invariant): such a folder is
// never read, whatever `only_folders` says, so no Profile is made up for it and nothing of it is published (a Hub passes the pending and kept-apart folders, held_folders.h).
inline bool FolderMayBeRead(const std::set<std::string>* only_folders, const std::set<std::string>* excluded_folders, const std::string& folder) {
  if (excluded_folders && excluded_folders->contains(folder)) return false;
  return !only_folders || only_folders->contains(folder);
}

// Whether a Profile with a window is read and published: a regular Profile that is not still restoring, not marked for deletion and not temporary (an ephemeral Profile, which a policy can force,
// is removed by Chromium's own cleanup after a crash without a word to the host, so its text must never reach the record).
bool ProfileMayBePublished(bool regular, bool restoring, bool marked_for_deletion, bool ephemeral);
// Whether the browser read any Profile: the Profiles a snapshot speaks for BEFORE the gone and deleted ones are added to it (a Profile that is gone is covered with nothing in it so that the Hub
// trashes it; that reads nothing, and a send that could only do that is no send of the browser's state).
bool SomethingWasRead(const crescent::sync::PublishSnapshot& as_read);

// ---- Ids the Hub has purged ----
// PublishResult::purged_profiles and purged_ids: an id the Hub has purged can never be used again, so what had it is given another (SPEC 6.4). A Profile that was purged itself (a deleted
// folder brought back) gets a new id as a whole: the caller regenerates those (`profiles`). Any other node, a Space, a folder or a pin, gets a new Hub id of its own, bound to the browser's id
// in `ids`: the Profile it is in keeps its id and everything else in it, so that restoring one purged pin does not trash a live Profile on the Hub. `profile_of` is each node's Profile (a node
// the snapshot listed); a node it does not name is placed by the Profile id in front of its own ("<profile>_<id>"). `new_id` makes a lowercase UUID. `unplaced` counts the purged ids that no
// Profile could be found for, which stay purged and are not sent.
struct PurgedReissue {
  std::set<std::string> profiles;
  size_t nodes = 0, unplaced = 0;
};
PurgedReissue ReissuePurged(const std::vector<std::string>& purged_profiles, const std::vector<std::string>& purged_ids, const std::map<std::string, std::string>& profile_of, NodeIds* ids,
                            const std::function<std::string()>& new_id);

// The `crescent.profile_id` in the text of a Preferences file: "" when it is a Preferences file without one, nullopt when it is not one that can be read. Used to tell a Profile that is not
// loaded from a new one that has taken its folder's name.
std::optional<std::string> ParseProfileSyncId(std::string_view preferences);

// ---- Profiles that were deleted ----
// The Profiles on the host's list of deleted ones that a snapshot speaks for: each one the browser does not list (a Profile the snapshot lists exists, so its deletion did not happen, and covering
// it would have the Hub trash what it holds that is not listed: its pages, of a Profile with no window). `deleted` are their ids.
std::set<std::string> DeletedToCover(const std::vector<std::string>& deleted, const crescent::sync::PublishSnapshot& snapshot);

// ---- Apply rounds ----
// A round of applying (PhoneSync::OnApplyRead) brings a phone's changes into the Profiles the browser READ in that round, and `snapshot.covered` names exactly those. With no window open it is
// empty, which the core's plan reads as "every Profile listed" (what a first send uses): the plan may then name actions, but `reached` stays empty and nothing owed is cleared. So the host makes
// no round at all while no window is open (a page made in a Profile with no window has nowhere to show and would be reported as made), and never runs an action in a Profile that is not in `covered`.
bool ApplyRoundMayRun(const crescent::sync::PublishSnapshot& snapshot);

// The Profiles of a snapshot made for a send that have a window: what an apply round may look at and bring things into. The ones read from their preferences with no window
// (PublishSnapshot::windowless) are covered for the send only.
inline std::set<std::string> WindowedCovered(const crescent::sync::PublishSnapshot& snapshot) {
  std::set<std::string> windowed;
  for (const std::string& id : snapshot.covered) {
    if (!snapshot.windowless.contains(id)) windowed.insert(id);
  }
  return windowed;
}

// For a send: a Profile that has a window but was not reached by an apply round since it can be read (`applied`: the Profiles that were) may be behind the Hub, like one with no window, so it is sent for by the
// same rule (PublishSnapshot::windowless): only what is provably a change made here goes, and the rest follows once a round has reached it.
inline void ReadAsWithNoWindow(crescent::sync::PublishSnapshot* snapshot, const std::set<std::string>& applied) {
  for (const crescent::sync::PublishNode& node : snapshot->nodes) {  // (a deleted Profile is covered with nothing in it, and is not one of these)
    if (node.type == "profile" && snapshot->covered.contains(node.id) && !applied.contains(node.id)) snapshot->windowless.insert(node.id);
  }
}

// Runs the plan's actions in order with `run`, which makes one in the browser and says whether it did. `done[i]` is whether action i was made. An action whose Profile the round did not read
// (not in `snapshot.covered`, or no Profile at all is covered) is refused: not run, not done, and counted in `*refused` (an action that is not done is planned again by the next round).
// `limit`: at most this many actions are run (a joined Mac makes 150 at a time so a large first library does not hold the browser); the rest are not done, which the record already treats
// as "plan them again", and are not counted as refused.
std::vector<bool> RunApplyActions(const crescent::sync::ApplyPlan& plan, const crescent::sync::PublishSnapshot& snapshot,
                                  const std::function<bool(const crescent::sync::ApplyAction&)>& run, size_t* refused = nullptr, size_t limit = static_cast<size_t>(-1));

// A Profile with no window open is not covered (nothing is known of it), and a deleted one never has a window again: what the Hub was told about it would stay for good. So the browser
// keeps, between runs, the folder of every Profile it has read (Profile id -> the folder's name in the user data directory), and a Profile whose folder is no longer one of the browser's
// is covered with nothing in it: the Hub moves it to the Trash.

// Adds what was read now (`seen`, the same shape) to `known`: true when that changed it.
bool NoteProfileFolders(std::map<std::string, std::string>* known, const std::map<std::string, std::string>& seen);

// The ids of `known` whose Profile is gone: its folder is not one of the browser's any more (`exists` says: deleted, or marked to be), or now holds a Profile with another id. A folder that
// is still there but was not read now (no window open) keeps its id.
std::set<std::string> GoneProfiles(const std::map<std::string, std::string>& known, const std::map<std::string, std::string>& seen,
                                   const std::function<bool(const std::string& folder)>& exists);

// What a look with no Profile covered (every window closed, or none read yet) still owes the Hub about this computer's own open tabs (#334 round 3). The send is never made for such a look (nothing
// is known, and a planner given nothing covered would take that for every Profile), and that also held back the two things that are known: the person closed the last window of a Profile (its
// `no_open_tabs`: the Hub's rows for it must go), and the person turned sharing off (the one forget). Never at quit (the next start restores those tabs, which are still open as far as the person
// is concerned) and never while a Profile is restoring (its windows are not back yet, which is not the same as none), and never before the choice has been read.
enum class OwnTabsAction { kNone, kCloseClosed, kForget };
inline OwnTabsAction OwnTabsWithoutCoverage(bool share_loaded, bool sharing, bool has_closed_profiles, bool quitting, bool restoring) {
  if (!share_loaded || quitting || restoring) return OwnTabsAction::kNone;
  if (!sharing) return OwnTabsAction::kForget;
  return has_closed_profiles ? OwnTabsAction::kCloseClosed : OwnTabsAction::kNone;
}

// What Crescent Sync/compaction.json ({"checkpoint": unix seconds of the last compaction that worked}) was when it was read at a start (#334 round 6). A file that is MISSING is the only one a
// baseline is written to at once. One that is UNREADABLE (an I/O error, an empty file, text that is not JSON, JSON that is not an object with a number "checkpoint", or a number outside
// 1 .. year 9999) may hold the real baseline, or a person's own repair of it: it is never replaced, not even after a compaction that worked; the schedule counts the day from the start (in memory)
// and the file is read again at the next start. A file with a FUTURE time (the clock was set back) is well formed: the day is counted from now, it is not rewritten at once, and the next
// compaction that worked replaces it with the true time. A file that is KNOWN is used as it is.
enum class CompactionFile { kMissing, kUnreadable, kFuture, kKnown };
struct CompactionBaseline {
  CompactionFile file = CompactionFile::kMissing;
  int64_t checkpoint_s = 0;  // the baseline to restore: 0 unless the file is known
};
// `text`: crescent/phone_sync_files.h ReadSyncFile's answer (nullopt: could not be read, or is empty; "": there is no file).
inline CompactionBaseline ReadCompactionBaseline(const std::optional<std::string>& text, int64_t now_s) {
  constexpr double kLatest = 253402300799.0;  // 9999-12-31T23:59:59Z
  if (!text) return {CompactionFile::kUnreadable, 0};
  if (text->empty()) return {CompactionFile::kMissing, 0};
  const std::optional<base::Value> parsed = base::JSONReader::Read(*text, base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_dict()) return {CompactionFile::kUnreadable, 0};
  const std::optional<double> number = parsed->GetDict().FindDouble("checkpoint");
  if (!number || !std::isfinite(*number) || *number < 1 || *number > kLatest) return {CompactionFile::kUnreadable, 0};
  const int64_t checkpoint = static_cast<int64_t>(*number);
  if (checkpoint > now_s) return {CompactionFile::kFuture, 0};
  return {CompactionFile::kKnown, checkpoint};
}
// Whether a baseline is written to compaction.json when the clock is restored, and whether one is after a compaction that worked. Neither replaces an unreadable file.
inline bool WriteCompactionBaselineAtStart(CompactionFile file) { return file == CompactionFile::kMissing; }
inline bool WriteCompactionBaselineAfterSuccess(CompactionFile file) { return file != CompactionFile::kUnreadable; }

// When the Hub that this computer hosts is asked to compact its journal (docs/device-open-tabs.md; publisher.h: CompactionDue). Two things are kept apart, which a single "last asked" time
// ran together (#334 round 3): where the last compaction that really *worked* got to (`through`, the Hub's own compactedThrough in its answer, and when) and what is still owed. A call that failed,
// or that the Hub could only do part of (a device in use has not read that far), moves neither the age baseline nor counts as done: it is asked again after kRetrySeconds. The age baseline is the
// computer's own time of the last full success, kept in a file, so that a browser which restarts every day does not wait a day again each time (the head baseline is the Hub's own).
class CompactionClock {
 public:
  static constexpr int64_t kRetrySeconds = 300;
  // The baselines as they were when the browser started: `checkpoint_s` is the unix time of the last full success (0: never known, which counts from now), `through` the Hub's compactedThrough.
  // Returns true when the age baseline is a new one (none was known, or it lies in the future): the caller writes it down at once, or a browser that is restarted every day would start the
  // day again at each start and never compact while the journal stays short.
  bool Restore(int64_t checkpoint_s, int64_t through, int64_t now_s) {
    const bool known = checkpoint_s > 0 && checkpoint_s <= now_s;
    checkpoint_s_ = known ? checkpoint_s : now_s;
    through_ = through > 0 ? through : 0;
    restored_ = true;
    return !known;
  }
  bool restored() const { return restored_; }
  int64_t checkpoint_s() const { return checkpoint_s_; }
  int64_t through() const { return through_; }
  bool outstanding() const { return outstanding_; }
  // Whether to ask now for compaction through `head` (not before the baselines are restored, never while an ask is open).
  bool Due(int64_t head, int64_t now_s) const {
    if (!restored_ || in_flight_ || head <= through_) return false;
    if (outstanding_) return now_s - tried_s_ >= kRetrySeconds;
    return head - through_ >= crescent::sync::kCompactAfterEntries || now_s - checkpoint_s_ >= crescent::sync::kCompactAfterSeconds;
  }
  void Asked(int64_t head, int64_t now_s) {
    in_flight_ = true;
    outstanding_ = true;
    tried_s_ = now_s;
    asked_ = head;
  }
  // The answer: `ok` (no error code), and the Hub's compactedThrough when it said. True when the age baseline moved (the caller writes it down).
  bool Answered(bool ok, std::optional<int64_t> compacted_through, int64_t now_s) {
    in_flight_ = false;
    if (!ok) return false;
    const int64_t reached = compacted_through ? *compacted_through : asked_;
    through_ = std::max(through_, reached);
    if (reached < asked_) return false;  // part of it: asked again later, and the day is not counted from now
    outstanding_ = false;
    checkpoint_s_ = now_s;
    return true;
  }

 private:
  bool restored_ = false, in_flight_ = false, outstanding_ = false;
  int64_t checkpoint_s_ = 0, through_ = 0, tried_s_ = 0, asked_ = 0;
};

// When the Hub that this computer hosts is asked to sweep the files no node names ("sweepFiles", SPEC 8.8; native/core/sync/desktop.h): once soon after the Hub starts (kFileSweepFirstSeconds, never
// at once), then about every kFileSweepEverySeconds, only while the Hub serves and no move of it is under way. It counts seconds of a clock that does not jump (the browser's monotonic one), so a
// clock that is set back or forward changes nothing here; what a file's age is made of is the Hub's own business (hub.h: PlanBlobSweep). A sweep that failed, or that the Hub refused (a move, a journal
// that was not level), is asked again after kRetrySeconds. A restart of the Hub starts the count again (a restart is when a phone that was waiting has most likely said what it names); an answer to an
// ask made before that restart is dropped (each start is a new generation: Asked hands it out, Answered checks it), so it cannot move the new first sweep to six hours on. The object is never made
// anew while the host lives (the generation would start over): Start is how it begins again.
class FileSweepClock {
 public:
  static constexpr int64_t kRetrySeconds = 10 * 60;
  void Start(int64_t now_s) {
    started_ = true;
    in_flight_ = false;
    ++generation_;
    next_s_ = now_s + crescent::sync::kFileSweepFirstSeconds;
  }
  bool started() const { return started_; }
  bool in_flight() const { return in_flight_; }
  int64_t next_s() const { return next_s_; }
  // Whether to ask now: never before Start, never while an ask is open, not unless the Hub serves, never while a move is held, and not before the time.
  bool Due(int64_t now_s, bool serving, bool moving) const { return started_ && !in_flight_ && serving && !moving && now_s >= next_s_; }
  // The generation this ask belongs to: to be handed back with its answer.
  uint64_t Asked() {
    in_flight_ = true;
    return generation_;
  }
  // The answer to an ask made in `generation`: `ok` (no error code). The next sweep is a period after a sweep that worked, and a retry time after one that did not. False (and nothing changed) for an
  // answer from before the last Start.
  bool Answered(uint64_t generation, bool ok, int64_t now_s) {
    if (generation != generation_) return false;
    in_flight_ = false;
    next_s_ = now_s + (ok ? crescent::sync::kFileSweepEverySeconds : kRetrySeconds);
    return true;
  }

 private:
  bool started_ = false, in_flight_ = false;
  uint64_t generation_ = 0;
  int64_t next_s_ = 0;
};

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_COLLECT_H_
