<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Commands

`commands.jsonc` in [your config folder](config-folder.md) adds entries to the command bar. It is JSON with `//` and `/* */` comments, and a comma after the last item. One object, one list, `"commands"`.

Each entry has an `id` that no other entry holds, a `title`, and **exactly one** of `url`, `open`, `steps`, `run` and `provider`. A `provider` may add one of `open`, `steps` or `run` next to it, on the same entry, as what Return does with a row. Optional keys are `aliases`, `sites`, `secrets` (the names of [secrets](secrets.md) its programs get; only on an entry that runs a program), `timeout` (a `run` entry, or a provider whose Return is a `run`) and `notify` (a `run` or a `steps` entry, or a provider whose Return is one of them). An entry that has a `timeout` and does not run a program, or has a `notify` and does not run a program or steps, is refused.

There are five kinds: `url`, `open`, `steps`, `run` and `provider`. The first four are rows of the command bar that Return runs. A `provider` lists, as you type, what your own program prints ([Live results](#live-results-providers)).

In the command bar a `url` entry opens its page, as any page typed in the bar does. An `open`, a `steps` and a `run` entry show up in `@actions` and are found by their title or alias like the others, with the word "Command" beside them. Return runs the entry. A key in `keybindings.toml` that names one runs it the same way. See [Keyboard shortcuts](keybindings.md#your-own-commands). `crescent config check` reads and checks all five kinds.

An entry that cannot run yet is shown with the reason after its title, for example "Standup: turn on Run my programs" or "Notes: choose a folder for `notes` on this computer". Return on it does nothing.

## Commands for one computer

`local/commands.jsonc` is another file of the same shape, for this computer only. It never syncs. An entry there with an `id` that `commands.jsonc` has too replaces that entry as a whole. All entries of this file come after the shared ones that are left.

* A key in `keybindings.toml`, a menu and a `steps` entry can name an entry of either file.
* What counts is what the `id` does here. If a local entry makes a page into a program, the key starts the program, and the rules for [programs](programs.md) hold for it.
* A program is held to the file that names it. If other users of the computer can write `local/commands.jsonc`, its programs do not run, and those of `commands.jsonc` still do.
* An edit applies while Crescent runs. When you delete the file, the shared entries are back.

## Sites

`sites` is a list of up to 10 domains. The entry is offered only while the page is on one of them or a subdomain. This holds for every kind, and it is checked again when the entry runs, whether a row, a key or a step asked. A `steps`, a `run`, or an `open` with `in`, `space` or `path` that is off its sites does nothing and a notice says so: "Deploy: it is only offered on its own sites, and this page is not one of them". A chain's own `sites` are looked at once, when it starts, so its steps may leave them. An entry a step names keeps its own `sites` at that step.

## Private and guest windows

A private or guest window never hands the page's address, host or title to a program. It does not offer a `run` entry whose arguments use `{url}`, `{host}` or `{title}`. Nor does it offer a chain that has such a `run` step, or a step that names such an entry: nothing of that chain runs, and a key says "Note is not offered in a private window". Everything else works as in a normal window. That includes a `url` or `open` entry and an `open` step that use `{url}`, `{host}` or `{title}`, since they only open a page in that window. It includes a `provider` too: its program gets only what you typed. The one exception is a provider whose Return is `steps` that name an entry which hands the page to a program.

An entry with a `provider` object is a [provider](#live-results-providers). It has no `url`, and at most one of `open`, `steps` and `run`, written next to `provider` and not inside it. It runs only after its alias in the command bar. A key that names a provider in `keybindings.toml` is read and does nothing, and so does a row of it in `menus.toml`; the check and `config-status.json` say so.

Your ids start with `user.`. An id that starts with `crescent.` is only for changing an entry Crescent ships.

Crescent writes in `commands.jsonc` only when you ask for it: for **Copy example** and **Reset…** in Settings, when you press **Add**, **Change** or **Remove** for a [command of another computer](sync-customizations.md#commands), when you add a command from a [shared file](share-setup.md#add-from-a-file), and when you take a change back in [Changes](changes.md). A new version of Crescent also replaces the example, if you have not changed it. No page of Settings edits an entry.

## url

The page to open. It starts with `https://` or `http://`, is at most 2048 bytes, and a space is written `%20`. Placeholders are `{query}`, `{url}` and `{host}`. The part between `//` and the first `/` is written literally, so the entry always opens the site it names. `{query}` needs an alias: type the alias, a space, and the text.

```jsonc
// commands.jsonc
{
  "commands": [
    { "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] },
  ],
}
```

## open

A page, with a place, or a file.

* A string is the page. Same address rules as `url`, and `{title}` is allowed as well.
* `{ "url", "in", "space" }`. `in` is `tab` (the default: where a typed page opens, and Cmd and Shift still choose), `background`, `split` or `window`. A written `in` wins over those keys. `space` is a Space's name, as the sidebar shows it.
* `{ "path" }` opens a file or folder with the system's app. The path is `{path:name}`, `{path:name}/sub`, `{home}`, `{downloads}`, `{documents}`, `{desktop}`, `~/…` or a full path. `..` is never allowed. A path takes no `in` and no `space`. A path that would start a program has [a rule of its own](#a-path-that-starts-a-program).

A `{path:name}` that `local/paths.toml` does not have is kept. The entry waits, and `crescent config check` says to choose that folder on this computer. A full path works here and is marked as this computer only.

**What it does.**

* A page opens as `in` says. Without `in`, Return in the command bar behaves as for any page: Cmd+Return opens a background tab, Cmd+Shift+Return a new tab in front, Shift+Return a split. A key opens a new tab. A written `in` wins over those keys. `split` is refused with "a split cannot be made here: the tab is pinned or already split" when the tab in front cannot be split.
* With `space`, the window shows that Space first, and the page opens in it. When no Space has that name, nothing opens and a notice says "this Profile has no Space named Work".
* A path is opened with the app the system chooses for it. A path that is not there says "<path> is not there".

### A path that starts a program

Asking the system to open some files starts them, or sends the system on to something that starts. Such a path opens only while **Run my programs** is on (Settings > Advanced), and only in a normal window:

* a folder whose name ends in `.app`, `.pkg`, `.mpkg`, `.workflow` or `.action`;
* a file with any execute bit set (some network and USB disks set it on every file);
* a file whose name ends in `.command`, `.tool`, `.terminal`, `.pkg` or `.mpkg`;
* a location file (`.webloc`, `.fileloc`, `.inetloc`), which points at something else to open;
* a script or a launcher file: `.jar`, `.desktop`, `.py`, `.sh`, `.zsh`, `.bash`, `.pl`, `.rb`, `.applescript`, `.scpt`, `.workflow`, `.action`;
* on macOS, also whatever the system itself calls a Finder alias (whatever it points at), a program, an app, a script or a location file. This takes in files such as `.js` and `.php`.

Names are compared without case. Links are followed first: what counts is the file a link leads to. While the switch is off the notice is "not opened, turn on Run my programs: <path>". Other folders and documents open as usual.

With the switch on, such a path still has to meet the rules a `run` program meets about who can change it ([Programs Crescent runs](programs.md#what-a-program-must-be)): the file that declares the entry (`commands.jsonc` or `local/commands.jsonc`) and the file that is opened are owned by you or by root, and nobody else can write to them or to the folders above them. The notice says why, in the words a `run` gets: "not opened, it is not owned by you: <path>".

Apps in the system's app folders are held to less. An app (a folder ending in `.app`) opens with the switch on when it really is inside one of these:

* `/Applications`
* `/System/Applications`
* `/System/Volumes/Preboot/Cryptexes/App/System/Applications`, where Safari really lives

The app itself must be owned by you or by root, not writable by group or others, with no access list that lets someone else write to it. A folder between the app folder and the app, such as `/Applications/Utilities`, must pass the same. The app folder and the folders above it are not looked at: on a Mac the group of administrators can write `/Applications`, so an administrator of this computer can change what is there. A link to an app in these folders, from somewhere else, also needs the folders of the link to pass the `run` rules.

This is for apps only. A script, a program, a location file or a `.pkg` keeps the full rules, also inside an app folder. So does an app anywhere else.

`~/Applications` is an ordinary folder here. An app in it opens when it, your home folder and the folders above are owned by you or by root and nobody else can write to them, as they are on a Mac as it is set up. If the group or others can write `~/Applications`, the app does not open (`chmod go-w ~/Applications`).

A difference in capital letters, or a `.` in the path, changes nothing: `/applications/safari.app` is Safari. The folders of the path you wrote are checked on their own only when a part of it really is a link.

### Aliases and location files

Some files only point at something else. What they point at is what has to pass.

* A **Finder alias** to a program is held to the same rules as a symbolic link to it: the program and its folders, and the folders of the alias. The program is what is opened. An alias is followed one step: an alias to another alias is not opened (name the file it ends at), and when the alias leads to a symbolic link, the link's folders are held to the same rules. An alias whose target cannot be found, or would need a disk to be connected, is not opened. An alias to a document or a plain folder opens as before, with the switch on.
* A **`.fileloc`** is not opened: "it points at another file; name that file in the entry". Write the path of that file in `open`.
* A **`.webloc`** or **`.inetloc`** (and any other location file of macOS) opens when the address in it starts with `http:`, `https:` or `mailto:`. Any other address, `file:` included, is refused, and so is a file whose address cannot be read. To open a page, you can write its address in `open` instead.

### What the notice says

A refusal gives the reason first and the path after it: "not opened, others can write to it (chmod go-w): /opt/tools/…/bin/Tool.app". When the entry's path leads to the file by a Finder alias or a symbolic link, and the reason is about that file, the notice says what is pointed at: "not opened, it points at /opt/tools/…/bin/Tool.app and others can write to that (chmod go-w): /opt/bin/tool". A long path is cut in the middle. `crescent config check` does not look at the disk for this; the notice is where the reason shows.

A `steps` entry that opens paths has all of them looked at before its first step. If one would be refused, none of the steps runs, and the notice names that step.

The check goes by the name, the execute bit and, on macOS, what the system says the file is. It does not read what is inside a document, and it does not look at which app you have chosen to open one file with.

## steps

A list of 1 to 20 steps, run one after another. A step is:

* a string: a command id (`split.create`), an action id (`split.add_left`), or the id of another entry that is not itself `steps`;
* `{ "command": "sidebar.toggle", "optional": true }` — a failure of an optional step does not stop the chain;
* `{ "open": … }` as above;
* `{ "run": [ … ], "wait": false }` — `wait` defaults to true;
* `{ "wait_ms": 300 }` — 50 to 5,000.
* `{ "mode": "focus" }` or `{ "mode": "off" }` — turns a [mode](modes.md) on, or the one that is on off. The step fails when there is no such mode, and in safe mode.

`"optional": true` may be written on any object step. A step that names nothing is reported: `entry 3: step 2 names split.creat, which is not a command`.

A step that names an entry may name one written later in the file. It may name a `url`, `open` or `run` entry that is kept (see below). It may not name a `steps` entry, and a `steps` entry may not name itself: the step is refused with "a step cannot run another steps entry". It may not name a provider either: "a step cannot run a provider".

**How a chain runs.**

* Each step starts after the one before it, as a task of its own, so the window has settled. A command that needs longer than that (a split being made) can be followed by `{ "wait_ms": 300 }`.
* A step that names a `run` entry with `{query}`, in a chain that was given no text, stops the chain with "it needs text after its alias".
* A step that fails stops the chain. Nothing that already ran is undone. A notice names the step: "Standup stopped at step 2: split.create is not available now". A step marked `optional` that fails is skipped and the chain goes on.
* A command step fails with "is not available now" when the command is switched off in that window (the Split View command in a pinned tab, say).
* An `open` step that follows a command that made a new tab, such as `split.create`, fills that new tab instead of opening another one next to it. Written with `"in": "split"` right after `split.create`, it fails with "a split cannot be made here", because the tab is already split.
* A `run` step waits for its program unless it says `"wait": false`. A program that is not waited for is started and left alone; if it fails later, a notice says so.
* One chain runs in a window at a time. Asking for a second says "Standup is still running". A chain is stopped after 120 seconds, and so is the program it is waiting for. A chain whose window is closed or closing ends without a notice, and no later step runs.
* `notify` is `failure` (the default: a notice when the chain stops), `always` (also "Standup: done") or `never`. A request that is refused before anything starts says why whatever `notify` says.

A `steps` entry that names an entry with `{query}` needs text after its alias, as the entry does.

## Which entries are kept

`crescent config check` and the browser decide this the same way, in five steps. The same file gives the same answer every time.

1. **Each entry is read on its own.** An entry with a mistake in it (a missing or wrong field, an unknown key, a bad step, an id that breaks the rules) is ignored with one warning. It holds no id and takes no place.
2. **Ids of `url`, `open`, `run` and provider entries.** The first of them in the file holds its id. A later one with the same id is ignored as a duplicate, and the warning names the entry that holds the id. A provider holds its id like a `url` entry does, whatever it does on Return.
3. **Ids of `steps` entries.** A `steps` entry whose id a `url`, `open`, `run` or provider entry holds is ignored as a duplicate of that entry, **whichever of the two is written first**. Among `steps` entries, the first holds its id.
4. **The limit of 200.** In file order, the first 200 entries that hold an id are kept, `steps` entries and providers included. The rest are ignored, with one warning for the first of them.
5. **Steps.** A `steps` entry that is kept, and a provider whose Return action is `steps`, is good only if every step names one of Crescent's commands, or a `url`, `open` or `run` entry that is kept (inside the 200). Otherwise the entry is ignored, and the warning names the step. A step that names a `steps` entry or a provider is refused.

A `steps` entry or a provider never depends on another one, because a step may not name one. So the order they are written in cannot change which of them are kept. The order of entries that share an id, and the order that decides the limit, are the file's order.

**A limit of this rule.** A `steps` entry, or a provider with `steps`, that is ignored for its steps still counts toward the 200 entries and keeps its id. A page the limit leaves out because of it stays out, a later `steps` entry with its id is a duplicate of it, and a step that names its id is told that it is a `steps` entry. For example, with two chains that name the last two of 200 pages, written first, the chains take two of the 200 places, so those two pages are past the limit, and both chains are ignored for naming them.

## run

Your own program, with no shell. The first argument is `scripts/<name>` (a program in the config folder's `scripts/`), `{path:name}`, `~/…` or a full path. A bare name such as `gh` is refused: write the full path, or name it in `local/paths.toml`. Nothing is looked up on `PATH`.

At most 32 arguments. Each is one argument: a value is not split and not escaped. `{query}`, `{url}`, `{host}`, `{title}`, `{space}`, `{date}` and `{time}` are allowed, also after a place (`{downloads}/notes-{date}.md`, `{path:notes}/{title}`, `~/notes-{date}`). There is no shell, so nothing would expand `~`: an argument that starts with `~/` is given to the program as the full path under your home folder (`HOME`). A `~` anywhere else in an argument is plain text. An argument that is a path is checked as one: it may not contain `..`, and a place is only at its start. `{query}` needs an alias. `timeout` is a whole number of seconds from 1 to 300. `notify` is `failure` (the default), `always` or `never`.

A value may start with `-`. **`{title}`, `{query}`, `{url}` and `{host}` are text you do not control**: a page can put anything in its title. A program that passes them to a shell (`sh -c`, `osascript -e`, `eval`) is at risk; do not do that. Quote them in a script.

**What it does.**

* The entry runs only while **Run my programs** is on (Settings > Advanced > Programs) and the program meets the rules in [Programs Crescent runs](programs.md). While it is off, the entry is shown with "turn on Run my programs", and a key that names it shows a notice, "Add Page to Notes: Turn on Run my programs in Settings > Advanced".
* The arguments are filled in when the program starts, from the tab in front at that moment. An argument that is a path is checked then: it may not contain `..`.
* A program that needs `{query}` and gets no text, or `{url}` or `{host}` while the tab shows no web page, or `{title}` with no tab, does not start. The notice says what was missing: "Note: it needs the tab to show a web page".
* It is stopped after `timeout` seconds (30 if you leave it out). The notice is "Add Page to Notes: scripts/add-note exited with 1" or "… timed out". For a program that was not started it gives the reason first: "Add Page to Notes: did not run, it is not executable (chmod +x): scripts/add-note". A long path is cut in the middle.
* The program runs in your config folder with nothing on its input. What it prints is not shown in a notice.

```jsonc
// commands.jsonc
{
  "commands": [
    { "id": "user.open_split", "title": "Board in a split", "open": { "url": "https://linear.app/acme/board", "in": "split", "space": "Work" } },
    { "id": "user.standup", "title": "Standup", "steps": [ { "open": "https://linear.app/acme/standup" }, "split.create", { "command": "sidebar.toggle", "optional": true }, { "wait_ms": 300 } ] },
    { "id": "user.note", "title": "Add Page to Notes", "run": ["scripts/add-note", "{url}", "{title}"], "timeout": 10, "notify": "failure" },
  ],
}
```

Programs start on macOS and Linux for now. On other systems the entry is shown as one that cannot run. `crescent config check` is not built for Windows yet, so a Windows computer has no check; the browser there reads the entries as it does anywhere.

The note [scripts/README](../../chromium/crescent/defaults/scripts/README) that comes with Crescent says where to put a script and what it gets.

## On your other computers

With **Sync my customizations** on, an entry with `url`, with `open` and a web address, or with `steps` that only run Crescent's own commands is offered on your other computers. It waits there until you press **Add**. An entry that runs a program or opens a file stays here. See [Sync your customizations](sync-customizations.md#commands).

## Live results (providers)

A provider fills the command bar with rows as you type. You write a small program. Crescent runs it with what you typed, and shows what it prints.

```jsonc
// commands.jsonc
{
  "commands": [
    { "id": "user.issues", "title": "Issues", "aliases": ["issues"],
      "provider": { "run": ["scripts/issues", "{query}"], "min_chars": 2, "cache_seconds": 60, "max_rows": 6 },
      "open": "https://github.com/acme/app/issues/{value}" },
  ],
}
```

Type `issues`, a space, and what to look for. The first word must be the alias, exactly, in any case. A provider needs at least one alias. An alias of yours wins over a search engine's keyword with the same text.

**What the bar shows.**

* Type part of the title or the alias, and the bar finds one row, "Issues: type what to search". Return on it does nothing.
* After the alias, a space and at least `min_chars` characters, the program's rows lead the list, in the order it printed them. Crescent's own results fill the list below.
* While the program runs, one row says "Issues: searching…". Return on it does nothing. The bar never waits for your program: you can go on typing, or pick another row.
* When the program fails, takes too long or prints too much, the row says "Issues: no answer". When it was not started because a secret is missing, the row says which. It is not remembered, so the program is asked again the next time.
* When the program prints no rows, nothing is shown for it.
* Each row shows its subtitle. With no `open`, `run` or `steps`, it also shows its address, because that is what Return opens. With one of them it shows no address, even when the value is one. Return runs what the entry says for that row (below).
* With **Run my programs** off, or on a system where programs do not run, no program starts, and the entry's row says why: "Issues: turn on Run my programs". Once you have typed the alias and a space, that row leads the list, where the program's rows would be. Return on it does nothing. The same goes for any other reason the program cannot run, such as a folder this computer does not have.
* A provider with `sites` shows nothing on other pages.
* No program starts while an input method is still composing what you type.
* The rows show in the command bar itself, not in the bar of a new Split View pane and not inside `@tabs`, `@spaces` or `@actions`.

**The `provider` object.**

| Key | Default | Range |
| --- | --- | --- |
| `run` | none, required | the program, written as for a `run` entry. It may use `{query}` and nothing else, except a `{path:name}` at the start of the program. |
| `min_chars` | 1 | 0 to 20. With 0 the program runs as soon as the alias and a space are typed, with an empty query. |
| `timeout_ms` | 2000 | 200 to 10000 |
| `cache_seconds` | 30 | 0 to 3600. With 0 nothing is remembered. |
| `max_rows` | 6 | 1 to 20 |

**What Return does with a row.** Write at most one of `open`, `run` and `steps`, next to `provider` on the same entry (as in the example above), not inside it. They may use `{value}` (the row's value), `{label}` (its label) and `{query}` (what you typed). They may not use the page's `{url}`, `{host}` or `{title}`. `{value}` may not be written in the part of an address between `//` and the first `/`. A provider has no `url`: write the page as `open`. With none of the three, Return opens the row's value, so the value must be an `http` or `https` address with no user name or password.

Return runs as the same `open`, `run` or `steps` of an entry of that kind does. The sites, **Run my programs**, the places, private windows, `notify` and the notices all apply. A program that is given `{value}`, `{label}` or `{query}` gets each as one argument. If one of them starts with `/` or `~/` and would be a whole argument, it is not passed on: a placeholder may not turn an argument into a path. A value may start with `-`.

A provider that has `steps` is checked as a `steps` entry is, and a step may name only Crescent's commands or a `url`, `open` or `run` entry.

**What the program prints.** UTF-8, one row for each line (LF or CRLF):

```
label TAB value TAB subtitle
```

The subtitle is optional. A line with no TAB is a row whose value is its label. Empty lines are skipped. A line with more than two TABs is dropped. Nothing is trimmed: a label, a value and a subtitle are what the program printed, and the value reaches your address or your program exactly so. A CR is a line end only as the first half of CRLF; any other CR makes its line dropped. The program has to exit with 0.

| Limit | Value | Over it |
| --- | --- | --- |
| everything it prints | 64 KiB | the run fails |
| rows read | 50 | the rest are ignored |
| label, subtitle | 200 bytes each | the line is dropped |
| value | 2048 bytes | the line is dropped |
| characters | valid UTF-8, with none of: a control character (including TAB inside a field, and CR), U+2028, U+2029, U+061C, U+200B to U+200F, U+202A to U+202E, U+2060 to U+2064, U+2066 to U+206F, U+FEFF (nothing that is not seen, and no text-direction control). A joined emoji such as a family or a person with a laptop holds U+200D, so it is dropped. | the line is dropped |
| label or value | not empty, and not only spaces | the line is dropped |
| value, when there is no `open`, `run` or `steps` | an `http` or `https` address with `//` after the scheme, a host (a name, or an IPv6 address in brackets), an optional `:port`, no user name or password, no space | the line is dropped |

A line that is dropped does not stop the others. The program runs as you, with no shell, 150 ms after your last key, one run at a time for each provider and two in all. It is stopped when you type again, or after `timeout_ms`, and the next query does not wait for it. A stopped run still counts as one of the two while any process it started is running. A program that ignores the stop is ended 5 seconds later, so while two such runs are left, the next query waits. Rows are remembered in memory for `cache_seconds`, for the exact text you typed, and at most 32 texts for each provider. They are kept only for the entry as it is: any change to `commands.jsonc`, `local/commands.jsonc` or `local/paths.toml` makes them be asked for again. A private or guest window remembers nothing. The answer for a text longer than 4,096 bytes is never remembered. Nothing is written to disk.

**An example program.** Save it as `scripts/issues` in your config folder, and run `chmod +x scripts/issues`.

```sh
#!/bin/sh
# scripts/issues: one row for each open issue of acme/app that matches what you typed.
# A row is: label, TAB, value, TAB, subtitle. The subtitle is optional.
# Print nothing else: everything on stdout is read as rows.
set -eu
query="$1"
gh issue list --repo acme/app --state open --search "$query" --limit 10 \
  --json number,title,author \
  --jq '.[] | [.title, (.number | tostring), .author.login] | @tsv'
# If it cannot find gh, write gh's full path above.
```

**What you type after the alias goes to your program**, also in a private or guest window. That is how a provider works: the text is one argument of the program. It may start with `-`. Pass it on as an argument, as `--search "$query"` does above. Never put it into a command line that a shell reads again, or into `eval`. A row is only text: its label can say something its value does not, and the value is what opens. A query that starts with `/` or `~/`, given to the program as a whole argument, starts nothing and shows "no answer".

## Your own menus

`menus.toml` in [your config folder](config-folder.md) does three things in the command bar (Cmd+T) and in Settings > Shortcuts. It renames one of Crescent's commands. It hides one. It makes groups of your own, with the commands you pick in them. It is TOML. No page of Settings edits it. While you [sync your customizations](sync-customizations.md#rules-and-menus), Crescent writes in it what your other computers send.

The macOS menu bar at the top of the screen keeps Crescent's own names. A new title shows in the command bar and in Settings > Shortcuts only.

Every table is called `menu.<id>`. The id is the table's path, written without quotes: `[menu.work.ci]` is the id `work.ci`. A key with a dot inside quotes, `[menu."work.ci"]`, is refused.

```toml
# menus.toml
[menu.tab.archive]          # rename a command
title = "Done"

[menu.site.toggle_blocking] # hide a command
hidden = true

[menu.work]                 # a group of your own
title = "Work"
aliases = ["w"]

[menu.work.standup]         # a row in the group: one of your entries
command = "user.standup"
order = 10

[menu.work.ci]              # a group inside the group
title = "CI"

[menu.work.ci.rerun]
command = "user.board"
title = "Open the board"
```

There are three kinds of table.

* **Rename or hide a command.** The id is a command's id, as Settings > Shortcuts lists it (`tab.archive`), or the id of an entry in `commands.jsonc` (`user.jira`). `title` gives it a new name. Typing the old name still finds it. `hidden = true` takes it out of the command bar (see below). `aliases` adds up to 3 more words that find it.
* **A group.** A table with a `title` and no `command`. A group needs a title. It shows in the command bar as one row, "Work ›".
* **A row.** A table inside a group, with `command`: a command's id or the id of an entry in `commands.jsonc`. Its `title` is optional: without one, the row shows the command's own name. A row is one more place for the command. It still shows at the top of the bar unless you hide it as above.

Every table may have `hidden` and `aliases`. A group and a row may have `order`: a whole number, lower first, 0 if you leave it out. Tables with the same number keep the order they have in the file. Typing in a group filters it and does not re-order it. At the top of `@actions`, with nothing typed, your groups come first and the rows of yours that sit beside them follow, whatever their `order`.

A title is 1 to 200 bytes on one line. An alias is one word, and a table has at most 3. They follow the rules of `commands.jsonc`.

### On your other computers

With **Sync my customizations** on, your menus are the same on your computers. An entry whose command starts a program stays here, and one that came from another computer starts none. See [Sync your customizations](sync-customizations.md#rules-and-menus).

### In the command bar

Type `@actions`. Your groups come first, then Crescent's actions. Press Return or Tab on a group to go in. You can also type one of its aliases and press Tab. The bar then lists what is in the group, and what you type finds a row by its title, by the command's own name, or by the name Crescent gave the command before you renamed it.

* Backspace in an empty field goes up one level. Going up from the first group takes you back to where you were: `@actions`, or the top of the bar.
* Escape leaves the menu.
* An empty group says "Nothing in this menu yet".
* A row is listed only when the ordinary lists of that bar would offer its command: it can run here and now, and in the bar of a new split pane it is left out when a plain search there would not offer the command either. A row for a command that is switched off, or an entry that needs a page of its site, is left out until it can run.
* A row for a search entry (one with `{query}` in its address) says what to type after its name, "Search Docs: type what to search", whatever its title is.
* A row for an `open`, a `steps` or a `run` entry is a row like the others. One that cannot run now is listed with the reason after its title, and Return on it does nothing.

`hidden = true` takes a command out of the command bar's search, out of `@actions` and out of every list. It wins everywhere: a row of yours that names a hidden command is not shown either, in a group or at the top, and `crescent config check` says so (`menu.work.finish: names tab.archive, which is hidden; the row is not shown`). What it does not take away is the command itself. Its keys keep working. A `steps` entry may name it, and the step runs. For an entry in `commands.jsonc` the alias keeps working too: type the alias and a space, `doc `, and the bar finds the entry even though it is hidden. If it is a search entry, the bar then waits for what to search, and `doc what is a monad` runs it. A key bound to a hidden search entry does exactly that: it opens the bar with its alias and a space already typed. The key always reaches the entry it is bound to, even when another entry shares the alias (one of them hidden, say) or an action or a page from your history has the same name: that entry is the first row, and it is selected, while the first word in the field is still the alias the key typed. Everything else the bar finds stays below it, in its own order, and the arrow keys move the selection as they always do. Change that word and the entry stops leading. With nothing typed after the word, Return does nothing: the row says what to type. An entry with no alias has no word to type, so it is not found by its title either (a search entry always has an alias, and any other entry runs straight from its key).

In **Settings > Shortcuts** a renamed command reads "Done · Archive Tab", so you still know which command it is. A new title that is the command's own name is shown once. A hidden one says "Hidden from the command bar" before its keys, or before "Unassigned". Its keys are the same.

### Rules

* The first part of every command id (`tab`, `space`, `split`, `site`, …) and the words `user` and `crescent` belong to Crescent. Under them you may only rename or hide: `[menu.tab.archive]` renames Archive Tab, and `[menu.tab.done]` is refused with "tab.done is not a command; a group of your own cannot be called tab".
* A plain key (`title = "Work"`) is a field, and a table (`[menu.work.title]`) is a table inside `work`, whatever it is called. Nothing is guessed from the name: `[menu.user.jira]` and `[menu.user.jira.board]` are two tables, each its own. Under `user`, `tab` and the other words that belong to Crescent, a table whose full id is a command, an action or an entry is a rename or a hide, and any other table is refused on its own. A rename with nothing in it changes nothing and says nothing, in `local/menus.toml` too: an empty `[menu.tab.archive]` there leaves the shared file's rename or hide as it is. (An empty table for a group of your own is the group, with no title, and is refused.)
* A table that is wrong in any way is ignored on its own, with one warning, and so is everything under it, except under a word that belongs to Crescent, where each table is looked at by itself. Every other table still applies. A mistake in the writing of the file itself (a bracket that is not closed) is different: the file cannot be read, Settings > Advanced says which line, and Crescent keeps the last menus that read cleanly.
* At most 500 tables, 4 levels (`menu.a.b.c.d`) and 20 warnings for each file. The 500 are counted with `local/menus.toml` laid over. An id is at most 48 bytes.
* If a file changes while the command bar is open, its list is made again. The selected row stays selected, wherever it is in the list now. If it is gone, or runs something else now (also because a name in `local/paths.toml` leads elsewhere), no row is selected: Return then selects the first row and runs nothing, and the next Return runs it.
* `local/menus.toml` holds menus for this computer only. It is laid over `menus.toml`: a table there replaces the shared table with the same id as a whole, and the tables under it stay. `hidden = true` there hides a command on this computer, and `hidden = false` shows one that the shared file hides. Tables with the same `order` come like this: first those of `menus.toml` that `local/menus.toml` does not replace, in their order there; then those `local/menus.toml` writes, in its order. So a local table that replaces a shared one takes its place in the local file, not the shared one's place. Give it an `order` to put it elsewhere. A table that is there only as the path to a deeper one, such as `[menu.work.ci]` without `[menu.work]`, replaces nothing: `work` stays where it was. A file that cannot be read keeps its last good menus and leaves the other in force. The browser and `crescent config check` read both, and say which file a problem is in: a problem with a table is in the file that has the table, whichever file it needs another table from. The warning about a row that names a hidden command is in the file that has the row, and it is not said when the other file shows the command again. Every table in `local/menus.toml` is checked on its own, even one that sits under a row or under a group nobody titles.
* In safe mode the browser does not read the config folder, so there are no menus for that run, from neither file. `crescent config check` is not the browser: it always reads the folder, with or without `CRESCENT_SAFE_MODE`, so a check in safe mode still says what is wrong with `menus.toml`.
