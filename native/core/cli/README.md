# The `crescent` command-line tool (issue #280)

Portable C++20 (no Chromium, no third-party code) that CMake builds and tests on macOS and Linux (it uses POSIX calls, so the Windows build of the cores leaves it out) and `chromium/crescent/BUILD.gn` builds as `crescent_cli`. On macOS it ships as `Contents/MacOS/crescent`; the manual page for people is `docs/manual/agents.md`.

## Layout

* `cli.h`, `cli.cc`: the router. A `CommandTable` holds each command's route, summary, arguments, examples and exit-code meanings; `Run` reads the arguments, answers `--help` (stops everything else, except after `--`), prints help and exits 2 for a missing argument, and exits 127 with "did you mean" for a name it does not know. `crescent commands --json` is generated from the same table, so help and JSON cannot disagree. A later command is one more entry in `DefaultCommands()`.
* `config_check.cc`: `config check`. It uses the config core's own loader, parsers and validators (`ResolveConfigFolder`, `LoadLayer`, `ResolveSettings`, `ResolveLinks`, `ResolveCommands`, `ResolveKeybindings`, `ResolveRules` and the other files' own, theme reading) and `BuildStatusJson`/`SummarizeStatus`, and never writes.
* `history.cc`: `config history`, `config diff` and `config restore`. The history and the undo are the config core's (`config_history.h`, `config_undo.h`). What is here is which store is meant, the words, and who records (next section).
* `skills.cc`: `skills install|status|remove`. See the table of harness folders at the top of the file; every path other than Claude Code's is marked UNVERIFIED there.
* `verbs_browser.cc`: `status`, `instances`, `config reload`, `commands list|run`, `mode list|set|off`, `tabs list`, `spaces list`, `pins list`, `folders list`, `log`, `tabs open|close|archive|mute|move`, `spaces new|switch`, `pins add|move`, `pin`, `folders new|move` `theme look` and the page session commands (`open`, `back`, `forward`, `reload`, `close`, `tab …`), the commands about a running browser. `record …` films pages: `record stop` and `record finish` get the path of the video from the browser and copy it (`CopyVideo`), as it may be too large for a reply. `screenshot` and `theme look` write their pictures with the same `WritePicture`: a new private file, never over one that is there. A session's secret comes from `CRESCENT_SESSION_KEY` and is never an argument; the reply that starts a session prints the `export` line.
* `control_client.h`, `control_client.cc`: the tool's end of the control channel: which browser a call is for, and one hello and one request over its Unix socket. The wire format and the rules about folders and files are in `../control` ([its README](../control/README.md)).
* `../fs/fs.h`, `../fs/fs.cc` (namespace `crescent::fs`, moved here from this folder so the browser's sync files share it): the few file calls (bounded regular-file read, link target, folder listing).
* `main.cc`: reads the environment and the path of the running program and calls `Run`.

The shipped defaults are found from the program's own real path: `<exe>/../Resources/defaults` (a link on `PATH` is followed). There is no command-line option for another folder: the tests put one in `Context::env.defaults_folder`, or run a copy of the program inside a test app.

## The running browser

`crescent status [--json] [--user-data-dir <folder>] [--profile <name>]` says hello and sends the `status` verb. `crescent instances [--json]` lists the live `<pid>.json` files of this environment's run folder. `status` follows the endpoint file to the browser's socket, whichever private folder it is in, and sends the token only when `<pid>.json` beside that socket names the same data folder. `instances` reads no token and sends nothing. Neither starts a browser. `crescent commands run <id> [--window <number>]` takes the same way to the browser as `status` and sends the `commands.run` verb; while Crescent asks the person, it says so on the error output. `tabs list`, `spaces list`, `pins list`, `folders list` and `log` take the same way and send the verb of the same name; without `--json` they print a table, with what it leaves out said on the error output. `tabs open`, `tabs close`, `tabs archive`, `tabs mute`, `spaces new` and `spaces switch` send their verbs the same way, and say what was done; `tabs close`, `tabs archive`, `tabs mute` and `tabs move` take several ids. `tabs move`, `pins add`, `pins move`, `pin`, `folders new` and `folders move` work the same way. The browser listens while `[scripts] control` is on in `settings.toml`; else `status` reports `not_running`.

The browser is chosen by `--user-data-dir`, then `CRESCENT_USER_DATA_DIR`, then `CRESCENT_CONTROL_ENDPOINT`, then the data folder of the app the tool is in. That last one is `~/Library/Application Support/<CrProductDirName>`, read from the app's `Contents/Info.plist` (XML or binary) after the program's links are resolved. It is not taken from the bundle id, because QA copies share one bundle id and have their own folders. The bundle id only guards one case: an app that names the release's folder, `Crescent`, without being `com.crescentbrowser.macos` is not used (`not_running`, with the reason). A tool that is in no app (every Linux build) has no default folder.

Waits: 10 seconds for the hello and 75 for the reply (`ControlTimeouts`). A request line is at most 1 MiB and a reply line at most 32 MiB. A browser that closes the connection at the hello is reported as `bad_token`, which is how it turns a wrong token away. One that closes after the whole request was sent is `connection_lost` (exit 1): it may have acted. Before the hello, the tool checks who is listening (`PeerAccepted` in `../control`), and sends nothing to anyone else.

`CRESCENT_CAUSE` sets the request's `cause`; without it each run makes a random one.

## The history of the config folder

The data folder is chosen as the browser's is (`ChooseBrowserTarget`, above), and the config folder as `config check` does, without `--dir`. An index of another config folder is refused by all three commands, before anything is recorded: a recorder would begin a new history for it.

**Which folders.** Each of the two folders is opened once. The store's name for its config folder is `Folder::PathNow` of the open folder, here as in the browser: where it really is, with no link in it. So a link that leads elsewhere now is another folder. The core opens the folders by those paths. Before a record and before the write, the path that was chosen and the real one must both lead to the open folder still.

`history` and `diff` write nothing, and work with the browser open. **`config restore` works only while Crescent is closed**, and is then the one recorder:

1. **`SingletonLock`** in the data folder is a link to `<computer>-<process id>` that a browser makes before anything else. No link, or a process of this computer that is surely gone (`ESRCH`): no browser. A process that is there counts whatever the name of the computer, because that name can change. All else is refused too: another computer's, another user's process (`EPERM`), no link, no number, or one that cannot be read. The link is only read: Chromium removes a lock that no browser holds, so one of ours would keep nobody out.
2. **The lock** of the data folder, `Folder::TryLock`: `flock` on the open folder itself. It leaves no file and ends with the process. The browser holds the same lock for as long as its recorder lives. If it is taken, or if the disk has no such lock, `restore` refuses.
3. With the lock: `SingletonLock` again, `Record(kStart)`, `PlanUndo`, `SingletonLock` once more, `CarryOutUndo`. A browser that starts after that last look waits for the lock before it records.
4. `NoteUndo` before the write and `Record(kReload)` after it, so the change is an `undo`. Its number is printed only if the history then says just that: this file, from what was there to what was put back.

Each refusal says what can be done instead, and which changes were recorded before it.

**What is typed is not said back** until `IsHistoryPath` took it: the name of a file can be a secret itself. The router escapes the words that it repeats, in text and in JSON.

**The diff** is `DiffLines` of the config core, which leaves line ends out. `WholeDiff` puts what matters of them into the line first: a CR before a line end, and `\ No newline at end of file`.

`--json` is this tool's own document, as for `config check`. `config history`: `configFolder`, `changes` (`n`, `at`, `time`, `source`, `files` with `path`, `change`, `before`, `after`), `begins`, `olderChanges` (left out by `--days`), `earlierChanges` (of another config folder), `notRecorded`, `notLookedAt`, `namesLeftOut`. A version is `{"state": "absent" | "kept" | "held" | "mod"}`, with `why` (`secret`, `binary`, `size`, `link`) when it is held. `config diff`: `n`, `at`, `time`, `source`, and `files` with also `diff` (or null and `notShown`), `linesRemoved`, `linesAdded` and `emptyFile` (new or gone, with no line to show). Its `ok` and `exitCode` come last: the files are written one by one. `config restore`: `file`, `before`, `recorded`, `result` (`restored`, `unchanged`, `left`), `keptAs`, `setAside`, `change`, `namesProgram`, `note`, and `oldText` for code; `error` when it was left. A mistake in the command, or a history that cannot be used, has `error` alone.

## Two JSON shapes

The tool prints two shapes until the output of the older commands is settled against a real agent-browser:

* The commands about a running browser print one line in agent-browser's envelope: `{"success":true,"data":…}`, or `{"success":false,"error":"…","code":"…"}` with `grant`, `prompt`, `site` or `candidates` where the refusal has them. A command that asks a browser adds `instances` to a `not_running` failure. A usage error of any of them is the same envelope with `code` `bad_args`.
* `commands`, the `config` commands and `skills` print their own documents, described below and under "Usage errors as JSON".

`status`'s `data` has `pid`, `userDataDir` (not when the browser was named by its endpoint file), `browser`, `protocol`, `profiles` and `status`, the data of the `status` verb as the browser sent it. `instances`'s `data` has `instances` (`pid`, `userDataDir`, `bundleId`, `channel`) and, when a file was not believed, `skipped` (`path`, `reason`).

## `config check --json`

`version`, `command`, `ok`, `exitCode`, `summary` (`kind`, `text`), `problems` (strings), `warningCount`, `notes` (strings), `folderSource` (`switch`, `environment`, `xdg_config_home`, `home`, `appdata` or `null`), `defaultsFolder` and `status`, which is the `config-status.json` document (`version`, `folder`, `folderExists`, `folderError`, `files`, `themes`). Exit codes: 0 loaded, 1 an error in a file or theme (Follow Omarchy's current theme included) or no shipped defaults, 2 used wrongly, 3 no usable config folder. The full table for every command is in `docs/manual/agents.md` ("Exit codes"), and a test keeps it equal to `DefaultCommands()`.

## `skills ... --json`

`version`, `command`, `ok`, `exitCode`, `dryRun`, `skillsFolder`, `skills` (the shipped names), `notes`, and `agents`: one per harness with `agent`, `name`, `home`, `homeExists`, `skillsFolder`, `selected`, `skipped`, `error`, `skills`, `oldLinks` and `problems`. A member of `skills` has `name`, `path`, `state` (`missing`, `installed`, `yours`, `unknown`), `action` (install and remove only: `link`, `unlink`, `unchanged`, `left_alone`, `absent`, `error`), `done`, `target`, `note` and `error`. A member of `oldLinks` has `name`, `path`, `target`, `nameNotUtf8`, `targetNotUtf8`, `nameHasControl` and `remove` (a line to copy: `rm '<path>'`; null when the name or path is not valid UTF-8 or holds a terminal control character). A member of `problems` has `name`, `path`, `nameNotUtf8` and `error`: an entry in the skills folder that could not be looked at (a link whose target cannot be read), which makes the command exit 1. A failure before any agent is looked at is JSON too with `--json`: `ok` false, `exitCode` and `error`.

## Threat model

`crescent skills` runs as the person, in their own home. Its job is to never damage their files by mistake: a wrong guess about what is Crescent's, an error half-way, a crash. It does not try to defeat another process of the same user that deliberately changes entries within microseconds: such a process could delete those files itself. So each entry is looked at and then changed on its own, nothing is replaced that was not just looked at, and there is no machinery against an adversary. Nothing is written outside the agents' skills folders: there is no record of what was made, no state folder, no lock, no temporary name in an agent's folder.

## What is ours

One definition. An entry in an agent's skills folder is Crescent's when both hold:

* its name, as the directory lists it (names come from `readdir` on the open folder and are compared byte for byte, so a file system that ignores case cannot make `Crescent` match `crescent`), is the name of a skill this app ships as a real folder inside itself (the path with every link resolved is the path itself, not a link out of the app); and
* `readlinkat` gives, byte for byte, the absolute path of that skill in this app's bundle.

Nothing else is ours. A link to the same skill in an older or moved app is not ours; neither is a retired skill, a link under another spelling of the name, or anything of the person's.

* **install:** a free name gets `symlinkat` straight to the final name (EEXIST: reported, left alone, exit 1). Already ours: nothing. Anything else under that name: reported and left, exit 1.
* **remove:** only entries that are ours, looked at once more right before `unlinkat`. Everything else is left alone.
* **status:** says which of the three each skill is.

## Old links: reported, never touched

A symlink that is not ours whose target ends in `/Contents/Resources/defaults/agents/skills/<its own name>` (compared ignoring case, so `Crescent` -> `.../crescent` is caught) looks like an old Crescent link: a retired skill, an older or moved app. `status`, `install` and `remove` list each with its path, its target and a ready-to-copy `rm '<path>'` line (a quote in the path is written `'\''`), in text and in JSON (`oldLinks`). While any exist, `install` and `remove` exit 1 (`status` exits 0). They are never deleted; the person copies the line if they want. A link of the person's into another project's `defaults/agents/skills`, with no `Contents/Resources` in the path, is not reported and never adopted.

## What cannot be looked at is an error, not a skip

An entry in an agent's skills folder that cannot be looked at (a link whose target `readlinkat` cannot read, say) is reported for that entry (`problems` in JSON, "could not be checked" in text) and the command exits 1; for a shipped skill's own name the error is on that skill. The list of shipped skills is made the same way: a hidden name, a file, a folder without a SKILL.md or a link out of the app is left out on purpose and is not a failure, but a skill folder, a SKILL.md or the folder itself that cannot be looked at makes the list incomplete. `install` and `remove` then change nothing and exit 1 with the reason; `status` says so and exits 1.

## One layer for the file system, and an error is never an answer

Everything the tool asks of the file system goes through `native/core/fs/fs.h` and `fs.cc` (nothing else in `native/core/cli` asks it through `std::filesystem` or POSIX; the control channel's sockets are in `control_client.cc` and `../control/run_dir.cc`). Every question has three answers: present (with what it is), absent (ENOENT or ENOTDIR and nothing else) or an error (the errno, and the caller has the path). A caller never turns an error into absent or present: it says the path and the reason and the command exits 1 (3 for the config folder itself). That includes a directory read that fails half-way (the partial list is dropped, not used), a `SKILL.md` that does not open, a `defaults/agents` that cannot be searched (no link is called ours or old then), a skills folder that can be read but not searched, and an entry of the themes folder that cannot be looked at. Each entry of an agent's skills folder is looked at once, and every later step uses that answer.

A link made under a strict `umask` (macOS applies it to links: `0400` gives mode `0377`, which `readlinkat` cannot read) gets its mode set to 0755 where the system has link modes, and is read back before `install` calls it done; one that does not read back is removed again (it was made a moment ago by that very call) and reported.

Where the program lives is found the same way: `main` hands `Run` the program's own path unresolved (`Environment::executable`), and `FindDefaults` resolves it through `native/core/fs/fs.h`, so a failure (a `Contents` that cannot be searched, say) is an error of the command: exit 1, nothing classified or changed. Without this app's own skills folder found and fully read, no link is called ours or old and no `rm` line is given: `status`, `install` and `remove` all fail with exit 1 when the skills were not found.

An entry that could not be looked at has the state `unknown` in JSON (never `yours`), with the reason in `error`; nothing is done to it. A name or path that is not valid UTF-8 is shown with each bad byte written `\xNN`, flagged `nameNotUtf8` (or `targetNotUtf8` for a link's target), and gets no `rm` line, in text or JSON (`remove` is null), because two different files could otherwise share one line. The same holds for a name with a terminal control character (C0, DEL, C1, or a bidirectional mark or override): flagged `nameHasControl`, those bytes shown `\xNN`, no `rm` line, since a backspace can make it look like another name on screen. The shipped skills folder and its parents up to `defaults` are looked at without following links, and a link there stops every `skills` command before anything is classified. A shipped skill whose name is not plain text (not valid UTF-8, or holding a control character) fails discovery. Every line of the text output is shown with control characters written `\xNN`, and the JSON writes DEL, the C1 controls and the bidirectional marks as `\uXXXX` (decoded, the value is the same), so no printed name can start a line, move the cursor or reorder what follows. (macOS refuses to make such names, so the tests check the report itself with `MakeOldLink`/`OldLinkJson`/`OldLinkText`, and real links with such targets.)

A link's mode is set to 0755 right after it is made where the system has link modes. Only "no link modes here" (ENOTSUP, EOPNOTSUPP, ENOSYS) is ignored; any other error removes the new link again and is reported.

`config check` says so in its text and summary when the file system would not answer: a "Could not be checked" section lists each path and reason, and the summary is the first problem, never "All config files loaded". Whether the config folder exists is `true`, `false` or unknown: `status.folderExists` is `null` when looking at it failed (a parent that cannot be searched), and the text says "could not be found out".

For tests, `Context::fs_fault` is a hook called before each file system call with its name and path; it returns an errno to fail the call with (see `FailNth` in the test). The sweep makes every single call of a run fail in turn (EIO; and ENOENT and ENOTDIR for reads of listings and files, which must not read as "absent" half-way through) for `skills install`, `status` and `remove` (also through the program's own path, with `--all`, and as a dry run) and for `config check` (also through the program's path, with no themes folder, and with several themes). For each it asks: a non-zero exit; in JSON, no `yours`, `installed` or old-link label and no `rm` line beyond the clean run's; in the text, no "All config files loaded" or "No config files yet" and a word that says what failed. One call is exempt: the read of a `colors.toml` beside a theme that names a base, which the theme's rules do not read (the browser ignores it too).

## Options given twice

A value is never dropped for a later one. `--agent` may be repeated (the values are kept, joined as if with commas, and every one is checked before anything runs: any that names no agent is exit 2). Any other option that takes a value, given twice, is a usage error (exit 2).

## Follow Omarchy

`config check` also looks at Omarchy's current theme the way the browser does: the folder is `ResolveOmarchyFolder` (`$XDG_STATE_HOME/omarchy`, else `~/.local/state/omarchy`), the colours are `current/theme/colors.toml`, and what is made of them is `config::ResolveOmarchyTheme` in `native/core/config/theme_files.cc`, the same function `LoadOmarchy` in `chromium/crescent/theme_files.cc` calls. No colors.toml says nothing. A file the browser would refuse (unreadable, over 64 KiB, a mistake in it) is a theme problem and `config check` exits 1. Omarchy swaps the theme folder while it switches, so the folder and `theme.generation` are looked at before and after; if they changed, a note asks for a second run.

## Folders

Each agent's skills folder is opened one component at a time with `O_NOFOLLOW` (`Folder` in `native/core/fs/fs.h`) and every call is made on that descriptor (`fstatat`, `readlinkat`, `symlinkat`, `unlinkat`). A skills folder that is, or sits under, a link is not written through: it is reported and left, exit 1; so is an agent home that is a link to nowhere or not a folder. The home folder itself may be a link.

`Context::before_change` is a test hook: it is called with an entry's path between looking at it and changing it, so a test can make something appear in that gap and see it reported and left.

## What the tool does not check

The browser's URL-based site and pattern checks, Profile and Space name checks, clashes with shortcuts saved in Settings, and hooks (they need file-owner and permission facts). Windows and Linux lookups of the shipped defaults are not written yet; Chromium ships for macOS only today.

## Tests

`test/cli_test.cc` (`ctest -R crescent_cli`): routing and help, `commands --json`, `config check` on good, broken, warning, theme and refused folders and without a folder or without defaults, `skills` against a temporary HOME (a folder of the person's own under a skill's name, old-app and retired links, a link of the person's into another project, `Crescent` for `crescent` on a file system that ignores case, entries that appear or change between the look and the change, a listing of the whole HOME before and after every run to show nothing is written outside the agents' folders, and a copy of the real program run inside a test app), and checks of the shipped skills (front matter, every code block parsed by the real parsers, every file listed in `BUILD.gn`). `status` and `instances` run against a fake browser on a real Unix socket in a short temporary folder: the hello and reply, a wrong token, progress lines, refusals, a reply over the limit, a browser that never answers, versions, the order of the target rules, files that are not safe, and the data folder of a test app.

The command lines in the manual, the skills and the help's own examples are run too (`CommandLines`): the `sh` blocks through a small reader of shell text, and the code spans that begin with `crescent`. Each goes through the tool's own table to the fake browser, and `CheckRequest` of `../control` has to accept what was sent. A command about files is parsed and not run. A new placeholder in a code span, such as `<what>`, needs a value in `PlaceholderValue`. The tables of exit codes in `docs/manual/cli.md` and the skill's `cli.md` are compared with `ExitCodeForName`, and the manual's has to have every code. The skill's four example scripts are run with a stand-in for `crescent` by `tests/skill_examples.test.mjs`, and with a browser by `tools/chromium-cli-examples-live-smoke.mjs`.

Tests never read or write the real home or the real run folder.


## Usage errors as JSON

If `--json` is among the arguments, a mistake in the command line (a missing value, an unknown option or command, an unexpected argument) is answered on the normal output as (for `status`, `instances` and `commands run`, as their envelope instead) `{"version": 1, "command", "ok": false, "exitCode": 2 (127 for an unknown command), "error"}`, decided before anything else is checked. Without `--json` the message and the help go to the error output.
