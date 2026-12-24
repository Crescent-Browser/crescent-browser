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
carried out (the Hub's confirmed state shows the thing in the Trash or purged), withdrawn (the thing is present again), or answered "kept" (a thing that is another device's open tab now, or that somebody else moved to another Profile: protected). A marker ends only as 7.4 point 7 says; one that cannot be carried (an id of more than 20 characters, a Profile whose Hub id is not certain) is refused before anything is planned and stays. Those three are written to a small file of their own beside the sync data, `removals.json`, before the
marker is dropped: a marker found in that file does nothing, however it came back. An older build does not rewrite that file. The newest 4096 are kept there. Markers not carried out have no limit and no age.

**7.3 The core.** `LostPin` becomes "lost node" for pins, folders and Spaces: released from the record, not trashed, not counted, brought back. Markers are read for every Profile, with a window or not, and are matched by Hub id whatever
Profile the record names (a Space moved, then deleted before the move was sent). They are part of the snapshot's key and stay with their Profile in `SnapshotOfProfiles`. An entry the record holds as dropped says whether a marker did it; `clean_below` trashes only those again.

**7.4 Every deleted thing carries its own mark.** (Replaces an earlier design with a watch on the deleted Space or folder: reviews found losses that all came from one thing, that what went with a deletion was known only to the computer that deleted. Agreed by Fable 5.2 and GPT-6.3 Astra, 2026-12-25.) The deleting side and the receiving side are both in this rule; the host part (the markers, `removals.json`, the executor's emptiness check) is stage 2.

1. **Each thing is deleted on its own.** When the person deletes a Space or folder, every thing in it that they had (pins, the pages of splits, folders at every depth, imported pages not opened yet) has its own marker, and is trashed on its own: `node.trash` with the mark of 7.10, contents first, the container
   last. A split whose pages were deleted is trashed with a mark too, also when the reducer has dissolved it into the Trash meanwhile (its marker marks it there, though the record has never heard of it; its Profile is the one the snapshot speaks for). A host that notes removals leaves nothing unmarked: an older note (`removed_pins`, `removed_spaces`) gets a mark derived from the thing's id. Nothing is deleted by being inside something. (A deleted Profile takes everything, as its dialog says; it has no orphans.)
2. **An orphan** is what is still under a Space, folder or split that is in the Trash with a mark, in the confirmed state: nobody deleted it, or its own deletion has not arrived. Held tabs, Today and Archive rows are none. Under something trashed without a mark, things are deleted with it, as before; the one exception is a split with fewer than two members, which the reducer dissolved: what a late page put in it is an orphan.
3. **The mark says which Profile.** Its position holds the deletion's id and a short hash of the Profile's Hub id. A computer acts only on orphans of a Profile it publishes, found by that hash and by nothing else; no guess, no "first Profile".
4. **Rescue.** Any computer that follows this rule moves an orphan it has seen as one for a minute (so that an older version that is just applying the deletion does not take the move for its own page and trash it; and the deletion's other parts can arrive). The place: the closest folder or Space above the container, as this computer's own record knows it, else the
   first eligible live Space of the Profile (never a made-up or untouched Home). The record only orders the candidates: a place counts when the confirmed tree has it live and under the Profile of the mark (a Space moved to another Profile since is none). The same place is chosen wherever a place is chosen (the redirect of 6 as well). When no Space of the Profile can take it, its Home is the last resort: a live `home-<profile>` that nothing is in is taken as it is (what is put in it makes it real); one in the Trash, or purged, is not used, and a new Space named "Home" is made under an id from the Profile and the first number free in the tree and among the purged ids (`rescued-home-<n>-<profile>`), the same on every computer that reads the same tree. No command is planned that the tree must refuse; the random test checks that no refused operation is planned again against a tree that has not changed. A pin or a split as a whole moves by `node.move`. A folder moves whole when it stays in its Space; when it would have to change its Space, its pages and splits move to the place itself, side by side, and
   the folders, empty by then in the confirmed state, are trashed with a mark (a desktop cannot follow a folder that changes Space; an empty folder somebody just made in a deleted Space goes with it). Commands go through the publisher's batching by bytes and operations. The same move is not queued twice, and not repeated against an unchanged tree without waiting longer each time.
5. **Leaving the Trash.** A thing with a mark is moved out of the Trash only by the computer whose own marker put it there and that has it again (the person's undo) with the same mark: if the mark on the node is another deletion's (the thing was brought back and deleted again elsewhere), it is not this computer's to undo, and the receiving side removes it too, containers before contents. A computer that merely still has it (it moved or renamed it before it heard, it keeps it a moment for something inside, its record is lost, its preferences are old) never brings it back: the person's deletion stands.
6. **The receiving side.** A thing the Hub has directly in the Trash was deleted itself, marked or not (only the question of 7.10 differs); what is in a container that goes by the empty-check is removed on its own first. A thing trashed with its own mark is removed here, also when it was moved or renamed here and not sent, and also when the record has no entry for it at all (a lost record): the mark is the person's deletion, nobody is asked. (An entry that says it was dropped is the person's undo here: not removed.) Removals go contents first; a container is removed only when, at that moment, the browser finds nothing in it any more: no window, kept pin, imported page or folder. Else it is not done, and is tried again next round. Nothing in the plan is trusted for this; the executor looks.
   Something added here and not sent, in a container that is deleted on the Hub, is published at the place of point 4 at once; the ordinary apply move then brings it there on this screen, and the container goes. What was sent already is an orphan like any other. What the Hub refuses stays here. A container the Hub has purged is left out of the send on its own: what was in it and never sent goes the ordinary way to a live place, and the container stays here until that is done. A host that notes removals but shows no evidence removes nothing on absence, pins included (`NO_EVIDENCE`). An own marker decides: the older notes (`removed_pins`, `removed_spaces`) protect only what has none. The Homes made for a Profile (`home-<profile>`, `rescued-home-<n>-<profile>`) never have an id longer than a node id may be (`BoundedId`). With the record lost, a displaced thing that the Hub has is not written over: the record takes the Hub's place.
7. **A marker ends** only when the confirmed state shows its own thing directly in the Trash with a mark, or purged, or closed as a tab; or when the thing is there again; or when it was never told to the Hub and nothing of it waits in the outbox; or when it is another device's open tab now, or in a Profile it was moved to by somebody else (those two: protected). A thing that is only hidden inside somebody else's container still gets
   its own trash. A marker is its own id and the Hub id of the Profile the thing was deleted from (`PublishSnapshot::removals`: `{marker, profile}`; the host has both, every marker hangs on a Profile's preferences). The Profile is what the mark names and what protects a thing somebody moved into another Profile since (it stays there, and the marker ends as kept), whatever the record says, and also when the record is lost. Every marker is checked once, before anything else, by one function; an id that cannot be carried ("-", more than 20 characters, other characters) or a marker that names no Profile the Hub has takes part in nothing and is refused (`BAD_MARKER`, `NO_PROFILE`), and the refusal (`BAD_MARKER`) is reported whether or not the record has the thing; it stops the whole container, not only its mark. A refused operation (a full vault) leaves its marker, and is tried again later, with the sync error that there is.
8. **No question** for a removal whose own node carries a mark in the confirmed state. The question stays for the others; orphans never count.
9. **Purge.** Nothing purges a marked container that still has something under it, except the purge of its deleted Profile.

**7.5 Profiles.** A Profile is trashed and purged only for a deletion the person asked for: Crescent's dialog, or Chromium's own delete button, noted where the person presses it. Every other way a Profile goes (policy, a failed sign-in, a folder that is gone, an entry that is gone, an id that changed)
lets go of it: the Hub keeps it. The Profile's sync id is also kept in a small file in the Profile's folder; one function sets both. When the preference lacks it, it comes from that file, if no other Profile here uses it; on a joined computer also from the link of that folder, if the link is still active. Never from the
map of folder names alone: a reused folder would get another Profile's id. A joined computer that removes a Profile removes only its own copy, as now.

**7.6 Children of something lost are not moved on the Hub.** Whoever places a pin or folder somewhere else because its own place is missing (`PinsToBringBack`, the collector) says so; the publisher leaves it where the Hub has it, and the apply round takes the Hub's place for it. The two exceptions are 7.4's: what was added here and not sent, in a container that the Hub deleted, is sent at the live place at once, and an orphan is moved out of a deleted container (`RescueOrphans`), each time to the place that rule names. The core is told which: `PublishSnapshot::displaced` holds the Hub ids the host placed elsewhere because their own place is missing (a lost registry: pins, folders, Favorites). For these the publisher writes nothing about their place (it keeps the record's), and `PlanApply` does not read the browser's place as the person's change; once their own place is back here it moves them there by an ordinary action. A real move by the person right after (the id no longer in `displaced`) is sent as ever. A thing the Hub never had is published where it is shown. `SnapshotOfProfiles` carries the set. The host's stand-in Home (shown while the Profile has no real Space) is named in `PublishSnapshot::stand_in_spaces`: it is not published (skip `STAND_IN`), it counts as a Space for `PlanApply`, so that the Hub's other Spaces and Favorites are made, and the first live Hub Space of the Profile (`FirstLiveSpaceOf`) is where the host takes it from. A host that does not name its stand-in is refused (`NOT_REPRESENTED`) as before.

**7.7 The other direction.** Something is removed here only on evidence in the confirmed state (what the Hub has accepted, not this computer's own commands still waiting): it is in the Trash, it is on the list of purged ids, or an operation removed it (a pin that another computer unpinned and whose tab it then closed: `tab.close` leaves no
trace, so the core notes such ids as it applies the journal). What is merely absent (a creation the Hub refused, a restored vault) is kept and sent again. The same on both roles, and for `ProfilesGoneFromHub`. A host that notes removals and gives no Hub tree or no evidence plans no deletion of a container and says so (`NO_HUB_TREE`, `NO_EVIDENCE`); it never falls back to the old behaviour. The evidence is read with the tree answer (`RemovalEvidenceOfAnswer`) and the confirmed state (`confirmedTree`).

**7.8 Before a send** the read-back covers every input of a deletion: markers, the Profile's id, the last-Space marks, the import's library. A missing or contradictory id never trashes anything. `ids.json` missing while the record has bound ids: the ids are read again from the record and the Hub by the
pin's and Space's own id where they agree; what does not agree is matched as at a first join, never trashed. Settings shows the sync error there is for a file that cannot be read.

**7.9 A Profile whose lists were lost** gets the starter Home as a stand-in: not sent while untouched, bound to the first Space the Hub has (as a joined computer does now), on both roles.

**7.10 The question.** On the sending side it goes, in the same change. On the receiving side a removal made under this plan says so itself: `node.trash` carries an optional `pos`, which v0.1.5 accepts, stores and ignores; a reserved form of it marks a deletion with a marker and carries the deletion's id (up to 20 characters) and 16 hex digits of the SHA-256 of the Profile's Hub id, so that a computer acts only on the Profiles it publishes. The mark is on the node that was trashed, and every thing the person deleted is trashed on its own (7.4): nothing takes the mark of what it is inside. The form is one the position maker never makes. A later trash without it wipes the mark, and the question comes back: the safe side. Removals whose own node carries a mark in the confirmed state are applied at once at any size (orphans never count); the question stays for
those without (an older version, the phone until 7.12, and a purged id nobody can tell about).

**7.11 Accepted, written down.** Old preferences put back bring back what was deleted since. A deletion made offline on v0.1.5, or whose every trace is lost, comes back once. A Profile whose folder was deleted by hand stays on the Hub. A Space with a page this computer cannot show comes back empty when it is
deleted, as folders do today. Open tabs are their device's own rows and close by absence, as now. A page deleted here while another computer moved it is deleted. A rescue that waits in a queue can move a page once after somebody moved, deleted or undid something. An older version or a phone that deletes the same container after a marked deletion wipes the mark: what was still waiting under it then stays in the Trash; in the other order, what it deleted with the container
comes back once. That ends when all are updated, and is why the phone gets this rule too. A page the person restores by hand under the id of something they deleted (from the Archive, or an import that makes the same id again) is their undo and comes out of the Trash, when their own marker put it there; under the id of something another computer deleted it is not brought back, and stays here only. A move made by a computer that had not heard of a deletion, and that reaches the Hub after the trash, brings the page out once. An empty folder that somebody just made in a container that the Hub deleted, and that was never sent, goes with it. A folder that would have to change its Space is not moved: its pages and splits are, side by side, and the folders, empty by then, are trashed with a mark. The ids that `tab.close` and `tab.forget` of another device removed are noted by each computer as it reads the journal (the newest 4096, in its own store, and an id leaves the list when the node is made again); after a bootstrap from a snapshot the list says nothing of what was closed before it, so a pin that was unpinned and closed elsewhere while this computer was away for longer than the journal is kept comes back once.

**7.12 The phone.** Its library and baseline are one file (`model.json`), so a loss of all sends nothing. But a readable, partly damaged model trashes on the Hub what its repair dropped, and a folder deleted there takes a page it never saw. It gets the same rule, 7.4 and the mark of 7.10 in a change of its own, after the
computers. One part goes with the computers' change, because no question covers it: the phone never sends the deletion of a Profile (its screens do not offer it). Until then its large removals are still asked about.

**Order.** (1) Core: 7.3, 7.4, 7.7, 7.10's mark, behind the snapshot's flag, with tests that fail without them. (2) Host: 7.1, 7.2, 7.6, 7.8 on both roles, the flag, the question on the sending side. (3) Profiles: 7.5, 7.9. (4) The phone. No release has a part of (1) to (3) without the others.

**Proof.** The damage tests of #136 with folders and Spaces with and without pages: the registry, the folders, the Profile id, all preferences, `published.json`, `ids.json`, `removals.json` and each pair, removed or a day old; Local State without a Profile; a Profile's folder moved away. Nothing new in the Hub's Trash, everything back in the browser. Then the deletions: each operation
in 7.1, offline, killed one second after, with a failing disk, before and after a move, seen on the other computer once and with no question. The joined computer's own store lost, and a day old. Then two or three computers for 7.4: a page added while the folder is deleted, in both orders and with a command that waits in a queue, a later deletion that stands, both deleting the same Space, a create the Hub never took, orphans moved out after a minute (to the place by the record, to the first eligible Space, to a made Home, a folder that changes its Space), what was added here sent at the live place, the person's undo and nobody else's, each thing on its own, refusals; then random runs of three computers (one of them old in every fifth) with moves within and across Spaces, nested folders, undo, offline spells, lost acknowledgements, sends that wait, stores rolled back, restarts and a split only the Hub has, which end with nothing undeleted unreachable, all agreeing, the commands settled, no marker and no orphan left, and every deleted thing that is live explained by a named reason (a queued or concurrent move, a deletion by two with different contents, an old computer). All on throwaway data, on both roles.

### Appendix A. Where markers are written (Fable, second round; paths under `chromium/crescent/`, lines at 1e5dd8d9)

- Spaces: Delete Space and the last Space `space_menu.cc:752`; with "Move its tabs" `:1053` (and every old folder id); Export Space `:1684`.
- Folders: Delete Folder `space_menu.cc:1507`; moved to another Space `:1662`; to another Profile `:3930`.
- Pins, all through `SnapshotRemove`: `window_pins.cc:1152`, `:1645`, `:1677`; `space_menu.cc:251`, `:763`, `:1509`, `:1664`, `:3931`, `:3937`; `archive_views.cc:604`; `split_close.cc:336`, `:877`; `live_folders.cc:203`, `:218`.
- Imports: `imported_pages_view.cc:205`; the person's undo of an import `browser_import_view.cc:704`, for what was sent.
- Profiles: Crescent's dialog; Chromium's delete button.
- None: `space_menu.cc:2043`, `:2669`, `:2687`, `:1993`, `:3857`, `:3861` (unless a send went out in between: to be checked); `phone_sync_apply.cc`; `space_theme_editor.cc:3233`; `phone_sync.cc:4220`; `browser_import_view.cc:423`.
