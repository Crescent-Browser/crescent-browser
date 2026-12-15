# Plan: one list of everything you have snoozed (no AI)

Status: **decided, 2026-11-28. Go ahead, phone first.** Decided by an Opus 5.5 review on the owner's delegation (2026-11-28). This is "Step 0" of `docs/plans/summarize-snoozed-tabs.md`, split out because it needs no AI, breaks no rule (DEC-AI), and any later summary would need it anyway.

## What exists today
- Both platforms list the sleeping pins of **one Space**: desktop `chromium/crescent/folder_views.cc` (`UpdateSnoozed`, ordered by `SortSnoozed`, `snooze_policy.h`), iPhone `ios/CrescentMobile/UI/SidebarView.swift` (`snoozedSection`). There is no list across Spaces or Profiles.
- Snooze reaches the Hub from the phone (`content.snooze`, `packages/protocol/SPEC.md` 6.1; `ios/CrescentMobile/Sync/SyncTree.swift`). The desktop does not send or apply it: `ContentOf` (`native/core/sync/publisher.cc:111-117`) writes only url, title and icon.

## Decision
Build one list of everything that is asleep now, across every Space and Profile, soonest first. No model, no summary, nothing leaves the device. A line saying what each page is (its own description) would be a new field in `capture`, which is a contract change for the owner and goes in its own PR, not here.

## The iPhone (built first)
- **Entry points:** the Spaces "More" menu (`spaceMenu`, `SidebarView.swift`): an item **"All Snoozed"**, icon `alarm`, above Archive, id `allSnoozed`; on iPad the sidebar footer next to Archive, id `openAllSnoozed`.
- **Sheet:** title "Snoozed", a Done button; id `allSnoozedList`.
- **What it shows, in what order:** pinned pages of every Profile that are asleep now (due pins are back among the pins and are not listed). Soonest wake first, then title compared without case, then id: the order of `SortSnoozed` on the desktop and `TabStore`'s snoozed order. It refreshes every minute.
- **Row** (id `allSnoozed-<title>`): the site tile, a camera when the pin has a Snapshot, the title on one line, the time left on the right (`Snooze.chipText`). Second line: "Space › Folder", prefixed "Profile ·" when there is more than one Profile.
- **VoiceOver:** label the title; value "snoozed, <time> left, in <Space>" (and the Profile when there is more than one).
- **Tap:** go to that Space and open the page (opening a snoozed pin wakes it, SPEC 6.1).
- **Swipe:** Delete, Wake, Unpin (ids `swipeDelete`, `swipeWake`, `swipeUnpin`). **Context menu:** Wake Now, Remind Me, Show in Space.
- **Empty state** (id `allSnoozedEmpty`): "Nothing is snoozed" and "Pins you snooze with Remind Me wait here until they wake."

```
Snoozed                       Done
[ic] Tax form            ⏰ 45m
     Work › Admin
[ic] Recipe 📷            ⏰ 2d
     Personal · Home
```

## The desktop (for the desktop agent, two PRs)
1. **Sync.** The publisher sends `snooze` and the apply side reads the phone's into the tab's snooze state. No contract change (the field is already in the protocol). **A test is required before it ships:** snooze a pin on the phone, rename it on the computer, and the snooze must survive. The publisher merges per field and keeps what the Hub has for fields the browser did not change (`publisher.cc:392-430`), but if the stored copy of what the browser last sent is empty, the branch at `:404` (`*kept = browser`) could drop a phone's snooze; whether apply prevents that was not traced. Also: if the computer starts showing snooze before apply reads it, the two sides could wake each other's pins; land the apply side with it.
2. **The list.** An "All Snoozed" panel in Prism style, opened from the sidebar's Snoozed header (`folder_views.cc`, around 1688) and the Space menu, using `SortSnoozed`, covering every Space of the window's Profile (snooze state lives on open tabs on the computer, `folder_views.cc:1663`).

## Acceptance checks
- iPhone, Simulator UI test: two Profiles each with a snoozed pin; "All Snoozed" lists both, soonest first; a due pin is not listed; swipe Wake moves a pin out of the list; the empty state shows when none is asleep; VoiceOver labels as above; the sheet opens from the menu.
- Sync: a pin snoozed on the phone shows as snoozed on the computer after the sync lands, and the snooze survives a rename on the computer.

## Privacy
The list needs no data to leave the device, under both readings of the App Privacy label (the one recorded in `docs/identifiers.md` line 196, or "1.0 collects no data"). What the owner must still confirm is which label applies, and that no analytics event carries page titles or URLs.
