# Removing things on the other computers, without questions

Status: 2026-12-24. Section 7 is the joint version after two independent reviews (Fable 5.2, GPT-6.3 Astra); sections 4 and 5 are the ideas they were given. Nothing here is built. Written against main 1e5dd8d9.

## 1. What the owner wants

- Losing a tab, pin, folder, Space or Profile is the worst outcome there is. What comes back by mistake can be deleted again; what is trashed everywhere by mistake may not be noticed.
- **The person does the least possible.** No new question, no new switch, no mode, nothing to learn. Deleting something works at once on every computer, as today. When something goes wrong, it
  repairs itself without a word.
- "Careful mode" (hold every removal and ask) was the earlier plan. The owner prefers not to have it if safety can be had without it.
- No edge case left where a thing nobody deleted is deleted elsewhere, or where a thing the person deleted keeps coming back in ordinary use.

## 2. The problem

A computer compares what it has with the record of what it last told the Hub (`published.json`). What is in the record and not in the browser is taken for deleted, and goes to the Trash on the Hub and
so on every device. "The browser does not have it" can also mean that the browser lost it: preferences damaged or rolled back, a write that never reached the disk, a restore of part of a session, a
backup put back, a registry another version could not read.

The question for mass removals (more than 25 things and more than a quarter of the Profile) catches only big losses, and not the loss of a whole Profile.

## 3. What is so in the code now

- **Pins: solved (#136).** `PublishSnapshot::pins_kept` and `removed_pins`: a pin is trashed only when a marker names it (`crescent.removed_pins`, last 4096, kept per Profile). One that is only missing is let go of
  by the record and brought back from the Hub. `native/core/sync/publisher.{h,cc}` (`RemovedHere`, `LostPin`, `in_place`), `chromium/crescent/kept_pins.h`, `window_pins.cc`, `phone_sync_collector.cc:278`.
- **Folders, Spaces, Profiles: not.** Missing still means deleted: `publisher.cc`, "5. What the Hub was told that the browser no longer has goes to the Trash". A folder or Space that holds a lost pin stays (`in_place`), but:
  - (a) a Space lost from old preferences whose only pins were put in by another computer is trashed with them;
  - (b) a `Preferences` file that lost `crescent.profile_id` gets a new id (`phone_sync_collector.cc`, `ProfileSyncId`), `GoneProfiles` (`phone_sync_collect.cc`) then says the old id is gone because its folder has another id
    now, and the whole Hub Profile is trashed with no question (`phone_sync.cc`, `AddGoneAndDeleted`; `CountDropped` does not count Profiles);
  - (c) an empty or half-empty folder tree, and a Space with nothing in it, go as "deleted" when the preference that lists them is lost.
- Markers there are already: `kRemovedPinsPref`, `kProfileTrashedSpacePref` and `kProfileSpacesRemovedPref` (the last Space of a Profile only), `deleted-profiles.json` (Profiles the person deleted here).
- Folders and Spaces are written in many places (`kSidebarFoldersPref`, `kWorkspaceRegistryPref`: folder_views, library_views, keyboard_parity, command_bar, browser_import_view, live_folders, the sync apply itself, undo).
- Both roles matter: the computer that hosts the Hub (`phone_sync.cc`) and a joined one (`mac_sync.cc`, with a replica and the `PUBLISH_*` guards).
- Before a send the preferences are read back from the disk (`prefs_on_disk.h`).

## 4. Option B, the idea to be tested

**A folder, Space or Profile is removed elsewhere only when there is a record that it was deleted here. Anything else that is missing is brought back from the Hub.** The same rule pins have.

Sketch, open to change:

1. **Who writes the record.** Not each of the many places that delete. One place watches the two preferences: when a running, loaded Profile goes from a valid list with an id to a valid list without it, that id was
   deleted by something that ran here, and its marker is written in the same change of preferences. Damage and rollback happen between runs, not in a valid write, so they leave no marker.
2. **Moves** between Profiles and "keep pages, drop the folder" are not deletions of what is inside: only the ids that left carry a marker.
3. **Undo** and a thing that comes back by any way take the marker away.
4. **Profiles.** Only `deleted-profiles.json` (the person's own deletion) trashes a Profile. A folder whose id changed or vanished is not a deletion. A Profile that lost its id gets the old one back from the record of
   which folder had which id, if that id is not in use elsewhere.
5. **What is missing without a marker** is let go of by the record and brought back by the apply round, with its place, name and look.
6. **The mass-removal question** stays for now as it is, for removals that do have markers.

## 5. Other ideas, to be weighed too

- **C. A generation number.** The preferences and a separate small file both keep a counter of the library's last write. At the start, preferences that are older than the file, or unreadable, are "old": the Hub's state is
  applied first and nothing missing is sent. No marker per item; but a deletion made while offline just before the damage is lost.
- **D. A journal of what the person did** in place of comparing: sync sends operations when they are made, and comparing only ever adds.
- **E. The Trash as the safety net.** Remove as today, and offer a quiet "bring back" for some weeks.
- Any mix, or something not listed.

## 6. Cases any answer has to get right

1. Preferences damaged, empty, or rolled back by a day, by themselves or with the session files; the same for `published.json`, the marker store, and each pair of them.
2. A deletion while offline for a week, then a start with sound files: it goes everywhere, once, with no question.
3. A crash one second after a deletion; a full disk; a write that fails quietly.
4. Two computers: one deletes a Space while the other (offline) puts a pin in it or moves a folder out of it.
5. A Space deleted here, then undone; deleted, then made again by an import with the same id; an id used again.
6. A folder moved to another Space or Profile; a Space moved to another Profile; "Move its Spaces" when a Profile is deleted.
7. A Profile with no window; a Profile removed by Chromium's own Profile manager and not Crescent's dialog; a Profile folder deleted by hand; a folder renamed; a copied user data folder on another computer.
8. Upgrade from v0.1.5 (no markers) with deletions already made offline; a downgrade and an upgrade again; one computer new and one still on v0.1.5.
9. More markers than are kept; when may a marker be dropped.
10. The sync apply round itself removes what another computer deleted: this must not come back, nor be sent as this computer's deletion in a way that does harm.
11. Removal by another device while this one lost the thing: neither side may revive or trash it against what the person did.
12. The joined computer and the Hub's computer; a move of the Hub from one to the other; a phone.
13. A thing that is brought back again and again because something here cannot hold it (refused, over a limit): no loop.

## 7. The joint version

Both reviews came to the same rule before they read section 4: **what is missing with no record that it was deleted here is kept, and brought back; no question.** Both rejected step 1 of the sketch (a watcher of the
preferences), because a rolled-back import, a move taken back, a linked registry and the apply round also make ids leave a valid list. What follows takes that in. "Marker" is the record of one deletion.

**7.1 A marker is written by the deletion itself.** The few operations that delete for the person write it, in the same change of preferences as the list, committed at once: Delete Space, Delete Folder (with or without its pages),
the last Space, a removed import, a pin's removal. Everything else that drops an id writes none, and none is the default: moves and moves taken back, import into a Profile and its rollback, linking, drafts, the
apply round (Spaces, folders and pins; the pins' present funnel `SnapshotRemove` and the comparison in `SaveKeptPins` say which caller it is). In debug and test builds an id that leaves either list with neither a marker nor a named reason fails the test.

**7.2 A marker is an errand, not a history.** It has a random id of its own. It is dropped when the thing is present again, and when the Hub shows the thing in its Trash (or purged) and the record is written. The record keeps the
ids of the markers it has carried out, so that a marker that comes back with old preferences does nothing. No limit in number for those not carried out. Never dropped by age.

**7.3 The core.** `LostPin` becomes "lost node", for pins, folders and Spaces of a covered Profile: released from the record, not trashed, not counted, brought back by the apply round. Every path that can write `node.trash` for this
computer's own deletion asks for the marker, `clean_below` too.

**7.4 A deletion takes only what the person had.** A Space (as a folder now) that holds, on the Hub, a page this computer never had stays with only that in it; the rest of it goes. Another device's open tabs do not hold it.
Checked against the Hub's tree when the plan is made. A page added in the seconds between plan and arrival goes to the Trash with the Space, from where it can be put back: accepted, no protocol change. A deleted Profile takes everything,
as its dialog says.

**7.5 Profiles.** Only a deletion somebody made trashes and purges a Profile: Crescent's dialog, or Chromium's own delete record. `GoneProfiles` and `DeletedByAbsence` only let go: the Hub keeps the Profile, nothing is purged. Of Chromium's
records, a deletion for a failed sign-in or by policy lets go too, if the reason can be told; else it counts as a deletion, as today. The Profile's sync id is also kept in a small file of its own in the Profile's folder; when the preference lacks it, it is read from there, else
from the map of folders if exactly one id was last seen in that folder and no other Profile uses it, else a new one is made. This is asked before any id is made, on both roles.

**7.6 Children of something lost are not re-homed on the Hub.** The collector says which nodes it placed for want of their parent. The publisher leaves those where the Hub has them, the apply round takes the Hub's place for them.

**7.7 The other direction.** The apply round removes a thing here only when the Hub shows it in the Trash or in its list of purged ids. One that is merely not there is lost by the Hub (a restored Hub): the record lets go, and it is sent again.

**7.8 Before a send** the read-back covers every input of a deletion: the marker lists, the Profile id, the last-Space marks, the import's library. `ids.json` missing while the record has bound ids: nothing is sent until the ids are
read from the Hub again (or, if that cannot be done safely, nothing is trashed).

**7.9 The starter Home** that a reset Profile gets is a stand-in while untouched: not sent, and gone when the real Spaces are back.

**7.10 The question.** On the sending side it goes, in the same change: it could only ask about the person's own deletion. On the receiving side it goes for removals placed by a computer that says it follows this plan (a `settings`
record per device), and stays for those of an older version, until none is in use.

**7.11 Accepted, written down.** Old preferences put back bring back what was deleted since (it can be deleted again; the other rule, removing what is present and was deleted once, could take something made again on purpose). A deletion made offline on
v0.1.5, or whose every trace is lost, comes back once. A Profile whose folder was deleted by hand stays on the Hub. Open tabs of a device are its own rows and close by absence, as now.

**7.12 The phone.** Its library, its baseline and its queue are to be checked for being saved together (then a loss is a loss of all, and nothing is sent). If they are not, the same rule comes to the phone, as its own change.

**Order.** (1) Core: 7.3, 7.4, 7.7 and the counting, behind the snapshot's flag, with tests that fail without them. (2) Host: 7.1, 7.2, 7.6, 7.8 on both roles, and the flag; ships with (1). (3) Profiles: 7.5, 7.9. (4) The question: 7.10. (5) 7.12. No release has a part
of (1) to (3) without the others.
