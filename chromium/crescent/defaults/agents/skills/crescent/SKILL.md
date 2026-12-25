---
name: crescent
description: "Customize the person's installed Crescent Browser by editing plain-text files in its config folder, without rebuilding it: settings, link rules that send links to a Space, command-bar entries, command-bar menus, keyboard shortcuts, Live Folders that a program fills, downloads, themes, SuperBoosts for sites, mods, pages of your own and hooks. Also drive the running browser with the `crescent` tool: tabs, Spaces and web pages. Say plainly when something is not supported yet. Triggers: customize Crescent, change a Crescent setting, make Crescent tabs smaller, move the Crescent sidebar, route links to a Space, add a command-bar entry, rebind a Crescent keyboard shortcut, rename a Crescent command, hide a command from the Crescent command bar, show my pull requests in a Crescent folder, sort downloads, run a script when a download finishes, edit the Crescent config folder, list my Crescent tabs, open or read a page in Crescent, take a picture of a page in Crescent."
---
<!-- Copyright 2026 Crescent Authors. MIT License. -->

# Customize Crescent, and use it from the command line

Crescent Browser reads its customizations from a few plain-text files in one folder, the config folder, and picks up a saved change within about a second while it runs. You change what the person asked for by editing those files. You never change Crescent itself.

**For work in the running browser** (list or move tabs, open a page, read it, fill in a form, take a picture), read [cli.md](cli.md) before the first command. Three of its rules hold always: never repeat an act that could not be confirmed (exit code 6), never work round a refusal (exit code 4), and ask the person in words when they said no to a question of Crescent. [cli-examples.md](cli-examples.md) has whole scripts. The rest of this page is about the config folder.

## Hard rules

1. **Never edit anything inside the app** (`Crescent Browser.app`) **or the shipped defaults** (`Contents/Resources/defaults/`). They are read-only, and an update replaces them.
2. **Never touch Profile data, cookies, passwords or sync keys.** That means everything in Crescent's data folder (on macOS, `~/Library/Application Support/Crescent/`) except one file you may read: `config-status.json`.
3. **Change only files in the config folder.** Find it with `crescent config check --json` (the `status.folder` field). It is `~/.config/crescent/` unless `CRESCENT_CONFIG_DIR` or `XDG_CONFIG_HOME` says otherwise.
4. **Back up before you edit** a file that exists: `cp settings.toml settings.toml.$(date +%s).bak`, in the config folder. The name must END in `.bak` (never `.bak.<time>`): the browser skips only names that end in `.bak`, and a copy of a hook program stays executable, so `log.bak.<time>` inside a hooks folder would run as a second hook.
5. **Check after every edit.** Run `crescent config check`, and read `config-status.json` to see what the running browser itself saw. If either reports an error, fix it or put the backup back before you do anything else.
6. **Ask first** before Reset (replacing a file with Crescent's example), before deleting anything, and before running anything as root. Show the person any script before you write it into `hooks/`.

If `crescent` is not on your PATH, the program is inside the app: `readlink` this skill's folder to see which app it came from, and run `<that app>/Contents/MacOS/crescent`. (Usually `/Applications/Crescent Browser.app/Contents/MacOS/crescent`.) Do not create links outside the config folder yourself; tell the person how if they want one: the manual page "Agents and the command line" (`docs/manual/agents.md` in Crescent's source) says how. A file in the config folder that is a symbolic link belongs to a dotfile manager: Crescent does not write it, so edit the file it points to, and say so.

## Which file?

Decide what kind of change it is, then read the guide for that file.

| The person wants | File | Guide |
| --- | --- | --- |
| A setting that Settings also has: tab size, sidebar side, Peek, Little Crescent, search options, content blocking | `settings.toml` | [settings.md](settings.md) |
| Links from other apps to open in a chosen Space | `links.toml` | [links.md](links.md) |
| Rules about a site's pages (where Cmd+D pins them, Peek, archiving, staying loaded, which Space a link opens in) | `rules.toml` | [rules.md](rules.md) |
| A line in the sidebar that a mod fills, or where a mod's panel sits. (A widget that runs your own program is checked, **not run yet**.) | `layout.toml` | The comments at the top of the shipped example, and the `crescent-make-mod` skill. While the person has **Sync my customizations** on, a panel or a mod's line changes on their other computers too; `open_at_start`, a widget with `exec` and `local/layout.toml` stay here |
| A site restyled, parts of it hidden, or a script on it | `superboosts/<name>/` | [superboosts.md](superboosts.md), and the `crescent-make-boost` skill |
| A page of their own (feeds, calendar, prices, a script) and when a new tab opens it | `pages/<name>/`, `pages.toml` | [pages.md](pages.md), and the `crescent-make-page` skill |
| An entry in the command bar: a page, a search, an action on the current page, a page in a split or a Space, a file, a list of Crescent's own commands, your own program | `commands.jsonc` | [commands.md](commands.md) |
| A keyboard shortcut | `keybindings.toml` | [keybindings.md](keybindings.md) |
| Settings, rules and widgets that are turned on and off together ("a Focus mode") | `modes/<name>.toml` | [modes.md](modes.md) |
| Another name for one of Crescent's commands in the command bar, a command hidden from it, or a group of your own commands in it | `menus.toml` | [menus.md](menus.md) |
| A sidebar folder that one of the person's programs fills with pages | `live-folders.toml` | [live-folders.md](live-folders.md) |
| Rules for where downloads go, what they are called, which open by themselves and when they are cleaned up | `downloads.toml` | [downloads.md](downloads.md) |
| New colours or a new look | `themes/<name>/` | [themes.md](themes.md), and the `crescent-make-theme` skill |
| A mod: a side panel, a sidebar line or a start page (only the person turns one on) | `mods/<id>/` | [mods.md](mods.md), and the `crescent-make-mod` skill |
| A program to run when something happens (a download finishes, the Space changes) | `hooks/` | [hooks.md](hooks.md) |
| A folder or a program that exists only on this computer | `local/paths.toml` | [This computer](#this-computer) |
| A program that a command, a provider, a Live Folder or a page runs (widgets do not run one yet) | `scripts/` | [programs.md](programs.md), [commands.md](commands.md), [live-folders.md](live-folders.md) |

**Anything else is not supported yet.** Say so plainly, and say what the nearest supported thing is, if there is one. Do not reach for a workaround: do not edit Crescent's preferences or `Local State`, do not write browser policies, do not patch the app, and do not add an extension to fake it.

## How to make a change

1. Run `crescent config check --json`. Note the folder and each file's `state`. If a file already has an error, tell the person before you add to it.
2. Read the file you will change. It may not exist yet; that is normal, and you may make the folder (`mkdir -p`) and the file. Only make a folder that the check named; if it says the folder was refused, stop and tell the person why.
3. Back it up (rule 4), then make the smallest edit that does what was asked. Keep the person's comments and layout. Do not copy Crescent's whole example file in.
4. Run `crescent config check`. Exit 0 means every file loaded, and any warnings are listed: a warning means one line was ignored, so fix it. Exit 1 means something did not load.
5. Tell the person what you changed, in which file, and how to undo it (the backup's name, or [the history](#undo-a-change)).

## Undo a change

Crescent records the changes of the config folder. To see and undo one:

```sh
crescent config history --days 2 --json
crescent config diff 12 --json
```

`history` and `diff` work whether Crescent is open or closed. While it is open, take a change back by editing the file: read its old text in the diff, and follow the hard rules above. Or ask the person to use **Settings > Advanced > Changes**. While Crescent is closed, there is a command for one file:

```sh
crescent config restore rules.toml --before 12 --json
```

* `history` gives each change a number `n`, its `source` and its files. `edit` is any program or editor, you included. `notRecorded` lists the files with a change that is not in the history yet.
* `diff <n>` gives the text of a unified diff for each file, or `notShown` with the reason: a version that looks like it holds a secret is never kept.
* `restore` puts **one data file** back as it was **before** change `n`, and gives the place of the file that was there in `keptAs`. Show the person the diff and ask before you run it: it also takes back what they changed in that file since.
* `restore` refuses while Crescent is open, also in safe mode. Do not quit Crescent for it without asking the person.
* Exit 1 with `"result": "left"`: the file was not put back, and `error` says why and what to do. `recorded` has the numbers of the changes that were put in the history before that. For a hook, a script or a SuperBoost's script the old text is in `oldText`. Do not write it yourself: the person puts it back in **Settings > Advanced > Changes**.
* It never removes a file, and it cannot put a mod back.
* Never read or change the history's own files. They are in Crescent's data folder.

## Example requests, as exact edits

**"Make the tabs smaller."** In `settings.toml`, under `[appearance]`, set `tab_size = "compact"` (add the `[appearance]` line if the file has none).

**"Put the sidebar on the right."** In `settings.toml`: `[sidebar]` and `side = "right"`.

**"Open GitHub links in my Work Space."** In `links.toml`, add a rule: `[[route]]`, `site = "github.com"`, `space = "Work"`. The Space's name is as the sidebar shows it. See [links.md](links.md).

**"Let me search GitHub from the command bar."** In `commands.jsonc`, add `{ "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] }` to the `commands` list. Then typing `gh crescent` and pressing Return searches. See [commands.md](commands.md).

**"Call Archive Tab Done in the command bar."** In `menus.toml`: `[menu.tab.archive]` and `title = "Done"`. Settings > Shortcuts then lists it as "Done · Archive Tab". The menu bar keeps its own name. See [menus.md](menus.md).

**"Make Cmd+Alt+9 open Find, and turn Cmd+Shift+J off."** In `keybindings.toml`, under `[all]`: `"Mod+Alt+9" = "page.find"` and `"Mod+Shift+J" = ""`. `Mod` is Cmd on macOS. See [keybindings.md](keybindings.md).

**"Write down every download in a log."** Make the script `hooks/download-finished` with `chmod +x`, after showing it to the person. See [hooks.md](hooks.md).

**"Put my pull requests to review in a folder."** In `live-folders.toml`: `[live.review]`, `name = "Review"`, `space = "Work"` and `run = ["scripts/prs-to-review"]`, and write the script after showing it to the person. Crescent makes the folder, and the person turns on Run my programs. See [live-folders.md](live-folders.md).

**"Give me a dark blue theme."** Use the `crescent-make-theme` skill.

**"Hide the ads bar on this site" or "make this site wider."** Use the `crescent-make-boost` skill.

**"Show my feeds and calendar in the morning."** Use the `crescent-make-page` skill.

**"Block this website," "change how the tab strip works," "run a script on every page."** None of these is supported yet. Say so. (A SuperBoost's script runs on the sites it names.)

## This computer

`local/` is this computer only. `local/paths.toml` names a folder or a program here:

```toml
# local/paths.toml
[paths]
finance = "/Volumes/Work/Finance"
notes = "~/Documents/Notes"
```

A name is lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 32 bytes, and there are at most 100. A value is an absolute path or starts with `~/`. `..` is not allowed. `crescent config check` reports a bad line. `{path:name}` may be written in an `open` path or a `run` program (see [commands.md](commands.md)), and in a download rule (see [downloads.md](downloads.md)). An entry with a name that is not in this file is kept and waits, and the check says to choose the folder on this computer.

`local/commands.jsonc`, `local/menus.toml`, `local/live-folders.toml`, `local/rules.toml`, `local/downloads.toml` and `local/layout.toml`, when they exist, are read by the running browser and by `crescent config check`. Each is laid over the shared file with the same name by id: an entry there replaces the shared one with the same id as a whole. Look there too before you say what an id does on this computer. Put an entry there only when it is for this computer alone: these files never sync. `settings.toml`, `links.toml` and `keybindings.toml` have no `local/` file: do not create one.

## If Crescent will not start

If Crescent will not start, tell the person to start it in safe mode. Do not edit the config folder to guess at a fix until Crescent is open. To find out why it stopped, use the `crescent-diagnose-crash` skill.

On macOS they can hold the Option key while Crescent opens. On every system they can quit and start it with `--crescent-safe-mode`, or set `CRESCENT_SAFE_MODE=1` for that start. Crescent does not read the config folder for that run. Extensions stay on. Profiles, tabs and passwords are unchanged, and so are the files. A dialog names the reason and lists what was not loaded, without opening the files.

**Continue** is the default button. **Restart Normally** starts Crescent with the folder again, even if Option is still held. **Open Config Folder** shows the folder, and never makes it. Crescent also does this by itself, on macOS and Linux only: two starts in a row that each stopped or crashed before they had been open for 60 seconds make the next start a safe-mode start. A copy that was given `--user-data-dir` does not count starts.

While safe mode lasts, `config-status.json` has `safeMode.on` true and `folder` null. Do not treat that as the folder being gone. The files are still in the config folder, unread for this run.

Only the browser skips the folder in safe mode. `crescent config check` always reads it, `CRESCENT_SAFE_MODE` set or not, so the person can still use it to find what is wrong in a file.

## Seeing what the browser saw

`config-status.json` is in Crescent's data folder (on macOS `~/Library/Application Support/Crescent/`). Read it, never write it. It lists each file with its state, errors and warnings, each theme, and how each hook last ended. It is written by the running browser, so it shows what the browser itself made of your edit, including the things `crescent config check` cannot know: the names of the Profiles and Spaces, and the shortcuts saved in Settings.

The full manual is in Crescent's source under `docs/manual/` (the config folder, the command line, keyboard shortcuts, themes, SuperBoost, mods, pages).
