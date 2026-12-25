<!-- Copyright 2026 Crescent Authors. MIT License. -->
# The config folder

You can change much of how Crescent Browser behaves by editing plain-text files in one folder. You never have to: Settings works without them, and Crescent makes no file until you change something that lives in one, or ask for an example.

The folder is yours. Updates keep your changes.

## Where it is

| Computer | Folder |
| --- | --- |
| macOS and Linux | `~/.config/crescent/` (or `$XDG_CONFIG_HOME/crescent/` when that is set) |
| Windows | `%APPDATA%\Crescent\config\` |

Crescent runs on macOS today. The Linux and Windows places are where those versions will look.

To open it, choose **Settings > Advanced > Open config folder**.

To use another folder, set the environment variable `CRESCENT_CONFIG_DIR` to a full path before Crescent starts (the command-line switch `--crescent-config-dir=<path>` does the same). It must be an absolute path, and not your whole home folder or the top of the disk; otherwise Crescent uses no folder at all and says why. An app opened from the Dock does not see variables set in a terminal, so this is mostly for running a second copy or testing.

## The files

Each file is optional. A file holds only what you want different; everything else comes from Crescent's own defaults, which are inside the app and are replaced with each update. Do not edit those.

Changes are picked up while Crescent runs, [themes](themes.md#change-a-theme-while-crescent-runs) included. There is no need to restart.

Below, each file says when Crescent writes it. One thing holds for all of them: when you take a change back in **Settings > Advanced > Changes**, Crescent writes the older text into the file ([Changes](changes.md#taking-a-change-back)).

### themes/

Your own themes, one folder each: `themes/<name>/crescent.toml`. See [Themes](themes.md).

### themed/

Templates that turn your theme into files other apps read: `themed/<name>.tpl`, written to `themed/out/<name>`. Crescent writes only in `themed/out/`; the rest of the folder is yours. A template of yours with the same file name as one Crescent ships is used instead. Which files go where is in [`local/themed.toml`](#localthemedtoml). See [Theme templates](themes.md#theme-templates).

### superboosts/ and mods/

`superboosts/<name>/` restyles a site or adds a script to it: see [SuperBoost](superboost.md). `mods/<id>/` holds a small extension with a side panel, a sidebar line or a start page: see [Mods](mods.md).

### modes/

Settings, rules and widgets that are turned on together, one file each: `modes/<name>.toml`. See [Modes](modes.md). Crescent writes in this folder only for what your other computers send while you [sync your customizations](sync-customizations.md#modes), and when you take a change back in [Changes](changes.md).

### settings.toml

Appearance, the sidebar, Peek, Little Crescent, search options, content blocking, [theme sync](themes.md#sync-your-themes) and [whether programs may talk to the running browser](agents.md#let-programs-talk-to-the-running-browser), in [TOML](https://toml.io):

```toml
[appearance]
tab_size = "compact"   # compact, default or large

[sidebar]
side = "right"
```

The example file lists every setting with its allowed values. Nine of them can be [the same on your computers](sync-customizations.md).

### theme-backups/

Made by [theme sync](themes.md#sync-your-themes): what a theme's folder held before sync replaced or removed it, the newest 10 of each theme.

### config-backups/ and .sync-marker

Two names Crescent keeps for itself.

`config-backups/` holds what was there before Crescent replaced or removed it. Times are in UTC. When an old copy goes, only the copy goes: something else that you put beside it stays, in its folder. A link, or a folder where the copy of a file would be, is no copy. It stays and does not count.

* `config-backups/<file>/<date and time>/`: a file as it was before [sync](sync-customizations.md) changed something in it. The newest 10 of each file stay.
* `config-backups/replaced/<file>/<date and time>/`: your file from before an [undo](changes.md) or a change of sync, the very file that was there. The newest 10 of each file stay; an older one goes after 30 days, counted from the last time that it was saved.
* `config-backups/saves/`: a file that you or your editor saved at the very moment of an undo or of a change that sync made, when it could not keep its own place. You are told when that happens.
* `config-backups/<file or folder>/<date and time>/`: a mod, a SuperBoost or a script from before you [approved another version](code-from-elsewhere.md) of it, the newest 10 of each. A mod that you took out with [`crescent mods remove`](mods.md) is there too.

`.sync-marker` is there when you [sync your customizations](sync-customizations.md). It is a small file with a random id that says which folder this is, so that a copy of the folder restored from a backup is not mistaken for the one that was synced. Neither is a config file: Crescent never reads them as settings, never syncs them, and `crescent config check` does not report them. While `.sync-marker` is being written, Crescent makes a file named `.sync-marker.new-` and sixteen letters and digits beside it; a crash can leave one behind, and it is safe to delete. If you keep this folder in a dotfiles repository, you can leave both out of it.

### Which account this folder syncs with

When you sync [your themes](themes.md#sync-your-themes) or [your customizations](sync-customizations.md), Crescent remembers on this computer which account's Hub the config folder syncs with: the first one that was in use while sync was on. That note is not kept in the config folder, so copying your dotfiles to another computer does not carry it. If another account's Hub is in use, sync pauses and **Settings > Account** asks whether to sync with it instead; moving adds to both sides and deletes nothing. `config-status.json` says `configSync.link` is `same`, `other`, `unknown` or `none`. Two copies of Crescent that keep separate data but share one config folder each keep their own note, so signed in to different accounts they can mix their themes through the folder: give each its own folder.

### links.toml

Rules that send a link from another app to a Space you choose. The first rule that matches wins. These come after the rules of [`rules.toml`](rules.md) that set `space`, and before the rules you add in **Settings > Links**.

```toml
[[route]]
site = "github.com"    # or: contains = "jira"
space = "Work"         # the Space's name, as the sidebar shows it
```

Add `profile = "Personal"` to use a rule in one Profile only. Add `id = "github-work"` to name a rule for syncing later: lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 48 bytes. A rule without an id works the same and is never synced; Crescent never writes an id into your file. A rule whose id is wrong, or that an earlier rule already has, is ignored and listed as a warning in Settings > Links and in `config-status.json`. Crescent writes this file only for **Copy example** and **Reset…** (when you ask) and when a new version's migration applies (see [Updates](#updates)). **Settings > Links > Copy as Rules** gives its routes as text for `rules.toml` and writes nothing (see [Rules](rules.md#from-linkstoml)).

### rules.toml

Rules about pages: where Cmd+D pins one, whether Peek is on, when it is archived, whether it stays loaded, and tags that later rules can use. Every table is called `rule.<id>`:

```toml
[rule.gh-prs]
site = "github.com"
contains = "/pull/"
pin_to = "Work/Reviews"
tag = ["+work"]
```

The whole file is described in [Rules](rules.md). A rule that sets `space` comes before `links.toml`. Crescent writes `rules.toml` only for **Copy example** and **Reset…** (when you ask), for what your other computers send while you [sync your customizations](sync-customizations.md#rules-and-menus), and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

### layout.toml

Widgets: small lines of text in the sidebar, each a `[widget.<id>]` table with a `slot` (`sidebar.top`, under the Favorites, or `sidebar.bottom`, above the footer) and one of `source` and `exec`.

* `source = "mod:<mod id>/<widget id>"` places a line that a mod declares and fills ([mods](mods.md#the-kinds)). The mod must be on. Its manifest says what a click does: open its panel, open an `https` page, or tell the mod. `title`, `order` and `hidden` apply; `interval` and `on_click` are refused.
* `exec` names a program of yours, which runs at its `interval` and prints the line. It needs **Run my programs** ([Widgets](widgets.md)).

A mod's line shows a mark of a mod, a text, a badge and a tooltip as plain text; the tooltip says which mod it is from. It takes no room while its mod has sent nothing or an empty text, and there is none in a Private window. In a collapsed sidebar it shows the badge, or a dot. The last text stays while the mod sleeps, goes when the mod is turned off, and is empty again after Crescent restarts until the mod sends it. `config-status.json` lists under `mods` what each placed line says, up to about 5 seconds late. A mod that sends more often than it may keeps its last accepted value. The keys are written out in the example (**Copy example**). `crescent config check` and Settings report a widget that is wrong, and `config-status.json` lists each program widget under `programs`. Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask), for what your other computers send while you [sync your customizations](sync-customizations.md#panels-and-widgets), and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

#### Where a mod's panel sits

A mod that has a side panel is opened by a command: `mods.panel.<mod id>` ("Pomodoro panel" in the command bar), with `mods.panel.close` and `mods.panel.toggle_last`. The commands are there while the mod is on. `layout.toml` can say where the panel sits, in a `[panel.<id>]` table:

```toml
[panel.pomodoro]
mod = "alex.pomodoro"     # needed
side = "right"            # "left" or "right" of the page
width = 420               # of the panel's page, 360 to 1200
open_at_start = true      # opens when Crescent starts, if the mod was on then
```

Without `side` or `width`, the panel sits where Crescent's other side panels do. A saved change applies to an open panel at once. A width you drag is never written to the file: without `width`, Crescent keeps it for that mod alone; with `width`, it lasts until the panel is closed. `open_at_start` counts only as Crescent starts, for the windows it starts with: it is read once, so editing the file later, or opening another window, opens nothing. A window with no room for the panel opens none. A table for a mod that is not on does nothing, and `config-status.json` says so. A table that is wrong is ignored on its own. There is no `key` here: bind the command in [`keybindings.toml`](keybindings.md#your-own-commands). An extension that is not a mod keeps its own side panel, and a Private window has no mods.

### commands.jsonc

Your own entries in the command bar, in JSON with comments. Each entry has an `id` starting with `user.` that no other entry holds, a `title`, and exactly one of `url`, `open`, `steps`, `run` and `provider` (a `provider` may add one of `open`, `steps` or `run` next to it, as what Return does with a row). At most 200 entries are used, counted in file order. An entry with a mistake in it is ignored on its own, and it takes no place. The whole file, and which entries are kept when two share an id or there are more than 200, is described in [Commands](commands.md#which-entries-are-kept).

```jsonc
{
  "commands": [
    { "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] },
  ],
}
```

Type `gh crescent` in the command bar and press Return. That is a `url` entry.

`open` names a page and where it goes (`tab`, `background`, `split` or `window`, and a Space's name), or a file or folder (`{path:name}`, `{home}`, `~/…` or a full path). `steps` is a short list of Crescent's own commands, other entries and small objects, run one after another. `run` is your own program, with no shell, named as `scripts/name`, `{path:name}` or a full path, never a bare name such as `gh`. The four run, from the command bar and from a key. A fifth kind, `provider` (live results), lists what your own program prints as you type after its alias in the command bar; it has no key. `crescent config check` checks all five. A `{path:name}` this computer does not have is kept, and the check says to choose that folder in [`local/paths.toml`](#localpathstoml). See [Commands](commands.md) for what each kind does and what a notice says.

A program in `scripts/` starts only while **Run my programs** is on (Settings > Advanced > Programs) and it meets the rules in [Programs Crescent runs](programs.md). Commands (`run` entries) and Live Folders filled by a program ([Live Folders](live-folders.md)) start them, and so do your [pages](pages.md) while they are shown. Nothing looks a program up on `PATH`. The note [scripts/README](../../chromium/crescent/defaults/scripts/README) that comes with Crescent says where a script goes and what it gets. Crescent ships no scripts and never writes into `scripts/`.

Crescent writes `commands.jsonc` only for **Copy example** and **Reset…** (when you ask), when you press **Add**, **Change** or **Remove** for a [command of another computer](sync-customizations.md#commands), when you add a command from a [shared file](share-setup.md#add-from-a-file), and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

### menus.toml

Your own menus in the command bar. It renames one of Crescent's commands, hides one, and makes groups of your own with the commands you pick. It is TOML, and every table is called `menu.<id>`:

```toml
[menu.tab.archive]
title = "Done"          # shown as "Done" in the command bar, and "Done · Archive Tab" in Settings > Shortcuts

[menu.work]
title = "Work"          # a group: type @actions, then Return or Tab on "Work ›"
aliases = ["w"]

[menu.work.standup]
command = "user.standup"
```

The macOS menu bar keeps Crescent's own names. A table that is wrong is ignored on its own, with one warning, and every other table still applies. `hidden = true` takes a command out of the command bar's search and lists, and a row of yours that names it is not shown either; its keys, and an entry's alias followed by a space, keep working. The whole file is described in [Commands](commands.md#your-own-menus). Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask), for what your other computers send while you [sync your customizations](sync-customizations.md#rules-and-menus), and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

### live-folders.toml

Live Folders that one of your own programs fills. Every table is called `live.<id>`:

```toml
[live.review]
name = "Review"                  # the folder's name when Crescent makes it
space = "Work"                   # a Space's name in the Profile
run = ["scripts/prs-to-review"]  # the program: no shell
every = "10m"                    # 5m to 24h, default 30m
```

The program prints a list of pages as JSON, and the folder shows them as pins that are not loaded until you open one. Nothing runs until you turn on **Run my programs** in Settings > Advanced. A table that is wrong is ignored on its own, with one warning, and every other table still applies. The whole file is described in [Live Folders](live-folders.md). Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

### downloads.toml

Rules for downloads. Every table is called `download.<id>`:

```toml
[download.installers]
type = "installer"
folder = "{downloads}/Installers"
clean_after_days = 7
```

A rule says which downloads it is for (`site`, `type`) and what to do with them (`folder`, `name`, `open_with`, `clean_after_days`). The first rule that matches wins. A rule never changes a warning. A table that is wrong is ignored on its own, with one warning, and every other table still applies. The whole file is described in [Download rules](downloads.md). Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

`open_with` opens the finished file, on macOS, when Crescent can show that it is safe to. See [Opening a file](downloads.md#opening-a-file).

### keybindings.toml

Your own keyboard shortcuts, one line for each key:

```toml
[all]
"Mod+Alt+9" = "page.find"   # one more key for Find
"Mod+Shift+J" = ""          # this key does nothing
```

[Keyboard shortcuts](keybindings.md#your-own-file) describes the whole file: sections for each system, the key names, presets, and the keys the system keeps. **Settings > Shortcuts** shows these keys and writes its changes here, into this computer's own section ([how](keybindings.md#the-file-and-settings--shortcuts)). Keys that you add from a [shared file](share-setup.md#add-from-a-file) are written here too.

### pages/ and pages.toml

Your own pages, one folder each, `pages/<name>/page.toml`, and `pages.toml`, which says which opens in a new tab and when. See [Your own pages](pages.md).

### hooks/

Your own programs, run when something happens. See [Hooks](#hooks) below.

## Files and Settings

When a file sets a setting, the file is what counts.

* A setting in `settings.toml` applies to **every Profile**, whatever each Profile had chosen. Settings shows "Set in settings.toml for every Profile" under it. Changing it there changes that one line of your file and keeps your comments and layout. Before it does, Crescent saves the file as `settings.toml.bak` (one copy, replaced each time).
* Take the line out, and each Profile goes back to its own choice.
* A setting the file does not mention stays each Profile's own, as before.
* The two content-blocking switches are one setting for the whole browser. They live in `settings.toml`, and turning one in Settings writes it there, creating the file if you have none.
* If the file is a link, read-only or has a mistake in it, Settings does not write it. The control is off, and the line under it says why.

If you had changed a content-blocking switch before `settings.toml` could hold it, Crescent moved it into the file once. A copy of the file from before is kept as `settings.toml.before-upgrade`.

## Examples, reset and backups

**Settings > Advanced > Config folder** has one row each for `settings.toml`, `links.toml`, `commands.jsonc`, `menus.toml`, `live-folders.toml`, `rules.toml`, `downloads.toml` and `layout.toml`:

| The row says | You can |
| --- | --- |
| Not created | **Copy example**: puts Crescent's commented example in your folder. It sets nothing, and it never replaces a file that is there. |
| Set in file | **Reset…**: puts the example in the file's place, after you confirm. |
| Linked (managed elsewhere) | Nothing. The file, or its folder, is a link (a dotfile manager's, say), or the file has a second name (a hard link), so Crescent does not change it. |
| Read-only, or Can't be read | Nothing. Change the file yourself first. |

**Reset** keeps your old file in the same folder first, as `<file>.bak.<time>` (for example `settings.toml.bak.1790000000`; a number such as `-1` is added rather than replacing an older backup). It then shows the lines that changed. If your file was already the example, nothing happens and no backup is made.

To get your old file back, rename the backup to the file's name. Crescent never deletes these backups; remove them when you like. A backup holds everything that was written in the file. The new file does not keep extended attributes, access lists or Finder tags you had put on the old one.

## Changes, and how to undo one

Crescent keeps the older versions of the text files in this folder: the files above, the same names in `local/`, and what is in `themes/`, `themed/` (not `out/`), `modes/`, `pages/`, `superboosts/`, `hooks/` and `scripts/`. They stay on this computer, in Crescent's data folder, and only you can read them. Changes older than 90 days go, but the newest 20 stay longer.

```sh
crescent config history
crescent config diff 12
crescent config restore rules.toml --before 12
```

`crescent config history` lists the changes with their numbers, `crescent config diff <n>` shows one, and `crescent config restore <file> --before <n>` puts one file back as it was before a change, while Crescent is closed. More is in [The command line](cli.md#changes-to-your-config-folder).

**Who made a change.** The list says `Settings`, `sync`, `approval`, `update`, `undo`, `shared file`, `while Crescent was closed`, or `a file edit`. Crescent cannot tell your editor from a program or an agent that edits a file: both are a file edit.

**What is not kept.** A file that looks like it holds a secret, one that is no text, one over 512 KiB, and a link are named in the list, and nothing of them is kept. Such a version cannot be put back. Of a mod the list says only that it changed. A file whose *name* looks like it holds a secret is not listed at all; the list says how many there are. Crescent knows secrets by their shape: a password that looks like any other text, under a name that says nothing, is kept like any other text.

**What `restore` does with the file that was there.** It moves it to [`config-backups/`](#config-backups-and-sync-marker) in this folder, and prints the place. If you save the file at that very moment, your save stays and nothing is put back.

**What `restore` leaves alone:**

* Code: `hooks/`, `scripts/`, and in a SuperBoost all but `boost.toml` and stylesheets that load nothing. It prints the old text.
* A file that was not there before the change. It says so, and you delete it yourself.
* Everything, while Crescent is open. Put the file back in **Settings > Advanced > Changes**, or edit it yourself after a look at `crescent config diff`.
* Everything, when the history is of another config folder. Set `CRESCENT_CONFIG_DIR` to that folder first. If this folder is a link, what counts is the folder that it leads to.

## Updates

Updates keep your changes. Installing one replaces the app and its defaults and writes nothing in your folder.

Now and then a new version renames or removes a setting. It may then include a **migration**: a small list of changes, applied once when the new version first starts. A migration can only:

* replace a file that is still exactly an example, as **Copy example** or **Reset…** wrote it, with the current example (`settings.toml`, `links.toml`, `commands.jsonc`, `menus.toml`, `live-folders.toml`, `rules.toml`, `downloads.toml` or `layout.toml`); or
* rename a setting, remove one, or rename a value, in `settings.toml` or `links.toml`, keeping your comments, after saving your file as `<file>.bak.<time>`.

It never changes a file that is a link or has a hard link, is in a linked folder or is read-only. It never edits a file with a mistake in it: the migrations of that file wait, and run the next time Crescent starts after you fix it. Where you wrote something in a way a migration does not edit (a table where it expected a single value, or the new name already in use), your lines stay as they are, and `config-status.json` says which. A new installation has nothing to migrate.

If two copies of Crescent use the same folder with different browser data folders, each applies a migration once; the second time changes nothing.

## Hooks

A hook is a program of yours in `hooks/`, run when something happens:

```
hooks/<event>      one executable file
hooks/<event>.d/*  every executable file in the folder, in the order of their names
```

| Event | The program gets |
| --- | --- |
| `space-switched` | the Space's name and id |
| `theme-changed` | the theme's id (`afterglow`, or your theme's folder name) and colour mode. It runs when the front window shows another theme or colour mode, not when you edit a theme's files, or when Omarchy's colours change under Follow Omarchy |
| `download-finished` | the full path of the file |
| `profile-switched` | the Profile's name |
| `post-update` | the old version and the new one |
| `themed-written` | the full path of each file the [theme templates](themes.md#theme-templates) wrote: the files in `themed/out/` first, then the targets of `local/themed.toml`. At most 128. It runs after a run that wrote at least one file, once every file is in place, and not when nothing changed |

For example, `hooks/download-finished` (make it executable with `chmod +x`):

```sh
#!/bin/sh
echo "$(date) $1" >> "$HOME/downloads.log"
```

Nothing runs until you put a hook there; Crescent ships none and never copies, changes or resets them. The full rules are in the note that comes with Crescent, [hooks/README](../../chromium/crescent/defaults/hooks/README). In short:

* A hook is run directly, with no shell. It must be yours, executable, and writable by nobody else, and so must the folders above it.
* **The arguments are text you do not control** (a website chooses a download's name). Always quote `"$1"`; never `eval` it or paste it into another command.
* A hook is stopped after 30 seconds. Private and guest windows run none.
* **On macOS a hook has none of Crescent's permissions.** A hook that reads or moves a file in Downloads, Documents or Desktop gets its own permission prompt, for the script's program, and waits for your answer.
* Hooks run on macOS and Linux for now.
* Hooks are not the programs that commands, providers and widgets name. Those need **Run my programs** and have their own rules: [Programs Crescent runs](programs.md).

### local/

`local/` is for this computer only. It may be a symbolic link (on Windows, also a junction) to a folder elsewhere, directly or through other links: Crescent sees an edit of `local/paths.toml`, or of a file there that is laid over a shared one, behind a linked `local/`, and a link pointed somewhere else, within about 2 seconds, on every system, whatever the size and time stamps of the file. That holds for a file there that is itself a link too, and for a file that is replaced by a folder or by a link, or that is gone. On Windows, a link there that is pointed at another name of the same file is not noticed; the text is the same, so nothing in Crescent goes stale. A file there has the same shape as the file next to it: `local/commands.jsonc` is another commands file. Where both have an entry with the same id, the one in `local/` replaces the shared entry as a whole. It is not mixed field by field. An edit applies while Crescent runs, and when you delete the local file the shared entries are back. Each of these files has its own line in the status, for its own mistakes. While one cannot be read, its last good entries stay. If it had a mistake when Crescent started, the shared file is used alone until you fix it.

`local/menus.toml` is another menus file. A table there replaces the shared table with the same id as a whole, and the tables under it stay; an empty table for a command, an action or an entry changes nothing, so it does not take away the shared file's rename or hide. `crescent config check` reads it and says which file each problem is in: what is wrong with a table is said by the file that has it, every table of the local file is checked on its own, and the warning about a row that names a hidden command is said by the file that has the row. The browser reads it too, and an edit applies at once. It has its own line in the status. While it cannot be read, its last good menus stay, and `menus.toml` goes on applying; a mistake in `menus.toml` leaves the local menus in force in the same way. Tables with the same `order` come like this: first those of `menus.toml` that `local/menus.toml` does not replace, in their order there; then those `local/menus.toml` writes, in its order. So a local table that replaces a shared one takes its place in the local file, not the shared one's place. Give it an `order` to put it elsewhere. A table that is there only as the path to a deeper one, such as `[menu.work.ci]` without `[menu.work]`, replaces nothing: `work` stays where it was. The limit of 500 tables is for the two files together ([Your own menus](commands.md#your-own-menus)).

`local/live-folders.toml` is another Live Folders file, laid over the shared one by id: a table there replaces the shared one as a whole. Crescent and `crescent config check` both read it ([Live Folders](live-folders.md#locallive-folderstoml)).

`local/rules.toml` is another rules file. A rule there replaces the shared rule with the same id as a whole, and its rules come after the shared ones. `crescent config check` reads it; the browser reads it too ([Rules](rules.md#this-computer-only)).

`local/downloads.toml` is another download rules file, laid over the shared one by id in the same way. Its rules that replace nothing come after the shared ones. A folder written in it must still be inside your home folder. Crescent and `crescent config check` both read it ([Download rules](downloads.md)).

`local/layout.toml` is another layout file, laid over `layout.toml` by id (a panel's table by its name, as a widget's is): a widget there replaces the shared one with the same id as a whole, and one that holds only `hidden = true` hides it on this computer. Crescent and `crescent config check` both read it. It has its own line in the status, and while it cannot be read its last good widgets stay. If `local/` itself leads nowhere (a drive that is not connected, or a link to itself), Crescent says `local/layout.toml` cannot be reached only if it has read the file since it started, and keeps its last good widgets. Otherwise only `local/paths.toml` says so: a file that was never seen may well not exist, and most people have no `local/layout.toml`. The same goes for every other file in `local/`. `crescent config check` reads each file once, so it lists only `local/paths.toml` there.

`local/commands.jsonc` is another commands file. An entry there works like any other: in the command bar, from a key and in your menus. A `steps` entry of one file may name an entry of the other. Crescent and `crescent config check` both read it, and each problem is said by the file that has the entry ([Commands](commands.md#commands-for-one-computer)).

`settings.toml`, `links.toml` and `keybindings.toml` have no `local/` file.

### local/paths.toml

Names a folder or a program on this computer, so another file can say `{path:finance}` instead of a path that only exists here. The file does not sync.

```toml
[paths]
finance = "/Volumes/Work/Finance"
notes   = "~/Documents/Notes"
```

A name is lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 32 bytes. At most 100 names. A value is an absolute path or starts with `~/`. A path cannot contain `..`.

A place can be used where a file of yours names a folder, a file or a program: in a [command](commands.md) that opens a file or runs a program, and in a [download rule](downloads.md), for example. The page about each file says where it may stand. `crescent config check` reports a name or a path it will not accept. An entry with a `{path:name}` that this computer does not have waits until you add the name here. The rest of its file still works.

### local/themed.toml

Where the [theme templates](themes.md#theme-templates) are also written, on this computer. The file does not sync.

```toml
[themed]
follow = "profile"      # "profile" (the default) or "space"

[target.obsidian]
template = "obsidian.css"
path = "~/Notes/.obsidian/snippets/crescent.css"
```

A target's name is lowercase letters, digits, `-` and `_`. `template` is the output name of a template. `path` is a full path, or starts with `~/`, or with `{path:name}` from [`local/paths.toml`](#localpathstoml). At most 64 targets. A target is never written inside the app, Crescent's data folder or this config folder (except `themed/out/`), and its folder must already exist. A file that you changed after Crescent wrote it is left alone and reported. See [Theme templates](themes.md#theme-templates) for the rules and for `crescent theme render`.

## When something is wrong

A mistake never stops the browser. If a file cannot be read, Crescent keeps the values from the last time it could (after a restart, its own defaults) until you fix it. A single wrong entry is ignored and the rest still apply. If Crescent itself stopped, see [When Crescent stops unexpectedly](crash-note.md).

### Safe mode

Crescent starts in safe mode when two starts in a row ended badly. A start ended badly when Crescent stopped or crashed before it had been open for 60 seconds, without a normal quit. After two of those, the next start does not read your config folder. This automatic count works on macOS and Linux only; Windows has no count, so it uses the switch or the variable below. A copy started with `--user-data-dir` neither reads nor writes that count: its starts are not counted, and opening your own folder later without `--user-data-dir` is not affected by them. So a test copy that is killed quickly never enters safe mode. That copy can still be started with the switch.

You can ask for safe mode yourself. On macOS, hold the Option key while Crescent opens. On every system, start it with `--crescent-safe-mode`, or set `CRESCENT_SAFE_MODE=1` for that start. Only the browser skips the folder in safe mode: `crescent config check` always reads it, `CRESCENT_SAFE_MODE` or not, so it still reports what is wrong with a file you are fixing.

A dialog says which of those it was. It lists the names at the top of the folder (it keeps `settings.toml`, `keybindings.toml`, `links.toml`, `commands.jsonc`, `menus.toml`, `rules.toml`, `live-folders.toml`, `downloads.toml` and `layout.toml` on the list however long it is, and says "and 12 more" when it leaves names out), and how many themes, hooks, scripts and modes are there. It does not open the files, and it does not follow a link: a folder inside it that is a link to another place is listed by its name, and what is on the other side is not counted. If the config folder itself is a link, or a link lies between your home folder and it (on Windows, a symbolic link or a junction), the dialog lists nothing and says so in one line; **Open Config Folder** still opens it. Nothing in the folder is changed. Profiles, tabs, pins, extensions, history and passwords stay as they were. Settings that come from `settings.toml` are at Crescent's defaults for this run, because that file was not read. That includes the two content-blocking switches: they are on for this run whatever you had set, and the values you set are kept, not erased, so they are back at the next ordinary start. Things that would write to the folder are off, with the reason: **Save as Theme**, the shortcut editor, and the Settings rows that write `settings.toml`. A change that was waiting for an ordinary start, such as a new version's one-time migration of your looks, waits for one.

**Continue** is the default button: it keeps this start as it is. **Restart Normally** opens Crescent again with the folder. Nothing changes when you press it: Crescent asks to restart, and only when it is really quitting does it make the next start an ordinary one. If the restart is cancelled (a page that asks to stay open, for instance), you are still in this safe-mode run and nothing was changed. One case is not caught yet: on macOS, if the restart waits for a download and you choose to wait, Crescent still counts the restart as asked for, so the next restart in that same run (an update's, for instance) also opens normally. You can keep holding Option: that restart does not look at it, and nothing else asks for safe mode, so it opens normally. Crescent never changes its own environment, so if you started it with `CRESCENT_SAFE_MODE=1`, the variable is still set for it; the restart carries a one-time switch that wins over the variable, and starting Crescent from that shell again is safe mode again. **Open Config Folder** shows the folder so you can fix a file. It never makes the folder; if it is not there, it says so. While safe mode lasts, the sidebar shows **Safe mode**, and **Settings > Advanced** shows the same reason. `config-status.json` has `safeMode` with `on`, `reason` (`early_exits`, `option` or `switch`) and `skipped`.

**Settings > Advanced > Config folder** shows the first problem, with the line number, and one more line when a hook or a migration was skipped or failed. Warnings about link rules are also in **Settings > Links**.

For the whole picture, open `config-status.json` in Crescent's data folder (on macOS `~/Library/Application Support/Crescent/`). It lists each file with its state, errors and warnings, the hooks with how they last ran, and what migrations did at the last start. It is handy for a script or an assistant that edits your files and wants to check the result.
