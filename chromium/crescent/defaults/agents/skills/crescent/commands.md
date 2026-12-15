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
| `url` | One of four actions, and the one the browser runs today. The page to open: it must start with `https://` or `http://`, be at most 2048 bytes, and write a space as `%20`. An entry has exactly one of `url`, `open`, `steps` and `run`. |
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

`crescent config check` accepts these. The running browser does not run them yet, and the command bar does not offer them: Return still only opens a `url` entry, and an `open`, `steps` or `run` entry's title and aliases find nothing there. Do not tell the person that an `open`, `steps` or `run` entry already works in the command bar or from a key.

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
* A `{path:name}` that `local/paths.toml` does not define is kept, and the check says to choose that folder on this computer. Define the name there first.
* No version starts a program yet. `crescent config check` is not built for Windows, so there is no check there; do not write a `run` entry for a Windows person and say it will start.

To give an entry a key, add a line to `keybindings.toml` that names the entry's id; see [keybindings.md](keybindings.md). A key for a `url` entry opens the page. A key for `open`, `steps` or `run` is read, does nothing yet, and the check says "is not a url entry".

The full manual page is `docs/manual/commands.md` in Crescent's source.
