// Copyright 2026 Crescent Authors. MIT License.
// The browser's own state, told to the Hub: what the browser has (its profiles, Spaces, folders and pins) against what the Hub was last told, as the commands that bring the
// Hub's tree up to date (SPEC 6). Pure: no files, no network, no browser types; the host collects the snapshot, applies the commands through DesktopHub (action "command") and
// keeps `Published` between runs.
//
// Only what the browser told the Hub is ever touched: a node a phone made, or a change a phone made to one of these nodes' placement or text, stays until the browser's own
// copy of that same thing changes. A page the browser no longer has is moved to the Trash (SPEC 6.2), not purged, and one that comes back (the same id) is moved out of it. One the
// browser no longer has that the Hub keeps under another live Profile (a phone moved it there) belongs to that Profile now: it is left there, and apply.h brings it in.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/json.h"
#include "native/core/sync/removals.h"

namespace crescent::sync {

// One thing the browser has, in the Hub's terms (SPEC 6.1).
struct PublishNode {
  std::string id;      // 1-128 of A-Za-z0-9_-, never "root" or "trash": a Profile's stable id, a Space's or folder's id, a pin's identity
  std::string type;    // "profile", "space", "folder" or "pin"
  std::string parent;  // "root" (a profile), the id of a node that may hold this one (SPEC 6.2), or "fav:<profile id>" (a pin that is a Favorite)
  std::string name;    // profile, space, folder: 1-256 bytes (longer is cut at a character)
  std::string icon;    // optional, at most 64 bytes (longer is left out)
  std::string theme;   // profile, space, folder: optional, at most 64 bytes (longer is left out)
  std::string url;     // pin: an http or https address of at most 8192 bytes (a user name and password in it are left out: a password is never sent)
  std::string title;   // pin: at most 2048 bytes (longer is cut at a character); empty or blank: not known, so the title the Hub was last given, else the address
  bool page_title = false;  // pin: `title` is the page's own (or not known), nobody called the pin that. The Hub has one title and cannot say which it is, so a page's own never replaces one the Hub was given for this address
  bool imported = false;  // pin: an import made it, so the command that first creates it in the Hub is the import's (SPEC 3.4, actor "import"); every later change is the person's
  // pin: its snooze, in milliseconds since the Unix epoch (SPEC 6.1): a time to come is asleep, one that has passed is due, 0 is awake (never snoozed, or woken: opened, Dismiss, Wake
  // Now). Not set: the browser cannot say (it has no tab of this pin to read it from), and nothing about the snooze is changed. A host that does not set it never wakes a pin. Only a
  // pin in a Space snoozes: a Favorite is always awake, whatever is given here. A value outside 0 .. kSnoozeLimitMs - 1 is taken as not set.
  std::optional<int64_t> snooze;
  // tab (only in a snapshot with `open_tabs`; `parent` is "today:<space id>"): when the person last had it in front, in milliseconds. The most recently used tabs are the ones kept when the
  // protocol's limits are reached (SPEC 6.10); 0 is not known (the oldest).
  int64_t viewed_ms = 0;
};

// What is saved for one open tab's row, by its id: the content (canonical JSON) the record and the Hub hold for it, and the length of the saved page the Hub shows on it. This is all a row's size
// depends on that the snapshot does not say (OpenTabSavedRows builds it from the record and the Hub's tree; MakeOpenTab in publisher.cc is the one rule that uses it).
struct OpenTabSaved {
  std::string record_content, hub_content;  // "" when there is none
  size_t capture_bytes = 0;                 // the canonical length of the saved page the Hub shows on the row (0 when it has none)
};

// What a Profile's preferences say of themselves, so that an older copy of them, or of the record, is known for one (docs/plans/all-profiles-sync.md, section 10). Every stretch of changes of the Profile's Spaces,
// folders and pins has a mark, "<random>.<count>": written with each change, in the same write, one higher in its count; a new stretch begins once a record may have been made with the last mark. The record has the
// mark it was made with (Published::Entry::made_with), and the preferences remember which that was: the two belong together when the record's mark is one the preferences remember, and no copy from before can have it.
struct ProfileStamp {
  std::string recorded;            // the mark of the last record the Profile knows to be written ("" for none)
  std::vector<std::string> since;  // its marks since then, the oldest first
  const std::string& Now() const { return since.empty() ? recorded : since.back(); }
  // Whether preferences that say this have in them what the record that was made with `made_with` has.
  bool Has(const std::string& made_with) const;
  // Something changed: `fresh` is the random part of the mark of a new stretch, or "" to count on in this one.
  void Change(const std::string& fresh);
  // The record made with `made_with` is written. True when this changed what is remembered. (Written after the record: a crash between the two loses nothing, the mark is still in `since`.)
  bool Written(const std::string& made_with);
};

// Everything the browser has right now. The nodes with one parent are in the order the person sees them; no order is needed across parents (a parent may follow its child).
struct PublishSnapshot {
  std::vector<PublishNode> nodes;
  // The profiles (their ids) this snapshot speaks for. For what a send and an apply plan DO, empty reads as all of them; but empty names no Profile the host read, so an apply round made
  // with it REACHES none and ends no Published::owed (a host that has read every Profile says so by naming them all). What the Hub was told about a profile that is not named stays as it is, nothing under it is dropped, moved
  // or trashed: a Profile with no window open has pins nobody can read now, and leaving it out of `nodes` must not read as the person having closed them all. Such a Profile is
  // still LISTED: its node, and its Spaces as its registry on disk tells them, in `nodes` and not in `covered`. A Space that "Move its Spaces" took to it is then seen to have moved;
  // left out, it is a Space the person closed, as far as anything can tell, and is trashed and in time purged with the Profile it was in (publisher_test: AMovedSpaceAnd...).
  // ONE RULE, on a host that notes removals, for every Profile that is not read from a window (listed only, or `windowless`): it is as the disk has it, which may be behind the Hub, so only what can be shown to be a change made here is
  // sent: a new thing, a removal with its own note, or a thing the Hub still has exactly as the record says it was told. Everything else waits for a window (publisher.cc: WaitsForAWindow).
  std::set<std::string> covered;
  // The profiles in `covered` that have no window: the host read their Spaces, folders and pins from their preferences (the kept pins), not from a window's tabs. A send speaks for them (what was
  // pinned, renamed, moved or removed there reaches the Hub though the window is closed), by the rule above and with three limits: it never says anything of their open tabs (their rows on the Hub stay as they are,
  // unless `no_open_tabs` says the last window was closed), a thing the record has and the read lacks is lost and never trashed (as for any lost pin), and an apply round reads `covered` of a
  // snapshot made for it, which does not have them: nothing is brought into a Profile that cannot show it.
  std::set<std::string> windowless;
  // The profiles (their ids) whose last Space the person deleted (the host's kProfileSpacesRemovedPref) and that have no window to read: listed, with the made-up Home, NOT covered. The Spaces the record
  // knows of such a Profile, and everything in them (their folders, pins and Today rows), were the person's to delete and go to the Trash; whatever else the record holds under the Profile that is not in a Space
  // (its Favorites: they belong to the Profile, not to the Space) is not spoken for and stays live, as for any Profile that is listed and not covered. Only read while some other Profile is covered.
  std::set<std::string> emptied;
  // The Hub ids of Spaces the person deleted as their Profile's last Space (the host's kProfileTrashedSpacePref), whatever the Profile is now (covered, listed with no window, given a new Home). What the record holds in one of them is
  // trashed only if, on the Hub NOW, it is still in that Space (or is the Space): a phone may have moved it out since (a Favorite promoted from a pin). Harmless once the Space is in the Trash (its entries are gone), so the host leaves it set.
  std::map<std::string, std::string> removed_spaces;  // Space id → the id of the Profile it was the last Space of
  // The host keeps each Profile's pins across restarts and says which were removed (crescent/kept_pins.h). Set, a pin is trashed only when `removed_pins` names it: one the record holds that
  // the browser merely lacks was lost (a session restore that brought back part of the windows, a saved list that is damaged, one an older build never kept), which must not read as the person
  // unpinning it. Such a pin is not trashed: the record lets go of it and apply.h brings it back.
  bool pins_kept = false;
  std::map<std::string, std::set<std::string>> removed_pins;  // by the Profile they were removed from (its node id): the Hub ids of the pins that were removed here (by the person, or a command made for them)
  // The host notes every removal the person makes, for pins, folders and Spaces (docs/plans/removals-without-questions.md, 7.1). Set, a pin, folder or Space the record has and the browser lacks, with no
  // marker in `removals` (and none of the notes above), was LOST and not removed: it is released from the record, not trashed, not counted by CountDropped, and what holds it stays; the apply side
  // (apply.h) brings it back. Not set (the default): a folder or Space the browser lacks is trashed as it always was, and pins follow `pins_kept`.
  bool removals_noted = false;
  // The markers (7.2, 7.3), by the Hub id of the thing removed, whatever Profile the record names for it (a Space moved to another Profile and deleted before the move was sent is matched by its Hub id).
  // A marker is the deletion's own id (ValidMarkerId: 1 to kMaxMarkerId = 20 characters of A-Za-z0-9_-, never "-": it becomes the deletion's id in the Trash position, 7.10) AND the Hub id of the Profile
  // the thing was deleted from (the host has both: every marker hangs on that Profile's preferences). The Profile is what the mark names, and what protects a thing that somebody has moved to another Profile
  // since (it stays there, reported in `kept`); it does not depend on the record. A marker that fails ValidMarkerId, or names no Profile the Hub has, takes part in nothing and is in PublishPlan::refused
  // (BAD_MARKER, NO_PROFILE). Honoured for a Profile that is not covered too: its last window closed after its last Space was deleted. They stay with every part of a snapshot (SnapshotOfProfiles).
  // A thing the person moved to another Profile is made again there under a new id, and its marker says which (`to`, in the Profile `to_profile`). Such a deletion waits until the Hub has the copy (the record has it, or
  // the same plan makes it, before it trashes anything): a target that is closed, or not settled, must not leave the page nowhere on the other computers, and holds back nothing but these ids (publisher.cc: CopyOf).
  struct Removal {
    std::string marker;
    std::string profile;
    std::string to = std::string();
    std::string to_profile = std::string();
  };
  std::map<std::string, Removal> removals;
  // Of the markers that are not in `removals` this time (their Profile is left out of this send, or the host could not use them yet): the copies they point to (`to`) and the things they are for, by Hub id. A copy that was
  // never told and has gone from where it was put keeps its own marker while one of those still points to it: else nothing would say any more where the old thing went, or that the person deleted it. And a copy that is
  // not where it was put, and has its marker among those, is not lost: what became of it is said by a later send.
  std::set<std::string> awaited, set_aside;
  // The Profiles (their ids) that are in this library, listed in `nodes` now or not (one that cannot be read, or rests after a refusal): a copy in one of them may still come. One in any other Profile (kept on this
  // computer only, another account's, deleted) never does, and the deletion waits for nothing. Only read for a `to_profile` that is not listed.
  std::set<std::string> library;
  // The "home-<profile>" ids that a real Space of the browser is (or was) bound to (the host's id binding: a starter Space a link bound to the Hub's Home, or a Home applied from the Hub). When such a Space is gone from the
  // snapshot, the person deleted it, and the Hub's node goes to the Trash as any Space does. An id not in here that the browser stops listing is just not claimed any more and is left on the Hub.
  std::set<std::string> bound_homes;
  // A joined Mac (docs/design/mac-to-mac-sync.md): a Profile's place, emoji and colour are the Hub Mac's, so no Profile node is ever made, moved or have its emoji or colour written, whatever
  // order the browser lists its Profiles in. Its NAME is written only for a Profile whose record entry is `name_synced` (the Hub's name was made this Mac's first): then a changed name is sent
  // like any other synced name, and nothing else of the Profile is. The record keeps what the Hub has for it, and everything under the Profile is planned as usual. (The replica's guard
  // refuses every other Profile op, and a refused command is a whole send that stops; this keeps one from being made.)
  bool keep_profile_places = false;
  // The Spaces in `nodes` that the host made up (crescent/phone_sync_collect.h: the "Home" of a Profile whose registry has no Space yet): no Space of the browser stands behind them, so an apply
  // plan puts nothing in them. A Space with the same kind of id that is NOT listed here is a real Space of the browser which has been given that id (a joined Mac's starter Space is bound to the
  // Hub Profile's first Space, and that is the made-up "home-<profile>" when the Hub Mac's Profile had no Space yet): pages, folders and Favorites go in it as in any other.
  std::set<std::string> made_up_spaces;
  // Hub ids (pins, folders, the pages of splits) that the host placed elsewhere because their own place is missing here: with the Space registry lost, the browser shows the pins of missing Spaces and folders in its first
  // Space for the time being. PlanPublish writes no move, no order and no new place for them (their content and names go on as usual), and the record keeps the place it had; they do not stop their missing Space or
  // folder from being released and brought back; PlanApply does not read the browser's place as the person's change, and once their own place is back here it moves them there by an ordinary action. One that the Hub
  // has never had is published at the place it is shown in. When the Hub's place for it is itself deleted (marked), the rule of removals-own-mark.md point 6 holds: it follows the Hub.
  std::set<std::string> displaced;
  // The Spaces in `nodes` that are a stand-in (an untouched starter Space of a Profile that lost its Spaces): never published, and no reason to refuse the Spaces and Favorites the Hub has, which PlanApply creates though
  // the Profile has no real Space yet. The host binds a stand-in to FirstLiveSpaceOf (apply.h) and replaces it by the Space it is bound to. Older hosts leave it empty and keep the refusal.
  std::set<std::string> stand_in_spaces;
  // The profiles (their ids) whose first Space is one the person has not finished making: it is not in `nodes`, so the first Space listed there is not the Profile's main Space. Neither a send
  // nor a plan reads it; the question about a held removal does (crescent/mass_removal_policy.h: HeldApply).
  std::set<std::string> unfinished_first;
  // Open tabs (SPEC 6.10, docs/device-open-tabs.md): when set, this snapshot also speaks for the open Today tabs of the Profiles it covers: the nodes of type "tab" in `nodes` (each under
  // "today:<space id>") are this computer's open tabs, published as held tabs; one that is no longer in it is closed on the Hub (tab.close, never node.trash); and this computer's label is
  // written to the `devices` collection. Not set (the default): the plan is byte for byte what it was before open tabs existed, tab nodes are skipped as BAD_TYPE, and what an earlier send
  // with it set left on the Hub is removed once (tab.forget and the label's deletion: the person turned sharing off).
  bool open_tabs = false;
  // With `open_tabs`: the Profiles (their ids) that are listed and not covered, and whose last window the person closed while the browser went on running: they have no open tabs, so the
  // rows this computer has for them are closed. (A Profile that is not covered and is not here keeps its rows: its windows are not open, or its session is still being put back.)
  std::set<std::string> no_open_tabs;
  // With `open_tabs`: this computer's name for itself (1-64 bytes; blank or longer than that is cut or read as "Computer") and its platform ("macos", "windows", "linux": lower-case letters and
  // digits, at most 32; anything else is left out).
  std::string device_name, device_platform;
  // With `open_tabs`: what is saved for each of this computer's rows, by tab id, as the host last read the record and the Hub's tree (OpenTabSavedRows): the title a blank one keeps, and the
  // saved page, both part of a row's size. Only PublishedOpenTabIds reads it, so that a look counts a row's size as the plan does (both build the row by MakeOpenTab): PlanPublish reads the
  // record and the Hub itself, and ignores this. A row that is not here has none (a new tab, or a host that has not read the Hub yet: then a look may be a little behind, and the next look
  // after a read puts it right).
  std::map<std::string, OpenTabSaved> open_tab_saved;
  // The publishing device's own id (DesktopHub "status": `device`) and the time in milliseconds since the Unix epoch. PublishNow sets both from the Hub (its "status" and `now_ms`) when they are
  // left empty; a plan made by hand sets them itself. The id tells the open tabs (SPEC 6.10) that the Hub shows as another device's from this computer's own. A plan with NO verified id (empty)
  // takes every held tab for another device's and writes no op that names a held row, and PlanOpenTabs writes nothing at all (nothing can be closed or moved by a device nobody has named).
  // Without a time the commands carry no `at`.
  // Which planner owns which op on a held row (exactly one does; planning and sending the same op from two places is a bug):
  //   - Another device's open tab (`held_device` not this device): no op in either planner names it, in any path (move, text, trash, close), whatever the browser has of that id. Only its
  //     device writes it (NOT_OWNER otherwise). A pin of this computer's that a phone unpinned is one: the computer's own stale pin of that id is left alone and is never written over the
  //     phone's tab; its identity is settled when the id is purged (PublishResult::purged_ids: the host gives the local tab a fresh id) and, until then, by the holder's membership
  //     (PurgeWait IN_USE).
  //   - This computer's own open tab (`held_device` is this device): PlanOpenTabs owns every op that names it: its create, its text, its place among Today's rows, its close (tab.close,
  //     never a trash) and, when the browser lists the id as a PIN (the person pinned the tab again, Cmd+D), the move out of Today to the pin's place (a move with no `hold` makes it a pin on
  //     every device) with the pin's text. PlanPublish (the browser planner) works that move out (PublishPlan::pinned, ::release) because the place among a pin's siblings is its to know, and
  //     sends none of it: it never trashes or drops an own-held row, and never writes one the browser does not list as a pin. A local rename or a move to Favorites of such a pin is sent as
  //     usual, by PlanOpenTabs along with the move.
  std::string device;
  int64_t now_ms = 0;
  // What each Profile's preferences say of themselves (ProfileStamp), by Profile id: an empty one for preferences that say nothing. A Profile that is not here is not asked about (a host that keeps none). See
  // UnsettledProfiles.
  std::map<std::string, ProfileStamp> stamps;
  // The number of the ids the nodes were read with (the host's ids.json: every write of it has a higher one). The record keeps it, so that the host can tell a file that is older than the record.
  uint64_t ids_number = 0;
};

// The same URL and title rules the publisher uses for a new pin.
std::optional<Json> PublishPinContent(const std::string& url, const std::string& title);

struct PublishSkip {
  std::string id;
  std::string reason;  // BAD_ID, DUPLICATE_ID, BAD_TYPE, BAD_TEXT, NO_NAME, BAD_URL, BAD_PARENT (no node that may hold this one: or the parent was itself skipped), CYCLE, TYPE_CHANGED,
                       // PURGED (the Hub has purged its id: nothing can be sent under it again, SPEC 6.4) or UNDER_PURGED (it is inside such a node: left as it is)
};

// What the Hub was last told. Kept between runs as text (Serialize / Parse). With no record (the first run) the plan creates everything, and what the Hub holds already is
// set to the browser's state instead of being made twice. That sets the browser's state over a phone's changes, so a record that is there and cannot be read is not treated
// as none (Readable): PublishNow sends nothing for it, and the host brings in nothing against it.
struct Published {
  struct Entry {
    std::string type, parent, pos;
    std::string meta, content;  // the canonical JSON of the group the Hub was given ("" when the type has none)
    uint64_t gone_at = 0;       // not 0: the browser dropped it, and the Hub has it in the Trash or under something that is; the generation it happened in
    // What the browser itself has of a group, when that is not what the Hub has: a phone's change the browser took (apply.h) can hold more than the browser keeps (a Space's theme, an
    // icon it has no picture for) or be kept in another form (an address the browser writes with a trailing slash, a name it cuts at 256 characters). Only the fields the browser
    // changes from this form are sent, over the Hub's: what it cannot hold stays as the phone has it. "" when the browser has the group as the Hub does.
    std::string seen_meta, seen_content;
    // Type "pin": the title is a name somebody gave the pin, and the browser had it as one. Only then does a page's own title take its place, when the browser has no name for the pin any more. (Not known in an
    // older record: the name stays.)
    bool named = false;
    // Groups the browser has just taken from the Hub (1 meta, 2 content): the next plan takes the browser's form of them, whatever it is, as `seen_*`, and sends nothing for them.
    int adopt = 0;
    // The Profile (its node id) the browser has the node in, or had it in: kept even when the places above stop saying (apply.h can leave an entry pointing into the Trash). "" only for
    // an entry of an earlier build whose places lead nowhere.
    std::string owner;
    // The browser dropped it because a marker said the person removed it (not because the Hub's own removal was taken): the marker's id, "-" for a removal an older note (removed_pins, removed_spaces)
    // names with no marker. Only what a marker once dropped is trashed again when a node comes back (PublishSnapshot::removals_noted); an older build's record has none, and the thing comes back (7.3).
    std::string mark;
    // The Hub was seen to have done what the marker `mark` asked: the errand is over, also when the thing is there again since (somebody restored it, and the entry is live). A marker that is found again (the host's
    // list of finished markers was lost, or old) does nothing then.
    bool mark_done = false;
    // Type "profile" only: the mark its preferences had when this record was made with them (ProfileStamp).
    std::string made_with;
    // A Profile the person deleted (type "profile" only; set by ForgetDeletedProfile alone): PurgeNow removes it from the Hub in time. Cleared when the browser has the Profile again.
    // A Profile the publisher only stopped seeing is never marked: it goes to the Trash like anything else, and stays there.
    bool deleted_profile = false;
    // The Hub was never told of this entry: a Profile the record learnt of from a deletion (ForgetDeletedProfile), which UnmarkDeletedProfile leaves as it is. The next send that lists the
    // Profile creates it, whatever else is true of the entry.
    bool unsent = false;
    // A Profile (type "profile" only) whose NAME is under the same rule as every other synced name (docs/design/mac-to-mac-sync.md section 5): a change of the browser's own name is sent,
    // and a change of the Hub's is taken (apply.h: ApplyOptions::profile_names). A Hub Mac's Profile needs no mark (it has always sent its own name). A joined Mac's Profile has it set only
    // by an apply round that first made the browser's name the Hub's (ApplyOptions::adopt_profile_names), never by linking: until then the Profile's text is the Hub's and none of it is
    // sent (LinkBaseline, MatchProfileText), so that a name an older build left different from the Hub's is not sent over it.
    bool name_synced = false;
    // A joined Mac's Profile (type "profile" only): the browser's own name for it when it was linked, so that the first apply round can tell a rename made here since the link (an import
    // into the Profile, the person) from a name this Mac only had before it joined. Such a rename stands and is sent (apply.h: ApplyOptions::adopt_profile_names); any other name is
    // replaced by the Hub's. Empty in a record an earlier build linked: its Profile takes the Hub's name.
    std::string linked_name;
    // PurgeNow's notes on such a Profile. Once it is seen in the Hub's Trash: since when it counts (ms), and the Hub's last journal number then (what every phone has to have read
    // past); when it last looked (time counts at most kMaxLookGapMs between two looks); since when every condition has held; and, once purged, the journal's number then (the journal
    // is compacted up to there before the Profile is done).
    int64_t trashed_ms = 0, trashed_seq = 0, observed_ms = 0, ready_ms = 0, purged_seq = 0;
  };
  std::map<std::string, Entry> entries;
  // This device's open tabs as the Hub was last told (SPEC 6.10), by Hub id. Apart from `entries` on purpose: a tab is never trashed, never owed an apply round, and is not part of a Profile's
  // pins. Empty (and not written) unless the browser shared its open tabs.
  struct Tab {
    std::string parent, pos, content;  // "today:<space>", this device's own position among its rows there, the canonical JSON of the content group
    std::string owner;                 // the Profile (its node id) the Space is in
  };
  std::map<std::string, Tab> tabs;
  // The label last written to the `devices` collection (canonical JSON), and whether this device may hold rows or a label on the Hub (a tab or the label was sent): what makes turning sharing
  // off send the one tab.forget.
  std::string label;
  bool shared = false;
  uint64_t ids_number = 0;  // the number of the ids it was written with (PublishSnapshot::ids_number)
  uint64_t generation = 0;  // counts the plans that dropped something: orders the entries that are gone, the oldest is forgotten first
  // The Profiles (their node ids) that PurgeNow moved a page into, out of a deleted Profile, and that no apply round has reached since: the browser has something to bring in
  // (PurgeResult::apply_owed says so on every look). RecordAfterApply takes a Profile off once a round has looked at it (ApplyPlan::reached), which a round that cannot read it (a
  // Profile with no window, or no window open at all) has not. "*": a Profile that could not be told (a damaged record); any round that reached one takes it off. A Profile goes
  // from it when it is purged (ForgetPurged), or when the Hub's own tree no longer has it: a missing entry in the record is no proof (a record replaced after damage has none), and a
  // Profile marked as deleted keeps its entry (a deletion can be called off) but is not reported while it is marked.
  std::set<std::string> owed;

  // The record in `text`, as far as it can be read: empty for text that is not one, and without an entry that is not whole.
  static Published Parse(const std::string& text);
  // Whether `text` is no record yet ("") or a whole one: false for text cut short, damaged or from another version. Never throws.
  static bool Readable(const std::string& text);
  std::string Serialize() const;
};

struct PublishPlan {
  std::vector<Json> commands;      // for DeviceCore / DesktopHub "command": apply in order, each at most kMaxPublishOps ops and all by one actor
  Published after;                 // the record once every op has been applied: keep Confirm(...) of it, not this, since the reducer refuses ops silently (STATE_FULL, CYCLE, a node a phone purged)
  std::vector<PublishSkip> skipped;
  size_t ops = 0;
  std::set<std::string> cleaned;   // dropped nodes (already in the record as gone) that this plan trashes again, because a node coming back would bring them back: each should end up hidden
  // What the Hub is to show of a group where that is not what the record keeps: it carries what the Hub has of the part the browser did not change (a phone's snooze with the browser's
  // new title, or a phone's title with the browser's new snooze; all of it, for an entry whose text the record had forgotten), which the record must not call the browser's own, so
  // that apply.h still brings it in. Confirm looks for these.
  std::map<std::string, std::string> sent_content, sent_meta;
  // Open tabs: the ids closed by this plan (tab.close), and the device whose tabs it forgets (turning sharing off); Confirm checks the Hub took them.
  std::set<std::string> closed;
  std::string forgot;
  // The device this plan was made for (PublishSnapshot::device): Confirm takes an open tab row as this device's only when the Hub's holder is exactly this.
  std::string device;
  // Open tabs that change kind with the same id (SPEC 6.10, Cmd+D): `pinned` are this device's open tabs that the browser has as pins now (moved to their place with no `hold`, which is what
  // makes a pin of one), `opened` are the pins that became this device's open tabs (moved to Today with `hold`). Confirm puts the record back as it was for one the Hub did not take.
  std::set<std::string> pinned, opened;
  // The Profiles with no window (PublishSnapshot::windowless) that have something which looks changed here and could not be sent: it waits for a window.
  std::set<std::string> waiting;
  // Something is left to an apply round, which has to come first: the Hub has it and the record has never heard of it.
  bool apply_owed = false;
  std::set<std::string> released;  // dropped by the browser and left where the Hub has them, under another live Profile: out of the record, for apply.h to bring in
  // Dropped with a node that comes back into a Profile the snapshot cannot read (same generation): left on the Hub where it is, and live in the record again, as that Profile's (id -> Profile).
  std::map<std::string, std::string> revived;
  // Per marker (PublishSnapshot::removals; the marker's id), what THIS PLAN MEANS TO DO, not what is so yet (a host that sends does not read these: it reads PublishResult, which is the Hub's confirmed state):
  // `carried_out`: the plan trashes its thing, or finds it gone; `kept`: the plan leaves it, as protected (another device's open tab, or live in a Profile other than the one it was deleted from).
  // `refused`: nothing was planned for it, and why: the marker stays. Reasons: BAD_MARKER (not ValidMarkerId), NO_PROFILE (the marker names no Profile the Hub has), NO_HUB_TREE (a container cannot be
  // deleted without the Hub's tree). Every marker is checked once, before anything else, by one function; a refused one takes part in nothing.
  std::set<std::string> carried_out, kept;
  // The markers of moved things whose copy the Hub does not have yet (PublishSnapshot::Removal::to), and of the folders and Space that hold one on the Hub: nothing is done about them, and they stay open.
  std::set<std::string> held_back;
  std::map<std::string, std::string> copies;  // the moved things this plan trashes whose copy this same plan makes (Hub ids): trashed in a command of their own, once the copies are seen to be there
  std::map<std::string, std::string> refused;  // marker id -> NO_HUB_TREE (a container cannot be deleted without the Hub's tree), BAD_MARKER (an id that cannot be carried) or NO_PROFILE (the Profile's Hub id is not certain)
};

constexpr int64_t kSnoozeLimitMs = 4102444800000;  // the year 2100: a snooze is before it (SPEC 6.1)
constexpr size_t kMaxPublishOps = 256;      // the protocol's limit for the ops of one command (a command is also at most 128 KiB: the plan cuts by size too)
constexpr size_t kMaxGoneKept = 4096;       // entries kept for what the browser dropped, so that the same id coming back is moved out of the Trash and not made again (Confirm applies it)

// Where the Hub has each node now (id -> parent; "trash" for one in the Trash), from the answer of DesktopHub "tree" (DeviceCore::ViewJson). Anything else gives an empty map.
std::map<std::string, std::string> HubParents(const Json& tree);

// A node as the Hub has it (DeviceCore::ViewJson): what it is, where it is, and its groups as canonical JSON ("" when it has none). `held_device` is the device that has
// the node open (SPEC 6.10, a tab directly under today:<space>; "" for every other node) and `held_at` the time that device last changed it, when the Hub says (milliseconds).
struct HubNode {
  std::string type, parent, pos, meta, content;
  std::string capture;  // the canonical JSON of the node's capture ("" when it has none)
  std::string held_device;
  std::optional<int64_t> held_at;
};
std::map<std::string, HubNode> HubNodes(const Json& tree);
// The saved pages the Hub shows on the rows that `device` could publish an open tab as (a tab it holds, or a pin of the same id that becomes one: not another device's row): id -> the length
// of the capture's canonical JSON. This is the one rule for the capture bytes of a row, used by OpenTabSavedRows (and so by the plan and PublishedOpenTabIds). Rows with no page are left out.
std::map<std::string, size_t> OpenTabCaptureSizes(const std::map<std::string, HubNode>& hub, const std::string& device);
// What is saved for each row `device` could publish an open tab as (the rule above, and the record's content for its own tabs): the one input of a row's size that the snapshot does not carry,
// used by the plan and by PublishedOpenTabIds (PublishSnapshot::open_tab_saved). Empty with no verified device.
std::map<std::string, OpenTabSaved> OpenTabSavedRows(const Published& before, const std::map<std::string, HubNode>& hub, const std::string& device);

// The open tabs of the other devices, for the sidebar's "On your other computers" (docs/device-open-tabs.md, docs/desktop-open-tabs-handoff.md section 4): per Space, per device, the tabs a
// device other than `self_device` holds open there (SPEC 6.10). Pure, read from the Hub's tree (the answer of "tree"); the host applies the rules about members and silent devices.
struct OtherTab {
  std::string id, url, title;
};
struct OtherDevice {
  std::string device;
  // The label the device wrote for itself (the `devices` collection): "" when it has none or it is not usable.
  std::string name, platform;
  // The newest `held.at` of ANY tab this device holds, in every Space (milliseconds; 0 when the Hub shows none): how long the device has been silent.
  int64_t newest_at = 0;
  std::vector<OtherTab> tabs;  // in the device's own `pos` order (then by id)
};
struct OtherSpaceTabs {
  std::string space;    // the Hub's id of the Space
  std::string profile;  // the Hub's id of the Profile the Space is in
  std::vector<OtherDevice> devices;  // by device id; only devices with at least one tab here
};
// Only a Space that is in a Profile (not in the Trash) is listed, and only a tab that is directly under `today:<that Space>`, held by a device other than `self_device`, with an address.
// This device's own held rows are never in the result. Anything that is not a tree gives none.
std::vector<OtherSpaceTabs> OtherDevicesTabs(const Json& tree, const std::string& self_device);

// The record to keep once the commands have been applied and the Hub's tree read again (`hub` is HubNodes of it): `plan.after`, except that what the Hub does not show as the plan
// meant is left as `before` had it, so that the next plan tries again, and the oldest entries over kMaxGoneKept are forgotten. Each entry the plan changed is compared with the Hub, group
// by group, only for what the plan wrote (a retitle is checked against the text, not against a place a phone has since changed): a live entry's place must be where it was put,
// its text what it was given (a create, a move, a reorder or a text change the reducer refused: the state is full, a cycle, a node a phone purged), and a dropped one must be in the Trash
// or under something that is (so a pin hidden by a folder's trash is rolled back with the folder if that trash did not happen), and so must what the plan cleaned up for a node coming
// back. An empty `hub` means the tree could not be read: `before` is returned, and every op is safe to apply again.
// `hub_label` (HubDeviceLabel of the tree just read; null when the host does not read it): what the Hub shows under `devices/<this device>`. A label this plan wrote is delivered only when the
// Hub shows it, and one it deleted only when the Hub no longer has it; else the record keeps what it had and the next plan tries again. Open tab rows are this device's only when the Hub's
// holder is exactly `plan.device` (never when the plan has no verified device).
Published Confirm(const PublishPlan& plan, const Published& before, const std::map<std::string, HubNode>& hub, const std::string* hub_label = nullptr);
// What the Hub's tree has under `devices/<device>` as canonical JSON (the label), or "" when it has none.
std::string HubDeviceLabel(const Json& tree, const std::string& device);

// The commands for `now` against `before`. `pos_suffix` is 4-8 characters of 0-9a-z (SPEC 5) that tells this device's positions from another's: ProtocolError "BAD_ARGS" when it is
// not. Deterministic: the same inputs give the same plan.
// A pin's content is replaced whole on the Hub, and it holds two things the person changes apart: the page (address, title, icon) and the snooze. `hub` (HubNodes of the Hub's tree,
// when the host has it) is what lets a rewrite carry whichever of the two the browser did not change as the Hub has it now (SPEC 6.1: a rename on the computer keeps the snooze a
// phone set, brought in or not); without it the record is all there is to go by. A group whose recorded text was forgotten (ForgetDeletedProfile, and the browser has the node
// again) is not written over the Hub's: apply.h brings the Hub's in. `purged`: the ids the Hub keeps as tombstones; nodes under them are left exactly as the record has them.
// `hub_parents` (HubParents of the Hub's tree, when the host has it) tells what a phone has moved: a dropped node is left out of the commands when its parent in the Hub is itself in the
// Trash or going there (trashing the parent hides it: one op for a whole subtree), and one the Hub no longer has (purged) is forgotten. Without it every dropped node is trashed on its own,
// which is always right and takes more ops. An empty map is a tree that could not be read, not one with nothing in it, and is used as no map.
// `hub_label` (HubDeviceLabel of the same tree; null when not read): what the Hub has under `devices/<this device>`. With sharing off, what this device left on the Hub is forgotten when the
// Hub still shows a row of this device's or its label, whatever the record says (a send that reached the Hub before the record was saved leaves the record empty); and the label is written
// whenever the Hub's differs from the one meant, not only when the record's does.
PublishPlan PlanPublish(const PublishSnapshot& now, const Published& before, const std::string& pos_suffix, const std::map<std::string, std::string>* hub_parents = nullptr,
                        const std::map<std::string, HubNode>* hub = nullptr, const std::set<std::string>* purged = nullptr, const std::string* hub_label = nullptr);

// The browser's form of the groups it has just taken from the Hub (Published::Entry::adopt), read from what it has now and kept as `seen_*`, sending nothing. `now` must be
// read right after the changes were made, before the person can change the same things (apply.h: RecordTextAfterApply does it): anything read here is taken for the
// browser's form and not sent. Nodes the browser does not have now keep their flag, and the publisher reads them at its first look that has them. Never throws.
Published AdoptBrowserForms(const PublishSnapshot& now, const Published& record);

// ---- The whole cycle, for a host that cannot unwind (the browser's own code is built without exceptions) ----

// DesktopHub::CallText, or anything with its shape: an action and its arguments as JSON text, the answer as JSON text.
using HubCall = std::function<std::string(const std::string& action, const std::string& args_json)>;

struct PublishResult {
  std::string error;     // "" when every command went through; else RECORD_UNREADABLE (`record_text` is not a record that can be read: nothing was done), HUB_UNREADABLE_TREE (the Hub's
                         // tree could not be read and the record is not empty: nothing is sent, since it would go over what a phone has done; the next call tries again),
                         // COMMAND_REFUSED:<code> (the Hub refused a command: the rest is not sent), SYNC_FAILED:<code> (the Hub took the commands but could not deliver them, or not all
                         // of them: code INCOMPLETE; they are kept, and the next call delivers them), or INTERNAL. `record` is still the record to keep for what did go through.
  std::set<std::string> waiting;  // as PublishPlan::waiting
  std::string record;    // Published::Serialize of what to keep (Confirm of the plan against the tree read after the commands)
  size_t ops = 0;        // ops in the commands the Hub took
  size_t skipped = 0;    // nodes of the snapshot that cannot be published
  bool changed = false;  // `record` is not the `record_text` that was given
  // Nodes of the snapshot whose ids the Hub has purged: an id once purged can never be used again (SPEC 6.4), so nothing is sent under it, nor of anything inside. The Profiles among
  // them are listed apart (a deleted Profile's folder brought back). The host gives each a new id; for a Profile, a new id of its own and new ids to anything in it that does not take
  // its id from the Profile's.
  std::vector<std::string> purged_profiles, purged_ids;
  // The Hub now holds something the browser has not taken (what was sent carries a phone's change, or a page stayed with the Profile a phone moved it to): the host runs an apply round
  // (apply.h) without waiting for the next event from the Hub.
  bool apply_owed = false;
  // What the markers CAME TO, as the Hub's CONFIRMED state shows it after the commands (not what the plan meant: PublishPlan): the one list a host acts on. `carried_out`: its thing is directly in the
  // Trash with a mark, or purged, or closed as a tab, or this device's own open tab, or in the browser as a page again, or it was never told to the Hub and nothing of it waits: drop the marker.
  // `kept`: it is another device's open tab, or live in a Profile other than the one the marker names (somebody moved it there), or the plan left it as protected: drop the marker too, the thing stays.
  // `refused` (plan.refused): the marker stays, and why. A marker in none of the three is still open: ask again at the next send. Added up over the Profiles by PublishNowIsolated.
  std::set<std::string> carried_out, kept;
  std::map<std::string, std::string> refused;
  // The markers that wait for the copy of what was moved (PublishPlan::held_back): the Profile that the copy is in is in `waiting`. Nothing is to be sent for them until what this browser has changes, so a host does
  // not ask again on their account.
  std::set<std::string> held_back;
};

// Reads the Hub's tree, plans, applies the commands in order through `call` ("command"), reads the tree again and confirms: what a host does each time the browser's state may have
// changed. `record_text` is what the last call returned in `record` (empty on the first, and only then: a host that has a record and cannot read it does not call this).
// `pos_suffix` empty: made from this device's id ("status"). Never throws.
// `actor`, when given, is the actor of every command the send makes in place of the usual `user` / `import` named `browser` (a joined Mac's merge is `sync` named `mac-link`: the
// journal then shows the commands came from linking and not from the person's gestures). Its type is one of the protocol's actor types.
struct PublishActor {
  std::string type, name;
};
// `now_ms`: the time (milliseconds since the Unix epoch) the commands are stamped with when they carry open tabs (`at`, which the reducer shows as when this device last changed a tab).
PublishResult PublishNow(const PublishSnapshot& snapshot, const std::string& record_text, const std::string& pos_suffix, const HubCall& call, const PublishActor* actor = nullptr,
                         int64_t now_ms = 0);

// The part of `snapshot` that is in `profiles` (their nodes, and the ones of `covered` among them; `covered` is `profiles` when the snapshot named none). The Hub's other Profiles are not in it,
// so a send made from it plans nothing for them.
PublishSnapshot SnapshotOfProfiles(const PublishSnapshot& snapshot, const std::set<std::string>& profiles);
// PublishNow for a host that speaks for several Profiles at once and must not let one of them stop the rest (a joined Mac). When the Hub (or the replica's guard) refuses a command of
// the whole send, each Profile of `snapshot` is sent alone, in turn, from the record the one before left; a Profile whose own send is refused is named in `refused` and left as it was, and
// the rest go through, so `error` is then empty. Any other failure (the Hub not answering, the record) is returned as PublishNow returns it. With one Profile (or no refusal) this is
// PublishNow. `refused` may be null.
PublishResult PublishNowIsolated(const PublishSnapshot& snapshot, const std::string& record_text, const std::string& pos_suffix, const HubCall& call, const PublishActor* actor,
                                 std::vector<std::string>* refused, int64_t now_ms = 0);

// ---- Orphans (docs/plans/removals-own-mark.md, points 2 and 4) ----
// Each thing the person deletes is trashed on its own, with its own mark, contents first and the container last. An ORPHAN is what is still under a Space, folder or split that is in the Trash with a mark,
// in the confirmed state: nobody deleted it, or its own deletion has not arrived (a page another computer made in it, a move that was queued). Held tabs and Today or Archive rows are none; under something
// trashed without a mark, things are deleted with it, as before. Any computer that follows this rule moves an orphan it has seen as one for a minute (kOrphanWaitMs: an older version that is just applying the
// deletion must not take the move for its own page, and the deletion's other parts can arrive), in the Profile it publishes (the one the container was in when it went to the Trash: the mark's, ProfileTag, unless the core saw otherwise: RemovalEvidence::trashed_in; nothing else decides), to the place of LivePlaceAbove,
// else the Profile's Home: a live one nothing is in is taken as it is; otherwise a new Space named "Home" under an id from the Profile and the first number free in the tree and the purged ids. A pin or a split moves as a whole by node.move; a folder moves whole when it stays in its Space, and when it would have to change its Space its pages and
// splits move to the place, side by side, and the folders that are empty by then in the confirmed state are trashed with a mark.
constexpr int64_t kOrphanWaitMs = 60 * 1000;
constexpr size_t kRescueCommandBytes = 100 * 1024;
// What the caller keeps in memory between calls (not on disk): when each orphan was first seen as one, and what was asked against which tree (the same ask against an unchanged tree waits twice as long each time).
struct RescueState {
  struct Asked {
    std::string tree;
    int64_t at = 0;
    int times = 0;
  };
  std::map<std::string, int64_t> first_seen;
  std::map<std::string, Asked> asked;
};
struct RescueResult {
  std::vector<Json> commands;  // for DesktopHub "command" (and the replica's), in order, each within the publisher's limits
  size_t waiting = 0;          // the orphans seen now: the host asks again soon while there are some
};
// The commands that move the orphans of the Profiles `profiles` (Hub ids: the ones this computer publishes). `confirmed` is HubNodes of the answer of "confirmedTree", `optimistic` of "tree" (what this computer has
// queued is not queued twice). All arguments are required: a host that leaves one out does not compile. A tree that could not be read (empty `confirmed`) asks for nothing.
// `evidence` is RemovalEvidenceOfAnswer of the answer of "tree": the ids the Hub has purged, which may not be made again, and the Profile a container was in when it went to the Trash.
RescueResult RescueOrphans(const std::map<std::string, HubNode>& confirmed, const std::map<std::string, HubNode>& optimistic, const Published& record, const std::set<std::string>& profiles, int64_t now_ms,
                           RescueState* state, const RemovalEvidence& evidence, const std::string& pos_suffix);
// The vault's Profile when it has exactly one (one in the Trash counts too); "" otherwise. The one case in which a thing's Profile is certain with nothing else to say it: a guess could show a page
// of one Profile in another.
std::string OnlyProfileOf(const std::map<std::string, HubNode>& tree);
// Where the things of a Profile with no Space that can take them go: its Home. A live one that nothing is in is used as it is (`*create` false); otherwise a new Space named "Home" is to be made (`*create`
// true) under an id from the Profile and the first number free in `tree` and among the `purged` ids, the same for every computer that reads the same tree.
std::string RescueHome(const std::map<std::string, HubNode>& tree, const std::set<std::string>& purged, const std::string& profile, bool* create);
// The places of one tree, looked up many times: the index is built once. Above and Home are LivePlaceAbove and RescueHome (below) on it; a plan that looks up many places makes one PlaceFinder.
class PlaceFinder {
 public:
  PlaceFinder(const std::map<std::string, HubNode>& tree, const std::set<std::string>& purged);  // (both must outlive the finder)
  ~PlaceFinder();
  std::string Above(const Published& record, const std::string& container, const std::string& profile) const;
  std::string Home(const std::string& profile, bool* create) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
// The closest live folder or Space above `container` as `record` knows it, else the first eligible live Space of `profile` (IsHubSpaceOf: never a made-up or untouched Home); "" when there is none.
std::string LivePlaceAbove(const std::map<std::string, HubNode>& tree, const Published& record, const std::string& container, const std::string& profile);

// ---- Open tabs (SPEC 6.10) ----
// The command that removes every open tab of `device` from the Hub's lists and deletes its label (`tab.forget` and `collection.delete devices/<device>`): what a computer sends when the
// person turns sharing off, and what the one that revokes a device sends for it. `at` (ms) is left out when 0. Null (an empty Json) when `device` is not a device id.
Json ForgetDeviceCommand(const std::string& device, int64_t at_ms);
// The label (canonical JSON) a computer writes for itself under `devices/<device id>`, from what the snapshot says: the name cut to 64 bytes at a character ("Computer" when blank) and the
// platform when it is lower-case letters and digits (at most 32).
std::string DeviceLabelJson(const std::string& name, const std::string& platform);
// The limits of one device's open tabs (SPEC 6.10): per Space, in all and node bytes.
constexpr size_t kOpenTabsPerSpace = 200, kOpenTabsPerDevice = 500, kOpenTabBytesPerDevice = 262144;
// The ids of the open tabs of `now` that a send publishes, from the snapshot alone: those that can be shared at all (an address on the web, one of each id, in a Space of the snapshot) and that
// stay within those limits, the most recently used first. A host compares this list from look to look: a tab brought to the front that was left out is a change of what is sent, though no
// node of the snapshot changed. Empty when `open_tabs` is off.
std::vector<std::string> PublishedOpenTabIds(const PublishSnapshot& now);
// Whether the Hub that this computer hosts is to take a snapshot and compact its journal now (design section 5: after 500 new entries, or daily when anything changed, so that a week of tab churn
// does not pile up). `head` is the journal's head now, `head_then` where it was when the snapshot was last asked for, and `seconds_since` the time since.
constexpr int64_t kCompactAfterEntries = 500, kCompactAfterSeconds = 24 * 60 * 60;
// The host's schedule for the desktop Hub's sweep of the files no node names ("sweepFiles", desktop.h; the grace is hub.h kUnusedFileGraceMs): once soon after the Hub starts (not at once: the
// browser is still starting, and a phone that was waiting to reach the Hub has had its chance to say what it names), then about every six hours while the Hub serves.
constexpr int64_t kFileSweepFirstSeconds = 10 * 60, kFileSweepEverySeconds = 6 * 60 * 60;
inline bool CompactionDue(int64_t head, int64_t head_then, int64_t seconds_since) {
  if (head <= head_then) return false;  // nothing changed
  return head - head_then >= kCompactAfterEntries || seconds_since >= kCompactAfterSeconds;
}

// ---- What is known of a Profile (docs/plans/all-profiles-sync.md, section 10) ----
// Three things that belong together: the record, the ids, and the Profile's own lists in its preferences. When one of them is lost, or is from another time than the others, this computer does not know what was
// changed here and what elsewhere, and says nothing for the Profile (PublishNow leaves it out, with its deletions). A window settles it (PlanApply): the Profile is joined to the Hub again as a person's Add
// does it. Where the two differ the Hub's stands, what was removed elsewhere goes here too, and only what the Hub has never heard of is new. An ordinary change waits for nothing.
// The Profiles the snapshot has (read, or only listed) that are not settled, of those the Hub has live: the record has nothing of the Profile, or it was made with a mark the Profile's preferences do not remember, so that
// one of the two is from before the other (ProfileStamp). A Profile the record knows as deleted is not one: a deletion that was called off comes back at once. Empty for a host that does not note removals.
std::set<std::string> UnsettledProfiles(const PublishSnapshot& now, const Published& record, const std::map<std::string, HubNode>& hub);
// The record an apply round is planned with. In every Profile of `profiles` a thing that the Hub has live and the record has never heard of (a crash between a send and its record) is taken as the Hub has it. Those of
// `settling` are settled: what the record had of each is let go of, and it is linked again from the browser and the Hub as they are (LinkBaseline, with the evidence). A deletion of theirs that was noted here and is
// not on the Hub cannot be shown to be newer than what the Hub has: it does nothing (Published::Entry::mark_done), and the thing comes here again. PlanApply makes this.
Published SettledRecord(const PublishSnapshot& now, const Published& record, const std::map<std::string, HubNode>& hub, const std::set<std::string>& profiles, const std::set<std::string>& settling,
                        const RemovalEvidence* evidence);
// `record` is made with the preferences of `profiles` as `now` has them, and with its ids: it takes their marks and the number.
void NoteStamps(const PublishSnapshot& now, const std::set<std::string>& profiles, Published* record);
// Takes out the markers whose errand the record says is over (Published::Entry::mark_done): they do nothing any more, whatever the host's own list of finished markers says. They go to `ended`.
void EndDoneMarkers(PublishSnapshot* now, const Published& record, std::set<std::string>* ended);
// The Profiles a snapshot speaks for: those it names, or (it names none) every one it lists.
std::set<std::string> SpokenFor(const PublishSnapshot& snapshot);
// Takes every deletion of `profiles` out of `snapshot`: what the person deleted from them is not told. This is the one place that lists what a snapshot holds of a Profile's deletions (the markers, the
// pin and Space notes, the emptied and tab-less Profiles, their open tabs): whoever adds another such field adds it here, and mac_sync_smoke's LeaveOut check sets each one.
// A marker is honoured by the planner for a Profile that is not covered too, so leaving the Profile out of `covered` alone would still send its markers.
void DropDeletionsOf(PublishSnapshot* snapshot, const std::set<std::string>& profiles);
// Leaves `profiles` out of what is sent, whole: no node of theirs is in the snapshot any more (not a name, not a pin), nothing of theirs is taken for removed, and none of their deletions is told. False when
// nothing is left to speak for: nothing may be sent then (no name in `covered` would speak for every Profile).
bool LeaveOut(PublishSnapshot* snapshot, const std::set<std::string>& profiles);

// ---- Linking a Profile to the Hub's (a joined Mac, docs/design/mac-to-mac-sync.md 3.3) ----
// A Mac that links a Profile it already has to the Hub's own has nodes the Hub has not, and the Hub has nodes it has not, and some it has under the same id. The record is the whole
// difference engine, so linking is a record: LinkBaseline seeds it so that the next apply round and the next send between them make a union and remove nothing.
//   - A node only this Mac has: no entry, so the publisher creates it on the Hub.
//   - A node only the Hub has: no entry, so apply makes it here.
//   - A node both have under one id (live on the Hub, of the same type): an entry holding THIS Mac's own form of it (its place among its siblings, its name, its address), so apply sees "the
//     Hub differs and the browser has not changed it" and takes the Hub's, and the publisher has nothing to send for it. The Profile's own entry carries the Hub's text for it, and is not `name_synced`: this Mac's own name for the Profile is not the
//     Hub's yet, and is never sent over it. The first apply round that covers the Profile makes the Hub's name this Mac's (apply.h: ApplyOptions::adopt_profile_names) and only then is a
//     change of the name this Mac's to send.
//   - A node this Mac has and the Hub shows as removed (in the Trash, purged, or unpinned by another computer: `evidence`, RemovalEvidence::Removed): the same id means that this Mac once had it from this library or gave it to it, and somebody removed it
//     since. An entry too, so apply takes it out here (its pages go to the Archive) and nothing brings it back. Without evidence it is not seeded, and the publisher moves it out of the Trash.
// Entries the record already has are left as they are, so calling it again changes nothing. Pure.
struct LinkResult {
  std::string error;   // "" or RECORD_UNREADABLE (`record_text` cannot be read: nothing was done)
  std::string record;  // the record to keep: `record_text` byte for byte when nothing changed
  bool changed = false;
  size_t seeded = 0;   // entries made
};
// `own_name`: what the browser called the Profile before MatchProfileText gave the snapshot the Hub's text; kept in the Profile's entry (Published::Entry::linked_name). Without it the
// entry has none, and the first apply round takes the Hub's name whatever the browser's is.
LinkResult LinkBaseline(const std::string& record_text, const std::string& profile, const PublishSnapshot& snapshot, const std::map<std::string, HubNode>& hub,
                        const std::string* own_name = nullptr, const RemovalEvidence* evidence = nullptr);
// A Profile that this computer has just made in the library (DesktopReplica::HostedAddProfile) and linked for the first time: the Hub has nothing of it but its name, so all that is in it is new. Its own entry is
// made, with the mark its lists had then, and it is sent for like any Profile that is known, also when it has no window. Nothing is seeded (and `record` is the text given) when the Hub does not show it.
LinkResult NoteNewProfile(const std::string& record_text, const std::string& profile, const std::string& mark, const std::map<std::string, HubNode>& hub);
// What a joined Mac keeps of a Profile's text. Sets the emoji and theme of each node of `snapshot` that is a Profile of `linked` to what the Hub has for it (the joined Mac never writes
// them). The name too, unless `record` says the Profile's name is this Mac's own to send (its entry is `name_synced`): that node keeps the browser's name. (With no `record` every Profile
// takes the Hub's name: what linking does.) For a `name_synced` Profile the emoji and theme are the record's, not the Hub's current, so that no later send carries them.
void MatchProfileText(PublishSnapshot* snapshot, const std::map<std::string, HubNode>& hub, const std::set<std::string>& linked, const Published* record = nullptr);
struct ReleaseResult {
  std::string error;   // "" or RECORD_UNREADABLE
  std::string record;  // the record to keep: the text given, byte for byte, when nothing changed
  bool changed = false;
};
// The record without anything of `profile` (its entry, and every entry in it, dropped ones too), and without it among the Profiles owed an apply round. Nothing is trashed, now or by
// a later send: the Hub keeps whatever it has, and a new link starts from the Hub as it is then. Used when a Profile is unlinked, or deleted on a joined Mac: that Mac's copy goes and
// the Hub's does not. `error` RECORD_UNREADABLE; `changed` false (the text, byte for byte) when the record had nothing of it.
ReleaseResult ReleaseProfile(const std::string& record_text, const std::string& profile);

// ---- This computer's open tabs when a Profile is let go of, or sharing ends without a Profile to speak for (SPEC 6.10) ----
// A computer that unlinks or deletes a linked Profile (ReleaseProfile) leaves its open tabs on the Hub unless it closes them first: every other computer would go on listing them, and a purge of
// the Profile on the Hub would wait for ever for a device that will never write them. `CloseProfileTabs` closes (tab.close, in commands of at most 200 ops, then a sync) every row of this device
// that sits in a Space of `profile` on the Hub, and then reads the tree again: it is done only when none is left (else error CLOSE_REFUSED, and the caller must not let the Profile go yet). The
// record drops those rows. `call` is the Hub (a joined computer's replica); NO_DEVICE when it does not name this device, HUB_UNREADABLE_TREE when the tree cannot be read.
struct TabsResult {
  std::string error;   // "" or RECORD_UNREADABLE, NO_DEVICE, HUB_UNREADABLE_TREE, COMMAND_REFUSED:<code>, SYNC_FAILED:<code>, CLOSE_REFUSED, FORGET_REFUSED
  std::string record;  // the record to keep: the text given, byte for byte, when nothing changed
  bool changed = false;
  size_t closed = 0;   // rows closed (CloseProfileTabs); rows and label found on the Hub (ForgetThisDevice)
};
TabsResult CloseProfileTabs(const std::string& record_text, const std::string& profile, const HubCall& call, int64_t now_ms = 0);
// What a computer sends when sharing is turned off (or its account signs out) and it has no Profile to send a snapshot for: tab.forget of itself and the label's deletion, only when the Hub shows
// a row or the label of this device's (a Hub with nothing of it gets nothing, and neither does a record). Done when the Hub shows none of it (else FORGET_REFUSED and the record is untouched);
// the record then forgets its open tab rows, its label and that it shared.
TabsResult ForgetThisDevice(const std::string& record_text, const HubCall& call, int64_t now_ms = 0);

// ---- Mass removal (docs/design/mac-to-mac-sync.md, section 7 "Mass removal") ----
// A send that would trash a large part of a Profile in one go is almost never the person: it is a browser that lost its pages (a crash between the record and the Profile's own files, a
// restore from an old backup, a bug), and sending it would delete the pages on every device. It is held for the person to confirm instead. The rule is the same for what a Hub brings in
// (apply.h): MORE than kMassRemovalNodes nodes AND MORE than a quarter of what the Profile holds.
constexpr size_t kMassRemovalNodes = 25;
inline bool IsMassRemoval(size_t removed, size_t of_total) { return removed > kMassRemovalNodes && removed * 4 > of_total; }

// What the person has agreed to have removed: per Profile node id, the node ids their question was about.
using ApprovedRemovals = std::map<std::string, std::set<std::string>>;
// Whether that covers `removing`, what would now be removed from `profile`. One id more than the person saw and it does not: they are asked again. Fewer is covered (a removal made in batches, or
// one that partly went through).
template <typename Ids>
bool RemovalApproved(const ApprovedRemovals& approved, const std::string& profile, const Ids& removing) {
  const auto it = approved.find(profile);
  if (it == approved.end()) return false;
  for (const std::string& id : removing) {
    if (!it->second.count(id)) return false;
  }
  return true;
}

struct DroppedCount {
  std::string profile;     // the Profile's node id
  size_t dropped = 0;      // nodes the record says the Hub was told of, live, that the browser (a Profile it speaks for) no longer has: a send would trash them
  std::set<std::string> ids;  // those nodes
  size_t total = 0;        // what the record holds live in that Profile
  bool mass() const { return IsMassRemoval(dropped, total); }
};
// What the next send would trash, Profile by Profile (only Profiles `now` speaks for, and only those with something dropped). With `hub` (HubNodes of the Hub's tree), what the Hub already has in
// the Trash or no longer has at all is not counted: the browser took that removal FROM the Hub (apply.h), and nothing is sent for it. Pure.
std::vector<DroppedCount> CountDropped(const PublishSnapshot& now, const Published& record, const std::map<std::string, HubNode>* hub = nullptr);
// The record without the entries of `profiles` that the browser no longer has (they are no longer "dropped": nothing is trashed, the Hub keeps them, and the next apply round brings them back
// into the browser). "Keep them", for a send that was held. The text given, byte for byte, when nothing changed. Never throws.
struct ForgetDroppedResult {
  std::string error;   // "" or RECORD_UNREADABLE
  std::string record;
  bool changed = false;
  size_t forgotten = 0;
};
ForgetDroppedResult ForgetDropped(const std::string& record_text, const PublishSnapshot& now, const std::set<std::string>& profiles);

// The live Profiles of the Hub's tree, in the Hub's order, with the names they carry ("" for one with none readable). A joined Mac offers each one it has no local Profile linked to
// (docs/design/mac-to-mac-sync.md, 3.2). An empty tree (one that could not be read) has none. Never throws.
struct HubProfileInfo {
  std::string id, name;
};
std::vector<HubProfileInfo> LiveHubProfiles(const std::map<std::string, HubNode>& hub);

// The Profiles of `linked` (Hub Profile ids) that are no longer live on the Hub: not there at all (purged), or in the Trash, or not a Profile. An empty `hub` is a tree that could not be read: none.
// `evidence` (RemovalEvidenceOfAnswer; null: a host that does not read it): a Profile that is not in the tree at all counts as gone only when it was purged (7.7), and one in the Trash only when the
// confirmed state has it there. A Profile that is merely absent (a restored vault, a create the Hub refused) is not gone.
std::set<std::string> ProfilesGoneFromHub(const std::set<std::string>& linked, const std::map<std::string, HubNode>& hub, const RemovalEvidence* evidence = nullptr);

// ---- Deleting a Profile (docs/plans/profile-settings-parity.md, decision A2) ----
// The publisher puts a deleted Profile in the Hub's Trash like anything else the browser dropped (the snapshot speaks for it and no longer has it). Two things more are the person's
// due: the record keeps none of its text, at once, and the Hub purges it later. A purge (SPEC 6.4, node.purge) removes the content and keeps every removed id as a tombstone, which
// nothing ever drops, so that every paired device removes it too, whenever it next reads the journal or a snapshot. (The record loses the text of any Profile the publisher drops;
// only one the person deleted is purged.)

constexpr int64_t kPurgeAfterMs = 30LL * 24 * 60 * 60 * 1000;  // how long a deleted Profile stays in the Trash at least
constexpr int64_t kPurgeSettleMs = 10LL * 60 * 1000;           // every condition holds this long before the purge: a phone that has just read the journal sends what it has queued first
constexpr int64_t kMaxLookGapMs = 7LL * 24 * 60 * 60 * 1000;    // the most that counts between two looks of PurgeNow, so that a clock far off (or put right) does not use up the wait

struct ForgetResult {
  std::string error;   // "", BAD_ARGS (`profile` is not a Profile's id) or INTERNAL
  std::string record;  // the record to keep: the text given, byte for byte, when nothing changed
  bool changed = false;
  // The record could not be read, so what it held of the Profile could not be told apart: it is replaced (the host overwrites the file) by one that holds nothing but deleted
  // Profiles' ids, this one's and those of before that the text still tells (with PurgeNow's notes on them where their entries can be read), so that they are still moved to the
  // Trash and purged. With the record gone the next publish sets the browser's state over the Hub's, which may undo changes a phone made recently: the host tells the person.
  bool replaced = false;
  // With `replaced`: the list of deleted Profiles at the front of the text could not be read whole, so one deleted before may have lost its mark. The host calls this again for
  // each Profile it has deleted that PurgeNow has not reported as purged. (A record lost whole, or emptied, tells nothing at all: so the host does that at every start too.)
  bool marks_lost = false;
};
// The record without any name, title or address of the deleted Profile `profile` (its node id) and what was under it, the pins closed there earlier included: ids, places and when
// each was dropped stay, and the Profile is marked as deleted, which is what lets PurgeNow purge it: whether or not the record knew of it (the Hub may), and with no record at all. A
// pin closed there earlier is that Profile's even if its folder has moved to another since. Calling it again changes nothing. An entry whose Profile cannot be told (an earlier
// build's) is taken for this one's unless the browser still has it. `remaining`: what the browser has now; what it has outside that Profile keeps its text. The host calls it when
// the person has deleted the Profile and the deletion is certain (no page can cancel it any more), with sync on or off; it never lets a record read before it be written after it,
// and no snapshot it takes afterwards lists the Profile (one that does says the deletion did not happen, and the next publish takes the mark off). Never throws.
ForgetResult ForgetDeletedProfile(const std::string& record_text, const std::string& profile, const PublishSnapshot& remaining);

// A deletion called off: `profile` (its node id) is still there. Takes the mark and PurgeNow's notes off its entry, needing no snapshot that can read it (one with no window cannot be
// covered). What the browser dropped stays dropped, so that the next send that lists the Profile (a Profile with no window is listed, not covered) takes it out of the Hub's Trash, and
// with it everything that was dropped in the same send (not a pin closed on its own before): PlanPublish brings those back, as it does for any node that returns into a Profile it cannot
// read (PublishPlan::revived). A Profile the Hub never had (deleted before any send reached it) stays one the next send creates (Entry::unsent). The host calls it for every Profile it
// takes off its list of deleted Profiles because it still exists. Nothing is changed for a Profile that is not marked (changed false). Error PURGED: the Hub has purged it already and its
// ids can never be used again (give it new ones). A record that cannot be read is replaced as ForgetDeletedProfile does, without the mark of this Profile (`replaced`, `marks_lost`).
// Never throws.
ForgetResult UnmarkDeletedProfile(const std::string& record_text, const std::string& profile);

struct PurgeWait {
  std::string profile;
  // NOT_TRASHED (not in the Hub's Trash: not published yet, or a phone took it out), TOO_SOON (before `due_ms`), DEVICE (`devices` have not read past the trash, or have not been in
  // touch since `due_ms`), SETTLING (all is ready: it goes kPurgeSettleMs after that), IN_USE (`nodes`: what the browser still shows of a kept Profile that the Hub has inside it,
  // which apply.h moves back; or what could not be moved out of it; or, with `devices` naming the holder, the open tabs (SPEC 6.10) that a device that is an active member still has under
  // a Space of the Profile: the purge waits until that device moves or closes them, and never writes them) or CHANGED (the journal moved on while this looked, or between the look at who
  // the devices are and the look at the tree: the next call looks again). Once the content is gone from the tree: COMPACTING (the journal still holds it: `devices` have not read past the
  // purge), FILES (a saved page's file could not be deleted yet) or UNATTRIBUTED (`nodes` are in the Trash and nothing says which Profile they were thrown away in, so they may be this
  // one's: they are kept, and the Profile is not reported as purged).
  std::string reason;
  int64_t due_ms = 0;  // from when it may be purged (0 while NOT_TRASHED, and once purged)
  std::vector<std::string> devices, nodes;
};
struct PurgeResult {
  std::string error;   // "", RECORD_UNREADABLE, HUB_UNREADABLE, SYNC_FAILED:<code>, HISTORY_FAILED:<code>, PURGE_FAILED:<code>, COMPACT_FAILED:<code> or INTERNAL: what failed is tried
                       // again by the next call
  std::string record;  // the record to keep: the text given, byte for byte, when nothing changed
  bool changed = false;
  std::vector<std::string> purged;  // Profiles of which nothing is left on the Hub (its tree, its journal, its snapshot): their entries are out of the record
  std::vector<PurgeWait> waiting;
  // Pages of a kept Profile were moved out of a deleted one (now, or by an earlier look whose answer was lost or that failed): the host runs an apply round (no event from the Hub asks
  // for one). It stays true, on every look, until an apply round has reached the Profile the page went to (Published::owed).
  bool apply_owed = false;
};
// Purges from the Hub each Profile the person deleted (marked, and in the Trash) whose time has come: kPurgeAfterMs after it was first seen in the Trash, once every paired phone (an
// active member other than this device; the Recovery Kit is none) has acknowledged the journal past that point (SPEC 7.4, "ack") and has been in touch since the time was up, and
// that has held for kPurgeSettleMs. A device that is never heard from again holds it until it is removed.
//   What goes: every node in the Trash that belongs to the Profile, whoever threw it away, by (in this order) the Hub's own journal (the Profile it was last live in), the record,
// the Profile it sits inside, and last the ids this desktop makes from a Profile's. Nothing that may be a kept Profile's goes: not what the record says the browser had in one,
// whatever the journal says, nor what sits inside something of one in the Trash. What is a kept Profile's and sits inside the deleted one is first moved out, back to where it was
// (or, closed on the browser, to the Trash on its own). A Profile that is gone (purged before) is no answer to whose a node is. What nothing attributes stays (UNATTRIBUTED). Then
// the files of saved pages nothing else names (SPEC 8.8), a snapshot of the state without any of it, and a compaction of the journal up to the purge (SPEC 8.4), which waits for
// every phone in touch within 90 days to read past the purge. The ids stay as tombstones, which nothing drops.
//   Which files go: those the purged nodes named (the journal tells, `History::files`), unless a node that stays names one, and never one an open tab has ever named (the desktop's
// `heldFiles`, SPEC 6.10: a held tab and a pin may share a page, and the tab's closing must not make the pin's purge delete it). Nothing is ever deleted that a device may still use: an open
// tab's file (SPEC 6.10) is never one of them, and a file of a tab its device closed (`tab.close`, `tab.forget`) is nobody's to delete here (the Hub's own sweep, "sweepFiles" in desktop.h, deletes it once no
// node has named it for 30 days), so the purge of a Profile that does not own it leaves it alone. A Hub that a move made (the history's `keepFiles`) deletes no file at all: the files set is empty and the
// nodes are removed as ever (the sweep reclaims them 30 days after nothing names them). The purge deletes no file by time or just because nothing names it; the Hub's sweep is the only time-based path.
//   Who the devices are and what the tree holds are read at one journal head (CHANGED otherwise): a phone that pairs between the two looks is not taken for a non-member.
//   With no deleted Profile in the record the Hub is not asked anything. The host calls it now and then, and after a publish, with the record as PublishNow keeps it; `now_ms` is the
// time in milliseconds since the Unix epoch, by the Hub's clock. Never throws.
PurgeResult PurgeNow(const std::string& record_text, int64_t now_ms, const HubCall& call);

}  // namespace crescent::sync
