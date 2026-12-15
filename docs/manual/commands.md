<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Commands

`commands.jsonc` in [your config folder](config-folder.md) adds entries to the command bar. It is JSON with `//` and `/* */` comments, and a comma after the last item. One object, one list, `"commands"`.

Each entry has an `id` that no other entry holds, a `title`, and **exactly one** of `url`, `open`, `steps` and `run`. Optional keys are `aliases`, `sites`, `timeout` (a `run` entry only) and `notify` (a `run` or a `steps` entry). An entry that is not a `run` entry and has a `timeout`, or is not a `run` or `steps` entry and has a `notify`, is refused.

All four kinds run. In the command bar a `url` entry opens its page, as any page typed in the bar does. An `open`, a `steps` and a `run` entry show up in `@actions` and are found by their title or alias like the others, with the word "Command" beside them. Return runs the entry. A key in `keybindings.toml` that names one runs it the same way. See [Keyboard shortcuts](keybindings.md#your-own-commands). `crescent config check` reads and checks all four kinds.

An entry that cannot run yet is shown with the reason after its title, for example "Standup: turn on Run my programs" or "Notes: choose a folder for `notes` on this computer". Return on it does nothing. A private or guest window does not offer an entry that uses `{url}`, `{host}` or `{title}`.

Your ids start with `user.`. An id that starts with `crescent.` is only for changing an entry Crescent ships. Settings never writes this file.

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
* `{ "path" }` opens a file or folder with the system's app. The path is `{path:name}`, `{path:name}/sub`, `{home}`, `{downloads}`, `{documents}`, `{desktop}`, `~/…` or a full path. `..` is never allowed. A path takes no `in` and no `space`.

A `{path:name}` that `local/paths.toml` does not have is kept. The entry waits, and `crescent config check` says to choose that folder on this computer. A full path works here and is marked as this computer only.

**What it does.**

* A page opens as `in` says. Without `in`, Return in the command bar behaves as for any page: Cmd+Return opens a background tab, Cmd+Shift+Return a new tab in front, Shift+Return a split. A key opens a new tab. A written `in` wins over those keys. `split` is refused with "a split cannot be made here: the tab is pinned or already split" when the tab in front cannot be split.
* With `space`, the window shows that Space first, and the page opens in it. When no Space has that name, nothing opens and a notice says "this Profile has no Space named Work".
* A path is opened with the app the system chooses for it. A path that is not there says "<path> is not there".

## steps

A list of 1 to 20 steps, run one after another. A step is:

* a string: a command id (`split.create`), an action id (`split.add_left`), or the id of another entry that is not itself `steps`;
* `{ "command": "sidebar.toggle", "optional": true }` — a failure of an optional step does not stop the chain;
* `{ "open": … }` as above;
* `{ "run": [ … ], "wait": false }` — `wait` defaults to true;
* `{ "wait_ms": 300 }` — 50 to 5,000.

A step `{ "mode": … }` is refused for now with "mode steps come in a later version": the entry is ignored and `crescent config check` names the step.

`"optional": true` may be written on any object step. A step that names nothing is reported: `entry 3: step 2 names split.creat, which is not a command`.

A step that names an entry may name one written later in the file. It may name a `url`, `open` or `run` entry that is kept (see below). It may not name a `steps` entry, and a `steps` entry may not name itself: the step is refused with "a step cannot run another steps entry".

**How a chain runs.**

* Each step starts after the one before it, as a task of its own, so the window has settled. A command that needs longer than that (a split being made) can be followed by `{ "wait_ms": 300 }`.
* A step that fails stops the chain. Nothing that already ran is undone. A notice names the step: "Standup stopped at step 2: split.create is not available now". A step marked `optional` that fails is skipped and the chain goes on.
* A command step fails with "is not available now" when the command is switched off in that window (the Split View command in a pinned tab, say).
* An `open` step that follows a command that made a new tab, such as `split.create`, fills that new tab instead of opening another one next to it. Written with `"in": "split"` right after `split.create`, it fails with "a split cannot be made here", because the tab is already split.
* A `run` step waits for its program unless it says `"wait": false`. A program that is not waited for is started and left alone; if it fails later, a notice says so.
* One chain runs in a window at a time. Asking for a second says "Standup is still running". A chain is stopped after 120 seconds, and so is the program it is waiting for. A chain whose window is closed ends without a notice.
* `notify` is `failure` (the default: a notice when the chain stops), `always` (also "Standup: done") or `never`. A request that is refused before anything starts says why whatever `notify` says.

A `steps` entry that names an entry with `{query}` needs text after its alias, as the entry does.

## Which entries are kept

`crescent config check` and the browser decide this the same way, in five steps. The same file gives the same answer every time.

1. **Each entry is read on its own.** An entry with a mistake in it (a missing or wrong field, an unknown key, a bad step, an id that breaks the rules) is ignored with one warning. It holds no id and takes no place.
2. **Ids of `url`, `open` and `run` entries.** The first of them in the file holds its id. A later one with the same id is ignored as a duplicate, and the warning names the entry that holds the id.
3. **Ids of `steps` entries.** A `steps` entry whose id a `url`, `open` or `run` entry holds is ignored as a duplicate of that entry, **whichever of the two is written first**. Among `steps` entries, the first holds its id.
4. **The limit of 200.** In file order, the first 200 entries that hold an id are kept, `steps` entries included. The rest are ignored, with one warning for the first of them.
5. **Steps.** A `steps` entry that is kept is good only if every step names one of Crescent's commands, or a `url`, `open` or `run` entry that is kept (inside the 200). Otherwise the entry is ignored, and the warning names the step.

A `steps` entry never depends on another `steps` entry, because a step may not name one. So the order `steps` entries are written in cannot change which of them are kept. The order of entries that share an id, and the order that decides the limit, are the file's order.

**A limit of this rule.** A `steps` entry that is ignored for its steps still counts toward the 200 entries and keeps its id. A page the limit leaves out because of it stays out, a later `steps` entry with its id is a duplicate of it, and a step that names its id is told that it is a `steps` entry. For example, with two chains that name the last two of 200 pages, written first, the chains take two of the 200 places, so those two pages are past the limit, and both chains are ignored for naming them.

## run

Your own program, with no shell. The first argument is `scripts/<name>` (a program in the config folder's `scripts/`), `{path:name}`, `~/…` or a full path. A bare name such as `gh` is refused: write the full path, or name it in `local/paths.toml`. Nothing is looked up on `PATH`.

At most 32 arguments. Each is one argument: a value is not split and not escaped. `{query}`, `{url}`, `{host}`, `{title}`, `{space}`, `{date}` and `{time}` are allowed, also after a place (`{downloads}/notes-{date}.md`, `{path:notes}/{title}`, `~/notes-{date}`). An argument that is a path is checked as one: it may not contain `..`, and a place is only at its start. `{query}` needs an alias. `timeout` is a whole number of seconds from 1 to 300. `notify` is `failure` (the default), `always` or `never`.

A value may start with `-`. **`{title}`, `{query}`, `{url}` and `{host}` are text you do not control**: a page can put anything in its title. A program that passes them to a shell (`sh -c`, `osascript -e`, `eval`) is at risk; do not do that. Quote them in a script.

**What it does.**

* The entry runs only while **Run my programs** is on (Settings > Advanced > Programs) and the program meets the rules in [Programs Crescent runs](programs.md). While it is off, the entry is shown with "turn on Run my programs", and a key that names it shows a notice, "Add Page to Notes: Turn on Run my programs in Settings > Advanced".
* The arguments are filled in when the program starts, from the tab in front at that moment. An argument that is a path is checked then: it may not contain `..`.
* A program that needs `{query}` and gets no text, or `{url}` or `{host}` while the tab shows no web page, or `{title}` with no tab, does not start. The notice says what was missing: "Note: it needs the tab to show a web page".
* It is stopped after `timeout` seconds (30 if you leave it out). The notice is "Add Page to Notes: scripts/add-note exited with 1", "… timed out", or "… did not run: <why>".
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

## Your own menus

`menus.toml` in [your config folder](config-folder.md) does three things in the command bar (Cmd+T) and in Settings > Shortcuts. It renames one of Crescent's commands. It hides one. It makes groups of your own, with the commands you pick in them. It is TOML. Settings never writes it.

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
command = "user.jira"
title = "Open the board"
```

There are three kinds of table.

* **Rename or hide a command.** The id is a command's id, as Settings > Shortcuts lists it (`tab.archive`), or the id of an entry in `commands.jsonc` (`user.jira`). `title` gives it a new name. Typing the old name still finds it. `hidden = true` takes it out of the command bar (see below). `aliases` adds up to 3 more words that find it.
* **A group.** A table with a `title` and no `command`. A group needs a title. It shows in the command bar as one row, "Work ›".
* **A row.** A table inside a group, with `command`: a command's id or the id of an entry in `commands.jsonc`. Its `title` is optional: without one, the row shows the command's own name. A row is one more place for the command. It still shows at the top of the bar unless you hide it as above.

Every table may have `hidden` and `aliases`. A group and a row may have `order`: a whole number, lower first, 0 if you leave it out. Tables with the same number keep the order they have in the file. Typing in a group filters it and does not re-order it. At the top of `@actions`, with nothing typed, your groups come first and the rows of yours that sit beside them follow, whatever their `order`.

A title is 1 to 200 bytes on one line. An alias is one word, and a table has at most 3. They follow the rules of `commands.jsonc`.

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
* At most 500 tables, 4 levels (`menu.a.b.c.d`) and 20 warnings. An id is at most 48 bytes.
* The browser reads `menus.toml` and not `local/menus.toml` yet. `crescent config check` reads both, and says which file a problem is in: a problem with a table is in the file that has the table, whichever file it needs another table from. The warning about a row that names a hidden command is in the file that has the row, and it is not said when the other file shows the command again. Every table in `local/menus.toml` is checked on its own, even one that sits under a row or under a group nobody titles.
* In safe mode the browser does not read the config folder, so there are no menus for that run. `crescent config check` is not the browser: it always reads the folder, with or without `CRESCENT_SAFE_MODE`, so a check in safe mode still says what is wrong with `menus.toml`.
