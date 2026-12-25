<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Programs that Crescent runs

Some entries in the config files will name a program of the person's: a command that runs something, a search provider, a Live Folder, a widget. **So far three things use the switch**: commands (a `run` entry of `commands.jsonc`, a `run` step of a `steps` entry, a `provider`'s program, and an `open` path that would start a program; [commands.md](commands.md)), Live Folders filled by a program ([live-folders.md](live-folders.md)) and pages (`script` sections, and `quotes` filled by a script; [pages.md](pages.md)). Widget programs are only checked, not run: do not write one that you say will run.

This page is for what you may tell the person, and what you must never do.

## The switch

**Run my programs** is in Settings > Advanced, under Programs. It is off. While it is off no program starts, and Crescent says "Turn on Run my programs in Settings > Advanced".

* **Never turn it on yourself.** It is a setting of the browser, not a line in a file. Do not edit Crescent's preferences or `Local State` to set it, and do not look for a file that does. Tell the person where the switch is, and let them decide.
* Hooks are not affected by it. They have their own rules ([hooks.md](hooks.md)).
* Programs run on macOS and Linux for now.

## What a program must be

When the switch is on, a program starts only when:

* the file that names it (`commands.jsonc`, `live-folders.toml`, `layout.toml`, `downloads.toml`, or the same file in `local/`; for a page its `page.toml`) is owned by the person or by root and cannot be written by anyone else, nor can the folders above it. Otherwise nothing in that file runs;
* it is named in full: `scripts/<name>`, `~/...`, a place from `local/paths.toml` (`{path:name}`), or a full path. A bare name such as `python3` is refused. It is never looked up on `PATH`;
* it is owned by the person or by root, is executable, is not writable by anyone else (nor the folders above it), and is a script that starts with `#!` or a compiled program (a binary needs no `#!`; a text file without one is refused). In `scripts/`, a name that starts with a dot or ends in `~`, `.bak`, `.swp` or `.disabled` is skipped.

It runs with no shell, each argument as its own text, in the config folder, with nothing on its input, with `CRESCENT_KIND` (`command`, `provider`, `live_folder`, `page` or `widget`). At most 32 arguments, each at most 4,096 bytes. It is stopped when its time is up (TERM to its whole group, then KILL five seconds later, so what it started and left running goes too) and when Crescent quits (TERM at once, and KILL at the last step of the shutdown: do not count on any time to clean up).

**A program is code that runs on its own: show the person the whole script, and say when it would run, before you write it into `scripts/`.** Never put a secret in an argument, a script or a config file.

**Secrets.** A program that needs a token gets it by name: `secrets = ["GIT_TOKEN"]` on its entry (`"secrets": ["GIT_TOKEN"]` in `commands.jsonc`), at most 16 names of `A-Z`, `0-9` and `_`. That run has the value in its environment as `CRESCENT_SECRET_GIT_TOKEN`. The person adds it in **Settings > Advanced > Secrets**; nothing else can. Never ask for the value, never read or print it, and do not write a script that prints it. If a name is not set, the program does not start and the entry says which.

## Limits

| Kind | Time | Output kept | At once |
| --- | --- | --- | --- |
| Command | 30 seconds (1 to 300) | the last 64 KiB | 4, and 16 more wait |
| Provider | 2 seconds (200 ms to 10 s) | the first 64 KiB | 1 for each provider, 2 in all |
| Live Folder | 30 seconds | the first 256 KiB | 1, and 64 refreshes can wait |
| Page | 30 seconds | the first 64 KiB | 2, and 48 more wait |
| Widget | 10 seconds | the first 8 KiB | 2 |

A provider, Live Folder, page or widget program that prints more than it keeps fails with "printed more than 64 KiB" (256 for a Live Folder, 8 for a widget).

## Seeing what happened

`config-status.json` has a `programs` list once an entry names a program (a Live Folder's is there with the kind `live_folder`; `liveFolders` says how each folder did): its kind, id, file and program, why it is skipped, and how it last ended. It is left out when nothing is declared. `crescent config check` does not run or look at programs.

The full manual page is `docs/manual/programs.md` in Crescent's source.
