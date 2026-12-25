<!-- Copyright 2026 Crescent Authors. MIT License. -->
# commands.jsonc

`commands.jsonc` adds your own entries to the command bar. It is JSON with two extras: `//` and `/* */` comments, and a comma after the last item. It is one `{ }` object with one list, `"commands"`.

```jsonc
// commands.jsonc
{
  "commands": [
    // Opens a page.
    { "id": "user.board", "title": "Jira Board", "url": "https://jira.example.com/board", "aliases": ["board"] },

    // A template: what you type after the alias fills {query}.
    { "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] },

    // Uses the current page, and is offered only on these sites.
    { "id": "user.archive", "title": "Open in the Web Archive", "url": "https://web.archive.org/web/{url}", "sites": ["example.com"] },
  ],
}
```

## The keys of an entry

| Key | What it is |
| --- | --- |
| `id` | Required. Lowercase words joined by dots (letters, digits and `_`), held by one entry only (see "Which entries are kept" below), and starting with `user.` (an id that starts any other way is refused). Up to 64 bytes. |
| `title` | Required. What the command bar shows. Up to 200 bytes. |
| `url` | One of five actions. The page to open: it must start with `https://` or `http://`, be at most 2048 bytes, and write a space as `%20`. An entry has exactly one of `url`, `open`, `steps`, `run` and `provider`; a `provider` may add one of `open`, `steps` or `run` next to it, as what Return does with a row. The fifth, `provider`, is live results (see "provider" below). |
| `aliases` | Optional. Up to 3 one-word names (up to 40 bytes each, none starting with `@`). Typing one finds the entry. |
| `secrets` | Optional, only on an entry that runs a program. Names of secrets its programs get, at most 16 (see [programs.md](programs.md)). `{secret:NAME}` is refused in this file. |
| `sites` | Optional. Up to 10 domains. The entry is offered only while the page is on one of them or a subdomain, and is checked again when it runs, from a row, a key or a step ("it is only offered on its own sites, and this page is not one of them"). A chain's own `sites` are looked at once, when it starts. |

## Placeholders in the URL

* `{query}`: what is typed after the alias. The entry needs an alias, and does nothing without text after it.
* `{url}`: the current page's address, without its user name, password and the part after `#`. The entry is offered only on a web page.
* `{host}`: the current page's host. The same.

Anything else in braces, or a stray brace, refuses the entry. The scheme and the host are written literally in the URL: a placeholder can fill only the path, the query or the part after `#`, so an entry always opens the site it names.

An entry that is wrong in any way is ignored on its own and listed by `crescent config check` as "entry 3: ...". No page of Settings edits an entry, but Crescent writes in this file when the person adds, changes or removes a command that came from another computer or from a shared file: read it again before you edit it. The shipped file's own entries (ids that start with `crescent.`) are not yours to copy.

## Which entries are kept

Five steps, in this order. The answer is the same every time, and it does not depend on the order `steps` entries are written in.

1. Each entry is read on its own. An entry with any mistake is ignored with one warning, and it holds no id and takes no place.
2. Among `url`, `open`, `run` and `provider` entries, the first one in the file holds its id; a later one with that id is a duplicate, and the warning names the holder.
3. A `steps` entry whose id a `url`, `open`, `run` or `provider` entry holds is a duplicate of it, whichever is written first. Among `steps` entries, the first holds its id.
4. At most 200 entries are used: the first 200 that hold an id, in file order, `steps` entries included. The rest are ignored with one warning.
5. A `steps` entry, and a `provider` whose Return action is `steps`, is kept only if every step names a registry command or a kept `url`, `open` or `run` entry. A step that names a `steps` entry, a `provider`, or the entry itself, is refused ("a step cannot run another steps entry", "which is a provider; a step cannot run a provider"). A step may name an entry written later.

Limit: a `steps` entry that is ignored for its steps still counts toward the 200 and keeps its id. Do not tell the person that an ignored `steps` entry frees its place for the entries after it.

## open, steps and run

`crescent config check` checks all five kinds. The command bar and a key run `url`, `open`, `steps` and `run`; a `provider` runs only after its alias in the bar (below). An `open`, a `steps` and a `run` entry show in `@actions` with the word "Command", and are found by their title or alias.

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

* `open` is a url string, or `{ "url", "in", "space" }`, or `{ "path" }`. `in` is `tab` (the default), `background`, `split` or `window`. `path` is `{path:name}`, `{home}`, `{downloads}`, `{documents}`, `{desktop}`, `~/…` or a full path. Never `..`. A path takes no `in` or `space`. A path that would start a program (a `.app`, `.pkg`, `.mpkg`, `.workflow` or `.action` folder; a file with an execute bit; a `.command`, `.tool`, `.terminal`, `.pkg`, `.mpkg`, `.webloc`, `.fileloc`, `.inetloc`, `.jar`, `.desktop`, `.py`, `.sh`, `.zsh`, `.bash`, `.pl`, `.rb`, `.applescript`, `.scpt`, `.workflow` or `.action` file; on macOS also a Finder alias and anything the system calls a program, a script or a location file; links followed) opens only while **Run my programs** is on and in a normal window: "not opened, turn on Run my programs: <path>". With the switch on, `commands.jsonc`, the file and their folders must be writable by the person and root alone, as for `run`: "not opened, <why>: <path>". An app (`.app`) inside `/Applications` or `/System/Applications` (Safari too) is different: only the app, and folders such as `Utilities` between, are checked, so it opens. A script, program or `.pkg` there keeps the full rules, and so does anything in `~/Applications` (which passes on a Mac as it is set up). A Finder alias to a program is checked for the program it points at, and one that leads nowhere is refused. A `.fileloc` is always refused: write the path of the file it points at. A `.webloc` or `.inetloc` opens only when it holds an `http`, `https` or `mailto` address. A chain with such a path that would be refused does not start at all. Do not point `path` at a program, a script, an alias or a location file to get round `run`.
* `steps` is 1 to 20 steps. A string is a command id (`split.create`), an action id (`split.add_left`) or another entry that is not itself steps. An object is `{ "command", "optional" }`, `{ "open" }`, `{ "run", "wait" }`, `{ "wait_ms" }` (50 to 5000) or `{ "mode" }` (a mode's name, which turns it on, or `"off"`; see [modes.md](modes.md)).
* `run` is a list of at most 32 arguments. The program is `scripts/<name>`, `{path:name}`, `~/…` or a full path. A bare name such as `gh` is refused: write the full path, or name it in `local/paths.toml`. There is no shell: an argument that starts with `~/` is given to the program as the full path, and a `~` anywhere else is plain text. `timeout` (a `run` entry only) is seconds from 1 to 300. `notify` (a `run` or `steps` entry) is `failure` (the default), `always` or `never`.
* `{query}` in an `open` or a `run` still needs an alias. `{title}` is allowed in `open` and `run`, not in a `url`.
* **What each kind does.** `open` opens the page as `in` says (a written `in` wins over Cmd and Shift in the bar), after showing the Space `space` names ("this Profile has no Space named Work" when there is none), or opens the path with the system's app. `steps` runs its steps one after another, each as a task of its own, and stops at the first one that fails: nothing already done is undone, and a notice says "Standup stopped at step 2: split.create is not available now". An `optional` step that fails does not stop it. `{ "run", "wait": false }` starts a program and does not wait. One chain runs in a window at a time ("Standup is still running"), and a chain is stopped after 120 seconds. An `open` step right after a command that makes a new tab (`split.create`) fills that tab; `"in": "split"` right after it fails, because the tab is already split. Add `{ "wait_ms": 300 }` when a command needs longer to settle. `run` starts the program with the arguments filled from the tab in front at that moment, and stops it after `timeout` seconds (30 if left out). `notify` says when to tell the person: `failure` (the default), `always` or `never`; a request that is refused before it starts always says why.
* A program starts only while **Run my programs** is on. It is the person's switch: never turn it on yourself ([programs.md](programs.md)). While it is off the entry shows "turn on Run my programs" in the bar.
* `{query}`, `{url}`, `{host}` and `{title}` are text the person does not control (a page's title can be anything). Each is one argument, but a script that gives it to a shell (`sh -c`, `osascript -e`, `eval`) is at risk: quote `"$1"`. Show the person the whole script before you write it into `scripts/`.
* A private or guest window does not offer a `run` entry whose arguments use `{url}`, `{host}` or `{title}`, or a chain with such a `run` step or with a step that names such an entry; nothing of that chain runs. `url` and `open` entries, and the `open` steps of a chain, work there as in a normal window, whatever they use.
* `local/commands.jsonc` is a second file of the same shape, for this computer only. An entry there replaces the shared one with the same id as a whole, so look in both files for what an id does here.
* A `{path:name}` that `local/paths.toml` does not define is kept, and the check says to choose that folder on this computer. Define the name there first.
* Programs start on macOS and Linux for now. `crescent config check` is not built for Windows, so there is no check there; do not write a `run` entry for a Windows person and say it will start.

To give an entry a key, add a line to `keybindings.toml` that names the entry's id; see [keybindings.md](keybindings.md). A key runs a `url`, `open`, `steps` or `run` entry the same way the bar does; with no bar to show a refusal, a notice says why it did not run. A key for a `provider` is read and does nothing, and the check says "is a provider, which runs only after its alias in the command bar".

While the person has **Sync my customizations** on (Settings > Account), an entry you add or change here is offered on their other computers, where it waits until they press **Add** or **Change** in Settings. One you take out is asked about here first. Only `url`, `open` with a web address, and `steps` of Crescent's own commands sync; one with `run`, `provider`, a path, a mode, or a step that names another entry stays here. `config-status.json` says so under `entrySync`: `cmd.user.docs` with a `reason`, and in `arrived` the ones that wait here. Never write a command into the file because it is in `arrived`: that is the person's to decide, in Crescent's own window.

## provider: live results

A `provider` entry is for rows that the person's own program prints while they type. It runs only after its alias in the command bar: never from a key or a `menus.toml` row. It needs **Run my programs** on ([programs.md](programs.md)).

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

* An alias is required. The person types the alias, a space and what to look for.
* `provider.run` is written like a `run` entry's list, and it may use `{query}` and nothing else. `min_chars` is 0 to 20 (default 1), `timeout_ms` 200 to 10000 (2000), `cache_seconds` 0 to 3600 (30; 0 remembers nothing), `max_rows` 1 to 20 (6).
* What Return does with a row is at most one of `open`, `run` and `steps`, written next to `provider` on the same entry (not inside it), with `{value}`, `{label}` and `{query}` and not the page's `{url}`, `{host}` or `{title}`. With none of them, Return opens the row's value, which must be an `http` or `https` address with no user name or password. A provider has no `url`.
* The program prints one row for each line: label, TAB, value, TAB, subtitle (the subtitle is optional; a line with no TAB is a label that is also the value). At most 64 KiB, 50 rows, a label or a subtitle of 200 bytes and a value of 2048 bytes. A line that breaks a rule is dropped, and the others stay.
* What the person types after the alias goes to their program, as one argument, also in a private window. Tell them so, and tell them to pass it on as an argument and never put it into a command line that a shell reads again.
* In the bar: the program starts 150 ms after the last key. Until it answers, one row says "Issues: searching…". A failure or a time limit says "Issues: no answer". Its rows lead the list, in the program's order, and show their address only when the entry has no `open`, `run` or `steps`. While the program cannot run, the entry's own row leads once the alias and a space are typed, and says why. Rows are remembered in memory for `cache_seconds`; a change of `commands.jsonc`, `local/commands.jsonc` or `local/paths.toml` forgets them.
* Return runs the entry's `open`, `run` or `steps` with the row, under the same rules as any entry. A value or query that starts with `/` or `~/` is not passed to a program as a whole argument.
* To check what a provider did, read its entry in the `programs` list of `config-status.json` (kind `provider`).

The full manual page, with the example program, is `docs/manual/commands.md` in Crescent's source.
