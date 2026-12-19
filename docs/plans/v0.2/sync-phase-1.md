<!-- Copyright 2026 Crescent Authors. MIT License. -->
# v0.2 step 2: the account link and the entry engine (sync phase 1)

Design of 2026-12-13, for `next/v0.2` at 82f16db8. Nothing here is built.
It is PR 1 of section 8 of `research/customization/sync-design.md` ("the sync design" below), split into seven pull requests.
Paths are relative to the repository root. Every `file:line` was read in this checkout. **U** marks what was not verified.

## 0. What this step does

1. It records which account this computer's config folder syncs with, in Local State, and makes theme sync obey it. A second account's sign-in no longer uploads the first account's themes (section 2).
2. It asks one question in Settings › Account when the computer is on another account's Hub. The default keeps the themes with the first account. Moving them is explicit and additive.
3. It lifts the record and plan code out of theme sync so later kinds reuse it. Theme sync behaves as before.
4. It adds the root `.sync-marker`, `config-backups/` and `dev.<id>` records, as tested code that later steps use.
5. It lets a `links.toml` route carry an `id`, the one existing entry kind that has none.

No new kind syncs. A person with one account sees no change, with one exception named in section 9, question 10.

What this step does **not** add: `[sync] customizations`, any record other than `dev.<id>`, `local/`, `{path:…}`, or any file in the data folder.

## 1. Map of the existing code

### 1.1 Theme sync, core (`native/core/sync`)

| What | Where |
| --- | --- |
| Limits: 24 KiB payload, 4000-character parts, 9 parts, 64 themes, 1 MiB, 10 s quiet time | `theme_sync.h:27-36` |
| `ThemeContent`, `ThemePayload`, `ThemeHash`, `ThemeContentProblem` | `theme_sync.h:40-55`, `theme_sync.cc:314-345` |
| Head and part rows: `ReadHead`, `ThemeRecordsFrom`, `ThemePutCommand`, `ThemeDeleteCommand`; actor `theme-sync` | `theme_sync.cc:41`, `:359`, `:520`, `:539`, `:111` |
| `ThemeOpsAllowed`, the joined computer's rule for theme ops | `theme_sync.h:94`, `theme_sync.cc:553-576` |
| `ThemeRecordsAnswer`, `ReadThemeRecords` (the `themeRecords` action's answer) | `theme_sync.cc:432`, `:488` |
| The base entry `ThemeBaseEntry`, `HoldThemeDeletions` | `theme_sync.h:110-129`, `theme_sync.cc:579` |
| The plan: `StepFor`, `PlanThemeSync`, `FinishThemeStep`; mass deletion; limits across themes | `theme_sync.cc:164-310`, `:586`, `:703` |
| The marker `ThemeMarker`, `kThemeMarkerName` (`.sync-marker`), `FormatThemeMarker`, `ParseThemeMarker` | `theme_host.h:22-30`, `theme_host.cc:43-56` |
| The memory `ThemeMemory` (bound to `vault`, `device`, `config_folder`), `WriteThemeMemory`, `ReadThemeMemory` | `theme_host.h:41-56`, `theme_host.cc:58-143` |
| `BindThemeMemory`, `TurnOffThemeMemory`, `ThemesFolderChanged`, `NextThemeMarker`, `PlanThemePass`, `FinishThemePassStep` | `theme_host.cc:163-240` |
| `ThemeQuietTime`, `ThemeRetries`, `AskReplicaForThemes`, standings, `ThemeReasonText` | `theme_host.h:91-156`, `theme_host.cc:242-371` |
| Tests | `test/theme_sync_test.cc` (ctest `crescent_sync_theme`, `CMakeLists.txt:104-107`), `packages/protocol/vectors/theme-records.json` |

### 1.2 Theme sync, browser (`chromium/crescent`)

| What | Where |
| --- | --- |
| `ThemeSyncHost`: `Place`, `Call`, `Options`, `View` | `theme_sync_host.h:38-63` |
| A pass: `Look` → `OnStatus` (takes `vault` and `device`) → `OnRecords` → `PlanOnFiles` → `RunCommands` → `SaveOnFiles` | `theme_sync_host.cc:306-339`, `:371-384`, `:386-399`, `:148-231`, `:407-428`, `:233-244` |
| `LoadMemory`, `SaveMemory`; the call to `BindThemeMemory` | `theme_sync_host.cc:69-84`, `:152` |
| Where this computer stands: `WhereThisComputerStands`, `JoinedHere`, `AskTheVault` | `theme_sync_browser.cc:50-67`, `:42`, `:69-88` |
| The memory file `Crescent Theme Sync.json` in the user data folder | `theme_sync_browser.cc:37`, `:115` |
| `kThemeSyncQaViewSwitch` (`--crescent-theme-sync-qa-view`), `kThemeSyncSwitchName` ("Sync my themes") | `theme_sync_browser.h:19`, `:21` |
| Files: `ReadThemeSnapshot`, `DownloadTheme`, `TakeTheme`, `RemoveTheme`, `ReadThemeMarker`, `WriteThemeMarker` | `theme_sync_files.h:37-63` |
| Backups: `kThemeBackupsFolderName`, `kThemeBackupsKept` (10), `BackupName`, `Stamp`, `ListBackups`, `NewBackupPath`, `DropOldBackups` | `theme_sync_files.h:25-26`, `theme_sync_files.cc:158-226` |
| The smoke: two computers, one the Hub and one joined | `theme_sync_smoke.cc`, `BUILD.gn:1392` (`theme_sync_host` source set at `:1366`) |

### 1.3 The config loader

| What | Where |
| --- | --- |
| `kKnownFiles`: `settings.toml`, `keybindings.toml`, `links.toml`, `commands.jsonc`. A file not listed is never read or written | `native/core/config/loader.h:33` |
| `FileState` (`kMissing`, `kUnreadable` and others kept apart) | `loader.h:93-100` |
| `ThemeSyncReport`, `StatusDocument::theme_sync`, written as `themeSync` | `loader.h:179-203`, `native/core/config/status.cc:155` |
| `[sync] themes` → Local State `crescent.sync.themes`, `SettingScope::kLocalState` | `native/core/config/settings_map.cc:80-81` |
| `links.toml` routes: `site`, `contains`, `space`, `profile`. No `id`; an unknown key ignores the route | `native/core/config/links_map.h:7-13` |
| `commands.jsonc` entries already need an `id` | `native/core/config/commands_map.h:17` |
| `ConfigService`: one per browser; `may_save_themes`; `file_runner()`; `SetThemeSyncReport` | `chromium/crescent/config_service.h:150`, `:222`, `:224` |
| The three-answer file layer of step 1: `ReadOutcome`, `PathKind` (`kInaccessible` is the error answer), `Listing::error`, `ScopedFaults` | `native/core/cli/fs.h:45`, `:55`, `:72-77`, `:29` |
| The browser's reader, `ReadRegularFile`, `ReadOwnRegularFile` (`kAbsent` and `kFailed` apart) | `chromium/crescent/read_regular_file.h:13-21` |

### 1.4 Local State the browser keeps for sync

All in `chromium/crescent/workspace_prefs.h`, registered by `RegisterSetupAndMovePrefs` (`:89-105`).

| Pref | Constant | Line |
| --- | --- | --- |
| `crescent.sync.themes` | `kSyncThemesPref` | `:88` |
| `crescent.account_replicas` (one pairing per account id) | `kAccountReplicasPref` | `:42` |
| `crescent.account_replica`, `_owner`, `_joined` (the legacy pairing) | `kAccountReplicaPref` … | `:33-39` |
| `crescent.hub_owner` (account id of the Hub hosted here; empty for a Hub with no recorded owner) | `kHubOwnerPref` | `:45` |
| `crescent.profile_accounts` (Profile folder → account id; "never the email") | `kProfileAccountsPref` | `:63` |
| `crescent.removed_by_hub`, `crescent.hub_move`, `crescent.hub_installation` | | `:59`, `:56`, `:31` |

No pref records whose themes the config folder holds.

### 1.5 Account and sign-in

| What | Where |
| --- | --- |
| `StoredSession`: `token`, `name`, `email`, `relationship`, `account_id`. Sealed in `<Profile>/Crescent Cloud/session` | `chromium/crescent/cloud_session_store.h:25-34`, `:45` |
| `CloudAccount::AccountId`, `View`, `SignOut`, `SignedInPaths`, `SignedInProfilesShareOneAccount` | `chromium/crescent/cloud_account.h:116`, `:124`, `:148`, `:167`, `:171` |
| Sign-out keeps everything on the computer; signing in again goes back onto the Hub | `cloud_account.h:82-83` |
| `CloudAccount::Forget` closes the pairing with `ReleaseAccount` and keeps it on disk | `chromium/crescent/cloud_account.cc:818-825` |
| One pairing per account; one open at a time. `UseAccountRelationship` closes another account's open pairing first | `chromium/crescent/replica_slots.h:5-23`, `chromium/crescent/desktop_sync_join.h:96-99` |
| The open pairing's account, `account_owner_` (private, set in `UseAccountRelationship`) | `desktop_sync_join.h:204`, `desktop_sync_join.cc:172` |
| `HubOwnerIsAnotherAccount` | `replica_slots.h:195` |
| `MaySignOut`: the Hub computer keeps one Profile signed in | `chromium/crescent/mac_sync_policy.h:106`, text `kHubMacSignOutBlockedText` at `:114` |
| `MacSync::AccountProfile`; `SignedInProfile` gives none when several Profiles are signed in | `chromium/crescent/mac_sync.h:144`, `mac_sync.cc:957-973` |
| Settings › Account: `AccountPage`, `CloudAccountCard`, `ThemeSyncCard`, `SyncAccount` | `chromium/crescent/settings_view.cc:3440-3449`, `:3766-3834`, `:3406-3438`, `:4165` |

### 1.6 The record model and SPEC

| What | Where |
| --- | --- |
| Collections `settings extensions shortcuts routes boosts history devices` | `native/core/sync/model.cc:27` |
| Collection op shape; `scope` is `all` or `phones`, anything else is `INVALID_OP` | `model.cc:575-582` |
| `devices` needs reader version 4 and only a device's own key (`NOT_OWNER`) | `model.cc:276`, `:577-582`, `:835` |
| `kReaderVersion = 4`, `kStateBudget` 16 MiB | `native/core/sync/model.h:65`, `:68` |
| The joined computer's guard `GeneralRefusal`: a command with collection ops is all theme ops or all icon ops | `native/core/sync/desktop_replica.cc:787-801` |
| The `command` action reads `args.command` and ignores other members | `desktop_replica.cc:984-994`, `native/core/sync/desktop.cc:871-874` |
| `status` answers `device` and `vault`; `themeRecords` | `desktop.cc:838-841`, `:893-900`, `desktop_replica.cc:963-977` |
| A device id is 22 characters | `native/core/sync/membership.cc:48-52`, `packages/protocol/SPEC.md:46` |
| `minReaderVersion`: a lower reader stops at the entry | `SPEC.md:65-66`, `:556` (section 12) |
| 6.4 collections: key `^[A-Za-z0-9_.:-]{1,64}$`, value ≤ 4096 bytes | `SPEC.md:187-188` |
| 6.8 state budget | `SPEC.md:204-205` |
| 6.11 theme records | `SPEC.md:285-327` |
| 6.12 site icon records (the number is taken) | `SPEC.md:329` |
| 8.9 a Hub move keeps the vault id | `SPEC.md:464` |
| A SPEC change needs a comment on #65 | `packages/protocol/README.md:27` |

### 1.7 Where the sync design is out of date

| The sync design says | The code says |
| --- | --- |
| Reader version 3, `model.h:60` | 4, `model.h:65` |
| `model.cc:26`, six collections | `model.cc:27`, seven with `devices` |
| The scope rule at `model.cc:466` | `model.cc:580` |
| The guard at `desktop_replica.cc:770` | `:787-801` |
| `themeRecords` at `desktop.cc:786`, `desktop_replica.cc:920` | `:893`, `:973` |
| New SPEC sections 6.12 and 6.13 | 6.12 is site icons. This step added **6.13**; when look records took 6.13 first, computer records became **6.14** (the notes below keep the number they had) |
| `mac_sync_policy.h:103` | `MaySignOut` is at `:106` |

## 2. The gap, verified in the code

The gap exists. It was read from the code and not run.

1. The switch has no owner. `crescent.sync.themes` is Local State, fed from `settings.toml` (`settings_map.cc:81`). It stays on through a sign-out.
2. `WhereThisComputerStands` (`theme_sync_browser.cc:50-67`) says sync is available when a pairing is linked (`JoinedHere`, `:42`) or a Hub is on (`:64`). It never asks whose.
3. `AskTheVault` (`theme_sync_browser.cc:69-88`) posts to whichever pairing `DesktopSyncJoin` has open, or to the Hub.
4. `ThemeSyncHost::OnStatus` (`theme_sync_host.cc:371-384`) takes `vault` and `device` from the answer and goes on.
5. `PlanOnFiles` calls `BindThemeMemory` (`theme_sync_host.cc:152`). For another vault it replaces the memory with an empty one (`theme_host.cc:165-174`).
6. With nothing remembered and no record, `StepFor` ends in `send()` (`theme_sync.cc:308`). With no folder and a live record it downloads (`theme_sync.cc:197`). SPEC 6.11 says the same (`SPEC.md:308-309`).

So: account A turns theme sync on and signs out (`cloud_account.cc:818-825`). Account B signs in and joins its Hub (`desktop_sync_join.h:99`). The next pass uploads A's themes to B's vault and downloads B's themes into the folder. It goes both ways.

The same happens on a Hub computer when its Hub is retired and another account's Hub is made there.

A second, smaller hole: a pass plans from one vault's records and sends its commands later (`theme_sync_host.cc:407-414`). `AskTheVault` picks the open pairing again for each command. If the pairing changes between the plan and the send, a command planned for one vault is queued in another. PR 1 closes this too (section 4.4).

## 3. The data

### 3.1 Local State

One dictionary pref, written whole so that a change is one write (as `crescent.account_replicas` is, `replica_slots_prefs.h:29`).

```
crescent.config_sync = { "v": 1, "owner": { "account": "<account id, or empty>", "vault": "<vault id>" } }
```

- Constant `kConfigSyncPref`, in `workspace_prefs.h`, registered in `RegisterSetupAndMovePrefs` as a dictionary pref with an empty default.
- `account` is the account service's id (`StoredSession::account_id`), never the email. It is empty for a Hub that has no account behind it (`crescent.hub_owner` empty, or the QA enrollment `--crescent-join-hub-qa`).
- `vault` is the vault id as the `status` action answers it. It is never empty in a stored owner.
- Local State must have been read. When its pref store reports anything but `INITIALIZATION_STATUS_SUCCESS` or `..._CREATED_NEW_PREF_STORE` (a fresh install is the second), or is read-only, the link reads as unreadable, never as absent: a store that failed to read may be an empty one that only looks like "no link".
- No stored value at all means "not linked". The raw stored value is read, not the registered default: a value that is not a dictionary reads as unreadable, never as absent (a typed getter answers the default for a wrong type).
- Reading has three answers: **absent** (no stored value), **present** (exactly `v` 1 and an `owner` with two strings and a non-empty `vault`), **unreadable** (anything else: a `v` above 1, a value that is not a dictionary, an empty dictionary, any other member (a `hold` member is one: no build writes it)). Unreadable is never treated as absent: sync pauses and nothing overwrites the pref except the person's own Move.
- The link is of this computer's data folder. It is not in the config folder, so copying dotfiles cannot carry it.
- The write asks for the disk write at once (`CommitPendingWrite`) and checks only that the value reads back in memory. A link lost with a crash reads as absent after the restart; adoption (4.2) then reads the theme memory, which a pass saves before it sends anything and which still names the vault, so another account's vault is judged `kOther` and nothing is sent. A test holds this (`LinkLostWithTheDisk`).
- **The Move's write is checked on the disk, and a write that is not confirmed pauses theme sync for the rest of the run.** The write above is good enough for adoption and for taking over a new vault of the same account: a lost write there leaves an older owner, and the memory still names the vault it was made with. It is not good enough for a Move, whose lost write leaves the old owner on disk while the new party's themes have already been taken into the folder and the memory: after a restart with the old vault open the owner would read as that vault, the memory would rebind to it, and the new party's themes would be sent to it as new. So the Move first saves the notes with no common ground (5.1) and then writes the owner with a reply (`CommitPendingWrite`), reads Local State's file back, and does nothing else until the file holds exactly that owner (`Link::write_durable`). While it waits no pass starts and none goes past the gate (`moving_`), so nothing of the new party is taken in or sent on an owner a restart could read as the old one. Anything other than "the file holds exactly the new owner" (the commit failed, the read-back failed, the store did not start or is read-only, any error) sets `move_unconfirmed_`, in memory only. **Nothing is put back.** An earlier round put the old value back in memory; that was the weak part: with a malformed link and no notes, "nothing to restore" cleared the pref and the next look adopted the new party through the ordinary writer; after a commit that wrote the new owner and a read-back that failed, the old value in memory left the new owner on disk; with a store that reported an error, the restore itself read the store as unreadable and did nothing. What the in-memory value reads as after a failed Move does not matter, because nothing runs on it (4.2). The card says one sentence in place of the question (`kConfigLinkMoveUnconfirmedNote`: `Couldn’t confirm that the change was saved, so theme sync stays paused until Crescent is opened again.`), with no button. The switch still turns off. At the next start the owner on the disk is judged as usual: the old one (the write was lost): the computer is paused as before, with the question; the new one (the write was not lost, only its answer): the Move took effect. Either way nothing of either party moved during the run, and either way nothing can be overwritten or deleted, because **the Move forgets the common ground on disk before the owner is written** (5.1): the notes it left hold no base. The same sentence and the same run-long pause answer a Move whose notes could not be saved (5.1). Tests: `MoveLostWithTheDisk`, `MoveUnconfirmedRunsNothing`, `MoveForgetsTheBaseOnDisk`, `MoveForgetsAHeldMassDeletion`.
- The link is never removed by sign-out, by turning the switch off, or by a failed pass. Only a Move changes its account. If turning the switch off removed it, off-and-on would skip the question.

Nothing else is added to Local State. The memory file `Crescent Theme Sync.json` keeps its format.

### 3.2 The root marker

`<config folder>/.sync-marker`, the same format as `themes/.sync-marker` (`theme_host.cc:43-56`):

```
<32 lower-case hex digits><space><generation, decimal>\n
```

At most 128 bytes. The id names the folder; the generation counts the passes that changed what is remembered.

Reading has four answers, from the file layer of section 8:

| Answer | Means | The engine does |
| --- | --- | --- |
| present | parses | compares with the memory (`ThemesFolderChanged`, `theme_host.cc:197-200`) |
| absent | `ENOENT` or `ENOTDIR`, nothing else | folder changed, if anything is remembered |
| not a marker | a regular file that does not parse | the same as absent |
| error | any other errno, a link, a hard link, not a regular file, over 128 bytes | **unknown**: this pass plans nothing and forgets nothing |

It is renewed (generation + 1) **before** a pass makes its first change to a file in the folder, and the notes are saved with it at once, with the base as it was and the record of the change (`MarkerFirst`, `theme_sync_host.cc`; PR 3, sixth round). A change is a download, a take, a removal, or the put-back of an interrupted take, or a base a finished take or download moves. It is asked for at the last moment: when the callbacks of `DownloadTheme`, `TakeTheme` and `RemoveTheme` are called, everything that can be checked has been and the next thing is the change itself, so a write that fails before that (a folder that cannot be written, a copy that cannot be listed) renews nothing. From then on every save of the notes in that pass carries the new marker, so a copy of the folder made before the pass (the generation before) is always a folder that has changed, and its base is forgotten. If the marker cannot be checked or written the pass ends with the folder problem and `folder_unknown`, before any file is changed, and saves nothing more. If the notes cannot be saved with it the change is not made and is tried again, as any write that cannot be recorded (the marker is then ahead of the notes, which is harmless: a higher generation is not "changed"). Every save of the notes goes through one function that refuses to write a base that differs from the one on the disk unless the marker has been renewed for it in this pass, and renews it first if not (`SaveMemory`; PR 3, seventh round), so a base moved with no file written is not saved at the old marker either.

It is renewed once a pass. A pass that changes no file renews it only for a base moved by an edit it sent (`RenewMarker`, in the final save): the vault took the version, and a restored older copy of the folder must not be read as a local edit of it. A pass that changes nothing renews nothing, so a quiet pass wakes no watcher. Nothing is renewed first while nothing is remembered (a first sync, a first download into an empty base): there is no base for a copy of the folder to be wrongly matched with, and `RenewMarker` makes the marker after the writes as before (section 10). It is never written into a folder swapped in since the plan read it (the marker read must be the one the pass has): the pass then ends with the folder problem. Where the marker the notes need cannot be checked (an error) or written, the notes are not saved: a base in a folder with no marker is forgotten by the next pass, so saving one would turn a later edit on the other computer into a "different theme". The pass says the folder problem, and the next one makes the notes again from what is there. Only a marker that reads as another folder's is "not stamped", and the notes are then saved as they are.

In this step no shipped code path writes the root marker, because no kind is kept in the root yet. The code and its tests ship; step 5 turns it on (question 4). `themes/.sync-marker` stays as it is: a `themes/` folder can be replaced on its own.

### 3.3 `config-backups/`

```
<config folder>/config-backups/<item>/<UTC time>[-n]/<last name of the item>
```

- `<item>` is the item's path in the config folder: a root file (`settings.toml`, `rules.toml`) or one entry of a folder kind (`mods/reader`, `scripts/ci-status`). Never deeper.
- `<UTC time>` is `YYYYMMDD-HHMMSS-mmm`, with `-2`, `-3` for more copies in one millisecond: `BackupName` and `Stamp` (`theme_sync_files.cc:158-184`), moved to a shared file and used by both.
- Example: `config-backups/settings.toml/20261213-101500-123/settings.toml`.
- Kept: the newest 10 of each item. Only folders named exactly as this code names them are counted or removed. The copy just made is never dropped. A listing that ends in an error removes nothing.
- Folders 0700, files 0600 (as `CopyExample` does, `config_service.h:267`).
- A copy is skipped when the newest one holds the same bytes.
- Nothing is copied through a link. If `config-backups` or the item's folder is a link, or the copy fails, the change that needed the copy is not made.
- Never synced, never read by the loader, never sent. Sync deletes nothing there beyond the 10.
- `theme-backups/` is unchanged.

In this step nothing shipped writes here either. The first writers are step 5 (a synced change to a root file) and step 7 (`crescent mods remove`).

### 3.4 `dev.<id>` records (SPEC 6.14, new)

One record for each desktop that has turned a sync switch on, in the `settings` collection.

| | |
| --- | --- |
| Op | `collection.put`, `scope: "all"` |
| Key | `dev.<device id>`: 26 characters, inside `^[A-Za-z0-9_.:-]{1,64}$` |
| Value, exactly these members | `{"v":1, "os":"macos"\|"linux"\|"windows", "name":<1–64 bytes of UTF-8>, "cfg":<1–999>, "on":[…]}` |
| `cfg` | the config sync level this build speaks. 1 = this step |
| `on` | the sync switches on at this computer: distinct strings `^[a-z]{1,16}$`, sorted, at most 8. `"themes"` is the only one this step writes. A reader keeps names it does not know |
| Actor | `{"type":"user","name":"config-sync"}` |
| `minReaderVersion` | **2**. It must never be raised for this record |
| Size | under 200 bytes a row; counted in the state budget like any row |

Rules:

- **Who writes.** A desktop writes only its own key. It writes when the link is in force (section 4.1, "same") and either a sync switch is on, or the vault already holds its record. So a computer that never opted in writes nothing, and one that turned everything off corrects its record to `"on":[]`.
- **When.** At the first pass after the browser starts, when a switch changes, and when the link changes; only when the record would differ from the one the vault has. Never while a command of its own for the key waits.
- **Reading.** Records are untrusted input: any member can write them. A record is used only with exactly this shape, and only when its device is an active member (the `members` of `status`, `desktop_replica.cc:969`). Anything else is ignored. A `v` other than 1 is a later format: ignored and never overwritten.
- **It grants nothing.** It only lets a later Settings say "MacBook Pro has not turned this on" or "needs a newer Crescent".
- **A joined computer** may send exactly one such op, alone in its command, for its own device id. `GeneralRefusal` gains this third case.
- **Deleting.** Nothing deletes these in this step. A revoked device's record is ignored by the reading rule.

This differs from the example in the sync design (7.1), which had `"code":1` and no `on`. `code` has nothing to describe until step 7, and the sentence the design wants ("has not turned this on") needs `on`.

**Why not the `devices` collection.** It needs `minReaderVersion` 4 (`model.cc:276`), and it has a fixed shape (`ValidDeviceRecord`, `model.cc:252-261`).

**The phone.** A phone holds these rows, because every member holds the whole state and its hash covers it. The app never reads them: the only collection key it reads is `snapshots.deleteBefore` (`ios/CrescentMobile/Sync/SyncTree.swift:90`; one search, not a full audit). Three things keep that true:

1. `minReaderVersion` stays 2, so no phone stops at the command (`SPEC.md:65-66`).
2. No new op, collection or scope. A new scope would split old and new replicas (`model.cc:580`).
3. Customizations do not sync to the phone (owner decision), so no later step gives the phone a reason to read them.

### 3.5 Every piece of state this step adds

| State | Where | Written in this step by |
| --- | --- | --- |
| `crescent.config_sync` | Local State | the browser |
| `dev.<id>` | the vault | the browser |
| `.sync-marker` (root) | config folder | tests only |
| `config-backups/` | config folder | tests only |
| `configSync` in `config-status.json` (section 5.4) | data folder, existing file | the browser |

No other file, pref or record. A builder who needs one stops and asks.

## 4. States and transitions

### 4.1 The two parties and the judgement

- The **owner** is the stored link (3.1).
- The **party now** is where a command would go: the vault that answered `status`, and its account. On a joined computer the account is the open pairing's (`DesktopSyncJoin::account_owner_`, through a new read-only accessor). On a Hub computer it is `crescent.hub_owner`.

The judgement asks whose vault would receive the data. It does not ask which Profile is signed in. That keeps it right whatever the Profiles do.

Pure rule, new `native/core/sync/config_link.h`: `JudgeConfigLink(owner, now) -> ConfigLinkState`.

| Owner | Party now | State | Sync |
| --- | --- | --- | --- |
| absent | vault known | `kUnlinked` | may adopt (4.2) |
| any | vault not known (`status` did not answer) | no judgement | nothing runs, as today |
| unreadable | any | `kUnknown` | paused |
| same vault; accounts equal, or either empty | | `kSame` | runs. An empty stored account takes the party's |
| same vault; both accounts set and different | | `kOther` | paused. Should not happen; asked rather than guessed |
| another vault; both accounts set and equal | | `kSameNewVault` | runs. The owner's vault is updated. The memory rebinds, so the first pass deletes nothing |
| another vault; otherwise | | `kOther` | paused, with the question |

"Same account, new vault" is one person whose Hub was made anew. The result is today's behaviour for a fresh vault: everything is added, nothing is deleted (question 12).

### 4.2 Adopting a link

When no owner is stored, the link is made at the first pass where all of these hold:

- `[sync] themes` is on, and the party's vault is known;
- the theme memory was read, and its answer is **absent**, or present with no vault, or present with this vault.

Then `owner = party now`.

- If the memory is present with **another** vault, this computer last synced with that vault. The owner becomes `{account: "", vault: <the memory's vault>}` and the judgement gives `kOther`. Nothing is sent.
- If reading the memory gave an **error**, nothing is adopted and nothing runs. A memory that does not parse in every field is an error as a whole: a vault named in it is never used while another field is wrong. The view says "Themes aren't synced: this computer can't read its sync notes."

The party is read once, from the answer of `status`, and the adoption is made only if the party open after the memory was read is still that one (4.3); otherwise nothing is adopted and the pass ends.

The first account whose vault is in use while the switch is on becomes the owner. The switch lives in a file a person can copy to a new computer, so this is the only definition of "the first to turn it on" the code can check.

**No adoption, and no run, on the strength of a Move that is not confirmed.** Adoption (and the refresh of an owner after `kSameNewVault`) is an ordinary writer of the link, and it must not run while a Move is waiting for the disk (`moving_`) or after one that the disk did not confirm (`move_unconfirmed_`, for the rest of the run). `Gate` and the end of the memory read both say so. The reason this is one rule and not a rollback: after an unconfirmed Move the in-memory link may read as the new owner, the old one, nothing, or something unreadable, depending on the store, and on the disk it may be either owner. Any design that puts a value back has to be right for every one of those, and a restore that fails leaves exactly the wrong value. With the flag, the in-memory value no longer matters: every pass stops at the gate as a pause (the same one as for a link that cannot be read, 4.3), whatever the link reads, and nothing is judged, adopted, written, taken in, saved in the notes or sent until Crescent starts again, when the disk's owner is judged as usual. A pass that is already under way when the Move begins is given up by the Move itself: its flag is set (`Disarm`) and its run number is retired, so none of its late answers is heard and none posts a save of its own notes after the Move's (the notes the Move saves would otherwise be written over with the old base); the check at the end of the memory read is the second guard. The Move's own notes save is a task of the same file sequence, after every task of the pass it retired.

### 4.3 What a pause does

A pass that the judgement pauses (`kOther` or `kUnknown`):

- reads no theme folder and asks for no records;
- sends nothing;
- writes nothing in the config folder;
- disarms deletions (below);
- treats the memory as it does when the switch goes off: `TurnOffThemeMemory` (`theme_host.cc:183-188`), saved. Every paused pass reads the notes on disk (not what is remembered of them) and writes them off again if they do not read as off. The notes are not written over when they cannot be read;
- drops an unanswered "Delete everywhere" or "Bring them back";
- clears the standings, so no theme card says "synced".

The folder was used under another account meanwhile, perhaps by another person. What went missing in that time is not taken for a wish to delete.

**One rule: deletions are armed only inside an unbroken run of owner passes in this process.** The host keeps `deletions_armed_` in memory only. A theme gone from the folder that the memory remembers as synced is deleted in the vault only while the host is armed. It starts disarmed, so a restart always disarms. Each of these disarms it, at the moment the host learns of it:

- a restart (the start state);
- the switch goes off, this computer becomes unavailable (a sign-out, no Hub), or the Hub is held while it moves; seen by a look or by any callback of a pass;
- a pause (`kOther`, `kUnknown`);
- a party that is not the party the last pass was bound to, or is not the stored owner, was seen at all: a look that begins while another account's pairing is open (also one that is open with its Hub offline, so that no vault answers: `PartyNow` reports the open pairing's account), a party that changed between the question and the answer of `status` (the answer is dropped), the browser's own notice that the party changed;
- a pass that ends in any other way than its final save: no answer or a failed one, a refusal, a stop, a problem, an adoption that did not happen, a pass that was cancelled, abandoned or given up for time;
- a pass that reaches its final save but did not plan, ended with a problem (the themes folder or the notes cannot be read or written), or did not try every command.

Each disarm also sets the flag of the pass under way, once it is bound to its party: its file task writes nothing more, and the gate and every callback end it. A pass that has not been bound yet judges the party again anyway (`OnStatus`).

A disarmed host plans its next pass with deletions held on every remembered theme (`HoldThemeDeletions` on the entries, as when the switch comes on): a theme that is missing is downloaded again from the vault, and the vault is told nothing. Only when that pass has completed (it planned, saved its notes, sent what it planned and was not cut short, and nothing disarmed the host meanwhile) is the host armed again, so only the pass after that may send a deletion. It is not armed if a look came while it ran (the folder watcher reported a change after the plan read the folder, perhaps a theme removed): the pass after it holds again. Nothing is kept on disk for this: not in the link, not in the notes. What the person has asked for explicitly is not held: "Delete everywhere" (the ids named in the answer, and answers not yet taken), and a question already asked (the themes of an open "every synced theme is gone" question stay asked, and stay undeleted until answered).

Right after a start, the first completed pass re-arms; a remembered folder that is still inside its ten-second quiet period and is removed before the pass after that compares it comes back once. That is the safe direction. There is no per-theme deletion signal in the browser (a theme is deleted by removing its folder, which the watcher reports), so a folder removed while the host is disarmed, in the window before its first completed pass, comes back once. "Delete everywhere" is the one explicit answer, and it works at once.

A held entry stays held until the theme is in step again (`no_delete` is cleared when the folder, the record and the memory agree). A download that failed therefore does not become a deletion at the next, armed, pass: the theme was not there at the last completed pass.

**One party per pass.** A pass is bound to one party, the vault that answered `status` together with the account behind it, captured once. Every later step (each callback, the adoption, each command) checks that the party now open is still that one. If it changed, the pass ends at once and does nothing more; the next pass judges again. The account and the vault are never combined from different moments. A pass that is not the party's any more records no answer from the vault and sends nothing: it is abandoned (its notes are read again by the next pass) and the host is disarmed. The file sequence is told too: each pass has its own cancellation flag shared with its file task; the browser sets it when the open party changes (the open pairing, the Hub's owner; `PartyMayHaveChanged`), and the host sets the flag of every pass it abandons or gives up for time before it starts another. The task checks it before each write (a download, a removal, a backup move, the marker) and does nothing more once it is set.

**What was done is recorded.** Abandoning or cancelling a pass stops further actions; it never discards the record of what was already done: local writes, the marker that goes with them, and commands the vault acknowledged. The file task saves the notes right after its writes, on its own sequence and before it returns, whether or not the pass is later found stale; the marker they carry was renewed before the first write when anything was remembered (3.2, `MarkerFirst`), and for a first sync into a folder with no marker the task makes it with this save (without that, a first download into a folder with no marker would leave a memory whose folder looks replaced, and the base would be forgotten). A command the vault acknowledged is recorded at once, even if the party changed meanwhile (the command carried the vault it was planned for): each acknowledgement posts a save of the notes to the file sequence, ahead of anything a later pass does there, so a pass that is then abandoned, cancelled or given up for time loses none of it. That save writes only the notes; the marker in them stays the folder's, so the two agree. The final save of a pass that completes renews the marker, if the pass has not already (3.2) and moved the base; a pass that is abandoned with acknowledged commands renews it then, on the file sequence ahead of the next pass (so a first sync into a folder with no marker yet does not leave notes whose folder looks replaced). A pass given up for time has nobody left to do that: its notes are saved, its marker is not, and in a folder that had no marker yet the next pass forgets what the notes remember, which deletes nothing; an edit made here meanwhile is then shown as a different theme from the vault's. If the save fails, deletions are disarmed and the person is told. A cancelled pass sends no further command, even when the party is back by then. A pass whose flag is set before its final save renews no marker there, and saves only what it recorded (in a folder that has no marker yet, a first sync, it writes the marker with the notes, as an abandoned pass does); one whose flag is set during that save still saves the notes, with the marker it just wrote. A callback that finds sync off, unavailable or held disarms, as a look does. The task that pauses saves the notes as off and finishes no interrupted take; the next pass under the owner finishes it before it reads the folder. The task that turns the switch off does put a take that was cut short back (`FinishInterruptedTake`), as before this step: that only restores the folder's own earlier copy from its local backup and removes the half-written files, so nothing of any vault is written, and a half-replaced theme is not left on screen while sync is off.

**A pause cannot be lost.** The switch going off is applied only when the notes were saved as off. A notes file that cannot be read is not marked as applied: the next pass applies the switch again. Because a restart or a switch-off disarms, a lost write of the notes does not matter for deletions.


### 4.4 The vault pin

Every theme command carries the vault it was planned for: the `command` action's arguments gain an optional `"vault"`. `DesktopHub` and `DesktopReplica` refuse a command whose `vault` is not their own with `WRONG_VAULT`, before anything is queued. The check is in the core, on the replica's own sequence, so nothing can change between the check and the queue. The host stops the pass on that answer.

**The flush.** Asking `status` or the records, and a refusal, never send what waits in a joined computer's replica queue: that queue may hold a change planned for another account's vault. A change queued while the Hub was down must still go out when it answers again, so a pass that the judgement lets run (`kSame` or `kSameNewVault`) and that is bound to its party, and whose `status` answer reports something waiting (`core.pending` above 0), sends it as its first step. With nothing waiting, and on the Hub's own computer, there is no flush call at all and the pass goes straight to the records, so a quiet pass makes the calls it always made. The flush is a `flush` call pinned to the pass's vault exactly like a command (`DesktopReplica` `sync` takes the optional `"vault"` and answers `WRONG_VAULT`). The host ends the pass on that answer, or when the party changed. A paused pass never flushes.

**A theme command queued before this PR is not held (known limit, section 10).** The replica sends whatever is queued in an ordinary sync. Commands queued by this build are pinned to the vault they were made for, and a mismatch answers `WRONG_VAULT`. A theme command queued by an older build has no pin, and nothing here can tell which vault it was made for.

### 4.5 Cases

"Sent" means theme records and `dev.` records. Nothing in the table deletes a file or a record unless it says so.

| Case | State | Sent | Deleted | The person sees |
| --- | --- | --- | --- | --- |
| One account, upgrade to this build, theme sync on | adopt → `kSame` | as today, plus one `dev.` record | as today | nothing new |
| Theme sync off, never on | `kUnlinked`, nothing adopted | nothing | nothing | nothing new |
| **Sign out** (joined computer) | no party: sync is unavailable | nothing | nothing | the existing line "To sync themes, turn on your personal Hub, or connect this computer to one." The link and the memory are kept |
| **The same account again** | `kSame` | what changed while signed out, as after any time offline today | nothing in the first pass after the return: the host is disarmed (a sign-out is a disarm), so a theme removed meanwhile comes back from the vault | a theme removed during the sign-out comes back. A deletion made after that first pass is deleted as usual |
| **Another account** signs in and its pairing opens | `kOther` | nothing | nothing | the paused note and one button (section 5) |
| …and the person does nothing, or cancels (**Keep**) | `kOther` stays | nothing | nothing | the same note. Nothing is recorded: Keep is the state, not an answer (question 2) |
| …and the first account's vault is in use again | `kSame` | resumes; the first pass deletes nothing | nothing in that pass (the pause disarmed, and so did any glimpse of the other account) | a theme removed during the pause comes back; one deleted elsewhere meanwhile stays here with "was deleted on another computer" |
| **Move** ("Sync with this account…", confirmed) | owner := party now → `kSame` | every theme here that the new vault has no record of | nothing, here or in either vault | themes of the new account appear here; same-named different themes get the existing "Another computer has a different theme…" line |
| After a Move, the first account comes back | `kOther` | nothing | nothing | the question, the other way round |
| **Hub computer**, owner is its Hub's account | `kSame` | as today | as today | nothing new. It cannot sign out its last Profile (`MaySignOut`) |
| Hub computer, another Profile signs in to another account | `kSame`: the party is still the Hub's | as today | as today | in that Profile's Settings, one line: "This computer’s themes sync with …" (5.2). No button |
| Hub moved away or here (#274) | `kSame`: the vault id stays (SPEC 8.9) | as today | as today | nothing new |
| Hub retired, a new Hub for the same account | `kSameNewVault` | everything here, additively | nothing | nothing new |
| Hub retired, another account's Hub made here | `kOther` | nothing | nothing | the question |
| A Hub with no account (`crescent.hub_owner` empty), vault unchanged | `kSame` | as today | as today | nothing new |
| …and an account later claims that Hub | `kSame`; the owner takes the account id | as today | as today | nothing new |
| **Two Profiles, two accounts**, joined computer | by the open pairing: the owner's → `kSame`; the other's → `kOther`; none open → unavailable | by state | nothing | by state. In the non-owner's Profile, the line of 5.2 |
| The Hub removed this computer; the account was deleted | as sign out | nothing | nothing | the existing notices |
| `themes/` **restored or replaced**: marker absent, not a marker, another id, or a lower generation | `kSame`, memory forgotten for this pass (`PlanThemePass`, `theme_host.cc:211`) | folders with no record | **nothing** | a folder that differs from its record: "Another computer has a different theme…"; equal ones are in step again |
| `themes/.sync-marker` **cannot be read** (error) | unknown | nothing | nothing | "Themes aren't synced: the themes folder is a link, or can't be read." Today this case forgets everything (PR 3 fixes it) |
| The whole config folder restored | as the two rows above | | nothing | |
| Another config folder (`CRESCENT_CONFIG_DIR` changed) | link unchanged; the memory rebinds by folder path | additive | nothing | nothing new if the party is the owner; else the question |
| The pref is unreadable (hand-edited, or written by a newer build) | `kUnknown` | nothing | nothing | 5.3 |
| The pairing changes in the middle of a pass | the command is refused (`WRONG_VAULT`) | nothing | nothing | nothing; the next pass judges again |

Which pairing stays open while two Profiles are signed in to different accounts was not traced end to end (**U**). The judgement does not depend on it.

## 5. The UI in Settings › Account

Everything is in `ThemeSyncCard` (`settings_view.cc:3406-3438`), after the switch row and before the deletion question. It uses the helpers that card already uses: `Note` (`:2564`), `Action` (`:2740`), and a confirm dialog built like `ConfirmReset` (`:3684-3692`, `ui::DialogModel`, `constrained_window::ShowBrowserModal`). No new control.

The wording says "themes", because themes are all that sync in this step. Step 5 changes "themes" to "customizations" in the same strings when `[sync] customizations` exists. Settings strings use the typographic apostrophe, as the file does.

`{first}` is the email of the owner's account. It is known only while a loaded Profile is signed in to that account (`CloudAccount::View().email`); the email is not stored (question 1). `{now}` is the email of the party's account.

### 5.1 Paused, another account or Hub (`kOther`)

The note, by what is known:

| Known | Text |
| --- | --- |
| both emails | `This computer’s themes sync with {first}. It is now on {now}’s Hub, so theme sync is paused: nothing is sent and nothing here is changed.` |
| not `{first}` | `This computer’s themes sync with a different Hub than the one it is on now, so theme sync is paused: nothing is sent and nothing here is changed.` |

The row under it:

| The party has | Row text | Button |
| --- | --- | --- |
| an account | `Add this computer’s themes to {now}’s computers, and theirs to this one.` | `Sync with this account…` |
| no account | `Add this computer’s themes to the computers on this Hub, and theirs to this one.` | `Sync with this Hub…` |

The dialog:

| | With an account | With no account |
| --- | --- | --- |
| Title | `Sync this computer’s themes with {now}?` | `Sync this computer’s themes with this Hub?` |
| Paragraph | `This computer’s themes are added to {now}’s other computers, and that account’s themes are added here. Where both have a theme with the same name, each computer keeps its own. Nothing is deleted. The computers this one synced with before keep their themes, and this computer stops syncing with them.` | the same, with `the other computers on this Hub` and `their themes` |
| Buttons | `Sync`, `Cancel` | the same |

`Cancel` is the default button. `Sync` writes the owner and asks for a pass.

The dialog checks again when `Sync` is pressed, from the place now and not from what the card was drawn from: the switch is on, a Hub or pairing is available and not being moved, the stored link still pauses for the named party and was not written by a newer Crescent, and the party open now is that one, with a vault that is known **and equal to the one named**. If any of these is not so, nothing is written and the card is drawn again. Where the browser cannot tell the vault open now at once (the Hub's own computer, or a pairing whose replica has not named it), the host asks for it first (`status`) and the answer must be the vault the dialog named: a Hub that was retired and replaced under the same account while the dialog was open has the same account and another vault, and an empty vault is not a party (`CheckMove` no longer lets an empty vault stand for any; finding 4 of the third review). A Hub with no account that has stopped is not available, which excludes it. So is a Hub whose stop is under way: it is still `kOn` until the stop has finished, so the browser's place says it is not available while `PhoneSync` is stopping (`ThemeSyncHost::HubPlace`), and a Move pressed in another window meanwhile does not make it the owner. The stored link is read again by `CheckMove` with what kind of unreadable it is: a link that a later Crescent wrote (`v` above 1) is never written over (5.3), even when the card was drawn from a malformed one, which has the button; a malformed one is.

**The Move forgets the common ground first, then writes the owner (3.1).** Before `Link::write_durable` writes the owner, the host gives up the pass under way (its answers are not heard any more, so nothing of it saves its own notes afterwards) and saves the notes on the file sequence with no base and no confirmed deletion (the `mass_held` marks are in the base and go with it), through the notes writer the passes use, reading the notes from the disk. Everything else in them stays (the marker, a take that was cut short, the vault they were made with). Only when that save has succeeded is the owner written. With no common ground nothing can be deleted under ANY owner: a theme on both sides with other content is `DIFFERENT_THEME` (never taken over, never sent over), a theme on one side only is added to the other, and nothing is replaced or removed. So whichever owner the next start finds on the disk (the old one, or the new one whose confirmation never came; the same vault or another), no edit is overwritten and nothing is deleted. This is existing state (the notes file), not new state, so rule 5 holds; the earlier in-memory instruction (`forget_base_`) is gone, and with it the limit that a quit between the owner and the first pass lost it. The notes are not written over when they cannot be read. If the notes cannot be saved (or read), nothing else is written: no owner is attempted, no Move is made, and theme sync stops for the rest of the run with the sentence and the pause of a Move the disk did not confirm (`kNotStored`; `Couldn’t confirm that the change was saved, so theme sync stays paused until Crescent is opened again.`, no button). That sentence was chosen over a plain "Couldn’t save the change, so nothing was moved." with a second try: a disk that cannot take the notes is unlikely to take the owner a moment later, no new card text or state is needed, and the pause is the safe default for a disk that is failing; nothing has changed in the folder, the vaults or the owner. The place, the link and the party are asked again after the notes were saved, before the owner is written. Theme updates for a theme left as `DIFFERENT_THEME` resume only after the person renames one copy or deletes one, as for any `DIFFERENT_THEME`. **The first pass plans only from a pull that was asked after the owner was stored.** A joined computer plans from what it last pulled, and that pull may be a minute old (the browser's freshness window). The cached records of the new party outlive the ten-second quiet time: a theme that the new party deleted or edited before the Move, and that the cached records still show, would make a common ground again, and when the connection returns the deletion would remove this computer's copy (with a backup) and the edit would be taken over it. A copy is as old as the question that fetched it, not as the callback that applied it: a pull asked before the Move whose callback runs after it would otherwise look fresh. So the host keeps the time the Move was confirmed (`moved_at_`, in memory only) and holds the place until the pairing's last finished pull was ASKED after it (`Place::pull_started`, from `MacSync::View::pull_started`, the time `StartRound` asked the Hub); on the Hub's own computer the vault is local and nothing is waited for. While it waits nothing is read, asked, taken in or sent, and the card does not offer the question again. After the pull, a theme the new party deleted stays here (`DELETED_ELSEWHERE`, nothing removed, no backup) and one it edited is left alone on both (`DIFFERENT_THEME`). Tests: `MoveWaitsForAFreshPull`, `MoveJudgesAPullByWhenItWasAsked`.

The switch row stays, and it can always be turned off: a pause never disables or hides it. A switch controlled by a file the browser cannot write is turned off in that file. The standing lines and the deletion question are not shown while paused.

### 5.2 Running, in a Profile signed in to another account (`kSame`)

Shown when this window's Profile is signed in, the owner has an account, and the two differ.

| Known | Text |
| --- | --- |
| `{first}` | `This computer’s themes sync with {first}.` |
| not `{first}` | `This computer’s themes sync with another Crescent account.` |

No button: the Profile's own account has no vault in use on this computer.

### 5.3 Paused, cannot tell (`kUnknown`)

| Cause | Text | Button |
| --- | --- | --- |
| The pref has a `v` above 1 | `Theme sync is paused: this computer’s sync link was written by a newer Crescent.` | none |
| The pref is malformed | the "a different Hub" note of 5.1 | as 5.1 |

### 5.4 `config-status.json`

A new top-level member, listed while a link is stored or a sync switch is on:

```json
"configSync": {
  "link": "same" | "other" | "unknown" | "none",
  "devices": [ { "device": "<id>", "os": "macos", "name": "Mac mini", "cfg": 1, "on": ["themes"] } ]
}
```

`devices` (from PR 6) lists the valid `dev.` records of active members, this computer's included. No account id and no email is written there. While paused, `themeSync.problem` holds the note's first sentence without the email.

### 5.5 Checked against the existing strings

| Existing | Where | Kept |
| --- | --- | --- |
| Header `Theme sync`; switch `Sync my themes` | `settings_view.cc:3417`, `theme_sync_browser.h:21` | unchanged |
| "this computer" for theme sync ("connect this computer to one") | `theme_sync_browser.cc:220` | the new texts say "this computer", not "this Mac" |
| `Delete everywhere` / `Bring them back`: sentence case on this card | `settings_view.cc:3429-3430` | the new buttons are sentence case |
| A trailing `…` on a button that opens something (`Manage Profile…`) | `settings_view.cc:3448` | `Sync with this account…` |
| `Rename one folder to sync both.` | `theme_host.cc:363` | the dialog's "each computer keeps its own" matches it |
| The footnote "With this on, your own themes are the same on your computers…" | `settings_view.cc:3435-3437` | unchanged |

For screenshots, `--crescent-theme-sync-qa-view` gains two entries: `@link=other:<first>:<now>` and `@link=unknown`. Either part may be empty. Its buttons still change nothing.

## 6. The shared record-and-plan code

### 6.1 What moves

New `native/core/sync/record_sync.{h,cc}` and `record_host.{h,cc}`. They hold everything in `theme_sync.cc` and `theme_host.cc` that does not know what a theme is.

A kind is described by plain data:

```cpp
struct RecordKind {
  const char* collection;        // "settings"
  const char* prefix;            // "theme."
  const char* actor;             // "theme-sync"
  int64_t version;               // 1
  size_t max_payload_bytes;      // 24 KiB
  size_t part_chars, max_parts;  // 4000, 9
  size_t max_live;               // records in the vault
  size_t max_live_bytes;         // their payloads together
  size_t max_local;              // entries on one computer
  bool (*id_ok)(std::string_view id);
  // Why a payload cannot travel, or empty. Run before sending and on what is received.
  std::string (*payload_problem)(std::string_view payload);
};
```

The engine works on a payload (a string) and its hash. It never looks inside.

| Generic | Lifted from |
| --- | --- |
| `Record`, `RecordsFrom`, `RecordPutCommand`, `RecordDeleteCommand`, `RecordOpsAllowed` | `ThemeRecord`, `ThemeRecordsFrom`, `ThemePutCommand`, `ThemeDeleteCommand`, `ThemeOpsAllowed` |
| `RecordsAnswer`, `ReadRecords` | `ThemeRecordsAnswer`, `ReadThemeRecords` |
| `RecordEntry` (`held`, `loads`, `gone`, `payload`, `problem`) | `ThemeFolder` |
| `RecordBaseEntry`, `RecordBase`, `HoldRecordDeletions` | `ThemeBaseEntry`, `ThemeBase`, `HoldThemeDeletions` |
| `RecordStep`, `PlanRecordSync`, `FinishRecordStep` | `ThemeStep`, `PlanThemeSync`, `FinishThemeStep` |
| `RecordMarker`, `FormatRecordMarker`, `ParseRecordMarker`, `FolderChanged`, `NextMarker` | the marker functions of `theme_host` |
| `BindRecordMemory`, `TurnOffRecordMemory`, `PlanRecordPass`, `FinishRecordPassStep` | the memory functions of `theme_host` |
| `RecordQuietTime`, `RecordRetries`, standings | `ThemeQuietTime`, `ThemeRetries`, `ThemeStanding` |

### 6.2 What stays

- Every name in `theme_sync.h` and `theme_host.h` stays, with the same signature, as a thin call into the engine. `theme_sync_test.cc`, the browser code and the smoke are not edited by the lift.
- `ThemeContent`, `ThemePayload`, `SyncableThemeId`, `ThemeContentProblem`, `ThemeReasonText` stay theme code.
- `WriteThemeMemory` and `ReadThemeMemory` keep their JSON byte for byte. A changed memory format would read as "nothing remembered", and an edited theme would then show as "a different theme" after the upgrade.
- The browser host `ThemeSyncHost` and `theme_sync_files` stay theme code. The later kinds are entries inside one file, which is another file adapter. The host is generalised in step 5, when there is a second kind to shape it (question 5).

### 6.3 What the lift must not change

The lift is correct when all of these pass with **no edit** to the tests or vectors: `crescent_sync_theme`, `crescent_sync_vectors` (`theme-records.json`), `crescent_desktop_replica`, `crescent_sync_two_desktop`, `sync_theme_smoke` (a `portable_cpp` target at `BUILD.gn:1352`, built by the `--target` `sync_core_smokes`), and the `--target` `theme_sync_smoke`.

## 7. The pull requests

In order. Each is a branch `v0.2/<name>` into `next/v0.2`. PR 7 depends on nothing and can be built beside any other. PR 6 needs PR 1 only.

Every core test is a ctest target under `cmake -DCRESCENT_CORE_ONLY=ON`. A new core test also gets a `portable_cpp` twin in `chromium/crescent/BUILD.gn` and a place in the group `sync_core_smokes` (`BUILD.gn:1514`), so it is compiled with Chromium's flags. A new standalone Chromium target is added to the `--target` choices in `tools/build-chromium.py:17`.

### PR 1. `v0.2/sync-link-gate`: the link closes the gap

- New `native/core/sync/config_link.{h,cc}`: `ConfigParty`, `ConfigOwner`, `ConfigLinkState`, `JudgeConfigLink`, `AdoptedOwner`.
- The `command` action takes `"vault"` and answers `WRONG_VAULT` (`desktop.cc`, `desktop_replica.cc`). Theme commands carry it.
- `kConfigSyncPref`; new `chromium/crescent/config_link_prefs.h` (read and write of the dictionary, three answers), in the style of `replica_slots_prefs.h`.
- `DesktopSyncJoin::open_account()`.
- `ThemeSyncHost`: `Options::link`, called after `OnStatus` and after the memory is loaded; the pause of 4.3; `View::link`.
- Settings: the note of 5.1 without its button. PR 2 adds the button.
- Size: about 700 lines with tests.

| Tests | |
| --- | --- |
| Core | New `test/config_link_test.cc` (`crescent_sync_config_link`): every row of 4.1 and 4.2, each with empty and set accounts. In `desktop_test.cc` and `desktop_replica_test.cc`: a command with the right vault, a wrong one, and none |
| Chromium | Extend `theme_sync_smoke` with a second Hub (another vault) and a link callback: upgrade adoption; the gap scenario of section 2, asserting the second vault's `themeRecords` stay empty and the folder's bytes are unchanged; the pause saved as off; resume deletes nothing; `kSameNewVault`; the pairing changed between plan and send. Extend `cloud_account_smoke` with the pref's three answers |
| Fault injection | The memory read fails at adoption: nothing adopted, nothing sent. The pref write fails: no pass runs as `kSame` on an owner that was not stored |
| Mutation | Remove the gate: the gap scenario must fail. Remove the vault pin: the mid-pass scenario must fail |
| Live | Section 7.8, L1, L2, L4 |

### PR 2. `v0.2/sync-link-question`: the question

- The button, the dialog and the line of 5.2 and 5.3. The texts live in a new pure header `chromium/crescent/config_link_text.h`, chosen by one function from (state, first email known, party has an account).
- The Move: check the party again, write the owner, ask for a pass.
- `configSync.link` in `config-status.json` (`StatusDocument`, `status.cc`).
- `docs/manual/themes.md` ("Sync your themes") and `docs/manual/config-folder.md`: one paragraph each.
- The two QA view entries of 5.5.
- Size: about 600 lines.

| Tests | |
| --- | --- |
| Core | `crescent_config_loader`: the new member, present and absent |
| Chromium | New target `config_link_smoke`: every text variant, exact strings; the Move with a party that changed under the dialog writes nothing; the unconfirmed sentence. `theme_sync_smoke`: after a Move, the union of both sides' themes, a same-named different theme left alone on both, zero deletions and zero backups made; then the first vault again gives the question the other way. A Move the disk does not confirm, whatever the store then holds in memory (the new owner, the old, nothing, unreadable; a malformed link with no notes; a write that landed after all): no pass runs, nothing is adopted, asked, taken in or sent, both vaults and the folder are unchanged, and the next start judges the disk (`MoveUnconfirmedRunsNothing`). A theme the new party deleted or edited before the Move, with the old pull still cached: nothing is planned until a fresh pull, then nothing is removed or replaced (`MoveWaitsForAFreshPull`); a pull that was asked before the Move and whose callback ran after it is old (`MoveJudgesAPullByWhenItWasAsked`). The notes forget the common ground before the owner is written, so an owner that lands on the disk without its confirmation, or a restart in between, overwrites and deletes nothing: an edit here and an edit in the vault in the same pause (`MoveForgetsTheBaseOnDisk`), and an unanswered mass-deletion question with a folder restored during the pause and notes still saying on (`MoveForgetsAHeldMassDeletion`); notes that cannot be saved make no Move and write nothing else; `NoCommonGround` in `theme_sync_test` walks every folder and record combination with an empty base and finds no removal, no deletion, no replaced folder. B/V1 named, B/V2 open under the same account: nothing is written, on the Hub's own computer and on a pairing that cannot name its vault (`MoveNamesTheVaultOpenNow`, `config_link_test`). A Local State store that reports an initialization failure is never written (`file_settings_smoke`, `ConfigLinkMayBeWritten`). A Hub that is stopping is no party. A newer link is never written over (`config_link_test`, `MoveDoesNotWriteOverANewerLink`) |
| Live | L3, L5, with screenshots of each card and the dialog |

### PR 3. `v0.2/sync-fs-answers`: file answers that are never guessed

- Move `native/core/cli/fs.{h,cc}` to `native/core/fs/` (namespace `crescent::fs`) with no change of behaviour, and give the browser a `portable_cpp` target for it (question 6). `native/core/cli/test/cli_test.cc` (ctest `crescent_cli`) passes unedited apart from the namespace.
- Theme sync's two confirmed sites where an error reads as absent:
  1. `ReadThemeMarker` (`theme_sync_files.cc:350-354`): any failure is "no marker", so a read error forgets every remembered theme. It becomes the four answers of 3.2.
  2. `LoadMemory` (`theme_sync_host.cc:69-76`): any failure is "no memory", and the next `SaveMemory` writes a new file over one that only failed to read. It becomes: absent → none; present and whole → that; present and not a memory → none; error → the pass ends with a problem and nothing is written. (PR 1 already makes a memory that does not parse in every field an error for the adoption and for the pause, review round 1 finding 5; PR 3 does it for a normal pass.)
  3. `read_regular_file.cc:62` on Windows maps every failure of the metadata call to "absent". It must give the same four answers as the POSIX path (not found is absent; anything else is a failure), so that a file that cannot be asked about is never read as not there. (Review round 1 of PR 1, finding 5c.)
- An audit of the other questions `theme_sync_files.cc` asks (`Anything` at `:50`, `base::PathExists`, `base::DirectoryExists`, `base::IsLink`, `FileEnumerator` in `ListBackups` at `:194`). Each is listed in the PR as "three answers already", "fixed", or "safe because …".
- Size: about 500 lines beyond the move.

| Tests | |
| --- | --- |
| Core | The moved layer's own tests (already in `crescent_cli`) |
| Chromium | `theme_sync_smoke` with the fault hook: `EACCES` and `EIO` on the marker read, on the memory read, and on a listing of `theme-backups/<id>`. Each asserts the memory file's bytes, the marker's bytes and every theme folder are unchanged, and nothing is sent |
| Mutation | Put the old `ReadThemeMarker` back: the marker fault test must fail |
| Live | L1 again; then make `Crescent Theme Sync.json` unreadable (`chmod 000`), restart, check nothing is sent and the file is not replaced, restore it, check sync resumes with nothing forgotten |

#### PR 3 as built (2026-12-14)

What is in the branch, and where it differs from the plan above:

- **The move.** `native/core/cli/fs.{h,cc}` is `native/core/fs/fs.{h,cc}`, namespace `crescent::fs`; CMake builds it as `crescent_fs_core` (the command-line tool links it) and `chromium/crescent/BUILD.gn` as `fs_core` (non-Windows), which `cli_core` and `theme_sync_host` use. `tools/overlay_files.py` stages the folder (`PORTABLE_DIRECTORIES`). `cli_test.cc` changed only in names: the layer's functions are `crescent::fs::`, its `fs` alias of `std::filesystem` moved inside the anonymous namespace (outside it, `using namespace crescent` made `fs` ambiguous) and the two uses in `main` spell `std::filesystem`. The tool's sources say `using namespace crescent::fs` inside `crescent::cli`.
- **Two additions to the layer** (nothing existing changed): `ReadOwnRegularFile` (a link at the end fails with ELOOP, which is an error and never absent; a file with more than one name is `kNotRegular`) and `KindOf(..., unsigned long* hard_links)`. Both are tested in `native/core/fs/test/fs_test.cc` (ctest `crescent_fs`, GN twin `fs_smoke`).
- **The marker** is read through `ReadOwnRegularFile` with the four answers of 3.2 (`ThemeMarkerRead`): link, hard link, not a regular file, over 128 bytes and any other errno are errors. `PlanOnFiles` reads it first, right after the notes; an error ends the pass with `kFolderProblem` before the notes are bound, a take is finished, a leftover is swept or anything is planned, and the pass is marked `folder_unknown` so that the switch-off it did not apply is applied by the next one (as for unreadable notes). `ReadThemeSnapshot` returns an unusable snapshot on an error as well. The three places that compared the marker with the plan's (`RecordProgress`, `SaveOnFiles`, and `FinishTakes`) never write on an unreadable one (`ThemeMarkerIs`; round 3 replaced it with `RenewMarker`, which also stops the notes).
- **The notes.** After PR 1 and PR 2 `LoadMemory` already ended the pass with a problem on an error and on a file that is not a whole memory (finding 5 of PR 1's review: the plan's "present and not a memory → none" would let the next save write over it, so it is not done). What PR 3 does is exactness: the read goes through the layer (`ReadNotes`), only ENOENT and ENOTDIR are absent, and a test makes the file fail.
- **Windows.** `ReadRegularFile`'s Windows branch asks `GetFileAttributesExW`: `ERROR_FILE_NOT_FOUND` and `ERROR_PATH_NOT_FOUND` are absent (the two codes `ReadOwnRegularFile` uses), anything else a failure. The file layer is POSIX only, so `theme_sync_files.cc` answers "cannot tell" to every question when it is not POSIX and sync does nothing there (design question 6: the Windows half comes later). **Not compiled** (no Windows build in this checkout).

The audit. "Before" are the lines of `87a01227`. Every file question of `theme_sync_files.cc`, then the ones of the host, then the reader:

| Site (before) | Question | Result |
| --- | --- | --- |
| `Anything` `:50`, used by `HasStaged` `:53`, `NewBackupPath` `:210`, `DownloadTheme` `:362` `:369` `:371`, `RemoveTheme` `:473` | `PathExists \|\| IsLink`: an error was "not there" | **fixed**: `Present` (an error counts as there, so a name is not taken, a folder is not taken to be gone); `DownloadTheme` answers `kFailed` for an error, `kChanged` for something there. A staged file is its own question, round 2: `StagedIn` has three answers (none, some, cannot tell), and "cannot tell" holds the theme and keeps a recorded take, where `Present` made it "some" and rolled the old copy back over the person's later edit |
| `CreateThemeFile` `:72`, `CreateThemeDirectory` `:80` (not POSIX) | `!PathExists && write` | **fixed**: refuse (the Windows half comes later); POSIX uses `O_EXCL` and `mkdir`, which are their own answer |
| `UsableConfigFolder` `:86` | `IsLink`: an error was "not a link" | **fixed**: a link or an error is unusable (`LinkOrUnknown`) |
| `FactsOf` `:93` | `Lstat` failing was "not there" | **fixed**: an error is there and not plain, so the theme is held; the hard-link count comes with the same look |
| `ReadThemeFolder` `:115` | `IsLink` | **fixed**: `LinkOrUnknown` holds the folder |
| `ReadThemeFolder` `:121` | `ReadRegularFile` of the theme's files | three answers already (`kAbsent` and `kFailed` apart, `read_regular_file.h`); an outcome other than ok or absent holds the theme. Round 2: read through the file layer (`ReadThemeFile`), so a test can fail it, and a look or a read that fails also sets `ThemeFolder::unlooked` (the plan's hold, below) |
| `VersionNow` `:146` | `DirectoryExists` | **fixed**: only a folder is looked into (`Look`); anything else gives no version, so nothing is touched |
| `BackupsOf` `:190` | `IsLink` twice | **fixed**: `LinkOrUnknown` |
| `ListBackups` `:194` (and `NewBackupPath`, `DropOldBackups`, `KeepCopy`, `RemoveTheme`) | `FileEnumerator`, which swallows errors, and `IsLink` | **fixed**: `fs::ListEntries`; an error, or an entry named as a backup that cannot be looked at, is none (not an empty list). `NewBackupPath` and `KeepCopy` give no path, `DropOldBackups` removes nothing, `RemoveTheme` moves nothing |
| `SameTree` `:248` | recursive `FileEnumerator`: two listings that failed were two empty ones, "the same", and the newest copy or the copy just made was deleted | **fixed**: `ListTree` through the layer; anything it cannot tell, or a link, or a file with two names, is "not the same". **Round 2**: the bytes were still compared with `base::ContentsEqual`, which on libc++ reads an `EIO` as the end of the file, so two different trees compared equal and the older copy was deleted. Now `fs::CompareRegularFiles`: every read checked, to the end of both files; an error, a file that is not regular, or one over 256 MiB is "not the same". **Round 3**: three answers (`Same`: same, different, not known), because "not the same" was also what "could not be finished" gave, and the retention then dropped the oldest copy for what may have been a repeat (below) |
| `PutBack` `:279` | `ReadRegularFile` | three answers already; any outcome but "ok and equal" writes the planned bytes, so a wrong answer only costs a write. Round 2: through the layer, and the bytes it writes are those of the one read `TakeTheme` made (below) |
| `IsOldStaging` `:294` `:295` | `IsLink`, `GetFileInfo`, `FileEnumerator` | **fixed**: a folder by `Look`, its files by `fs::ListEntries`; an error is "not a leftover" |
| `ReadThemeSnapshot` `:312` `:313` `:317` | `IsLink`, `PathExists` (an error was **"no themes folder"**, `kMissing`), `DirectoryExists` | **fixed**: one look; only ENOENT and ENOTDIR are `kMissing`; a link, a file, an error: unusable |
| `ReadThemeSnapshot` `:319` | `ListThemeFolders` (`theme_files.cc`, also the loader's: a failed `readdir` or an entry that cannot be looked at was one folder fewer) | **fixed here**: `fs::ListFolders` (same limit, same order); an error is unusable. `ListThemeFolders` itself is not changed: it is outside this file and answers the loader. **Round 2**: a listing that is cut short (more than 1,024 entries) is unusable too, as `ListThemeFolders`'s `cut_short` made it before; the first pass of this branch planned from it, and with other entries ahead of the theme folders it saw none |
| `ReadThemeSnapshot` `:343` | `IsLink \|\| PathExists` of a remembered theme not in the list | **fixed**: `Present` (an error holds the theme) |
| `ReadThemeMarker` `:350` | any failure was "no marker", which forgot every remembered theme | **fixed**: the four answers |
| `DownloadTheme` `:359` `:360` | `IsLink`, `DirectoryExists` | **fixed**: one look: a folder, or absent (made), anything else `kFailed` |
| `TakeTheme` `:379` | `IsLink(themes)`; the version (`VersionNow`) and the theme's content (`ReadThemeFolder`) were two reads | **fixed**; **round 2**: one read. The second could fail where the first did not (`EIO` on `crescent.toml`), and the copy made of what it saw was incomplete, replaced the original, and a failed replacement was "put back" by deleting the file whose content had been recorded as absent. The one read is the version compared with the plan's, the copy, and the put-back; a theme that is held, has a new file waiting or cannot be read whole is `kChanged` and nothing is copied or replaced |
| `FinishInterruptedTake` `:420` | `IsLink`, `DirectoryExists`: an error read as "gone", and the recorded take was dropped | **fixed**: an error is "not finished", the take stays recorded and is tried again; round 2: so is a look at a new file that fails (above), before and after the leftovers are removed |
| `SweepThemeLeftovers` `:440` `:442` `:447` | `IsLink`, `FileEnumerator`, `IsLink` | **fixed**: a listing that fails sweeps nothing; a theme's folder must be a folder |
| `RemoveTheme` `:460` `:463` `:473` | `IsLink`, `ListBackups`, `Anything` | **fixed** (above). **Round 2**: the move was `base::Move`, which when the rename fails (another file system) copies the folder and deletes the original, with an enumerator that ignores a failed listing or stat, so a file could be lost. Now `RenamePlain` (`fs::Rename`, `rename(2)` and nothing else) for every move of a theme folder, a backup or a theme file in this file (`RemoveTheme`, `DownloadTheme`, `TakeTheme`, `PutBack`); a rename that fails is a write that failed, the folder is where it was and nothing was made, so the "copied whole but not removed" branch is gone |
| `WriteThemeMarker` `:488` | `IsLink`, `DirectoryExists` | safe before (a wrong answer only made the write refuse); now one look, as the others |
| `theme_sync_host.cc` `LoadMemory` `:69` | `ReadRegularFile` of the notes | three answers already (PR 2); now through the layer so a test can fail it |
| `FinishTakes` `:170`, `RecordProgress` `:134`, `SaveOnFiles` `:346` | `ReadThemeMarker` as an optional | **fixed**: the four answers; an error ends the pass before, or never equals the plan's marker. **Round 2**: `FinishTakes` answered an error with the set of the recorded takes, which with none is the empty set that means success, and the pass swept and went on to plan; it now answers none (`std::optional`), and `PlanOnFiles` ends the pass with `kFolderProblem` and `folder_unknown`, as for the first read of the marker |
| `theme_sync_host.cc` `SaveMemory`, `RecordProgress`, `RecordSentOnFiles`, `RecordAbandonedOnFiles` (round 2) | a pass whose notes could not be read (`memory_error`) holds the host's older copy, or nothing | **fixed**: such a pass never saves the notes or renews a marker, in any path. Before: a pass given up for time makes the host forget that it read the notes (`loaded_`) and keep its copy; the next pass's read failed; the switch went off before `OnPlanned`; `AbandonPass` posted `RecordAbandonedOnFiles`, which turned the stale copy off and saved it over the newer notes on disk |
| `read_regular_file.cc` `:62` (Windows) | every failure of the metadata call was "absent" | **fixed**: the same answers as the POSIX path |
| `read_regular_file.cc` POSIX, `ReadOwnRegularFile` | | three answers already |

Not audited line by line: `theme_files.cc` beyond `ListThemeFolders`, the Windows branches that nothing compiles here, and the host's other writers (`WriteFileAtomically` makes its own answer).

Tests: `theme_sync_smoke` `FileAnswers` (ten runs): `EACCES` and `EIO` on the marker (`open`, `read`), on the notes (`open`, `read`), on a listing of `theme-backups/harbor` (`opendir`, `readdir`), on a look at `themes/` (`lstat`) and on a look at one theme's folder (`stat`). Each asserts: nothing is sent from the computer that cannot tell, the marker's bytes and every theme folder are as they were, nothing is removed, replaced or copied, the vault is unchanged; the notes' bytes are the same (marker, notes and backups cases; in the two folder cases the passes after the first one are held, which writes only a `no_delete` mark, so what is remembered of each theme is compared); the problem is said. Then the call works again and sync goes on: the edit is sent or taken, the folder has the same marker, no theme was deleted, the notes still remember each theme.

Mutations (to be run once by the one who builds Chromium; none could be run here): (1) put the old `ReadThemeMarker` back (`ReadRegularFile(...) != kOk` gives no marker): the marker runs of `FileAnswers` fail (the fault is not seen, so the edit is sent; with the fault seen, the marker is replaced); (2) `ReadNotes` gives `kAbsent` for `kFailed`: the notes runs fail (the notes are written over, the edit is sent); (3) `ListBackups` gives what it listed instead of none on an error: the backups runs fail (the take goes on with no copy kept); (4) `ReadThemeSnapshot` takes a look that fails for "not there" (`kMissing`): the `themes/` runs fail (the memory is forgotten and rewritten); (5) `ReadThemeSnapshot` lists with `ListThemeFolders` again: the theme-folder runs fail (the theme is deleted in the vault). `FinishInterruptedTake`, `Present` for a staged file and the sweep had no fault test in the first round; `SameTree` and the staged file have one now (round 2, below). The sweep has none.

#### PR 3, second round (the review of `76a83c66`)

Nine findings, two minor, the fault-test coverage and the suite list. What changed, in the order of the review:

1. **`TakeTheme` reads the theme once** (above). A held or unreadable read of the theme stops the take: nothing is backed up, nothing replaced, `kChanged`.
2. **A remembered theme that could not be looked at holds every removal.** `ThemeFolder::unlooked` (set by the files layer when a look at the folder or one of its files, a read of one, or a look at a new file got an error and not "not there", and for a remembered theme whose name could not be looked at) says that whether it is there is not known. `held` alone does not say it (a changed folder, a link, a hard link are held and are there), so the plan did not count such a theme as going and the count that decides whether to ask "delete everything?" came out one short: two remembered themes removed, one look failed, and the other's removal went after the quiet time with no question. `PlanThemeSync` now leaves every tombstone with the reason `HELD` while any remembered theme is `unlooked`; what is remembered is unchanged, and when both can be looked at the question is asked. This is the plan's rule, in `native/core/sync/theme_sync.cc`, with a core test (`theme_sync_test`, `UnlookedThemes`).
3. **A move is a rename.** `fs::Rename` (and `RenamePlain` in the files) for every move in `theme_sync_files.cc`; `base::Move` and `base::ReplaceFile` are gone from it.
4. **Notes that were not read are never saved**, in the abandon, the sent-record and the final path (`SaveMemory` itself refuses, and `RecordProgress`, `RecordSentOnFiles` and `RecordAbandonedOnFiles` return first). The switch that went off is applied by a later pass that reads them (`offs_applied_` stays behind, as for any pass that could not read them).
5. **A new file that cannot be looked at is "cannot tell"**, not "there": `StagedIn` has three answers; the theme is held and the recorded take stays, to be tried again.
6. **`FinishTakes` returns the error distinctly** (above).
7. **`SameTree` compares bytes through the layer** (above).
8. **A cut-short listing of `themes/` is unusable** (above).
9. **Every `FileAnswers` run reads under the fault and asserts it was met** (`fault.fired`): the notes run restarts the host under the hook, because a host that has the notes loaded does not read them again (`LoadMemory` returns early).
10. **The backups run has copies there first** and fails the listing after its first name (`readdir`, the second call), not at an empty start.
11. **`tools/chromium-sync-core-smoke.py` runs `fs_smoke`** where there is POSIX, as `chromium/crescent/BUILD.gn` builds it (the last line of `fs_test` is now `N checks, 0 failures`, the form the script reads). The script has no test of its own.

New fault tests: in `theme_sync_smoke` (POSIX, `FaultOn` makes the n-th call of one operation on one path fail) `TakeNeedsTheWholeTheme`, `MovesAreRenames`, `UnknownLeftoverIsNotRolledBack`, `SameCopiesNeedEveryByte`, `CutShortListIsUnusable`, `UnlookedThemeHoldsRemovalsBack`, `MarkerFailingWhileFinishingEndsThePass`, `AbandonedPassNeverSavesNotesItCouldNotRead`, and the two changed `FileAnswers` runs; in `native/core/fs/test/fs_test.cc` `CompareRegularFiles` (a read that fails on the second chunk is an error, not the end) and `Rename`; in `native/core/sync/test/theme_sync_test.cc` the plan's hold.

Mutations of round 2 (core ones were run; the Chromium ones could not be, since this round did not compile Chromium):

| Undo | Fails |
| --- | --- |
| `fs.cc` `ReadFully`: `break` where a failed read says `return -1` | `crescent_fs`: "compare: a read that fails is an error" (run) |
| `theme_sync.cc`: `if (false) leave(&step, "HELD")` in place of the tombstone hold | `crescent_sync_theme` `UnlookedThemes`, three checks (run) |
| `TakeTheme`: read with `VersionNow(...)` and then `ReadThemeFolder(...)` again, and no check of `before.folder.held` | `TakeNeedsTheWholeTheme`: "the theme is read once", "the copy kept is the whole theme" and "the theme is back as it was" |
| `RemoveTheme`: `base::Move(folder, backup)` for `RenamePlain` | `MovesAreRenames`: "a folder that cannot be renamed is not removed" |
| `StagedIn` answers `kSome` for `kUnknown` (the old `HasStaged` on `Present`) | `UnknownLeftoverIsNotRolledBack`: the edit is replaced by the old copy |
| `SameTree`: `base::ContentsEqual` for `fs::CompareRegularFiles` | `SameCopiesNeedEveryByte`: one copy is left where two stay |
| `ReadThemeSnapshot`: no `|| listing.cut_short` | `CutShortListIsUnusable` |
| `PlanOnFiles`: `FinishTakes` back to a set, an error as "nothing unfinished" | `MarkerFailingWhileFinishingEndsThePass`: the leftover is swept |
| Remove all three guards the abandon path goes through: the return of `RecordAbandonedOnFiles`, the return of `RecordProgress` and `SaveMemory`'s own (round 3 names them in one line: `NotesStay` returns `pass.folder_unknown` alone). Any one left in place keeps the notes from being written, so removing the first alone could not fail the test: `RecordProgress`' own return and `SaveMemory`'s are reached next | `AbandonedPassNeverSavesNotesItCouldNotRead` |
| `FileAnswers`: the notes run without `a.Restart()` | "the fault was met" |

#### PR 3, third round (the review of `2af6220f`)

Seven findings in the production code and five in the smoke test. Each was checked against the code first; all seven stand.

1. **An unlooked theme is never "back"** (`theme_sync.cc`). Two remembered themes removed, the question pending; one comes back and the look at the other fails: its placeholder is `unlooked`, not `gone`, so `StepFor` cleared its `mass_held` as if it had come back, and when the error went the deletion left with no question. `StepFor` clears `mass_held` only for a folder that is neither `gone` nor `unlooked`; an unlooked theme keeps every question and hold as they were. Core test `UnlookedThemes` (the question stays asked, and a theme still missing afterwards is `MASS_DELETE_HELD`).
2. **`held` and `unlooked` come from one look** (`ReadThemeFolder`). They came from two `lstat`s of the folder; one could fail and the other not, giving "held without unlooked" (another theme's removal let through) or "unlooked without held" (the theme taken, sent or removed). One look, one `switch`; `unlooked` always sets `held` (also at the end of the function); and the plan treats `unlooked` as held whatever the host says (`held = held || gone || unlooked`). Core test (`unlooked` alone is held, with no version) and smoke `ThemeFolderIsLookedAtOnce` (the one look that fails gives both flags; the folder is looked at once).
3. **A pass that ends with `folder_unknown` saves nothing** (`theme_sync_host.cc`). `NotesStay(pass)` (`memory_error || folder_unknown`) is the guard of `SaveMemory`, `RecordProgress`, `RecordSentOnFiles`, `RecordAbandonedOnFiles` and `SaveOnFiles` (the explicit save before the plan's steps is reached only by a pass that is not `folder_unknown`). The snapshot's own marker read was the other way in: `ReadThemeSnapshot` returned an unusable snapshot, which `PlanOnFiles` answered by saving the notes (with the vault bound, the marks that forbid deleting) and the folder problem. It now sets `ThemeSnapshot::marker_unknown`, and `PlanOnFiles` ends the pass as for the first read. Smoke `FolderUnknownSavesNothing`, twice: the open of the marker by `FinishTakes` fails, and the one of the snapshot (`BringBack` first, so that there is something in memory to write).
4. **A marker that cannot be checked or written stops the notes** (`RenewMarker`). `RecordProgress` and `SaveOnFiles` skipped the marker when the read failed (`ThemeMarkerIs` answered false for an error as for "another folder"), moved `base_before` on, and saved the base with no marker: the next pass forgot it, and a later remote edit was a different theme with no problem shown. `RenewMarker` tells the two apart: an error, or a marker that cannot be written, sets `folder_unknown` and the folder problem and nothing is saved (the next pass derives the base again from the folder and the vault); a marker that reads as another folder's is not stamped and the notes are saved as before. `ThemeMarkerIs` had no other user and is gone. A pass that sets it in `RecordWrites` sends none of its commands (`OnPlanned` goes to `Save`, which shows them as waiting). Smoke `NotesNeedTheirMarker`: a first download whose marker check fails leaves no marker and no base in the notes, says so, and once it can be read makes both and takes the next edit.
5. **A comparison that could not be finished drops no backup.** `KeepCopy`: the newest copy that could not be read (`unlooked`) is not known to be the same, so the copy is made (it loses nothing) and `Backup::sure` is false; `TakeTheme` then does not call `DropOldBackups`. `SameTree` has three answers; `RemoveTheme` deletes the newest copy only for "same", and drops none for "not known". Smoke `UncomparedCopyDropsNoBackup`: ten copies, the newest the same as the theme; the take, and the removal, with a read of that copy failing; eleven stay, the oldest among them.
6. **Switching off with a take that cannot be finished.** `TurnOffOnFiles` discarded `FinishTakes`'s "none" and saved the notes as off with the half-replaced theme recorded; it now sets `folder_unknown` and the folder problem, saves nothing and returns, `OnTurnedOff` shows the problem, and the next look at the off switch (the notes still say on) tries again. Smoke `OffNeedsTheMarkerToFinishATake`.
7. **`CompareRegularFiles` checks the limit on every chunk** (`fs.cc`). The loop left on a short chunk before it looked at the total, so two files that grew the same way past `max_bytes` after `fstat`, the excess ending in a short chunk, were "the same". `fs_test`: a hook grows both files at the first read.

The smoke test:

8. `TestSimpleTaskRunner` has `NumPendingTasks()`, not `GetPendingTaskCount()`: fixed. The other uses of runner, task-environment and base APIs in the new tests were checked against the Chromium 160 headers (read only): `HasPendingTask`, `RunPendingTasks`, `TouchFile(path, accessed, modified)`, the one-argument `DeleteFile`, `WriteFile(path, std::string_view)`, `Days`, `TaskEnvironment::FastForwardBy` and `RunUntilIdle`, `ThemeSyncHost::kPassTimeout` and `busy()`. All exist as used.
9. `TakeNeedsTheWholeTheme` and 10. `MarkerFailingWhileFinishingEndsThePass` counted reads. A short file is read twice (the bytes, then the end), so "fail the second read" failed the first read of the file. They count opens now (`FaultOn{"open", ..., 2}`); the first asserts one open of the toml (`fault.calls == 1`, none failed), the put-back case asserts that the take reached its record. The marker test asserts the pass got past its first read (`calls >= 2`), and that the notes are the same bytes. `FaultOn` fails every call from the n-th on; it gained `once` for the one test that needs a single failure (`ThemeFolderIsLookedAtOnce`). The marker tests do not use it: a failure that is gone before the next pass of the same `Settle` lets that pass finish what the first one stopped, and the result of the first is then not seen.
11. `FileAnswers`, the backups run: the hook runs before every `readdir`, `.` and `..` included, so "the second call" saw no real name. It now fails the call after every entry (`copies + 3`) and asserts that call was reached.
12. The mutation of the abandon guard: see the round-2 table, corrected.

Tests added (all POSIX): core `UnlookedThemes` (two blocks), `fs_test` (one check), smoke `ThemeFolderIsLookedAtOnce`, `FolderUnknownSavesNothing` (2), `NotesNeedTheirMarker`, `UncomparedCopyDropsNoBackup`, `OffNeedsTheMarkerToFinishATake`.

| Undo | Fails |
| --- | --- |
| `theme_sync.cc`: `if (!folder->gone && step.base) step.base->mass_held = false;` for the line with `&& !folder->unlooked` (run) | `crescent_sync_theme` `UnlookedThemes`: "asked about still", "its deletion waits for the person's answer", "and nothing is sent" |
| `theme_sync.cc`: `(folder->held \|\| folder->gone)` for `(folder->held \|\| folder->gone \|\| folder->unlooked)` (run) | `UnlookedThemes`: "unlooked alone is held", "with no version, nothing sent" |
| `fs.cc` `CompareRegularFiles`: the short-chunk `break` before the `total > max_bytes` check (run) | `crescent_fs`: "two files that grow past the limit, ending in a short chunk, are an error" |
| `ReadThemeFolder`: `if (Look(path).is == Is::kUnknown) read.folder.unlooked = true; if (LinkOrUnknown(path)) read.folder.held = true;` for the `switch`, and no final `if (read.folder.unlooked) read.folder.held = true;` | `ThemeFolderIsLookedAtOnce`: both checks (two looks; held without unlooked) |
| `NotesStay` returns `pass.memory_error` alone | `FolderUnknownSavesNothing` (both): the notes differ (`no_delete` written) |
| `NotesStay` returns `pass.folder_unknown` alone (the corrected round-2 mutation) | `AbandonedPassNeverSavesNotesItCouldNotRead` |
| `PlanOnFiles`: no `if (snapshot.marker_unknown)` block | `FolderUnknownSavesNothing` with the snapshot's read: the notes are saved |
| `RenewMarker` returns true where the marker cannot be read or written (the old `ThemeMarkerIs` skip) | `NotesNeedTheirMarker`: the base is in the notes with no marker, and the next edit is a different theme |
| `TurnOffOnFiles`: `FinishTakes(...)` with its answer dropped | `OffNeedsTheMarkerToFinishATake`: the notes are saved as off |
| `TakeTheme`: `DropOldBackups` without `if (backup.sure)` | `UncomparedCopyDropsNoBackup` (take): ten copies, not eleven |
| `RemoveTheme`: `DropOldBackups` without `if (sure)` (or `SameTree` answering "different" for "not known") | `UncomparedCopyDropsNoBackup` (removal) |
| `FileAnswers`, backups run: `FaultOn` back to the second call | "the listing failed after every name in it was read" |

The first three were run (core build and `ctest`). **The others were not**: this round did not compile Chromium (see section 10), so the Chromium half and its tests are unbuilt and the mutations on them are by reading.

#### PR 3, fourth round (the review of `f07ddf05`)

Nine findings, each checked against the code first. Six are fixed here; 2, 3 and 6 are known limits (section 10), to be followed up in an issue. All six stand.

1. **A take that went through but was never recorded as done moves the base** (`FinishTakes`, `theme_sync_host.cc`). V1 in step, a take of V2 completes on the disk, the marker cannot be renewed, so the notes still say base V1 with the take recorded. After a restart another computer has published V3: `FinishTakes` found the folder finished and dropped the take without moving the base, the planner read V2 as an edit of V1, and after the quiet time it was sent over V3. `FinishInterruptedTake` now says what the folder holds when it answers true (`version_now`: the folder's hash, or `taking.from` after a put-back, empty when nothing was read), and `FinishTakes` sets the base of that theme to `{taking.to, no_delete = false}` (what a recorded take records) when the folder holds `taking.to` and the base is still `taking.from`. A put-back leaves the base; a version that is neither is the person's edit and is sent as any edit; a folder that was gone, a link or another one gives no version and changes nothing. Smoke `FinishedTakeMovesTheBase`: the real sequence (the marker cannot be read once the folder holds V2; quit; V3 published; start): V3 is taken, the base is V3, V2 is never sent.
4. **A pass that could not tell its folder (or read the notes) is not the host's loaded copy** (`ThemeSyncHost::OnSaved`, `OnTurnedOff`). `loaded_` was `!memory_error`; a `folder_unknown` pass kept its memory (a base cleared for another vault, `no_delete` marks) as the loaded copy, and a switch-off before the marker could be read saved that over the notes. It is `!NotesStay(*pass)` now in both, so the next pass reads the notes from the disk. Smoke `FolderUnknownIsNotTheLoadedNotes`: `BringBack` with the snapshot's marker read failing, then off: the notes are saved as off with no `noDelete`.
5. **Switching off with a take that stays unfinished** (`TurnOffOnFiles`). Only `FinishTakes`'s "none" was checked; with a readable marker and an unreadable copy it returns the themes it could not finish, and the notes were saved as off with the half-replaced theme left. A non-empty set now ends the pass as the marker error does (`folder_unknown`, nothing saved, `OnTurnedOff` shows the problem, the notes still say on, the next look tries again), with its own sentence (`kTakeProblem`: "a theme that was being updated could not be put back in order"). Smoke `OffWithAnUnfinishedTake`: the copy cannot be read; the notes stay on with the take recorded, the problem is shown; the next look finishes it and saves off.
7. **A repeat that cannot be deleted drops no backup** (`RemoveTheme`). The deletion of the older copy that the new one repeats ignored a failure; retention then saw eleven folders and dropped the oldest distinct copy. A failed deletion sets `sure = false`, as "not known" does. Smoke `UndeletableRepeatDropsNoBackup` (not as root): ten copies, the newest the same as the theme and its folder made read-only; the removal leaves eleven, the oldest among them.
8. **`CompareRegularFiles` looks at the limit before the bytes** (`fs.cc`). The comparison ran first, so files that grew past the limit with other bytes were `kDifferent`. The total (the longer of the two chunks) is added and checked first. `fs_test`: two files that grow past the limit with other bytes are an error; within the limit the same two are different.
9. **The backups-listing assertion counts within one listing** (`FileAnswers`). The fault counts calls across every retry of a `Settle`. The hook now numbers the `readdir` calls from each `opendir` of the folder and records the number at which the fault fired first; the check is that it is `copies + 3`.

Tests added: core `fs_test` (two checks), smoke `FinishedTakeMovesTheBase`, `FolderUnknownIsNotTheLoadedNotes`, `OffWithAnUnfinishedTake`, `UndeletableRepeatDropsNoBackup`; `FileAnswers` changed (9).

| Undo | Fails |
| --- | --- |
| `FinishTakes`: no `if (!version_now.empty() && version_now == taking.to) {...}` block | `FinishedTakeMovesTheBase`: V2 is sent over V3 ("the newer version is taken..."), and the base is not V3 |
| `FinishTakes`: `entry->second = sync::ThemeBaseEntry{taking.to, false};` for `entry->second = sync::ThemeBaseEntry{taking.from, false};` | the same test (the base stays the old one) |
| `OnSaved`: `loaded_ = !pass->memory_error;` for `loaded_ = !NotesStay(*pass);` | `FolderUnknownIsNotTheLoadedNotes`: the notes hold `noDelete` |
| `TurnOffOnFiles`: no `if (!unfinished->empty()) {...}` block | `OffWithAnUnfinishedTake`: the notes are saved as off, the take dropped |
| `RemoveTheme`: `if (!base::DeletePathRecursively(newest)) sure = false;` for `base::DeletePathRecursively(newest);` | `UndeletableRepeatDropsNoBackup`: ten copies, the oldest gone |
| `fs.cc` `CompareRegularFiles`: the `memcmp` block before the `total > max_bytes` block (and `total += got_a`) | `crescent_fs`: "files that grow past the limit with other bytes are an error, not different" |
| `FileAnswers`: `first_failure_at == listing_fails_at` for `fault.calls >= listing_fails_at` | (a weaker check: it passes where one listing stopped early and a retry reached the same total) |

Run: the `fs.cc` mutation (the `memcmp` block back before the limit check) fails the new `fs_test` check ("files that grow past the limit with other bytes are an error, not different"; 40 checks, 1 failure) and passes without it; core build and `ctest`: 39 of 39 pass. **The others were not run**: the Chromium half and its tests were not built here (section 10), so those mutations are by reading.

#### PR 3, fifth round (the review of `b91c4c34`)

Five findings, each checked against the code first. Four are fixed here and stand; 5 is a comment only.

1. **A base that `FinishTakes` moved renews the marker** (`theme_sync_host.cc`). `FinishTakes` moved the base before the pass took `base_before`, so `RenewMarker` saw no change and the marker stayed at generation G while the notes said V2: an older copy of the folder (V1 with marker G, a restored backup) was taken for this one and sent over V2. A move sets `takes_moved_base`, which `RenewMarker` counts as a base change, and `FinishTakes` renews the marker itself before it returns (so before any save, plan or switch-off save, whichever path called it). If the marker cannot be renewed it returns "none": the pass ends with `folder_unknown` and saves nothing, as for any other base change.
2. **The moved entry keeps its `no_delete`** (`FinishTakes`). It wrote `{taking.to, false}`, which cleared the mark `HoldRemembered` had set; after another computer deleted V2 the planner removed the local theme. Only the hash moves now.
3. **A take is finished, and a base moved, only in the folder they were made in** (`FinishTakes`). The base moves only if the folder's marker is there and is the notes' (`!ThemesFolderChanged`): a folder with no marker, or another's, says nothing of this base. On the switch-off path nothing binds the notes to the folder first, so a take there is finished only if the config folder is the one the notes were made in and its marker is there and is theirs; in any other case it is left as it is (not finished, not dropped, not counted as unfinished), the base is not touched, and the notes are saved as off with the take still recorded. The next pass in the folder it was made in finds it. (The plan path is unchanged: `BindThemeMemory` already drops a take of another config folder, and a folder replaced under the same path is read as replaced.)
4. **A switch-off is not saved over a recorded take** (`TurnOffAfter`, used by `RecordAbandonedOnFiles` and `SaveOnFiles`). A pass cancelled by the switch returned before `FinishTakes`, and what abandoned it saved the notes as off with the take still recorded. A pass whose notes still hold a take does not apply `turn_off_after` (`off_kept`; `OnSaved` then does not count the switch as applied); the next look finishes the take first (`TurnOffOnFiles`) and retries. `turn_off_first` (a switch seen before the pass began) is not changed: its notes are saved on the plan path, where the take is finished first or the pass is held.
5. **`CompareRegularFiles`: not changed.** Files that grow past the limit after `fstat` and already differ in an earlier chunk give `kDifferent`, not `kError`: those bytes were read whole and differ whatever follows. The comment in `fs.cc` now says so; an error is the answer only for files that are the same up to the chunk that crosses the limit, or differ only in it.

Tests added (smoke, unbuilt here): `FinishedTakeRenewsTheMarker` (1), `FinishedTakeKeepsNoDelete` (2), `FinishedTakeNeedsTheMarker` (3, plan path), `OffLeavesATakeOfAnotherFolder` in three forms: another config folder with the notes' marker copied in, the same folder with no marker, the same folder with another's marker (3, switch-off path), `OffWhilePlanWaitsWithAnUnfinishedTake` (4, through `RecordAbandonedOnFiles`; `SaveOnFiles` uses the same function and has no test of its own: a pass that is cancelled by the switch is abandoned before it saves).

| Mutation (the code → the mutant) | Fails |
| --- | --- |
| `FinishTakes`: delete `pass->takes_moved_base = true;` | `FinishedTakeRenewsTheMarker`: the marker is the old generation, and the older copy is sent over V2 |
| `RenewMarker`: `if (!pass->takes_moved_base && (!pass->planned || !sync::ThemeBaseMoved(pass->base_before, pass->memory.base))) return true;` → `if (!pass->planned \|\| !sync::ThemeBaseMoved(pass->base_before, pass->memory.base)) return true;` | the same test |
| `FinishTakes`: `entry->second = sync::ThemeBaseEntry{taking.to, entry->second.no_delete};` → `entry->second = sync::ThemeBaseEntry{taking.to, false};` | `FinishedTakeKeepsNoDelete`: the theme is removed here |
| `FinishTakes`: `version_now == taking.to && !sync::ThemesFolderChanged(memory, found)` → `version_now == taking.to` | `FinishedTakeNeedsTheMarker`: the newer version is taken into a folder with no marker |
| `FinishTakes`: delete `(!memory.config_folder.empty() && memory.config_folder != pass->config_folder.AsUTF8Unsafe())` and the `||` before it | `OffLeavesATakeOfAnotherFolder` (another config folder): the take is finished and the base moved |
| `FinishTakes`: `if (switching_off && (` → `if (false && (` | all three forms of `OffLeavesATakeOfAnotherFolder`: the take is dropped |
| `TurnOffAfter`: delete `if (!pass->memory.taking.empty()) {` ... `}` (the whole block) | `OffWhilePlanWaitsWithAnUnfinishedTake`: the notes are saved as off with the take recorded |

**None of this round was run.** The core build and `ctest` were run (only a comment in `fs.cc` changed there); the Chromium half and its smoke tests were not compiled, so the tests above are written by reading and the mutations are by reading.

#### PR 3, sixth round (the review of `845ee3a8`)

Four findings, which had one cause: the notes reached the disk with a changed base, or a file in the folder was changed, while the marker on disk still had the old generation, so a copy of the folder from before the pass (the same generation) was taken for this folder and a version this code wrote for a person's local edit was sent over a newer vault version. Five rounds had closed the places where it happened one by one (`RenewMarker` after the writes of a pass, in `RecordProgress`, `SaveOnFiles`, then `FinishTakes`). It is closed at the cause now: **the marker is renewed before the pass's first change to a file, and the notes are saved with it** (`MarkerFirst`, 3.2).

What changed (`theme_sync_host.cc`, `theme_sync_files.cc/.h`):

- `MarkerFirst`: reads the marker (it must be the one the pass holds), writes the next generation, saves the notes with it (base as it was, plus the record), and sets `marker_first`. Called from the callbacks `DownloadTheme`, `TakeTheme` and `RemoveTheme` now take (`before_change` for the first and last: asked once the folder is staged whole, or right before it is moved; `record` of the take as before), so a write that fails before it (a folder that cannot be written, a copy that cannot be listed) renews nothing, and from `FinishTakes` before a take is put back and before a base moves. Nothing is done while nothing is remembered (`base` empty; a first sync is `RenewMarker`'s, after the writes, as before), nor in a folder that has changed (the plan forgets its base). A plan that finds the folder changed renews the marker itself before any step: that is the pass's renewal too.
- A marker that cannot be checked or written ends the pass with `folder_unknown` and the folder problem, before any file is changed. Notes that cannot be saved with it end that change as any write that cannot be recorded does (`CANNOT_WRITE`, the notes' problem, tried again): nothing is changed, and nothing else can be saved either.
- `RenewMarker` skips a pass that has `marker_first`, so a pass renews once. A pass that changes no file renews only for a base an acknowledged send moved, as before; a pass that changes nothing renews nothing.
- Downloads are recorded like takes: a theme with a base entry that is downloaded gets `memory.taking[id] = {base hash, new hash, ""}` saved with the marker before its folder is given its name. `FinishTakes` finishes such a record like a take (`FinishInterruptedTake` answers the folder's version and puts nothing back when there is no copy): the base moves to the downloaded version when the folder holds it and the marker is the notes'.
- The switch-off guard compares the generation too: a folder whose marker has the notes' folder id and a lower generation is an older copy, not the folder the take was made in.
- A take of another themes folder is dropped from the notes once the pass has a usable snapshot (`takes_elsewhere`), not when `FinishTakes` meets it; a pass whose snapshot is unusable ends with `folder_unknown` and saves nothing. (`TurnOffOnFiles` turns the notes off after the takes are finished, since finishing a take may save them.)

The four findings, closed by the sequence:

1. **Two takes in one pass** (`:321`). Before the first take's files are replaced `MarkerFirst` renews the marker to G+1 and saves the notes with it. The second take's record saves the first theme's advanced base at G+1. No renewal follows (there is nothing to fail after the writes). A restored folder from before the pass has marker G < G+1: changed, its base forgotten, nothing sent. Closed. Smoke `TwoTakesRenewTheMarkerFirst`.
2. **A download over a base** (`:313`). The download is recorded `{V1, V2, ""}` and the marker renewed to G+1 before the folder is given its name; if the marker cannot be renewed nothing is downloaded. Once it is on the disk the notes say V2 (or, if the pass was cut short, the record does and the next pass moves the base). When another computer publishes V3 the next good pass sees V2 equal to the base and takes V3. Closed. Smoke `DownloadOverABaseIsRecorded`, `DownloadOverABaseThenARemoteEdit`, `RecordedDownloadIsFinished`.
3. **Switch-off at G-1** (`:264`). The guard skips a folder whose marker has the same id and a lower generation: the take stays recorded and the base stays; the original folder at G finishes it later and takes V3. Closed. Smoke `OffLeavesATakeOfAnOlderCopy`.
4. **A kept take, then a failing listing** (`:295`, `:398`). `FinishTakes` no longer erases a take of another folder, and a pass whose snapshot is unusable saves nothing (each of the two alone keeps the take). Back in the original folder the take is finished and V3 is taken. Closed. Smoke `UnusableSnapshotSavesNoErasedTake`.

Tests changed besides the new ones: `FinishedTakeMovesTheBase` and the helper `CrashAfterAWholeTake` (used by `FinishedTakeRenewsTheMarker`, `FinishedTakeKeepsNoDelete`, `FinishedTakeNeedsTheMarker`). They made the crash state by failing the marker read after the take, which the first change no longer waits for; they now write the state a crash leaves (the base before the take, the take recorded, the marker the record was saved with). No test counted a marker generation by number; `a pass that changed what is remembered renews the marker`, `FinishedTakeRenewsTheMarker` and `TimedOutSaveRenewsNoMarker` compare generations with `>` and `==` against a value read before.

| Mutation (the code → the mutant) | Fails |
| --- | --- |
| A. `MarkerFirst`: `if (pass->marker_first \|\| pass->memory.base.empty()) return true;` → `if (pass->marker_first \|\| !pass->memory.base.empty()) return true;` | `TwoTakesRenewTheMarkerFirst` (the older copy is sent over the newer versions), `DownloadOverABaseIsRecorded` (no renewal, no record), `DownloadOverABaseThenARemoteEdit` |
| B. `WriteStep`: `recorded = sync::ThemeTaking{entry->second.hash, step.hash, std::string()};` → `recorded = sync::ThemeTaking{entry->second.hash, entry->second.hash, std::string()};` | `DownloadOverABaseIsRecorded` (the record names the old version as `to`) |
| B (recovery). `FinishTakes`: `version_now == taking.to && !sync::ThemesFolderChanged(memory, found)` → `version_now == taking.from && !sync::ThemesFolderChanged(memory, found)` | `RecordedDownloadIsFinished`, and `FinishedTakeMovesTheBase` |
| C. `FinishTakes`: ` \|\| found->generation < memory.marker.generation` deleted from the `switching_off` condition | `OffLeavesATakeOfAnOlderCopy` (the take is dropped at the switch-off) |
| D (both together; each alone is covered by the other). `FinishTakes`: `pass->takes_elsewhere.push_back(id);` + `++it;` → `it = memory.taking.erase(it);`; and `PlanOnFiles`, the unusable branch: `pass->folder_unknown = true;` + `pass->problem = kFolderProblem;` → `pass->problem = SaveMemory(pass.get()) ? kFolderProblem : kMemoryProblem;` | `UnusableSnapshotSavesNoErasedTake` (the take is gone from the notes) |
| E. `RenewMarker`: `if (!pass->planned \|\| !sync::ThemeBaseMoved(pass->base_before, pass->memory.base)) return true;` → `if (!pass->planned) return true;` | `QuietPassKeepsTheMarker`, and `a quiet pass leaves the marker and sends nothing` in `Run` |

**None of this round was run against Chromium.** The core was built with CMake and `ctest` passes (no core file changed); the Chromium half was not compiled, so the code, the tests and the mutations are by reading and have to be built and run by whoever builds Chromium next. Limits: a change that finds the folder different after the marker was renewed (a write whose last check fails, `kChanged`) has renewed one generation for nothing; an interrupted take that cannot be finished renews the marker on each pass that tries it again (the retry schedule bounds them); and an acknowledged send is saved by `RecordSentOnFiles` at the generation the pass has, the marker being renewed by the final save (section 10).

#### PR 3, seventh round (the review of `8b2bdf96`)

Five findings closed, two limits written down (the last round of this PR). What changed (`theme_sync_host.cc`, `theme_sync_files.cc`):

1. **One predicate for "another folder"** (`TakeIsElsewhere`): a folder whose marker is another folder's, or an older generation of the notes' own, is "elsewhere" for every take, on the plan and on a switch-off. On the plan the take is kept in `takes_elsewhere` (not finished, not erased until the snapshot is usable) exactly as for another folder id; before, an older copy at G-1 had its take finished and erased with no renewal, and the switch-off during that pass saved the erased record. The put-back is not made in a copy the pass has not renewed. Smoke `OlderCopyIsNotPutBackOnThePlan` (and `OffLeavesATakeOfAnOlderCopy`, which now rides the same predicate).
2. **`SaveMemory` is the one place the notes are written from** (`WriteMemory` underneath, called only by `MarkerFirst`, which is the renewal, and by `RecordSentOnFiles`, see below). It refuses to write a base whose themes or versions differ from the base last read from or written to the disk (`saved`) unless the marker has been renewed for it (`marker_first`, or the notes carry a marker the disk's do not). Otherwise it renews first (`MarkerFirst`, which saves the notes with the renewed marker) and, if that fails, saves nothing. So a base that moves with no file written and no command acknowledged (the plan's step "none" for a theme both computers hold) is never saved at the old marker, whatever ends the pass (cancelled, given up, abandoned). A folder that holds another marker than the one the plan read is not stamped (as `RenewMarker` does): the notes keep their marker, which that folder does not match. Counted: the right to delete is not part of "the base moved" here (it is held or let go by the notes alone), so the first pass after a start, which holds every remembered theme, renews nothing for that. Smoke `BaseMovedWithNothingWrittenRenewsTheMarker`, and `TimedOutSaveRenewsTheMarkerForTheBase` (was `TimedOutSaveRenewsNoMarker`: the given-up pass now renews the marker for the base it saves, the acknowledged one included). `RecordSentOnFiles` stays outside the guard (the known limit of section 10: it saves from a copy of the pass, and a marker renewed there would be unknown to the pass that goes on).
3. **`FinishInterruptedTake` and a themes folder that is a link**: "cannot tell", like one that cannot be looked at: false, no version, the record stays and the base does not move. Smoke `LinkedThemesFolderKeepsTheTakeRecord`.
4. *(not fixed, section 10)* a file-system snapshot taken in the middle of a pass.
5. **`RemoveTheme` looks at the cancel flag again right before the rename**, after `before_change()` (which reads the marker and writes two files). Smoke `CancelDuringTheNotesStopsARemoval`.
6. **The notes' problem is kept**: when `FinishTakes` gives none because the marker was renewed and the notes could not be saved with it (`kMemoryProblem`), the plan and the switch-off no longer replace it with `folder_unknown` and the folder problem (`FinishTakesFailed`). Smoke `NotesProblemStaysAfterTheMarkerWasRenewed` (on and off).

| Mutation (the code → the mutant) | Fails |
| --- | --- |
| F1. `TakeIsElsewhere`: `(found->folder != memory.marker.folder \|\| found->generation < memory.marker.generation)` → `(found->folder != memory.marker.folder)` | `OlderCopyIsNotPutBackOnThePlan` (the copy is put back), `OffLeavesATakeOfAnOlderCopy` |
| F2. `SaveMemory`: `if (!pass->marker_first && !pass->memory.base.empty() &&` → `if (pass->marker_first && !pass->memory.base.empty() &&` | `BaseMovedWithNothingWrittenRenewsTheMarker`, `TimedOutSaveRenewsTheMarkerForTheBase` |
| F3. `FinishInterruptedTake`: `if (themes_is == Is::kUnknown \|\| themes_is == Is::kLink \|\| folder_is == Is::kUnknown) return false;` → `if (themes_is == Is::kUnknown \|\| folder_is == Is::kUnknown) return false;` | `LinkedThemesFolderKeepsTheTakeRecord` |
| F5. `RemoveTheme`: the second `if (cancel && cancel->load()) return ThemeWrite::kFailed;` (after `if (!before_change()) return ThemeWrite::kFailed;`) deleted | `CancelDuringTheNotesStopsARemoval` |
| F6. `FinishTakesFailed`: `if (pass->problem == kMemoryProblem) return;` → `if (pass->problem == kFolderProblem) return;` | `NotesProblemStaysAfterTheMarkerWasRenewed` (on and off) |

**Not compiled against Chromium, and the smoke tests were not run** (the coordinator builds Chromium); the core was built with CMake and `ctest` passes (no core file changed). The mutations are by reading.

### PR 4. `v0.2/record-sync-lift`: the engine

- Section 6. Core only.
- For this PR alone, the test folder holds the old `theme_sync.cc` and `theme_host.cc` as `test/theme_before.cc` in a namespace `before`. PR 5 deleted it (see PR 5 as built).
- Size: about 1,200 lines moved, 500 new.

| Tests | |
| --- | --- |
| Core | The unedited tests of 6.3. New `test/record_sync_test.cc` (`crescent_sync_record`): the plan table again over a made-up kind (prefix `zz.`, small limits), to show nothing is tied to `theme.`. A comparison run: 20,000 seeded random inputs (folders, records, base, flags, sizes) through `before::PlanThemePass` and the new one, equal steps and equal memory each time. A golden file for `WriteThemeMemory` |
| Chromium | `sync_core_smokes` (it builds `sync_theme_smoke`) and `theme_sync_smoke`, unedited; new `sync_record_smoke` twin in `sync_core_smokes` |
| Mutation | Break one rule in the engine (let `MayDelete` ignore `no_delete`): both the theme test and the made-up kind must fail |
| Live | L1 once, as a regression check |

#### PR 4 as built (2026-12-14)

Core only; the Chromium half is the coordinator's to build and run. What is in the branch, and where it differs from section 6:

- **New:** `native/core/sync/record_sync.{h,cc}` (the records, `RecordsFrom`, the commands, `RecordOpsAllowed`, `RecordsAnswer`/`ReadRecords`, the plan `PlanRecordSync`) and `record_host.{h,cc}` (the marker, the memory and its JSON, `BindRecordMemory`, `PlanRecordPass`, `RecordQuietTime`, `RecordRetries`, `AskReplicaForRecords`, the standings), both in `desktop_sources.txt` and in the headers of `sync_core` in `BUILD.gn`. The 2026-12-14 additions of PR 3 are carried as generic fields: `RecordEntry::unlooked` (the plan holds every removal of that pass and never clears `mass_held` for it), the take records (`RecordTaking`, with an empty backup for a download) and the marker rules (`RecordFolderChanged`, `NextRecordMarker`).
- **Every theme name stays** with its signature, as a thin call. The data types are the same types under their theme names (`ThemeBaseEntry = RecordBaseEntry`, `ThemeMemory = RecordMemory`, `ThemeMarker`, `ThemeTaking`, `ThemeStanding(s)`, `ThemeKey`, `ThemeRetries`, `ThemesDir = RecordPlace`, `ThemeRecord::Kind = Record::Kind`, `ThemeStep::Action = RecordStep::Action`), so no other file changes. `ThemeFolder`, `ThemeRecord`, `ThemeStep` and `ThemeSyncInput` keep their theme shape (they hold a `ThemeContent`); the plan converts them to the engine's payloads and back (`ThemeRecordInput`, `ThemeStepsFrom`, both declared in `theme_sync.h`), and the content of a step comes from the folder (kSend) or the record (kDownload, kTake) it was made of. `ThemeContent`, `ThemePayload`, `ThemeContentProblem`, `ThemeHash`, `SyncableThemeId`, `ThemeReasonText` and `kThemeMarkerName` stay theme code. `ThemeRecordKind()` is the theme kind.
- **Changed from 6.1, all so that nothing changes:**
  - `RecordKind` has one more member, `memory_key` ("themes"): `WriteRecordMemory`/`ReadRecordMemory` moved too, and the base's member of the memory file is the one thing in it that names a kind. `WriteThemeMemory` is byte for byte what it was (golden file below).
  - `payload_problem` runs on what is **received** (`RecordsFrom`). What a computer **sends** is judged by the host: `RecordEntry::problem` (the theme wrapper sets it to `ThemeContentProblem(content)`, which it always was) and `RecordPutCommand` checks only the structure (id, size, parts) and throws `BAD_RECORD`; `ThemePutCommand` and `ThemeDeleteCommand` keep throwing `BAD_THEME`. Asking `payload_problem` of a payload that is sent would parse what the host already holds as content, and a content that parses differently from its payload would stop a send that goes today.
  - `RecordEntry::payload` empty means "no payload": the content is not text (no hash, nothing sent). A payload is never empty otherwise (a theme's is at least `{}`).
  - `RecordQuietTime` compares a string the host gives (`payload`: any string that differs whenever the entry does); `ThemeQuietTime` gives a length-prefixed copy of the files, which also tells apart two contents that are not text.
  - `NoteRecordStanding` takes the step's id, synced and reason, not a step; `FolderChanged` and `NextMarker` are `RecordFolderChanged` and `NextRecordMarker`.
  - A folder that cannot be told in the engine's terms (not reachable for text content) makes `PlanThemePass` take the themes folder as unusable: no steps, nothing remembered changes. The old code would have given no steps and gone on to forget the base if the folder had changed.
- **Tests.** `native/core/sync/test/record_sync_test.cc` (ctest `crescent_sync_record`, GN `sync_record_smoke`, in `sync_core_smokes` and `SUITES`): the plan's table, the deletions, the limits (3 live records, 30 bytes, 3 entries, the state budget, a send that did not take), what is received and what may be sent, the memory, the marker and the passes, and the timing, all over a made-up kind (`zz.` rows in the `routes` collection, actor `zz-sync`, version 3, 8-character parts); the comparison of 20,000 seeded random inputs (seed 20261214 and up; folders including `held`, `gone` and `unlooked`, records of every kind including half-written, newer and queued ones, base entries with `no_delete`, `mass_held`, `sent*`, takes, flags, sizes up to the limits) through `before::PlanThemeSync`/`before::PlanThemePass` and the new ones, which compares the answer, the records read, the steps, the memory (as `WriteThemeMemory` writes it) after the plan and after each step, plus 3,000 random runs of the quiet time; and the golden file `test/theme-memory.golden.json`, which both the new and the old code write byte for byte (`record_sync_test --write-golden FILE` writes it from the old code). The old code is `test/theme_before.{h,cc}` (the headers and sources at 87471189 in the namespace `before`, leaving out what stayed theme code; two calls name `before::`); PR 5 deleted it (see PR 5 as built). The smoke runner names the test folder in `CRESCENT_SYNC_TEST_DIR` (CMake compiles it in).
- **Not edited:** `theme_sync_test.cc`, `theme-records.json`, `desktop_replica_test.cc`, `two_desktop_test.cc`, `theme_sync_smoke.cc`, and everything in `chromium/crescent` except the `BUILD.gn` entries (the two headers, `sync_record_smoke`).
- **Mutation (2026-12-14, core build):** `MayDelete` without `if (base.no_delete) return false;` makes `crescent_sync_theme` fail (9 checks: the mass-delete, confirmation, half-written and pass sections), and `crescent_sync_record` fail (the made-up kind's "no_delete" row, and the comparison against the old code at seed 20261249 and others). Restored.
- **Not compiled against Chromium:** the GN twin and the `BUILD.gn` entries are written to follow `sync_theme_smoke`; `sync_core_smokes`, `theme_sync_smoke` and `sync_record_smoke` are for the coordinator's build.

After review round 1 (coordinator): `FinishThemeStep` and `FinishThemePassStep` call the engine's `FinishRecordStep`/`FinishRecordPassStep`, so the theme path runs the generic completion (a mutation of it fails 70 checks of `crescent_sync_theme`); `RecordPutCommand` refuses a kind whose `max_parts` is over 10, since a part number is one digit; the comparison checks the memory after every step, not only after the last. Left as minor (listed in the PR): the old code in `theme_before` shares the production hash and limits, refusal codes of the theme wrappers are not compared, the golden download record has an empty `from`, and a conversion that throws keeps the base and marker where the old code cleared and renewed them.

### PR 5. `v0.2/config-marker-backups`: the root marker and `config-backups/`

- New `chromium/crescent/config_sync_files.{h,cc}`: `ReadFolderMarker` (four answers), `WriteFolderMarker`, `KeepConfigCopy(config_folder, item, now)`, the retention of 3.3.
- `BackupName`, `Stamp`, `ParseBackupName`, `ListBackups`, `NewBackupPath`, `DropOldBackups` move out of `theme_sync_files.cc` into a shared file; theme sync calls them there. `ListBackups` gains an error answer; `DropOldBackups` removes nothing on it.
- `kConfigMarkerName`, `kConfigBackupsFolderName`, `kConfigBackupsKept` in `native/core/sync/record_host.h`.
- The config watcher: a write under `config-backups/` or to `.sync-marker` must not make `ConfigService` read every file again. Check with `ConfigService::ReloadsForTesting` (`config_service.h:188`); if it does, ignore those two names.
- `crescent config check` (`native/core/cli/config_check.cc`) must not report the two names as a problem.
- `docs/manual/config-folder.md`: both names, in the list that has `theme-backups/`.
- Delete `test/theme_before.cc`.
- Size: about 600 lines.

| Tests | |
| --- | --- |
| Core | `crescent_sync_record`: `FolderChanged` for absent, another id, a lower generation, and "unknown" plans nothing. `crescent_cli`: a folder holding both names checks clean |
| Chromium | New target `config_sync_files_smoke`: marker round trip; each of the four answers; 12 copies keep 10; a person's own folder in `config-backups/<item>/` survives; equal bytes make no second copy; a linked `config-backups` makes no copy and reports failure. `theme_sync_smoke` unedited (the backup code moved). `config_service_smoke`: no extra reload |
| Fault injection | Listing fails half-way: nothing removed. The copy's write fails: the caller is told, nothing else changes. Marker write fails: the memory keeps its old generation |
| Live | None of its own: nothing shipped writes these yet. L1 as a regression check |

**PR 5 as built.**

- The shared file is `chromium/crescent/sync_backups.{h,cc}` (namespace `crescent::sync_files`): the three-answer file questions (`Is`, `Look`, `Present`, `LinkOrUnknown`, `UsableConfigFolder`) and the backup names and folders (`BackupName`, `Stamp`, `ParseBackupName`, `ListBackups`, `NewBackupPath`, `DropOldBackups(backups, made, kept)`). Moved unchanged; the only difference is that the number kept is now a parameter. Theme sync keeps ten, and `theme_sync_smoke` is unedited.
- `config_sync_files.{h,cc}`: `ReadFolderMarker`, `WriteFolderMarker`, `RenewFolderMarker` and `KeepConfigCopy`.
  - `WriteFolderMarker` makes the marker whole in a file of its own and renames it into place with one rename. The file is `.sync-marker.new-` and 16 random hex digits, made new (`fs::WriteNewFile`, O_EXCL). Only the file that call made is ever removed. A `.sync-marker.new*` that a crash or another writer left stays there, is never renamed into place and is not read (the manual says so). It refuses a link or a second name over `.sync-marker`, and a marker that `ReadFolderMarker` would not read back as itself (a generation of 16 digits or more, a folder that is no id).
  - `RenewFolderMarker` reads the marker again just before it writes, as the theme host's `MarkerFirst` does, and writes only over what `found` said: no marker (or a file that is no marker) for none, the same marker for one. An error read (a link, a file over 128 bytes, a read that fails) writes nothing. The memory takes the new marker only once it is on disk. A generation with no next one (the memory at `INT64_MAX`, or 15 digits already) is a failure that writes nothing.
  - An item for `KeepConfigCopy` is one file or a folder of regular files (depth 8, 2,000 entries, 16 MiB a file, 64 MiB in all; a link, a hard-linked file or a special file refuses the copy). The copy is made in a `.keep-XXXXXX` folder and given its name with one rename; if that fails the staging folder is removed. The only deletions are that folder, the file a marker write made itself, and the copies past ten. A failure can leave an empty `config-backups/<item>/` behind.
- `record_host.h` also has `kConfigMarkerTempPrefix` (`.sync-marker.new-`), the start of the marker's staging names.
- `sync_backups` counts a folder as a copy only if its name is a time that exists (month 1 to 12, a day the month has, leap years included, hour below 24, minute and second below 60, year from 1601): a person's folder such as `20000231-256199-000` is never counted or removed. The number after the time is checked against overflow: past `-2147483647` there is no name, so no copy. Shared with theme sync, whose stamps are always real times.
- `fs::WriteNewFile` is new in `native/core/fs` (open O_EXCL, write, fsync; the fault hook sees `open`, `write` and `fsync`), so the smoke can fail a copy's data write part-way.
- `config_sync_files_smoke` is POSIX only (`if (is_posix)` in `BUILD.gn`, and in the runner next to `fs_smoke`).
- The watcher does reload for any write under a watched folder, `theme-backups/` included, so the question in the brief was real, but it is not fixed here. A first try (dropping changes by their path) was reverted: Chromium's macOS watcher (FSEvents) always reports the watched folder, never the changed file, and `WatchOptions::report_modified_path` exists only on Linux, ChromeOS, Android and Fuchsia. Today nothing writes the two names. When config sync does (PR 6 and later), each of its writes changes a config file too, so the marker or copy write falls into the same debounced reload, which reads only what changed and sends nothing for an unchanged file; a lone copy write costs one read of the folder that changes nothing. If that ever matters, config sync can tell the service which writes are its own (known limit, section 10).
- `config check` needed no change: it reads only the known files and `themes/`, so it never reported unknown names. `crescent_cli` now checks that a folder holding both names checks clean and unchanged.
- `test/theme_before.{h,cc}`, the comparison and `--write-golden` are deleted; the made-up-kind table and the golden file stay. `crescent_sync_record` gained the `ConfigMarker` section.
- Nothing shipped calls the new functions yet.

### PR 6. `v0.2/dev-records`: `dev.<id>`

- SPEC 6.13 "Computer records", `vectors/dev-records.json`, and the comment on #65.
- New `native/core/sync/dev_record.{h,cc}`: `DevRecord`, `ReadDevRecord`, `DevPutCommand`, `DevOpsAllowed(ops, self)`, `WantedDevRecord(switches, record_in_vault)`.
- `GeneralRefusal` (`desktop_replica.cc:787-801`): the third case.
- A `configRecords` action on `DesktopHub` and `DesktopReplica`: the `settings` rows whose key starts `dev.`, with `queued`, `stateBytes`, `stateBudget`, in the shape of `themeRecords`.
- New `chromium/crescent/config_sync_link.{h,cc}`: one object for the browser that owns the pref glue of PR 1, the party, and keeping this computer's record right. `AskTheVault` moves out of `theme_sync_browser.cc` into a shared file for it.
- `configSync.devices` in `config-status.json`.
- Size: about 800 lines.

| Tests | |
| --- | --- |
| Core | New `test/dev_record_test.cc` (`crescent_sync_dev_record`): the exact shape; each wrong member, type, length and extra member refused; a later `v` ignored and not overwritten; `WantedDevRecord` for never-on, on, on-then-off. `crescent_sync_vectors`: the new vectors. `crescent_desktop_replica`: a joined computer may send its own, not another device's, not mixed with a theme op, not a delete |
| Chromium | `theme_sync_smoke`: the record appears after the switch goes on, is corrected to `"on":[]` after it goes off, is not written while paused, and is not written twice. New twin `sync_dev_record_smoke` |
| Reader | In the vectors: a reader-version-2 replica applies the command and reaches the same state hash |
| Live | L6 |

**PR 6 as built.**

- `native/core/sync/dev_record.{h,cc}` (in `desktop_sources.txt`, so desktop only; the phones do not read these rows): `DevRecord`, `DevRecordProblem`, `DevRecordKey`, `ParseDevKey`, `DevRecordValue`, `ReadDevRecord` (live, later format, broken), `DevRecordsAnswer` and `ReadDevRecords`, `ActiveDevRecords`, `ReadDevStatus`, `DevPutCommand` and `DevPutArguments` (the same as text, for code that has no exceptions), `DevOpsAllowed(ops, self)` and `WantedDevRecord`. The design's `WantedDevRecord(switches, record_in_vault)` also takes the computer's own identity (os and name).
- The name rule is stricter than the design: 1 to 64 bytes of UTF-8 and **no control character** (U+0000 to U+001F and U+007F). Rows with one are broken. The shown name goes through the device-name policy first (`ConfigSyncLink::RecordName`).
- `WantedDevRecord`: a later-format row gives none; no switch and no live row gives none, so a broken row is not written over while every switch is off (it is when a switch is on); an equal live row gives none.
- `GeneralRefusal` has the third case, `DevOpsAllowed(ops, self)`, in the queue and at the send. Exactly one op, alone, a `collection.put` on `settings` with key `dev.<own device id>`, `scope` `all`, and a live value. No delete, no other device's key, no node or theme op beside it.
- `configRecords` on `DesktopHub` and `DesktopReplica`, in the shape of `themeRecords` (it also answers `seqs`), with the optional `"vault"` pin and `WRONG_VAULT`. It reuses `RecordsAnswer` with a private `RecordKind` for the `dev.` rows. `AskReplicaForRecords` passes it through unchanged.
- SPEC 6.13 (before 6.7 in the file, as 6.11 and 6.12 are), `schema/dev-records.json`, `src/devrecords.mjs`, `scripts/vectors/devrecords.mjs`, `scripts/generate-dev-vectors.mjs` and `vectors/dev-records.json`. The vector file holds commands and the expected reads, not sealed envelopes (a sealed command carries random nonces); `crescent_sync_vectors` seals them with the desktop key of `envelope.json` as reader versions 2, 3 and 4, opens them and compares the state hash. The comment for #65 is in the PR report, not committed.
- `configSync.devices` in `config-status.json` (`ConfigSyncReport::Device`): only when the list has an entry, so every existing output is unchanged. Sorted by device id; no account id and no email.
- Browser: `config_sync_link.{h,cc}` is a class with everything injected (`ConfigSyncLink::Options`: call, place, read_link, party, switches, identity), in the `theme_sync_host` source set, so `theme_sync_smoke` runs the real thing. `config_sync_glue.{h,cc}` (in the browser's sources, `0006` patch) holds what `theme_sync_browser.cc` had and the keeper shares: `MayWriteThemes`, `WhereThisComputerStands`, `PartyNow`, `AskTheVault`, `WriteOwnerDurably`, `BrowserConfigLink`, `ThisComputer` and `SyncSwitchesOn`. `theme_sync_browser.cc` creates the keeper next to the host and tells it of a changed switch, link or party. `site_icon_sync.cc` keeps its own `AskTheVault`.
- Looks: at the start, on a changed switch or stored link or party, 1 s after a write, every 5 minutes while a switch is on, and after a pass that could not go on (no Hub here, a vault that did not answer, a refused command, a command of its own that waits) after 30 s, doubling to 10 minutes. With no stored link nothing is asked: the theme host adopts the link at its first pass and the browser tells the keeper.
- Tests: `crescent_sync_dev_record` (`sync_dev_record_smoke`, in `sync_core_smokes` and `SUITES`), `crescent_sync_vectors` (`DevVectors`), `crescent_desktop_replica` (`ComputerRecords`), `crescent_config_loader` (devices), `npm run test:protocol` (`devrecords.test.mjs`), and `ComputerRecords` in `theme_sync_smoke`.
- **The Chromium half was not compiled and `theme_sync_smoke` was not run.** The core was built with CMake and all 41 `ctest` tests pass; the Chromium files were written and read, not built.

#### PR 6, review round

The computer-record keeper follows the theme host's Move gate: no pass while a Move is running or was not confirmed, and a pass already running is retired when a Move starts. On a joined computer the place stays held until a pull asked after the Move has finished. The party is taken before `status` is asked and checked against the answer and the party open then; availability and hold are checked again before every later request and before the write. A command that is waiting while the link is in force is flushed, pinned to that vault, so a correction made while the Hub was down is delivered when it answers. The row's added cost is checked against `stateBytes` and `stateBudget` before a write, and an acknowledged write that does not appear backs off (30 seconds, doubling to 10 minutes) instead of writing every second. A pass with no answer is retired after two minutes. `configRecords` keeps each row's scope, and a scope other than `all` is not used. The command names the row it was planned from; the core refuses it (`STALE_RECORD`) if the row or the queue changed before the command was accepted. The name published is the configured device label (`Computer` when it is blank), and a name containing `@` is `Computer` in the record and in `config-status.json`. The reader vectors seal each command with that sender's fixture key and that sender's own counter. Core `ctest` is 41 of 41. The Chromium half was not compiled here, so `theme_sync_smoke` was not run.

#### PR 6, second review round (the review of `8cacbe68`)

Five findings, each checked against the code first. All five are fixed here. A queued correction that can overwrite a later-format row, or be delivered by ordinary sync while the link is paused, is a known limit (section 10): fixing it needs a conditional write in the protocol. SPEC 6.13 says the `STALE_RECORD` guard is a local desktop check, not a Hub wire rule.

1. A Move that ends while it no longer blocks (confirmed, refused or failed) calls the keeper's `Look`. A refused Move no longer leaves the keeper cancelled. `RefusedMoveLeavesTheKeeperRunning`.
2. `DevWriteFits` returns true when the new row costs no more than the row held, so a shrinking `"on":[]` correction is written when the state is already over the budget (SPEC 6.8). A JSON null value is counted at its real cost. `ShrinkingCorrectionWhenOverBudget` and `crescent_sync_dev_record`.
3. `RecordName` checks the original text for `@` before sanitizing or cutting to 64 bytes. `LongAddressesAreNotPublished`.
4. A switch, link or party change, a finished Move, or a flush the Hub answered, starts the retry wait again. The acknowledgement of a write does not: the wait is cleared when a later pass reads the row back. The offline check in `ComputerRecords` advances four minutes after the Hub answers and does not call `Sync`.
5. On the Hub computer a flush is a sync of what waits, after the vault named in the request is checked (`WRONG_VAULT` sends nothing). The shown name is read only once `ShareStore` has loaded, and a label change is a new look. The protocol reader treats a `phones` scope and a missing scope as not this record, and a later format stays one; the vectors say so.

**Not compiled against Chromium, and `theme_sync_smoke` was not run.** The core was built with CMake and `ctest` is 41 of 41. The Chromium files were written and read.

### PR 7. `v0.2/route-ids`: ids on `links.toml` routes

- New `native/core/config/entry_id.h`: `IsEntryId` (`[a-z0-9][a-z0-9_-]{0,47}`), the rule of `docs/plans/v0.2/files-and-rules.md` 0.2. Step 3.1 uses this file and does not add its own.
- `links_map`: `[[route]]` takes an optional `id`. `FileRoute` gains `id`. A malformed id, or one an earlier route has, ignores that route with a warning (`route 4: id "work" is already used by route 2`). The unknown-key warning lists `id`.
- A route without an id works as before and will never sync.
- `chromium/crescent/defaults/links.toml`, `defaults/agents/skills/crescent/links.md` and `docs/manual/config-folder.md` mention it.
- Size: about 250 lines.

| Tests | |
| --- | --- |
| Core | `crescent_config_links`: with and without ids, malformed, duplicate, the shipped file still clean. New `entry_id_test.cc` |
| Chromium | `links_file_smoke`: routing is the same with and without ids |
| Live | One test copy with its own `--crescent-config-dir`: a route with an id routes; a duplicate shows its warning in Settings › Links and in `config-status.json` |

### 7.8 The live test

The repo has no written live test of theme sync: `docs/implementation-status.md:346` records that the browser half was "not run in a browser" when it merged. What exists and is reused:

- `tools/multi-mac-hub-qa.sh launch` and `launch-client`: a Hub copy and a joined copy, each in a new data folder, the joined one with `--crescent-join-hub-qa`. This enrollment has no account, so it tests the vault half of the judgement.
- `--crescent-join-hub-qa-pair=<file>` (`desktop_sync_join.h:186`): joins with no one at Settings.
- `tools/two-mac-qa/launch.sh` with `CRESCENT_ACCOUNTS_ORIGIN` (a development account service only), and `docs/qa/two-mac-hub-setup.md` scenario I (switching accounts), for the account half.
- `tools/two-mac-qa/prefs.py <profile-dir>`: prints the `crescent.*` Local State prefs. `crescent.config_sync` shows there.
- `config-status.json` in each data folder: `themeSync` and `configSync`.
- Settings is native views. The CDP scripts cannot see it; use cua-driver for screenshots.

Every copy is a `.dev` build with its own `--user-data-dir` **and** its own `--crescent-config-dir`. With the default config folder a test copy may not write themes at all (`may_save_themes`, `theme_sync_browser.cc:45-48`), so the test would show nothing. PR 1 gives `tools/multi-mac-hub-qa.sh` a way to pass extra switches. Never the person's own folders. One Chromium build at a time.

| | Steps | Pass when |
| --- | --- | --- |
| **L1** one account | Hub copy H1 and joined copy J. Turn "Sync my themes" on in both. Make a theme on J, edit it on H1, delete another on J | Both folders agree after each step. `crescent.config_sync` has an owner on both. Settings shows nothing new |
| **L2** another Hub | Start a second Hub H2 with one theme of its own. Point J at H2 (a new QA enrollment) | J shows the "a different Hub" note. H2's `themes/` has only its own theme. J's `themes/` is byte for byte as before. `configSync.link` is `other` |
| **L3** Move | On J press "Sync with this Hub…", then Sync | J and H2 both hold the union. No folder under `theme-backups/` is new. H1 is unchanged |
| **L4** Keep, then back | Repeat L2 on a fresh J, press nothing, delete one theme folder on J, point J back at H1 | Sync resumes. The deleted theme comes back on J. Nothing is deleted on H1 |
| **L5** two accounts | With the development account service and two accounts: J signs out of A and in to B | The note names B, and A only while a Profile is signed in to A. After a restart the state is the same. The Hub computer's second Profile signed in to B shows the line of 5.2 |
| **L6** computer records | After PR 6, L1 again | `configSync.devices` on each copy lists both, with `"on":["themes"]`. Turning the switch off on J makes it `[]` on H1 |

## 8. Rules for the builders

1. **One file layer, three answers.** Every question to the file system (is it there, what is it, read it, list it) goes through `native/core/fs` or `read_regular_file.h`. The answer is present, absent or error. Absent is `ENOENT` or `ENOTDIR` and nothing else. An error is never read as absent, and never as present. A listing that stops half-way is an error, not a shorter list. New code calls `base::PathExists`, `base::DirectoryExists` or `base::IsLink` for a decision only with a comment that says why both wrong answers are safe.
2. **The same for prefs and records.** A pref or a record is absent, present in the exact shape, or unreadable. Unreadable pauses; it does not fall back to a default.
3. **An "unknown" state exists and does nothing.** Where the owner, the party, the marker or the memory cannot be determined, the pass ends: nothing is read further, sent, written or forgotten. The view says so in one sentence.
4. **Nothing is deleted on a guess.** A missing record, a missing folder, a missing marker, a missing memory and a missing pref each delete nothing. Only an explicit deleted head deletes, and only when the memory allows it. A Move deletes nothing anywhere. No PR in this step adds a code path that deletes a file, a folder or a record, except the 10-copy retention of 3.3.
5. **No state beyond section 3.5.** No new file, pref, record, marker, lock or cache. If one seems needed, stop and ask.
6. **Fault-injection tests.** Each PR that reads or writes a file or the pref has tests that fail the Nth call and a named path (`ScopedFaults`), and assert that the bytes on disk and the records in the vault are unchanged.
7. **A mutation check for each guard.** For each rule that prevents a crossing or a deletion, the PR names a one-line change that removes it and the test that then fails. The builder runs it once and says so in the PR.
8. **The lift changes no test.** PR 4 does not edit `theme_sync_test.cc`, `theme_sync_smoke.cc` or `theme-records.json`. If one must change, the lift changed behaviour: stop.
9. **Records never raise the reader version and never add a scope.** `minReaderVersion` 2, `scope: "all"`, existing collections only.
10. **The email stays out of Local State, logs, `config-status.json` and QA traces.** Account ids only.
11. **Check under the pause.** While paused, no code reads a theme folder for sending or asks for records. A test asserts the count of `themeRecords` and `command` calls is zero.
12. **Never read or write `.cache/`.** No scratch compile into `out/`. Stage files by name, never `git add -A`.
13. **Test copies never touch the person's folders.** Own `--user-data-dir`, own `--crescent-config-dir`, `.dev` identity. A test that starts a browser sets `download.default_directory` in its profile.

## 9. Open questions

**Owner** marks what only the owner can decide. The builders follow the recommendation until told otherwise.

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | **Owner.** May the link keep the first account's email, so the note can name it after it signed out? Today no pref holds an email (`workspace_prefs.h:60`). | No. Store the id only. The note says "a different Hub" when no Profile is signed in to that account. Adding the email later is one member. |
| 2 | **Owner.** Should Keep be an answer that is remembered? The sync design drew two radio buttons. | No. Keep is what happens until the person presses the one button. A remembered answer would be a pref that changes nothing. Add it in step 5 only if a Welcome offer needs to know who declined. |
| 3 | **Owner.** The sync design says signing in again as the same account resumes "with no deletion". | Yes, and now by one rule: a return resumes with no deletion. A restart, a switch-off, a sign-out, a pause or a glimpse of another party disarms deletions, and the first completed pass after it deletes nothing (4.3). A deletion made while one is running, in an unbroken run of passes, still travels at once. A theme removed in the window before the first completed pass (about a minute after a start) comes back once. |
| 4 | Should the root `.sync-marker` be written already in this step? | No. Nothing in the root syncs yet, so the file would be a dotfile that does nothing and shows up in people's dotfile repos. Step 5 writes it with its first kind. |
| 5 | The lift covers the core only; `ThemeSyncHost` and `theme_sync_files` stay theme code. | Yes. Shape the generic host in step 5 against a real second kind. |
| 6 | Move `native/core/cli/fs` to `native/core/fs` and share it with the browser, or write a second layer on `base::File`? | Share it. One implementation and one fault hook. It is POSIX only, as the browser's sync file code is today; Windows needs its own half later either way. |
| 7 | `dev.<id>` differs from the sync design's example: `on` added, `code` left out, and a computer corrects its record to `"on":[]` after its last switch goes off. | As designed in 3.4. |
| 8 | **Owner.** The plan's row for step 2 says "Ids on every entry"; the brief for this design did not list it. | Include it as PR 7. Only `links.toml` routes lack an id, and steps 3 and 5 expect `entry_id.h`. |
| 9 | **Owner.** Two Crescent installs with separate data folders that share one config folder each keep their own link. Signed in to different accounts, they would cross themes through the folder. A run with its own `--user-data-dir` and the default config folder is already kept from writing; whether two installed channels share the default folder was not traced (**U**). | Record it as a known limit in the manual. Closing it needs account data in the config folder, which the sync design rules out. |
| 10 | On upgrade, if the theme memory names another vault than the one in use, the note appears, even for one person whose Hub was made anew just before. It needs the vault to change with no pass since, so it is rare. | Accept. The alternative is to send on a guess. |
| 11 | **Owner.** The exact words of section 5. | As written. |
| 12 | **Owner.** The same account with a new vault resumes without a question, additively. | Yes. It is one person, and nothing is deleted. |
| 13 | The SPEC section is 6.13, not the sync design's 6.12, and needs the comment on #65. | Yes. |
| 14 | A Hub computer with no account behind its Hub is identified by its vault alone. | Yes. It is the only identity it has. |

## 10. Not verified

- **A Move whose confirmation did not come (`move_unconfirmed_`) but whose write did reach the disk is safe.** The run stays paused, nothing moved, and the next start finds the owner the disk has: the old one (paused, with the question) or the new one (the Move took effect). The notes were saved with no base before the owner was written (5.1), so under either owner no edit is overwritten and nothing is deleted. A Move whose notes could not be saved writes nothing else.
- **Known limit: an acknowledgement that never comes back from Local State's file check would leave the Move waiting.** The browser's write answers after the commit and one read of the file, and always answers; a process that quits meanwhile starts fresh with the owner as the disk holds it.
- **Known limit: a Hub replaced under the same account between the vault check and the owner write.** The owner is written with the vault the dialog named, and the first pass then finds the same account's new vault. That is the ordinary same-account new-vault case (`kSameNewVault`, 4.1, open question 12). The themes stay within the person's own account.
- **Known limit: a take that was cut short, and a themes folder replaced during the pause.** The Move's first pass can finish the old take into the replacement folder (`theme_host.cc`, `theme_sync_host.cc` `FinishTakes`, `theme_sync_files.cc`). The displaced copy is kept as a backup.
- **Known limit: the wall clock set back between a pull and the Move.** The host judges a pull by its asked time against the time of the Move (`mac_sync.cc`, `theme_sync_host.cc` `PlaceNow`), both wall-clock times, so a pull from before the Move can count as after it.
- **The Move's wait for the vault open now has the limit of a pass.** If the `status` answer of `OnMoveVault` never comes, a look after `kPassTimeout` ends the Move as `kPartyChanged` (nothing written, the card asks again), and a late answer is not heard. The later waits of the Move (the notes, the owner) are tasks that always answer.
- **`MacSync::PairingClosed` clears `pull_started`, and no smoke drives `MacSync`.** The one line to read is `view_.pull_started = base::Time();` in `MacSync::PairingClosed` (`mac_sync.cc`); `theme_sync_smoke` sets `Computer::pull_started` by hand and so covers only the host's use of it.
- **Known limit: an old build's queued theme can cross vaults once.** A theme command queued by a build from before this PR, into another account's replica, can still be sent after the upgrade. It needs all of these together: the old build's crossing bug, the other account's Hub offline so the command stayed queued, and the upgrade landing in that window. The consequence is one theme copied into the other vault, with nothing deleted. A hold (refuse every unpinned queued theme command until a pinned flush) was tried and dropped: the pins are only in memory, so after any restart every queued theme command would count as unpinned and would hold the whole queue behind it (pins, Spaces, tabs). Nothing releases it while theme sync is off or paused under another account, so one queued theme command could stop all desktop sync for good.
- **Known limit: an acknowledgement that arrives after its pass was given up for time is not recorded.** By then a later pass may have saved its notes, and a save from the old pass would write over them. The vault then holds this computer's version while the notes still name the one before. The next pass finds the folder and the record equal, and they are in step again. Only another computer's edit of the same theme in the seconds between can be sent over, as an edit made here would be. The same is true when the save of an acknowledgement fails (a disk that refuses the write) and the pass is then given up; the person is told then.
- Cancelling a pass while its final save writes the marker cannot be timed in the smoke test (one thread runs both sequences). That the notes are still saved was checked by reading the code.
- **Known limit: the host learns of sync becoming unavailable or held only when it reads the place.** It reads it at each look, when a status, records or flush answer arrives, and before each command is sent. Neither the last command's answer nor the final save reads it again: that keeps a quiet pass at one read. The browser does not notify the host when the Hub or the replica changes availability, and a replica is held when its last pull is old, which no event marks. An outage that begins and ends within one of those gaps is not seen, and the run is not broken by it. A theme removed during such an outage is then deleted everywhere once the Hub is back, as any removal during an unbroken run is.
- **Known limit: the folder watcher reports a change about 300 ms after it happens, and later when macOS delays its file events (stalls of about 20 s have been seen).** A theme removed in that last moment before a held pass makes its final save is not seen by that pass, so the pass can still arm, and the removal is then sent as a deletion by the next pass. The smoke test calls the look itself right after the removal, so it does not cover the delay. Closing it would mean reading the folder once more at the final save, which the limit on reads above weighs against (one read for a quiet pass); the window is a fraction of a second after a pass that the person cannot see begin.
- **Known limit: a switch flicked off and on while a pass's final save waits for the file sequence, with the Hub held when the follow-up look comes, and then a quit, leaves the notes on.** The restart disarms, so the first pass afterwards holds every remembered theme all the same.
- **Known limit: the folder checks of `config_sync_files` do not protect a later call from a parent folder swapped for a link.** `KeepConfigCopy` and `WriteFolderMarker` look at the config folder, `config-backups` and the item's folders, then act on paths; a folder replaced by a link between the look and the act would be followed. Nothing calls them yet. Before step 5 or 7 wires them, use descriptor-based `fs::Folder` operations (`OpenBelow`, then calls that name an entry of the open folder).
- **Known limit: a `.sync-marker.new-*` file that a crash left is never removed.** Each write names its own staging file and removes only that one, so a leftover stays (the manual says so). It is a few dozen bytes and no reader looks at it.
- **Known limit: a cancel is looked at before each write starts, and once more right before a removal moves the folder.** A write that has started finishes.
- The gap of section 2 was read from the code, not run.
- Which pairing stays open, and what `MacSync::view().linked` says, while two Profiles are signed in to different accounts.
- Whether two installed channels of Crescent resolve to the same default config folder and both may write it.
- Whether the config watcher reads everything again for a write under `theme-backups/` today.
- What `crescent config check` says of names it does not know in the config folder.
- The iOS app's use of collections: one search, one hit.
- `theme_sync_files.cc:240-345` (`ReadThemeSnapshot` and its helpers) was not read line by line; PR 3's audit covers it.
- **Round 2 of PR 3 was not compiled against Chromium.** `theme_sync_files.cc`, `theme_sync_host.cc` and `theme_sync_smoke.cc` were changed and read, not built; the core (`fs`, the plan and its tests) was built with CMake and `ctest` passes. The Chromium half is built and run by whoever builds Chromium next, with `tools/chromium-sync-core-smoke.py` (which now runs `fs_smoke` as well) and the mutations above.
- **Known limit: an unlooked remembered theme holds every removal of the pass, not only the ones it could change.** The simplest rule that cannot be wrong; a theme that stays unreadable keeps removals from travelling until it can be looked at.
- **Known limit: Settings shows no reason for `HELD`.** The plan answers `HELD` for a theme that could not be looked at (and for every removal it holds back for one), and `ThemeReasonText` (`native/core/sync/theme_host.cc`) returns nothing for it, so a theme stuck on an unreadable folder, or a removal that waits for it, is not explained to the person (the folder problem of the pass says only that the themes folder can't be read, and only when the whole folder is the trouble). Not changed here: the UI is outside this step.
- **Round 3 of PR 3 was not compiled against Chromium either.** `theme_sync_files.cc`, `theme_sync_files.h`, `theme_sync_host.cc` and `theme_sync_smoke.cc` were changed and read, not built or run; the core (`fs`, the plan and their tests) was built with CMake and `ctest` passes.
- **Round 4 of PR 3 was not compiled against Chromium either.** `theme_sync_files.cc`, `theme_sync_files.h`, `theme_sync_host.cc` and `theme_sync_smoke.cc` were changed and read, not built or run; `fs.cc` and `fs_test.cc` were built with CMake.
- **Round 7 of PR 3 was not compiled against Chromium either, and its smoke tests were not run.** It changed `theme_sync_host.cc`, `theme_sync_files.cc` and `theme_sync_smoke.cc` (six new smoke tests; `TimedOutSaveRenewsNoMarker` became `TimedOutSaveRenewsTheMarkerForTheBase`, since a given-up pass now renews the marker for the base it saves). The tests that could change behaviour because `SaveMemory` now renews first when the base moved and the marker was not renewed in the pass are those that save a moved base from a cancelled, given-up or abandoned pass; `BaseMovedWithNothingWrittenRenewsTheMarker` drives a pass to its final save with the file sequence held back, and its timing (the pass that holds the step "none") was not observed.
- **Round 5 and round 6 of PR 3 were not compiled against Chromium either.** Round 6 changed `theme_sync_host.cc`, `theme_sync_files.cc`, `theme_sync_files.h` and `theme_sync_smoke.cc` (seven new smoke tests; `FinishedTakeMovesTheBase` and `CrashAfterAWholeTake` now write the crash state instead of causing it); the core was built with CMake and `ctest` passes.
- **Known limit: marker-first protects copies made before a pass, not copies made during one.** A snapshot of the file system taken in the middle of a pass (after the marker was renewed, between two takes, say) has the new marker and a themes folder that is part way through the pass's changes. Restored later, it reads as the notes' own folder at the generation they carry, and what in it differs from the base is a local edit. Nothing in the folder can tell a copy made then from the folder itself.
- **Known limit: a copy of the themes folder restored from a backup is judged only by its marker.** A restore reads as another folder (no marker, another id, an older generation: the base is forgotten and nothing is sent over a newer version) in every case but these, where it can still be taken as current: the copy was made during a pass (above); the copy has the marker the notes have (made after the last pass that changed the base, so its themes are the base's, or edits made since, which are edits); the base moved by an acknowledged send is on the disk at the generation the pass had until the pass completes or is abandoned (`RecordSentOnFiles`, below); and a first sync into a folder with nothing remembered (no base, so nothing to hold a copy to). A folder restored together with the notes (the whole config folder from one backup) is consistent, and is not judged at all.
- **Known limit (follow-up issue): a first download whose marker renewal failed, while nothing at all is remembered, then a remote edit before recovery, becomes a lasting `DIFFERENT_THEME`.** Where something is remembered the marker is renewed before the first change (3.2, sixth round) and a download over a base is recorded, so this does not happen there. With an empty base (a first sync) the download is on the disk, the marker could not be renewed after it, so no base was saved; if another computer edits the theme before a pass makes the notes again, the folder and the vault differ with nothing in common. Both versions are kept and nothing is overwritten, but the theme does not come back into step by itself. The same for a first download whose notes could not be saved.
- **Known limit (follow-up issue): `RecordSentOnFiles` saves the acknowledged commands before the marker is renewed.** With a themes folder that has no marker and is readable but cannot be written, each pass sends again. Nothing is deleted; the vault takes the same version again.
- **Known limit (follow-up issue): an acknowledged send is saved at the generation the pass has.** `RecordSentOnFiles` saves the base a send moved before the final save renews the marker (a pass that changed a file has renewed it already). A crash between the two leaves the notes with the sent version at the older generation: a copy of the folder from before the edit (same generation), restored then, reads as a local edit of the sent version, and is sent after a newer one if another computer published one. Renewing at the first acknowledgement would take shared state across the copies `OnCommand` posts; not done.
- **Known limit: a change that finds the folder different after the marker was renewed has renewed it for nothing**, and an interrupted take that cannot be finished renews it on each pass that tries again (the schedule of retries bounds them).
- **Known limit (follow-up issue): the uncertainty about a backup lasts one operation.** `Backup::sure` and the "not known" answer of `SameTree` hold back the drop of an older copy only in the operation that met the error, so a comparison that fails can still cost one distinct backup at the next take. Ten are kept, and the person's own folders are never dropped.
- **Known limit (follow-up issue): a base the pass could not save is read again from the disk.** When both computers hold the same new version without either having taken it from the other (both edited a theme to the same bytes), the plan moves the base to it with no file written. If the marker then cannot be renewed (an error), the notes are not saved and the next pass reads the older base from the disk. If the other computer publishes a newer version before a pass saves the notes, this computer's folder reads as a local edit of the older base and is sent over the newer version. The other computer keeps that newer version in its `theme-backups/` when it takes the sent one. Review round 8 of PR 3; it needs an identical independent edit, a marker error and a newer edit before recovery. Where the marker write fails, the problem said is the notes' one, not the folder's (`SaveOnFiles` sets it after `MarkerFirst`).
- **Known limit (follow-up issue, restore-dependent): a take listed as elsewhere is dropped once a later snapshot in the same pass is usable,** even when the original folder was put back between the two reads; and a renewal prepared for a replacement folder is written without a second look at the marker if the original folder is swapped back before the write.
- **Known limit: `ReadThemeFolder` reads the three files one after the other**, so a theme edited while it is read can be seen half of one version; the quiet time and the version check before a write (`TakeTheme`, `RemoveTheme`) are what protect it, as before.
- **Known limit (PR 5): a write to the root `.sync-marker` or under `config-backups/` starts a reload of the config folder.** Chromium's macOS watcher reports only the watched folder, so the service cannot tell these writes from an edit. The reload reads what changed and finds nothing; it is merged with the reload of the config file the same sync write changes. Fix, if needed: config sync tells the service which paths it just wrote.
- The development account service and two test accounts for L5 are assumed to exist, as `docs/qa/two-mac-hub-setup.md` uses them.
- **Known limit (follow-up issue): a queued correction is sent as queued, so a later-format row that arrived meanwhile can be overwritten.** The command was planned from the row the computer had already read. Fixing it needs a conditional write in the protocol.
- **Known limit (follow-up issue): ordinary sync can deliver a queued correction while the link is paused.** The same queued command, sent by a sync that is not the keeper's flush. Fixing it needs a conditional write in the protocol.
- **The second review round of PR 6 was not compiled against Chromium.** `config_sync_link.cc`, `config_sync_glue.cc`, `theme_sync_browser.cc` and `theme_sync_smoke.cc` were changed and read, not built; `dev_record.cc` and its test were built with CMake and `ctest` passes. The protocol tests were run.
