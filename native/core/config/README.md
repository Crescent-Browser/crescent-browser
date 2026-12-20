# Config core (portable half)

Issues #279, #281 and #282 move everything a person would want to change without rebuilding Crescent into plain-text files in `~/.config/crescent/`
(`settings.toml`, `keybindings.toml`, theme folders with `colors.toml` and `crescent.toml`). The shipped defaults are read-only, updates keep the
user's changes, a change made in the Settings window is written as one key into the user's file with their comments and layout kept, and a broken file never
breaks the browser. What this means for a person is in the user manual, [The config folder](../../../docs/manual/config-folder.md). This directory is the library those features sit on: **TOML (and JSON with comments) in memory, and the loader's rules that need no file system.** It reads no file, watches nothing, and knows no
Chromium (the browser's `config_service` does the reading, watching and writing). C++20, standard library only, built without exceptions on GCC and Clang (as Chromium is).

| File | What it is |
| --- | --- |
| `toml.h` | The whole public API: `Value`, `Parse`, `Serialize`, `SerializeDocument`, `FormatKey`, `Merge`, `SetValue`, `RemoveValue`, `RenameValue`. |
| `parser.cc` | A TOML 1.0.0 parser written from the specification. Optionally records where every table header and key/value line sits (for the editor). |
| `numeric.cc` | UTF-8 checking, the date-time grammar, and locale-free conversion between decimal text and `double` (correctly rounded in both directions, shortest round-trip text out). No `strtod`, `snprintf` or stream is used, so the process locale can never change what a file means. |
| `value.cc` | The value model, `Equivalent`, `Merge`. |
| `serialize.cc` | `Value` to TOML text. |
| `editor.cc` | The comment-preserving editor. |
| `internal.h` | What the .cc files share. Not API. |
| `loader.h` | The loader's portable half (see "The config folder and the loader" below): `ResolveConfigFolder`, `LoadLayer`, `BuildStatusJson`, `SummarizeStatus`, `PrepareWrite`. |
| `folder.cc`, `layers.cc`, `status.cc`, `write.cc` | The implementation of `loader.h`. |
| `settings_map.h`, `settings_map.cc` | The settings map (see "The settings map" below): which `settings.toml` key is which browser preference, in words, and whether it is a Profile's or the browser's. |
| `links_map.h`, `links_map.cc` | `links.toml`'s entries, the name rules and how a site or `contains` pattern meets a page (see "links.toml" below). |
| `case_fold.h`, `case_fold.cc` | Unicode simple case folding, for names and titles (the table is generated from Unicode 17.0). |
| `rules_map.h`, `rules_map.cc` | `rules.toml`'s rules, their order, which rule decides each action for a page, where `pin_to` points and `links.toml` as rules (see "rules.toml" below). |
| `jsonc.h`, `jsonc.cc` | A JSON parser that also accepts `//` and `/* */` comments and trailing commas, into the same `Value` (see "commands.jsonc" below). |
| `commands_map.h`, `commands_map.cc` | `commands.jsonc`'s overlay rule, entries, limits and URL templates (see "commands.jsonc" below). |
| `provider_rows.h`, `provider_rows.cc` | `ParseProviderRows`: a provider program's output into rows, with every limit of the output table (see "Live results" in the commands.jsonc section below). Nothing is started here. |
| `provider_cache.h`, `provider_cache.cc` | `ProviderCache`: a provider's answers kept for `cache_seconds`, at most 32 queries per provider, time given as an argument. |
| `menus_map.h`, `menus_map.cc` | `menus.toml`'s nodes (overrides, rows, groups), limits, order and the two-file rule (see "menus.toml" below). |
| `live_folders_map.h`, `live_folders_map.cc` | `live-folders.toml`'s entries, what a program prints, the retry and mark rules, the failure sentence and what an answer does to a folder (see "live-folders.toml" below). |
| `durations.h` | `ParseDuration`: "10m" as seconds (`every` of `live-folders.toml`). |
| `reset.h`, `reset.cc` | Copy example and Reset (see "Copy example, Reset and migrations" below): the files that have a shipped example, backup names, the line diff. |
| `migrations.h`, `migrations.cc` | Migrations (same section): reading one, the order and the new-install rule, what one does to a file, the report; SHA-256 for stock versions. |
| `command_registry_table.h`, `command_registry.h`, `command_registry.cc` | The command registry (issue #282): every command's stable string id, group, default keys and priority, and the text of `keybindings.reference.toml`. The table's header comment has the naming rule. The browser reads the same table for the command numbers (`chromium/crescent/command_registry.h`). |
| `command_ids.lock` | Every released command id with what it runs. Append only: the registry's test fails when one is removed, renamed or given something else to run. |
| `hooks.h`, `hooks.cc` | The rules of hooks (see "Hooks" below): events and arguments, which files run and why one does not, the order, debounce, queue, status text. |
| `entry_id.h` | `IsEntryId` and `IsMenuId`. One checker for every entry id. |
| `places.h`, `places.cc` | `local/paths.toml` and `{path:}` (see "Places, templates and programs" below). |
| `templates.h`, `templates.cc` | `ScanTemplate` and `FillTemplate`. `{secret:NAME}` is reserved. `FillCommandUrl` calls `FillTemplate`. |
| `program_rules.h`, `program_rules.cc` | Whether a program may start. Nothing is started here. |
| `program_queue.h`, `program_queue.cc` | Which waiting program starts next, per kind (how many at once, how many wait, what replaces what). Nothing is started here. |
| `program_status.h` | `ProgramEntry`: one line of `config-status.json`'s `programs` list (`resolved` is the declared full path, `real` the same with every link followed, filled when the status is written); `ProgramLastRun` and `LastRunIsOf`, which join a run to the entry that names the same program. |
| `test/config_test.cc`, `test/loader_test.cc`, `test/settings_map_test.cc`, `test/links_map_test.cc`, `test/rules_map_test.cc`, `test/jsonc_test.cc`, `test/commands_map_test.cc`, `test/menus_map_test.cc`, `test/provider_rows_test.cc`, `test/provider_cache_test.cc`, `test/live_folders_map_test.cc`, `test/durations_test.cc`, `test/hooks_test.cc`, `test/migrations_test.cc`, `test/command_registry_test.cc` | The tests (see below). |

## What is supported

All of [TOML 1.0.0](https://toml.io/en/v1.0.0): comments; bare, quoted and dotted keys; basic, literal and both multi-line string kinds with every escape
(`\b \t \n \f \r \" \\ \uXXXX \UXXXXXXXX`, surrogates and values past U+10FFFF refused, line-ending backslash); integers (decimal, `0x`, `0o`, `0b`, underscores,
checked against the int64 range); floats (fractions, exponents, underscores, `inf`, `nan`, signed zero); booleans; offset date-times, local date-times, local
dates and local times (validated, including leap years and leap seconds, and kept as a typed value with its original text); arrays (mixed types, trailing
comma, newlines and comments inside); inline tables (immutable once written); `[tables]`; `[[arrays of tables]]`; and the specification's redefinition rules
(a header cannot redefine a table, a dotted key cannot extend a table made by a header, an inline table or an array cannot be extended, a table made by dotted
keys cannot get its own header but may get sub-tables, and so on). Input must be valid UTF-8, with LF or CRLF line ends; a bare CR, a NUL or another control
character where the specification forbids one is an error. One leading byte order mark is accepted.

Errors carry a 1-based line and column (columns count characters) and a short message. The parser returns errors; it never throws and never crashes on
hostile input. **Limits:** 1 MiB of input and 64 levels of nesting (arrays, inline tables, tables and the parts of a dotted key all count), both settable in
`ParseOptions`. A float that does not fit a `double` is an error; one that underflows is zero or a subnormal. In multi-line strings CRLF is read as LF (the
specification lets a parser normalize).

Not supported, because it is not in 1.0.0: the TOML 1.1 additions (`\xHH`, `\e`, newlines and trailing commas in inline tables, optional seconds).

## The value model

`Value` is one of string, int64, double, bool, date-time (kind plus its original text), array or table. A table keeps its keys in insertion order. It copies
deeply and has no pointers into other values. `Get(path)` looks a value up by a `std::vector<std::string>` (a key may contain dots, so a path is not a dotted
string); `GetString`, `GetInteger`, `GetDouble` and `GetBool` return `std::optional`. `Equivalent` compares two values ignoring table key order.

## Overlay merge

`Merge(defaults, user)` is a pure function: tables merge key by key, recursively; any other user value, an array included, replaces the default; keys only in
`user` are added after the defaults' keys. Kill switches such as an empty binding that means "unbind" are the business of the file-specific code that
reads the merged result, not of this function.

## The editor

`SetValue(text, path, value)` and `RemoveValue(text, path)` take the file's text and return new text; the caller writes it. The text must parse; if it does not
the result is `kParseError` with the position. Everything the editor does is one of:

- **Set an existing key:** only the bytes of its value change. The key's spelling (bare, quoted, dotted, odd spacing) and the trailing comment stay. A value
  that is already equal (`0x10` and 16) is left as written and the result is `changed = false`. A multi-line value becomes a one-line value.
- **Set a new key:** one line `key = value` is added after the last key/value line of its `[section]` (below any comment or blank lines after it, which belong to
  what follows), with the indentation of that last line. A key whose section is missing creates `[section]` at the end of the file, after a blank line. A new
  top-level key goes after the last top-level key, or above the first section (and the comment block written directly over its header) when there is none. A
  table that exists only as dotted keys (`a.x = 1`) gets another dotted line next to them. Keys are written bare when legal and as quoted strings with
  escapes otherwise. A table value is written as an inline table.
- **Remove:** exactly that key's line(s) are deleted (a multi-line value is one key), nothing else, comments and the section header included.
  A key that is not there is not an error (`changed = false`).
- **Inside an inline table** (`bind = { command = "x", priority = "both" }`): the whole inline table value is rewritten in the library's one-line form.
- **Line endings and the byte order mark:** a file's line-ending style (the first line end decides: LF or CRLF) and a leading BOM are kept; new lines use
  the file's style.
- **Refused (`kUnsupported`, with a message), never guessed:** any key inside `[[arrays of tables]]` or any other array; setting a name that is a table
  (a `[section]`, an implied table, an array of tables) to a value; removing a whole table; a path that runs into a value that is not a table.
  `kInvalidArgument`: an empty path, text that is not UTF-8, a value nested deeper than 64 levels.
- **Rename** (`RenameValue(text, from, to)`, for migrations): within one section only the key's own bytes change, so the line stays where it is with its
  comment; a move to another table removes the line and adds one there, with the value and the trailing comment. Moved into an inline table, the comment follows
  that table on its line (before any comment already there). Comment lines above the key stay where they were. A `to` that is already used, or under something
  that is not a table, is refused.
- **Self-check:** after every edit the output is parsed again and compared with the original document plus exactly the requested change (when removing, empty
  tables are ignored because dotted keys vanish with their last key). If it does not match, the result is `kSelfCheckFailed` and no text is returned.

Limits of the editor: it never reorders, re-indents or reflows existing lines; it does not preserve the formatting *inside* an inline table or array that it
has to rewrite; a changed value is written as a basic (double-quoted) string whatever quote style the old one had; comment lines are never edited (a commented
out `# key = value` is just a comment).

## Why we wrote our own

Chromium ships no TOML parser, and no library we could vendor keeps comments and layout when it writes a file back (they parse to a value tree and serialize
the tree), which is the one thing the Settings window needs: change one key, keep the person's file as they wrote it. Writing a parser also let us hold it to
the limits that matter for files that may come from a git clone (a size cap, a nesting cap, no recursion on hostile input, no exceptions, no locale), and
to the exact subset of behaviour the editor needs (byte spans for every value).

## The config folder and the loader

`loader.h` is everything about config files that needs no file system, so it is tested on every OS by plain ctest. The browser half (`chromium/crescent/config_service.*`)
reads and writes the files and calls it.

**Where the folder is** (`ResolveConfigFolder`, from plain inputs; the caller reads the environment and the command line):

| Order | Source | Folder |
| --- | --- | --- |
| 1 | `--crescent-config-dir=<path>` | the path |
| 2 | `CRESCENT_CONFIG_DIR` | the path |
| 3 | macOS and Linux: `$XDG_CONFIG_HOME`, when set and absolute | `$XDG_CONFIG_HOME/crescent` |
| 4 | macOS and Linux | `$HOME/.config/crescent` |
| 3 | Windows | `%APPDATA%\Crescent\config` |

An empty `$XDG_CONFIG_HOME`, `$HOME` or `%APPDATA%` is "not set", and a relative `$XDG_CONFIG_HOME` is ignored, as the XDG specification says. **A switch or environment value that is
present but empty, not absolute, the root of the file system (`/`, `C:\`) or exactly `$HOME` is refused, not skipped:** the result is "no folder" with the reason, never the next row.
(The folder is watched recursively, so the root or the whole home folder would be a harmful watch.) A test copy that asked for its own folder must not fall back to the person's real one; the browser then runs
on the shipped defaults alone and says why in Settings and in `config-status.json`. The folder is outside the Chromium user data directory, so wiping a Profile or using
`--user-data-dir` never touches it. A path is used as given (trailing separators trimmed).

**Two owners, never mixed.** The shipped defaults (macOS: `Crescent Browser.app/Contents/Resources/defaults/`) are read-only and replaced with every update. The user's files in the
config folder are written only by `WriteValue`/`RemoveValue` (a change the person made), `CopyExample`/`ResetFile` (a button the person pressed) and the migrations of a new version
(below). Nothing else creates, changes or deletes anything there, not the loader, not the watcher, not the installation of an update. (The "Open config folder" button may create the empty folder.) The status file `config-status.json` lives in the user data directory.

**Known files:** `settings.toml`, `keybindings.toml`, `links.toml`, `commands.jsonc`, `menus.toml`, `live-folders.toml`, `rules.toml`, `local/paths.toml` (`kKnownFiles`). `settings.toml` is read for the settings in the map below, `links.toml` for the link rules in "links.toml" below, `commands.jsonc` for the command-bar entries in "commands.jsonc" below and `menus.toml` for the menus in "menus.toml" below and `live-folders.toml` for the Live Folders in "live-folders.toml" below, and `rules.toml` is checked as in "rules.toml" below (the browser does not act on it yet); nothing reads `keybindings.toml` yet. A file that is not in the list is never read or written. The format comes from the name (`FormatOfFile`): a name ending in `.jsonc` is JSON with comments (`ParseJsonc`), any other is TOML. `ParseFile` and `MergeFile` (the shipped default overlaid by the user's file: `Merge` for TOML, `OverlayCommandsChecked` for `commands.jsonc`) are what `LoadLayer` uses, so the fail-soft rule, the status line, `config-status.json` and the warnings are the same for both. Only TOML files can be written (`IsWritableFormat`): `PrepareWrite` and the service's `WriteValue`/`RemoveValue` refuse a `.jsonc` file ("Crescent reads this file but never changes it"), because Crescent has no editor for JSONC.

**One file, two layers** (`LoadLayer`): the effective value is `Merge(shipped default, user file)`. The user file is read as at most 1 MiB (`kMaxUserFileBytes`); a symbolic link is
read like a file (dotfile managers use them) and marked `symlink` so that writes are refused. The fail-soft rule: when the user file does not parse, is unreadable or is too large,
**the last good user layer stays** (none on the first load) and the failure is the file's state; the defaults keep working. A deleted file drops its layer.

| State | Meaning | Layer after it |
| --- | --- | --- |
| `ok` | read and parsed | the new parse |
| `missing` | no user file | none |
| `error` | does not parse (line, column, message) | the last good one |
| `symlink` | read and parsed, and it is a link | the new parse |
| `unreadable` | exists, cannot be read: no permission, an unreadable folder, a link to nowhere, a config folder that is a dangling link, or not a regular file (a pipe, a socket, a device, a folder) | the last good one |
| `too_large` | over 1 MiB, not read | the last good one |

`missing` is only for a file that is plainly absent (from a folder that is there, or a folder that is not made yet); everything that cannot be told from "the volume is not mounted"
is `unreadable` and keeps the last good values. The shipped default is read the same way: one that exists and cannot be read (not a regular file, too large) is recorded as
`defaults_error` ("cannot be read", as a default that does not parse is), the file then has no defaults, and `SummarizeStatus` says "Crescent's own defaults could not be read
(settings.toml)" instead of "All config files loaded" (a person's own problem is shown first).

A file's status also carries `read_only` (the user file exists and the browser has no permission to change it; set by the browser's half) and `warnings` (what the file-specific code found wrong with a file that parsed; for `settings.toml` the settings map's lines below). Both are part of the status, so a change in either is news to observers.

`FileStatus` compares equal when nothing worth telling changed, so an error that stays the same through many reloads is recorded once (the browser logs only when a status changes).

**`config-status.json`** (`BuildStatusJson`, `version` 1): `folder` (or null), `folderExists`, `folderError` (only when no folder could be chosen) and `files`, one entry per known
file with `name`, `state`, `symlink`, `readOnly`, for an `error` its `error: {line, column, message}`, and `warnings`, a list of plain sentences (empty when there are none). Strings are escaped, and bytes that are not valid UTF-8 become U+FFFD. A person or an agent
editing files can read it to see the result without the CLI. `SummarizeStatus` is the one line Settings shows: "No config files yet", "All config files loaded", the first problem
("settings.toml, line 3: expected a value"), or, after every problem, the first warning of a file that loaded ("settings.toml: appearance.tab_size can't be \"huge\"; use compact, default or large", with "(and 2 more)" when there are others).
While safe mode is on, the document also has `safeMode`: `on` true, `reason` (`switch`, `option` or `early_exits`) and `skipped` (names, then counts such as `3 themes`). `folder` is null and `folderError` is "Safe mode: your config folder is not being read". It is left out when safe mode is off.

**A write** (`PrepareWrite`, text in, text out; the browser does the file system around it): refuses a file over 1 MiB and a file that does not parse (with its line), starts a new file with
a short comment header, applies `SetValue` or `RemoveValue`, and says `unchanged` when nothing would change. The browser refuses a symbolic link, a read-only file and a file that is not a regular file before this. It then writes the new text and one rolling copy of the old as `<file>.bak` to
temporary files (the slow, flushed part), and looks at the user file again right before the backup and again right before the replacement, comparing link-ness, size, modification time,
change time and inode with what it looked like when it was read. If anything differs (an editor saved, or a link took the file's place) the write stops with `kFileChanged` ("the file
changed while saving, so nothing was written; try again") and the file and the backup are as they were; otherwise each is put in place with one atomic rename, and the file is read back
and checked.

## The settings map (`settings_map.h`)

Every setting in `settings.toml` is a Chromium preference, and the file speaks in words, not in the numbers the browser stores. `AllSettings()` is the one table: the section and key a person
writes, the preference it is, its kind, its allowed values and its scope (`kProfile`: one value per Profile; `kLocalState`: one value for the whole browser on this computer). `SettingsOfScope` lists one scope. `FileToPref` and `PrefToFile` convert one value each way (pure, tested on every OS); `ResolveSettings(merged)` reads the merged
file (the shipped default overlaid by the user's file) and returns every key that has a good value and a list of warnings.

| Key in `settings.toml` | Allowed | Preference | Scope | Stored as |
| --- | --- | --- | --- | --- |
| `[appearance] mode` | `"spectrum"`, `"mono"` | `crescent.appearance.mode` | Profile | the same word |
| `[appearance] page_frame` | `"rounded"`, `"square"`, `"edge"` | `crescent.appearance.page_frame` | Profile | 0, 1, 2 |
| `[appearance] favorite_columns` | `3`, `4`, `5`, `6` | `crescent.appearance.favorite_columns` | Profile | the number |
| `[appearance] dim_unloaded` | `true`, `false` | `crescent.appearance.dim_unloaded` | Profile | bool |
| `[appearance] tab_size` | `"compact"`, `"default"`, `"large"` | `crescent.appearance.tab_scale` | Profile | 0, 1, 2 |
| `[appearance] tab_spacing` | `"tight"`, `"default"`, `"roomy"` | `crescent.appearance.tab_spacing` | Profile | 0, 1, 2 |
| `[sidebar] side` | `"left"`, `"right"` | `crescent.appearance.sidebar_side` | Profile | 0, 1 |
| `[sidebar] edge_reveal` | `true`, `false` | `crescent.sidebar_edge_reveal` | Profile | bool |
| `[peek] shift_click` | `true`, `false` | `crescent.peek.shift_click` | Profile | bool |
| `[peek] leaving_pins` | `true`, `false` | `crescent.peek.leaving_pins` | Profile | bool |
| `[peek] size` | `"compact"`, `"standard"`, `"large"` | `crescent.peek.size` | Profile | 0, 1, 2 |
| `[peek] dim` | `"off"`, `"light"`, `"standard"`, `"strong"` | `crescent.peek.dim` | Profile | 0, 1, 2, 3 |
| `[little_crescent] open_links` | `true`, `false` | `crescent.quick_window` | Profile | bool |
| `[little_crescent] idle_minutes` | `0` (never), `10`, `60`, `720` | `crescent.quick_window_idle_minutes` | Profile | the number |
| `[little_crescent] hotkey` | `"off"`, `"control_option_space"`, `"control_option_command_space"` (macOS only) | `crescent.quick_window_hotkey` | Profile | 0, 1, 2 |
| `[little_crescent] remember_site_space` | `true`, `false` | `crescent.quick_window_remember_site` | Profile | bool |
| `[search] suggestions` | `true`, `false` | `search.suggest_enabled` (Chromium's own) | Profile | bool |
| `[search] hide_ai_overviews` | `true`, `false` | `crescent.search.hide_ai_overviews` | Profile | bool |
| `[search] hide_ai_other_engines` | `true`, `false` | `crescent.search.hide_ai_other_engines` | Profile | bool |
| `[search] safe_search` | `true`, `false` | `crescent.search.safe_search` | Profile | bool |
| `[search] private_engine` | a keyword of at most 64 bytes without spaces or control characters, in quotes; `""` is the default engine | `crescent.search.private_engine` | Profile | the same text |
| `[content_blocking] ads_and_trackers` | `true`, `false` | `crescent.content_blocking.ads_and_trackers` | Local State | bool |
| `[content_blocking] cookie_banners` | `true`, `false` | `crescent.content_blocking.cookie_banners` | Local State | bool |

Not covered, on purpose: anything that is data (Spaces, pins, folders, the lists of sites a setting remembers, the sites with blocking off, link routes), the search engine list and the default engine (they live in the Profile's search database, not in a preference), and the new tab page (it is never a setting, owner decision 2026-12-06).

The words are what Settings shows, lowercase and without spaces (Rounded card, Square card and Edge to edge are `rounded`, `square` and `edge`). Words are matched exactly: `"Mono"` is not `"mono"`.

**Wrong values.** An unknown section or key, a value of the wrong type (`dim_unloaded = "yes"`), a word that is not in the list, or a number that is not one of the choices is ignored **for that key only**
(every other key still applies) and becomes a warning, written for a person: `appearance.tab_size can't be "huge"; use compact, default or large`, `appearance.colour isn't a Crescent setting`.
A long string is cut at 40 characters, control characters are shown as `?`, and a file cannot make a long list (at most 20 warnings listed; the rest are only counted, `FileStatus::more_warnings`, and the status line says "(and N more)" with the real count). The warnings are `FileStatus::warnings`, so they
are in `config-status.json` (`warnings` per file, real warnings only, and `moreWarnings` when some were left out) and in the Settings › Advanced status line.

**The rule for a Profile.** The Profile-scope preferences above are stored per Profile, but the config folder belongs to the person. So a key that is set in the merged `settings.toml` applies to **every** Profile and
wins over that Profile's own value; take the key out and each Profile's own value is back (nothing was ever written to a Profile for this). A key the file does not set stays the Profile's own, written by
Settings exactly as before, and no file is created for it. In the browser this is a layer above the Profile's preferences (`chromium/crescent/file_settings.h`); in Settings, a row whose key is set says
"Set in settings.toml for every Profile", its control writes only that one key (`ConfigService::WriteValue`, words not numbers), and when the file cannot be written (a link, read-only, a mistake in it, over 1 MiB, no
folder) the control is disabled and the note says why. Per-Profile values are never copied into the file on upgrade, because two Profiles may differ.

**Browser-wide settings (Local State).** The two content-blocking switches are one setting for the whole browser on this computer. They are still read from Local State's pref service (the shield and the blocker read the pref), but the file is where they live: a layer in the command-line slot of Local State's pref service
(`FileSettings::WrapLocalStateCommandLineStore`, the store `ChromeFeatureListCreator` swaps in once the switches are final: one small hunk in patch 0008) feeds the value of a key the file sets. A browser-wide key has no value of its own to fall back on, so, unlike a Profile's setting, **every change** made in Settings or Welcome is written to the file through `ConfigService::WriteValue`, whether or not the file sets the key yet (the file and its folder are created on the first change; people who never change one never get a file). Take the line out and the result is Crescent's default: Local State no longer holds a hidden value. The row's note is "Set in settings.toml for the whole browser"; when the file cannot be written (a link, read-only, a mistake in it, over 1 MiB, no folder) the control is disabled and the note says why. A setting that policy, a custodian or an extension controls stays locked, for Profile and browser-wide settings alike: the file's line does not make its control writable. Startup logs an error when a browser-wide key is set in the file and Local State has no layer to carry it (a lost patch hunk).

**The one-time upgrade** (`FileSettings::StartLocalStateUpgrade`, issue #279 "Upgrading existing users"). Each browser-wide setting that Local State holds with a value different from its default (and that the file does not already set) is **moved** into the user's `settings.toml`: written one key at a time through `ConfigService::WriteValue` (the same write as Settings: comments and layout kept, a backup `settings.toml.bak`, atomic, the file created when missing), then, once the file's reload holds it (the value in force never flickers), cleared from Local State. It is started by the service's first look at `settings.toml` (`OnConfigFileChanged` → `MaybeRunUpgrade`) and runs only for the person's real browser: when the config folder was named on purpose (`--crescent-config-dir`, `CRESCENT_CONFIG_DIR`) or there is no `--user-data-dir` switch. A run with its own data directory and the default folder never touches that folder. Order and rules:
(1) Nothing is done when a marker `settings-toml-upgrade.done` exists, in the user data directory or in the config folder. (2) Nothing is written, and the marker is set, when the file is a link or read-only, or when the config folder itself is a link (a dotfile manager's, such as a folded GNU Stow folder). (3) Nothing is written, and **no** marker is set, when the file has a mistake in it, can't be read or is too large: the next launch tries again. (4) Before the first write the moved keys and the values Local State held are saved in `settings-toml-upgrade-moved.json` (user data directory), and an existing `settings.toml` is copied to `settings.toml.before-upgrade` (config folder; an older copy is kept). If that fails nothing is written and the next launch tries again. (5) The keys are written. (6) The marker is made **last**: in the user data directory, and also in the config folder when that folder exists and is not a link, so a second data directory that shares the folder adds no key. A write that fails half way, or a quit in the middle, leaves no marker; the retry skips keys the file already sets, and clears a key whose line the file holds with the same value. The outcome is logged once. A new install (no changed value) writes nothing, makes no file, and gets the marker. Per-Profile values are never written (two Profiles may differ).

The shipped `defaults/settings.toml` documents every key as a commented-out line with today's default and its allowed values, and sets nothing.

## links.toml (`links_map.h`)

Link-routing rules a person writes in a file (issue #279, PR 5a): an ordered list of `[[route]]` tables.

```toml
[[route]]
site = "github.com"        # or: contains = "jira"   (exactly one of the two)
space = "Work"             # a Space's name, as the sidebar shows it
profile = "Personal"       # optional: only this Profile (its name as Profiles shows it)
```

`ResolveLinks(merged, normalizer)` checks every entry on its own. An entry with both `site` and `contains`, with neither, with an empty `site` or `contains`, a `contains` of more than 200 bytes, a `site` the normalizer does not accept (a pasted address is kept as its host, as in Settings; its length is bounded by the 1 MiB file, then by the host's 200 bytes), a key that is not one of the four, a value that is not text, an empty `space` or `profile`, or a `space` or `profile` of more than 768 bytes (`kMaxFileNameBytes`: the sidebar's 256 UTF-16 units)
is ignored and gives one warning (`route 3: needs site or contains`; the status line and Settings put `links.toml: ` in front, as the file name goes in front of every file's warnings). Every other entry still applies. Routes that read cleanly are capped at `kMaxFileRoutes` (50,
the same as a Profile's own list, `kMaxLinkRoutes`), with one warning for the rest; warnings are capped at 20 and the rest counted. The patterns are normalized by a function the caller gives (the browser gives GURL's, the same as Settings' "Site is" and "Link contains"; without one the
core only trims and lowercases). **Names:** `FoldName` trims (ASCII white space and no-break spaces) and folds capitals to small letters in every script, by Unicode's simple case folding (`case_fold.h`: one code point to one, so `ß` is not `SS`, and `İ` stays). No Unicode normalization form is applied: a letter with a combining accent is not the precomposed letter. `SameName`
needs two equal, non-empty folded names. `ApplyToProfile(routes, profile name, Spaces, all Profile names)` gives the rules that apply to one Profile in file order (no `profile`, or the Profile's name), each with the id of the Profile's first Space of that name (two Spaces of one name give the warning `route 2: this Profile has 2 Spaces named "Work"; the first is used`); a rule whose
Space the Profile lacks, or whose `profile` names no Profile, is skipped with a warning, and a rule for another Profile is skipped without a word. `UnmatchedProfileWarnings` is the Profile-independent part (a `profile` that names no Profile at all): only that goes to
`config-status.json`; the Space warnings depend on the Profile and are shown in Settings only. The service resolves the file once, on its file sequence, and hands the result over with the file's value; it also checks the rules against the Profile names (`SetProfileNames`) there, so the status file is written with the right warnings. A file that does not parse keeps its last good rules, and Settings › Links says which line and that the last rules are still used.

The browser half (`chromium/crescent/link_file_routes.*`) puts the file's rules in front of each Profile's own (`kLinkRoutesPref`, Settings › Links); the Spaces are looked up by name when a link is routed, so a Space renamed, added or removed is followed at once, and an edit of the file
is followed by the watcher. Settings never writes `links.toml` and never copies a Profile's rules into it. The shipped `defaults/links.toml` is a commented example that sets nothing.

**Matching** (`SiteMatches`, `ContainsMatches`): the rule `LinkRouteMatches` follows (`chromium/crescent/link_routing.h`), on the host and the searched text a caller takes from an `http` or `https` address. The host is `GURL::host()` as it is, not `RouteHost`: `SiteMatches` drops the one trailing dot, so "example.com.." stays unmatched, as in the browser. The host is the site or a subdomain of it, and an IP address (a name that ends in a number, or one in `[ ]`) matches only itself; `contains` is found anywhere in host + path + query, ASCII capitals aside. `rules.toml` uses them; the browser still has its own `LinkRouteMatches`.

## rules.toml (`rules_map.h`)

Rules about pages (v0.2 step 5, PR 5.1), one `[rule.<id>]` table each: conditions `site`, `contains`, `title`, `tagged`, `profile`; actions `space`, `pin_to`, `peek`, `archive_after`, `keep_loaded`, `tag`; and `order`. The person's page is [docs/manual/rules.md](../../../docs/manual/rules.md). The core reads, checks and evaluates; the browser does not act on a rule yet.

* `ResolveRules(merged, normalizer)` checks each rule on its own and returns them in evaluation order (`order`, then place in the file). A rule that is wrong is ignored with one warning. At most `kMaxRules` (200) rules that read cleanly are kept, counted in the file's order, and `kMaxRulesWarnings` (20) warnings.
* Two warnings keep the rule. A later rule with the same conditions (the same sites in any order, `contains`, `title`, `tagged`, Profile) as an earlier one that sets an action differently is told `rule b never sets pin_to: rule a matches the same pages first`, once for each such action; nothing is said when a rule between the two can give the tag the later one asks for to a page that did not have it (not one that needs the tag itself, is for other sites or another Profile, or only reaches pages an earlier rule had already given it). For `space`, the warning is true in a Profile that has both Spaces. A rule with `title` or `tagged` whose only action is `space` is told `the title is not known when a link arrives`.
* `CombineRuleFiles(shared, local)` is the two files together: `local/rules.toml` is laid over by id (`OverlayEntries`, "rule"), a rule's own problems are said by the file that writes it (also one that only the two together reach), each once, and a conflict or the limit is judged on the effective list and said by the file that holds the rule it is about.
* `EvaluateRules(rules, subject)` walks the rules once. A match adds and removes its tags at once (at most `kMaxTabTags`, 16); for every other action the first matching rule wins, and the answer names it. A `space` is taken only when `subject.spaces` has that name (`SameName`, with "." a name like any other), so a rule for a Space the Profile lacks is passed over, as `links.toml` passes over such a route.
* `ParsePinTarget(value)` reads both forms of `pin_to`. `FindPinPlace(target, current Space, Spaces)` looks the names up with `SameName`, takes the first of two with a note, makes nothing, and says `No Space named Work in this Profile` or `Work has no folder Reviews`.
* `LinksAsRules(links, rules.toml, local/rules.toml, normalizer)` is Settings' conversion of `links.toml`: the new text of `rules.toml`, with one `[rule.link-<n>]` for each route after what is there, all with an `order` above every rule that has a `space`. It converts everything or says why not: a route `links.toml` reports, an id that is taken, more than 200 rules (of the file alone or with `local/`), or anything else that would change what is in use.

## commands.jsonc (`jsonc.h`, `commands_map.h`)

Command-bar entries a person writes in a file (issue #279, PR 5b). The file is JSON with `//` and `/* */` comments and a comma after the last item, one `{ }` object with one list:

```jsonc
{
  "commands": [
    // Opens a page.
    { "id": "user.jira", "title": "Jira Board", "url": "https://jira.example.com/board", "aliases": ["board"] },
    // A template: what you type after the alias fills {query}.
    { "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] },
    // Uses the current page; offered only on these sites.
    { "id": "user.archive", "title": "Open in the Web Archive", "url": "https://web.archive.org/web/{url}", "sites": ["example.com"] }
  ]
}
```

**The parser** (`ParseJsonc`, `jsonc.cc`) is ours, not `native/core/sync/json`: that one has no comments, no trailing commas and no line and column in its errors, it keeps numbers as text and has its own value type, and the whole point here is to produce `config::Value`, so that merge, warnings, the status line and `config-status.json` serve both formats unchanged. It accepts RFC 8259 JSON, comments wherever white space may be, one trailing comma in a list or object, a UTF-8 byte order mark at the start, and an empty or comments-only file (an empty object). It refuses with the line and column (1-based, in characters; a line ends at LF, CRLF or a lone CR; a BOM is not counted): input over `max_bytes` (1 MiB), text that is not valid UTF-8, a comment or a string that is never closed (the error points at its start; an object or list that is never closed points at its opening bracket), a raw control character or line break in a string, an unknown escape, a bad `\u`, a lone or misplaced surrogate (a pair is one character), a number with a leading zero, a point or exponent with no digits or a float too large for a double, a key written twice in one object, nesting deeper than `max_depth` (64; recursion is bounded at 256 whatever a caller asks), text after the closing brace, a top level that is not an object, and more than `max_values` (100,000) values, which keeps a small file of millions of tiny items from taking the browser's memory (TOML has the same cap, counting its sections). Numbers go through the same locale-free conversion as TOML's: a number with no fraction or exponent that fits 64 bits is an integer, any other is a float. `null` has no type: an object member whose value is `null` is left out as if it were not written (so `"title": null` is "needs a title"), and a `null` list item stays in the list as `Value::MakeNull()` so that the code reading the list refuses that one item (`entry 3: is null`) and not the whole file. `//` and `/*` inside a string are text.

**Entries** (`ResolveCommands(merged, site_normalizer, origins, context)`): `id` (required, `[a-z0-9_]+(\.[a-z0-9_]+)+`, at most 64 bytes, unique among the entries that read cleanly; the first part is checked per file by the overlay, below), `title` (required, trimmed of ASCII and Unicode spaces (no-break space, U+2000 to U+200A, U+3000 and the like), 1 to 200 bytes, no control character: C0, C1, line and paragraph separators and bidirectional controls are refused), exactly one of `url`, `open`, `steps`, `run` and `provider` (a `provider` may add one of `open`, `steps` or `run` next to it, on the same entry, as its Return action), and the optional `aliases` (a list of at most 3 one-word texts, each up to 40 bytes, folded like link-routing names, no repeats, none starting with `@`, which the command bar keeps for its scopes) and `sites` (a non-empty list of at most 10 sites, normalized by the function the caller gives: the browser gives link routing's "Site is" rule, without one the core trims and lowercases). Placeholders in the URL are `{query}`, `{url}` and `{host}`; anything else in braces, a stray brace, or a placeholder in the part between `//` and the first `/`, `?` or `#` (so an entry always opens the site it names) refuses the entry, and so does `{query}` with no alias (it could never be typed). An entry that is wrong in any way, an unknown key or a value of the wrong type included, is ignored and gives one warning (`entry 3: needs a title`; `shipped entry 2: ...` for the file Crescent ships, numbered by the place in the file the entry was written in, not in the merged list); every other entry still applies. Which entries are kept is one single-pass rule (`DecideList`, linear in the size of the file): (1) each entry is read on its own, and one with a shape or field error is refused, holding no id and no place; (2) among `url`, `open`, `run` and `provider` entries, the first one in the file holds its id, and a later one is a duplicate that names the holder; (3) a `steps` entry whose id such an entry holds is a duplicate of it, whatever their order, and among `steps` entries the first holds its id; (4) the first `kMaxCommandEntries` (200) entries that hold an id, in file order and chains included, are kept, and one warning says how many of the rest are ignored; (5) a kept chain, and a kept provider whose Return action is `steps`, is good only if every step names a registry command or a kept entry that is neither a chain nor a provider, otherwise it is refused with a sentence naming the step. A step that names a `steps` entry or a provider is refused (`, which is a provider; a step cannot run a provider`), so chains never depend on chains, a step never needs a typed query, and the order the entries are written in cannot change the answer. A chain refused for its steps keeps its place and its id (a documented limit). One exception is older than this rule: in `local/commands.jsonc`, the first entry that names a shipped `crescent.*` id reserves that id before its shape is read (`CheckLocalCommands`), so a broken first override makes a later good one a repeat, and a chain written first keeps the id from a later page. It is dormant while Crescent ships no commands, and is to be aligned with `DecideList` when it ships some. At most 20 warnings per file, the rest counted (`more_warnings`). `CommandsResolved::diagnostics` has every problem uncapped, each with a kind (`CommandDiagnosticKind`: file, entry, duplicate, step target, note, limit), the place of the entry it is about and, for an unknown key, the key as written (`key`, optional: a key written as `""` is a key, a problem that names none is not), so no caller reads a sentence to know what it is about or whether two problems are the same. A chain's step target is looked up among the entries that hold an id (rule above): an entry that was refused on its own holds none. `CheckFilledPathArgument(written, filled, context, role)` is the check the runner makes on each path argument after it is filled (`FillRunArguments` does it for every argument): the file check proves only the written shape. A run argument that is a path (a place, `~/` or a full path) is checked as a path with its other placeholders left as the argument's own (`{downloads}/notes-{date}` is fine), and it must resolve now: an unknown `{path:name}` or a folder the context does not give is refused; `argv[0]` is passed with `ArgumentRole::kProgram`, where `scripts/<name>` (as written or resolved) is a path and a bare name is refused; a name inside braces that a person wrote is shown in a warning as every warning shows one (control characters as spaces, cut at 40 bytes). `url` is unchanged (trimmed, at most 2048 bytes, no space or control character, starts with `http://` or `https://`, a literal site with no login). `open` is that page, or `{ "url", "in", "space" }`, or `{ "path" }` (`in` is `tab`, `background`, `split` or `window`; `path` is a place, a folder word, `~/` or a full path, never `..`). `steps` is 1 to 20 steps: a registry id, an action id or another entry that is not `steps`, or `{ "command", "optional" }`, `{ "open" }`, `{ "run", "wait" }`, or `{ "wait_ms" }` (50 to 5000); a `{ "mode" }` step is refused ("mode steps come in a later version"; modes are a later step of the plan). `run` is an argument list of at most 32 (`scripts/<name>`, `{path:name}`, `~/` or a full path; a bare name is refused), with `timeout` (a `run` entry only; 1 to 300 seconds, from `LimitsFor`) and `notify` (a `run` or `steps` entry; `failure`, `always`, `never`). An absolute path argument is checked like a path of an `open` entry (a `..` or a control character refuses the entry; `places.h`). `{query}` still needs an alias. An unknown `{path:name}` stays in the list, inert, with "choose a folder for `name` on this computer" (`kInertNoPath`); `crescent config check` also warns, because it passes `CommandContext`. `open`, `steps`, `run` and `provider` leave `url` empty, and `CommandRunsFromKey(entry)` (true for `url`, `open`, `steps` and `run`; false for `provider`, which runs only after its alias in the command bar) is the question asked before a key is bound to an entry or a menu row runs it; `KeyIdsOf(entries)` splits the ids for `ResolveKeybindings` (`entry_ids` bound, `inert_entry_ids` read with a warning: the providers' ids). `CombineCommandFiles` is the one rule that gives the shared file and `local/commands.jsonc` each their own warnings from the one effective list (a problem of an entry goes to the file that holds the entry after the overlay; each file's cap is applied last; what is wrong with a local entry on its own is said by the local file even when the effective list's cap leaves the entry out; two problems are the same problem by their place, kind and key, never by their sentence). `FillCommandUrl(template, query, page_url, host)` replaces the three placeholders with texts the caller has escaped; the browser checks the result is a valid http(s) address when a `url` entry runs.

**Running an entry** (`commands_map.h`; PR 3.4). The core does the filling and the judging, and holds no window: the runner in `chromium/crescent/command_actions.*` asks it.
* `CommandContext` is the places of this computer (`home`, `downloads`, `documents`, `desktop`, `config_folder`, `paths`): the same one the runner starts the program with. `RunTexts` holds the texts one run has, each optional: `query`, `url`, `host`, `title`, `space`, `date`, `time` (a text the window does not have is not set, and a placeholder that needs it refuses the run; an empty `{title}` is a real value).
* `FillRunArguments(written, texts, context)` fills every argument of a `run` entry or step. A placeholder whose text is not set is a problem, said without an "argument N:" prefix: "it needs text after its alias", "it needs the tab to show a web page", "it has no tab to take a title from", "it has no Space to take a name from". Then each filled argument goes through `CheckFilledPathArgument` ("argument 2: a path cannot contain .."), `argv[0]` with `ArgumentRole::kProgram`, and a place that does not resolve says "choose a folder for `finance` on this computer". It returns `FilledRun`: the argument list to start, or the problem.
* `FillOpenPath(written, context)` does the same for an `open` path: `FilledPath` with the full path to open, or the problem.
* `CommandUsesPageText(entry, entries)` is true when a `run` or an `open` entry, or a chain with such a step, or a step that names such an entry, uses `{url}`, `{host}` or `{title}`. A `url` entry is never one. A private or guest window does not offer such an entry.
* `CommandPlaceProblem(entry, entries, context)` is why an entry cannot run on this computer (a place it does not have), or empty. The command bar shows it after the title, and the runner refuses with it.
* `CommandRunsProgram(entry, entries)` is true when running the entry would start a program (a `run` entry, or a chain with a `run` step). The browser lists those in `config-status.json` (`programs`) and refuses them while Run my programs is off.

**Providers** (`CommandKind::kProvider`, `ProviderSpec`; PR 3.5): live results in the command bar, from a program the person wrote. The entry has `"provider": { "run": [...], "min_chars", "timeout_ms", "cache_seconds", "max_rows" }` and an alias (it is refused without one: "a provider needs an alias; ..."). `provider.run` is read like a `run` entry's argument list with `{query}` as its only placeholder (any other brace gives "provider.run may use {query} only"; the program is `scripts/<name>`, `{path:name}`, `~/` or a full path), and the four numbers have a default and a range (`min_chars` 1 and 0 to 20, `timeout_ms` 2000 and `LimitsFor(kProvider)`'s 200 to 10000, `cache_seconds` 30 and 0 to 3600, `max_rows` 6 and 1 to 20; a wrong one is refused with a sentence such as `provider.min_chars must be a whole number from 0 to 20`). What Return does with a row is at most one of `open`, `steps`, `run`, written next to `provider` on the same entry (a sibling of it, not a key of it), with the placeholders `{value}`, `{label}` and `{query}` and none of the page's (`{url}`, `{host}`, `{title}`, `{space}`, `{date}`, `{time}`: a row is not a page); `ProviderSpec::action` says which, and the entry's own `open`, `steps` or `argv` hold it. With none, the row's value is opened and must be an http or https address without a login (`ProviderAction::kOpenAddress`). `url` and `provider` together are refused. `timeout` is allowed only when Return is a `run` and `notify` only when it is a `run` or `steps`. A provider holds its id like a `url`, `open` or `run` entry (rule 2), a step may not name it, and one whose Return is `steps` is checked by rule 5. `CommandRunsFromKey` is false for it, so a key cannot be bound to it (the keybindings file says "is a provider, which runs only after its alias in the command bar"). `config_check.cc` needed no change: the warnings come out of `ResolveCommands` and `CombineCommandFiles` like any other entry's. When a row is chosen, `ProviderReturnEntry(entry)` gives the entry that runs: an `open`, `run` or `steps` entry with the provider's id, title, sites and `notify`, filled with `RunTexts::value`, `label` and `query` (`ProviderChoice`). An entry whose Return opens the row's value is given back unchanged. `CommandPlaceProblem`, `CommandRunsProgram` and `CommandGivesPageTextToProgram` answer for the provider's own program and for that Return.

`provider_rows.h`: `ParseProviderRows(output, limits)` returns `{rows, dropped, ignored, over_limit}`. The limits are `ProviderRowLimits` (the output table of `docs/plans/v0.2/files-and-rules.md`): 64 KiB of output, 50 rows (`ProviderRowLimitsFor(entry)` lowers it to the entry's `max_rows`), 200 bytes for a label and a subtitle, 2048 for a value; output over 64 KiB gives no rows and `over_limit`. A line is split at LF; a CR is part of the line end only as CRLF, and any other CR stays in the line, which is then dropped. An empty line is skipped, and the fields are separated by TAB (label, value, subtitle) and are kept exactly as printed, never trimmed. A line with more than three fields, a label or a value that is empty or only spaces, a field over its size (counted on the raw field), invalid UTF-8, a character `HasForbiddenRowCharacter` names (C0, DEL and C1 controls, U+2028 and U+2029, U+061C, U+200B to U+200F, U+202A to U+202E, U+2060 to U+2064, U+2066 to U+206F and U+FEFF; one helper for label, subtitle and value, and a command's title keeps its own narrower rule), or, when the entry has no Return action, a value that is not a plain http(s) address (`IsPlainWebAddress`: `//` after the scheme, a host that is a name or an IPv6 address in brackets, an optional `:port` of digits, no user name or password, no space or forbidden character) is dropped and counted, never cut. Lines after the row cap are not read and counted as `ignored`. `provider_cache.h`: `ProviderCache::Put/Get(id, content, query, ..., now_ms)` keep rows for `cache_seconds`, at most 32 queries per provider (the oldest put goes first), keyed by the entry id, the entry's content and the exact query. The content (`ProviderCacheContent(entry)`) is a canonical text of the whole stored entry (every field of `CommandEntry`, `OpenSpec`, `CommandStep` and `ProviderSpec` through a structured binding, so a field added later does not compile until it is written there; only the id and the entry's place in the file are left out), so a changed program, Return action, `cache_seconds`, title or alias is another content. An answer expires when `now - put >= lifetime`, compared as unsigned numbers, so a time near either end of the int64 range cannot wrap; `now < put` (a clock that went back) is expired. A changed entry, `Clear()` (the browser calls it when a file changes), an expired answer, or `cache_seconds` of 0 all mean no hit. An answer for a query over 4096 bytes is not kept (the cache does not decide whether such a query can run). Nothing here starts a program: the runner is PR 3.4 and the bar is PR 3.6.

**The overlay** (`OverlayCommandsChecked`, which `LoadLayer` uses for this file; `OverlayCommands` is its merged value alone): the id rules are checked on each file before they meet. The shipped file may only use `crescent.` ids; the person's file adds entries with `user.` ids, and may use a `crescent.` id only to change an entry the shipped file defines; any other `crescent.` id and every other first part is refused with a warning ("start yours with `user.`"). The shipped entries come first; a user entry with a shipped entry's id replaces that entry field by field (it keeps the keys the user entry does not name; a list such as `aliases` is replaced whole); any other user entry is added after them. A second user entry with the same id is a duplicate and is reported. `LayerOutput::command_origins` says, for each item of the merged list, which file it was written in and its place there (and the refusal of an entry the id rules turned away), which is what the warnings' numbers are. The shipped default (`chromium/crescent/defaults/commands.jsonc`) sets `"commands": []` and shows the examples above in comments, including `open`, `steps`, `run` and `provider`.

The browser half (`chromium/crescent/command_file_entries.*`, `command_bar.cc`) is described in `docs/implementation-status.md`. Settings never writes `commands.jsonc`.

## menus.toml (`menus_map.h`)

The person's own menus and the names they give Crescent's commands (v0.2 step 3, PR 3.7). TOML, every table called `menu.<id>`; the id is the table's path written without quotes (`[menu.work.ci.rerun]` is `work.ci.rerun`). The file holds no list: a table's plain keys are its fields (`title`, `hidden`, `aliases`, `command`, `order`) and its tables are its children. What decides is the TOML type and never the name, so `[menu.work.title]` is a child called `title` (a group or a command of that id, or refused for what it is) and `title = "x"` is the field, and `[menu.user.jira]` and `[menu.user.jira.board]` are two nodes, each its own.

**Three kinds of node** (`MenuNodeKind`). An *override* has the id of a command of the registry, an action, or an entry of `commands.jsonc` (`title`, `hidden`, `aliases`). A *row* has `command` (`command`, `title`, `hidden`, `aliases`, `order`). A *group* has no `command` and is not an override; it needs a `title` (`title`, `hidden`, `aliases`, `order`). The first part of every registry id and `user` and `crescent` are reserved (`IsReservedMenuName`): under them every table whose full path is a command, an action or an entry is an override (one with no field changes nothing and says nothing; its sub-table is another override when its own full path is an id, else refused with its own warning), and any other table is refused on its own with "X is not a command; a group of your own cannot be called <first>", without losing its siblings or the tables under it that are overrides. A key that has a dot inside quotes is refused with "write [menu.work.standup] without quotes". A row's `command` is a registry id, an action id or an entry; `MenuTarget` says which. Titles are checked by the rules of `commands.jsonc` (1 to 200 bytes, trimmed, no control character: the same `TrimTitleText`, `HasControlCharacter`, `ShownText`), aliases are up to 3 one-word texts, folded, no repeats, none starting with `@`.

**One rule for each table** (`ResolveMenus(merged, entry_ids, inert_entry_ids)`). A table that is wrong in any way is ignored with one warning (`menu.work: needs a title`; the status line and Settings put `menus.toml: ` in front), its children go with it (the warning says how many), and every other table still applies; the file as a whole never fails. A row that names a command another table hides (`hidden = true`) is kept and warned of (`menu.work.finish: names tab.archive, which is hidden; the row is not shown`, kind `kHidden`); the bar leaves it out, as `hidden` wins in every list. At most `kMaxMenuNodes` (500) nodes, `kMaxMenuLevels` (4) levels and `kMaxMenusWarnings` (20) warnings, the rest counted in `more_warnings`; `diagnostics` has every problem uncapped, each with a `MenuDiagnosticKind` (file, node, under, limit, note, hidden, clash), the place (the table's path) and, for a plain key, its name and the table it is in, so a caller knows which file wrote it and two problems are the same by place, kind, table and key, never by their sentence. `nodes` is depth first (a group before its children), the children of a group in their order (`order`, an integer, then the file's order), then the overrides in the file's order. `entry_ids` are the entries of `commands.jsonc` that the browser runs; `inert_entry_ids` are entries that read cleanly and that it does not run (`CommandKeyIds::waits`; empty while every kind runs): a row that names one is kept with `runs` false and a warning, and the command bar leaves it out.

**Two files** (`CombineMenuFiles(shared, local, entry_ids, inert_entry_ids)`): `local/menus.toml` is laid over `menus.toml` by table (`OverlayEntries`, "menu": a local table replaces the shared table with the same id and its children stay; given the ids of the overrides, an empty local table at a command, an action or an entry replaces nothing, as the reader ignores it). The rule for which file a problem belongs to is `CombineCommandFiles`' rule, found with the file that holds each node: the local file holds a node when it writes it (a field, an empty table that is not an override, or a table the shared file does not have), the shared file otherwise. A problem of the file as a whole is the file's that has it, and `MenuDiagnostic::table` ("" or "menu") tells `bad = 1` above `[menu]` from `bad = 2` under it. What is wrong with one node judged on its own is said by the file that holds it: the shared file as it reads alone (a node the local file replaces still says its own), and for the local file every node it writes, checked on its own whatever is above it (`Reader::CheckNode`), so a table under a shared row or under a group nobody titles is still looked at. A problem that depends on other nodes (`kHidden`: a row names a hidden command) is judged on the effective menu and said by the file that holds the row, never read alone, so a hide the other file undoes is not said. Tables under a row are the local file's when it has a table at the row and the shared file does not already say it. A field of one file and a table of the same name in the other cannot both stand, so the shared one stays and the local file says so (`kClash`, a problem of its own, so a table that is also wrong on its own gets both lines). A typo at the top of the local file (`[mneu.work]`) is the local file's too; each file's cap of 20 is applied last, so a local problem is never lost to a shared one's cap; and a local file whose `menu` is not a table says so while the shared menu stays. The problems found by walking the local file (each table judged on its own, each clash) are not collected: the keys above a table are kept once for the whole walk, the first 20 lines are kept and the rest are only counted (`ProblemList`), so a file with ten thousand tables under one 60 KB key costs that key once, not once for each table (a regression test in `menus_map_test` runs exactly that, with a time and a memory bound). `crescent config check` uses it; the browser reads `menus.toml` only, as it reads `commands.jsonc` only.

**The browser half** is `chromium/crescent/menu_bar.h` and `menu_bar.cc` (plain functions, with the special members Chromium's style check wants out of line in the `.cc`: the name a command is shown by, "Done · Archive Tab" for Settings and the whole row of Settings > Shortcuts, how typed text finds a renamed command by every name it has had, the rows of a group by the rule of the ordinary lists, the path of groups the bar is in and where it came from; `command_file_entries.h` holds the same kind of function for a hidden entry, found by its alias and a space, and for the word a key bound to an entry types), `menu_file_entries.{h,cc}` (the service's live menus), `command_bar.cc` and `settings_view.cc`. `ConfigService` resolves the file once on its file sequence, after `commands.jsonc` (a change of `commands.jsonc` resolves it again, since a row may name an entry), and hands the result over with the value (`menus_resolved()`). With no config folder (safe mode, or none chosen) only the shipped default is read, and it has no menu. `crescent config check` is not the browser: it always reads the folder, with or without `CRESCENT_SAFE_MODE`. The macOS menu bar keeps Crescent's own titles.

## live-folders.toml (`live_folders_map.h`)

**What it is:** Live Folders that a person's own program fills (v0.2 step 3, PR 3.8). Each table is `live.<id>` with `name`, `space` and `run` (all needed) and `profile`, `every` and `max_items` (optional). The id is the table's name (`IsEntryId`). `run` is read as `commands.jsonc` reads a program (`ReadProgramName`, made public for this file), so `scripts/<name>`, `~/…`, `{path:name}` and a full path are good and a bare name is not; a `{path:name}` this computer lacks makes the entry wait (`inert`, no warning). `every` is read by `ParseDuration` (`durations.h`: a whole number and one of `s`, `m`, `h`, `d`, `w`, up to nine digits, no fraction, no sign, no two units) and must be from 5 minutes to 24 hours (default 30 minutes). `max_items` is 1 to 50 (default 25).

**One rule for each table** (`ResolveLiveFolders(merged, context)`): a table that is wrong in any way is ignored with one warning (`live.review: every must be from 5m to 24h`; the status line and Settings put `live-folders.toml: ` in front), and every other table still applies; the file as a whole never fails. At most `kMaxLiveFolders` (50) tables are read and `kMaxLiveFoldersWarnings` (20) warnings kept, the rest counted in `more_warnings`. `local/live-folders.toml` is laid over the shared file by id (`OverlayEntries`, kind "live": a local table replaces the shared one with the same id as a whole); `crescent config check` reads both, the browser reads the shared file only.

**What a program prints** (`ReadLiveOutput`, `ReadLiveItems`): at most 256 KiB of JSON (read with the JSONC reader, so `ParseOptions::json_array_root` lets a list stand at the top), either a list of items or an object with `items`. An item is an object with a text `url` (http or https, at most 2,048 bytes, no user name or password, no space or control character) and an optional text `title` (line breaks become spaces, cut at 300 bytes). A bad item is dropped and counted in `skipped`; the first item with an address wins and a repeat is not counted. An empty list is an answer (an empty folder). Anything else is not an answer (`problem` says why).

**Time and words:** `LiveRetrySeconds` (5, 10 and 20 minutes after the first three failures in a row, then the entry's `every`, never longer), `ShowsLiveFailureMark` (the first failure of a folder that never loaded, or the third in a row) and `LiveFailureText` ("Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10."; for a program that never started, the reason alone).

**What an answer does to a folder** (`PlanLiveAnswer`): given what the folder stored, the answer, the addresses of the person's own pins and a way to make an identity, it says what the folder holds after (stored items keep their identity and take the program's latest title), what is new, what is gone, what has a new title and how many new items were left out because the person's own pin holds the address. An item the person closed is still stored, so it is not new again. A stored item whose identity the person holds elsewhere also stays stored, under that identity, and `LiveClosedAfter` puts it on the closed list, so it is not added again after they remove their copy or after the folder gets a new id.

**config-status.json:** `liveFolders` (`LiveFolderStatus`, `BuildLiveFoldersJson` in `program_status.h`): `id`, `profile`, `lastRun`, `lastOk`, `items`, `skipped` and a `problem`. It is left out when empty. A Live Folder's program is also in `programs` with the kind `live_folder`.

**The browser half** is `chromium/crescent/live_script_state.{h,cc}` (what a folder holds and says, as plain functions of the Profile's own values), `live_folder_file_entries.{h,cc}` (the entries as the service last read them, and what the service is told), `live_folders.cc` (starts the program, makes and closes pins, publishes the status), `folder_views.cc` (the mark, the tooltip, Refresh Now), `space_menu.cc` (the Space menu's Live Folders list, and the dismissed list when a folder is deleted) and `phone_sync_collect.cc` (an item of a program's folder is not published).

## Hooks (`hooks.h`)

A person's own scripts, run when something happens in the browser (issue #279, PR 6). In the config folder:

```
hooks/<event>      one executable file
hooks/<event>.d/*  every executable file in the folder, one after another in byte order of their names, after hooks/<event>
```

| Event | Arguments | Runs when |
| --- | --- | --- |
| `space-switched` | `<space name> <space id>` | the front normal window shows another Space: a switch inside it, or another window brought forward |
| `theme-changed` | `<theme name> <colour mode>` | the front normal window shows another theme or colour mode (`prism`, `afterglow`, `lumen`, `eclipse`, `meridian`; `spectrum` or `mono`), a Space with its own look included |
| `download-finished` | `<full path of the finished file>` | a download that was under way completes; every one of them |
| `profile-switched` | `<profile name>` | the front normal window belongs to another Profile |
| `post-update` | `<previous version> <new version>` | the first start of a greater version; never on a first install or a downgrade |

Nothing runs until the person makes a hook: Crescent ships none (`defaults/hooks/README` is a note and is never run). Arguments never hold page content, addresses or titles, but they are text the person does not control (a download's name comes from a website). Private and guest windows never fire (`HookMayFire`).

**The front window.** The three state events (`IsStateHookEvent`) describe one thing: the front normal window, the visible normal window used last that is neither private nor guest. There is one "last reported" value for each (`HookFrontTracker`), so applying the same theme again on focus, or reapplying `settings.toml` to a Profile in the background, fires nothing, and bringing forward a window that shows something else fires. The first value is only remembered. What is seen while a session is restored and in the first 3 s after the first window is only remembered too, and what the front window shows when those 3 s end is where things start from: the first event after a start is the first change.

**Debounce and order** (`HookDebouncer`, `HookQueue`). A state event fired again within 500 ms replaces the one that waits, but runs at the latest 2 s after the first of the burst. A state event has one firing (its `<event>` and `<event>.d` files) under way at a time and one that waits, which holds only the latest; it is never dropped. `download-finished` is not debounced. At most 4 hooks run at once, and at most 32 runs of downloads (and `post-update`) wait; beyond that the newest are dropped with a warning.

**What may run** (`HookSkipReason`, from facts the caller gathers): a regular file, owned by the user the browser runs as (through a symbolic link, also by root), executable and readable by them, not writable by group or others, whose name does not start with `.` or end in `~`, `.bak`, `.swp` or `.disabled`, and that starts with `#!` or is a compiled program. Every folder from the hook's folder up to `/`, and above a link's target, must belong to the user or to root and not be writable by group or others (`HookFolderSkipReason`; a root-owned folder with the sticky bit, like `/tmp`, is allowed). The folders are looked at both as the path names them and as they really are. On macOS a hook or folder whose access list allows anyone but its owner to write, add a file or a folder, delete, delete a child, rewrite the permissions or change the owner counts as writable by others. `.DS_Store` is passed over without a word. At most 64 files of one `.d` folder are looked at. These checks guard against other users and other accounts of the computer, not against programs already running as the person, which can edit hooks anyway.

**How it runs** (the browser half, `hook_process.*`): directly, with the hook's full path (a linked hook: the file it points to) and the arguments as their own bytes, no shell and no `PATH` lookup; in the config folder; stdin `/dev/null` and no other descriptor; every signal at its default and none blocked; in a process group of its own. Its environment is `HOME`, `PATH`, `LANG`, `LC_ALL`, `LC_CTYPE`, `USER`, `LOGNAME`, `SHELL`, `TMPDIR` (those the browser has; on Linux also `XDG_RUNTIME_DIR`, `DBUS_SESSION_BUS_ADDRESS`, `DISPLAY`, `WAYLAND_DISPLAY`, `XDG_SESSION_TYPE`, `XDG_CURRENT_DESKTOP`, `HYPRLAND_INSTANCE_SIGNATURE`), `CRESCENT_CONFIG_DIR` and `CRESCENT_EVENT`; `PATH` is passed as it is. macOS starts it with `posix_spawn` (never `posix_spawnp`, which hands a file with no valid header to `/bin/sh`), responsible for itself, so it gets none of Crescent's privacy permissions and macOS asks about the script's own program for protected folders, and with no exception ports of the browser's. Linux uses `base::LaunchProcess` and checks in the new process, just before exec, that the file starts with `#!` or is ELF. stdout and stderr come through two pipes, the last 64 KiB of each kept; the pipes are closed when the hook ends, so what a hook leaves running gets SIGPIPE and nothing grows. The last lines are logged only with verbose logging (`--v=1`). `TERM` after 30 s and `KILL` 5 s later. A hook that fails only warns. Quitting the browser sends `TERM` to the hooks still running, drops the ones that wait and waits for none.

**Status:** `config-status.json` has a `hooks` section: `folderExists` and, for each of the five events, its `hooks` (`path` under `hooks/`, `skipped` with the reason, `lastRun` with `time`, `exit` (the code, or words such as `"timed out"`) and `stderr`, its last line). Last runs are those of this run of the browser. Settings > Advanced shows one more line only when a hook failed or is skipped (`HooksStatusLine`: "hooks: download-finished/notify.sh exited with 1 (and 1 more)"). On Windows hooks are not run and the section says "hooks run on macOS and Linux for now".

`post-update` compares Crescent's own version with `base::Version`: on macOS the app's `CFBundleShortVersionString`, on Linux the `crescent-version` file a release build puts next to the program (`tools/release/ci_build.py`; a build without it runs no `post-update`). The record, `crescent-last-version`, is in each browser data folder, so a second data folder that shares the config folder runs the hook once too.

The browser half is `chromium/crescent/hook_files.*` (the facts), `hook_process.*` (one process; `HookProcess::Start` is the one function a Windows runner would add), `hook_runner.*` (debounce, queue), `hook_events.*` (what may fire), `hooks_browser.*` (where the events happen) and `config_service.*` (watching, status).

## Copy example, Reset and migrations (`reset.h`, `migrations.h`)

Issue #279, PR 7. The portable half decides; `config_service` reads, writes, backs up and keeps markers.

**Which files:** `kExampleFiles` is `settings.toml`, `links.toml`, `commands.jsonc`, `menus.toml`, `live-folders.toml` and `rules.toml`, the person's files that have a shipped example. Themes and `keybindings.toml` add rows. `hooks/`
is not in it: Crescent never copies or resets a person's programs.

**A linked folder** is a config folder that is a symbolic link, or has one between the home folder and it (a dotfile manager's `~/.config`). Links above the home folder (macOS `/var`, a linked
`/home`) do not count.

**The person's copy** (`UserExample`). A shipped file begins with a header that is only true of Crescent's own file ("belongs to Crescent Browser… Do not edit it"): the leading comment block up to its
first blank line, one line of which is "Crescent's shipped defaults for <file>.". The copy has a header of its own in its place ("Your own <file>… updates keep your changes", and how to reset it); the rest
is as shipped, so keep anything the person should read below that blank line. Text with no such header is used as it is. Copy example, Reset, the "already the shipped example" check and a migration's
`stock` replacement all use this version. The ctest checks every shipped file.

**Settings > Advanced** shows one row per file (`ExampleRowFor`): "Not created" with "Copy example"; "Set in file" with "Reset…"; "Linked (managed elsewhere)" (a linked file, a file with a hard link, that
is a link count over 1, or a file in a linked folder), "Read-only" and "Can't be read" (unreadable, not a regular file, over 1 MiB) with no button. The line under the rows (`ExampleNote`) says what the last
action did; it goes when the person acts on a row, or when its file's row, status or contents as read change (a change of comments alone is none of these). While a request is on its way the rows' buttons are off.

**Copy example** (`CopyExample`) puts the person's copy in the config folder, mode 0600, making the folder (0700) if needed. It is written whole to a temporary file and then given its name with `link`, which
never replaces anything (a volume without hard links gets an exclusive create). A file that is there, a link to nowhere included, is left alone and the answer says so. A missing file can be copied into a linked folder.

**Reset** (`ResetFile`), after Settings has asked: refused for a link, a hard link, a linked folder, a read-only, unreadable or too large file. A file that already is the example is left alone ("already the shipped example"; no backup).
Otherwise the old bytes go to `<file>.bak.<unix seconds>` (0600; `-1`, `-2`, … rather than replacing an older backup), the example takes the file's place atomically with the file's permissions, the file is read back,
and the answer carries the backup's name and a unified diff (`DiffLines`: three lines of context, at most 400 lines, then "… N more lines"). If the file changed between the read and the replacement (an editor saved),
nothing is written and the backup is removed; so too if the folder has become a link. An editor of the same person that saves between that last look and the rename is still overwritten (no call replaces a
file only if it is unchanged). The new file does not carry the old one's extended attributes, access lists or tags, for Reset and for migrations; the backup holds every byte of the contents. The service reads
the file again before it answers, as after a write. Settings shows the diff in a scrolling box.

**Migrations** are data in `<defaults>/migrations/<UTC yyyymmddHHMMSS>-<name>.toml`, run in that order; Crescent ships none yet (the folder holds a README). The format:

```toml
file = "settings.toml"                 # one of kExampleFiles
stock = ["<sha256 of the bytes>"]      # optional: a file that is still exactly a version of the person's copy (UserExample) is replaced with the current one, with no backup
[[rename]]                             # otherwise these edits (TOML files only), each a no-op when its key is absent
from = "appearance.mode"
to = "appearance.colour_mode"
[[remove]]
key = "sidebar.old_switch"
[[revalue]]                            # a value renamed
key = "appearance.mode"
from = "spectrum"
to = "prism"
```

* **Stock hashes are of the person's copy** (`UserExample` of a shipped file as it was released), never of the shipped file's own bytes.
* **Order inside one migration:** renames, then revalues, then removes. A revalue may name a renamed key by its old or new name.
* **Refused migrations** (`ParseMigration`): over 64 KiB or 256 edits, a file with no example, an unknown key, a bad hash, an edit of `commands.jsonc` (there is no JSONC editor: stock replacement only), any edit of `rules.toml`
  (stock replacement only: its keys are under rules the person named), an edit of the `[[route]]` entries of `links.toml`, a remove of a key (or of a table around it, or of a key inside it) that a rename moves from or to, and edits that feed one another (a chain of renames or values). The last two are what make a second
  run give the same bytes, and keep a remove from taking a renamed value. The ctest reads every shipped migration and checks that `BUILD.gn` lists it.
* **The rules** (`PlanMigration`): no file: done. A link, a hard link or a linked folder: skipped, done. Read-only: skipped, done. A stock version: replaced. A file that does not parse, cannot be read or is too large: failed.
  Otherwise: back up as Reset does, apply, write atomically, read back; no change, no backup.
* **Left alone:** an edit that the file's shape does not allow is not made, the migration is done, and its `detail` in the status says which and why. That is a key that is not a plain key and value (a table, an array of tables,
  a key inside a list), a new name that is already used (the person's value is not overwritten), and a new name under something that is not a table. The other edits still apply.
* **A failure** (`RunScheduledMigrations`): an unreadable or refused shipped migration, a user file as above, or a write that did not happen. It is not recorded, and the later migrations **of the same file** wait (they are neither
  run nor recorded); other files' still run. When a refused or unreadable migration does not say which of the three files it is for, every later one waits. The next start tries again.
* **Cost:** migrations run on the UI thread at startup. The editor works on text and needs the places in it as the edit before left them, so every edit that changes something parses the file again (twice or more with its
  self-check); one whose key is absent does not. The limits of 64 KiB and 256 edits bound it; a real migration has a few.
* **Markers:** `config-migrations/<id>.done` in the user data directory. On a **new install** (no marker folder yet and none of the files in the config folder) every shipped migration is recorded without running. The folder is made at the
  first start even when there is nothing to run. Several data directories may share one config folder: each runs a migration once, and every migration gives the same bytes the second time.
* **When:** in `StartBrowserService`, on the calling thread, before the startup read of `settings.toml` and `links.toml` and so before anything is published; only for the default data directory or a config folder named
  with `--crescent-config-dir` or `CRESCENT_CONFIG_DIR` (the gate of the `settings.toml` upgrade), so a test data directory never edits the person's files.
* **Status:** `config-status.json` lists this start's results under `migrations` (`id`, `file`, `result`: `done`, `skipped` or `failed`, `detail`, `backup`). Settings > Advanced shows one line when one was skipped or failed.

**Not covered yet.**
* **Windows:** its fingerprint has no link or inode, so it cannot tell a symbolic link, a hard link or a swapped file. Windows needs its own check before Reset or migrations run there.
* **A first start with the config folder's volume not mounted:** a folder named directly on that volume looks empty, so the data directory counts as a new install and records every migration without running it (a folder reached
  through a symbolic link to such a volume reads as unreadable instead, and does not).

## Theme folders (`theme_files.h`)

A theme is a folder: `themes/<id>/` with an optional `crescent.toml` (Crescent's data) and an optional `colors.toml` (Omarchy's palette). `chromium/crescent/theme_files.cc` reads, once at startup, the five built-in themes from the
shipped defaults (`defaults/themes/{prism,afterglow,lumen,eclipse,meridian}/crescent.toml`) and then the person's own from the config folder (`themes/<id>/`, with a `crescent.toml`, a `colors.toml` or both).

**`crescent.toml`** (at most 64 KiB):

| Key | Value |
| --- | --- |
| `name`, `shade_label` | text, up to 40 bytes |
| `summary` | text, up to 120 bytes |
| `rules` | the rule set that turns the data into colours: `prism`, `afterglow`, `lumen`, `eclipse`, `meridian` or `palette`. A built-in theme's must be its own |
| `scheme` | `auto`, `light` or `dark` (the default) |
| `texture` | `theme`, `smooth`, `facets`, `dots` or `ripples` (the default) |
| `grain`, `glow` | whole numbers 0 to 100 (the defaults); others are held to the range, with a warning |
| `[shades.<id>]` | `name`, `primary`, `secondary`, `tertiary`, `accent`; at most 32, in file order |
| `default_shade` | the id of the default shade; without it (and without a base's), the first |
| `base` | a theme to start from, by folder name (a person's themes only) |
| `[tokens]`, `[tokens.dark]`, `[tokens.light]` | `ThemeTokens` fields by name: a colour, a number, `true`/`false` or a word. Not `theme`, `dark`, `increase_contrast`, nor the fields a Space's own controls set (`sidebar_fill`, `texture`, `glow`, `grain_alpha`) |

* Folder and shade ids are `[a-z0-9][a-z0-9-]{0,31}`. Colours are `#rrggbb` or `#rrggbbaa`. Text may not hold control characters (C0, C1), line separators, bidirectional marks and controls, or characters that show nothing (U+00AD, U+200B to U+200F, U+2060 to U+2064, U+FEFF, U+E0000 to U+E007F).
* A shade's colours are opaque: `#rrggbb`, or `#rrggbbaa` ending in `ff`. Any other value of one leaves the shade out. `[tokens]` colours may be see-through.
* A shade lacking a colour its rules need is left out: Afterglow needs `primary`, `secondary` and `accent`; Meridian `primary` and `accent`; Lumen and Eclipse `primary`. Only Afterglow reads `tertiary`, the optional middle of its sidebar. Prism has no shades (it has the colour mode), and a palette theme's come from its `colors.toml`.
* Anything wrong inside a file that parses is a warning (at most 20 are listed) and is ignored; so is an unknown key. A file that does not parse or is too large is not loaded at all.
* A **shipped** theme file with any warning is not loaded either (`ok: false`, with the reason and the warnings): leaving a part out would drop the shades people have chosen. The theme draws in its rules' fallback colours and every stored shade is kept. A person's own themes warn and go on. A shipped file may not use `base`.

**A person's themes** (`SelectThemeFolders`, `ResolveUserThemes`). The folder name is the id; a hidden folder is passed over, and a name that is no id or is a built-in theme's is skipped with a status that says why (16 of them, then one status for the
rest). The browser looks at no more than 1,024 entries of `themes/`, with a note when there are more. The first 64 in byte order are read (one status counts the rest), each file's TOML parsed once, with the shipped files' limits; only regular files are read, a linked file or folder among them, and reading writes nothing there. A theme **fails** when its file cannot be read or parsed, it has no `name` (palette themes need none), its `rules` are none of those
or neither it, its base nor a `colors.toml` gives any, or its base is missing, is past the 64, fails, goes round in a circle or leads through more than 4 bases. From a base it inherits `rules`, `shade_label`, `default_shade` (dropped without a word when no shade has that id), `scheme`, `texture`, `grain`, `glow`, the shades and the three token tables, its own winning
key by key; the base's shades come first, a shade of the same id replaces one in place, and the merged list holds at most 32. `name` and `summary` are never inherited. An inherited shipped shade says whose it is (`ThemeShade::shipped`).

**Live reload** (`LoadThemes`, `chromium/crescent/theme_files.cc`; the watching is `config_service.cc`'s). The config folder's watcher already covers `themes/`; linked themes folders, theme folders and theme files are watched at their targets, and a link to nowhere is looked at again after 5 seconds, then half as often each time down to every 5 minutes, and from 5 seconds again after any change. After the same debounce as the config files the person's themes are read again (the built-in ones only at startup). A read that equals the last installs nothing. A theme that loaded and now fails keeps its last good version, `ThemeStatus::kept` (`showingLastGood` in `config-status.json`, and `KeptThemeLine` for the pickers); a folder that is gone makes the theme missing; a themes folder that cannot be listed keeps them all. Nothing is kept across a restart. The browser keeps the installed theme list and the three before it (`kKeptUserThemeLists`); what is held longer than a call is copied.

**Stored looks** (`ThemeSettings`, `chromium/crescent/themes.h`). A Profile's theme options and a Space's look hold `grain`, `glow`, `scheme` and `texture` only where the person set one that differs from the theme's own then; without the key, the theme's current value is drawn, so a file edit shows. `crescent.theme.defaults_version` 2 dropped the values earlier builds saved that were the theme's own (after version 1's 55/60 step); a theme that is not on this computer is left as it is.

**Follow Omarchy** is a theme with the reserved id `omarchy`, made from `current/theme/colors.toml` (and `light.mode`) in `ResolveOmarchyFolder`'s folder, by the palette rules. It exists only while that folder does, and only once its `colors.toml` has been there to read. `current/` is watched (on Linux also before Omarchy is installed; elsewhere only once its folder has been seen), never the state folder itself, which Omarchy writes in all the time. A read is thrown away when `current/theme.generation` or the theme folder changed under it, and a missing `colors.toml` is waited for a second, so Omarchy's staged swap is never read half way. Nothing there is written or run.

**Palette themes** (`theme_palette.h`). A folder with a `colors.toml` whose `crescent.toml` is absent, or names neither `rules` nor `base`, has the rules `palette`. Its shades are the palette's hues (`kPaletteHues` order, equal colours once; the default is the hue equal to `accent`, else a first shade `accent` in that colour), the picker is called "Accent", the summary is "Colours from colors.toml", and a missing name is made from the folder's. `[shades]`, `default_shade` and `shade_label` are warned about and ignored. The nearest `colors.toml` in a base chain is the one drawn. It fails without a background and a foreground. `kPaletteMapping` is the one table from palette colours to tokens (the manual lists it); `PaletteTokens` applies the readability minimums (text 7:1, dim 4.5:1, selected text 4.6:1, selected tab 1.15:1 against the sidebar), moving the text before a surface and never the accent; `PaletteInMode` turns a palette light or dark.

**Save as theme** (`theme_save.h`). The portable half makes the folder id from the name (`ThemeIdFromName`, then `-2`, `-3`) and the text of `crescent.toml` and, for a palette theme, `colors.toml`. `chromium/crescent/theme_save.h` decides what goes in (a base plus one shade where that draws the same window; rules and everything written out where not), and `ConfigService::SaveTheme` writes it off the UI thread into a folder that did not exist (0700, files 0600), refuses a linked config or themes folder, a run that may not change the person's files, a name a theme already has (on the UI thread against the listed themes, and again against the folders on disk) and a themes folder with 64 theme folders, reads the person's themes again and installs the new list with `SetUserThemes`. Earlier lists stay allocated for the life of the process, so a reference taken from one stays valid.

**Drawing** (`chromium/crescent/themes.h`). The `Theme` enum names the rule set; `ThemeRef` (id, rules, name) names a theme. `ResolveTheme` works the tokens out by the rules and then applies `[tokens]` and `[tokens.dark]` or `[tokens.light]` (`ApplyThemeTokens`),
keeping the rules' own contrast pairs where a token changed one side (listed in `docs/manual/themes.md`); colour tokens are not applied to a look with colours the person picked (`custom1`). Increase contrast and reduce transparency apply after that. Eclipse's Pixel surfaces come with the shipped file's `pixel` shade, inherited as it is or not. A stored choice of a theme of one's own holds its
`rules` and `name` beside the settings; where the theme is missing it is drawn as the built-in theme of those rules (Prism without them, for `palette` and for rules this build does not know, whose name is kept) in its default shade, and the stored dict is left as it is except for what the person changes.

**`colors.toml`.** The keys read, from Omarchy at commit 8351a14 (`bin/omarchy-theme-color`), are `accent`, `selection`, `muted`, `background`, `dark_background`, `darker_background`, `lighter_background`, `foreground`, `dark_foreground`,
`light_foreground`, `bright_foreground`, `red`, `yellow`, `orange`, `green`, `cyan`, `blue`, `magenta`, `brown`, `bright_red`, `bright_yellow`, `bright_green`, `bright_cyan`, `bright_blue`, `bright_magenta`; the terminal names `cursor`,
`selection_background`, `selection_foreground`, `color0` to `color15`; the older short names `bg`, `dark_bg`, `darker_bg`, `lighter_bg`, `fg`, `dark_fg`, `light_fg`, `bright_fg`, `purple`, `bright_purple`; and `mode` (older: `theme_type`).
Every other key is ignored without a warning, as Omarchy themes hold keys for other apps.

**Filling in**, in Omarchy's order: the short names; `background` from `color0` and `foreground` from `color7` (and then back); the hues from `color1` to `color6` and `color9` to `color14`; `magenta` from `purple`; `light_foreground` and
`bright_foreground` from `color7`/`color15` or `foreground`; `cursor` is always `bright_foreground`; `lighter_background` from the background; `dark_foreground`, `muted` and `selection` from `color8` and its fallbacks; `orange` from
`yellow`; `brown` is orange 50% toward black; `dark_background` and `darker_background` are the background 25% and 50% toward black; each missing bright hue is the hue 20% toward white; `color0` to `color15` from the names; `accent` from
`color4`. `mode` decides light or dark; without it a `light.mode` file means light, else a background whose three channels sum to more than 382.

**Where this differs from Omarchy**, which reads the file line by line:

* The file has to be TOML. An unquoted value makes the whole palette fail, and keys under a `[section]` are not read.
* A `mode` other than `light` or `dark` warns and light or dark is detected.
* An 8-digit background is used for that detection (Omarchy takes 6 digits only).
* A written `cursor` is kept when there is no bright foreground.
* A colour with nothing to come from stays absent (Omarchy mixes it from black).

**Status.** `config-status.json` lists the themes under `themes` (`id`, `source` `shipped`, `user` or `omarchy`, `ok`, `error`, `warnings`, `base`, the chain nearest first, and `showingLastGood`). The Settings line names a shipped theme only when it did not load; after the person's own files it names
the first of their themes that did not load, else the first warning, with a count of the rest.

## Places, templates and programs

`local/paths.toml` (`ResolvePaths`) holds `[paths]`: a name is `IsPlaceName` (32 bytes), at most 100, and a value is absolute or starts with `~/`. `..` is a warning and the name is left out. `ResolvePlace` turns `{path:name}`, `{home}`, `{downloads}`, `{documents}`, `{desktop}`, `~/…`, `scripts/<name>` (programs only) and any other absolute path into one path. An unknown `{path:name}` is inert (`NO_PATH`, "choose a folder for `finance` on this computer"), not an error. A bare program name is refused. An absolute path that is none of those forms is `local_only`.

`ScanTemplate` / `FillTemplate` are the one scanner. `FillCommandUrl` calls `FillTemplate` and still fills only `{query}`, `{url}` and `{host}`. `{secret:NAME}` and the key `secrets` are reserved ("secrets come with Step 5's secrets work"). An argument value is not split, not escaped, and cut at its first NUL. `argv[0]` takes no placeholder except a leading `{path:name}`. At most 32 arguments, each at most 4096 bytes once filled. `FillArguments` takes an `ArgumentLength`: the file check passes `kLiteral` (the 4,096-byte limit counts what is written outside the placeholders, so 4,090 bytes and `{query}` is kept), and the runner uses the default `kFilled` (the limit counts the filled text; `CheckFilledPathArgument` refuses a filled argument over 4,096 bytes too).

`ProgramSkipReason` is the check before a start: the same facts as a hook, except root may own the file even when it is not a link, and the name is checked only under `scripts/`. `DeclaringFileRefusal` uses the ownership rule on `commands.jsonc`, `live-folders.toml` and `layout.toml` (and their `local/` twins) and does not require the file to be executable. `ProgramStartRefusal` refuses Windows, and elsewhere refuses while Run my programs is off. Nothing here starts a process.

`ProgramEnvironment` is a hook's environment (`InheritedProgramEnvironment`: the inherited names and `CRESCENT_CONFIG_DIR`) with `CRESCENT_KIND` and `CRESCENT_ID` in place of `CRESCENT_EVENT`. `ProgramQueue` holds the limits of `LimitsFor`: a command starts at once up to 4 and waits up to 16, then is refused; a provider runs one at a time for each id and two in all, and its newer query replaces the one waiting; a Live Folder runs one at a time, the rest queue (at most 64); a widget runs two at a time and the next tick is skipped. Kinds do not share a count. `ProgramRunText` says how a run failed: "printed more than 64 KiB" (the number is the kind's), "the program's end could not be read" (`kProgramEndUnreadableMessage`, for a run whose end the runner could not read; `ProgramEndText` is the same for one end, and hooks keep "ended with an unknown result"), else the usual words. `LastRunIsOf(last, entry)` joins a run to an entry only when kind, id, declaring file and the **real path** (every link followed) of the file all match, and both real paths are known (an empty one shows no run; the program as written and the written full path are not compared), so a `local/` entry that replaces a shared one with another program does not show the shared one's run, and a `scripts/` link that is pointed at another folder between two runs does not attach the first program's run to the second. `BuildProgramsJson` writes `config-status.json`'s `programs`: kind, id, file, program, why it is skipped, and how it last ran. The key is left out when nothing is declared.

`OverlayEntries` lays `local/<file>` over the shared file. A list (`commands`) is replaced by `id`; a keyed table (`rule` and the others) by key. The local value replaces the shared one as a whole. Entries that remain from the shared file keep their order, then the local ones. `settings.toml`, `links.toml` and `keybindings.toml` have no local file. `crescent config check` reads a local file when it exists and does not list it when it is missing. The browser loads `local/paths.toml` with the other known files and does not act on a place.

## Tests

`test/theme_files_test.cc`: palette themes and the saved files, ids and colours, every key of `crescent.toml` and its limits, unsafe text, unknown keys, shades, token names (checked against `ThemeTokens` in `themes.h`) and kinds, `colors.toml` keys, mixing, light and dark, the status list and line,
base inheritance and its failures, folder selection, the status list and line, the manual's token lists, and every shipped theme file (no warnings; `BUILD.gn` ships each). The browser half is tested by `theme_files_smoke` (every token of every combination, and stored theme options and Space looks read and written back, equal what the C++ tables gave),
`user_themes_smoke` (a config folder's themes through the browser's startup, each settable token, the contrast rules, a missing theme and the pickers' order),
`theme_save_smoke` (three colours, palette themes including every folder under `--omarchy-themes=`, and Save as theme and its refusals)
and `theme_live_smoke` (reload, the last good version, linked folders, Follow Omarchy over a made-up state folder, and the quiet hook).

`test/config_test.cc` (written for this repository; no third-party suite): valid and invalid documents for every part of the specification (several hundred
cases), error positions, the size and depth limits, floats against the C library, the value model, the serializer and the merge, three real-world file shapes
(an Omarchy-style `colors.toml`, a `crescent.toml` shaped like #281's example, a `keybindings.toml` shaped like #282's), the editor (byte-for-byte checks of
every untouched byte, CRLF, BOM, new keys, new sections, removals, inline tables, refused edits, idempotence) and a deterministic fuzz loop (fixed seed) that
mutates the fixtures and checks that every input gives a value or an error and that no edit ever returns text that does not hold what was asked.

`test/loader_test.cc`: the folder rules for macOS, Linux and Windows (precedence, XDG, relative and empty values, refused overrides, UNC and drive paths), the layers and the fail-soft
rule (first load, last good layer, recovery, deletion, symlink, unreadable, too large, a bad shipped default), `config-status.json` (exact text, every state, escaping of hostile input),
the status line (including a broken shipped default), and what a write does to a file's text (comments and layout kept, new file header, CRLF and BOM, every refusal).

`test/settings_map_test.cc`: the map itself (every path, preference, scope and word; words are lowercase letters and underscores; the map's numbers are the ones the browser stores), each key in words to the preference's value and back,
every wrong value (type, word, number, a list, a table, a date) refused on its own, warnings word for word (cut strings, escapes, characters not cut in the middle, the 20-warning limit, unknown sections and keys,
a section that is not a table), and the shipped default file (given as the test's argument): it parses, sets nothing, documents every key and word, and every documented line is valid and equals today's default when un-commented.

`test/menus_map_test.cc`: the three kinds of node, each field, shapes of a wrong file (a table among the fields, a quoted key, a key with a dot, a path with no node), ids that share a prefix (`user.jira` and `user.jira.board`, `user.title`), the reserved first parts and what an override's sub-table is, a row that names a hidden command, entries of `commands.jsonc` (running, waiting, missing), the order (`order`, then the file's, extremes), the limits (500 nodes, 4 levels, 20 warnings, a 48-byte id), that titles and aliases follow the rules of `commands.jsonc` (checked against the same text given to both files), `local/menus.toml` laid over the shared file and each file's own warnings (a shared field and a local table of one name, a local typo, a local child under a shared row, the cap applied last, two problems the same by place and kind), the loader (a missing file, a file that does not parse keeping the last good menus, safe mode), and the shipped default file (given as the test's argument): it parses, sets nothing, and its commented examples are good menus.

`test/live_folders_map_test.cc`: each key and limit of an entry with the other tables still applying (names, spaces, profiles, every, max_items, run, unknown keys, wrong types, the cap of 50 tables and 20 warnings), a place this computer lacks, `local/live-folders.toml` laid over the shared file, the two shapes of an answer and every kind of bad item, an empty list against a failure, a list at the top of the document, the address limit of 2,048 bytes, titles (line breaks, 300 bytes, not text), counting and the first address winning, the 256 KiB limit, the retry times, the mark rule, the failure sentence, what an answer does to a folder (new, gone, kept, retitled, the person's own pins, an item that was closed), the `liveFolders` part of `config-status.json`, and the shipped default file (given as the test's argument): it parses and sets nothing.

`test/durations_test.cc`: every unit, the digits limit, spaces around, and what is refused (fractions, signs, two units, no number, an unknown unit, text after).

`test/links_map_test.cc`: each entry kind (good, both, neither, empty, too long, unknown key, wrong type, not a site) with the others still applying and warnings word for word, the shapes of a wrong file, a normalizer that refuses, the cap of 50 and of 20 warnings, name folding
(ASCII, Latin-1, Latin Extended-A, Greek, Cyrillic, other scripts, bytes that are not UTF-8), how a file's rules apply to one Profile (order, `profile`, a missing Space, an unknown Profile, the first Space of a name), and the shipped default file (given as the test's argument).
The browser half is tested by `links_file_smoke` (see `docs/implementation-status.md`).

`test/jsonc_test.cc`: plain JSON, comments in every position (and `//`, `/*` inside strings), trailing commas and the commas that are still errors, every escape and surrogate pair, raw UTF-8, numbers (integers, 64-bit edges, floats, underflow, every malformed shape), the literals and `null`, documents that are not one object, unterminated comments and strings and lists, depth limits (including a hostile 100,000-bracket input), a BOM, invalid UTF-8 in strings, comments and keys, line and column of every refusal (LF, CRLF, lone CR, multi-byte characters, a BOM) and the size limit.

`test/commands_map_test.cc`: ids (good, bad, reserved, duplicate, too long), titles, URLs (schemes, sizes, spaces, logins, placeholders in every place), aliases, sites (with and without a normalizer), the shapes of a wrong file, the cap of 200 and of 20 warnings, `FillCommandUrl`, the overlay rule (additions, field-by-field replacement, order, duplicates, non-lists), the loader's part (merge, a parse error keeping the last good layer with its line and column, missing, too large, a link, refused writes, the status line and `config-status.json`), and the shipped default file (given as the test's argument): it parses, sets nothing and its commented examples are eight good entries. Providers have their own section in it: every key and range, the Return action's placeholders, the alias, `url` with a provider, the keep rule (holds its id, a step naming it, rule 5 for `steps`), and a key that cannot be bound to one.
`test/provider_rows_test.cc`: every limit of the output table, one line at a time (sizes at the edge and one over, TAB counts, CRLF, empty lines, UTF-8, control and bidirectional characters, the address rule, the row cap, over 64 KiB). `test/provider_cache_test.cc`: a hit and a miss, expiry at the second, the cap of 32 per provider, a changed entry, another query, a long query, a clock that goes back, `cache_seconds` 0 and `Clear`.
The browser half is tested by `commands_file_smoke` (see `docs/implementation-status.md`).

`test/rules_map_test.cc`: each condition and action, the order and `local/rules.toml`, the first rule that sets an action, tags through several rules and the cap of 16, every warning word for word, `pin_to` in both forms and where it points, the limits, the matching cases of `LinkRouteMatches`, `LinksAsRules` and each of its refusals, the loader, and the shipped default file (given as the test's argument): it parses, sets nothing and its commented examples are four good rules.

`test/entry_id_test.cc`: entry ids and menu ids, the length, and the characters each refuses.

`test/places_test.cc`: place names, every path form, an unknown name, `..`, `scripts/` only for a program, a bare name, Windows and macOS absolutes, and `local/paths.toml`'s warnings and the cap of 100.

`test/templates_test.cc`: which placeholder each kind of text allows, `{secret:NAME}`, the host of a URL, filling (one pass, a NUL cut), `FillCommandUrl`, argument limits and `argv[0]`.

`test/program_rules_test.cc`: every skip reason, root as an owner, the declaring file's one sentence, which files declare a program, the switch, Windows, and the limits.

`test/program_queue_test.cc`: the limits of each kind (four commands at once and the 17th waiting refused, a provider's newer query replacing the one waiting, two providers in all, Live Folders one at a time, the third widget skipped, kinds not sharing a count), the environment (`CRESCENT_KIND`, `CRESCENT_ID`, no `CRESCENT_EVENT`, a NUL in the id), how a failed run is told, a blocked provider (waiting for its own earlier query) not holding up one that waits for room, the cap of 64 waiting Live Folder runs, `LastRunIsOf` (by real path: the same written path through a re-pointed folder link, a missing real path on either side), the unreadable end's words, and the `programs` list of `config-status.json`. The browser half is tested by `script_runner_smoke` (see `docs/implementation-status.md`).

`test/overlay_test.cc`: whole-entry replacement, local entries after the shared ones, two files of 200,000 ids each (under the test's time limit), and which files have a local twin.

`test/hooks_test.cc`: the events and their arguments, the post-update rule (a downgrade too), who may fire, what of the front window changed, every skip reason, the folder chain and the link target rules, the order, the environment, the debounce (no debounce for downloads, the longest wait), the state events' order and waiting place, a full queue, the output tail, and the status line and JSON.
The browser half is tested by `hooks_smoke` (see `docs/implementation-status.md`).

`test/migrations_test.cc`: the file table, the person's copy of each shipped file, backup names and collisions, the diff (empty, identical, insertions, deletions, hunks, line endings only, the cap), SHA-256 vectors, migration names and parsing (every refusal), the order and
new-install marking, the decision for every state of a file, each edit with comments kept and a second run changing nothing, what is left alone, `RenameValue`, what a failure holds back, the line under the rows, the report, the Settings rows, and every shipped migration (the arguments: the migrations folder and `BUILD.gn`).
The browser half is tested by `config_reset_smoke` and the update test in `config_service_smoke`.

```
cmake -S . -B build/config-ci -DCRESCENT_CORE_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/config-ci
ctest --test-dir build/config-ci -C Release --output-on-failure -R crescent_config
```
