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
| `url` | One of four actions. The page to open: it must start with `https://` or `http://`, be at most 2048 bytes, and write a space as `%20`. An entry has exactly one of `url`, `open`, `steps` and `run`. |
| `aliases` | Optional. Up to 3 one-word names (up to 40 bytes each, none starting with `@`). Typing one finds the entry. |
| `sites` | Optional. Up to 10 domains. The entry is offered only while the page is on one of them or a subdomain. |

## Placeholders in the URL

* `{query}`: what is typed after the alias. The entry needs an alias, and does nothing without text after it.
* `{url}`: the current page's address, without its user name, password and the part after `#`. The entry is offered only on a web page.
* `{host}`: the current page's host. The same.

Anything else in braces, or a stray brace, refuses the entry. The scheme and the host are written literally in the URL: a placeholder can fill only the path, the query or the part after `#`, so an entry always opens the site it names.

An entry that is wrong in any way is ignored on its own and listed by `crescent config check` as "entry 3: ...". Settings never writes this file, and the shipped file's own entries (ids that start with `crescent.`) are not yours to copy.

## Which entries are kept

Five steps, in this order. The answer is the same every time, and it does not depend on the order `steps` entries are written in.

1. Each entry is read on its own. An entry with any mistake is ignored with one warning, and it holds no id and takes no place.
2. Among `url`, `open` and `run` entries, the first one in the file holds its id; a later one with that id is a duplicate, and the warning names the holder.
3. A `steps` entry whose id a `url`, `open` or `run` entry holds is a duplicate of it, whichever is written first. Among `steps` entries, the first holds its id.
4. At most 200 entries are used: the first 200 that hold an id, in file order, `steps` entries included. The rest are ignored with one warning.
5. A `steps` entry is kept only if every step names a registry command or a kept `url`, `open` or `run` entry. A step that names a `steps` entry, or the entry itself, is refused ("a step cannot run another steps entry"). A step may name an entry written later.

Limit: a `steps` entry that is ignored for its steps still counts toward the 200 and keeps its id. Do not tell the person that an ignored `steps` entry frees its place for the entries after it.

## open, steps and run

All four kinds run. `crescent config check` checks them, and the command bar and a key run them. An `open`, a `steps` and a `run` entry show in `@actions` with the word "Command", and are found by their title or alias.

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

* `open` is a url string, or `{ "url", "in", "space" }`, or `{ "path" }`. `in` is `tab` (the default), `background`, `split` or `window`. `path` is `{path:name}`, `{home}`, `{downloads}`, `{documents}`, `{desktop}`, `~/…` or a full path. Never `..`. A path takes no `in` or `space`.
* `steps` is 1 to 20 steps. A string is a command id (`split.create`), an action id (`split.add_left`) or another entry that is not itself steps. An object is `{ "command", "optional" }`, `{ "open" }`, `{ "run", "wait" }` or `{ "wait_ms" }` (50 to 5000). A `{ "mode" }` step is refused for now ("mode steps come in a later version"): do not write one.
* `run` is a list of at most 32 arguments. The program is `scripts/<name>`, `{path:name}`, `~/…` or a full path. A bare name such as `gh` is refused: write the full path, or name it in `local/paths.toml`. `timeout` (a `run` entry only) is seconds from 1 to 300. `notify` (a `run` or `steps` entry) is `failure` (the default), `always` or `never`.
* `{query}` in an `open` or a `run` still needs an alias. `{title}` is allowed in `open` and `run`, not in a `url`.
* **What each kind does.** `open` opens the page as `in` says (a written `in` wins over Cmd and Shift in the bar), after showing the Space `space` names ("this Profile has no Space named Work" when there is none), or opens the path with the system's app. `steps` runs its steps one after another, each as a task of its own, and stops at the first one that fails: nothing already done is undone, and a notice says "Standup stopped at step 2: split.create is not available now". An `optional` step that fails does not stop it. `{ "run", "wait": false }` starts a program and does not wait. One chain runs in a window at a time ("Standup is still running"), and a chain is stopped after 120 seconds. An `open` step right after a command that makes a new tab (`split.create`) fills that tab; `"in": "split"` right after it fails, because the tab is already split. Add `{ "wait_ms": 300 }` when a command needs longer to settle. `run` starts the program with the arguments filled from the tab in front at that moment, and stops it after `timeout` seconds (30 if left out). `notify` says when to tell the person: `failure` (the default), `always` or `never`; a request that is refused before it starts always says why.
* A program starts only while **Run my programs** is on. It is the person's switch: never turn it on yourself ([programs.md](programs.md)). While it is off the entry shows "turn on Run my programs" in the bar.
* `{query}`, `{url}`, `{host}` and `{title}` are text the person does not control (a page's title can be anything). Each is one argument, but a script that gives it to a shell (`sh -c`, `osascript -e`, `eval`) is at risk: quote `"$1"`. Show the person the whole script before you write it into `scripts/`.
* A private or guest window does not offer an entry that uses `{url}`, `{host}` or `{title}`, or a step that does.
* A `{path:name}` that `local/paths.toml` does not define is kept, and the check says to choose that folder on this computer. Define the name there first.
* Programs start on macOS and Linux for now. `crescent config check` is not built for Windows, so there is no check there; do not write a `run` entry for a Windows person and say it will start.

To give an entry a key, add a line to `keybindings.toml` that names the entry's id; see [keybindings.md](keybindings.md). A key runs an entry of any kind the same way the bar does; with no bar to show a refusal, a notice says why it did not run.

The full manual page is `docs/manual/commands.md` in Crescent's source.
