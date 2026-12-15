# Syncing customizations between a person's computers

Design of 2026-12-13. Design only: nothing here is built. Paths are relative to the repository root.
Each statement about existing code is marked **F** (found in the repo), **U** (not verified). Everything else is proposed.

## 0. The model in one page

Every customization has up to three parts. Sync treats each part differently.

| Part | What it is | Examples | Rule |
| --- | --- | --- | --- |
| **Declaration** | Plain data that says what exists | a rule, a menu entry, a widget's title, slot and interval, a mode | Syncs once this computer turns customization sync on. Per entry, by id. |
| **Code** | Anything Crescent would run or inject | hook, widget script, provider script, argv command, SuperBoost JS, a mod's HTML/JS | Opt-in a second time. Travels signed. Arrives disabled. Runs only after the person approves that exact content on that computer. |
| **Binding** | What ties an entry to one machine | absolute paths, executables, OS keys, mouse buttons, agent harnesses and their logins, secrets, grants | Never syncs. Lives in `local/`, in an OS section, or in the OS keychain. |

Four tiers follow:

- **A. Data, in the set.** Syncs when `[sync] customizations = true` on this computer.
- **B. Code, approved per computer.** Needs `[sync] code = true` as well, and an approval on each receiving computer.
- **C. Reference only.** The id, name and a content hash travel; the payload or the binding stays local. The other computer shows "not set up on this computer".
- **D. Never.**

Three further rules:

1. **Nothing syncs until a computer opts in.** This keeps the owner decision of 2026-12-06 (issue #279: "No sync by default"). Tier A means "inside the one opt-in", not "on for everyone".
2. **An entry syncs only if it has an id.** Entries without one stay on the computer where they were written. This is the everyday way to keep something local.
3. **A synced entry that refers to something missing is inert, never an error.** It shows a reason, runs nothing and is not deleted.

The phone ignores all of it (section 3). No protocol version changes: everything uses ops and collections that reader version 2 already has (section 7).

## 1. What exists today (verified)

| Claim | Status |
| --- | --- |
| Config folder `~/.config/crescent/` (`$XDG_CONFIG_HOME`, `%APPDATA%\Crescent\config\`, `CRESCENT_CONFIG_DIR`), with `settings.toml`, `links.toml`, `commands.jsonc`, `keybindings.toml`, `themes/`, `hooks/`, `theme-backups/` | **F** `docs/manual/config-folder.md` |
| `settings.toml` overrides every Profile; Settings writes one key, comment-preserving, with `settings.toml.bak` | **F** same file. "23 keys" not counted: **U** |
| Reset keeps `<file>.bak.<time>`; migrations; `config-status.json` in the data folder | **F** same file |
| Hooks: five events, run without a shell, owner-only files, 30 s limit, macOS and Linux | **F** same file |
| `keybindings.toml` has `[all]`, `[macos]`, `[linux]`, `[windows]`; Settings writes only this computer's section; never syncs as a whole file | **F** issue #282 (closed), issue #279 |
| Theme sync: opt-in per computer, `[sync] themes = true`, 64 themes, 24 KiB each, 1 MiB together, last to reach the Hub wins, edit beats deletion, mass-deletion question, `theme-backups/` (newest 10), `themes/.sync-marker`, which theme a Space uses does not travel | **F** `docs/manual/themes.md`, `packages/protocol/SPEC.md` 6.11, `native/core/sync/theme_sync.h` |
| Theme records are `collection.put`/`collection.delete` in the `settings` collection, head `theme.<id>` plus base64 parts `theme.<id>:<i>`, `minReaderVersion` stays 2 | **F** SPEC 6.11 |
| The reducer already has collections `settings extensions shortcuts routes boosts history`; key `^[A-Za-z0-9_.:-]{1,64}$`; value ≤ 4096 bytes; last `seq` wins per key; `scope` is `all` or `phones` | **F** SPEC 6.4, `native/core/sync/model.cc:26` |
| A new op, node type or collection needs `minReaderVersion ≥ 3`, and a reader below a command's version **stops at it** (`UPDATE_REQUIRED`) | **F** SPEC 3 and 12. Current reader version is 3 (`native/core/sync/model.h:60`) |
| Synced state budget 16 MiB, shared by every device including phones | **F** SPEC 6.8 |
| Hub files: sealed blobs by SHA-256, 1 byte to 12 MiB, `PUT/GET /v2/blob/<hash>`, not in snapshots or the Recovery Kit | **F** SPEC 8.8 |
| A joined desktop may send only theme ops in collections (`ThemeOpsAllowed`, checked when queued and when sent) | **F** `native/core/sync/desktop_replica.cc:770`, SPEC 6.11 |
| The theme memory is bound to vault, device and config folder; another vault "remembers nothing of this one" | **F** `native/core/sync/theme_host.h` (`ThemeMemory`) |
| The account session is per Chromium Profile (`<Profile>/Crescent Cloud/session`); pairings are per account (`crescent.account_replicas`, `Crescent Sync Client <slot key>/`); a computer hosts at most one Hub, owned by one account (`crescent.hub_owner`); a Hub computer cannot sign out | **F** `docs/privacy.md`, `chromium/crescent/replica_slots.h`, `chromium/crescent/mac_sync_policy.h:103` |
| Command layer: actors `user import sync script agent`; `script` denied until granted; the grant table is kept on this device and only a `user` actor edits it; not yet called by the browser | **F** `native/core/command/README.md`, issue #280 |
| The iOS app reads one `settings` key, `snapshots.deleteBefore`, and nothing else from collections | **F** by search of `ios/CrescentMobile/Sync/` (one hit, `SyncTree.swift:90`). A full audit of the app was not done |
| The TOML editor changes or removes one key and refuses arrays of tables (`kUnsupported`); JSONC has a parser and no editor | **F** `native/core/config/editor.cc:280`, `native/core/config/jsonc.h` |
| Earlier plan: "CSS Boosts sync; JS Boosts never sync automatically"; "Extensions (IDs and enabled state): each device installs them itself" | **F** `plan.json` `syncScope` |
| "Hosted-file component" of Crescent Cloud | **U** Not found in this repo's docs beyond the Hub's own files (SPEC 8.8). The accounts service is described in `docs/privacy.md`; it carries no sync data. |
| The customization study (use cases 1–26) | **U** Not in the repo. This design uses the list in the brief. |

One problem found while reading, to fix in PR 1 (section 8): the theme switch `[sync] themes` is per computer, and the memory is per vault. After a switch to another account's vault, nothing is remembered, and SPEC 6.11 says a folder with no record "is sent". So one person's themes would be uploaded to the next account's vault. Derived from the spec's rules; not reproduced in a running build.

## 2. (a) What syncs between computers

### 2.1 New files and where bindings go

```
~/.config/crescent/
  settings.toml  links.toml  commands.jsonc  keybindings.toml     existing
  rules.toml         tab, Space, pin-destination and download rules   [rule.<id>]
  menus.toml         user menus                                       [menu.<dotted.id>]
  layout.toml        sidebar widgets, panels, start page              [widget.<id>] [panel.<id>]
  modes.toml         named sets                                       [mode.<id>]
  boosts/<id>/       boost.toml, style.css, script.js                 SuperBoost
  scripts/<id>       widget, provider, live-folder and command scripts
  mods/<user>.<name>/ manifest.json + HTML/JS                         (issue #280 calls this extensions/)
  hooks/             existing
  themes/            existing
  local/             NEVER SYNCS
    paths.toml       named places on this computer
    agents.toml      agent harnesses on this computer
    *.toml           same shapes as the files above, for this computer only
  .sync-marker       this folder's identity (section 6.4)
  config-backups/    copies kept before sync changes a file
```

New files use **keyed tables** (`[rule.github-prs]`), never arrays of tables (`[[rule]]`). The existing editor can then add, change and remove one entry and keep every other byte, and the id is part of the syntax. Order is a field (`after = "<id>"` or a position key), not text order.

`local/` is an overlay: Crescent reads `rules.toml`, then `local/rules.toml`, and the local one wins per id. A person who wants a rule on one computer only puts it there.

`local/paths.toml`:

```toml
[paths]
invoices = "/Volumes/Work/Finance/Invoices"
notes    = "~/Documents/Notes"
```

A synced entry names a place, never a path outside home:

```toml
[rule.invoices]
when = { download = true, site = "billing.example.com" }
save_to = "{path:invoices}"
rename = "{date}-{site}-{name}"
```

Path rules for a synced entry:

| Written as | Treatment |
| --- | --- |
| `{path:name}` | Portable. Resolved from `local/paths.toml` on each computer. |
| `{downloads}`, `{documents}`, `{desktop}`, `{home}` | Portable. The OS's own folders. |
| `~/…` | Portable on macOS and Linux; on Windows it maps to the profile folder. |
| Any other absolute path | The entry is **held, not sent**: "This rule names a folder on this computer. Give the folder a name to sync it." One click writes the name into `local/paths.toml` and rewrites the entry. |

### 2.2 When the other computer lacks something

| Missing | What the entry does | What Settings says |
| --- | --- | --- |
| A `{path:name}` with no value here | Rule is skipped; a download goes to the default folder | "Invoices: choose a folder on this computer" with **Choose…** |
| A script not approved or not present | Widget shows a quiet placeholder; provider gives no rows; command is listed, greyed | "Waiting for your approval" or "Not on this computer" |
| A Space or folder named by a rule | Rule is skipped; Cmd+D pins where it would without the rule | "No Space named Work on this computer" |
| A command id this version does not have | Binding or menu entry is ignored | "Needs a newer Crescent" |
| An entry for another OS | Not loaded | Nothing |
| A mod that is not installed | Panel slot is empty | "Reader panel is on Mac mini. **Install here…**" |
| An agent harness | Not listed | Nothing |

All of these appear in `config-status.json` under `sync.entries[]` with a `reason` code, as `themeSync` does today.

### 2.3 Classification

| # | Kind | Declaration | Code | Binding | Tier |
| --- | --- | --- | --- | --- | --- |
| — | `settings.toml` | each key | — | `[sync]` table; any key a future list marks machine-only | **A** per key. `[sync]` is **D** |
| — | `links.toml` | each route with an id | — | — | **A** per entry. Routes without an id stay local |
| — | `commands.jsonc`, URL entries | each `user.*` entry | — | — | **A** per entry |
| — | `keybindings.toml` | `[all]`, `preset`, `omit_defaults` | — | `[macos]` `[linux]` `[windows]` | `[all]`: **A** behind its own switch `[sync] keys`, off unless asked. OS sections: **D** |
| — | themes | built | — | — | unchanged (own switch) |
| — | which theme a Space or Profile uses | — | — | — | unchanged (not synced) |
| — | `hooks/` | the event name | the program | paths inside it | **B**, text scripts only; binaries **D** |
| — | backups, `.bak`, markers, migration markers, `config-status.json` | — | — | — | **D** |
| 1 | Sidebar widgets | id, title, slot, interval, `run` | the script | — | decl **A**, script **B** |
| 2 | Side-panel mods | which panel sits where | the mod | enabled state | decl **A**, mod **B**, enabled state **D** (off after install) |
| 4 | Commands that chain ids | the chain | — | — | **A** |
| 4 | Commands that run argv | title, aliases | the argv | executable path | **B** (the argv is code) |
| 5 | Command-bar providers | id, prefix, title | the script | — | decl **A**, script **B** |
| 6 | User menus | each entry by dotted id | — | — | **A** |
| 7 | Tab and Space rules, pin destination | each rule | — | Space and folder are named, resolved here | **A** |
| 9 | Live Folders fed by a script | the folder, its interval | the script | — | decl **A**, script **B**; generated items **D** (section 9, decision 6) |
| 11 | Download rules | pattern, rename template | — | folder | **A** with `{path:…}`; absolute paths held |
| 12 | SuperBoost CSS | site pattern, CSS | (CSS with remote `url()` or `@import`) | — | **A** when it loads nothing remote; otherwise **B** |
| 12 | SuperBoost JS | site pattern | the script | — | **B**, strictest prompt; never auto-approved |
| 13 | Theme outputs | the template | — | the file it writes into | template **A**, target **C** (chosen per computer) |
| 14 | Start page mod | "start page = mod X" | the mod | — | decl **A**, mod **B** |
| 18 | Sequences, hold | as `[all]` bindings | — | — | with `[sync] keys` |
| 18 | Mouse buttons, gestures | — | — | device | **D** |
| 19 | Modes | each mode's contents | — | which mode is active | modes **A**; the active mode **D** |
| 21 | CLI, control socket, script grants | — | — | all | **D** |
| 22 | Agent skills and their links | — | — | all | **D** (shipped skills come with the app) |
| 23 | Look tools | — | — | output | **D** |
| 24 | Crash → ask my agent | — | — | harness | **D** |
| 25 | Config history ("dots") | — | — | — | **D** local; bundles are files the person moves |
| 26 | Safe mode, config check | — | — | — | **D**; safe mode also pauses sync and all synced code |
| new | Agent harness panel | the key that opens it (a binding) | — | harness list, logins, chats | **D**, except the binding under `[sync] keys` |
| 10 | More hook events (Later) | — | as hooks | — | **B** |
| 15 | Mini-apps (Later) | as mods | as mods | their site data | **B**; site data **D** |

Linux and Windows add nothing to the model: the OS sections and `local/` already carry what differs. A code item records the OSes its author ran it on (`os`), and the approval prompt on another OS says so.

## 3. (b) The phone

**I agree: none of this goes to the iPhone app now.** Three reasons beyond looks:

1. Nearly every kind needs something a phone lacks: a shell, a sidebar, a command bar with providers, the extension sandbox, a config folder.
2. Code on the phone would need the same approval design on a small screen, and App Store rules restrict downloaded code.
3. The phone already pays for these records. They sit in the same 16 MiB state it downloads and keeps (**F** SPEC 6.8). So the design keeps them small and puts code in Hub files, which a phone never fetches.

**What the phone must do today: nothing.** Records are `collection.put` in existing collections with `minReaderVersion` 2. The shared core stores them; the app reads only `snapshots.deleteBefore` (**F**). This is the same path theme records already take.

Two things must never be done, because each would stop or split older phones:

- raising `minReaderVersion` on a config command (**F** SPEC 3: the replica stops at it);
- adding a `scope` value such as `desktops` (**F** `model.cc:466`: an old reducer calls it `INVALID_OP` and a new one applies it, so the replicas no longer agree).

**Worth sending later, with conditions:**

| Subset | Condition |
| --- | --- |
| A theme's palette (accent, background ramp, light or dark) to tint a Space on the phone | The phone app has a Space colour design of its own, and the owner approves it. The records are already there to read. |
| Link routes and pin-destination rules ("pages from github.com go to Work/Code") | The phone gains a matching feature (Share extension choosing a Space). Only rules whose conditions exist on iOS: site and URL patterns. Rules with windows, splits or downloads are skipped. |
| URL-template commands (`gh {query}`) | The phone has a search field that takes aliases. |
| Content-blocking switches | Already planned as shared settings (`plan.json` `syncScope`, "Mobile settings"). Separate work. |

Never to the phone: code of any kind, keybindings, layout, menus, modes, mods.

When a subset is taken up, the phone reads the existing records. No new record is needed, and each record's `v` lets the phone skip formats it does not know.

## 4. (c) Signing out and signing in as someone else

### 4.1 Four owners

| Thing | Belongs to | Today |
| --- | --- | --- |
| Config folder | the OS user | **F** outside the browser data folder; survives Profile deletion |
| Chromium Profile | a slice of the OS user's browsing | **F** the account session is stored per Profile |
| Crescent account | a person's identity across devices | **F** one pairing slot per account |
| Hub vault | the account's synced data | **F** one Hub per computer, one account |

The config folder is shared by every Profile on the computer (**F** issue #282: "muscle memory belongs to the person"; #279: `settings.toml` "applies to every Profile"). So it cannot follow whichever Profile is signed in.

### 4.2 The rule

**The config folder belongs to the OS user. Signing out or in never changes a file in it. Customization sync links the folder to exactly one account at a time, and nothing crosses to another account without the person saying so.**

Concretely:

- The link is `config_sync.owner = <account id>` plus the vault id, in Local State (per computer, not in the config folder, so a dotfile copy cannot carry it). `[sync] customizations`, `code`, `keys` and `themes` say *what* syncs; the owner says *with whom*.
- **Sign out:** files stay. Sync pauses. The owner link, the memory and the approvals are kept, so signing in again as the same account resumes with no question and no deletion (the same promise `cloud_account.h:83` makes for pins).
- **Sign in as the same account:** resume.
- **Sign in as another account** (in any Profile) while the folder is linked to the first: sync stays paused for the new account and Settings › Account shows one question.

```
This computer's customizations sync with ana@example.com.

You are now signed in as ana@work.example.

  ( ) Keep them with ana@example.com
      Nothing is sent to ana@work.example. Sync resumes when you
      sign in as ana@example.com again.                       [default]

  ( ) Sync them with ana@work.example instead
      The 14 rules, 3 menus and 2 modes on this computer are added to
      ana@work.example's other computers. Nothing is removed here.
      Scripts and mods are not sent until you choose them.

                                              [ Cancel ]  [ Continue ]
```

- **Moving the link** is an additive merge, as "Add this Mac's Spaces to my Hub" is for pins (**F** `docs/design/mac-to-mac-sync.md` 3.2). The first pass deletes nothing (theme sync's `HoldThemeDeletions`). The old account's vault keeps its records. This computer stops being a source for them.
- **Code never moves automatically.** After a move, nothing in tier B is sent until the person picks items in the first-send list (section 5.3).
- **Two accounts signed in at once in two Profiles:** the folder is linked to one. The other account's Settings row says "Customizations on this computer sync with ana@example.com."
- **The Hub computer** cannot sign out (**F** `mac_sync_policy.h:103`), so its link never changes except through a Hub move, which keeps the vault (**F** SPEC 8.9) and therefore the link.

### 4.3 Cases

| Case | Result |
| --- | --- |
| Work and personal accounts, one OS user | One folder. Customizations are the same in both Profiles (already true today). They sync with one account, the first to turn it on. For per-account differences the person uses Modes or `profile = "Work"` on an entry (as `links.toml` has, **F**). |
| Shared computer, separate OS users | Separate folders. Nothing to do. |
| Shared computer, one OS user, two people | Not a case the config folder can serve: both already share hooks and keybindings. The question above defaults to "Keep", so the second person's vault receives nothing, and their own customizations do not arrive here. Advice in the manual: use separate OS users. |
| Second account turns on theme sync | Same question. This closes the upload described at the end of section 1. |
| The first account's items after a move | They stay in the folder as ordinary local files. No "belonged to" mark is kept on entries; the old vault still has its copies. |
| Approvals after a move | Kept. An approval is "this content may run on this computer". It is keyed by content hash, not by account. |
| `themes/.sync-marker` and the new root `.sync-marker` | Kept. They identify the folder, not the account. The memory is per vault (**F**), so the new vault starts with nothing remembered and may not delete. |
| `theme-backups/`, `config-backups/` | Kept, never sent, never deleted by sync. |
| Deleting the account, or the Hub removing this computer | As sign out. |

## 5. (d) Security

### 5.1 Threats

| Attacker | Can do today | Must not gain |
| --- | --- | --- |
| The Hub host or its network | Store, withhold, replay or drop ciphertext. Cannot read or forge: envelopes are sealed and signed (**F** SPEC 3). | Code execution. Showing an old, once-approved version again is possible and accepted: that version was approved. |
| One compromised member device | Holds the vault key. Can write any record (**F** SPEC 6.11: "any member can write them"). | Code execution on the other computers. This is the case the design is for. |
| Whoever controls the account or the accounts service | Can add a device (**F** `docs/privacy.md`). | The same: a new device is a member, so it is the row above. |
| Local malware as the same OS user | Can already write `hooks/` and run anything. | Out of scope, but sync must not carry its work to other computers unseen. |

### 5.2 The rule

**No byte that arrives through sync is executed, injected or loaded as a mod until the person approves that exact content on that computer, in Crescent's own window.**

How:

1. **Quarantine.** Incoming code is written to `<data folder>/Crescent Sync/incoming/<kind>.<id>/<hash>/`, outside the config folder. The loader, the hook runner and the watcher never look there. So everything inside the config folder was put there by the person, or approved by them.
2. **Content hash.** A code item is a manifest `{files:[{path, sha256, bytes, exec}], kind, id, match?, permissions?}`. Its hash is SHA-256 of the manifest's canonical JSON. Approval names the hash. Any change, including to a boost's site pattern or a mod's permissions, is a new hash.
3. **Author signature.** The record carries `author` (device id) and `sig`: ECDSA by that device's key over `"crescent/v2/code" 0x00 ‖ CJSON({vault, key, hash, n})`. The receiver checks it against the membership chain. This tells the person which computer the code came from, and it lets a later revocation matter. It needs one new host call in the core (sign and verify a statement with a domain label); **F** the C interface has none today.
4. **Approval store.** `<data folder>/Crescent Sync/code-trust` in the sealed store the sync keys use (**F** `chromium/crescent/sync_sealed_store.h`): `{"<kind>.<id>": {hash, n, author, approvedAt}}`. Never synced. Never in the config folder.
5. **Who may approve.** Only a click in the browser's own UI. The command layer already says only a `user` actor edits grants (**F**); approval is a grant of the same class. The CLI, a script actor, a mod and an agent chat cannot approve, and the prompt is not reachable through the control socket or `chrome.crescent`.
6. **Install disabled.** After approval of a mod, it is installed and off; turning it on is a second, ordinary step. Scripts and boosts are on after approval, because the approval was about running them.
7. **Counter.** `n` rises with each version from an author. A record with a lower `n` than the approved one is shown as "an older version", never applied silently.
8. **Revocation.** When a device is revoked, approvals whose author is that device are suspended on every computer until the person looks again. The files stay.
9. **No standing trust.** There is no "always trust my Mac mini". That switch is the remote-execution path with one extra click.

### 5.3 Sending

Code is sent only when `[sync] code = true` **and** the person has picked the item. The first time, and whenever new code appears in the folder, Settings › Account shows:

```
Share scripts with your other computers?

  [x] scripts/ci-status        widget     42 lines
  [x] boosts/github-wide       CSS + JS   github.com
  [ ] hooks/download-finished  hook       Looks like it holds a secret (line 7)
  [ ] scripts/deploy           command    Names a folder on this computer (line 3)

They stay off on each computer until you approve them there.
                                                   [ Not now ]  [ Share ]
```

Picked ids are remembered in Local State. An item that fails the secret check cannot be ticked until the line is fixed.

### 5.4 The approval prompt on the receiving computer

```
"ci-status" changed on Mac mini
Widget script · runs every 60 s on this computer · written on macOS

  scripts/ci-status                              3 lines changed
  - curl -s https://ci.example.com/api/status
  + curl -s https://ci.example.com/api/v2/status | jq -r .state

  Uses: the secret GITHUB_TOKEN (set on this computer)
  Signed by Mac mini (device 7Hq2…)   Version 4, you approved version 3 on 2 Dec

            [ Show whole file ]   [ Not now ]   [ Use on this computer ]
```

For SuperBoost JS the header reads "Runs inside pages on **github.com** while you are signed in there", and the button is enabled only after the diff has been scrolled to its end. For a mod it lists `chrome.crescent` permissions and marks added ones. A first version shows the whole file instead of a diff. "Not now" keeps the old approved version running.

### 5.5 Data is not harmless either

Tier A is data, but data can still send someone somewhere. Limits, checked on send and on receipt (as theme records are, **F**):

- URL commands and routes: `http`, `https` only; no `javascript:`, `data:`, `file:`.
- CSS in tier A: no `url()` with a remote address, no `@import`. Otherwise it is tier B.
- Rules cannot name a script; a rule that runs something is a command with argv, which is tier B.
- Settings keys: only keys in the shipped map (**F** `native/core/config/settings_map.cc`), each with its allowed values.
- Every record is untrusted input: exact shape, size, id pattern, parse check. A bad record is ignored, never deleted or overwritten.

### 5.6 Secrets

**Convention.** Secrets are never written in synced files.

- Stored by name in the OS keychain (`crescent secret set GITHUB_TOKEN`, or Settings › Advanced › Secrets). On Linux without a secret service: `local/secrets.env`, mode 0600.
- A script declares what it needs: `secrets = ["GITHUB_TOKEN"]` in its widget or command entry. It gets `CRESCENT_SECRET_GITHUB_TOKEN` in its environment. Nothing else gets it.
- URL templates use `{secret:NAME}`. The value is filled in at use, never stored in the entry.
- Anything under `local/`, and any file named `*.local.*`, never syncs.

**Detection**, run before every send, on data and code:

- known token shapes: `ghp_`, `github_pat_`, `sk-`, `xox[abp]-`, `AKIA…`, `AIza…`, JWTs, `-----BEGIN … PRIVATE KEY-----`;
- `Authorization:` or `Bearer` followed by a value;
- URLs with `user:password@`, or a query parameter named like `token`, `key`, `secret`, `password`, `sig`, `auth` with 16 or more characters;
- an assignment to a name like those with a long random-looking value.

A hit holds the item: "Looks like it holds a secret (line 7). Move it to a secret, then it will sync." For code there is no override. For data there is "Send anyway", remembered for that content hash. Detection is a net, not a guarantee; the manual says so.

## 6. (e) Conflicts and merging

### 6.1 Per kind

| Kind | Unit | Rule |
| --- | --- | --- |
| `settings.toml` | one key | Last to reach the Hub wins, per key. Applied with the existing one-key editor, so comments stay. |
| `rules.toml`, `menus.toml`, `layout.toml`, `modes.toml` | one entry (`[kind.<id>]` table) | Last wins per entry. The whole table text travels, comments inside and directly above it included. |
| Order of rules and menu entries | a position key per entry | Position keys already exist (**F** SPEC 5, `native/core/sync/pos.h`). A move changes one entry's key. Entries without sync keep their place relative to their neighbours. |
| `commands.jsonc` | one entry by `id` | Last wins per entry. Needs a JSONC entry editor (not built). Until then: whole-file, last wins, with a copy kept. |
| `links.toml` | one route by `id` | Last wins per entry; needs an editor for one `[[route]]` (not built) or routes with ids moving to keyed tables. Until then routes stay local. |
| `keybindings.toml` `[all]` | one chord | Last wins per chord. `""` (unbound) is a value, not a deletion. |
| Themes | one theme | Unchanged. |
| Code items | one item, whole | Last wins as *offered*. What runs is what this computer approved. Two computers editing the same script offline: the later one becomes the offer everywhere, the earlier author keeps their own running version and a copy, and sees the diff. |
| Boost | one boost folder | As a code item; the CSS-only part as an entry. |

No three-way text merge inside an entry. The three-way part is the *plan*, as in theme sync: folder state, record state, and the remembered common version decide who changed. A true merge of two edits to one rule would guess; a kept copy and a notice do not.

### 6.2 Rules carried over from theme sync

- **Memory:** per vault, device and config folder, the hash each entry and its record last had in common.
- **An edit beats a deletion.**
- **A missing record never deletes.** Only an explicit deleted head does.
- **The first pass after turning sync on deletes nothing.**
- **Quiet time:** a file is read 10 seconds after its last change, so a half-saved file is not sent.
- **Mass deletion:** if a pass would delete every synced entry of a file (two or more), or more than 25 entries and a quarter of all synced entries (the numbers the Mac-to-Mac work uses for pins, **F** `plan.json` DEC-SYNC-MACS), nothing is deleted until the person answers **Delete everywhere** or **Bring them back**. Reset, an emptied file and a deleted file all land here.
- **Copies:** before sync changes a file it keeps the old one in `config-backups/<file>/<UTC time>/`, newest 10.
- **Links:** a file that is a symlink or has a hard link is neither written nor sent, and neither is anything under a linked folder (**F** the rule for themes and for Settings writes).
- **A broken file** (does not parse) is not sent and not written; the last good values stay (**F** existing loader rule).
- **A later format** (`v` not known) is ignored and never overwritten.

### 6.3 Comments and layout

- An entry's text is what travels, so its own comments travel with it.
- Comments between entries, the file header and blank lines are not synced; each computer keeps its own.
- A new entry from another computer is appended at the end of its file with one comment line above it: `# from Mac mini, 2026-12-13`.
- The editor changes only the bytes of the entry it replaces.

### 6.4 The folder marker

`~/.config/crescent/.sync-marker` (folder id and generation), the same idea as `themes/.sync-marker`. If the folder was replaced (a restore, a dotfile checkout, a new disk), the marker is missing or does not match the memory, so nothing remembered counts and nothing is deleted anywhere.

### 6.5 OS sections

Not synced, so no conflict. If decision 3 in section 9 goes the other way: an OS section's records carry `os` and are applied only on that OS.

## 7. (f) Transport and storage

### 7.1 Records

All `collection.put` / `collection.delete`, `scope: "all"`, `minReaderVersion` 2, actor `{"type":"user","name":"config-sync"}`. One entry is one command, so it applies at one `seq`.

| Collection | Key | Holds |
| --- | --- | --- |
| `settings` | `set.<key path>` | one `settings.toml` key |
| `settings` | `cfg.<kind>.<id>` and `cfg.<kind>.<id>:<i>` | an entry of `rule`, `menu`, `widget`, `panel`, `mode`, `cmd` |
| `routes` | `route.<id>` | a `links.toml` route |
| `shortcuts` | `key.<chord with + written as ->` | an `[all]` binding |
| `boosts` | `boost.<id>` | a boost's pattern and CSS |
| `extensions` | `code.<kind>.<id>` | a code item's head (`hook`, `script`, `boost`, `mod`) |
| `settings` | `dev.<device id>` | what a computer is and can do |

An id that would make the key longer than 64 characters is not synced, with reason `ID_TOO_LONG`.

**An entry:**

```json
{"op":"collection.put","collection":"settings","key":"cfg.rule.github-prs","scope":"all",
 "value":{"v":1,"hash":"9c1f…","bytes":212,"pos":"a4","text":"# PRs go to Work\n[rule.github-prs]\nwhen = { site = \"github.com\", path = \"/*/*/pull/*\" }\nspace = \"Work\"\npin_to = \"Code/Reviews\"\n"}}
```

A larger entry (over about 3 KiB) uses `"parts": n` and part rows, exactly as themes do. Limit 24 KiB per entry.

**A deletion:** `{"v":1,"deleted":true,"hash":"<of the version deleted>"}`.

**A code item's head:**

```json
{"op":"collection.put","collection":"extensions","key":"code.script.ci-status","scope":"all",
 "value":{"v":1,"hash":"51ab…","bytes":1840,"n":4,"os":["macos"],
          "file":{"hash":"e07c…","key":"<base64 file key>"},
          "author":"7Hq2mZk0QmV3c1p4dGhhUQ","sig":"<base64, 64 bytes>"}}
```

`file` names a sealed Hub file (SPEC 8.8) holding the item's files as one archive, sealed with `SealFile` like a page snapshot (**F** `native/core/sync/envelope.h`). The phone never fetches it.

**A computer:**

```json
{"key":"dev.7Hq2mZk0QmV3c1p4dGhhUQ","value":{"v":1,"os":"macos","name":"Mac mini","cfg":1,"code":1}}
```

It lets Settings say "MacBook Pro has not turned this on" or "needs a newer Crescent". It grants nothing; any member can write it.

### 7.2 Changes to existing code

| Change | Where | Gate |
| --- | --- | --- |
| Generalise the head-and-parts record and the three-way plan from themes to "entries" | `native/core/sync/theme_sync.{h,cc}` → a shared `record_sync` | none: same ops |
| Widen the joined-desktop guard from theme keys to the key patterns above, each with its exact value shape | `ThemeOpsAllowed` → `ConfigOpsAllowed`, `desktop_replica.cc:770` | none |
| An action like `themeRecords` that answers the config records alone | `desktop.cc:786`, `desktop_replica.cc:920` | none |
| Sign and verify a statement with a domain label | `crescent_sync.h` (ABI version 2) | desktop only |
| File sweeps must count `code.*` heads as naming a file | wherever unnamed files are deleted | **must ship before any code item is uploaded** |
| SPEC 6.12 "Config records", 6.13 "Code items", and vectors | `packages/protocol` | a comment on #65, as the README requires |

On the file sweep: **F** SPEC 8.8 lets any member delete files "nothing names any more", and today only captures name files. **F** the only deleter found is `DeleteNotedFiles` in `native/core/sync/desktop.cc`, which deletes files of purged Profiles and nothing else. No general sweep was found in the browser or the iOS app (**U**: not an exhaustive audit, and the 30-day reclaim work may add one). An older build with a general sweep would delete code files. A deleted file is only an availability loss: the head still has the hash, the receiver reports "not available", and the author puts it back.

### 7.3 Size limits

| Thing | Limit | Why |
| --- | --- | --- |
| One entry | 24 KiB | theme precedent |
| All config entries in the synced state | 1 MiB (themes have their own 1 MiB) | the phone holds the state; 16 MiB is shared with pins |
| Entries | 2,000 | keeps a pass bounded |
| One code item | 2 MiB, 200 files, text and images only | fits one Hub file (12 MiB limit) |
| All code items | 32 MiB of Hub files | the Hub host's room is its own setting (**F**) |
| A mod with binaries, `node_modules` or symlinks | not synced | review is impossible |

A sender never sends what would pass a limit, and never a command that could pass the state budget (theme rule, **F**).

### 7.4 Older and other clients

| Client | Sees | Does |
| --- | --- | --- |
| iPhone, any build | records in its state | ignores them |
| Desktop before this work | the same | ignores them; its guard refuses to *send* them, which is right |
| Hub of any version | ciphertext | nothing |
| Hub without the file routes | — | `UNAVAILABLE`: data syncs, code does not; Settings says so |
| Newer client, record `v` 2 | — | this version ignores it and never overwrites it |

### 7.5 History ("dots", use case 25)

Two different things:

- **Local history, not synced.** A content-addressed store in `<data folder>/config-history/`: a dot on every change, with who made it (`you`, `Settings`, `script`, `sync from Mac mini`). Diff and restore work per file or per entry. A restore is an ordinary local edit, so it syncs like one.
- **Synced history: none in the first version.** The Hub journal is one already until it is compacted. Each computer's `config-backups/` and local dots cover "get back what sync replaced". A synced history would put every version of every script in the vault, and every device would carry it.

Bundles (`.crescent-bundle`) are files. Importing one goes through the same quarantine and approval as synced code, so there is one trust path, not two.

## 8. (g) Phases

| PR | What | Ships alone because |
| --- | --- | --- |
| **1. Account link and entry engine** | `config_sync.owner` and the question in 4.2, applied to theme sync too (closes the upload in section 1). Root `.sync-marker`, `config-backups/`. The shared record-and-plan code lifted from theme sync. `dev.<id>` records. No new kind syncs yet. | It fixes a real gap and changes nothing visible for a one-account user. |
| **2. Settings keys and keyed-table entries** | `[sync] customizations`. `settings.toml` per key. `rules.toml` and `menus.toml` per entry, with `local/` and `{path:…}`. SPEC 6.12 and vectors. Widened guard. | Rules (Core 7, 11) and menus (Core 6) are the first new files; they should be born with ids and sync. |
| **3. Secrets and the held list** | Keychain secrets, `{secret:…}`, the scanner, "held, not sent" reasons in Settings and `config-status.json`. | Must exist before any script can be shared. Useful for local scripts on its own. |
| **4. Code items: trust first, transport second** | Quarantine, manifest hash, approval store, the prompt and diff, statement signing. First used for **bundle import** (Core 25), then for sync of `scripts/` and `hooks/` behind `[sync] code`. File-sweep rule. SPEC 6.13. | The trust path is needed for bundles even if code sync were never turned on. |
| **5. Boosts and mods** | SuperBoost CSS as entries, JS and mods as code items with their own prompts. Layout, modes, `commands.jsonc` per entry (JSONC editor). | Each is one more kind on the engine. |
| **6. Keys, and local history** | `[sync] keys` for `[all]`. Dots with "sync from …" labels. | Optional; last. |

**Build first:** PR 1, then PR 2. The Core picks all create new files, and it is far cheaper to give them ids, keyed tables and `local/` on day one than to retrofit. PR 4's trust half should land before widgets, providers and SuperBoost JS ship at all, even locally, because bundle sharing needs it.

Each browser PR is live-tested with two `.dev` test copies and a development Hub, as theme sync was.

## 9. (h) Decisions for the owner

| # | Decision | Recommendation |
| --- | --- | --- |
| 1 | Is customization sync one switch per computer, or offered on by default when a second computer joins? | One switch, off. Offer it once in Welcome on a joining computer ("Bring your rules and menus from Mac mini?"). This keeps the 2026-12-06 decision. |
| 2 | May code sync at all? | Yes, behind a second switch, with approval per computer and no standing trust. If not, PR 4 still ships for bundles. |
| 3 | Keybindings: `[all]` only, or OS sections to computers of the same OS too? | `[all]` only, own switch, last PR. Two Macs often have different keyboards, which is why the file is per computer. |
| 4 | Where do secrets live? | OS keychain by name; `local/secrets.env` only where there is no secret service. |
| 5 | Signing in as another account: default answer? | "Keep them with the first account". Moving is explicit and additive. |
| 6 | Live Folders fed by a script: do the generated items sync as pins? | No. Each computer that approved the script fills its own folder. Otherwise two computers publish the same items and fight, and the phone shows duplicates. Revisit with a "this computer feeds it" choice. |
| 7 | SuperBoost CSS in tier A? | Yes, when it loads nothing remote. Anything else is treated as code. This keeps the earlier plan ("CSS Boosts sync, JS never automatically"). |
| 8 | New files as keyed tables (`[rule.<id>]`) rather than `[[rule]]`? | Yes. It makes per-entry sync and Settings edits possible with the editor that exists. |
| 9 | Entries without an id stay local? | Yes. Settings gives every entry it writes an id; hand-written ones opt in by having one. |
| 10 | A synced history of customizations? | Not now. Local dots plus backups. |
| 11 | The phone: confirm nothing now; palette and site rules later on the conditions in section 3? | Yes. |
| 12 | Folder name for mods: `mods/` (the study) or `extensions/` (issue #280)? | Pick one before PR 5. `mods/`, since they are not store extensions. |
| 13 | May "Send anyway" exist for data the secret check holds? | Yes for data, never for code. |

## 10. Not verified

- The customization study itself; use-case numbers are from the brief.
- "23 keys" in `settings.toml`.
- Any Crescent Cloud hosted-file service. This design uses only the Hub's own files.
- Whether any shipped build runs a general sweep of unnamed Hub files.
- A full audit of what the iOS app reads from collections (one search, one hit).
- The account-switch theme upload in section 1: derived from SPEC 6.11 and `theme_host.h`, not run.
- Issue #274's text is older than `plan.json` DEC-HUB-MOVE (2026-12-07), which says phase 1 of the Hub move is built; this design relies only on the move keeping the vault id (SPEC 8.9).
