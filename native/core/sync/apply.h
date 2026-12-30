// Copyright 2026 Crescent Authors. MIT License.
// A phone's changes, brought into the browser: what the Hub has that differs from what the browser last told it (`Published`, publisher.h), as the changes for the browser to make to
// its own Spaces, folders and pins. The other half of the publisher. Pure: no files, no network, no browser types; the host collects the snapshot, reads the Hub's tree, makes the
// changes the plan lists, and keeps RecordAfterApply(...) as the record, so that the publisher then has nothing to send for what was applied.
//
// What decides, for each node the browser told the Hub about, group by group (its place, its name, its address and title):
// - the Hub has it as the browser told it: nothing to do;
// - the Hub has it otherwise and the browser has not changed it since: the browser takes the Hub's (the phone's change);
// - both changed it: the browser's own change stands (the publisher sends it, over the phone's);
// - the Hub has it in the Trash, or no more (purged): the browser removes it, unless the browser has since moved it, or it is a Profile (the browser keeps those), or a Space (kept unless ApplyOptions::spaces_follow_trash, which both desktops turn on: then it goes through Delete Space unless
//   the browser changed it, it holds something that stays, or it is the Profile's last Space),
//   or it is a folder that still holds something the browser has that is not going too, or it was put inside something the computer itself threw away (a deleted Profile among
//   them) or inside another Profile that is in the Trash: that is not a phone throwing it away. What the browser keeps, the Hub gets back: the record is set to where the Hub has
//   it, and the publisher moves it out of the Trash (ApplyPlan::publish_owed).
// A pin's snooze comes with its address and title (SPEC 6.1). Where both sides changed a pin, this leaves it as the browser's, and the publisher then sends only what the browser
// changed, the page or the snooze, over the Hub's (publisher.h: PlanPublish), so that the next apply brings in the other.
// A node the Hub has and the browser was never told about (a phone made it, or brought back from the Trash one the browser had dropped) is made in the browser, under a parent the
// browser has. Two Spaces are never made so: a pristine "home-<profile>" (named Home, no icon or theme, nothing in it, no Today or Archive row: what an older build made up for a Profile with no Space; a Home that was renamed,
// restyled or filled is a Space like any other), and a Space the person deleted here as the Profile's last (PublishSnapshot::removed_spaces, for that Profile), which another computer kept and the Hub got back. What the browser cannot hold (a page in Today, an archive or a split; a Space or folder moved to another Profile, a folder moved to another Space) is left as the Hub
// has it: neither side changes it until the browser's own copy changes (publisher.h). A Profile's emoji and colour are the same (the browser keeps its own). A Profile's NAME is the browser's
// too, unless ApplyOptions::profile_names is on (both desktops turn it on): then it is one more name under the rule above, group by group: the Hub's is taken when the browser has not
// changed its own since, the browser's stands (and is sent) when both did, and the Hub's order then decides which of two renames both sides end with. A Profile's place and its Trash are
// never the browser's to change.
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/publisher.h"

namespace crescent::sync {

struct ApplyAction {
  enum class Kind {
    kCreate,      // make `id`, a `type` ("space", "folder" or "pin"), under `parent`, with `name` and `icon` (a Space or folder) or `url` and `title` (a pin); its place in the list is a kOrder
    kMove,        // `id` (a folder or pin) goes into the list `parent`, in the same Profile; its place there is a kOrder. A folder stays in its Space.
    kSetMeta,     // a Space's or folder's `name` (and a Space's `icon`, "" for none); a Profile's `name` alone (type "profile", only with ApplyOptions::profile_names)
    kSetContent,  // a pin's `url` and `title`, with `url_changed` and `title_changed` saying which of them the phone changed (a title it gave is what the person calls the pin)
    kRemove,      // `id` (a pin, or a folder with all it holds; with ApplyOptions::spaces_follow_trash a Space with all it holds, through Delete Space) goes from the browser. For a Space
                  // whose Profile this plan also puts in an order (a kOrder), `order` is that order: its pages are kept under the first of it (ArchiveSpaceOf). Else it is empty.
    kUnpin,       // another computer made `id` (a pin this computer published, or a page this computer has open) its open tab (SPEC 6.10, owner decision 2026-12-09): the pin leaves Pinned and the page
                  // stays open in Today, in the same Space, as this computer's own open tab under an id of its own (the Hub's `id` is the other computer's row now, and never published again from here)
    kRemoveEmpty, // `id` (a Space or folder) that the Hub has in the Trash WITH ITS OWN MARK (the person deleted it elsewhere, removals-own-mark.md): its contents were removed first, each on its own, and what an
                  // orphan or a thing not sent was is moved out by the ordinary moves of this plan. The host removes it ONLY when, at that moment, it finds nothing in it any more: no window, no kept pin, no imported
                  // page, no folder. Otherwise the action is not done, and the next round plans it again. Nothing in the plan is trusted for this: the executor looks. (A Space: as kRemove, through Delete Space.)
    kOrder,       // the list `parent` (a profile: its Spaces; a Space or folder: its folders and pins; "fav:<profile>": its Favorites) is to be in the order `order`. Members the
                  // browser has that `order` does not name (what cannot be published: an address that is not a web page) keep their place after the member before them.
  };
  Kind kind = Kind::kOrder;
  std::string id, type;
  std::string profile;  // the node id of the Profile the node is in
  std::string parent;
  std::string name, icon;
  std::string url, title;
  bool url_changed = false, title_changed = false;
  // A pin that is made: this browser has or had one with this address, to which somebody gave this very title as a name. It is that pin, made anew in another place (a Space moved to another Profile), and the title is
  // its name here too. The Hub cannot say whose a title is.
  bool named = false;
  // For a kRemove of a Space: it may be the Profile's last Space (the Hub has the Profile with none, and the Space is in the Hub's Trash: the person deleted it with Delete Space elsewhere). The host removes it
  // as Delete Space does for a Profile's last Space, and the Profile is left with none.
  bool may_be_last = false;
  // With `may_be_last`: the Hub ids of the pins and folders (in them too) that the plan knew were in the Space and removes with it. The host looks at the Space again right before it deletes it
  // (SpaceHoldsOnlyWhatThePlanKnew): one the person made since is not among these, and the Space stays.
  std::vector<std::string> covers;  // (and `name`, `icon` are the Space's as the browser has them, for the same look)
  // A pin's snooze (publisher.h: PublishNode::snooze): for kCreate what to make it with (0 awake); for kSetContent what the phone set, to be set when `snooze_changed` (0: the phone
  // woke it; a time that has passed: it is due). 0 and false for a Favorite, which never snoozes. A browser that cannot hold the snooze of a pin (a page of a split view) leaves it
  // and counts the action as done: it is not sent back over the phone's.
  int64_t snooze = 0;
  bool snooze_changed = false;
  std::vector<std::string> order;
};

// Which Space keeps the pages of a Space that goes (`removal`: a kRemove of type "space") when the pull also reorders: the Profile's main Space as the plan leaves it, the first of
// `removal.order` the browser has. The removal is made before the order is, so the browser's own first Space may be another one: from A B C, with C moved to the front and B deleted, B's
// pages go to C and not to A.
// "" for a plain removal, or when the browser has none of them: it then keeps them under its own main Space, which may be one that is not published (a Space not finished).
inline std::string ArchiveSpaceOf(const ApplyAction& removal, const std::function<bool(const std::string&)>& has) {
  for (const std::string& id : removal.order) {
    if (id != removal.id && has(id)) return id;
  }
  return std::string();
}

struct ApplySkip {
  std::string id;
  std::string reason;  // ABSENT (the Hub's tree lacks it and nothing says it was removed: kept, and sent again), BROWSER_CHANGED, NOT_REPRESENTED (a place or a change the browser has no home for), OTHER_PROFILE, NO_PARENT, CYCLE, BAD_TEXT, BAD_URL, NO_NAME,
                       // KEPT (a Space or Profile a phone deleted: the browser keeps it, and the Hub gets it back), KEPT_PURGED (the same, but the Hub has purged it: it cannot come back),
                       // EMPTY_MADE_UP_HOME (the Hub's pristine Home: not made), DELETED_HERE (a Space the person deleted here: not made again)
};

// What one action makes current in the record once it is done (and every other action it `needs`): an entry is made (`type` set), or one group of it is set to what the Hub has.
struct ApplyRecordChange {
  std::string id;
  std::string type;  // set when the entry is new (or was one the browser had dropped)
  std::string owner;  // with `type`: the Profile the browser makes it in (publisher.h: Published::Entry::owner)
  std::optional<std::pair<std::string, std::string>> place;  // (parent, pos)
  std::optional<std::string> meta, content;  // canonical JSON
  // A Profile whose name this change brings under the rule (publisher.h: Published::Entry::name_synced): the record entry is marked once the change is made.
  bool name_synced = false;
  // For a pin leaving Favorites, whose snooze the browser held none of, whatever the record says. Nothing else of the record changes, so what the person has changed meanwhile is
  // still sent. `drop_snooze`: the phone moved it out, so the record forgets the snooze (before `content` is set, if it is) and it is brought in. `claim_snooze`: the browser
  // takes it out (the Hub gets it back where the browser has it), so the record's snooze counts as the browser's, and its being awake is sent.
  bool drop_snooze = false, claim_snooze = false;
  // The record forgets the entry altogether (a pin that became another computer's open tab: nothing here is the browser's pin any more, and the Hub's row is not to be trashed or moved back).
  bool forget = false;
  std::vector<size_t> needs;  // indexes into ApplyPlan::actions; none: the change holds whatever is done
};

struct ApplyPlan {
  std::vector<ApplyAction> actions;  // in the order to make them: parents before what goes in them, removals after the moves out of what is removed, orders last
  std::vector<ApplySkip> skipped;
  std::vector<ApplyRecordChange> record;
  std::string error;  // "" or INTERNAL (nothing is planned)
  // The record now says something the publisher has to answer (a node the browser keeps, to be moved back out of the Trash): nothing in the browser changes, so the host sends now,
  // without waiting for the browser's snapshot to differ from the last one sent.
  bool publish_owed = false;
  // The Profiles this round looked at: those the snapshot names in `covered`, lists and the browser has, made from a tree that could be read. RecordAfterApply takes them off
  // Published::owed. A snapshot that names none (an empty `covered`: no window open, or a host that names none; the plan reads it as every Profile it lists) reaches none, so it ends nothing owed.
  std::set<std::string> reached;
  // Removals held for the person (ApplyOptions::hold_mass_removals): per Profile, how many nodes the Hub has removed that the browser holds back, and how many nodes the browser has there.
  struct Held {
    std::string profile;
    size_t removed = 0, total = 0;
    std::vector<std::string> spaces = {};  // the Spaces among them
    bool reorders_spaces = false;          // this plan also puts the Profile's Spaces in another order
    std::set<std::string> ids = {};        // the nodes held: what the person's "remove" is about (ApplyOptions::confirmed_removals)
  };
  std::vector<Held> held;
  // The Profiles this round settles (publisher.h: UnsettledProfiles); and the record it was planned with when that is not the one it was given (SettledRecord): RecordAfterApply goes on from that one.
  std::set<std::string> settled;
  std::optional<Published> base;
};

struct ApplyOptions {
  // A Space the Hub has in the Trash goes from the browser too (kRemove with type "space": the browser's own Delete Space, which puts what it held in the Archive and purges nothing). It is
  // kept, and the Hub gets it back (as a Space a phone deleted always was), when this browser has moved or renamed it since it was last told, when it holds anything the Hub was never told of or
  // that is not going too, when it is the Profile's last Space, or when it was put in the Trash with something the computer itself threw away. Off, a Space another device deleted is
  // always kept (the phone sync of before Mac-to-Mac sync). Both desktops turn it on: without it Delete Space on one Mac is undone by the other within seconds.
  bool spaces_follow_trash = false;
  // Mass removal (publisher.h: IsMassRemoval): more than 25 nodes of a Profile and more than a quarter of what the browser holds there would go at once. Those removals are HELD, not made
  // and not answered: nothing of that Profile is removed or sent back (ApplyPlan::held says what waits), and everything else in the round is applied. The person's answer comes in as
  // `confirmed_removals` (they are removed as any removal is) or `keep_profiles` (the browser keeps them, and the Hub gets them back: the kept path every removal the browser refuses takes).
  // A confirmation is for the nodes the person was asked about (ApplyPlan::Held::ids): a mass removal that has grown since is held again. Off by default, so that an older caller never holds anything.
  bool hold_mass_removals = false;
  ApprovedRemovals confirmed_removals;
  std::set<std::string> keep_profiles;  // Profile node ids
  // A Profile's name is synced like any other name (docs/design/mac-to-mac-sync.md section 5; owner decision 2026-12-07): the Hub's name for a Profile differs from what the record says the
  // browser last told it and the browser's own has not changed since: it is taken (kSetMeta, type "profile", `name` only). Both changed: the browser's stands and is sent. Both desktops turn it
  // on. Off, a Profile's text is left as the Hub has it (the phone sync of before). Only a Profile the snapshot covers is renamed: one the browser has open.
  bool profile_names = false;
  // With `profile_names`, on a joined Mac: a Profile whose record entry is not `name_synced` yet (it was just linked, or linked by an earlier build, which never took the Hub's name for it, so that
  // the browser's own name may differ from the Hub's with nobody having renamed anything) first takes the Hub's name whatever the browser's is, and the record is marked. Only then is a change
  // of the browser's name a rename to send. The Hub Mac leaves this off: its own name is what it has always sent.
  bool adopt_profile_names = false;
  // This device's id. With it, another device's open tab (a `tab` held by that device, SPEC 6.10) that has the id of a pin of this browser's, or of a page it has open, is the owner's decision of
  // 2026-12-09 (kUnpin); and this device's own held rows are known as such. Without it no open tab is ever acted on.
  std::string device;
  // A Space the Hub has in the Trash goes from the browser also when it is the Profile's last (`spaces_follow_trash` too), by the same rules as any removal of a Space another computer deleted, with one more:
  // the Space must be in the Hub's own Trash (never merely missing from a tree) and the Hub must show the Profile with no live Space. The host deletes it as Delete Space does (its pages, Today tabs included,
  // in the Archive), and the Profile is left with no Space. Off, a Profile's last Space is kept and the Hub gets it back (the host must be able to delete it).
  bool last_space_follows_trash = false;
  // What the confirmed state shows of removals (removals.h: RemovalEvidenceOfAnswer, from the same answer of "tree" as the nodes): with it, a node of the browser is removed only on evidence that it
  // was removed (7.7): it is in the Hub's Trash in the confirmed state, or its id was purged, or an operation of another device removed it (tab.close, tab.forget). A node that is merely absent
  // from the tree (a creation the Hub refused as STATE_FULL, a restored vault, this computer's own command lost with its store) is kept, and the record lets go of it (ApplyPlan::record, `forget`):
  // the publisher sends it again. Not set (or not known): today's behaviour, an absent node is a removed one.
  std::optional<RemovalEvidence> evidence;
};

// A "home-<profile>" the Hub has that nobody has claimed: named Home, no icon or theme, and nothing in it, under it in Today or in its Archive (what an older build made up for a Profile with no Space). The one rule
// of the applier (never made a Space), of a Mac that links (never a Space to bind a starter to) and of the Hub's count of live Spaces.
bool IsPristineHome(const std::string& id, const std::map<std::string, HubNode>& hub);
// The first live Space of `profile` on the Hub, in the Hub's order (IsHubSpaceOf: never a made-up or untouched Home), "" when it has none: the Space the host binds a stand-in Home to.
std::string FirstLiveSpaceOf(const std::string& profile, const std::map<std::string, HubNode>& hub);
// Whether the Hub node `id` is a Space of the Profile `profile` that counts: a live Space under it, a pristine "home-<profile>" excepted. What a Mac that links looks at to bind its starter Space.
bool IsHubSpaceOf(const std::string& id, const std::string& profile, const std::map<std::string, HubNode>& hub);

// Whether, right before a Profile's last Space is deleted, `now` (the Profile read again) still shows what the plan knew: the Profile `profile` is covered (read, not merely listed) and has the Space `space`, still
// named `name` and with the icon `icon`, and the pins and folders in it (and in its folders) are all among `known`. Anything else (an unreadable Profile, a rename since, a pin made since) keeps the Space.
bool SpaceHoldsOnlyWhatThePlanKnew(const PublishSnapshot& now, const std::string& profile, const std::string& space, const std::string& name, const std::string& icon, const std::set<std::string>& known);

// The changes for the browser (`now`, as the collector reads it, with the Hub's ids: what phone sync collects for the publisher) to take from the Hub (`hub`, HubNodes of the Hub's
// tree), given what the browser last told the Hub (`record`, the publisher's). Only the Profiles `now` speaks for (`covered`, with a profile node in `now`) are looked at: a Profile with no
// window open cannot be changed. An empty `hub` is a tree that could not be read: nothing is planned. Deterministic. Never throws.
ApplyPlan PlanApply(const PublishSnapshot& now, const Published& record, const std::map<std::string, HubNode>& hub, const ApplyOptions& options = ApplyOptions());

// The record to keep once the browser has made the plan's changes: `done[i]` says whether action i was made (an action that was not leaves the record as it was for what it
// changes, so that the next plan tries again). A group the browser took is marked to be read in the browser's own form (publisher.h: AdoptBrowserForms). Never throws.
Published RecordAfterApply(const ApplyPlan& plan, const Published& before, const std::vector<bool>& done);

// ---- For a host that cannot unwind (the browser's own code is built without exceptions) ----

// The Hub's answer to "tree" (DesktopHub::CallText) as HubNodes: empty when it is not an answer with a tree. Never throws. (The evidence of removals.h comes from the same text:
// RemovalEvidenceOfAnswer; a host that reads the answer for ApplyOptions::evidence passes it on.)
std::map<std::string, HubNode> HubNodesOfAnswer(const std::string& tree_answer);

// The same, and in the same parse of the answer, the open tabs the other devices hold (OtherDevicesTabs, publisher.h) into `other`: what the sidebar's "On your other computers" shows,
// read from the tree the apply round already asks for. `other` is cleared first; empty when it is not an answer with a tree. Never throws.
std::map<std::string, HubNode> HubNodesOfAnswer(const std::string& tree_answer, const std::string& self_device, std::vector<OtherSpaceTabs>* other);

// Only the open tabs of the other devices, from the text of a "tree" answer: what a joined computer reads on the replica's own sequence (MacSync::ReadTask). Empty when it is not an answer
// with a tree. Never throws.
std::vector<OtherSpaceTabs> OtherTabsOfAnswer(const std::string& tree_answer, const std::string& self_device);

// Who the sidebar's "On your other computers" may show tabs of, from the text of a local "status" answer (DesktopHub and DesktopReplica both give `device` and `members`, from the verified
// chain: ActiveMembers in desktop.h): every active founder or ordinary member except this computer; a Recovery Kit's key and a revoked device are not there. nullopt when the answer is not
// an ok answer with a member list (the membership could not be read: nothing is then shown). `self_device`, when not null, is this computer's own id from the same answer ("" when absent).
std::optional<std::set<std::string>> OtherWritersOfStatus(const std::string& status_answer, std::string* self_device);

// RecordAfterApply on the record's text (Published::Serialize), with the browser's own form of what it took read at once (AdoptBrowserForms): the text given, byte for byte,
// when nothing changed. `browser` is what the browser has right after making the changes, read in the same turn that made them, so that nothing the person does comes in
// between: whatever the person does next to the same things is the browser's own change and is sent. A change read into the record as the browser's form of the phone's
// would never be sent. Never throws.
std::string RecordTextAfterApply(const ApplyPlan& plan, const std::string& record_text, const std::vector<bool>& done, const PublishSnapshot& browser);

}  // namespace crescent::sync
