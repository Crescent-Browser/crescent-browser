<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Programs Crescent runs

Some entries in your config files can name a program of yours: a command that runs something, a search provider, a Live Folder, a widget. This page is about the one switch that lets any of them run, and the rules every program must meet first.

**Four things use this: commands, Live Folders filled by a program, widgets in the sidebar and your pages (`script` sections, and `quotes` sections filled by a script).** A command uses it for a `run` entry of `commands.jsonc`, a `run` step of a `steps` entry ([Commands](commands.md#run)), a `provider`'s program ([Live results](commands.md#live-results-providers)) and an `open` path that starts a program ([which paths](commands.md#a-path-that-starts-a-program)). A Live Folder uses it when a program fills it ([Live Folders](live-folders.md)). A page runs its programs while it is shown ([pages](pages.md)). A widget runs its program at its interval while a window shows the sidebar ([Widgets](widgets.md)).

## Run my programs

**Settings > Advanced > Programs > Run my programs** is off. While it is off, no program starts and Crescent says "Turn on Run my programs in Settings > Advanced". It is a setting of this computer's browser, not a line in a file, so an editor, a script or an assistant cannot turn it on by changing a file in the config folder. Your hooks are not affected by it; they have their own rules ([Hooks](config-folder.md#hooks)).

Programs run on macOS and Linux for now.

## What a program must be

A program starts only if all of these hold:

* The file that names it (`commands.jsonc`, `live-folders.toml`, `layout.toml`, `downloads.toml`, or the same file in `local/`; for a page its `page.toml`) is owned by you or by root, and nobody else can write to it or to the folders above it. If anyone else can, nothing in that file runs, and `config-status.json` says so, for example "commands.jsonc can be changed by other users of this computer, so its programs do not run".
* The program is written in full: `scripts/<name>`, `~/...`, a place (`{path:name}`, see [local/paths.toml](config-folder.md#localpathstoml)) or a full path. A bare name such as `python3` is never looked up on `PATH`; write the full path, or name it in `local/paths.toml`.
* It is owned by you or by root, you can run it, nobody else can write to it or to the folders above it, and it is a script that starts with `#!` or a compiled program. A compiled program (a macOS or Linux binary) does not need `#!`; a text file without it is never handed to a shell. A file in `scripts/` whose name starts with a dot, or ends in `~`, `.bak`, `.swp` or `.disabled`, is skipped. A link (also one to a folder above the program, such as `scripts/` itself) is run as the file it really is, the one Crescent looked at, and that file must meet the same rules.

Crescent looks again just before each start, so a file you fix or break takes effect the next time the program is asked to run.

An `open` path of `commands.jsonc` that would start a program is held to the switch and to the rules above about who can change the file that names it, the file itself and the folders above it. An app in an app folder such as `/Applications` is checked without the folders above that one ([which paths](commands.md#a-path-that-starts-a-program)). A Finder alias is checked for what it points at, and a location file may only name a web page or a mail address ([aliases and location files](commands.md#aliases-and-location-files)).

## How a program runs

* Directly, with no shell. Each argument is its own text, byte for byte. Never paste an argument into `sh -c`.
* In the config folder, with nothing on its input, in a process group of its own.
* With a small environment (`HOME`, `PATH`, `LANG` and a few more), `CRESCENT_CONFIG_DIR`, `CRESCENT_KIND` (`command`, `provider`, `live_folder`, `page` or `widget`) and `CRESCENT_ID` (the entry's id; for a page `<page>/<section id>`).
* With `CRESCENT_SECRET_<NAME>` for each name in the entry's `secrets`, and for no other ([Secrets](secrets.md)). If one is not set or cannot be read, the program does not start and the entry says why.
* At most 32 arguments (the program counts as one), each at most 4,096 bytes.
* When its time is up, Crescent sends TERM to its process group, then KILL five seconds later. If the program ends at TERM but left something running that ignores TERM, that is killed at the same moment: the group is not let go before then. The same when it prints too much or you cancel it.
* When Crescent quits, it sends TERM to every program that is running, and the ones that wait never start. A program that ended at that TERM but left something running is not taken for one that ended by itself: its group is kept, and whatever ignores TERM is killed. A closing browser runs no timers, so the KILL does not wait for five seconds: it goes out at the last step of the shutdown, right after the TERM, and the programs are reaped there. **Do not count on any time to clean up when Crescent quits.**
* If Crescent cannot read how a program ended (its process was collected by someone else), the run is shown as "the program's end could not be read" and its place is given back; Crescent sends no signal to it afterwards.
* The switch is looked at once more at the last moment before a program starts. If you turn it off while Crescent is checking a program's files, that program does not start.
* **On macOS a program has none of Crescent's permissions.** One that reads a file in Downloads, Documents or Desktop gets its own permission prompt.

## Limits of each kind

| Kind | Time | Output kept | At once | Over the limit |
| --- | --- | --- | --- | --- |
| Command | 30 seconds (the entry's `timeout`, 1 to 300 seconds) | the last 64 KiB | 4 | the 5th waits; 16 can wait, then the next is refused |
| Provider | 2 seconds (200 ms to 10 s) | the first 64 KiB | 1 for each provider, 2 in all | a newer query replaces the one that waits |
| Live Folder | 30 seconds | the first 256 KiB | 1 | the others queue; 64 can wait, then the next refresh is refused ("too many Live Folder refreshes are waiting") and asked for again a minute later, which is not a failure |
| Page | 30 seconds | the first 64 KiB | 2 | the others wait; 48 can wait, then the next is refused ("too many page sections are waiting") |
| Widget | 10 seconds | the first 8 KiB | 2 | the next one waits until one of them ends |

A provider, Live Folder, page or widget program that prints more than it may keep **fails**: Crescent stops it and says "printed more than 64 KiB" (256 for a Live Folder, 8 for a widget). A command keeps the end of its output and does not fail for printing a lot.

A provider run that is stopped because you typed again does not hold back the next query of the same provider. It still counts among the 2 while any process it started is running, up to the 5 seconds after which it is ended.

## What `config-status.json` says

When entries name programs, `config-status.json` has a `programs` list (a Live Folder's program is there with the kind `live_folder`, and `liveFolders` says how each folder did): for each its `kind`, `id`, `file` and `program`, why it is skipped (`skipped`), and how it last ended (`lastRun`: the time, the exit code or the words "timed out", "printed more than 64 KiB" or "the program's end could not be read", and the last line of its error output). A run is shown only on the entry that names the same file on the disk as the run did, with every link followed: if `scripts/` is a link that you point at another folder, the new program does not show the old one's run. With nothing declared the list is not there.
