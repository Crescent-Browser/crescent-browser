<!-- Copyright 2026 Crescent Authors. MIT License. -->
# v0.2.0 design: look tools, crash note, history, undo and sharing (step 8)

Design for step 8 of `docs/plans/customization-v0.2.md` without the agent chats (use case 27), which come after v0.2.0 and are designed in `cli-and-agents.md`. This covers use cases 23, 24 and 25, and phase 6 of sync. Row 8.8, the core of history and undo, is built. So are the commands of row 8.9, which use it.

- **(F)** marks a claim about existing code that was read in the source. It was not run.
- **(U)** marks a guess, or something that was not checked.
- Everything else is a proposal.
- Short names: `config/` is `native/core/config/`, `browser/` is `chromium/crescent/`. "Pristine" is Chromium 160 without our patches.

## 0. One page

1. **History.** Crescent keeps every version of the config folder's text files on this computer, in its data folder. Settings lists the changes, with who made them as far as Crescent can tell.
2. **Undo.** Settings can undo one change, or put everything back to before a change. A file that was edited since is left alone by the first and named. The CLI can list and show changes at any time, and restore one file while Crescent is closed.
3. **Look tool.** `crescent theme look <id>` draws a theme that is in `themes/` but not in use, writes a light and a dark picture, checks contrast, and exits 1 when a check fails. For a SuperBoost, a throwaway session already does the job: a recipe in the skill, no code. For pages and mods: nothing new.
4. **Crash note.** After a crash, a button opens a short text that a person can read, copy, save, and hand to any tool. Crescent sends nothing and starts nothing.
5. **Sharing.** A person picks items in Settings and saves one `.crescent-bundle` file. Opening one adds only what is new and cannot run. Mods and scripts of SuperBoosts go through the quarantine and approval that exist.
6. **Nothing here changes `packages/protocol/` or `native/core/sync/crescent_sync.h`.** Section 6 names what would.
7. **The order:** history, then crash note and look tool, then sharing. Sharing may slip to a later 0.2 release without harm to the rest.

## 1. History

### What the person sees

1. Settings > Advanced > **Changes** lists the newest changes by day: the time, the files, the source. "14:02 · keybindings.toml, 1 theme · a file edit".
2. A click opens the change: each file with its diff, and the buttons of section 2.
3. **Forget history…** deletes every kept version after a question, and starts again from the files as they are.
4. In a terminal: `crescent config history [--days <n>] [--json]` and `crescent config diff <n>`.

`crescent history` stays unused: in the channel's rules that word means browsing history **(F)**.

**The source** is one of: `Settings`, `sync`, `approval` (code from elsewhere), `update` (a migration), `undo`, `shared file`, `while Crescent was closed`, or `a file edit`. Crescent cannot tell a person's editor from an agent's, and the manual says so.

### What exists

- One service reads and watches the folder. All its disk work is on one sequence. Every change ends in `Worker::Reload` or `Worker::ReloadAfterChange` (`browser/config_service.cc:2654`, `:2056`) **(F)**.
- Stamps say when a folder of the config folder changed (`config/mods_stamp.h`, the `LookAt…` functions of the worker) **(F)**.
- `DiffLines` and `DiffSummary` (`config/reset.h`), at most 400 lines; `DiffBox` draws one (`browser/settings_view.cc:1435`) **(F)**.
- `LooksLikeSecret` gives the line and the kind of a secret, never its text (`config/secret_scan.h`) **(F)**.
- `Sha256Hex` (`config/migrations.h:35`) **(F)**.
- Backups today are one `<file>.bak` for each file Settings writes, and `<file>.bak.<time>` for Reset and migrations **(F)**. They stay as they are.

### What is new

**The store**, `config/config_history.{h,cc}`: portable core, POSIX only like the file layer, in `<data folder>/config-history/`, folders 0700 and files 0600.

```
objects/<sha256>     the bytes of one version of one file
index.jsonl          one line for each change, only ever added to
```

```json
{"v":1,"n":12,"at":1790000000,"source":"settings","files":[{"path":"settings.toml","before":"<sha256>","after":"<sha256>"}]}
```

- `before` or `after` is `null` where there was no file. `n` only grows, and is what the CLI takes.
- The first line is a **base**: `"source":"base"`, the config folder's path, and every file as it is. The state at any `n` is the base and the lines after it. Another config folder starts with a new base.
- Objects are written and flushed before the line that names them. A torn last line is ignored, and cut off at the next write.
- **One writer:** the config service's file sequence. The CLI only reads, but for `config restore`, which works only while Crescent is closed (section 2). Both take the lock of the data folder (`Folder::TryLock`): the browser for as long as its recorder lives. A run with its own `--user-data-dir` has its own store.

**As built (row 8.8).** `config_history.h` is right where this section differs.
- A held version is written on its side of the change, `"before":{"held":"secret"}`, because the other side can be kept. A mod is `{"mod":"<stamp>"}`.
- There is a fourth reason, `"link"`: a link, a file with a second name, or something that is no file. Without it, a file that became a link would be said to be removed.
- One look can make several changes, one for each source.
- The index has a bound too (16 MiB), and one look keeps at most 32 MiB.
- A failure to record is tried again at the next look, not only at the next change.
- A history that a later version wrote is left alone, and nothing is recorded.
- A file whose **name** looks like it holds a secret is left out, and the answer says how many were. If the config folder's path is such a name, nothing is recorded.
- If the present files alone are over a bound, nothing is recorded, and Settings says so. An oversized base is not kept.
- A source is noted with the bytes that are about to be written (`NoteWrite`), not with the path alone. An edit that comes in between is a file edit.
- Forget renames the store to `config-history.forgotten` first. While that is there the removal is not finished, and the next start ends it. It does that before it looks at the config folder, and says so when it cannot.
- **Only what is ours is removed.** Before the store gets its other name, damaged or forgotten, a file is written into it as a mark. A folder that has such a name and no mark is left with everything in it, and the answer names it. Anybody can give a folder a name.
- A version in the store that is larger than 512 KiB is damaged. It counts for no bound.
- A mod of which a part cannot be read is not known. It keeps its last stamp, and the answer names it.
- **A short password is held back too.** The history does so for any line that gives a quoted text, however short, to a name that says it is a password, a passphrase, a secret, a token or an API key. `{secret:NAME}`, an empty text, a call, a variable and a CSS selector (`[data-token="accent"]`) do not count. The warning of `crescent config check` is as it was.
- **The scan knows shapes, not meaning.** A secret that looks like any other text, under a name that says nothing, is kept like any other text. **Forget history** is there for that, and the manual says so.
- A version whose bytes were written just before a stop, and which the person replaced before the next start, is not recorded. It was never said to be.
- The bound is for the whole state that would be written. Files that cannot be read now count with the version that is kept of them.

**What is kept:** the files of `kKnownFiles`, the same names in `local/`, and the text files of `themes/`, `themed/` (not `out/`), `modes/`, `pages/`, `superboosts/`, `hooks/` and `scripts/`.

**What is not:** `config-backups/`, `theme-backups/`, `themed/out/`, `page-data`, `.sync-marker`, `*.bak*`, hidden names, links, anything that is not a regular file.

**Held files.** A file with a secret finding, one that is not UTF-8, and one over 512 KiB are named in the change with `"held":"secret"`, `"binary"` or `"size"`. Neither the bytes nor a hash are kept, because the hash of a short secret can be guessed. A held version cannot be restored.

**Mods** are named only ("mod example.tidy changed"). Their files can be large, and approvals already keep versions.

**Bounds:** 90 days, 64 MiB of objects, 5,000 files in one look. The newest 20 changes always stay, unless they alone are over 64 MiB. Pruning writes a new base and index to a new file, renames it, then deletes the objects that no line names.

**When it records:**

1. At start, before `RunMigrations`: what differs from the last state is `while Crescent was closed`. After it: `update`.
2. After each `Reload` and `ReloadAfterChange`. Only the files whose stamp or bytes changed are read.
3. A writer names its source just before it writes. The worker's own writers set it directly. Those outside the worker (the SuperBoost switch, code trust) call `NoteWrite(path, bytes, source)`, which is for that very version. Anything else is `a file edit`.

In safe mode nothing is read, so nothing is recorded. The next normal start records it as `while Crescent was closed`.

### What may go wrong

| Case | What happens |
| --- | --- |
| The disk is full, or the store cannot be written | The config file is still taken in. Settings says "Changes are not being recorded" with the reason. Recording tries again at the next change |
| An object is missing or its hash is wrong | That version shows "not kept any more". The rest works |
| The index is damaged in the middle | The store is renamed to `config-history.damaged-<time>`, one is kept, and a new base starts. Settings says so |
| An editor saves many times in a minute | Each settled save is a change. The existing 300 ms wait joins the fastest ones |
| A secret the scanner does not know was in a file | Its version stays 90 days, or longer while it is in the newest 20 changes, readable only by this user. The manual says so, and **Forget history** removes it |

**Cut:** synced history, names for changes, one entry's history, telling an agent from a person, a setting for the bounds.

## 2. Undo

### What the person sees

In a change's dialog in Settings:

- **Undo this change** puts back each file of the change that still holds what the change made. Others are listed: "rules.toml was edited since, and is left as it is."
- **Go back to before this…** puts back every file changed since then. This is the answer to "undo whatever my agent changed yesterday". It first lists the files and shows the diffs.
- Both show, apart from the rest, the files that can run something: `hooks/`, `scripts/`, the script of a SuperBoost, and `commands.jsonc` when it holds a `run` or a `provider`.
- An undo is a change like any other, with the source `undo`, so it can be undone.

In a terminal: `crescent config restore <file> --before <n>`. It writes one data file, keeps the old one in `config-backups/replaced/`, and prints both names. It works only while Crescent is closed ("The CLI records first", below).

### What exists

- `fs::PublishFile` writes only over the bytes that were judged, and keeps a save that came in between (`native/core/fs/publish.h`) **(F)**.
- `KeepConfigCopy` and `MoveToConfigBackups` (`browser/config_sync_files.h`) **(F)**.
- `may_change_files()` refuses writes for a test run on the person's own folder **(F)**.
- The command layer has undo (`native/core/command`), but the browser has no executors for it, so it does nothing there **(F)**.

### What is new

`PlanUndo(state, index, n, kind)` in the core gives, for each file: write these bytes, remove, leave (with why), or not kept. It is pure. The browser carries it out on the file sequence, for each file:

1. Record the state first, so nothing unrecorded is lost.
2. `KeepConfigCopy`. No copy, no write.
3. `PublishFile` with `expects` set to the bytes that were shown. Another text now: the file is left and named.
4. To remove a file, `MoveToConfigBackups(kReplaced)`. Nothing is deleted.

Files that can run something are written last. Each file is whole, but the set is not: a stop in the middle leaves some files done, and the next start records them.

**As built (row 8.8).** `config_undo.h` is right where this section differs.
- `PlanUndo(index, n, kind, config_folder, look, read, only)` takes the look at the files and a function that reads old versions, so it stays pure.
- **The core carries it out too**, with `CarryOutUndo(root, plan, backups, by, now)`. The steps 2 to 4 above are not a caller's: neither `KeepConfigCopy` nor `MoveToConfigBackups` is used. Everything goes through the open config folder, and no link on the way is followed.
- The old file is not copied. The very file goes to `config-backups/replaced/<path>/<time>/` in the step that puts the new one in its place, for a removal too. An editor that has it open writes into that. This is also so for `crescent config restore`, which makes no `<file>.bak.<time>`.
- What was exchanged is looked at again. A save of the last moment goes back, never over a later one. If it cannot, it is in `config-backups/saves/` and the answer says so.
- When a save goes back like that, the older version had the name for a moment, and an editor may have it open. It goes to `config-backups/saves/` and is not deleted.
- **What is there now has to be in the history.** A file that was changed since the last look is left and named, also by "Go back to before this…". Nothing is forced over a state that is not recorded.
- **The CLI records first** (row 8.9). **Decided after the review of row 8.9: `config restore` works only while Crescent is closed.** It is then the only recorder, and calls `Record(kStart)` itself. An edit made while Crescent was closed is then the newest change, and can be undone too. When `SingletonLock` is there and is not surely stale, or the lock of the data folder is taken, it refuses, in safe mode too. It says what to do instead: **Settings > Advanced > Changes**, or read the old text with `config diff` and edit the file. The browser takes the same lock before its first record, so one that starts meanwhile waits. Both name the config folder in the store by its real path (`Folder::PathNow`).
- `config-backups` has to be the folder that was opened, and no link, when the undo begins. If somebody moves it after that, the copies go where it is then.
- An old copy goes after 30 days, counted from the last save into it. An editor that still has it open starts the days anew. Only our file goes, and its folder when nothing else is in it.
- The command line writes no code and removes no file.
- The marks go further than the list above. Every reader of a data file is asked, and `program_check` for each command id: keys, menus, commands, the layout, live folders, downloads, modes, pages, `themed/` and `[scripts]` in the settings. What does not read cleanly is marked. In a SuperBoost everything is code but `boost.toml`, which is always marked as naming a program, and stylesheets that load nothing. File names are compared as a disk does that ignores case.
- A file that would come back beside one whose name differs only by capital letters or accents, or below a folder like that, is left, on every system. So is each of the other spellings.
- A file that comes back is new, so it gets 0644. A hook or a script does not run until the person allows it.

**The CLI** plans with the same function. It restores a file, and never removes one: "There was no such file then. Delete it yourself." For `hooks/`, `scripts/`, a SuperBoost's script and anything in `mods/` it prints the old text and says to use Settings, and exits 1. `commands.jsonc` is a data file here: whoever runs the CLI can already write it, and its programs still need **Run my programs**. If the store's config folder is not the one the CLI would use, it refuses.

**Is an undone file judged again? Yes, like any other edit (row 8.10, read in the source).** An undo approves nothing and needs no rule of its own.
- **A SuperBoost's script** runs only while the Profile's record names the key of its `boost.toml` and the SHA-256 of the very bytes of `script.js`. When the engine reads other bytes, `DropOutdatedApprovals` takes the record away. So a script whose old bytes come back stays off until the person turns it on. One boost that was deleted and comes back whole, with nothing else read there in between, keeps its record: the bytes are those that the person approved, as when the folder is copied back by hand.
- **Code from elsewhere** has a record with a hash too (`CodeTrust::StateOf`). Other bytes are "local", and nothing is on by that.
- **A hook or a script file** that comes back gets 0644 and does not run. One that is there and may run keeps its bits, and the next event runs the older bytes, as with any edit. That is why the dialog shows such a file whole, or the undo leaves it.
- **Programs in `commands.jsonc`** still need **Run my programs**. Mods are not undone.

**What a person agreed to is what is done (row 8.10).**
- A file that can run something is shown as its complete text, with the changed lines marked. The bound counts that text.
- The plan keeps the state of the two command files that it judged by, also that one could not be read. If one differs right before a file is put in place, the undo stops there.
- Right before the write the browser asks again whether the store is the same, the change is still in it, and a record can be made. **Forget history** closes open dialogs in every window, and no plan from before it is carried out, also when nothing could be forgotten.
- The browser and the CLI name the config folder by its real path, asked of the open folder (`Folder::PathNow`). Another spelling of the path is the same folder. A link that leads elsewhere later is another folder.
- **One program at a time** works on a store. The browser and `crescent config restore` both take the lock of the data folder first (`fs::Folder::TryLock`). The browser keeps it while it runs and never waits for it.

### Tabs, pins, folders and Spaces: not in v0.2.0

- Tabs that a script closes go to the Archive **(F)**, so they come back from there.
- What a script opens or pins can be closed by hand. **Recent script activity** groups it by cause **(F)**.
- Moves ask first, because nothing can undo them **(F)**. That prompt stays.
- A real undo needs the place before each move, in a store or in the command layer with executors. That is a project of its own. The script log holds ids and no earlier place **(F)**, so it cannot serve.

**Cut:** undo of one entry inside a file, undo of mods, `--at yesterday` (the caller picks a number from the list), undo of what a program did outside the config folder.

## 3. Look tools

### Themes

1. An agent, or a person, writes `themes/harbor/`. It is not in use until someone chooses it **(F)**.
2. `crescent theme look harbor [--out <folder>] [--json]`
3. It writes `harbor-light.png` and `harbor-dark.png` to that folder, or to a new private one in the temporary folder, prints their paths, and lists the checks: "dim text on sidebar 2.6, needs 3.0 (dark)".
4. Exit 0: every check passed. Exit 1: one failed, or there is no such theme. `--json` has `passed`, so a caller can tell.

A failed check is advice. The theme can still be chosen.

**What exists:** `BuildThemePreview` draws a small picture of a theme without a window, for the cards in Settings (`browser/prism_views.cc:868`). `ThemeCardLook` picks its settings (`browser/theme_choices.h:326`). The contrast rules are written out in `browser/theme_smoke.cc:95-110`. For `screenshot` the browser returns bytes, and the CLI writes a new 0600 file **(all F)**.

**New:**

- `browser/theme_checks.h`: the contrast lines of the smoke as one list `{name, ratio, needed}`. The smoke uses the same list, so the two cannot differ. The layout checks stay in the smoke.
- `BuildThemeLook`: 960 × 600, with sample text on the sidebar, a selected tab, the address, a page bar and the command bar. The words are fixed. It never shows the person's tabs.
- The verb `theme.look`, a read verb with the capability `status`, like `theme.check`: no prompt, and the browser writes nothing but the control channel's usual line in the script log. The reply holds the checks and two PNGs, at most 2 MiB each.

The output says "a drawing, not your window". The text effects of the real window (vibrancy, fonts that are missing) are not in it.

**What may go wrong:** the theme does not load: its problem from the loader is printed, exit 1. The browser is not running: exit 3, as for every browser verb. Safe mode: the theme is not read, and the message says so. A theme with one mode only: one picture.

### SuperBoosts, pages, mods

- **SuperBoost:** no code. `crescent open --isolated <address>`, `crescent eval` with a line that adds the CSS, and `crescent screenshot` work today without a prompt **(F)**. `crescent-make-boost` gets this recipe. The session is signed in nowhere, so a page behind a sign-in cannot be looked at this way. The console errors of the page, which use case 23 names, are cut: no verb reads them.
- **Pages:** cut. A throwaway session takes only `http` and `https` **(F)**. Showing a page would load what the person has not allowed yet. `crescent config check` stays the check.
- **Mods:** cut. Showing a mod means running it before a person turned it on. `crescent mods validate` stays the check.

A later version could draw a page with its network off.

## 4. The crash note

### What the person sees

1. After a crash, the bubble "Crescent didn't shut down correctly" has a second button, **Crash note…**, beside **Restore**. Restore stays where it is.
2. The same note is at Settings > Advanced > **Crash note…**, also in safe mode, when the bubble was closed.
3. A dialog shows the whole text, with **Copy**, **Save…** and **Show crash files**. The last one opens the folder in the system's file manager, when the person presses it. "Starts nothing" is about agents and tools.
4. The person gives it to whatever they like: an agent, a friend, an issue. Crescent does not know what happens next.

```
Crescent stopped unexpectedly. A session is still to be restored.
Version 0.2.0 (build 9), Chromium 160.0.8171.0, macOS 27.0, arm64
Crash files: 23 Dec 09:14, 23 Dec 09:02. Early stops in a row: 2. Safe mode: off.
Config problems: rules.toml line 12, column 3.
On: 2 mods, 3 SuperBoosts, 1 hook. Run my programs: on.
Changed before it:
  23 Dec 08:58  a file edit  rules.toml, 1 mod
System report, if there is one: in ~/Library/Logs/DiagnosticReports
Crash files are in: ~/Library/Application Support/Crescent/Crashpad
A crash file holds parts of Crescent's memory: addresses, text, maybe passwords.
Do not send one to anybody you would not show those.
To let an agent look: the skill crescent-diagnose-crash says how.
```

**Never in it:** addresses, titles, names of Profiles, Spaces, SuperBoosts or mods (counts only), the text of a config file or of its error message, the user's name (the home folder is `~`). The note has the times of the crash files, and the names of the two folders where the crash files and the system's reports are. It names no single file. None of them is read, copied or attached.

### What exists

- Crash files are written on this computer without consent, which only governs uploading. The upload address is empty in our builds, so none is sent (pristine `components/crash/core/app/crashpad.cc`) **(F)**.
- `CreateCrashUploadList` gives an id and a time for each, not the process and not the path. On macOS and Linux the folder is `chrome::DIR_CRASH_DUMPS`, always under the default data folder, also with `--user-data-dir`. On Windows `--user-data-dir`, a policy or `BREAKPAD_DUMP_LOCATION` can put it elsewhere. `crash_reporter::GetCrashpadDatabasePath()` gives the one in use on each **(F)**.
- On macOS the browser process's crash also reaches the system's reporter, which writes a readable report **(F for the call, U for the file's name)**.
- The bubble is a `ui::DialogModel` that stays open when it loses focus, and the builder has `AddExtraButton` (pristine `session_crashed_bubble_view.cc`, `dialog_model.h:318`) **(F)**.
- The count of early stops is in `crescent-start-state` (`config/safe_mode.h`) **(F)**. Config problems are in the config service's status **(F)**.

### What is new

- `config/crash_note.{h,cc}`: facts in, text out. Pure. It cuts control characters and bidirectional marks, and holds at most 8 KiB.
- `browser/crash_note.{h,cc}`: gathers the facts off the UI thread, and shows the dialog. **Save…** goes through `SaveToUserPath` with a private file.
- One small patch to the bubble: one call that adds the button.
- The skill `crescent-diagnose-crash`: read the note; ask before opening the system report, and never open a crash file unless the person says so; compare with `crescent config history`; try safe mode; restore one file at a time; then draft an issue as text. **The person reads it and sends it themselves, word for word as they approved it.** The skill has no command that sends.

### What may go wrong

| Case | What happens |
| --- | --- |
| The bubble shows after a forced quit, with no crash file | The note says "No crash files found. Crescent may have been stopped from outside" |
| A part of the crash folder cannot be looked at, or it holds 5,000 entries or more | The note says "The list is not complete", and nothing about the files' age or the cause |
| Chromium has no readable record of the last run (the first run, or a lost file) | The note says "It is not known how Crescent stopped the last time" |
| The bubble of an earlier stop is not answered, and the last run ended normally | The note says "Crescent closed normally the last time. A session is still to be restored" |
| No history yet, or it cannot be read | The line "Changed before it" says "not known" |
| Crescent stops again before the bubble | After two early stops the next start is in safe mode, as today **(F)**. The note is in Settings there |
| A tab crashed, not Crescent | No button. Its crash file is in the list of times, and the note cannot tell the process |

**Cut:** a button that opens an agent (no agent is built in), reading or symbolizing a crash file, a crash reporter, a prefilled issue page, a button in the safe mode dialog, which already has three.

## 5. Sharing

### Making a file

1. Settings > Advanced > **Share my setup…** lists what can be shared, all unticked: themes, SuperBoosts, commands, keys, mods.
2. Below stands what is left out and why: "deploy: runs a program", "harbor: line 4 looks like an API key".
3. Each row shows its whole text on a click. A SuperBoost's row names its sites.
4. **Save…** opens a Save panel. Crescent writes the file, and sends it nowhere.

### Opening one

1. Settings > Advanced > **Open a shared file…**, and only there. No double-click, no drop, no link, no CLI command.
2. A dialog lists each item and what will happen:
   - *Will be added*: themes, SuperBoosts without code, commands, keys. Ticked by the person.
   - *Goes to review*: mods, and SuperBoosts with a script or with CSS that loads from the network.
   - *Already here*: the same thing.
   - *Not added*: an id that is taken by something else, or an item that is not allowed, with the reason.
3. **Add** writes the first group, and puts the second in quarantine. Those then stand under Settings > Mods > **Code from elsewhere**, "From the file setup.crescent-bundle · not signed", with the approval that exists.
4. Nothing starts to work by itself, except commands and keys, which do what the dialog said when the person uses them. A theme waits to be chosen. A SuperBoost arrives with `enabled = false`.

### What exists

- `OriginFrom::kBundle` with the file's name, and its line for the prompt (`config/code_trust.h:90`). Nothing makes one yet **(F)**.
- `CodeTrust::PutFetched(kind, id, source, origin, now)` puts a folder in quarantine (`browser/code_trust.h:118`). Only the prompt's own button can approve. Limits are 5 versions of an item and 64 MiB in all **(F)**.
- `BuildTrustItem` refuses a SuperBoost without code: it is data (`config/code_trust.cc:695`) **(F)**. This is how the two groups are told apart.
- `SetCommandEntry` (`config/commands_edit.h`), `SetValue` (`config/toml.h`), and `MayStartProgram` (`config/program_check.h`) **(F)**.
- `ParseJsonc` with `json_strict`, a size, a depth and a count of values (`config/toml.h:109`) **(F)**.

### The file

One strict JSON document, not an archive: no archive parser, no links, no modes, and a person can read it.

```json
{"crescentBundle":1,"items":[
  {"kind":"theme","id":"harbor","files":{"crescent.toml":{"text":"…"}}},
  {"kind":"command","id":"user.standup","value":{"title":"Standup","url":"https://example.com/standup"}},
  {"kind":"key","id":"Mod+Shift+U","value":"user.standup"},
  {"kind":"mod","id":"example.tidy","files":{"manifest.json":{"text":"…"},"icon.png":{"base64":"…"}}}]}
```

- At most 16 MiB, 200 items, 500 files in one item. A larger or a malformed file is refused whole, and so is one with a higher number.
- An unknown kind is listed as "not added: needs a newer Crescent".
- A file name is relative, without `..`, `.`, hidden parts, a backslash, a control character, or two names that differ only in case.
- There is no name, computer, time or Profile in it.

### The rules for each kind

| Kind | Leaves | Arrives |
| --- | --- | --- |
| Theme | Its text files | A new folder in `themes/`, only if the id is free, and only if the loader takes it |
| SuperBoost | The folder | Without code: a new folder, off. With code: quarantine |
| Command | `url`, `open` with an `http` or `https` address, and `steps` of these | Only if the id is free and, with the file as it is here, `MayStartProgram` is a clear no |
| Key | Lines of `[all]` that name one of Crescent's commands or a command in the file. The id is the keys, as written | Into `[all]`, only if no line has these keys and they do nothing here yet. The same `MayStartProgram` for the command |
| Mod | The folder | Quarantine. After approval it is still off |

**Never in a file:** `local/`, `settings.toml`, `[macos]`, `[linux]` and `[windows]` keys, `run` and `provider` commands, `open` with a path, hooks, scripts, templates, pages, rules, menus, modes, Live Folders, and any switch. An item with a secret finding, or with the path of the home folder in it, is left out, with no way to include it. The person can clean the file and try again.

Keys that Settings writes go into the section of this system **(F)**, so many people will have no key to share. The dialog says so when that is the case (question 4).

### Writing

On the config service's file sequence, with the source `shared file`. A theme or a SuperBoost is written whole under a hidden name beside its place, then renamed only if nothing has the name. Commands and keys: read, edit in memory, resolve again, `KeepConfigCopy`, `PublishFile`. One file for all commands, one for all keys. What the dialog showed is what is written: the bytes are read once, and kept until **Add**.

### What may go wrong

| Case | What happens |
| --- | --- |
| `commands.jsonc` or `keybindings.toml` has a mistake here | Its items are "not added: fix line 12 first". Others go on |
| Something took an id while the dialog was open | That item is not added, and the result names it |
| It stops half way | What was added is whole and in the history as one or two changes. Opening the file again shows the rest |
| The quarantine is full | Its own message, as for a mod from a folder |
| Safe mode, or a test run on the person's own folder | Both buttons are off, and say why |
| A shared command has a harmful address | The whole address is shown before **Add**. It runs only when used, like a link |

**Cut:** replacing or merging what is here, hooks and programs, signatures, a link that opens a bundle, a file type for the system, making or opening one from the CLI. The last is cut so that an agent can neither send a setup out in one step nor bring code in.

## 6. Phase 6 of sync, and what needs the protocol

Phase 6 is `[sync] keys` and history labels with a computer's name. **Neither is in v0.2.0.**

| Part | Needs | In v0.2.0 instead |
| --- | --- | --- |
| Keys that sync | A new kind of entry in `packages/protocol/`, after the kinds of `entry-sync.md`, which leaves `keybindings.toml` out of v0.2 | Keys of `[all]` can go in a bundle |
| "sync from *computer*" in the history | Entry sync in the browser first (its row 5). A name for the record may need the protocol **(U)** | The source is `sync` |
| History on all computers | New records in `packages/protocol/`, and much more storage | Each computer has its own |
| A bundle signed by the maker's computer | Sign and verify in `crescent_sync.h`, a new version of that interface | "not signed", and approval for all code |

## 7. Pull requests

Lines include tests and are guesses **(U)**. Numbers start after those of the agent chats. **No row touches the sidebar.** Every row brings its manual page. The coordinator gives the patch number for 8.12.

| PR | Branch | What | Lines | Needs | Tests |
| --- | --- | --- | --- | --- | --- |
| **8.8** | `v0.2/history-core` | `config_history`: store, index, bounds, held files, state at `n`. `config_undo`: `PlanUndo`, `CarryOutUndo` | 1,100 | – | Core: each line of the tables in 1 and 2, a stop after every step of a write, a torn and a damaged index, pruning, a secret leaves no bytes and no hash |
| **8.9** | `v0.2/history-cli` | `config history`, `config diff`, `config restore`, which records first (section 2) | 600 | 8.8 | Core CLI tests: no store, another config folder, code refused, an edit while Crescent was closed, an open browser, a folder or a file changed in between, the copy in `config-backups/` |
| **8.10** | `v0.2/history-browser` | Recording, sources, the **Changes** list, the two undo buttons, **Forget history** | 1,300 | 8.8 | A smoke for the worker. `tools/chromium-config-history-live-smoke.mjs`: edit, Settings, a restart with an edit in between, undo, go back, safe mode |
| **8.11** | `v0.2/theme-look` | `theme_checks.h`, `BuildThemeLook`, the verb, the CLI command, the recipe for SuperBoosts in the skills | 900 | – | `theme_smoke` on the shared list, control and CLI tests, `tools/chromium-theme-look-live-smoke.mjs`: a good and a bad theme, the pictures are not blank, the theme in use is the same after |
| **8.12** | `v0.2/crash-note` | `crash_note` core and browser, the bubble's button, the Settings row, the skill | 900 | – (the line "Changed before it" says "not known" until 8.10 is in; whoever merges second joins them) | Core: the text, and that an address, a title and a home path put into every fact never come out. `tools/chromium-crash-note-live-smoke.mjs`: kill, start again, open, copy |
| **8.13** | `v0.2/bundle-core` | The format, its reader and writer, the export rules, the plan for opening | 1,100 | – | Core: every "never", names of files, sizes, conflicts, a command that becomes a program only with the entries here |
| **8.14** | `v0.2/bundle-browser` | The two dialogs, writing, quarantine | 1,300 | 8.10, 8.13 | A smoke for the writes. `tools/chromium-bundle-live-smoke.mjs`: save, open in a second data folder, a mod is in quarantine and does not run |

**In parallel:** 8.8, 8.11, 8.12 and 8.13. Then 8.9 and 8.10. Then 8.14. The rows 8.10, 8.12 and 8.14 all add to the Advanced page in `settings_view.cc`, so their order of merging matters a little.

**If time runs out:** stop after 8.10 and 8.12. Those two answer "undo what my agent did" and "why did it crash".

**8.14 is built** on `v0.2/bundle-browser` (2026-12-24), not yet compiled in Chromium. The history lists such a change as "shared file". What is different from section 5 is in `docs/implementation-status.md`.

Notes for the builders:

- `theme.look` is a new verb: append it to `verbs.lock`, and update the control and CLI tests that count verbs.
- No new command id and no new setting, so `command_registry_smoke`, `all_snoozed_smoke` and `settings_map_test` do not change.
- The new skill goes in `BUILD.gn` and in the CLI test's list of skills. The CLI test parses each code block of the manual and the skills.
- The store and the undo are not built on Windows, like the file layer. Settings hides the cards there.
- `docs/manual/config-folder.md` said that nothing writes `config-backups/`. Approvals of code do, and an undo does. Row 8.10 put that right.

## 8. Questions for the owner

Work goes on with the recommendation.

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | Must v0.2.0 wait for sharing (8.13 and 8.14, about 2,400 lines)? | **No.** Build it last. If it is late, it goes into the next 0.2 release |
| 2 | Is history on for everybody, with 90 days of old versions on this computer? A secret that the scanner misses stays in it that long | **Yes**, with **Forget history** and a line in the manual. Off by default, it would be missing on the day it is needed |
| 3 | May undo leave out tabs, pins, folders and Spaces in v0.2.0? | **Yes.** Closed tabs are in the Archive, and moves keep their prompt |
| 4 | May a bundle only add, and leave out programs, hooks and the keys of one system? The use case names hooks | **Yes.** Hooks need an approval that does not exist yet. Keys of one system could come later for the same system |
| 5 | Is the **Crash note…** button in the restore bubble worth a small patch to Chromium's file, or is Settings enough? | **Both.** After a crash nobody thinks of Settings |

## 9. Not verified

- Nothing was built or run for this document.
- That the bubble stays open, and Restore still works, after its extra button opened another dialog.
- The name of the system's crash report for a Crescent build, and whether reading that folder's list asks for a permission.
- Where crash files lie inside the crash folder, and how long they are kept without uploading.
- That adding CSS through `eval` works on a site with a strict content policy.
- That themes, SuperBoosts and their watchers skip a hidden folder name, which section 5 uses while writing.
- Whether the drawing code of `BuildThemePreview` takes sample text without a window.
- How long the first recording of a large config folder takes. It is on the file sequence, not on the UI thread.
- Every number of lines, and the bounds in section 1.
