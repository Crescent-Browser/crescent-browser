# Plan: bring Settings › Profiles in line with Arc's, and make deleting a Profile as careful as Arc makes it

Status: **plan for the desktop agent, 2026-11-28, third version: decided.** Nothing here is changed yet. The two owner questions were decided by an Opus 5.5 review on the owner's delegation (2026-11-28); they are in "Decisions" below, and the desktop agent can start from them. Owner decisions are marked **Decision**. A read-only review (Opus 5.5) tried to disprove the first version against the desktop code, the phone code and Arc; what it found is folded in below.

**What the owner saw in Arc (2026-11-28, with screenshots, tried by hand):**
- A Profile cannot be deleted while a Space still uses it. First every Space under it has to be taken off it. Then Settings › Profiles, the minus button at the bottom left of the list, opens "Delete this Profile". (A third-party page says the way to take a Space off is to set its Profile back to Default, so the Space itself is kept ([SpaceDeck](https://spacedeck.app/learn/arc-browser-workspaces/)). The owner's wording was "remove all spaces"; which one it was in the owner's test is for the owner to say. Either way Arc does not make you delete the Spaces' contents.)
- The dialog says deleting the Profile permanently removes its cookies, history, preferences and logins, and asks you to type the Profile's name to continue. The buttons are Cancel and a red Delete.
- After the delete there is nowhere in Arc to get the Profile back.
- Each Profile keeps its own settings: search engine, manage search, include search engine suggestions, archive tabs after N days, new document format, download location. They are not shared across Profiles. Under "Your Data and Settings": Privacy and Security, Passwords, Credit Cards, Notifications, Clear Browsing Data.

I found no Arc help page that says a deleted Profile can be recovered; the rest is the owner's own test. Chrome lists counts (history, passwords, bookmarks, autofill) when you remove a Profile and does not ask for a typed name; Edge and Vivaldi are unchecked. A typed name is unusual in browsers but fine.

## Decisions (Opus 5.5 review, on the owner's delegation, 2026-11-28)

**Decision A1, a Profile that has Spaces can be deleted, with one careful dialog.**
- **Spaces first.** If the Profile holds more than its empty Home Space, the dialog asks what happens to them: "Move its N Spaces to [Profile ▾]" (the default, using `MoveSpaceToProfile`, `space_menu.cc:968`) or "Delete them with it". Left out when the Profile holds only an empty Home Space (a Profile always keeps one Space, `space_operations.h:86-98`).
- **Then the confirmation, always.** Title "Delete the Profile "‹name›"?". Message: "This permanently erases this Profile's cookies, history, saved passwords and extensions on this computer: N Spaces, N pins, N open tabs, N saved passwords, N extensions. Nothing can bring it back." Under it "Type ‹name› to confirm", a field, and Cancel and a red **Delete Profile**. The button stays disabled until the typed text equals the shown name exactly (case-sensitive, Unicode NFC, nothing trimmed); a Profile with no name shows as "Profile" (`settings_view.cc:1388`). Our own words, not Arc's.
- **Order.** Move the Spaces first, then `DeleteProfileAtPath` (`:1455`). Chromium closes the Profile's windows; if a page cancels "leave this page?", the delete stops, the moved Spaces stay moved, and the dialog says so.
- **Counts.** Remove works only on the window's own Profile (`:1446`), which is always loaded, so all five counts are available.
- **"Manage…"** (`:1436`) is removed, and Chromium's picker is patched so its Delete opens Crescent's dialog. No caller of `DeleteProfileAtPath` except Crescent's.
- Why: copying Arc's refusal literally would make every Profile undeletable here; moving the Spaces by default keeps Arc's intent (the Spaces survive); the typed name protects the cookies and logins, which go either way. Risk: moved Spaces' open tabs may not move cleanly (untested); some upstream path may still skip the dialog.

**Decision A2, purge a deleted Profile from the Hub.**
- **When:** 30 days after the trash and once every active paired device has synced past it. `node.purge` is already an operation (`SPEC.md:170`), so the purge itself is no contract change. "Synced past it" needs the Hub to know how far each phone has read, which the protocol does not carry (`deviceSeqs` lists only devices that wrote, `SPEC.md:92`): **adding that is a contract change and needs the owner**. Until then, purge 30 days after the trash plus a fresh sync from every paired phone.
- **`published.json`:** at the moment of deletion remove the URLs and titles of the Profile's dropped pins, keeping only id, parent and a `gone_at` time; drop those entries entirely at the purge (the publisher already forgets ids the Hub no longer has, `publisher.h:99`, `publisher.cc:780`).
- **Restored Profile:** a Profile folder that comes back (Time Machine) with a purged `crescent.profile_id` (`workspace_registry.h:16`) gets new ids for the Profile, its Spaces, folders and pins, because a purge tombstones every removed id for good (`SPEC.md:179`).
- Why: the Trash is never emptied and counts toward the 16 MiB budget (`SPEC.md:201-203`); phones treat a trashed node and a missing node the same (`SyncBridge.swift:241-245`); a plain-text copy of deleted pins contradicts what deleting promises. Risk: an offline phone's changes inside the purged Profile are refused (`TOMBSTONED`); the phone may then show a misleading message (unverified).

**Decision A3, order of work for the desktop agent.** (1) Rows 2, 3 and 7 together: typed name, counts, "Manage…" covered. (2) Row 1: the move-or-delete choice. (3) Clear `published.json` at deletion, then the purge. Row 4 is skipped. Row 6 is skipped for good (Remove stays on the window's own Profile, which keeps the counts exact). Row 5 waits for Prism.

Acceptance, in addition to the checks below: (8) no caller of `DeleteProfileAtPath` except Crescent's; (9) moved Spaces keep their pins and folders and the target Profile shows them after a restart; (10) `published.json` has no URL or title of the deleted Profile right after the delete; (11) a restored folder with a purged id gets new ids and its creates are accepted.

Not verified by the review: Chromium's picker Delete and its other delete paths; whether moving a Space carries its open tabs; the phone's message after a refused command.

## What already matches (read in `chromium/crescent/settings_view.cc`)

- Settings › Profiles exists (section 2, line 1999): a "Your Profiles" list on the left with "N Space(s)" under each name, and the Profile's settings on the right.
- The settings on the right are the Profile's own: every row in that section reads and writes the window's Profile preferences (`prefs = ProfilePrefs()`, line 1969); `kAutoArchiveHours` (`workspace_prefs.h:34`) and `kNewDocumentProvider` (`:35`) are registered per Profile, with no sync flag, so Chrome Sync does not carry them; the search engine comes from that Profile's own search service (`settings_view.cc:1150`, `:1184`); the download folder is Chromium's per-Profile `kDownloadDefaultDirectory` (`:1088`). No row in that section is stored globally. I have **not** run two Profiles with different values; acceptance check 1 does.
- Every row Arc has is there (search engine, Search Settings…, search suggestions, archive after 12 hours / 24 hours / 7 days / 30 days / never, new documents, download location, Privacy and Security, Passwords, Credit Cards, Notifications, Clear Browsing Data). Crescent adds Autofill, Extensions, the AI-overview switches and SafeSearch. Keep those.
- A Profile always keeps one Space (`space_operations.h:86-98`: deleting the last one puts an empty Home Space in its place), and a Space can move to another Profile (`MoveSpaceToProfile`, `space_menu.cc:968`).

## What deleting a Profile does today, traced

"Remove this Profile?" deletes its data, saved passwords, extensions, tabs and Spaces (`settings_view.cc:1447`), and the button calls `webui::DeleteProfileAtPath` (`:1455`).
- Chromium closes the Profile's windows (a page whose "leave this page?" prompt is cancelled cancels the whole delete, upstream `delete_profile_helper.cc`) and **deletes the folder later, on a background thread**; a delete that did not finish is retried at the next start from Local State's list of deleted Profiles. So "the folder is gone" is true after a restart, not at the click.
- Crescent Sync then **trashes the Profile node on the Hub** and its Spaces and pins go with it in one operation (`native/core/sync/publisher.cc:741-785`, `chromium/crescent/phone_sync.cc:307-316`). That only happens while sync is on and the Hub is running (`phone_sync.cc:299`); otherwise it waits, using the list of Profile folders in `profiles.json`.
- **Copies survive outside the Profile folder.** `Crescent Sync/published.json` keeps the deleted pins' URLs and titles in plain JSON, up to 4,096 entries (`publisher.h:49-60,76`; `phone_sync.cc:42,341`), and the Hub's database (`hub.sqlite`) keeps them in its Trash.
- **No Keychain item belongs to one Profile.** All Profiles share one "Crescent Safe Storage" item for the whole browser data folder (`keychain_namespace.h:1-20`). Deleting it on a Profile's removal would break every other Profile, so do not.
- Possible leftovers, unverified: app shims for web apps, and the Profile's folder under `~/Library/Caches/…`.

## Differences, and what to change

| # | Arc | Crescent today | Proposal |
|---|---|---|---|
| 1 | Cannot delete a Profile that still has a Space on it. | Allowed: deletes its data, passwords, extensions, tabs **and Spaces**. | See the first question. In Crescent a Profile always keeps one Space, so Arc's rule cannot be copied as it is. |
| 2 | You must type the Profile's name before Delete is enabled. | One click on "Remove Profile". | Add a text field; Remove stays disabled until the typed text equals the name. Decide the form: a Profile with no name shows as "Profile" (`:1388`), and names can differ in case, spaces or emoji. |
| 3 | The dialog says what goes: cookies, history, preferences, logins, permanently. | Says browsing data, saved passwords, extensions, tabs and Spaces, cannot be undone. | Keep our own words, but name the Profile and say how many Spaces, pins and open tabs go with it. Do not copy Arc's text. For a Profile with no window loaded, counts come from disk (`ReadProfileSpaceCount` exists; counts of passwords and extensions need the Profile loaded). |
| 4 | Clicking a Profile in the list shows its settings in the same window. | Opens a Settings window of that Profile and closes this one (`SwitchProfile`, comment at line 1472). | Low priority. The settings are already per Profile; only the way you get to them differs. |
| 5 | Plus, minus and a rename/edit button in one row under the list. | Text buttons: Choose Profile Icon…, Rename…, Remove…, Add Profile, Manage…. | Cosmetic. Match the row of three icon buttons if the sidebar design (Prism) allows. |
| 6 | The minus button works on the selected row. | "Remove…" works on the window's own Profile; to remove another you first switch to it. | Follows from 4. |
| 7 | One way to delete. | **"Manage…" opens Chromium's own Profile picker (`IDC_MANAGE_CHROME_PROFILES`, `:1434`; the Organization row "Manage Profiles…" at `:1995`), which can delete a Profile with Chromium's own shorter confirmation** (not tested), so the typed name could be bypassed. | The typed name must cover that path too, or the plan must say why not. |

## Acceptance checks (use a scratch `--user-data-dir` and synthetic Profiles; never the owner's browser data; mock the Keychain)

1. Two Profiles with different search engine, archive time, new-document format and download folder. Change one, and the other stays as it was. Restart, and both are still right. Switching Profiles in Settings shows the values of the Profile switched to.
2. Remove is disabled for the wrong case or trailing spaces, and until the exact name is typed; cancelling leaves everything alone. "Manage…" also needs the typed name.
3. A page that cancels "leave this page?" means nothing is deleted.
4. After Remove, and a restart: the Profile folder and its cache folder are absent; Local State's list does not have it; its windows are closed; another Profile is selected; the "Crescent Safe Storage" item **still exists** and another Profile's saved password still decrypts.
5. The Profile's Spaces and pins are on the Hub's Trash and not shown on a paired phone. With the phone offline at the delete, at reconnect its Profile is gone and its website data is absent (run once with a Today tab open in it: see below, the phone keeps it).
6. The last Profile cannot be removed (it already cannot).
7. Once purging lands (question 2), `published.json` has no URL of the deleted Profile.

## Sync and the phone

A phone drops a Profile the desktop removed, and **erases that Profile's cookies and logins on the phone** (owner decision 2026-11-28, because there is no way back on either side; a change in the iOS app, in its own PR, #177). The desktop does not have to do anything for that. One qualification: the phone keeps a Profile that still has a page open, archived, pinned or filed in it (`ios/README.md`; `TabStore.swift` around 1021-1041) until those are gone, and its last Profile always; so "at once" holds for a Profile with nothing left on the phone. A leftover Today tab or Archive entry of a deleted Profile can keep its logins on the phone for as long as it stays; that is a phone question, tracked separately. There is also a possible leak if the app is killed between saving the model and saving the erase list (unverified).

## Decided questions

1. **Deleting a Profile that has Spaces:** decided, A1 above (allow it; offer to move the Spaces; typed name always). The option of refusing until every Space has moved was not taken: it adds steps without adding safety.
2. **Should the publisher purge a deleted Profile's nodes:** decided, A2 above (yes, after 30 days and once every phone has synced past it; the read-position part needs the owner).
