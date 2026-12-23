# Removing things on the other computers, without questions

Status: 2026-12-24. Section 7 is the design to build, agreed by two reviewers (Fable 5.2, GPT-6.3 Astra); sections 4 and 5 are the ideas they were first given. Written against main 1e5dd8d9.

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

## 7. The design

Made from two independent reviews (Fable 5.2, GPT-6.3 Astra) and two more rounds with both. In the last, both answered "converged with these repairs"; the repairs are in. Both came to the same rule before they read section 4:
**what is missing with no record that it was deleted is kept and brought back, and nobody is asked.** Both rejected step 1 of the sketch, the watcher: a rolled-back import, a move taken back, linking and the apply round also make
ids leave a valid list. "Marker" is the record of one deletion.

**7.1 The operation writes the marker,** in the same change of preferences as the list, committed at once. The rule: a marker whenever the Hub's node is meant to stop existing, also when a move makes the thing again under a new id
(a folder dragged to another Space or Profile, Delete Space with "Move its tabs", Export Space, a row moved to another Profile, a Live Folder item that left its feed). None when the same Hub id lives on elsewhere (the journaled
Space move), or when it is not this person's decision (the apply round, linking, an import and its rollback, a move taken back, drafts). Functions that both the person and the apply round use are told by the caller which it is, and the
reason goes along with deferred work (`PinClosing`, a closing WebContents). The comparison of lists in `SaveKeptPins` writes no markers any more. The import's own tombstones count only when the person made them. A test drops an id from each list
without marker or named reason and must fail. The sites are listed in the second review by Fable (appendix A).

**7.2 A marker is an errand, not a history.** (A pin's is carried out also when the Hub shows it as this computer's open tab.) It has a random id, the browser's own id of the thing, and the Profile. The first round that reads it adds the vault and the Hub id, before any send, and never changes them after (so an older `ids.json` cannot point it at something else; the code that deletes has no ids to ask). One for another vault does nothing, and is dropped after a new pairing. It also ends when the confirmed state shows the thing removed in any way of 7.7. It lives in the Profile's preferences until it is
carried out (the Hub's confirmed state shows the thing in the Trash or purged), withdrawn (the thing is present again), or, for the Profile's last Space, which has nowhere to send what is in it and stays (7.4), and for a thing a phone moved to another Profile, answered "kept". Those three are written to a small file of their own beside the sync data, `removals.json`, before the
marker is dropped: a marker found in that file does nothing, however it came back. An older build does not rewrite that file. The newest 4096 are kept there. Markers not carried out have no limit and no age.

**7.3 The core.** `LostPin` becomes "lost node" for pins, folders and Spaces: released from the record, not trashed, not counted, brought back. Markers are read for every Profile, with a window or not, and are matched by Hub id whatever
Profile the record names (a Space moved, then deleted before the move was sent). They are part of the snapshot's key and stay with their Profile in `SnapshotOfProfiles`. An entry the record holds as dropped says whether a marker did it; `clean_below` trashes only those again.

**7.4 What the person deletes goes whole; what somebody else put in it moves to the nearest place that is left.** Nothing is brought back half empty, no Space or folder is restored from the Trash, nothing is trashed piece by piece. A *stranger* is a top-most node under the deleted Space or folder on the Hub that the record never had and that is not the person's own marked removal: a pin, a split as a whole, a folder with what is in it, an empty folder. Not another device's open tab, not Today or Archive rows. A stranger in a split the person had (it holds a page of theirs) is the pin alone, moved out of it. The place is, for a folder, the closest live folder or Space above it; for a Space, the first live Space of its Profile. A place that the same plan deletes, or that is in the Trash, is no place.

1. **How they move.** Inside one Space, and for a pin or split anywhere: `node.move`, same id. A folder that has to change its Space cannot move under its own id (no desktop can follow it, v0.1.5 included): a new folder is made in the place with the old one's name and look, its pages and splits are moved into it, the same for the folders inside it, and the old folders stay in what is trashed. The new ids come from the old folder's id and the deletion's (`RescuedFolderId`, a fixed function that gives a valid node id), so that a restart, a second round or a second computer makes the same folder.
2. **The publisher** plans these moves first and the marked `node.trash` of the root after them, in the same plan. A Space or folder with a stranger and no place to send it to (the Profile's last Space) stays, whole, and its marker is answered "kept"; what the person deleted of it goes on its own.
3. **The watch.** Every Space or folder the plan itself trashed (not one that was in the Trash already) is watched. The host keeps `{root, deletion id, the Profile, the places above the root, the ids that went}` apart from the 4096 finished markers. `went` is what the record had and the deletion meant, never a stranger, also when moving it out failed. A command that waited in a queue, or a second page, lands under the root in the Trash after the fact; when the confirmed tree has a stranger there and the root carries this deletion's own mark, `RepairRemovals` moves it to the nearest live place, one step, the same again if asked twice, and not again for what a command already waiting will do. The places above the root are brought up to date from the confirmed tree while the trash is still on its way (the root may be moved meanwhile); the watch goes on after the publisher's own moves (a place may have gone meanwhile); with no live place it waits. It ends when the root is purged, is live again, or carries another deletion's mark: a later, deliberate deletion of the same folder by someone else stands. The host drops a watch after 30 days only when nothing under it is waiting to be placed. That covers both orders of arrival on the Hub and on Crescent Cloud, with no change of the protocol.
4. **The receiving side** (only for a host that reads the evidence of 7.7): a computer that has something inside a deleted Space or folder that it never sent (or moved there and did not send) first moves it, locally, to the nearest live place of its own (a kRescue action before the removal), and then removes the Space or folder whole. The removal lists what has to be out first; the host refuses it when any of it is still inside or when it finds anything else there that was never sent, and the plan stays right when a move is reported as not done (the next round plans the same again). For a pin, a split with its pages, and a folder that goes to another Space (the host uses its own function, which gives new ids). The Profile's last Space with something unsent in it stays, as it does today, because there is nowhere to move to. Unmarked deletions, and hosts that pass no evidence, are kept whole as before.

A deleted Profile takes everything, as its dialog says.

**7.5 Profiles.** A Profile is trashed and purged only for a deletion the person asked for: Crescent's dialog, or Chromium's own delete button, noted where the person presses it. Every other way a Profile goes (policy, a failed sign-in, a folder that is gone, an entry that is gone, an id that changed)
lets go of it: the Hub keeps it. The Profile's sync id is also kept in a small file in the Profile's folder; one function sets both. When the preference lacks it, it comes from that file, if no other Profile here uses it; on a joined computer also from the link of that folder, if the link is still active. Never from the
map of folder names alone: a reused folder would get another Profile's id. A joined computer that removes a Profile removes only its own copy, as now.

**7.6 Children of something lost are not moved on the Hub.** Whoever places a pin or folder somewhere else because its own place is missing (`PinsToBringBack`, the collector) says so; the publisher leaves it where the Hub has it, and the apply round takes the Hub's place for it. (A stranger moved out of a deleted Space or folder, 7.4, is the one place where the publisher does move what it never had, and says why in the plan.)

**7.7 The other direction.** Something is removed here only on evidence in the confirmed state (what the Hub has accepted, not this computer's own commands still waiting): it is in the Trash, it is on the list of purged ids, or an operation removed it (a pin that another computer unpinned and whose tab it then closed: `tab.close` leaves no
trace, so the core notes such ids as it applies the journal). What is merely absent (a creation the Hub refused, a restored vault) is kept and sent again. The same on both roles, and for `ProfilesGoneFromHub`.

**7.8 Before a send** the read-back covers every input of a deletion: markers, the Profile's id, the last-Space marks, the import's library. A missing or contradictory id never trashes anything. `ids.json` missing while the record has bound ids: the ids are read again from the record and the Hub by the
pin's and Space's own id where they agree; what does not agree is matched as at a first join, never trashed. Settings shows the sync error there is for a file that cannot be read.

**7.9 A Profile whose lists were lost** gets the starter Home as a stand-in: not sent while untouched, bound to the first Space the Hub has (as a joined computer does now), on both roles.

**7.10 The question.** On the sending side it goes, in the same change. On the receiving side a removal made under this plan says so itself: `node.trash` carries an optional `pos`, which v0.1.5 accepts, stores and ignores; a reserved form of it marks a deletion with a marker and carries the deletion's id. The mark is on the node that was trashed: what is hidden under it takes the mark of the one whose parent is the Trash. The form is one the position maker never makes. A later trash without it wipes the mark, and the question comes back: the safe side. Removals so marked are applied at once at any size; the question stays for
those without (an older version, the phone until 7.12, and a purged id nobody can tell about).

**7.11 Accepted, written down.** Old preferences put back bring back what was deleted since. A deletion made offline on v0.1.5, or whose every trace is lost, comes back once. A Profile whose folder was deleted by hand stays on the Hub. A Space with a page this computer cannot show comes back empty when it is
deleted, as folders do today. Open tabs are their device's own rows and close by absence, as now. A queued move of a stranger, or two computers that deleted the same thing with different contents (each rescues what the other
never had), can bring back, once, a page that somebody deleted on purpose with it: no protocol change prevents it. The ids that `tab.close` and `tab.forget` of another device removed are noted by each computer as it reads the journal (the newest 4096, in its own store, and an id leaves the list when the node is made again); after a bootstrap from a snapshot the list says nothing of what was closed before it, so a pin that was unpinned and closed elsewhere while this computer was away for longer than the journal is kept comes back once.

**7.12 The phone.** Its library and baseline are one file (`model.json`), so a loss of all sends nothing. But a readable, partly damaged model trashes on the Hub what its repair dropped, and a folder deleted there takes a page it never saw. It gets the same rule, 7.4 and the mark of 7.10 in a change of its own, after the
computers. One part goes with the computers' change, because no question covers it: the phone never sends the deletion of a Profile (its screens do not offer it). Until then its large removals are still asked about.

**Order.** (1) Core: 7.3, 7.4, 7.7, 7.10's mark, behind the snapshot's flag, with tests that fail without them. (2) Host: 7.1, 7.2, 7.6, 7.8 on both roles, the flag, the question on the sending side. (3) Profiles: 7.5, 7.9. (4) The phone. No release has a part of (1) to (3) without the others.

**Proof.** The damage tests of #136 with folders and Spaces with and without pages: the registry, the folders, the Profile id, all preferences, `published.json`, `ids.json`, `removals.json` and each pair, removed or a day old; Local State without a Profile; a Profile's folder moved away. Nothing new in the Hub's Trash, everything back in the browser. Then the deletions: each operation
in 7.1, offline, killed one second after, with a failing disk, before and after a move, seen on the other computer once and with no question. The joined computer's own store lost, and a day old. Then two computers for 7.4: a page added while the folder is deleted, in both orders and with a command that waits in a queue (also while the root is moved, and for a late page in a nested folder, once and twice), a later deletion with another mark, a parent in the Trash too, the last Space, an empty folder, a folder with pages and folders, a split, two computers that rescue the same folder (one folder), a rescue that failed, and both deleting the same Space; then random runs with offline spells, lost acknowledgements and restarts, which end with every thing nobody deleted reachable and the Hub and both computers agreeing. All on throwaway data, on both roles.

### Appendix A. Where markers are written (Fable, second round; paths under `chromium/crescent/`, lines at 1e5dd8d9)

- Spaces: Delete Space and the last Space `space_menu.cc:752`; with "Move its tabs" `:1053` (and every old folder id); Export Space `:1684`.
- Folders: Delete Folder `space_menu.cc:1507`; moved to another Space `:1662`; to another Profile `:3930`.
- Pins, all through `SnapshotRemove`: `window_pins.cc:1152`, `:1645`, `:1677`; `space_menu.cc:251`, `:763`, `:1509`, `:1664`, `:3931`, `:3937`; `archive_views.cc:604`; `split_close.cc:336`, `:877`; `live_folders.cc:203`, `:218`.
- Imports: `imported_pages_view.cc:205`; the person's undo of an import `browser_import_view.cc:704`, for what was sent.
- Profiles: Crescent's dialog; Chromium's delete button.
- None: `space_menu.cc:2043`, `:2669`, `:2687`, `:1993`, `:3857`, `:3861` (unless a send went out in between: to be checked); `phone_sync_apply.cc`; `space_theme_editor.cc:3233`; `phone_sync.cc:4220`; `browser_import_view.cc:423`.
