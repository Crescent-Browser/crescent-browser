<!-- Copyright 2026 Crescent Authors. MIT License. -->
# v0.2.0, Steps 3 and 5: files and rules

Design of 2026-12-13 for two steps of [the v0.2.0 plan](../customization-v0.2.md). Design only: nothing here is built. Paths are relative to the repository root. `S` stands for the Chromium tree (`.cache/chromium/src`).

- **Step 3:** commands that act, command-bar providers, menus, Live Folders from a script, safe mode (items a to e).
- **Step 5:** `rules.toml`, `downloads.toml`, modes, widget slots, more key triggers and the Keybindings file tab (items f to j).

Not in this document: per-entry sync, secrets, the CLI's control channel, mods. Where they touch this design, the section says what it needs from them.

Every function or file named under "Browser hooks" was read in the `next/v0.2` worktree, unless it is marked **new**. Reading began at `59f8ed7d`; every name and line number was checked again at `82ee4bc3` (Step 1 merged in between and changed none of the files cited).

## 0. Ground rules shared by every item

### 0.1 What exists today

| Fact | Where |
| --- | --- |
| Four known files, fixed list; format from the name; fail-soft layers; `config-status.json` | `native/core/config/loader.h` (`kKnownFiles`, `LoadLayer`, `BuildStatusJson`) |
| One service reads, watches and writes the folder; observers get the merged value; resolved files are computed once on the file sequence | `chromium/crescent/config_service.h` (`ConfigObserver`, `commands_resolved()`, `links_resolved()`, `keybindings_resolved()`); started from `ChromeBrowserMainParts::PreMainMessageLoopRunImpl` (patch 0004) |
| With no config folder the browser runs on shipped defaults and says why | `ConfigService::StartBrowserService` (`config_service.cc:2428`), `options.folder_error` |
| `commands.jsonc` entries open a URL only; ids `user.` or `crescent.`; 200 entries | `native/core/config/commands_map.h`, `chromium/crescent/command_file_entries.h` |
| A key can run an entry by id (200 number slots, 2410 to 2609) | `sidebar_commands.h` (`kFirstEntryKeyId`), `keyboard_parity.cc:220`, `RunCommandFileEntry` (`command_bar.cc:2778`) |
| The command bar's built-in actions are a fixed table of 12, plus every command of the shortcut catalog by label | `command_bar.cc` (`Actions()`, `CommandBar::ActionRows`) |
| Hooks run a file with no shell, owner-only checks, 30 s limit, own process group | `native/core/config/hooks.h` (`HookSkipReason`, `HookFolderSkipReason`), `chromium/crescent/hook_process.h` (`HookProcess::Start`), `hook_files.cc` |
| One key is one `ui::Accelerator` mapped to one command | macOS: `ResolveMacShortcut` (`settings_platform_mac.mm:196`), called from `CommandForKeyEvent` (patch 0007). Elsewhere: `ResolveBoundShortcut` from `BrowserView::FindCommandIdForAccelerator` (patch 0006) |
| The TOML editor sets and removes one key; it refuses arrays of tables and removing a whole table. JSONC has no editor | `native/core/config/README.md`, "The editor" |
| Step 1 is in the branch (`82ee4bc3`): `crescent config check` loops over `kKnownFiles`, calls `LoadLayer`, then each file's own resolver | `native/core/cli/config_check.cc:409`, and the per-file block at `:124` to `:143` |
| The `crescent` skill has one page per file | `chromium/crescent/defaults/agents/skills/crescent/` (`SKILL.md`, `commands.md`, `keybindings.md`, `links.md`, `settings.md`, `hooks.md`, `themes.md`) |
| Steps 2 and 4 are not built yet | the plan's State column |

### 0.2 Ids

Every new entry has an id from its first version, because the id is the table's key.

| Kind | Written as | Id rule |
| --- | --- | --- |
| Rule, download rule, widget, Live Folder | `[rule.<id>]`, `[download.<id>]`, `[widget.<id>]`, `[live.<id>]` | `[a-z0-9][a-z0-9_-]{0,47}` |
| Mode | the file's name, `modes/<id>.toml` | `[a-z0-9][a-z0-9-]{0,31}` |
| Menu node | `[menu.<a>.<b>…]` | dotted; each part `[a-z0-9_]+`; at most 4 parts and 48 bytes |
| Command, provider | `"id"` in `commands.jsonc` | unchanged (`user.…`, at most 64 bytes) |
| Key binding | the trigger text | unchanged; the trigger is the id |

The 48-byte limit keeps the sync key (`cfg.<kind>.<id>`, at most 64 characters, sync design 7.1) inside its pattern. One checker, **new** `native/core/config/entry_id.h` (`IsEntryId`, `IsMenuId`), is used by every map below.

Order is never text order alone. Where order matters (rules, download rules, menu rows) an entry may carry `order = <integer>` (default 0, lower first). Entries with the same `order` keep their order in the file, and entries of `local/` come after the shared file's.

### 0.3 The files

| File | Holds | Step | Core header | Shipped example |
| --- | --- | --- | --- | --- |
| `commands.jsonc` | entries: `url`, `open`, `steps`, `run`, `provider` | 3 | `commands_map.h` | exists; extended |
| `menus.toml` | `[menu.…]` | 3 | **new** `menus_map.h` | **new** |
| `live-folders.toml` | `[live.<id>]` | 3 | **new** `live_folders_map.h` | **new** |
| `scripts/` | the person's programs for the kinds above | 3 | **new** `program_rules.h` | **new** `README` |
| `local/paths.toml` | `[paths]`, named places on this computer | 3 | **new** `places.h` | none |
| `local/<file>` | the same shape as `<file>`, this computer only | 3 | `loader.h` | none |
| `rules.toml` | `[rule.<id>]` | 5 | **new** `rules_map.h` | **new** |
| `downloads.toml` | `[download.<id>]` | 5 | **new** `downloads_map.h` | **new** |
| `layout.toml` | `[widget.<id>]` only | 5 | **new** `layout_map.h` | **new** |
| `modes/<id>.toml` | one mode per file | 5 | **new** `modes_map.h` | **new** `README` |
| `keybindings.toml` | more trigger forms | 5 | `keybindings_map.h` | reference file regenerated |

All parsing, checking and deciding is in the portable core (`native/core/config/`), tested by ctest on every OS. The browser half reads files, resolves names against a Profile's Spaces and folders, starts processes and draws. Each new TOML file with a shipped example gets a row in `kExampleFiles` (`reset.h`), so **Copy example** and **Reset…** work for it.

Each core PR adds its file to `kKnownFiles`, so the file shows in `config-status.json` and in the Settings > Advanced status line, and `crescent config check` reads it through `LoadLayer`. The same PR adds the file's resolver to the per-file block of `native/core/cli/config_check.cc` (a few lines, so its own warnings are reported), a case to `native/core/cli/test/cli_test.cc`, and a page or section to the `crescent` skill.

### 0.4 `local/` and named places

`local/<file>` is read after `<file>`. For a keyed-table file the local entry **replaces** the shared entry with the same id as a whole; it is not merged field by field. `local/commands.jsonc` works the same way by `id`. `settings.toml`, `links.toml` and `keybindings.toml` get no local file in these steps (keybindings already has OS sections; the other two belong to the sync work).

Implementation: `LoadLayer` runs once for `<file>` (shipped default + user) and once for `local/<file>` (no default). A **new** `OverlayEntries(shared, local, kind_key)` in `layers.cc` combines them. `local/<file>` has its own `FileStatus` (name `local/rules.toml`), its own last good layer and its own warnings.

`local/paths.toml`:

```toml
[paths]
finance = "/Volumes/Work/Finance"
notes   = "~/Documents/Notes"
preview = "/System/Applications/Preview.app"
```

Names are `[a-z0-9][a-z0-9_-]{0,31}`, at most 100. A value is absolute or starts with `~/`.

A path in any file of this design is written as one of:

| Written | Meaning |
| --- | --- |
| `{path:name}` or `{path:name}/sub/folder` | the place named in `local/paths.toml` |
| `{home}`, `{downloads}`, `{documents}`, `{desktop}`, optionally with `/sub` | the OS's own folders |
| `~/…` | under the home folder |
| `scripts/<name>` | a program in the config folder's `scripts/` (programs only) |
| any other absolute path | works on this computer; the entry is marked `local_only` for the later sync work |

`..` is never allowed in a path. **New** `places.h`: `ResolvePlace(text, PlaceInputs) -> {ok, path, reason}` where `reason` is one of `unknown_name`, `not_absolute`, `dot_dot`, `empty`. An unknown name makes the entry inert with "choose a folder for `finance` on this computer" (sync design 2.2), never an error.

### 0.5 Programs Crescent runs

Four kinds run a person's program: a command's `run`, a provider, a Live Folder script and, in Step 7, a widget. They share one set of rules and one runner. Hooks keep their own code path and behaviour.

**Naming the program.** `argv[0]` is `scripts/<name>`, `{path:name}`, `~/…` or an absolute path. A bare name such as `gh` is refused with "write the full path, or name it in local/paths.toml": nothing is looked up on `PATH`, as for hooks.

**Before every start** (not only when the file loads), **new** `ProgramSkipReason(facts, user)` in `program_rules.h`:

- a regular file, executable and readable by the user;
- owned by the user or by root; not writable by group or others; no access list that lets others write;
- every folder up to `/` passes `HookFolderSkipReason`;
- its first bytes pass `LooksLikeProgram`;
- under `scripts/`, the name passes `HookNameSkipReason`.

The same ownership rule applies to the file that declares the program (`commands.jsonc`, `live-folders.toml`, `layout.toml`, their `local/` twins) and to its folder chain. If another user could change that file, nothing it declares runs, and the status says "commands.jsonc can be changed by other users of this computer, so its programs do not run".

**The start** is `HookProcess::Start`: no shell, the arguments as their own bytes, working directory the config folder, stdin `/dev/null`, its own process group, `TERM` then `KILL` 5 s later, and on macOS responsible for itself. The environment is `HookEnvironment`'s list with `CRESCENT_KIND` (`command`, `provider`, `live_folder`, `widget`) and `CRESCENT_ID` in place of `CRESCENT_EVENT`.

**Limits.**

| Kind | Time limit | Output kept | At once | Over the limit |
| --- | --- | --- | --- | --- |
| command `run` | 30 s; `timeout` 1 to 300 | last 64 KiB of each stream, for the log | 4 | 16 wait; the next is refused with a notice |
| provider | 2 s; `timeout_ms` 200 to 10,000 | first 64 KiB of stdout | 1 per provider, 2 in all | a new query replaces the one waiting |
| Live Folder | 30 s | first 256 KiB of stdout | 1 | they queue |
| widget (Step 7) | 10 s | first 8 KiB of stdout | 2 | the tick is skipped |

Output past a "first N" limit stops the read and ends the program; the result is a failure ("printed more than 64 KiB").

**The switch.** Nothing of these four kinds starts until **Run my programs** is on in Settings > Advanced. It is stored in Local State (`crescent.programs.allowed`, default off), not in a file, so only a person in Crescent's own window can turn it on. While it is off, such entries are listed, greyed, with "Turn on Run my programs in Settings > Advanced". See open question 2.

**Windows.** Programs do not run there yet, as hooks do not. The entries load and are listed with "programs run on macOS and Linux for now".

**Status.** `config-status.json` gains `programs`: one item per declared program with `kind`, `id`, `file`, `program`, `skipped` (the reason) and `lastRun` (`time`, `exit`, `stderr` last line), in the shape of the `hooks` section.

**Browser.** **New** `chromium/crescent/script_runner.{h,cc}`:

```cpp
enum class ScriptKind { kCommand, kProvider, kLiveFolder, kWidget };
struct ScriptRequest { ScriptKind kind; std::string id; base::FilePath declared_in;
                       std::vector<std::string> argv; base::TimeDelta timeout; size_t keep_bytes; bool keep_head; };
struct ScriptResult  { config::HookRun run; std::string out; bool over_limit; std::string skipped; };
class ScriptRunner { static ScriptRunner& Get(); uint64_t Run(ScriptRequest, base::OnceCallback<void(ScriptResult)>);
                     void Cancel(uint64_t); void Quit(); };
```

It needs two small changes to existing code: `HookProcess::Start` takes an option to keep the head of stdout instead of its tail, and the file facts in `hook_files.cc` (`Facts`, `AddFolderChain`, `AclLetsOthersWrite`, today in an anonymous namespace) move to **new** `program_files.{h,cc}` so both callers share them. `ScriptRunner::Quit` is called where `HookProcessGroups::Quit` is.

### 0.6 Templates

One scanner for every template in these files, **new** `native/core/config/templates.h`: `ScanTemplate(text, allowed) -> {placeholders, problem}` and `FillTemplate(text, values)`. `FillCommandUrl` stays and calls it.

| Placeholder | Value | Allowed in |
| --- | --- | --- |
| `{query}` | text typed after the alias | `url`, `open`, `run`, `provider.run` |
| `{url}`, `{host}` | the page's address (no login, no fragment), its host | `url`, `open`, `run` |
| `{title}` | the tab's title | `open` (not the host part), `run` |
| `{space}` | the Space's name | `run` |
| `{date}`, `{time}` | `2026-12-13`, `141502`, local time | `run`, download names |
| `{value}`, `{label}` | a provider row's fields | a provider entry's `open` or `run` |
| `{path:name}` and the folder words | section 0.4 | the start of a path |
| `{secret:NAME}` | a secret kept in Settings > Advanced > Secrets | the whole of a page's `ics`, and nothing else; refused everywhere else |

In a URL every value is escaped as today (`EscapeCommandText`), and no placeholder may sit between `//` and the first `/`. In an argument list each element is one argument: a value is put inside its element as it is, never split, never escaped, cut at its first NUL. `argv[0]` takes no placeholder except a leading `{path:name}`. At most 32 arguments, each at most 4,096 bytes once filled; a longer one refuses the run. When a file is read nothing is filled yet, so the file check counts the bytes written outside the placeholders (`ArgumentLength::kLiteral`: 4,090 bytes and `{query}` is kept), and the limit on the filled text holds in `CheckFilledPathArgument` and in the runner (`ArgumentLength::kFilled`). The manual warns that a value may start with `-`.

There is no `{selection}` and no page text: the plan's rule is that page content is never sent by default.

### 0.7 Private and guest windows

- Hooks never fire there (unchanged).
- A `run` entry or provider whose template uses `{url}`, `{host}` or `{title}` is not offered there.
- Rules, download rules and Live Folders do not apply there at all.
- `url`, `open`, `steps` of command ids, menus, modes and key triggers work as in a normal window.

---

# Step 3

## (a) Commands that act

### Format

`commands.jsonc` entries keep `id`, `title`, `aliases`, `sites`. Each entry has **exactly one** of `url`, `open`, `steps`, `run`.

```jsonc
{
  "commands": [
    // open: a page, with a place.
    { "id": "user.board", "title": "Team Board",
      "open": { "url": "https://linear.app/acme/board", "in": "split" } },

    // steps: Crescent's own command ids, other entries, and small objects.
    { "id": "user.standup", "title": "Standup", "aliases": ["standup"],
      "steps": [
        { "open": "https://linear.app/acme/standup" },
        "split.create",
        { "open": "https://meet.example.com/standup" },
        { "run": ["scripts/standup-notes", "{date}"], "wait": false },
        { "command": "sidebar.toggle", "optional": true }
      ] },

    // run: your own program, no shell.
    { "id": "user.note", "title": "Add Page to Notes",
      "run": ["scripts/add-note", "{url}", "{title}"], "timeout": 10, "notify": "always" },
  ],
}
```

| Key | Value |
| --- | --- |
| `url` | unchanged. The same as `"open": "<url>"`. |
| `open` | a URL string, or `{ "url": …, "in": …, "space": … }`, or `{ "path": "{path:notes}" }`. `in` is `tab` (the default: where a typed page opens, with the bar's Cmd and Shift choices), `background`, `split` or `window`. A written `in` wins over held modifiers. `space` is a Space's name: the page opens there and the window shows that Space. `path` opens a file or folder with the system's default app. |
| `steps` | a list of 1 to 20 steps (below) |
| `run` | an argument list (0.5, 0.6) |
| `timeout` | seconds, for `run` |
| `notify` | `failure` (default), `always`, `never`: when a notice is shown after a `run` or a chain |

A step is:

- a string: a command id of the registry (`split.create`), an action id (`split.add_left`), or the id of another entry whose kind is not `steps` (no nesting);
- `{ "command": "<id>", "optional": true }`: the same, and a failure does not stop the chain;
- `{ "open": … }` as above;
- `{ "run": [ … ], "wait": false }`: `wait` defaults to true (the chain goes on when the program has ended);
- `{ "wait_ms": 300 }`: 50 to 5,000;
- `{ "mode": "focus" }` or `{ "mode": "off" }`: accepted from Step 5 (h) on.

`"optional": true` may be written on any object step.

**What a failed step does.** A step fails when its command cannot run now (`chrome::IsCommandEnabled` or `CanRunKeyboardParityCommand` says no), its address does not come out valid, its program is skipped, ends with a code other than 0 or times out, or the window is gone. The chain stops there. Later steps do not run. Nothing already done is undone. Unless `notify` is `never`, a notice says "Standup stopped at step 4: scripts/standup-notes exited with 1". An optional step that fails is logged and the chain goes on.

**Running.** Steps run one after another on the UI thread; each next step is a posted task, so views settle between them. A whole chain is stopped after 120 s. One chain runs per window at a time; a second request while one runs is refused with "Standup is still running".

**In the command bar.** An entry is a row as today, found by title or alias and listed under `@actions`. The detail says `Command`; the hint shows its key when `keybindings.toml` binds it. A row that cannot run says why after its title, as a template row does today ("Add Page to Notes: turn on Run my programs"). Return closes the bar and then runs the entry, as built-in actions do.

**In `keybindings.toml`.** Nothing changes in the file: `"Mod+Alt+S" = "user.standup"`. An entry with `{query}` opens the bar with its alias typed, as today.

### Core

`commands_map.h`:

- `CommandEntry` gains `kind` (`kUrl`, `kOpen`, `kSteps`, `kRun`), `OpenSpec open`, `std::vector<CommandStep> steps`, `std::vector<std::string> argv`, `timeout_s`, `notify`, `uses_title`, `local_only`.
- `ResolveCommands` checks step ids against the registry (`FindCommand`) and against the entries that read cleanly: `entry 3: step 2 names split.creat, which is not a command`.
- The unknown-key warning lists the new keys.
- `kMaxCommandSteps = 20`, `kMaxCommandArgs = 32`.

### Browser hooks

- `command_file_entries.h`: `CommandEntryMatch`, `MatchCommandEntries`, `CommandEntryRun`, `PlanCommandEntryRun`. `CommandEntryRun::Kind` gains `kSteps` and `kRun`; planning stays pure.
- `command_bar.cc`: `CommandBar::AppendUserCommandRows`, `CommandBar::RunUserCommand` (today it builds an `AutocompleteMatch` and calls `Navigate`). For the new kinds it calls `Close(false)` and posts the run, as `CommandBar::RunAction` does.
- `RunCommandFileEntry` (`command_bar.cc:2778`) is what a key runs, through `RunKeyboardParityCommand` and `DispatchKeybindingTarget` (`keyboard_parity.cc:220`, `settings_shortcuts.cc:690`).
- **New** `command_actions.{h,cc}`: `RunCommandEntry(browser, entry, text)` and the step runner. A registry id runs through `CommandNumber` (`crescent/command_registry.h`) and `chrome::ExecuteCommand`; the three actions through `AddSplitOnLeft`, `ShowCrescentWelcome`, `ShowCrescentGuide`.
- Notices: `ShowCaptureNotice(browser, text)` (`notices.h`) is today's free-text notice; rename it `ShowTextNotice` and keep the old name as a wrapper.
- `open.path`: `platform_util::OpenItem`, already used by Settings.

### Tests

- ctest: `commands_map_test.cc` (each kind, more than one kind, step checks, argument forms, limits), **new** `templates_test.cc`, `program_rules_test.cc`, `places_test.cc`, `entry_id_test.cc`.
- Chromium: `commands_file_smoke` (planning of the new kinds); **new** `command_actions_smoke` (a chain with a fake runner: order, a failing step stops it, an optional step does not, one chain at a time); **new** `script_runner_smoke`, modelled on `hooks_smoke` (no shell, the environment, head and tail limits, time limit, the group is killed, every skip reason); `file_keybindings_smoke` (a key runs a `steps` entry).

### Docs

- `chromium/crescent/defaults/commands.jsonc`: the header comment (the sentence "Running one of Crescent's own commands by its id, from an entry, comes later" goes).
- **New** `docs/manual/commands.md`; `docs/manual/config-folder.md` (commands, `scripts/`, `local/`, Run my programs); `docs/manual/keybindings.md` ("Your own commands").
- `native/core/config/README.md`; `docs/implementation-status.md`; **new** `defaults/scripts/README`; the `crescent` skill (`defaults/agents/skills/crescent/SKILL.md` and `commands.md`).

### Risks

- A chain that half runs leaves the window in a state the person did not expect. There is no undo. The notice names the step.
- Commands that finish later than they return (a split being made) may not be settled when the next step runs. `wait_ms` is the escape; the builder should test `split.create` followed by `open`.
- `{title}` and `{query}` are text the person does not control. They are single arguments, but a program that passes them to a shell is still at risk; the manual says so.
- The registry's ids are permanent, so a chain written today keeps working; an id that is gone becomes a warning, not a crash.

## (b) Command-bar providers

### Format

```jsonc
{ "id": "user.jira", "title": "Jira", "aliases": ["jira"],
  "provider": { "run": ["scripts/jira-search", "{query}"],
                "min_chars": 2, "timeout_ms": 2000, "cache_seconds": 60, "max_rows": 6 },
  "open": "https://acme.atlassian.net/browse/{value}" }
```

- An entry with `provider` needs at least one alias.
- It has at most one of `open`, `run`, `steps`: what Return does with the chosen row, with `{value}`, `{label}` and `{query}`. With none of them, the row's value must be an `http` or `https` address without a login, and Return opens it.
- `provider.run` may use `{query}` only. Page placeholders are refused there.

| Key | Default | Range |
| --- | --- | --- |
| `min_chars` | 1 | 0 to 20. With 0 the program runs as soon as the alias and a space are typed, with an empty query. |
| `timeout_ms` | 2,000 | 200 to 10,000 |
| `cache_seconds` | 30 | 0 to 3,600 |
| `max_rows` | 6 | 1 to 20 |

**Output.** UTF-8, one row per line (LF or CRLF): `label TAB value TAB subtitle`. The subtitle is optional. A line with no TAB is a row whose value equals its label. Empty lines are skipped.

| Limit | Value | Over it |
| --- | --- | --- |
| stdout read | 64 KiB | the run fails |
| rows read | 50 | the rest are ignored |
| label, subtitle | 200 bytes each | the line is dropped |
| value | 2,048 bytes | the line is dropped |
| characters | the rule for command titles (no control, bidirectional or invisible characters) | the line is dropped |
| exit code | 0 | any other: no rows, and the status records it |

**The alias trigger.** Rows appear only when the first word typed is the alias, exactly, and a space follows ("jira fix login"). The alias beats a search engine's keyword, as today (`CommandEntriesHaveAlias`). Typing only part of the title finds the entry as one row, "Jira: type what to search", as a template entry shows today.

**Timing.** The program starts 150 ms after the last keystroke. A new query cancels the run in progress for that provider. While it runs the bar shows one row, "Jira: searching…", which Return does nothing on. On a failure or a time limit it shows "Jira: no answer" for that query. The bar never waits for a provider.

**Caching.** Rows are remembered in memory for `cache_seconds`, by entry id, the entry's content and the exact query. At most 32 queries per provider. A change of `commands.jsonc` clears it. Nothing is written to disk.

**Ranking.** Rows keep the program's order. Row *i* scores `kCommandBarNameStartScore + 100 - i`, the score a template entry with text gets today, so in alias mode the provider's rows lead and Crescent's own results (tabs, history, search) fill the list below them. At most `max_rows` are shown. No provider runs without its alias (open question 3).

### Core

- `commands_map.h`: `ProviderSpec` on `CommandEntry`, its checks and warnings.
- **New** `provider_rows.h`: `ParseProviderRows(output, limits) -> {rows, dropped, over_limit}`.
- **New** `provider_cache.h`: `ProviderCache` (put, get, expiry, the cap), taking the time as an argument as `HookDebouncer` does.

### Browser hooks

- **New** `command_providers.{h,cc}`: `CommandProviders::Get().Query(entry_id, query, callback)`; debounce, cancel, cache, the runner.
- `command_bar.cc`: `CommandBar::ContentsChanged` and `CommandBar::StartQuery` start a query; **new** `CommandBar::OnProviderRows` calls `BuildRows` when `generation_` still matches; `CommandBar::AppendTypedRows` adds the rows to `candidates` and `scores` before `CommandBarMergeOrderKeeping`; `Row` gains `provider_value` and `provider_label`; `CommandBar::RunUserCommand` fills the entry's template from them.
- No query is sent while an input method is composing text (`views::Textfield::IsIMEComposing`).

### Tests

- ctest: **new** `provider_rows_test.cc` (every limit, CRLF, TAB counts, bytes that are not UTF-8, 1 MiB with no line end), `provider_cache_test.cc`, `commands_map_test.cc` additions.
- Chromium: **new** `command_providers_smoke` with a fake runner (debounce, cancel, cache hit and expiry, the "no answer" row, row order against autocomplete results, alias against an engine keyword); `command_bar_smoke` additions.

### Docs

`docs/manual/commands.md` (a "Live results" section with a ten-line example script), the `commands.jsonc` header comment, the core README.

### Risks

- A slow or heavy program runs on many keystrokes. Debounce, one run per provider and the time limit bound it.
- What the person types after the alias goes to their program. That is the feature; the manual says it plainly.
- Rows are text only. A row can still carry a misleading label; the value is what opens, and the row's detail shows the address when the value is one.
- A program that ignores `TERM` is killed 5 s later; until then it counts against the limit of 2.

## (c) Menus

### Decision: a new `menus.toml`

Menus go in `menus.toml`, not in `commands.jsonc`, for four reasons:

1. **It can be edited one entry at a time.** The TOML editor exists; JSONC has none. Settings, the CLI and sync can then change one menu node and keep the rest of the file.
2. **The plan syncs menus in Step 5 and `commands.jsonc` only in Step 9.** That order only works if menus are not inside `commands.jsonc`.
3. **Data and code stay apart.** `commands.jsonc` may hold argument lists, which the sync design treats as code. A menu node is plain data. One file with both would have to be held to the stricter rule.
4. **Ids.** `commands.jsonc` allows only `user.` and `crescent.` ids, and the registry promises that no command id starts with those. Renaming `tab.archive` there would break both rules.

### Format

The id is the table's path under `menu`, written without quotes. A table's plain keys are its fields; its sub-tables are its children.

```toml
[menu.tab.archive]              # one of Crescent's commands, by its id
title = "Done"

[menu.site.toggle_blocking]
hidden = true

[menu.work]                     # a group of your own
title = "Work"
aliases = ["w"]

[menu.work.standup]             # a row in the group
command = "user.standup"        # an entry of commands.jsonc, or a command id
order = 10

[menu.work.ci]                  # a group inside the group
title = "CI"

[menu.work.ci.rerun]
command = "user.rerun_ci"
title = "Run CI Again"
```

Three kinds of node:

| Kind | Recognised by | Fields |
| --- | --- | --- |
| Override | its id is a command id, an action id, or an entry id of `commands.jsonc` | `title`, `hidden`, `aliases` |
| Row | it has `command` | `command`, `title`, `hidden`, `aliases`, `order` |
| Group | it has no `command` and is not an override | `title` (required), `hidden`, `aliases`, `order` |

- `title`: 1 to 200 bytes, the checks command titles have. `aliases`: up to 3, the rule of `commands.jsonc`.
- A field is never a table, so a field and a child cannot be confused. A key with a dot in it (`[menu."work.standup"]`) is refused with "write [menu.work.standup] without quotes".
- The first part of every registry id (`tab`, `space`, `split`, …) and `user` and `crescent` are reserved: under them only overrides are allowed. `[menu.tab.done]` gives "tab.done is not a command; a group of your own cannot be called tab".
- At most 500 nodes, 4 levels, 20 warnings.

**What an override does.**

- `title` replaces the command's name in the command bar and in Settings > Shortcuts, which shows "Done · Archive Tab". Typing the original name still finds it.
- `hidden = true` takes the command out of the command bar, `@actions` included. Its keys still work, `steps` can still run it, and Settings > Shortcuts still lists it, marked "Hidden from the command bar".
- The macOS menu bar and context menus keep Crescent's own titles (open question 4).

**What a group does.** Typing its title or an alias shows one row, "Work ›", with the detail `Menu`. Return or Tab enters it: the bar shows a pill "Work", as it does for `@actions`, and lists the group's rows by `order`. Typing filters them. A group inside a group nests. Backspace in an empty field leaves, as for any scope. `@actions` with nothing typed lists the groups first. A row is one more place for its command; the command still shows at the top level unless an override hides it. A row whose command cannot run here is left out, as built-in actions are.

### Core

**New** `menus_map.{h,cc}`: `ResolveMenus(merged, entry_ids) -> MenusResolved { std::vector<MenuNode> nodes; warnings; more_warnings; }` with `MenuNode { id, kind, title, command, hidden, aliases, order, parent }`. Command ids come from `Commands()`.

### Browser hooks

- `config_service.h`: **new** `menus_resolved()`, computed on the file sequence when `menus.toml` or `commands.jsonc` changes, as `keybindings_resolved()` is.
- **New** `menu_file_entries.{h,cc}`: an observer like `CommandFileEntries`, with `TitleFor(command_number)`, `IsHidden(...)`, `Group(id)`.
- `command_bar.cc`: `CommandBar::ActionRows` (both loops: `Actions()` and `kSettingsShortcutCommands`) and `AppendUserCommandRows` apply titles and `hidden`; **new** `CommandBar::MenuRows`; `EnterKeyword`, `LeaveKeyword`, `UpdateKeywordHint` handle the new scope.
- `command_bar_scope.h`: `BarScope::kMenu`, `BarScopeLabel`, `BarScopePlaceholder`.
- `settings_view.cc`: `SettingsView::RenderShortcutRows` (label and the hidden mark).

### Tests

- ctest: **new** `menus_map_test.cc` (the three kinds, reserved names, a quoted key, a field written as a table, limits, order, and the shipped example).
- Chromium: **new** `menus_file_smoke` (pure: rows for a query, hidden, group contents); `command_bar_smoke` (enter and leave a group); `settings_actions_smoke` (the Shortcuts label).

### Docs

`docs/manual/commands.md` ("Your own menus"), `config-folder.md`, **new** `defaults/menus.toml`, the core README.

### Risks

- A renamed command no longer matches screenshots and help. Keeping the original name findable limits this.
- Hiding a command that has no key leaves it reachable only through `steps`. The Shortcuts page still lists it.
- The reserved first parts grow when the registry gains a subject. A person's group with that name then becomes a warning; the release notes must list new subjects.

## (d) Live Folders from a script

### What `live_folders` does today

Read in `chromium/crescent/live_folders.{h,cc}` and `live_feed.h`:

- A Live Folder follows one **RSS or Atom feed**. Nothing else is supported.
- It is made from the Space menu (`ShowNewLiveFolder`, `space_menu.cc:2010`). The folder's record in `crescent.sidebar_folders` carries `live_feed` (the address) and `live_items` (`{id, url, title}` for each item).
- Items are **unloaded pins inside the folder** (`spec.pinned = true`, `AddUnloadedSpaceTabs`). A folder cannot hold a tab that is not a pin (`MoveTabsTo` refuses it).
- An item's identity is made from the folder id and the address (`ImportUUID("live-folder/" + folder + "/" + url)`), so the same address is one item.
- Each refresh (`ApplyFeed`): new items are added in every window of the Profile; items that left the feed are closed everywhere; an item the person closed stays closed; the person's own pins in the folder are never touched.
- Refresh is every 30 minutes (`kRefreshInterval`), with retries after 5, 10 and 20 minutes (`Finish`); at most 25 items (`kMaxItems`) and 2 MiB.
- **A failure is not shown anywhere.** It only changes when the next try happens.
- Sync collects the items as ordinary pins. `phone_sync_collect.cc` leaves out only the local welcome folder itself, and re-parents the pins inside it.

### Format

`live-folders.toml`:

```toml
[live.review]
name = "Review"                    # the folder's name when Crescent makes it
space = "Work"                     # a Space's name; `profile = "…"` is optional
run = ["scripts/prs-to-review"]
every = "10m"                      # 5m to 24h; default 30m
max_items = 25                     # 1 to 50
```

The program prints JSON, at most 256 KiB: an array of items, or an object with `items`.

```json
[ { "title": "Fix the login page", "url": "https://github.com/acme/app/pull/812" },
  { "title": "Update the docs",    "url": "https://github.com/acme/app/pull/815" } ]
```

- `url`: required, `http` or `https`, at most 2,048 bytes, no login.
- `title`: optional (the host is used), cut at 300 bytes as today.
- Other keys are ignored. An item of another shape is dropped and counted.
- `gh search prs --json title,url` prints this shape already.
- An empty array empties the folder, as an empty feed does. JSON that does not parse, an exit code other than 0, a time limit or output over the limit is a **failure**: the folder keeps its items.

**The folder.** The first time an entry loads with its Space present, Crescent makes a folder at the top of that Space with `live_script = "<id>"` in its record. The link is the id, so the person can rename or move the folder. One Profile has at most one folder per id.

- The Space is missing: the entry is inert, with "live.review: no Space named Work in this Profile".
- The person deletes the folder: its id is remembered in the Profile (`crescent.live_script_dismissed`) and it is not made again. The Space menu's Live Folders submenu offers it again.
- The entry leaves the file: the folder stays with its items and stops updating. Its tooltip says "Not updating: live-folders.toml has no [live.review]".

**Refresh.** `every` replaces the fixed 30 minutes for that folder. Retries are 5, 10 and 20 minutes, never longer than `every`. The folder's menu gains **Refresh Now** (for feeds too). One run serves every window of the Profile. Nothing runs while the Profile has no window.

**Dedupe.**

- In one answer, the first item with an address wins.
- Across answers, the identity is the address, as today.
- New: an item whose address is already one of the person's own pins in that folder is not added.
- The title of an item that has not been opened follows the program's latest title.

**How items appear.** They are stored as today, as unloaded pins that the folder owns by identity. They are drawn as **live rows**, not as the person's pins:

- they sit below the person's own pins in the folder, in the program's order;
- they look like unloaded pins until opened;
- their menu has **Open**, **Keep as Pin** and **Remove**, and none of Rename, Snooze, Move to;
- **Keep as Pin** gives the row a new identity, so the program no longer owns it;
- **Remove** closes it, and it stays closed while the program still lists it;
- Cmd+D on a live row is **Keep as Pin**;
- a live row that leaves the answer is closed without an Archive entry, as today.

Live rows of a script folder are **not sent to the Hub** (sync design, decision 6). See open question 5 for feed folders.

**Failure display.** After the first failure of a folder that has never loaded, or the third failure in a row, the folder's header shows a small warning mark. Its tooltip reads "Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10." The mark goes with the next success. `config-status.json` gains `liveFolders` (`id`, `lastRun`, `lastOk`, `items`, `skipped`).

### Core

- **New** `live_folders_map.{h,cc}`: `ResolveLiveFolders(merged)` and `ReadLiveItems(root, max_items) -> std::optional<std::vector<LiveItem>>` (none: not the shape, which is a failure; an empty list: an empty folder).
- `ParseOptions` (`toml.h`) gains `json_array_root`; `ParseJsonc` then accepts a top-level array. Nothing else in the parser changes.
- **New** `durations.h`: `ParseDuration("10m")` for `every`, and later `archive_after`.

### Browser hooks

- `live_folders.cc`: `RefreshLiveFolders` (called from `settings_services.cc:192` and `:198`) reads the folder's `live_script` beside `kLiveFeedKey`; `RefreshFolder` takes the interval from the entry; **new** `RunScriptFolder` starts the program through `ScriptRunner`, parses on a pool thread and calls the existing `ApplyFeed(window, folder_id, title, items)`; `Finish` and `Feeds()` are reused for the retries.
- `live_folders.h`: **new** `kLiveScriptKey`.
- **New** `live_folder_file_entries.{h,cc}`: the observer, and making the folder (`CreateSidebarFolder` in `folder_registry.h`, as the New Live Folder dialog does at `live_folders.cc:301`).
- `folder_views.cc`: `SidebarFolderHeader` (the mark and tooltip), the folder's rows (live rows after own pins) and the row menu.
- `space_menu.cc:1930`: the Live Folders submenu lists the file's entries that have no folder.
- Sync: `phone_sync_collector.cc:234` builds `CollectedFolder`; add `generated` to `CollectedPin` (`phone_sync_collect.h`) for a pin whose identity is in the `live_items` of a folder with `live_script`, and skip it in the pin loop of `phone_sync_collect.cc` next to the guide-page skip.

### Tests

- ctest: **new** `live_folders_map_test.cc` (the entry, both JSON shapes, each bad item, limits, empty against failure), `jsonc_test.cc` (array root on and off), `durations_test.cc`.
- Chromium: `sidebar_policy_smoke` (pure parts); **new** `live_script_smoke` with a fake runner (items added and removed, a failure keeps them, a removed row stays closed, a deleted folder is not made again); `phone_sync_collect_smoke` (live rows are left out).

### Docs

**New** "Live Folders" section in `docs/manual/commands.md` or its own page; `config-folder.md`; **new** `defaults/live-folders.toml`; the core README; `docs/implementation-status.md`.

### Risks

- The row drawing and menu are the largest unknown: today's code treats items as pins everywhere. The builder should list every place that enumerates a folder's pins before changing the drawing.
- A program that prints different addresses each run (a session id in the query) churns the folder. The manual says to print stable addresses.
- Leaving live rows out of sync changes what the phone shows for that folder: it shows the folder with the person's own pins only.
- Two computers with the same entry each fill their own folder. That is the intended result.

### Items the person took out

Decided on 2026-12-18. An item the person moved out of the folder, made a Favorite or unpinned is theirs. A Favorite counts the same as a move out.

- The folder keeps the item in `live_items`, under the identity it was stored with, and puts it on `live_closed`. So every check uses the stored identity, also after the folder gets a new id (a move to another Space, or Delete Space with Move).
- The program does not add that address to this folder again, even after the person removes their own copy. An unpin or a removal is noted at once; a move or a Favorite at the folder's next answer.
- A closed item is never given to a window, and the folder never closes, renames or hides from sync a pin of it that the person puts back.
- What the program stops listing is forgotten, closed or not. Listed again later, it is a new item. It is added unless a tab or pin of the person's holds its identity, which in a folder with a new id an older copy does not.

### Delete Space with Move and sync

A program folder's copy in the other Space is plain. So its former program pins (up to 50) start to sync to the phone and other computers like any of the person's pins.

### Known limits

Noted on 2026-12-18. Not to be changed now.

- Moving a single folder to another Space that stops half way may leave two folders with the same source.

## (e) Safe mode

### What starts it

| Trigger | Where |
| --- | --- |
| Option held while Crescent starts (macOS) | read once at startup |
| `--crescent-safe-mode` or `CRESCENT_SAFE_MODE=1` | every OS; the way in on Linux and Windows |
| Two starts in a row that ended badly within 60 seconds | automatic (macOS and Linux; Windows has no marker yet) |

"Ended badly" means the start did not last 60 seconds and did not quit cleanly. A marker file in the user data directory, `crescent-start-state` (`{"earlyExits": n}`), is written and flushed at startup with `n + 1`, and reset to 0 after 60 seconds of running or at a clean quit. A start that reads 2 is a safe-mode start, and resets it. With `--user-data-dir` the marker is neither read nor written (the rule the `settings.toml` upgrade uses): a test copy that is killed quickly never enters safe mode, and its starts are not counted against the folder the person's own browser uses, so opening that folder later without the switch is not affected. `--crescent-safe-mode-early-exits-for-testing=<n>` forces the count, and with it the marker is used again, for a test. The 60-second reset is written by a background task (a sequenced `MayBlock` ThreadPool task with `BLOCK_SHUTDOWN`), not on the UI thread; every marker write goes through one lock, so the clean-quit write, which stays synchronous in `StopBrowserService`, always lands after a reset that was already running.

### What it does

The config folder is not used for that run: `ConfigService::StartBrowserService` leaves `options.config_folder` empty and sets `folder_error` to "Safe mode: your config folder is not being read". The browser already handles a missing folder, so every file-backed feature falls to shipped defaults: settings, keys, link rules, commands, menus, rules, download rules, modes, layout, the person's themes. No hook and no program runs. Theme sync and, later, customization sync pause. Later steps add: mods off, SuperBoosts off.

Not changed: Profiles, tabs, pins, extensions, history, passwords.

Nothing in the folder is changed. Settings controls that write a file are off, with the reason, as they are today when there is no folder.

### What the person sees

Once the first window is up, one dialog:

```
Crescent started in safe mode

Crescent closed unexpectedly twice in a row, so it did not read your
config folder this time. Your files are unchanged.

Not loaded:
  settings.toml   keybindings.toml   commands.jsonc   rules.toml
  3 themes   2 hooks   4 scripts   1 mode

      [ Open Config Folder ]   [ Restart Normally ]   [ Continue ]
```

The first sentence names the reason: the Option key, the switch, or the two bad starts. The list comes from one listing of the folder's top level and of `themes/`, `hooks/`, `scripts/` and `modes/` (names and counts only; no file is parsed, and a link is listed as itself, never followed). If the config folder itself is a link, or a link lies between `$HOME` and it, nothing is listed and the dialog says so in one line (the same test `ConfigService` uses, now one shared `ConfigFolderIsLinked`; `base::IsLink` also reports a junction on Windows, which has not been tried here). The list holds at most 64 names: the files the folder is read for are always on it, and when others are left out the last item says "and N more". The enumeration stops at 5,000 entries, but the five known names are kept whatever their place in the filesystem's order, so a folder with thousands of other names still lists them. While safe mode lasts, the sidebar footer shows a "Safe mode" pill that opens the dialog again, and Settings > Advanced shows the same line. `config-status.json` gains `safeMode: { "on": true, "reason": "early_exits", "skipped": [ … ] }`.

**Continue** is the default button (Chromium does not let Cancel be the default on macOS), so it is the OK button. **Restart Normally** restarts the browser without safe mode, in two steps. Pressing it only records the request (`RequestNormalRestart`) and asks Chromium to restart (`chrome::AttemptRestart`, which sets `prefs::kRestartLastSessionOnShutdown`); a `PrefChangeRegistrar` on that preference forgets the request if Chromium clears it, which is what a cancelled restart does (`SetTryingToQuit(false)`). Nothing else changes then, so a cancelled restart leaves nothing behind. The change is made at the commit point: `ChromeBrowserMainParts::PostMainMessageLoopRun` calls `StopBrowserService` (patch 0004) before `ShutdownPostThreadsStop` builds the relaunch command line from `CommandLine::ForCurrentProcess()`, so `EndSafeModeRun` removes the safe-mode switches, appends a one-shot `--crescent-normal-restart` and resets the count only if the request is still pending and the preference is still set. `DecideSafeMode` honours that switch over the switch, the variable, the Option key and the count (so a person still holding Option is not sent back to the dialog); the browser that reads it takes it off its own command line. The environment is never changed (`UnSetVar` on a running multithreaded process is unsafe, `base/environment.h`): on macOS the relaunch goes through LaunchServices and does not inherit it; on Linux and Windows the new process does, so when `CRESCENT_SAFE_MODE` is still set in a process that read the switch, the switch stays on its command line and the next restart is ordinary too, until the person starts Crescent from that shell again. **Open Config Folder** reveals the folder when it is there and never makes it; when it is not there, a small dialog says so. It is the extra button, which leaves the dialog open.

### Core

**New** `safe_mode.h`: `SafeModeDecision DecideSafeMode(SafeModeInputs)` (switch, environment, key held, early exits, has `--user-data-dir`), `NextEarlyExits`, `SkippedSummary(names, counts)`, the dialog's sentences, and the `safeMode` part of `BuildStatusJson`.

### Browser hooks

- `ConfigService::StartBrowserService` (`config_service.cc:2428`): the decision is made before `ResolveFolderFromProcess`'s result is used. It may block there, as migrations do.
- **New** `safe_mode.{h,cc}` and `safe_mode_mac.mm` (`NSEvent.modifierFlags` for the Option key).
- `ConfigService::StopBrowserService`: the clean-quit reset, and the commit point of Restart Normally.
- The 60-second reset: a timer started in `StartBrowserService`; the timer fires on the UI thread and posts the write to a ThreadPool task.
- The dialog: a `ui::DialogModel`, as Settings' dialogs are (`settings_view.cc`, `AddLinkRouteDelegate`), shown from the first normal window (`WatchForSnapshots` in `window_pins.cc` is a per-window entry point that already runs then).
- The pill: `SidebarFooter` (`folder_views.cc:1421`). Step 5 (h) reuses it for the active mode.
- Restart: `chrome::AttemptRestart()`.
- `theme_sync_host`: already reports a problem when there is no folder; check that it does not treat an unread folder as an emptied one.

### Tests

- ctest: **new** `safe_mode_test.cc` (every input, the counter, the summary, the status text).
- Chromium: **new** `safe_mode_smoke` (the switch gives defaults and runs no hook, with the shipped defaults loaded and a settings file whose value would show if it were read; the marker's life: written, reset after the timer on a background thread, reset at a clean stop; two early exits; `--user-data-dir` neither reads nor writes the marker; Restart Normally changes nothing until the commit, a cancelled restart leaves nothing behind, the variable is never touched; a config folder that is a link lists nothing; a folder of 10,000 names keeps the five known ones); `config_service_smoke` (status file).

### Docs

`docs/manual/config-folder.md` ("When something is wrong" gains safe mode); `docs/manual/agents.md` and the `crescent` skill's `SKILL.md` ("if Crescent will not start, start it in safe mode").

### Risks

- Content blocking's two switches live in `settings.toml`, so in safe mode they are at their defaults. The dialog's list names `settings.toml`; the manual says so. A browser-wide setting that Local State still holds (the upgrade has not moved it into the file yet) must not show through: for the run, the layer above Local State holds each such setting's registered default, and nothing is written to or cleared from Local State, so the next ordinary start sees the person's own values.
- A one-time migration that reads the config folder or the person's themes (the theme-defaults migration of each Profile, the `settings.toml` upgrade, the shortcuts move, a new version's migrations, `post-update`) does nothing in safe mode and records nothing, so the next ordinary start still runs it.
- The last check above matters: sync must never read "no folder this run" as "the person deleted everything".
- Option held while clicking a Dock icon also hides the app in front. That is macOS behaviour and harmless.
- A crash caused by something other than config also counts. Safe mode then costs one start with defaults, and says why.

---

# Step 5

## (f) `rules.toml`

### Format

```toml
[rule.gh-prs]
site = "github.com"
contains = "/pull/"
pin_to = "Work/Reviews"        # where Cmd+D puts it
tag = ["+work"]

[rule.figma]
site = ["figma.com", "figjam.com"]
archive_after = "never"
keep_loaded = true

[rule.docs-peek]
title = "RFC"
tagged = "work"                # set by an earlier rule
peek = false

[rule.jira-links]
contains = "jira"
space = "Work"
profile = "Personal"
order = -10
```

**Conditions.** A rule matches when every condition it writes holds. It needs at least one.

| Key | Matches |
| --- | --- |
| `site` | a site or a list of up to 10: the page's host is that domain or a subdomain (the rule of `links.toml`) |
| `contains` | text found in the address's host, path or query; ASCII capitals do not matter; at most 200 bytes |
| `title` | text found in the tab's title, ignoring case; at most 200 bytes |
| `tagged` | a tag that an earlier rule added |
| `profile` | optional: only this Profile, by name |

**Actions.** A rule needs at least one.

| Key | Value | Decided when |
| --- | --- | --- |
| `space` | a Space's name | a link arrives from another app (what `links.toml` does) |
| `pin_to` | `"Space/Folder/Sub"` | Cmd+D pins the tab |
| `peek` | `true`, `false` | a link is clicked on a matching page |
| `archive_after` | `"never"`, `"12h"`, `"24h"`, `"7d"`, `"30d"` | each auto-archive pass |
| `keep_loaded` | `true`, `false` | the tab's address or title changes, and when rules reload |
| `tag` | a list of `"+name"` and `"-name"` | in the same evaluation |

- `pin_to`: the first part is a Space's name, or `.` for the Space the tab is in (`"./Reading"`). The rest is a folder path. A `/` inside a name is written `\/`. `"Work"` alone pins at the top of that Space. The table form `{ space = "Work", folder = ["Reviews", "Mine"] }` means the same.
- `archive_after` uses the five choices Settings has, so the existing rule (`ShouldAutoArchive`) is unchanged.
- `peek = false` turns both Peek triggers off on matching pages. `peek = true` turns them on there even when the Profile's settings are off.
- A tag name is `[a-z0-9][a-z0-9_-]{0,31}`. A `tag` value without a sign is refused: "write +work to add the tag, or tagged = "work" to match it".
- Limits: 200 rules, 16 tags on one tab, 20 warnings.

**Evaluation order.**

1. Rules are sorted by `order`, then by place in the file; `local/rules.toml` replaces by id and its other rules come last.
2. All rules are walked once, in that order. A rule that matches adds and removes its tags at once, so a later rule can use `tagged`.
3. **For each action, the first matching rule that sets it wins.** Later rules cannot change it. This is the rule `links.toml` already has.
4. The result names, for each action, the rule that decided it. Settings and `config-status.json` show that id.

**Conflicts.** Two rules that set the same action and can match the same page are not an error: the earlier wins. When two rules have the same conditions and set the same action differently, the file gets one warning ("rule b never sets pin_to: rule a matches the same pages first").

Conditions an action cannot see give a warning too: a rule with `title` or `tagged` and only `space` ("the title is not known when a link arrives").

**When what `pin_to` names is missing.**

| Missing | Result |
| --- | --- |
| The Space | the rule is skipped for that action; Cmd+D pins where it would without the rule. "No Space named Work in this Profile". |
| A folder on the path | the same: skipped, nothing is created. "Work has no folder Reviews". |
| Two Spaces or folders with the name | the first in the sidebar is used, with a note, as `links.toml` does |
| The tab cannot be moved (a split pane, a grouped tab, a Favorite) | the pin is made where it is; no message |

A skipped action does not fall through to a later rule: the person wrote where this page goes, and a silent second choice would hide the mistake. The names are looked up at the moment of the action, so creating the folder fixes it at once.

**Cmd+D across Spaces.** When `pin_to` names another Space, the tab is pinned there, the window stays in the Space it shows, and a notice says "Pinned to Work › Reviews" (open question 8).

**With `links.toml` and Settings > Links.** For a link from another app the order is: `rules.toml` rules that set `space`, then `links.toml`, then the Profile's own rules from Settings. The first match wins.

- `links.toml` keeps working unchanged and is not migrated automatically.
- Settings > Links shows the three sources in that order; the file rules are read-only and named by id (`rules.toml: jira-links`) or number (`links.toml: route 2`).
- A button there, **Copy as Rules**, puts what the file amounts to on the clipboard as rules (`[rule.link-<n>]`), to paste into `rules.toml`; then the person takes the routes out of `links.toml`. No file is written (decided in review: converting two files safely was not worth it). It is off where a route names a Space name two Spaces share.
- See open question 10.

### Core

**New** `rules_map.{h,cc}`:

```cpp
struct RulesResolved { std::vector<Rule> rules; std::vector<std::string> warnings; size_t more_warnings; };
RulesResolved ResolveRules(const Value& merged, const PatternNormalizer& normalizer);
struct RuleSubject { std::string host, address, title, profile; };       // address: host + path + query
struct RuleOutcome { std::optional<Decided<std::string>> space; std::optional<Decided<PinTarget>> pin_to;
                     std::optional<Decided<bool>> peek, keep_loaded; std::optional<Decided<int>> archive_hours;
                     std::set<std::string> tags; };                      // Decided<T>: the value and the rule's id
RuleOutcome EvaluateRules(const RulesResolved& rules, const RuleSubject& subject);
PinTarget ParsePinTarget(const Value& value);                            // both forms, the \/ escape
std::string LinksAsRules(const LinksResolved& links);                    // the conversion's text
```

Site and `contains` matching is done in the core; the smoke checks that it agrees with `LinkRouteMatches`.

### Browser hooks

- `config_service.h`: **new** `rules_resolved()`; a startup read like `ReadLinksOnceForStartup` (`config_service.cc:2475`), because a link can start the browser.
- **New** `rules_browser.{h,cc}`: the observer; `RuleOutcomeFor(profile, url, title)`; a per-window `TabStripModelObserver` (`TabChangedAt`, insertions), set up where `WatchForSnapshots` is (`window_pins.cc:466`).
- `space`: `RouteLinkForProfile` (`link_file_routes.cc:68`, called from `quick_window.cc:290`) asks the rules before `EffectiveLinkRoutes`.
- `pin_to`: the Crescent hunk in patch 0004 around `chrome::PinTab(bwi)` (the `kActionWindowPinTab` action in `BrowserActions::InitializeToolbarAndMiscActions`). After a tab became a pin it calls **new** `PinByRule(bwi, tab)`, which finds the Space and folder by name (`kWorkspaceRegistryPref`, `kSidebarFoldersPref`, `IndexSidebarFolderChildren`) and calls `MoveTabsTo({tab}, target)` (`workspace_commands.h:316`, defined in `folder_views.cc`). `MoveTarget` gains `follow` (default true); the snooze branch there already moves a tab to another Space without opening it.
- `peek`: `peek.cc:770` and `:810`, where `.setting` is filled from `kPeekLeavingPinsPref` and `kPeekShiftClickPref`.
- `archive_after`: `CrescentAutoArchive::Run` and `Eligible` (`settings_services.cc:293` to `:317`). `Run` returns early when the Profile's choice is Never; it must go on when any rule sets `archive_after`.
- `keep_loaded`: `keep_loaded.h` gains a second flag, set by rules and never saved with the tab. `IsKeptLoaded` answers true for either, so the patched readers need no change (patch 0004 at `:1495`, `:2954`, `:6421`; patch 0008 at `:568`, `:1736`). The places that **save or copy** the flag must use a **new** `IsKeptLoadedByPerson`: patch 0004 at `:4330`, `:4626`, `:4632`, `:4766`. `residency.cc:75` (`IsTabKeptLoaded`) feeds the menu, which shows "Keep Loaded (rule figma)", checked and off.
- Settings > Links: the page in `settings_view.cc` (`kPageLinks`).

### Tests

- ctest: **new** `rules_map_test.cc`: each condition and action, order and `local/`, first-wins, tags through three rules, every warning word for word, `ParsePinTarget`, limits, the shipped example, `LinksAsRules`.
- Chromium: **new** `rules_file_smoke`: matching against `LinkRouteMatches`; a link routed by a rule before `links.toml`; Cmd+D into a folder, a sub-folder, a missing folder, another Space; the archive pass; the kept-loaded flag is not saved with the session; Peek on and off. `links_file_smoke` (order with rules), `sidebar_policy_smoke`.

### Docs

**New** `docs/manual/rules.md`; `config-folder.md`; **new** `defaults/rules.toml`; the `links.toml` shipped comment (one line pointing to rules); the core README.

### Risks

- A wide `keep_loaded` rule keeps many pages in memory. Cap: 25 rule-kept tabs per window, the rest are not kept and the status says so.
- The four save-and-copy places for the Keep Loaded flag are in a patch. Missing one would turn a rule's flag into the person's own after a restart. The smoke covers the restart.
- `archive_after` shorter than the Profile's choice closes tabs sooner than the person set in Settings. The Archive keeps them for 60 days, and the Archive entry says "by rule gh-prs".
- A rule cannot see a private window, by design.

## (g) `downloads.toml`

### Format

```toml
[download.bank]
site = "mybank.com"
type = "pdf"
folder = "{path:finance}"        # local/paths.toml
name = "{date}-{name}"

[download.installers]
type = ["dmg", "pkg", "installer"]
folder = "{downloads}/Installers"
clean_after_days = 7

[download.figures]
type = "image"
site = "figma.com"
folder = "~/Pictures/Figma"
open_with = "{path:preview}"
```

| Key | Value |
| --- | --- |
| `site` | a site or a list of up to 10. Matches the site of the page the download started on, or the site the file came from. |
| `type` | a file extension without the dot, a kind word, or a list of up to 20. Kinds: `image`, `video`, `audio`, `archive`, `document`, `installer` (a table in the core). Matched against the extension of the name Chromium chose. |
| `folder` | a path as in 0.4 |
| `name` | a template for the name without its extension: `{name}`, `{date}`, `{time}`, `{site}`, `{host}`. The extension is always the one Chromium chose. |
| `open_with` | `"default"`, or `{path:name}` naming an app. macOS only so far. A program that is not an app is refused: use a `download-finished` hook |
| `clean_after_days` | 1 to 365 |
| `order`, `profile` | as for rules |

A rule needs `site` or `type`, and at least one of `folder`, `name`, `open_with`, `clean_after_days`. The first matching rule wins as a whole (download rules do not combine). At most 100 rules.

### Safety

- **Never overwrites.** The rule only proposes a folder and a name. Chromium's own reservation still makes the name unique ("invoice (1).pdf"); the conflict action is left as Chromium set it.
- **Never changes a warning.** Danger checks, Safe Browsing and the download's choices on its row are untouched. The rule runs before them and changes only the path.
- **Folders.** A folder written in the file (`~/…`, `{downloads}/…`) must end up inside the home folder. A folder outside home is possible only through `{path:name}`, which lives in `local/paths.toml`, never syncs, and was written on this computer. Refused in every case, after links are followed:
  - the home folder itself;
  - any path with a part that starts with `.`;
  - `~/Library` (macOS) and `%APPDATA%`;
  - the config folder and the browser's data folder;
  - anything inside an app bundle;
  - `/`, `/System`, `/Library`, `/usr`, `/bin`, `/sbin`, `/etc`, `/private/etc`, and Windows system folders.
- A refused or unknown folder makes the rule inert: the download goes where it would without the rule, and the status says why.
- A missing folder is created, with the folders above it, only below a folder that passed the checks.
- **Names.** The filled name passes through Chromium's own cleaning. On top of that: a leading `.` becomes `_`, separators are removed, and the result is at most 200 bytes. If nothing is left, the original name is used.
- **`open_with`** never opens a file that Chromium marks dangerous, insecure, or of a type it would not open by itself; never one with an address that is on Safe Browsing's malware list or was not looked up there, or with a step that was not secure; never in a private window. It opens only an allow-list of types: images and plain text with the system's app, and also PDF and some audio and video with an app the rule names. It runs once, when the download completes, and asks for at most three openings a minute.
- **Private and guest windows:** download rules do not apply.
- **"Ask where to save each file" is on:** the rule's folder and name are what the Save panel starts with. The person's answer wins.

### Clean-after

- When a rule with `clean_after_days` placed a file, a record is kept in the Profile: path, folder, file identity, size, write and change times, completion time, rule id. It is made only when the file at the final path is the one the browser wrote.
- Sweeps count wall-clock days, not the Archive's clock, which takes up to two days from one jump. A sweep moves nothing when it is the first, when the clock went back, or when the one before was over 48 hours ago. A file is due a whole `clean_after_days` after both its download and the first sweep that saw it.
- A sweep moves a due file to the **Trash** when it is still provably the same file in the same folder.
- A file the person renamed, moved or edited is never touched; its record is dropped.
- At most 100 files per sweep, 5,000 records; a record is given up after 3 failed moves.
- Where there is no Trash helper (Linux and Windows at first), nothing is removed and the status says so.
- The Library's download list marks such a file "Moved to the Trash by rule installers".

The contract the browser side keeps is in [the implementation status](../../implementation-status.md), under `downloads.toml`.

### Core

**New** `downloads_map.{h,cc}`:

```cpp
DownloadsResolved ResolveDownloads(const Value& merged, const PatternNormalizer& normalizer = {}, const PlaceInputs* places = nullptr);
std::optional<DownloadPlan> PlanDownload(const DownloadsResolved&, const DownloadSubject&, const PlaceInputs&);
std::string FolderRefusal(std::string_view real_path, const DownloadFolderInputs&);   // pure: the list above
bool CheckDownloadFolder(DownloadPlan*, const ResolvedFolder&, DownloadFolderInputs);
bool ConfirmDownloadFolder(DownloadPlan*, const ResolvedFolder&);                     // the second look
std::string FillDownloadName(std::string_view name_template, const NameValues&);
bool DownloadTypeOpens(std::string_view file_name, bool in_named_app);
DownloadOpenDecision DecideDownloadOpen(std::string_view open_with, const DownloadOpenFacts&, const PlaceInputs&);
bool AddCleanupRecord(std::vector<CleanupRecord>*, CleanupRecord, const FileIdentity& written);
CleanupSweep BeginCleanupSweep(std::vector<CleanupRecord>*, int64_t* last_sweep_ms, int64_t now_ms);
bool IsCleanupRecordStale(const CleanupRecord&, const FileFacts&, const ResolvedFolder&);
bool IsCleanupDue(const CleanupRecord&, const FileFacts&, const ResolvedFolder&, const CleanupSweep&);
CleanupAction DecideCleanup(const CleanupRecord&, const FileFacts&, const ResolvedFolder&, const CleanupSweep&);
bool NoteCleanupFailure(CleanupRecord*, int64_t now_ms);
```

### Browser hooks

- `S/chrome/browser/download/download_target_determiner.cc`, `DownloadTargetDeterminer::DoGenerateTargetPath`, in the branch that is not a forced path, after `target_directory` is chosen and just before the lines `should_notify_extensions_ = true;` and `virtual_path_ = target_directory.Append(generated_filename);` (lines 406 and 407). Patch 0008 already edits this file. The hunk calls **new** `crescent::ApplyDownloadRule(download_, &target_directory, &generated_filename, &create_target_directory_)`. `containment_directory_` follows `target_directory` in the existing code.
- When a rule set the folder, the hunk leaves `should_notify_extensions_` false in place of that line's `true`. Otherwise `DoNotifyExtensions` / `NotifyExtensionsDone` would move the file back under the Downloads folder.
- **New** `download_rules.{h,cc}`: the observer, the real-path check, the record store, `open_with`, the cleanup pass.
- Completion: the watcher in `hooks_browser.cc` (`LookAtDownload`, which already finds the moment a download completes and skips private Profiles) calls the rule's completion step before `HookEvents::Get().DownloadFinished`.
- Cleanup tick: the Archive's keeper (`archive_expiry_policy.h`: `ArchiveSweepIsDue`) may wake the sweep. The days are wall-clock days (`BeginCleanupSweep`), not `StepArchiveClock`'s.
- **New** `trash_mac.mm` (`-[NSFileManager trashItemAtURL:resultingItemURL:error:]`).
- `open_with`: `NSWorkspace` with a reference to the file that was checked, never a path, and an app chosen before that: the system's for the type (`default`) or the one the rule names. No program is started.

### Tests

- ctest: **new** `downloads_map_test.cc`: matching, kinds, first-wins, every folder refusal (each OS's paths), name templates with hostile values, the cleanup decision.
- Chromium: **new** `download_rules_smoke`: a real download into a rule's folder; a second one gets a unique name; a refused folder; a link that points outside home; a private window; a dangerous file keeps its warning and is not opened; cleanup moves an untouched file and leaves an edited one. `download_choices_smoke` must still pass unchanged.
- Test profiles set `download.default_directory`, so a test never writes the person's Downloads folder.

### Docs

**New** `docs/manual/downloads.md`; `config-folder.md`; **new** `defaults/downloads.toml`; the hooks README (the `download-finished` path is the final one).

### Risks

- The hunk sits in Chromium's download path. A mistake there affects every download; the rule must be a no-op when no rule matches, and the smoke checks that first.
- Extensions that rename downloads are not asked for a matched download.
- Cleanup deletes the person's files. Trash only, untouched files only, wall-clock days with no move after a jump or a long gap, and a per-sweep cap are the guards.
- macOS may ask for permission the first time Crescent writes to Documents or Desktop.

## (h) Modes

### Format

One file per mode, `modes/<id>.toml`:

```toml
title = "Focus"

[settings.sidebar]             # the keys of settings.toml, under `settings`
edge_reveal = false

[settings.peek]
shift_click = false

[rule.no-social]               # the shape of rules.toml
site = ["x.com", "reddit.com"]
archive_after = "12h"

[rule.figma]                   # same id as a rule of rules.toml: replaces it while the mode is on
disabled = true

[widget.prs]                   # the shape of layout.toml
hidden = true
```

A mode may hold only `title`, `settings`, `rule` and `widget`. Keys, commands, menus and download rules are not part of a mode. At most 32 modes, 64 KiB each.

One file per mode differs from the sync design's sketch (`modes.toml` with `[mode.<id>]`). A mode repeats the shapes of three other files, which would be four levels deep in one file, and a whole file is a natural single sync entry.

**What the overlay does** while a mode is on:

- **Settings:** a key the mode sets wins over `settings.toml` and over each Profile's own value.
- **Rules:** a mode's rule replaces the rule with the same id; its other rules come before every rule of `rules.toml`. `disabled = true` switches a base rule off.
- **Widgets:** a mode's widget replaces or adds one; `hidden = true` hides one.

Only one mode is on at a time. Turning a mode off removes the overlay; nothing was written anywhere.

**Which mode is on** is kept in Local State (`crescent.mode.active`, a mode id or empty). It is per computer and browser-wide, it is not in the config folder, and it never syncs. It survives a restart. A mode whose file is gone turns off, with a line in the status.

**Switching.**

| By | How |
| --- | --- |
| The command bar | each mode is a row "Mode: Focus" (detail `Mode`, with "On" when it is). Return turns it on, or off when it is on. |
| A command | `mode.off`, and `mode.show` (opens the bar listing the modes): two new registry actions |
| A key | `"Mod+Alt+F" = "mode:focus"` in `keybindings.toml`: turns Focus on, or off when it is on |
| A chain | `{ "mode": "focus" }` or `{ "mode": "off" }` as a step |
| The CLI (Step 4) | `crescent mode set focus`, `crescent mode off`, `crescent mode list --json` |

**What shows.**

- A pill with the mode's title in the sidebar footer while a mode is on. A click opens a menu of the modes and **Off**.
- Settings > Advanced: a row "Mode" with a popup.
- A setting that the mode sets says "Set by the mode Focus" under it, and its control is off while the mode is on.
- A notice when a mode goes on or off ("Focus on").

### Core

**New** `modes_map.{h,cc}`: `SelectModeFiles(names)` (the id rule, the cap, hidden files), `ResolveMode(id, value) -> Mode`, and `ApplyMode(base_settings, base_rules, base_layout, mode) -> { settings, rules, layout, mode_keys }`, where `mode_keys` lists the setting paths the mode set. `keybindings_map.h`: the value `mode:<id>` and `KeyTarget::kMode`.

### Browser hooks

- `config_service.cc`: `modes/` is listed and read like `themes/` (the watcher is already recursive); **new** `ConfigService::modes()` and `SetActiveMode(id)`; the merged values handed to observers of `settings.toml`, `rules.toml` and `layout.toml` are the overlaid ones, with `mode_keys` beside them.
- `file_settings.{h,cc}` (`FileSettings`): the note under a row and the disabled control use `mode_keys`.
- Local State pref registration beside `kShortcutOverrides`.
- `command_bar.cc`: **new** `CommandBar::ModeRows`, added in `ActionRows`.
- `sidebar_commands.h`: number slots for `KeyTarget::kMode` next to `kFirstEntryKeyId` (32 slots); `DispatchKeybindingTarget` gains a `mode` callback.
- `folder_views.cc`: `SidebarFooter` (the pill from (e)).
- `settings_view.cc`: the Advanced page.

### Tests

- ctest: **new** `modes_map_test.cc`: file selection, each section's overlay, `disabled`, `hidden`, unknown sections, limits; `keybindings_map_test.cc` (`mode:`); `command_registry_test.cc` and `command_ids.lock` (the two new ids).
- Chromium: **new** `modes_smoke`: on and off change a setting and put it back; nothing is written to any file; the active mode survives a restart and is not in the config folder; a deleted file turns the mode off; a key toggles. `file_settings_smoke`.

### Docs

**New** `docs/manual/modes.md`; `config-folder.md`; `keybindings.md` (`mode:`); **new** `defaults/modes/README`.

### Risks

- A mode changes settings without a file changing, so "why is my sidebar different" needs the pill and the row note to be obvious.
- Content blocking's two switches are browser-wide and written to `settings.toml` by Settings. While a mode sets one, Settings must not write it; the disabled control covers that.
- No time-based switching in this step.

## (i) Widget slots: the declaration only

Step 5 ships the file, its checks and its place in modes. **Nothing is drawn and nothing runs until Step 7.**

### Format

`layout.toml` holds widget slots and nothing else. Any other table is refused with "layout.toml only declares widgets".

```toml
[widget.prs]
slot = "sidebar.top"              # or "sidebar.bottom"
title = "Pull requests"
exec = ["scripts/open-prs"]
interval = "5m"                   # 30s to 24h; default 5m
on_click = "https://github.com/pulls"
order = 10
```

This is the keyed form of the brief's `[[sidebar.widget]]`. The sync design binds new files to keyed tables, and the editor refuses arrays of tables.

| Key | Value |
| --- | --- |
| `slot` | `sidebar.top` (above the tabs) or `sidebar.bottom` (above the footer). Required. |
| `title` | optional; the accessibility name and the tooltip's first line |
| `exec` | an argument list (0.5); no placeholders except a leading `{path:name}` |
| `interval` | a duration |
| `on_click` | an `http` or `https` address, or the id of a command or of a `commands.jsonc` entry |
| `order`, `hidden` | placing; `hidden` is for modes |

At most 12 widgets, 6 per slot.

**Output contract** (for Step 7): the first 8 KiB of stdout. If, after trimming, it starts with `{`, it is JSON with `text` (required, at most 200 bytes), `tooltip` (at most 1,000 bytes) and `class` (one word of `[a-z0-9-]{1,32}`; Crescent knows `ok`, `warning`, `critical`, `muted`, and ignores others). Otherwise the first line is the text. The character rules are those of command titles. An exit code other than 0 keeps the last text and marks the widget stale.

### Core

**New** `layout_map.{h,cc}`: `ResolveLayout(merged, entry_ids) -> LayoutResolved` and `ReadWidgetOutput(output) -> WidgetOutput` (pure, so Step 7 only draws).

### Browser hooks

- Step 5: `ConfigService::layout_resolved()`, and the `programs` status lists each widget with `skipped: "widgets are drawn from Step 7"`.
- For Step 7, verified now so nothing is guessed later: the sidebar is `VerticalTabStripRegionView` (patched in 0006; `GetTopContainer()` for `sidebar.top`), and the footer is `SidebarFooter` (`folder_views.cc:1421`) for `sidebar.bottom`.

### Tests

ctest: **new** `layout_map_test.cc`: the entry, both slots, a non-widget table, limits, both output forms, hostile output, the shipped example. No Chromium smoke in this step beyond `config_service_smoke` reading the file.

### Docs

`config-folder.md` (one paragraph: the file exists; widgets appear with mods); **new** `defaults/layout.toml`. The manual page for widgets waits for Step 7.

### Risks

A declared widget that does nothing may confuse. The status line says so, and the shipped example's header does too.

## (j) More key triggers, and the Keybindings file tab

### Format

```toml
[all]
"Mod+G A"            = "space.previous"       # a sequence: press Mod+G, then A
"Mod+G S"            = "space.next"
"hold:Alt"           = "sidebar.toggle"       # hold Alt alone for 400 ms
"mouse:4"            = "tab.cycle_previous"   # the mouse's back button
"gesture:swipe3_left" = "space.previous"      # three-finger swipe (macOS)
```

| Trigger | Written | Rules |
| --- | --- | --- |
| Sequence | two or three chords separated by one space | The first chord follows today's chord rules. Later strokes may be plain keys. No stroke may be Escape or a key the system keeps. At most 100 sequences. |
| Hold | `hold:<modifier>` | One modifier alone: `Alt`, `Ctrl`, `Shift`, `Cmd`, `Fn`. Fires once after 400 ms if no other key or click came. |
| Mouse | `mouse:4`, `mouse:5` | The back and forward side buttons, over the page. |
| Gesture | `gesture:swipe3_left`, `swipe3_right`, `swipe3_up`, `swipe3_down` | macOS, three fingers. |

The value is what any line takes: a command id, an entry id, `""`, a table with `priority`, or `mode:<id>`. Lines with `mouse:` and `gesture:` are about a device: when keys sync later, they are never sent.

**Sequences in use.** After the first chord Crescent waits 1.5 s for the next stroke and shows a notice with what can follow ("Mod+G:  A Previous Space   S Next Space"). A key that is no next step ends the wait. With Command or Control it is then handled as usual at once (Cmd+Q quits, Cmd+W closes); a plain key, or one with Shift or Option, is not passed on, and neither is Escape, except in full screen, where it also leaves full screen. A dead key, or a key that would start composing, is the input method's wherever the focus takes text: it neither starts nor feeds a sequence. A chord that starts a sequence does nothing alone.

**Clash warnings.** Each skipped line is one warning with its line number, as today.

| Case | Result |
| --- | --- |
| The same trigger twice in a section | the first counts (today's rule) |
| A chord is bound alone and also starts a sequence | the lone binding is skipped: "line 7: Mod+G starts the sequence on line 4, so it cannot run tab.search alone" |
| A chord that starts a sequence is a default key | the default key is off; a **note**, not a warning: "Mod+G no longer runs Find Next; it starts a sequence" |
| One sequence is the start of another | the longer one is skipped |
| `hold:` with a chord, not a lone modifier | skipped: "hold works with one modifier key for now" |
| `mouse:` other than 4 or 5; a gesture that is not listed; a trigger this system cannot deliver | skipped, with the reason |
| `mouse:4`, `mouse:5`, a swipe | a note: "replaces Back on that button" |

Notes are shown in the Keybindings file tab and are not counted as problems in the Settings > Advanced line.

**Settings > Shortcuts** shows a command's sequence or other trigger in its row ("Mod+G A · File"). It cannot record one, and it never changes such a line (`AcceptedKeybindingLines` keeps excluding them).

### What Chromium allows

| Trigger | Feasible? | Why |
| --- | --- | --- |
| Sequences, macOS | **Medium** | The first chord arrives in `ResolveMacShortcut` (`settings_platform_mac.mm:196`) through `CommandForKeyEvent` (patch 0007), which sees only key-down events that AppKit treats as key equivalents. A plain second key never gets there. While a sequence waits, a local event monitor (`+[NSEvent addLocalMonitorForEventsMatchingMask:]`, the pattern `CaptureMacShortcut` at `settings_platform_mac.mm:191` uses) must take the next key down. Input methods and key repeat need care. |
| Sequences, Linux and Windows | **Medium, later** | The first chord arrives in `BrowserView::FindCommandIdForAccelerator` (patch 0006). The next stroke needs a pre-target handler on the window while waiting (`BrowserView::PreHandleKeyboardEvent` covers keys headed for the page only). The state machine is shared; the plumbing waits for the Linux work. |
| `mouse:4`, `mouse:5` | **Medium** | Chromium acts on these buttons in `WebContentsImpl::HandleMouseEvent` (`S/content/browser/web_contents/web_contents_impl.cc:4915`), after the page. `WebContentsDelegate::PreHandleMouseEvent` (`S/content/public/browser/web_contents_delegate.h:370`) runs first. The tab's delegate in Chromium 160 is `BrowserWebContentsDelegate` (`S/chrome/browser/ui/browser_web_contents_delegate/browser_web_contents_delegate.h`); it overrides `PreHandleKeyboardEvent` but not the mouse one, so one new override there is needed. Patch 0004 already edits that folder. Over the sidebar the buttons do nothing on macOS. |
| Other mouse buttons | **Hard: not planned** | Blink's button type has only left, middle, right, back and forward. A sixth button never reaches the browser. |
| Three-finger swipe | **Small** | `GetGestureCommand` (`S/chrome/browser/ui/views/frame/browser_view.cc:522`) maps the swipe to Back and Forward. It fires only when macOS sends `swipeWithEvent:` (`S/components/remote_cocoa/app_shim/bridged_content_view.mm:1163`), which depends on the person's Trackpad settings. Up and down usually belong to macOS. |
| Two-finger swipes, pinch, rotate | **Hard: not planned** | They go to the page (`render_widget_host_view_cocoa.mm`) and to Chromium's history swipe. Taking them would fight scrolling. |
| `hold:<modifier>`, macOS | **Hard** | Needs a monitor for modifier changes and a timer, and it must not fire while the modifier is used for a click, a drag or text selection. Alt alone means the menu bar on Windows. |
| Hold a chord; hold that runs while held and stops on release | **Hard: not planned** | A tap would have to wait for the key to come up, which slows every tap of that key. A held action needs a start and a stop, and no command has that pair today. |

Recommendation: sequences, `mouse:4` and `mouse:5`, and the three-finger swipe in v0.2; `hold:` last, as its own pull request, and only if the earlier ones are stable (open question 12).

### The Keybindings file tab

Settings > Shortcuts gets two tabs at its top: **Shortcuts** (today's page) and **Keybindings file**.

```
~/.config/crescent/keybindings.toml · read 14:02          [ Only changes ]

  1   preset = "arc"
  2   omit_defaults = ["splits"]              ▍ turns off 9 default keys
  3
  4   [all]
  5   "Mod+Alt+9" = "page.find"                 adds a key for Find in Page
  6   "Mod+Shift+J" = ""                      ▍ was Downloads
  7   "Mod+T" = "tab.search"                  ▍ was Open Command Bar
  8   "Mod+G A" = "space.previous"            ▍ Mod+G no longer runs Find Next
  9   "Mod+K" = "tabb.new"                    ⚠ tabb.new is not a command
 10
 11   [linux]
 12   "Ctrl+Alt+K" = "user.board"               not used on this Mac

                              [ Open in Editor ]   [ Show in Folder ]
```

- **The text is the live file**, read-only, in a fixed-width font with line numbers. It shows the file as it is on disk, also when it does not parse; then the first line reads "line 12, column 5: …; the keys from the last version that could be read are still used" and line 12 is marked.
- **Each line has a note.** The kinds:

| Kind | Marked as changing a default | Note |
| --- | --- | --- |
| `replaces` | yes | "was Open Command Bar" |
| `turns off` | yes | "was Downloads" |
| `preset`, `omit_defaults` | yes | how many default keys they change |
| `adds` | no | "adds a key for Find in Page" |
| `same` | no | "the same as the default" |
| `overridden` | no | "line 31 in [macos] wins" |
| `other system` | no | "not used on this Mac" |
| `skipped` | warning sign | the reader's warning |

- **Only changes** filters to the marked lines and the warnings.
- **It reloads when the file changes**, keeping the scroll position by line. The page already listens: `shortcut_file_subscription_` calls `SettingsView::ShortcutFileChanged` (`settings_view.cc:1975`, `:3254`).
- No file yet: "No keybindings.toml yet. A change in the Shortcuts tab creates it." and **Open Config Folder**.
- At most 2,000 lines are shown; then "… 340 more lines. Open the file to see them."
- Editing stays in the person's editor and in the Shortcuts tab.

### Core

- `keybindings_map.h`: **new** `KeyTrigger { kind, std::vector<KeyChord> strokes, std::string device }`, `ParseKeyTrigger(text, os)`, `KeyTriggerText`; `KeyBinding` carries a trigger; `KeyTarget::kMode`; the clash rules in `ResolveKeybindings`; notes kept apart from warnings.
- **New** `KeySequenceTracker` (pure; the time is an argument): `Feed(stroke, now) -> kNone | kWaiting | kRun(binding) | kCancelled`, and `Continuations()` for the notice.
- **New** `keybindings_lines.h`: `DescribeKeybindingLines(text, os, entry_ids) -> std::vector<KeyLineNote { line, kind, note, changes_default }>`.
- `command_registry.cc`: `KeybindingsReference()` documents the new forms.

### Browser hooks

- `settings_shortcuts.{h,cc}`: `FileKeymap` gains the sequences (first chord → continuations), `mouse`, `gesture` and `hold` maps; `BuildFileKeymap`; `ResolveBoundShortcut` reports "starts a sequence".
- macOS sequences: `ResolveMacShortcut`, and a monitor in `settings_platform_mac.mm`.
- Mouse: a new `PreHandleMouseEvent` override in `BrowserWebContentsDelegate`, calling **new** `crescent::HandleBoundMouseButton(browser, button)` on mouse-up, the moment Chromium acts on these buttons.
- Gesture: a hunk in `GetGestureCommand`.
- Hold: **new** `key_hold_mac.mm`.
- Running the bound target: the existing path (`RunKeyboardParityCommand`, `DispatchKeybindingTarget`, `chrome::ExecuteCommand`).
- The tab: `SettingsView::Shortcuts` (`settings_view.cc:3220`) gains the two tabs (built like `SettingsTabButton`, `:390`) and **new** `SettingsView::KeybindingsFile`; `ShortcutPageState` (`:3248`) includes `KeybindingsHash` of the text.
- `config_service.h`: **new** `keybindings_text()` (the user file as last read, also when it does not parse) and `keybindings_lines()`, both made on the file sequence.
- `default_keys.h`, `ApplyMacShortcutMenus`: a default key that now starts a sequence loses its menu key, as an unbound key does today.

### Tests

- ctest: `keybindings_map_test.cc`: every trigger form and refusal, every clash row above word for word, notes against warnings; **new** `key_sequence_test.cc` (the tracker: time limit, Escape, a wrong key, three strokes); **new** `keybindings_lines_test.cc` (each kind, a file that does not parse, the other systems' sections, the 2,000-line cut); `keybindings_edit_test.cc` (Settings never touches a trigger line); `command_registry_test.cc` (reference text).
- Chromium: `file_keybindings_smoke` (a sequence runs its command; a displaced default); `file_keybindings_menu_smoke` (the menu key goes); **new** `key_triggers_smoke` (mouse and swipe through the pure deciders); `settings_actions_smoke` (the tab's rows from a file, and the reload).
- Live test with a real keyboard and mouse: sequences in a text field, with a Japanese input method, and with key repeat.

### Docs

`docs/manual/keybindings.md` (new section "More ways to trigger"; "The file and Settings > Shortcuts" gains the tab); `defaults/keybindings.reference.toml` (regenerated by `tools/keybindings_reference.py`).

### Risks

- A sequence takes its first chord away from the page and from Crescent. The note says which default went.
- A waiting sequence swallows one key that completes nothing. 1.5 s and the notice keep that visible.
- This step ships no new default key. Examples in the manual and the shipped files use keys reachable with the left hand and no arrow keys (owner's rule), such as `Mod+G A`; the brief's `Mod+J J` is valid but not used as an example.
- `hold:` can fire by accident while the modifier is held for a click. That is why it is last and optional.

---

# Pull requests

Each is sized for one builder and one reviewer: at most about 1,500 changed lines, tests included. Every PR carries its own docs and shipped example, is live tested in a `.dev` copy with its own `--user-data-dir` and `CRESCENT_CONFIG_DIR`, and is squash-merged into `next/v0.2`. "Core" PRs change no Chromium file and need no Chromium build.

## Step 3

| PR | What | Kind | About | Needs |
| --- | --- | --- | --- | --- |
| **3.1** | Foundation: `entry_id.h`, `places.h` (`local/paths.toml`, `{path:}`), `templates.h`, `program_rules.h`, the `local/` overlay in the loader, new files accepted by `kKnownFiles` | Core | 1,300 | Step 2 (ids). If Step 2 already ships `local/` or `{path:}`, that part drops out. |
| **3.2** | `ScriptRunner`, `program_files`, head capture in `HookProcess`, the Run my programs switch, the `programs` status | Browser | 1,200 | 3.1 |
| **3.3** | `commands.jsonc`: `open`, `steps`, `run` in `commands_map` | Core | 1,100 | 3.1 |
| **3.4** | Running them: `command_actions`, the command bar rows, keys, notices | Browser | 1,100 | 3.2, 3.3 |
| **3.5** | Providers: `ProviderSpec`, `provider_rows.h`, `provider_cache.h` | Core | 800 | 3.3 |
| **3.6** | Providers in the bar: `command_providers`, rows, ranking | Browser | 1,100 | 3.4, 3.5 |
| **3.7** | `menus.toml`: `menus_map`, titles, hidden, groups in the bar, the Shortcuts label | Core + browser | 1,400 | 3.3 (entry ids) |
| **3.8** | Live Folders from a script: map, JSON items, `live_folders.cc`, failure mark, Refresh Now, left out of sync | Core + browser | 1,400 | 3.2 |
| **3.9** | Live rows: drawing and menu (Keep as Pin, Remove) | Browser | 900 | 3.8 |
| **3.10** | Safe mode | Core + browser | 1,000 | none; may go first |

3.3 contract for 3.4: the file check validates a path argument of a `run` only as it is written (a word stands in for each placeholder that is not a place), so what a placeholder brings can undo it: an empty `{title}` turns `{downloads}/..{title}/x` into a real `..`, and `{title}/notes` into `/notes`. **The runner must validate each filled path argument again, after filling, with the same places check, before starting a program.** `CheckFilledPathArgument(written, filled, context)` in `commands_map.h` is that check; 3.4 calls it for every argument of a `run` and of a `run` step, `argv[0]` included with `ArgumentRole::kProgram`, with the context it fills with; a place that does not resolve then (an unknown `{path:name}`, a folder it was not given) is refused.

3.4 notes, rules the runner adds to (a):

* **`~/` in a `run` argument** is given to the program as the full path that was checked (`argv[0]` too). Home is `HOME` as the browser was started with it, the one the runner resolves programs with and the `programs` status looks at; `~/` and `{home}` in an `open` path use it as well.
* **`sites`** hold for every kind on every path (a row, a key, a step, Return after the tab changed). A chain's are looked at once, when it starts; a `url`, `open` or `run` entry's when it runs, on its own or as a step. The notice is the one `url` and `open` give.
* **An `open` path that would start a program** opens only while Run my programs is on and in a normal window. By name and mode (`OpensAsProgram`): a folder named `.app`, `.pkg`, `.mpkg`, `.workflow` or `.action`; a file with any execute bit; or a `.command`, `.tool`, `.terminal`, `.pkg`, `.mpkg`, `.webloc`, `.fileloc`, `.inetloc`, `.jar`, `.desktop`, `.py`, `.sh`, `.zsh`, `.bash`, `.pl`, `.rb`, `.applescript`, `.scpt`, `.workflow` or `.action` file. On macOS also a Finder alias, and a content type that conforms to `public.executable`, `com.apple.application`, `public.script`, `com.apple.internet-location` or `com.apple.web-internet-location` (`command_path_mac.mm`); what the system cannot describe counts as a program. Links are followed first, the check runs off the UI thread, and the file that was checked is the one that is opened. Otherwise: "not opened, turn on Run my programs: <path>".
* **The ownership rules of 0.5 hold for such a path** as for a `run`: `DeclaringFileRefusal` on `commands.jsonc`, then `OpenedProgramSkipReason` on the resolved file (owner, who can write to it, access list, every folder above it, and the folders of the written path when a link is on it). It needs no execute bit and no first bytes, and may be a folder. The notice is "not opened, <the reason a run gives>: <path>".
* **Apps in the system's app folders.** `/Applications` is writable by the admin group on macOS, and Safari resolves into `/System/Volumes/Preboot/Cryptexes`, which anyone can write by its mode, so the rule above would refuse the main use of an `open` entry. An app bundle (a folder named `.app`) whose resolved path is inside `/Applications`, `/System/Applications` or `/System/Volumes/Preboot/Cryptexes/App/System/Applications` (`AppFolders` in `program_rules`) has no folder looked at from that app folder up. The bundle, and any folder between the app folder and it, are held to the owner and write rules (no sticky-bit exception). Other bundles, programs, scripts and launcher files keep every `run` rule, inside these folders too. `~/Applications` is not one of them: it and every folder above it must be the person's or root's and writable by nobody else, as for any path. The switch and the normal window are needed as before.
* **Links on the written way.** The written path is looked at part by part with `lstat` (`WalkWrittenPath`). Only when some part is a symbolic link are the folders of the written path checked too, under the same app-folder rule (`/Applications/Safari.app` is a link). A difference in case, or a `.` part, is not a link. Up to the first link the path is spelled as the disk spells it, so `/applications/safari.app` is Safari in `/Applications`.
* **Finder aliases.** An alias is resolved with no UI and no mounting (`URLByResolvingAliasFileAtURL`). When it points at a program, the target is held to the rules above as a symbolic link's target is, with the alias's folders as the written ones, and the target is what is opened. An alias that does not resolve is refused. An alias to a document or a plain folder is opened as an alias, with the alias's own checks.
* **Location files** are checked as files, and the system then opens what they name. A `.fileloc` is refused: "it points at another file; name that file in the entry". A `.webloc`, an `.inetloc` and anything else macOS calls a location file has its address read (the `URL` key of its property list): `http`, `https` and `mailto` open; any other scheme, `file:` included, and a file that cannot be read are refused.
* **Notices** have one line, so a refusal says why before it names the path or the program ("not opened, others can write to it (chmod go-w): /opt/tools/Tool.app"; "did not run, it is not executable (chmod +x): scripts/note"). A path over 40 characters, the folder in a reason too, is cut in the middle (`ShortenedPath`, `WithShortFolder`). The log has the whole path. When a symbolic link (the last part or a folder on the way) or a Finder alias leads to the file that was judged, a reason about that file would read as if it were about the link, so it says what is pointed at: "not opened, it points at <target> and others can write to that (chmod go-w): <path>" (`PointedAtReason`; the target is shortened like the path). A reason about a folder names the folder, and the declaring file's names that file, so they are as before.
* **A chain's `open` paths** are all looked at, in one look off the UI thread, before its first step. If one would be refused, the chain does not start, and the notice is that step's ("Standup stopped at step 2: ..."), whatever `notify` and `optional` say. A path that is not there yet is left to its step.
* **Known limits of the `open` check.** The system opens by path, so between the look and the open the file can be swapped by whoever can write its folders; the ownership rules leave that to the person, root and, in a folder like `/tmp` with the sticky bit, the file's owner. Only the bundle folder itself is looked at, not the files inside it. An administrator of the computer can change `/Applications`, and so can swap an app there between the look and the open. An app in `~/Applications` is refused when a folder on its way can be written by others, also one that only the group can write. An alias is followed one step: an alias of an alias is refused, and a link the alias leads to is judged as a written path's link is. An alias to a document or a plain folder is followed again by the system at the open, and what it points at is not held to these rules. The address in a location file is read on macOS only. After a link, the rest of a written path is judged as written, so an app folder reached that way must be spelled as the system spells it. A document's own Open With setting and what is inside a document are not looked at.
* **Private and guest windows** follow 0.7: only a `run` (or provider) template with `{url}`, `{host}` or `{title}` is refused, a chain that holds one before anything of it starts.
* **A window that has gone or is closing** ends its chain with no notice.

3.3 rule for which entries are kept (`DecideList`, one pass for each step, linear): each entry is read on its own; among `url`, `open`, `run` and `provider` entries the first holds its id; a `steps` entry whose id such an entry holds is a duplicate of it, whatever the order, and among `steps` entries the first holds it; the first 200 entries that hold an id are kept; a kept chain, and a kept provider whose Return is `steps`, is good only if every step names a registry command or a kept entry that is neither a chain nor a provider (a step that names a provider is refused with a sentence that names the step). A chain refused for its steps keeps its place and its id (a documented limit). A provider holds its id like a `url` entry (3.5), and `CommandRunsInBrowser` stays false for it until 3.6, so a key cannot bind it.

3.1 limit: on Windows, `GetFileAttributesW` reports a link's own attributes, so a `local/` link whose target is gone can still look like a deleted file and drop the last good layer. Windows is not a v0.2 target.

3.7, 3.8 and 3.10 do not depend on one another and can be built in parallel worktrees. Chromium builds and live tests stay one at a time.

## Step 5

| PR | What | Kind | About | Needs |
| --- | --- | --- | --- | --- |
| **5.1** | `rules_map`: parse, check, evaluate, `LinksAsRules` | Core | 1,400 | 3.1 |
| **5.2** | Rules in the browser, part 1: `space` (link routing), `pin_to` (Cmd+D), Settings > Links list and the convert button | Browser | 1,300 | 5.1 |
| **5.3** | Rules, part 2: `archive_after`, `keep_loaded`, `peek`, tags per tab | Browser | 900 | 5.2 |
| **5.4** | `downloads_map`: match, folder safety, names, cleanup decision | Core | 1,100 | 3.1 |
| **5.5** | Download rules in the browser: the target hunk, `open_with`, private windows | Browser | 1,000 | 5.4 |
| **5.6** | Clean-after: records, the daily pass, the Trash helper, the Library mark | Browser | 800 | 5.5 |
| **5.7** | `layout.toml`: `layout_map`, widget output reader, status | Core + small browser | 700 | 3.1 |
| **5.8** | Modes: `modes_map`, the `modes/` folder in the service, overlay of settings, rules and layout, the Local State value | Core + browser | 1,400 | 5.1, 5.7 |
| **5.9** | Modes: switching (bar rows, `mode.off`, `mode.show`, `mode:` keys, the step), the pill, Settings rows | Browser | 1,000 | 5.8, 3.4, 3.10 (the pill) |
| **5.10** | Key triggers in the core: `ParseKeyTrigger`, clash rules and notes, `KeySequenceTracker`, the reference file | Core | 1,300 | none |
| **5.11** | The Keybindings file tab: `keybindings_lines.h`, `keybindings_text()`, the tab | Core + browser | 1,100 | 5.10 |
| **5.12** | Sequences on macOS | Browser | 900 | 5.10 |
| **5.13** | `mouse:4`, `mouse:5` and the three-finger swipe | Browser | 600 | 5.10 |
| **5.14** | `hold:<modifier>` on macOS | Browser | 700 | 5.12; optional (question 12) |

Order inside Step 5: 5.1 → 5.2 → 5.3, then 5.4 → 5.5 → 5.6, then 5.7 → 5.8 → 5.9; 5.10 to 5.13 are independent of the rest and can start any time. The plan's other Step 5 work (per-entry sync of settings, rules and menus; secrets) needs 5.1 and 3.7 merged, and the editor to remove a whole table.

## What these steps need from others

| From | Need |
| --- | --- |
| Step 1 (in the branch) | Nothing new. Each PR here adds its resolver to `config_check.cc` and its page to the `crescent` skill. `config check` must also read `local/<file>` once 3.1 lands. |
| Step 2 | Ids on existing entries; `config-backups/`. This design adds no entry without an id. |
| Step 4 | `mode set`, `mode list`, and reading a tab's tags, through the control channel. |
| Step 5 sync | `RemoveTable` in the TOML editor; the `local_only` and inert reasons this design records (`NO_SPACE`, `NO_FOLDER`, `NO_PATH`, `NOT_RUN`). |
| Step 5 secrets | `{secret:NAME}` in templates and `secrets = [ … ]` on an entry that runs a program. Built: `{secret:NAME}` only as a page's `ics`; see `docs/manual/secrets.md`. |
| Step 7 | Drawing widgets from `LayoutResolved` and `ReadWidgetOutput`; mods and SuperBoosts off in safe mode; the trust path for programs that arrive from elsewhere. |

# Open questions for the owner

Each has a recommendation. Building can start on 3.1, 3.3, 3.10 and 5.10 before any of them is answered.

1. **Menus in `menus.toml`, not in `commands.jsonc`?** Recommended: yes, for the four reasons in (c).
2. **Should programs need a switch?** Recommended: yes. "Run my programs" is off until the person turns it on once in Settings > Advanced, kept in Local State so an agent editing files cannot turn it on. Hooks stay as they are, because people already rely on them; putting hooks under the same switch would be the consistent next step.
3. **May a provider run without its alias, on everything typed?** Recommended: not in v0.2. Every keystroke would go to a program, and its rows would compete with search. Revisit after people use alias providers.
4. **Should a menu title also rename the macOS menu bar item?** Recommended: no. The command bar and Settings > Shortcuts only; the menu bar stays as documented.
5. **Live rows.** Items of a script folder are drawn as live rows, not as your pins, and are not sent to the Hub. Recommended: yes. Today's feed folders send their items as ordinary pins; recommended: leave feeds as they are in v0.2 and decide with the sync work.
6. **Safe mode's reach.** Recommended: the config folder only (and later mods and SuperBoosts). Extensions stay on. Option is the key on macOS; Linux and Windows use the switch and, later, the CLI.
7. **Which rule wins?** Recommended: the first matching rule that sets an action, by `order` then file position, as `links.toml` already works. The alternative, "the most specific rule wins", is harder to predict.
8. **Cmd+D into another Space: stay or follow?** Recommended: stay where you are, with a notice "Pinned to Work › Reviews". Following would move you away from the page you were reading.
9. **A folder named by `pin_to` is missing: skip or create?** Recommended: skip and say so, as the sync design states. Creating folders from a rule would surprise on a computer where the names differ.
10. **`links.toml`.** Recommended: keep it working, do not migrate automatically, and offer **Copy as Rules** on request. Decide on automatic migration when rules sync.
11. **Does `space` in a rule apply only to links from other apps?** Recommended: yes, as `links.toml` does. Moving tabs between Spaces as you browse would be a different feature.
12. **`hold:`.** Recommended: ship sequences, the two mouse buttons and the three-finger swipe first. Add `hold:` for one modifier on macOS last, firing once, and drop it from v0.2 if it misfires in live tests. Holding a chord, and actions that last while a key is held, are not planned.
13. **Widgets are written `[widget.<id>]` with `slot = "sidebar.top"`, not `[[sidebar.widget]]`.** Recommended: yes; the sync design requires keyed tables and the editor cannot change arrays of tables.
14. **One file per mode (`modes/<id>.toml`), not one `modes.toml`.** Recommended: yes. Modes do not change keys, commands, menus or download rules in v0.2.
15. **Clean-after moves files to the Trash and touches only files that are unchanged since the download.** Recommended: yes. On Linux and Windows it does nothing until a Trash helper exists there.
16. **Tags are used by rules only in v0.2**, with no place in the sidebar. Recommended: yes; the CLI can read them once Step 4 is in.
