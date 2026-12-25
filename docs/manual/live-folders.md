<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Live Folders

A Live Folder is a folder in the sidebar that fills itself. Crescent has two kinds:

* A **feed** folder follows an RSS or Atom address. Make one from the Space menu: **Live Folders > Feed (RSS or Atom)…**.
* A **program** folder is filled by one of your own programs. You declare it in `live-folders.toml` in [your config folder](config-folder.md). This page is about that kind.

The program prints a list of pages as JSON. Crescent shows each as a [live row](#live-rows) in the folder, not loaded until you open it. The next time the program runs, rows whose page went away close, and new pages appear.

Programs run only when **Settings > Advanced > Programs > Run my programs** is on, and only for files and programs that meet the rules in [Programs Crescent runs](programs.md).

## Declare one

Each folder is a table called `live.<id>`. The id is the table's name: lowercase letters, digits, `_` and `-`, starting with a letter or digit, at most 48 bytes.

```toml
# live-folders.toml
[live.review]
name = "Review"                     # the folder's name when Crescent makes it
space = "Work"                      # a Space's name in the Profile
run = ["scripts/prs-to-review"]     # the program and its arguments
every = "10m"                       # optional: 5m to 24h, default 30m
max_items = 25                      # optional: 1 to 50, default 25
# profile = "Personal"              # optional: one Profile only
```

| Key | What it is |
| --- | --- |
| `name` | The folder's name, 1 to 200 bytes on one line. You can rename the folder afterwards. |
| `space` | The name of a Space in the Profile, as the sidebar shows it. Capital letters do not matter. |
| `profile` | Optional. A Profile's name. Without it, every Profile that has the Space gets the folder. |
| `run` | The program and its arguments, a list of text. No shell, and no placeholders. The first item is `scripts/<name>`, `~/…`, `{path:name}/…` or a full path (see [Programs Crescent runs](programs.md#what-a-program-must-be)). |
| `every` | How often, as a number and a unit: `5m`, `90m`, `2h`, `1d`. From 5 minutes to 24 hours. Default 30 minutes. |
| `max_items` | How many pages the folder keeps, 1 to 50. Default 25. |
| `secrets` | Optional. The names of [secrets](secrets.md) the program gets, at most 16. |

A table that is wrong in any way is ignored on its own, with one warning ("live.review: every must be from 5m to 24h"), and every other table still applies. At most 50 tables are used. Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** when you ask.

**A program that is somewhere else on each computer.** Write `run = ["{path:tools}/prs-to-review"]`, and say in [`local/paths.toml`](config-folder.md#localpathstoml) of each computer where `tools` is. A computer that has no such name does not run the program. Its folder keeps what it has and says "Not updating: choose a folder for `tools` on this computer". When you add the name, or change where it leads, the program runs at once.

## What the program prints

JSON on its standard output, at most 256 KiB, in either shape:

```json
[ { "title": "Fix the login page", "url": "https://github.com/acme/app/pull/812" },
  { "title": "Update the docs",    "url": "https://github.com/acme/app/pull/815" } ]
```

```json
{ "items": [ { "title": "Fix the login page", "url": "https://github.com/acme/app/pull/812" } ] }
```

* `url` is needed. It is an `http` or `https` address, at most 2,048 bytes, with no user name or password and no space.
* `title` is optional. Without one, Crescent shows the site's name. A title is cut at 300 bytes and line breaks become spaces.
* An item of any other shape is left out and counted. The first item with an address wins; the same address again is ignored.
* A comment or a comma after the last item does no harm.
* An empty list is an answer: the folder empties. Anything else that is not a list of items is a failure (see below).

For example, with the GitHub command-line tool, `scripts/prs-to-review` can be:

```sh
#!/bin/sh
exec gh search prs --review-requested=@me --state=open --json title,url
```

`gh search prs --json title,url` prints exactly the first shape.

**Print a stable address for each item.** Crescent knows an item by its address. If the address changes each time (a time, a counter or a tracking part in it), every run makes new items and closes the old ones. Print the same address for the same thing.

## What the folder does with the answer

* A new address becomes a live row that is not loaded. It opens when you click it.
* An address that is no longer listed closes its pin in every window. Only a pin that is still in the folder closes.
* A pin the folder made is yours once you keep it as a pin, unpin it, move it out of the folder or make it a Favorite. The folder does not close it or rename it, also if you put it back.
* The folder does not add that address again while the program keeps listing it, even after you later remove your own copy. If the program stops listing the address and lists it again later, it is a new page and the folder adds it. It does not add it while you still have your copy, except when the folder was moved to another Space since it first added the page. An address past the first `max_items` counts as not listed.
* A row you remove, or a pin of the folder that you unpin or remove, stays gone while the program keeps listing its address: in new windows too, and after a restart. It comes back only after the program stops listing it and lists it again later. Removing or unpinning it on your phone or another computer counts the same. A feed folder does the same.
* The pins you made in the folder are yours. Crescent never closes, moves or renames them. If you pinned a page that the program lists too, the program does not add it again.
* A pin that is not loaded takes the program's latest title.
* The items are not sent to your other computers or your phone. Each computer runs the program itself. The folder itself, and the pins you made in it, are synced like any folder.

## Live rows

The pages a program lists are **live rows**. They are the program's, not your pins.

* They sit below your own pins and folders in the folder, in the order the program printed them. A sort rule on the folder orders your pins only.
* Each has a small dot before its icon. Until you open it, it looks like a pin that is not loaded; open, it looks like an open pin.
* Right-click one for its menu. It has three items:
  * **Open**: what a click does.
  * **Keep as Pin**: the row becomes your pin, at the end of your pins in the folder. It is then like any pin of yours: you can rename, snooze and move it, and it syncs to your phone and other computers. The program never adds that address to this folder again while it keeps listing it, also after you remove the pin. If another window has the page open, it stays there as an ordinary tab, and that window shows your new pin too.
  * **Remove**: the row goes and its page closes, in every window. It stays away while the program lists the address. Nothing goes to the Archive.
* **Cmd+D** on the page of a live row is **Keep as Pin**. So is **Pin Tab** in the menu bar's **Tab** menu, which reads **Keep as Pin** then. If you have several tabs selected, the ones that are not pinned are pinned too.
* **Cmd+W** and the row's **−** close the page and keep the row, as for a pin. The **×** on a row that is not loaded is **Remove**.
* A live row has no Rename, emoji, Snooze, Move To, Archive or Favorite, and it cannot be joined into a split view. ⌘-click and ⇧-click do not select it.
* You can drag a live row out of its folder, to another folder, another Space, Today or the Favorites. It is then yours. A drag inside its own folder does nothing. A pin of yours that you drop among the live rows goes to the end of your pins.
* The Spaces page in the Library lists live rows in the same place, with the same **×**.

The rows of a **feed** folder are not live rows: they are pins, as before.

## When it runs

* The first time a window of the Profile is open and the Space is there, Crescent makes the folder, once for each id, at the top level of that Space. Then it runs the program. It makes no folder where the Space is missing: the warning says "live.review: no Space named Work in this Profile".
* After that the program runs `every` after its last run started. Crescent looks every minute, so it is at most about a minute late. One run serves every window of the Profile.
* Nothing runs when no window of the Profile is open, and nothing runs in a private or guest window. Closing the Profile's last window stops a program that is running or waiting. That is not a failure, and the program runs again when a window opens.
* While **Run my programs** is off (and on Windows, where programs do not run yet), nothing runs. The folder says why ("Not updating: Turn on Run my programs in Settings > Advanced"), with no warning mark. When you turn the switch on, every program folder runs at once.
* **Refresh Now** in the folder's menu runs it at once. It is in the menu of a feed folder too.
* One program runs at a time and 64 can wait. When more folders are due than that, Crescent asks for the rest again a minute later. That is not a failure, and no folder is marked for it.
* Saving the file makes new folders and runs their programs within a few seconds. A folder whose `run`, `space`, `profile` or `max_items` you changed runs at once. So does one whose table you moved to or from `local/live-folders.toml`. A change of `name` or `every` alone runs nothing early.

## When the program fails

A run fails when the program exits with a code that is not 0, takes more than 30 seconds, prints more than 256 KiB, prints something that is not JSON, or prints JSON that is not a list of items. A program that could not start (for example, the file is not there) is a failure too, and the words say why.

* The folder keeps what it had.
* Crescent tries again 5 minutes after the failed run started, then 10, then 20, then every `every`. It never waits longer than `every`.
* A small warning mark shows on the folder after the first failure of a folder that has never loaded, and after the third failure in a row of one that has. Hover it to read why:

  `Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10.`

* The mark goes at the next run that works.

## Delete and change

* **Delete Folder**, or deleting the folder's Space, removes the folder, and Crescent does not make it again, even though the file still has the entry. To get it back, use the menu of the Space the entry names: **Live Folders**, then the entry's name. With two Spaces of that name, it is the first of them.
* Deleting the folder or its Space on your phone or another computer counts the same, once sync applies it here.
* **Delete Space** with **Move** moves a program's folder and its pins to the other Space as a plain folder. It no longer updates, and its pins are yours. Crescent does not make the Live Folder again by itself.
* Those pins (up to 50) then sync to your phone and your other computers, like any pin of yours.
* A feed folder stays a feed when **Delete Space** with **Move** moves all of the Space's tabs.
* If some tabs cannot move, the Space stays, with its Live Folders as they were. The new folders in the other Space are plain ones, for a feed too. A pin that did move counts as one you moved out: the Live Folder does not add it again.
* If you take the entry out of the file, the folder stays and stops updating. Its tooltip says "Not updating: live-folders.toml has no [live.review]".
* If you change `name`, nothing happens to a folder that exists. The folder follows the entry by its id, whatever you called it.
* An entry with `profile` for another Profile does not touch this Profile's folder; the folder's tooltip says which Profile the entry is for.

## What `config-status.json` says

`liveFolders` lists each folder: its `id`, the `profile`, when it `lastRun`, when it was last updated (`lastOk`), how many `items` it shows (an item you took out is not counted) and how many were `skipped`, and a `problem` when the entry could not make or run the folder. An entry whose folder you deleted is listed too, with the problem "dismissed; the Space menu's Live Folders submenu brings it back". The program is in `programs` as well, with the kind `live_folder`, and with why it is `skipped` when it cannot run.

## `local/live-folders.toml`

`local/live-folders.toml` is another file of the same shape for this computer only. A table there replaces the shared table with the same id as a whole, and fills the same folder. An edit applies while Crescent runs. When you delete the file, the shared tables are back, and a folder that only a local table filled stays and is no longer updated.

## Limits

* At most 50 tables, 50 items a folder, 256 KiB of output and 30 seconds a run.
* One Live Folder program at a time on this computer. Others wait, and 64 refreshes can wait. One more than that is asked for again a minute later.
* If moving one folder to another Space stops half way, there may be two folders with the same program or feed. Delete one of them.
