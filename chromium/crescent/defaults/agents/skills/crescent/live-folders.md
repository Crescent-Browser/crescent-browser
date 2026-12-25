<!-- Copyright 2026 Crescent Authors. MIT License. -->
# live-folders.toml

`live-folders.toml` declares Live Folders that a program of the person's fills: a folder in the sidebar whose rows are the pages the program prints. It is TOML, and every table is called `live.<id>`. The id is the table's name: lowercase letters, digits, `_` and `-`, starting with a letter or digit, at most 48 bytes.

```toml
# live-folders.toml
[live.review]
name = "Review"
space = "Work"
run = ["scripts/prs-to-review"]
every = "10m"
max_items = 25
```

| Key | Rule |
| --- | --- |
| `name` | Needed. The folder's name when Crescent makes it, 1 to 200 bytes on one line. |
| `space` | Needed. The name of a Space in the person's Profile, as the sidebar shows it. Capital letters do not matter. |
| `profile` | Optional. One Profile's name. Without it every Profile that has the Space gets the folder. |
| `run` | Needed. The program and its arguments, a list of text, at most 32. No shell, no placeholders. The first item is `scripts/<name>`, `~/…`, `{path:name}/…` or a full path. A bare name such as `gh` is refused. A `{path:name}` that `local/paths.toml` does not have makes the folder wait, and it says for which name; it runs as soon as the name is there. |
| `every` | Optional. A number and a unit (`s`, `m`, `h`, `d`, `w`): from `5m` to `24h`. Default `30m`. |
| `max_items` | Optional. 1 to 50. Default 25. |
| `secrets` | Optional. Names of secrets the program gets, at most 16 (see [programs.md](programs.md)). |

## The program

It prints JSON, at most 256 KiB, in one of two shapes:

```json
[ { "title": "Fix the login page", "url": "https://github.com/acme/app/pull/812" } ]
{ "items": [ { "title": "Fix the login page", "url": "https://github.com/acme/app/pull/812" } ] }
```

`url` is needed: `http` or `https`, at most 2,048 bytes, no user name or password. `title` is optional. An item of another shape is left out. An empty list empties the folder. Anything that is not a list of items is a failure, and the folder keeps what it had.

**Make the program print a stable address for each item.** The folder knows an item by its address. An address that changes each run (a time, a counter, a tracking part) makes every item new every run. For pull requests that need review: `gh search prs --review-requested=@me --state=open --json title,url` prints the first shape as it is, so `scripts/prs-to-review` can be `#!/bin/sh` and that command.

## Live rows

The program's items are **live rows** in the folder, below the person's own pins, in the order printed, each with a small dot. Their menu has **Open**, **Keep as Pin** and **Remove** only. Cmd+D on a live row's page is Keep as Pin: it becomes the person's pin, syncs like any pin, and the address is not added again while the program lists it. Remove closes it in every window with no Archive entry, and it stays away while the address is listed. Cmd+W only closes the page. A live row cannot be renamed, snoozed, moved with Move To, made a Favorite or split; dragging it out of the folder works and makes it the person's. A feed folder's items are ordinary pins.

## Rules to keep

1. **A program is code that runs on its own.** Show the person the whole script, and say when it runs, before you write it into `scripts/`. Never put a secret in an argument, a script or this file; use `secrets`. See [programs.md](programs.md) for what a program must be.
2. **Never turn on Run my programs yourself.** Until it is on, nothing runs and the folder says "Not updating: Turn on Run my programs in Settings > Advanced". Tell the person where the switch is. Turning it on runs every program folder at once.
3. A table that is wrong is ignored on its own, with one warning ("live.review: every must be from 5m to 24h"), and every other table still applies. At most 50 tables.
4. Crescent makes each folder once for an id, at the top of its Space. After that the entry only fills the folder: renaming the entry's `name` does not rename a folder that exists. If the person deletes the folder or its Space, Crescent does not make it again; the Live Folders menu of the Space the entry names brings it back (the first Space of that name). Delete Space with Move leaves a plain folder in the other Space, which no longer updates; its pins are the person's and sync like other pins. A change of `run`, `space`, `profile` or `max_items` runs the entry as soon as the file is saved.
5. An entry that is taken out of the file leaves its folder where it is, not updating. A row or pin the person removes or unpins is not given back while the program still lists its address. A pin the folder made that they kept as a pin, unpinned, moved out of the folder or made a Favorite is theirs: the folder does not close it or rename it, and does not add its address again while the program keeps listing it, even after they remove their copy.
6. The items are not synced to the person's other computers or phone: each computer runs the program itself.
7. `local/live-folders.toml` is laid over this file by id, for this computer only: a table there replaces the shared one with the same id as a whole. The browser and `crescent config check` both read it.
8. Settings never writes `live-folders.toml`.

## Seeing what happened

`config-status.json` has `liveFolders`: for each folder its `id`, when it last ran (`lastRun`), when it last took an answer (`lastOk`), its `items` and `skipped` counts and a `problem` when it could not be made or run, or when the person deleted its folder ("dismissed; ..."). The program is also in `programs` with the kind `live_folder`. A folder whose program failed shows a small warning mark; its tooltip says what happened, for example "Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10." The folder's menu has **Refresh Now**.

Give the person the way back: the backup's name, as for every file.

The full manual page is `docs/manual/live-folders.md` in Crescent's source.
