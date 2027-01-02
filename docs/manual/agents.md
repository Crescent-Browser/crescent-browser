<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Crescent and your coding agents

Crescent comes with a small command-line tool, `crescent`, and six skills that teach a coding agent (Claude Code, Codex, Pi, Gemini CLI) how to change Crescent for you. You say "make my links open in the right Space" or "make me a dark green theme", and the agent edits the plain-text files in [your config folder](config-folder.md). Nothing here is needed to use Crescent; it only helps people who already work with an agent.

## Where the tool is

On macOS the tool is inside the app:

```
/Applications/Crescent Browser.app/Contents/MacOS/crescent
```

To run it by the short name, link it into a folder that is on your `PATH`:

```sh
mkdir -p ~/.local/bin
ln -s "/Applications/Crescent Browser.app/Contents/MacOS/crescent" ~/.local/bin/crescent
```

The link keeps working after an update, because the tool finds the files that came with the app from where the app really is, not from where the link is.

Run `crescent --help` to see every command, `crescent <command> --help` to read one command without running it, and `crescent commands --json` to give an agent the whole list as JSON. A command used wrongly prints its help and ends with exit code 2 (a missing value is a usage error: `--dir --json` does not take `--json` as the folder, and a value that starts with a dash is written `--dir=-value`); a command that does not exist ends with 127 and suggests the nearest name. Asking for `--help` never runs the command. If you also give `--json`, a mistake in the command is answered as JSON on the normal output (`ok` false, the `exitCode` and an `error`) instead of as help.

## If Crescent will not start

If Crescent will not start, or it closes as it opens, start it in safe mode. On macOS, hold the Option key while it opens. On every system, quit and start it with `--crescent-safe-mode`, or set `CRESCENT_SAFE_MODE=1` for that start. Crescent does not read the config folder for that run. Extensions stay on. Profiles, tabs and passwords are unchanged, and so are the files. A dialog names the reason and lists what was not loaded. **Continue** is the default. **Restart Normally** starts Crescent with the folder again, even if Option is still held. **Open Config Folder** shows the folder, and never makes it. Crescent also does this by itself, on macOS and Linux only: two starts in a row that each stopped or crashed before they had been open for 60 seconds make the next start a safe-mode start. A copy that was given `--user-data-dir` neither counts starts nor reads the count. While safe mode lasts, `config-status.json` has `safeMode.on` true and `folder` null. That does not mean the folder is gone. See [Safe mode](config-folder.md#safe-mode).

## Checking your files

```sh
crescent config check
```

This reads your config folder the way the browser does (the same files, the same rules, the same limits) and says what is wrong, with the line and column. It changes nothing, not even to fix a mistake. It takes `--dir <folder>` to check another folder (for example a test folder an agent is working in) and `--json` for a program to read. It checks every file that Crescent reads as settings, rules or lists: `settings.toml`, `links.toml`, `rules.toml`, `layout.toml`, `commands.jsonc`, `menus.toml`, `live-folders.toml`, `downloads.toml` and `keybindings.toml`, the files in `local/` but `local/themed.toml`, your modes, your pages with `pages.toml`, your SuperBoosts and your theme folders.

The result is the exit code; the table under "Exit codes" lists every code of every command. A theme counts too when you follow Omarchy: if Omarchy's current theme has a `colors.toml` that the browser would refuse, the check reports it and ends with 1, the same as for a theme of yours.

With `--json` the output has these top-level members: `version`, `command`, `ok`, `exitCode`, `summary` (`kind` and `text`), `problems` (one line each), `warningCount`, `notes`, `folderSource` (`switch`, `environment`, `xdg_config_home`, `home`, `appdata` or `null`), `defaultsFolder`, `status` and `pages`. `status` is the same document the browser writes to `config-status.json` (`folder`, `folderExists`, `folderError`, `files` and `themes`, each file with its state and its errors and warnings). The tool's `status.files` also has `notes` where `keybindings.toml` has some; the browser's `config-status.json` does not carry them yet. `pages` is only in the tool: `schedule` (the state of `pages.toml`, or `null` when there is none; `tz` is `local` or `named`, `default` is `start` or `page`, and `entries` is a count), `pages` (each page's `id`, `state`, `error` with `line` and `column`, `sections`, `needs` and `warnings`), `skipped` (folders that are not read, each with a `name`, `position` and `reason`) and `folderError`. **The pages part of the report never repeats what you wrote.** (The rest of it can: other files' messages may name a key, and the report has the path of the config folder.) It does not print a key, a page's title, a time zone or a page's name in `pages.toml`, an address, a host, a file or script name, a mod's id, a version number or a section's id. A page's `id` is its folder's name, which has to be a page name. `needs` is in counts ("loads from 2 hosts; runs 1 script"). A folder whose name is not a page name has `name` null, and `position` is its place in `pages/` in name order. A section is told by its number.

Two things the tool cannot check, because only the running browser knows them: whether a link rule's site pattern is one the browser accepts, and whether a shortcut clashes with one you set in Settings. The browser still reports those in `config-status.json`. Hooks are not checked by the tool either.

To see what changed in the folder, and to put one file back, use `crescent config history`, `crescent config diff <n>` and `crescent config restore <file> --before <n>`. They are in [The command line](cli.md#changes-to-your-config-folder).

## Mods

A mod is a small Chrome extension in your config folder that can put a side panel, a line in the sidebar or a start page into Crescent. `crescent mods new`, `validate`, `list`, `add`, `update` and `remove` work on its files, and none of them turns a mod on. `remove` needs `--yes`, because what the mod saved goes with it for good. Everything about mods is in [Mods](mods.md), including [`chrome.crescent`](mods.md#what-a-mod-can-call-chromecrescent).

## The running browser

If you have not used the tool before, start with [The command line](cli.md). This part is the full reference.

Some commands are about a Crescent that is running:

```sh
crescent status               # is it running, its version and protocol, and its Profiles
crescent instances            # every running Crescent: process id, channel and data folder
crescent commands list        # Crescent's own commands, and which a script may run
crescent commands run tab.new # run one of Crescent's commands by its id
crescent config reload        # read the config folder again now, and say what is wrong in it
crescent mode set focus       # turn a mode on; also mode off and mode list
crescent theme render --check # what the theme templates would write; also theme render
crescent theme look harbor    # draw a theme that need not be in use, and check its contrast
crescent tabs list            # the tabs; also spaces list, pins list and folders list
crescent tabs open https://example.com/   # also tabs close, archive and mute
crescent spaces switch Work   # also spaces new
crescent pins add https://example.com/    # also tabs move, pin, pins move, folders new and move
crescent open example.com                 # a tab for a script; also back, forward, reload, tab and close
crescent log                  # what scripts have done
```

A running Crescent answers only when you have let it. It is off until you do:

### Let programs talk to the running browser

Turn on **Let programs talk to this browser** in **Settings › Advanced › Scripts**, or add this to `settings.toml` in [your config folder](config-folder.md#settingstoml):

```toml
[scripts]
control = true
```

The switch is off by default while this part of Crescent is being tested. It takes effect as soon as the file is saved: `true` starts listening, and `false`, or taking the line out, stops it and removes the files that a tool uses to find the browser. While it is off there is no socket and no such file, so `status` reports `not_running` and ends with exit code 3, and `instances` does not list that copy. A crash can leave the files behind; Crescent removes them the next time it starts, with the switch on or off. The switch is for the whole browser, not for one Profile. Safe mode does not read the config folder, so the channel is off in safe mode. Windows has no channel.

With it on, a program of your own user can ask the browser these things:

| Request | What the browser does |
| --- | --- |
| `status` | Gives its version, the protocol versions it speaks and its Profiles: each one's folder name and name, whether it is open, and whether it is the active one. |
| `config reload` | Reads the config folder again now, and then answers with each file's state and its problems. `ok` is true when no file has a problem or a warning, and the tool then ends with 0, else with 1. Crescent reads a file by itself soon after you save it; this is for a script that must know that it was read. |
| `mode list`, `mode set` | Lists your [modes](modes.md) and says which one is on, or turns one on in place of the one that is on. The word `off` in place of a mode turns modes off. Nobody is asked, as for a `safe` command. |
| `theme check`, `theme render` | Says what the [theme templates](themes.md#theme-templates) would write, or renders them now, with the theme the browser shows. `theme check` writes nothing. `ok` is false when a template does not render, `local/themed.toml` does not read, a target was refused or could not be written, the note of what was written could not be saved, or the `themed-written` hook is paused. A target left alone because you changed it is not a failure, and no request through here can replace such a file: only **Replace** in Settings > Appearance does. `theme check` and `--check` make and change nothing (the control channel still logs the request). |
| `theme look` | Draws one theme with sample words, light and dark, and measures its contrast. The theme need not be in use, and nothing in the browser changes. As for every verb, the [script log](#the-script-log) gets its line. See [Look at a theme before you use it](themes.md#look-at-a-theme-before-you-use-it). |
| `commands list` | Gives each of Crescent's own commands: its id, its name, its class (`safe`, `ask` or `never`), which says what `commands run` needs for it, and `forScripts`, which is false when `commands run` always refuses it. Your entries of `commands.jsonc` and the panels and pages of mods are not listed: `commands run` does not take them. |
| `commands run` | Runs one command by its id, in the front window of the Profile (or the window named with `--window`). |
| `tabs list`, `spaces list`, `pins list`, `folders list` | Lists the Profile's tabs, Spaces, pins or folders. See [Listing what you have](#listing-what-you-have). |
| `tabs open`, `tabs close`, `tabs archive`, `tabs mute`, `spaces new`, `spaces switch` | Opens, closes or mutes tabs, and makes or shows Spaces. See [Changing tabs and Spaces](#changing-tabs-and-spaces). |
| `tabs move`, `pins add`, `pin`, `pins move`, `folders new`, `folders move` | Moves tabs and pins, adds pins, and makes or moves folders. See [Pins, folders and moves](#pins-folders-and-moves). |
| `open`, `back`, `forward`, `reload`, `close`, `tab list`, `tab new`, `tab select`, `tab close`, `tab adopt` | Opens and moves tabs of a script's own. See [Page sessions](#page-sessions). |
| `snapshot`, `get text`, `get value`, `get attr`, `get title`, `get url`, `get count`, `get box`, `is visible`, `is enabled`, `is checked`, `wait` | Reads a page in a tab of a script's own. See [Reading a page](#reading-a-page). |
| `click`, `dblclick`, `fill`, `type`, `press`, `hover`, `focus`, `select`, `check`, `uncheck`, `scroll`, `scrollintoview`, `find` | Acts on a page in a tab of a script's own. See [Acting on a page](#acting-on-a-page). |
| `screenshot` | Takes a picture of a page in a tab of a script's own. See [Taking a picture of a page](#taking-a-picture-of-a-page). |
| `record start`, `record pause`, `record resume`, `record mark`, `record stop`, `record restart`, `record cancel`, `record status`, `record list`, `record finish` | Films pages and gives a video. See [Recording pages](#recording-pages). |
| `eval` | Runs JavaScript in a page of a throwaway session. See [Throwaway sessions](#throwaway-sessions). |
| `log` | Gives the recent lines of the script log. |

The tool has a command for each of these. `crescent commands` on its own is something else than `crescent commands list`: it lists what the tool itself can do. `crescent mode off` sends `mode set` with the word `off`.

Every other request, `get html` too, is refused with `unsupported`: it is not built yet, and nobody is asked to allow it.

### Running a command

`commands run` takes the id of a command, such as `tab.new`. Its class says what it needs:

- `safe`: nothing, every script may run it. Examples: `tab.new`, `sidebar.toggle`, `page.reload`, `zoom.in`.
- `ask`: your permission, since it acts on what you have open or writes the clipboard. Examples: `url.copy_clean`, `downloads.open`.
- `never`: no script may run it, and you are not asked (`never_allowed`). Examples: `app.quit`, `browsing_data.clear`, `profile.show_menu`.

A command that closes tabs is refused whatever its class (`not_for_scripts`), and you are not asked: "This command closes tabs. Scripts close tabs with tab close or tabs close." That is every command that closes, archives, unloads or discards a tab, or closes a tab group or a window: `tab.archive`, `today.clear`, `tab_group.close`, `split.close_pane` and `window.close`, and `tab.toggle_pin`, since unpinning a pin closes its copy that is a pane of a split view in another window. Every `split.*` command is refused the same way (`not_for_scripts`: "This command works on split views. Scripts do not run it."). `app.quit` is never allowed to a script. Your own keys and menus run them as before. While any window shows the picker of a new split pane, every request that changes anything answers `busy`: opening a tab or a window, closing, moving, selecting, handing over, `commands run` and the rest of the writes. It is refused before anyone is asked and again just before it runs, and a question that waits is not shown over the picker: the request is answered `busy` instead. A tab or a window that a script opens or brings to the front takes a window's focus, and a picker that loses it is dropped with its blank pane. A read that would ask you, such as `tabs list --urls` without the grant to read addresses, answers `busy` too, because the question would take the focus from the picker. Lists, `status` and `log` that need no question still answer. Finish or close the picker first. One limit: if you open a picker while a script's question is already on screen, the command is refused as `busy` when you answer it. Another: `back`, `forward` and `reload` on a page with unsaved changes can bring up the page's own **Leave site?** question later, and if you have opened a picker by then, that question can still close it. `commands list` still gives their class, which says what they would need.

It runs in the front window of the Profile. `--window <number>` names a window by the number that an earlier run gave. A private or Guest window is never used. An id that no command has gives `unknown_command`; a command that cannot run in that window now gives `command_disabled`.

### Listing what you have

Five commands read and change nothing:

| Command | What it lists | Arguments |
| --- | --- | --- |
| **`crescent tabs list`** | The tabs of the Profile's normal windows: id, the window's number, Space, folder, pinned, Favorite, loaded, muted, when it was last viewed, and its split view. | `--space`, `--today`, `--pinned`, `--older-than`, `--urls` |
| **`crescent spaces list`** | The Spaces: id, name, icon, colour, and the windows that show each. | |
| **`crescent pins list`** | Favorites and pins in the sidebar's order: id, Space, folder, Favorite, loaded, split view. Pins that are not loaded are listed too. | `--space`, `--folder`, `--urls` |
| **`crescent folders list`** | The folders of each Space, as a tree. | `--space` |
| **`crescent log`** | The last 200 lines of the script log. | |

Without `--json` each prints a short table. With `--json` it prints every field. All take `--profile`, and list one Profile: the one you name with `--profile`, else the one of the window you used last. They take no `--window`. A private or Guest window is never listed, nor is a pop-up or app window, such as a Quick Window. With no window at all, name the Profile with `--profile`.

**Addresses and titles.** Any script may see the structure: ids, Space and folder names and the flags above. A page's address and title, and a pin's saved address and name, need your permission to read them. Without it they are left out, the reply says `"redacted": ["url", "title"]`, and nothing asks you. Add `--urls` to `tabs list` or `pins list` to ask: Crescent shows its dialog, and if you say **Not now** the command ends with `grant_required`. Once allowed, the lists hold the addresses with or without `--urls`, for as long as the button you pressed says. **Allow once** is one run of the tool, so it needs `--urls` each time.

**A Live Folder named by its feed.** A new Live Folder for a feed takes the feed's title as its name. That is a page's text, so without the permission `folders list`, the `folderPath` of `tabs list` and `pins list`, and the candidates of `ambiguous` call it `Live Folder`, and `"redacted"` lists `"folderName"`. `--folder` then does not find it by the feed's title. Once you rename the folder, your name is shown. A name that is the same as the feed's title is taken for the feed's at its next read, and hidden again. Two cases can show a feed's title without the permission: a folder that an earlier version named shows it until its feed is next read (and keeps showing it if the feed has changed its title since), and on another computer that syncs with this one the folder is an ordinary folder with that name. Rename such a folder if that matters.

The reply has the fields `url`, `title` and `name` (a pin's name, when it has one). An address never holds a user name or password. The other fields are `id`, `window`, `space` and `spaceName`, `folder` and `folderPath`, `split`, `pinned`, `favorite`, `loaded`, `muted` and `lastViewed` (UTC). A field with nothing to say is left out. A Favorite has no Space, since it is in every one.

**Filters.** `--today` keeps the tabs that are not pinned and `--pinned` keeps pinned tabs and Favorites; the two together are refused. `--older-than 7d` (also `12h`, `30m`) keeps tabs last viewed longer ago than that. A tab that was never viewed, one whose time is not known, and one on screen now never match. `--space` takes a Space's id, its name or `active` (the Space of the front window). A Space that is itself named `active` cannot be picked by that name, since the word wins: give its id. `--folder` takes a folder's id or its path of names, such as `Code/Reviews`, and lists what the folders inside it hold too. A Space's list keeps the Favorites.

A name is matched exactly, then without case when only one matches. When two match, the command fails with `ambiguous` and lists them with their ids: use the id.

**Long lists.** A reply is at most 32 MiB. A longer list is cut: it holds the first items that fit, `"truncated": true`, and `"omitted"`, the number left out. `log` keeps the newest lines.

`crescent log` leaves out the `site` of a line, the site of a page, unless you allowed reading addresses. It never asks. With `--profile` it shows that Profile's lines only.

### Changing tabs and Spaces

| Command | What it does | Permission |
| --- | --- | --- |
| **`crescent tabs open <url>`** `[--space S] [--background] [--window W\|new]` | Opens the address in a new Today tab. | None needed (`open`). |
| **`crescent tabs close <id>...`** | Does to each tab what ⌘W does. | Crescent asks you (`tabs.close`). |
| **`crescent tabs archive <id>...`** | Sends Today tabs to the Archive, and refuses anything else. | Crescent asks you (`tabs.close`). |
| **`crescent tabs mute <id>...`** `[--off]` | Mutes the tabs, or unmutes them with `--off`. | Crescent asks you (`organize`). |
| **`crescent spaces new <name>`** `[--switch]` | Makes a Space, with no dialog. | None needed (`spaces.write`). |
| **`crescent spaces switch <space>`** `[--window W]` | Shows a Space in a window. | None needed (`spaces.write`). |

All of them act in one Profile: the one you name with `--profile`, else the Profile of the window named with `--window` (`tabs open` and `spaces switch` take it), else the one of the window you used last. So with a window of another Profile in `--window` and no `--profile`, the command acts in that window's Profile: it is asked about in a window of that Profile and logged under it. A window that is not in the Profile named with `--profile` gives `not_found`. A private or Guest window is never touched, nor is a pop-up or app window.

**Naming a tab.** An `<id>` is the id `tabs list` gives, its first 8 characters or more, or `active`: the selected tab of the front window. When more than one tab's id begins with what you gave, the command fails with `ambiguous` and lists them. Every id is checked before anything is done: if one is unknown, ambiguous or not allowed, **nothing is done** and the reply names it.

**What `close` and `archive` do to each kind of tab.** A script never closes a tab that is in a split view. Take it out of the split view, or close the split view yourself.

| The tab | `tabs close` | `tabs archive` |
| --- | --- | --- |
| A Today tab | Goes to the Archive. | Goes to the Archive. |
| A pin or a Favorite | Left open, in `tabsLeft` with the reason `pinned`. | Refused (`not_archivable`). |
| A tab in a split view, in Today or pinned | Refused (`tab_in_split`). | Refused (`tab_in_split`). |
| A tab whose page asks before it is left | Left open, in `tabsLeft` with the reason `would_ask`. | The same. |
| The last tab of a tab group | Refused (`not_archivable`). | Refused. |

A script never closes or unloads a pin, however it names the tab (by its id, by `active`, or as a session's tab), and whichever copy it is: the open one, or the one that waits unloaded in another window. A pinned tab with no saved address is a pin too.

**Tab groups.** A group whose last tab closes is deleted, and a saved or shared group goes with it. Crescent asks you before that; a script cannot answer for you. So a request that would leave any tab group with no tab is refused, and nothing is done. Close that tab in Crescent. A group with other tabs left loses only the tabs you name.

**A pin in several windows.** Each window of a Profile has its own copy of a pin, and all the copies have one id. `close` leaves every copy as it is. `mute` and `mute --off` set **every** copy. `archive` refuses the pin, so no copy changes.

**What is replied.** For each tab, its `id`, the `windows` where something was done and a `result`: `closed`, `archived`, `muted`, `unmuted` or `refused`. A close is over when the reply comes: a script's close never waits. A tab that was not closed is listed under `tabsLeft` with `id` and a `reason`: `split_view` (a pane of a split view), `pinned` (a pin, whoever holds it) or `would_ask` (its page asks before it is left, or has something to run first; close it in Crescent yourself). `refused` has a `why`, and the command then ends with 1.

**The Archive.** A tab that a script closes or archives goes to the Archive like one you close. Its record says that a script did it (`script:cli`). The Archive page does not show this yet.

**Opening.** `tabs open` opens `http` and `https` addresses only, written in full. Anything else, such as `file:`, `javascript:`, `data:` or `chrome:`, is refused (`bad_args`). The tab is selected in the front window of the Profile, which shows the tab's Space. `--background` leaves what you see as it is. `--window <number>` names a window, and `--window new` opens a new one, with your pins, as ⌘N does. A window that is already open is not brought to the front. The reply holds the new tab's `id` and `window`. It holds the `url` only when you have allowed reading addresses; the command never asks for that. An address that is not valid, or is longer than Chromium takes (2 MiB once written out), is refused (`bad_args`). If Crescent cannot start loading an address, the command fails with `navigation_failed` and leaves no tab.

**Spaces.** `spaces new` takes a name of 1 to 256 characters. Two Spaces may have one name, as in Crescent. Every window of the Profile lists the new Space. `--switch` also shows it in the front window. `spaces switch` takes a Space's name, its id or `active` (the Space of the front window), matched as for `tabs list --space`. A Space with no open tab gets a new one, as when you switch to it yourself. A window that cannot change Spaces gives `command_disabled`.

### Pins, folders and moves

| Command | What it does | Permission |
| --- | --- | --- |
| **`crescent tabs move <id>... --space S`** `[--folder F] [--pin]` | Moves tabs to a Space, as the sidebar's **Move To** does. With `--folder` or `--pin` they become pins there. | Crescent asks you (`organize`). |
| **`crescent pins add <url>`** `[--space S] [--folder F] [--name N] [--favorite]` | Adds a pin that is not loaded. | None needed (`pins.add`). |
| **`crescent pin <tab>`** `[--folder F]` | Pins an open tab where it is, and puts it in a folder. | Crescent asks you (`organize`). |
| **`crescent pins move <id> --space S`**, **`crescent pins move <id> --folder F`** | Moves a pin to another Space or folder. Give either option, or both. | Crescent asks you (`organize`). |
| **`crescent folders new <name>`** `[--space S] [--parent F]` | Makes a folder. | None needed (`pins.add`). |
| **`crescent folders move <folder> --parent P`** | Puts a folder inside another. `--parent ""` puts it at the top of its Space. | Crescent asks you (`organize`). |

Every change shows at once in every window of the Profile, with two exceptions. When many tabs become pins at once, the other windows get their copies 25 at a time, and those after the first 25 come a moment after the reply. While a session is being restored, the other windows catch up when the restore is done, or after about a minute. Every change syncs as your own change in the sidebar does. They act in one Profile: the one you name with `--profile`, else the one of the window you used last. A private or Guest window is never touched. A script cannot yet delete, rename or reorder a pin or a folder.

**Naming a tab or a folder.** A tab or a pin is named as for `tabs close`. A folder is named by its id or by its path of names, such as `Code/Reviews`, as for `pins list --folder`: a folder inside another is not found by its own name alone. Where you give `--space`, the folder is looked for in that Space. Without it, `pins add` and `folders new` look in every Space and use the folder's Space. `tabs move` needs `--space`, `pin` looks in the tab's Space, `pins move` in the pin's, and `folders move` looks for the new parent in the folder's Space. When two folders match, the command fails with `ambiguous` and lists them: use the id. With neither a Space nor a folder, a new pin or folder goes in the Space the front window shows.

**What the moves do.** Every id is checked first: if one is unknown, ambiguous or cannot be moved, **nothing is done**.

| What you name | `tabs move` | `pins move` |
| --- | --- | --- |
| A Today tab | Moves to another Space and stays in Today. With `--pin` or `--folder` it becomes a pin. In its own Space without either, `unchanged`. | Refused: it is not a pin. |
| A pin | Stays a pin. Goes into `--folder`, or to the top of the Space without one. | The same. |
| A pin already in that place | `unchanged`. | `unchanged`. |
| A Favorite, a pane of a split view, a tab of a tab group, an item of a Live Folder | Refused (`bad_args`). | Refused. |

These are the things **Move To** does not offer to move. `--folder ""` is the top of the Space. The folder used is listed under **Recent** in the Move To panel, as if you had picked it there.

**What the window shows.** Several tabs move as one selection, as in **Move To**: the order of the ids does not matter. As after **Move To**, the window that holds them and shows the Space they leave goes with them. It stays on the tab that was in front when that one moved, else it opens the first of the moved tabs in the sidebar's order, a pin before a Today tab. A pin that is not loaded loads when it is opened like this. A snoozed pin stays asleep, so when you move only snoozed pins, the window shows what it showed. Another window that had a moved pin in front shows another tab of its own Space, and does not move; with no awake tab left there, it shows a new tab of that Space. A window with a question open, such as whether to close or to leave a page, or with a dialog on the page in front, is not switched: it can go on showing the moved page. Tabs of a Space the window does not show move without switching it.

A pin has a copy in each window of the Profile, all with one id. The move is made in the window you used last that holds it, and the other copies follow. The order of the pins can differ between windows. Where another window has the pin in a split view and the move takes it away from the page beside it, that split view is separated. While that window has a question or a dialog open, its copy stays where it is, and moves once you have answered.

`pins list` also shows pins that no window has opened yet, such as imported pins of a Space you have not shown. `pins move` answers `refused` for one of these, with `why`: show its Space in Crescent, then run it again.

`pin` pins a Today tab where it is, as ⌘D does, then puts it in the folder. It never unpins: for a pin or a Favorite it replies `unchanged`, and refuses (`bad_args`) when you ask for a folder the pin is not in. A pane of a split view and a tab of a tab group are refused; pin those yourself. To pin a tab of another Space, name it by its id: that window keeps showing what it shows.

**Adding a pin.** `pins add` takes `http` and `https` addresses written in full, as `tabs open` does. A user name and password in the address are not kept. The pin is not loaded until you open it, and until then the sidebar shows its address, so give it `--name` if you want something shorter. `--favorite` makes a Favorite, which is in every Space, so it takes no `--space` or `--folder`. The same address added twice makes two pins. An address of more than 64,489 bytes, written out, is refused (`bad_args`): Crescent could not keep it over a restart. It needs a window of the Profile to be open (`no_window`). The reply has the new pin's `id`. It holds the `url` only when you have allowed reading addresses.

**Folders.** A name is 1 to 256 characters, and two folders may have one name, as in Crescent. A folder moves within its Space, and takes what it holds with it. Moving it into itself, into a folder it holds or into another Space is refused (`bad_args`). Folders go at most 32 deep inside one another (`limit_reached`).

**Live Folders.** A Live Folder can be the target of `--folder` and `--parent`, and can itself be moved, as in the sidebar. What you put in it is your own pin or folder, above the feed's items. The feed's items themselves are not moved.

**What is replied.** `tabs move` and `pin` reply `tabs`, and `pins move` replies `pins`: for each, its `id`, a `result` (`moved`, `pinned`, `unchanged` or `refused`), the `window` where it was done, and `why` for the last two. `refused` means Crescent could not do it, for example because the tab closed meanwhile, and the command then ends with 1. `pins add` and `folders new` reply the new `id`, and `folders move` replies `moved` or `unchanged`. No reply holds a title or a folder's name. The candidates of `ambiguous` call a Live Folder named by its feed `Live Folder` unless you allowed reading addresses.

### Page sessions

A **page session** is a set of tabs that a script works in. It is how a script opens pages and moves through them without touching the tabs you use. A session opens pages, moves through them and reads them (see [Reading a page](#reading-a-page)). It also acts on them (see [Acting on a page](#acting-on-a-page)). A script never runs its own JavaScript in your pages: `eval` works only in a [throwaway session](#throwaway-sessions), which has nothing of yours.

| Command | What it does | Permission |
| --- | --- | --- |
| **`crescent open <url>`** (also `goto`, `navigate`) `[--focus] [--isolated]` | Loads the address in the session's active tab. With no tab, opens the first one. | None for a new tab or a tab the session opened. A tab you handed over needs **Read and control** of the site it shows. |
| **`crescent back`**, **`forward`**, **`reload`** | Moves the session's active tab. | **Read and control** of the site it shows. |
| **`crescent tab`** | Lists the session's tabs. | None. |
| **`crescent tab new [url]`** `[--label L] [--focus] [--isolated]` | Opens another tab and makes it the active one. | None. |
| **`crescent tab <tN\|label>`** | Makes that tab the active one. | None. |
| **`crescent tab close [tN\|label]`** | Closes a tab, the active one by default. | None for a tab the session opened. A tab you handed over needs `tabs.close`. |
| **`crescent tab adopt <id\|active>`** | Hands the session a tab you have open. | Crescent asks you when the session first takes the tab. |
| **`crescent close`** `[--tabs]` | Ends the session. With `--tabs` it first closes the tabs the session opened. | None. |

All take `--session <name>` (the default name is `default`), `--profile` and `--json`. A name is 1 to 64 letters, digits, `.`, `-` and `_`.

**Which tabs a session may touch.** Only the tabs it opened, and the ones you handed over with `tab adopt`. A tab belongs to one session at a time (`tab_locked`). A private or Guest window, a pop-up or app window and another Profile are never used.

**One tab, not one address or one pin.** A session holds the very tab it opened or you handed over, also after you move it to another window and after it is unloaded. Once that tab is closed it is gone for the session: a tab you restore is a new one, with no number. A pin has a copy in each window, and a session holds only the one you were asked about.

**Tab ids.** The tabs of a session are `t1`, `t2`, and so on. A number is never given twice in a session: after you close `t2`, the next tab is `t3`, and naming `t2` gives `tab_gone`. So does naming a tab you took back with **Stop**, or one that a close left open; the message says which. After a session ends (**Stop all scripts**, `crescent close`, an hour with no call, quit), a new session of the same name starts again at `t1`. A tab may also have a label (`--label docs`): it starts with a letter, holds letters, digits, `-` and `_`, and is not like `t1`. `tabs close`, `tabs archive`, `tabs mute`, `tabs move` and `pin` also take a session's `t1`, with `--session`. `pin` with no tab pins the session's active one. A `t1` stands for that one tab: another copy of the same pin is left alone, which the pin's id would not do. `pins move` moves a pin in every window, so it takes the pin's id and refuses a `t1`. For the same reason `tabs move` refuses a `t1` that is a pin: give it the pin's id, which the refusal names.

**Where the tabs are.** They are ordinary Today tabs of the window you used last. They open behind the tab you are looking at. `--focus` shows the tab and brings its window forward. You can close, move or pin them like any other tab. A tab you close leaves the session.

**A tab that a page opens.** When a command such as `click` or `press` makes the page open a new tab, that tab is the session's: `crescent tab` lists it with the next number, and `crescent tab t2` makes it the active one. It opens behind the tab you are looking at and not in a Peek, has the border and **Stop**, and `tab close` and `close --tabs` treat it as a tab the session opened. It gives the script no right to the site in it: Crescent asks about that site as about any other, and until then the list shows no address or title. It stays yours, and opens as it always does, in these cases:

* You clicked, typed or touched that page yourself in the five seconds before, or you hold a mouse button or a finger down while the command clicks. Crescent does not guess whose click it was.
* A screen reader pressed something in that page in the five seconds before. A screen reader's press counts as yours. If it comes in the two seconds after the command's click, before the page has answered it, Crescent can take it for the command's. A choice in a menu of the system's, a drop and dictated text are like a screen reader's press.
* The page takes more than two seconds to react to the click or the key.
* The page opens it more than five seconds after the command, or opens a second one after the same click.
* It is a window with a size of its own (a pop-up), or not an `http`, `https` or blank page.
* The session has 20 tabs or more, or no longer has the tab the page came from. `tab new` still opens tabs past 20.

A link that turns out to be a download starts the download, and its empty tab closes. A tab that an extension opens by itself, with the browser's own calls for extensions, is not the session's. A script that an extension runs inside the page is different: when it opens a tab on the command's click, Crescent cannot tell it from the page, and the tab is the session's.

**Addresses.** `open` and `tab new` take `http` and `https` addresses, and `about:blank`. The tool puts `https://` before an address with no scheme, such as `example.com` or `localhost:3000`.

**What is replied.** The `tab` id, and `"loaded": true` when the page finished loading. After about 25 seconds the command stops waiting and replies `"loaded": false`. The `url` and `title` are in the reply only when you have allowed reading them: by `tabs.read`, or by allowing the page's site. They are of the page you asked for, so a reply sent before that page is there has neither. A page that does not load gives `navigation_failed` and stays in the session; so does a load that another navigation replaces, or that is stopped, before a page is there. Once the page asked for is there, only that page decides the answer. If another takes its place before it has loaded (a redirect by script, a link you click), the reply says `"loaded": false`, with the address and title of the page asked for. A crashed or discarded page gives it too, and so does a `reload` that would send a form again: Crescent asks you, and the command does not wait. `back` or `forward` with nowhere to go gives the same code. A `back` or `forward` that moves only a frame inside the page, or that does not start, replies `"loaded": false` with no address or title, also when the frame has arrived. So does one that is given up before it commits, whatever the browser says of it, because the browser may start that step again as another kind (a page from the back cache that would not restore, a step in the same document that needs a new one): Crescent does not follow what comes next, and never answers with an error. A command whose session no longer has the tab when the page arrives gets `tab_gone`.

**Closing.** A script's close never waits. As it runs, Crescent looks at the tab again: if the tab is in a split view, is a pin (whoever holds it, and however the call named it: also the copy that waits unloaded), has a page that asks before it is left (or has an unload handler to run), or is in a window that is itself closing and waits on a page, nothing is done to it. A tab of a window that is closing answers as a page that would ask does: `tab_would_ask`, or `would_ask` under `tabsLeft`. Any other tab leaves the strip in that same moment. A page that would ask is refused: `tab close` answers `tab_would_ask` ("This tab's page asks before it is left, and a script does not answer that. Close the tab in Crescent yourself."), and the session keeps the tab. `tabs close` and `tabs archive` leave it open and list it under `tabsLeft` with the reason `would_ask`. `close --tabs` leaves it too, lists it under `tabsLeft` with that reason and lets the session go of it. A script never closes a pin that its session holds. `tab close` of one is refused (`tab_pinned`): "This tab is a pin. A script does not close a pin: close it in Crescent, or take it out of the pins first." So is `tabs close t2` of it, but `tabs close` first asks for your allow to close tabs, as it always does, and refuses the pin only after you give it. `close --tabs` closes the session's other tabs and leaves each pin open; the session lets it go, and the reply lists it in `tabsLeft` with the reason `pinned`. `tabs close` of a pin, named by its id or by `active`, leaves it open and lists it under `tabsLeft` with the reason `pinned`. A script never closes a tab that is in a split view. `tab close` of one is refused (`tab_in_split`): "This tab is in a split view. Take it out of the split view, or close the split view yourself." `close --tabs` closes the session's other tabs and leaves each tab that is in a split view open; the session lets it go, and the reply lists it in `tabsLeft` with the reason `split_view`. A tab that is a pane when `close --tabs` runs is left, also when it was not one when you opened it. `tab close` and `close --tabs` are refused too when they would take every tab of a tab group. A tab that goes on its own before the reply, not by this close, is not said to have been closed by it: `tab close` answers `tab_gone`. A tab that joins a split view or is pinned between the first look and the close is looked at again as the close runs: it is not closed, the session keeps it, and `tab close` answers `tab_in_split` or `tab_pinned`; `tabs close` lists it under `tabsLeft`, and `close --tabs` lists it there and lets the session go of it.

**When a session ends.** On `crescent close`, after an hour with no call, when you press **Stop all scripts** or, for that script, **Stop this script** in Settings, when you turn the channel off, and when you quit. Ending a session ends what you allowed it. A dialog still waiting to be answered for it goes away, and that command says `tab_gone`. So does a command still waiting while Crescent reads what you allowed; it does not start the session again. Such a command also says `tab_gone`, and does nothing, if its session moves to another tab before it can run. The tabs stay open unless you asked for `--tabs`. A Profile has at most four sessions.

**The session's key.** The reply that starts a session also carries a secret, its key. The tool prints it as a line to run:

```sh
export CRESCENT_SESSION_KEY=…
```

With `--json` it is the field `sessionKey`. Set it in the shell that goes on using the session. It matters for one thing: **Allow for this script session** lasts across runs of the tool only for a caller that shows the key. Without it, what you allow lasts for that one run. The key is never put in a command line or in the script log. It does not protect the tabs.

**A session's name is not a secret.** Two scripts that use the same name share that session's tabs. Every program that holds the channel's key is trusted to do what needs no permission. A tab you hand over and control of a site still need your permission: it is kept for the session's key, or given for one run with **Allow once** without it.

#### Allowing a site

A script needs your permission to control what a page does, even in a tab it opened itself. Permission is for one **site**: the scheme and the registrable domain, so `https://example.com` covers `https://docs.example.com`, and not `http://example.com`. Crescent asks when a script first needs it. The dialog names the site and the tab, and has two choices:

* **Read only: see the page, take pictures of it** (`page.read`), selected to begin with;
* **Read and control: also click, type and submit** (`page.act`).

A command that needs **Read and control**, such as `reload`, is still refused if you allow **Read only**.

| Button | What it allows |
| --- | --- |
| **Allow until I quit** | Every script, on this site, until you quit Crescent. |
| **Allow for this script session** | This session, until it closes, you press Stop, 15 minutes pass with no use, or 4 hours pass. A caller that did not show the session's key is offered **Allow once** instead. |
| **Not now** (the default) | Nothing. Crescent does not ask for the same thing again for ten minutes. |

**Allow once** is for one run of the tool and for the session it was asked about.

There is no **Always allow** for a site. A script that is refused gets `site_not_allowed` (exit code 4) with the `site`. If a tab the script controls goes to another site, the next command that acts on it asks for that site.

What you answer is about the tab you were asked about. If, while the dialog is open, the session moves to another tab, or that tab closes or goes to another site (or the session ends, which takes the dialog away), the command does nothing and says so (`tab_gone`), and your answer is not kept: run it again.

#### Handing a tab over

`crescent tab adopt active` asks you whether the script may use the tab you are looking at. The dialog shows its title. **Let it use this tab** hands it over for this session; nothing is remembered. It does not allow the site: acting on the page still asks. For a pin, `active` means the copy in the window in front, and an id means a loaded copy in the window you used last. While a private or Guest window of any Profile is open and not minimized, `tab adopt` is refused (`private_window`) and nothing asks you. That holds whether the script says `active` or names a tab, whether or not the session holds that tab already, and whether the window is in front or behind: what you are looking at may be in that window, and Crescent does not guess. Minimize or close the window to hand a tab over. If a private or Guest window opens while the question is on screen, or while other questions wait, the question goes away and the call is refused the same way. A private window that you restore from the Dock while the question is on screen does not take it away: answer **Not now**. Only a web page can be handed over, not Crescent's own pages, an extension's page, a file, or Crescent's account pages.

#### What you see, and how to stop it

While a session holds a tab:

* the tab's row in the sidebar shows a script mark, where the sound mark is (a tab that plays sound shows the sound mark);
* the page has a border in the accent colour;
* the bar above the page says **A script is using this tab · Stop**;
* the foot of the sidebar says how many scripts are connected, such as **1 script connected**, with **Stop all scripts** in its menu.

**Nothing you saved is filled in while a script holds the tab.** Crescent fills in no password and no card there, shows no suggestions under a field (passwords, cards, addresses, what you typed before, or the page's own list), and does not offer to save what is typed. It works again when the script lets go of the tab, but a sign-in form that loaded meanwhile gets your password after a reload only. In a tab you hand over, what was filled in before stays in the page, and a script that presses **Sign in** there signs in with it.

**Stop** takes the tab away from its session and ends what you allowed that session on the tab's site. A command of that session that is waiting for your answer or for its page ends, and the question goes away. A page's own **Leave site?** question stays on screen, and your answer to it still closes or keeps the tab. **Stop all scripts** ends every session and closes every connection; a request already on its way does nothing, and no reply that had not gone is sent. It also ends what you allowed for one run or for a session. What you allowed **until you quit** stays: a new command can use it without asking again. Quit Crescent to end it.

### Throwaway sessions

`crescent open --isolated <url>` (or `tab new --isolated`) starts a session in a window of its own that has nothing of yours: no cookie, no sign-in, no saved password or card, no extension, no mod and no SuperBoost, and it does not sign in to a site with your computer's account or with a certificate of yours. It is for a script that checks a page you are building, or a site that needs no sign-in. Nothing in it is yours, so Crescent does not ask about any site in it, and `eval` works there.

```sh
crescent open --isolated http://localhost:3000 --session check
crescent snapshot -i --session check
crescent eval "document.querySelectorAll('li').length" --session check
crescent close --session check
```

**The name finds it.** Give `--isolated` once. The commands after it find the session by `--session`, and every command of [Page sessions](#page-sessions), [Reading a page](#reading-a-page) and [Acting on a page](#acting-on-a-page) works there but `tab adopt`: a throwaway session takes no tab of yours. A name is one session, of either kind: `--isolated` with the name of a session in your Profile is `bad_args`. A Profile has at most four sessions, throwaway ones included.

**`crescent eval <script>`** runs JavaScript in the page, as the page's own scripts do, and prints what the last expression gives, as JSON. A promise is waited for.

* In your own Profile it is always refused (`eval_not_allowed`, exit code 4), whatever you have allowed, and Crescent does not ask. A private window is not a throwaway session: no script reaches one.
* A script is at most 256 KiB. It may take ten seconds (`timeout`) and give back 1 MiB (`too_large`). What it did until then stays done.
* A script that throws gives `eval_failed` with what it threw. So does one that gives back what JSON does not have, such as `NaN`, a `BigInt` or an object that holds itself. `undefined` is printed as `null`. The names in an object are printed in alphabetical order.
* If the page goes to another page before the script ends, the command gives `navigation_failed`.

**What you see.** The window says **Script session** in its title and in the bar above the page, and its pages have the same border and **Stop** as any page a script holds. It opens behind the window you are using, unless the script gives `--focus`. Every tab in it is the session's: a pop-up, a new tab its page opens, and one that you open there yourself.

**Downloads** in it go to a folder of the session's own, which is deleted with it, and no download asks where to save. Copy what you want to keep before the session ends. When your organization decides where downloads go, or that each one asks, there are none in a throwaway session.

**When it ends.** On `crescent close` (all of it goes, with no page asked), when its last tab or its window is closed, when you press **Stop** on any of its pages or **Stop all scripts**, after an hour with no call, when you turn the channel off, and when you quit. Its window closes, and its cookies, storage and downloads are gone. If Crescent crashes, it deletes a download folder that was left the next time it starts. On Linux, closing the last window quits Crescent. So when a session ends while its window is the only one and downloads of yours go on, the window stays until they are done or you open another window. Then it closes by itself, and with no other window open Crescent quits. A paused download is not done, so it keeps the window open: resume it or cancel it. No script reaches the window while it waits, and you can close it yourself: Crescent asks about the downloads first. When it ended any other way than by `close`, the next command with its name gives `tab_gone` instead of going on in your own Profile; `crescent close` frees the name.

**What it still has of yours.** A throwaway session goes through your network, your proxy and your content blocking, and it keeps what you have set for sites (a site you block from using the camera is blocked there too), as a private window does. It cannot be started where private windows are turned off, and it needs one of your normal windows open.

### Reading a page

A script reads a page with `snapshot`, `get`, `is` and `wait`, in the active tab of its session (`crescent tab <tN>` makes another tab the active one). They read; they never click, type or change the page. Each needs **Read only** of the page's site at least (see [Allowing a site](#allowing-a-site)). A tab whose site you have not allowed makes Crescent ask, as for `reload`; if you say **Not now**, the command ends with `site_not_allowed`.

| Command | What it gives |
| --- | --- |
| **`crescent snapshot`** `[-i]` | The page as a tree of text, one line for each thing on it, with a reference such as `@e3` on each thing a script may name later. `-i` (`--interactive`) lists only the things you can act on, such as links, buttons and fields. |
| **`crescent get text <what>`** | The text of an element. |
| **`crescent get html`** | Not in this version of Crescent. It answers `unsupported`, with or without a selector, and nothing is asked of the page. |
| **`crescent get value <what>`** | What a plain field holds: a text area, a menu, or an input for text, a search, an email, an address, a phone number, a number, a range, a date or time, or a colour. Nothing else, and never a secret (see below). |
| **`crescent get attr <what> <name>`** | One attribute of an element, from the list below. Any other name is `unsupported`. |
| **`crescent get title`**, **`get url`** | The tab's title and address. |
| **`crescent get count <selector>`** | How many elements match a CSS selector. It stops at 10 000 and then says `10000+`. |
| **`crescent get box <what>`** | Where an element is: `x`, `y`, `width` and `height`, in CSS pixels. |
| **`crescent is visible\|enabled\|checked <what>`** | `true` or `false`. |
| **`crescent wait <what>`**, **`wait <ms>`**, **`wait --text T`**, **`wait --url GLOB`**, **`wait --load load\|domcontentloaded`** `[--timeout MS]` | Waits until an element shows up, a time has passed, the text is on the page, the tab's address matches, or the page has loaded. |

`<what>` is a reference from the last snapshot of that tab (`@e3`) or a CSS selector (`h1`, `#name`). `get count` takes only a selector. All take `--session`, `--profile` and `--json`.

**References.** A snapshot gives each thing a reference, `@e1`, `@e2` and so on. A reference belongs to one snapshot of one tab of one session, in one document. A new snapshot of the tab replaces the old references; a page that goes to another address or is loaded again ends them. A number is used once in a run of Crescent: no tab and no session is ever given a number that another had, so a script cannot act on the wrong element by mistake. A reference that is not the tab's current one, or that another tab or another session was given, is refused with `unknown_ref` (exit code 1), before anyone is asked. Take a new snapshot after the page changes. A reference whose element has left the page is also `unknown_ref`.

**What is never shown.** A snapshot never shows what a person typed. For a field (an input, a text area, a menu, or anything that can be edited, with what is inside it), it shows its role and its name, and `[filled]` when it holds something, but never the value. What is typed into a field is not in `get text` either.

**Names.** A snapshot shows a thing's name only when every place the name comes from is one that Crescent knows to be plain: the thing's own `aria-label`, `title`, `alt` or `placeholder`, or its text. A name that comes from another element (a `<label>`, `aria-labelledby`), from a place Crescent does not know, or from a page that does not say where, is left out, and so is the name of anything that has a field inside it.

**What a selector may be.** A selector is read by Crescent, not passed on. It may have: a tag, `#id`, `.class` and `*`; an attribute from the list below, alone or compared with `=`, `~=`, `|=`, `^=`, `$=` or `*=` (a value is a word or in quotes, and may end with ` i`); the joins space, `>`, `+` and `~`; several selectors with `,`; and the pseudo-classes `:checked`, `:disabled`, `:enabled`, `:first-child`, `:last-child`, `:only-child`, `:first-of-type`, `:last-of-type`, `:nth-child()` and `:nth-of-type()` (with a number, `2n+1`, `odd` or `even`). Anything else is `bad_selector` (exit code 2), before anything is sent: a comment, a backslash, a namespace, any other pseudo-class or pseudo-element, `:not`, `:is`, `:where`, `:has`, and a selector over 512 bytes.

**What an attribute may be.** `id`, `class`, `name`, `type`, `role`, `href`, `src`, `alt`, `title`, `lang`, `dir`, `for`, `target`, `rel`, `width`, `height`, `colspan`, `rowspan`, `placeholder`, `disabled`, `checked`, `required`, `readonly`, `hidden`, `tabindex`, and `aria-*` except `aria-valuenow`, `aria-valuetext` and `aria-describedby`. It is the same list for `get attr` and for a selector, on every element.

**`get value`.** It reads the controls named above, in one step that checks the field and reads it. It says `secret_field` when the field's `autocomplete` has a word other than: `on`, `off`, `email`, `url`, `tel`, `name`, `given-name`, `family-name`, `country`, `postal-code`, `address-…`, `organization`, `language`, `bday` and `sex`; or when its name, its id or its `autocomplete` holds `pass`, `pwd`, `pin`, `otp`, `code`, `token`, `secret`, `key`, `auth`, `card`, `cc`, `cvv`, `cvc`, `iban`, `ssn` or `account`. A field that is edited as rich text, a password, a hidden field and any other kind of control are not read. The log records the verb, the tab and the site, and none of the text, selector, address or reference a script asked about.

**Frames.** Crescent never reads inside a frame, of the page's origin or of another. A frame is one line, such as `- iframe "Ads" [ref=e2]`, and nothing in it is read, named or given a reference, by any command. A reference stays in the page's own document: one whose element is in another document is `unknown_ref`.

**The site and the page.** What a script reads is of the site you allowed, in the document it was asked of. The site is the scheme and the registered domain: `https://a.example.com` and `https://b.example.com:8443` are one site, and `https://other.example` is another and needs its own answer. If the tab goes to another site while the command is under way, the command ends with `site_not_allowed`, and nothing it read is given; run it again to be asked about the new site. If the tab has another document, also when it is the same page loaded again, a command ends with `navigation_failed` (or `unknown_ref` for a reference), and so does a `wait`, except `wait --url`, which waits for the tab's address. A page that is in the middle of going to another document is not read: the command ends with `navigation_failed`, and nothing is sent to it. The log names the site that was allowed, not where the tab went.

**Long pages.** A snapshot is cut at 2 MiB and a line at 400 bytes, and `get text` at 1 MiB. A reply that was cut has `"truncated": true`, and the tool says so. A page with more than 20 000 elements is too large to read: the command answers `too_large` ("The page is too large to read.") without asking for the tree. So does a page that tells the browser more than 8 MiB in one answer. Each look into the page stops after a number of elements and 250 milliseconds; a text that was cut says so, and `get value` gives an error. When the person who runs the command goes away, the read stops at once.

**Known limits of this version.** `get html` is not there. Frames are never read. A snapshot shows no value of a field, only `[filled]`. A thing wrapped in its `<label>`, or named by `aria-labelledby`, has no name in a snapshot. `get value` also refuses a field whose name has `code`, `key`, `pin` or `account` in it, such as `postal-code`, though it holds nothing secret. A selector cannot use an attribute value without quotes that is not a word (`[colspan="2"]` works, `[colspan=2]` does not). `wait --load networkidle` is not there.

**`wait`.** Gives up after `--timeout` milliseconds (25 000 by default, at most 60 000) with `timeout` (exit code 1). `wait <ms>` just waits that long, up to 60 000, and needs no tab and no site. A `wait` for an element, text or load ends with `navigation_failed` if the tab has another document than the one it began on. The reply says what was waited for (`waited`) and how long it took (`ms`).

**What is replied.** `snapshot` replies `snapshot` (the text), `refs` (each reference and its role) and `refsValid`. `get` replies the one thing it read (`text`, `value`, `title`, `url`, `count`, or `x`, `y`, `width` and `height`), and `is` replies `visible`, `enabled` or `checked`. `is visible` of an element that is not there is `false`; the others, and `get`, say `not_found`. A CSS selector that is not one is `bad_args`, and one outside the grammar above is `bad_selector`. A tab that is not on the web (a Crescent page, `about:blank`, a file) is `unsupported`, and one that is not loaded yet, such as a tab waiting in the background, is `navigation_failed` except for `get url` and `get title`. A tab that goes away while it is read, or that you take back with **Stop**, ends the command with `tab_gone`.

### Taking a picture of a page

`crescent screenshot` takes a picture of the active tab of the session, also when that tab is behind yours, and prints the full path of the PNG file it wrote. `--full` takes the whole page, not only what its view shows.

```sh
crescent screenshot
crescent screenshot page.png --full
```

* It needs **Read only** of the page's site, as the commands above do. In a throwaway session nobody is asked.
* A picture shows all that the page shows: what you typed in it, and what other sites show in frames of it. A page that you would not let a script read is one it should not picture either.
* The tool writes the file, not the browser, so it can only write where your terminal can. The browser is not told the path.
* It writes a **new** file that only you can read. If something is at the path already, the command ends with exit code 2 before Crescent is asked, and what is there stays as it is. The folder has to be there. Without a path, the picture goes to a new folder in your temporary folder, which your system empties from time to time.
* A picture of a whole page is at most 16 000 pixels a side and 32 million in all, counted as your screen counts them (twice as many each way on a Retina display). A longer page is cut at the bottom, and the command says so (`"cut": true` with `--json`). While it is taken, the page can jump for a moment if you are looking at it.
* The tool cannot take a picture of a page that your organization protects from screenshots (`not_for_scripts`, exit code 4). A picture whose file would be over about 18 MB is `too_large`.
* One picture of a tab is taken at a time. A second command, or one that acts on the tab meanwhile, gets `busy`.

### Recording pages

`crescent record` films pages while something is done in them, and makes a video of it with a cursor, zoom and captions. macOS only so far.

```sh
crescent record start --session demo
crescent record mark "Add a customer"
crescent click "#new" --session demo
crescent record stop demo.mp4
```

* **What is filmed.** Without `--window`, the film goes with the pages that are worked in, also in tabs behind yours. It begins at the active tab of the session, or at the page you see when the session has none. It does not matter which tool works there: `crescent`, or another program that drives the browser. With `--window` it films the page area of your window, as you see it. The film stays in the Profile it began in, and never goes into a private window unless that is the throwaway session it began in.
* **What you are asked.** `record start` asks you, and the answer is never kept for always: a film shows whatever page comes up while it runs. In a throwaway session nobody is asked. What follows asks nobody, and works only on recordings that a script started; those belong to all scripts together, so one can stop or finish what another filmed. Crescent shows that it is filming for as long as it does, and you can stop it there.
* **Sound.** `--sound` records what the filmed pages play too, unless the tab is muted or its site's sound is blocked. Never your microphone. Such a video keeps its waits, since cutting them would cut the sound. Where the picture stands still a moment to show a press, the sound is silent for that moment.
* **What is left out.** What is in password, card and one-time-code fields is not in the film, nor are card numbers and well-known kinds of keys that a page shows as plain text (see [What is filmed](recording.md#what-is-filmed)), and what was typed is in no list. A page can still show another secret as plain text.
* **How long.** It ends by itself after ten minutes, or after `--longest` seconds (3600 at most). `record restart` begins again with what is left of that time. **Stop all scripts**, **Stop this script** and the end of the session it films end it too. What was filmed is kept.
* **The video.** `record stop` prints where it is. With a path, the tool copies it there: a new file that only you can read, never over one that is there. Crescent keeps its own copy for seven days, and `record list` lists those.
* **The look.** `--background dawn`, `dusk`, `night` or `paper` shows the page as a window on a background. `--margin narrow`, `medium` or `wide` says how much of it shows around the window, and `--title` writes in the title bar. `--no-zoom`, `--no-captions` and `--no-bar` leave something out. `record stop --raw` gives the plain film, without sound. `record finish` makes the video again in another look, without filming again.

`record start` answers once the first picture is taken, so what you do next is in the film. While a recording runs, a press waits until the film shows the page it acts on, 0.3 seconds at most. Time in which nothing is done is cut from the video unless it has sound, so a slow script does not make a slow video; a video of what you did yourself keeps its pauses.

With `--json`, `start` and `status` give `state`, `id` and `durationMs`; `stop` and `finish` give `file`, `durationMs`, `width`, `height`, `zooms`, `presses`, `captions` and `sound`.

### Acting on a page

A script presses, writes and scrolls in the active tab of its session, with the same mouse and keyboard input a person gives, so it also works in a tab behind yours. It needs **Read and control** of the page's site (see [Allowing a site](#allowing-a-site)). Crescent never runs a script of the caller in one of your pages (see [`eval`](#throwaway-sessions)).

| Command | What it does |
| --- | --- |
| **`crescent click <what>`**, **`dblclick <what>`** | Presses the element once, or twice. |
| **`crescent hover <what>`** | Puts the pointer over it. |
| **`crescent focus <what>`** | Puts the keyboard in it. |
| **`crescent fill <what> <text>`** | The field then holds the text, and nothing else. `""` clears it. |
| **`crescent type <what> <text>`** | Types the text key by key after what the field holds, at most 4096 bytes. |
| **`crescent press <key>`** | One key where the keyboard is: `Enter`, `Tab`, `Escape`, `Backspace`, `Delete`, `Space`, `Home`, `End`, `PageUp`, `PageDown`, `ArrowUp`, `ArrowDown`, `ArrowLeft`, `ArrowRight` or one character, with `Shift+` when wanted. |
| **`crescent select <what> <value>`** | Chooses the option of a list, by its value or the text it shows. |
| **`crescent check <what>`**, **`uncheck <what>`** | Ticks or unticks. A box that is that way already is left alone. |
| **`crescent scroll up\|down\|left\|right [px]`** | Turns the wheel over the page, 300 pixels without a number. |
| **`crescent scrollintoview <what>`** | Brings the element on screen. |
| **`crescent find role\|text\|label\|placeholder\|testid <value> <action> [text]`** | Finds the one element that matches and does `click`, `dblclick`, `fill`, `type`, `hover`, `focus`, `check` or `uncheck` with it. `find role` takes `--name`; all but `testid` take `--exact`. None is `not_found`, more than one is `ambiguous`. |

`<what>` is a CSS selector (the first element it matches) or a reference such as `@e3` from `snapshot`. A reference stands for that element of that page: when the element left the page, or the tab has another page, the command ends with `unknown_ref`.

**Before anything is pressed**, the element is scrolled into view and Crescent looks at what is at the point it will press, before each event of the pointer: before it moves there, before the button goes down, before it comes up, and again between the two presses of `dblclick`. If something else is there, the command ends with `element_covered`; if the element does not show, with `element_hidden`; if a frame is there, with `unsupported`; if the site or the page changed, with `site_not_allowed`, `unknown_ref` or `navigation_failed`. In each case nothing was pressed. Once the pointer has moved over the page, a page that changes ends the command as not confirmed instead.

**Keys go only to the page you allowed.** Before each key and each text, Crescent looks where the keyboard is: in the tab's own page, not in a frame, not in a part a script cannot look into, and not in a secret field. A part that cannot be looked into is a custom element, or a `div`, `section` or other such element that has the keyboard itself and is not editable, since it may hold a closed shadow root; `press` is refused there. A key goes down without its text; Crescent looks again, and only then puts the text in. When a key such as `Tab` moves the keyboard into a frame, the key is not let go there, and the reply says `keyUpSent` false.

**A button or key never stays down.** Stop, a lost connection, a timeout, a dialog, a change of page, or a permission taken back lets go: the mouse button outside the window, where it clicks nothing.

**What a script does not do.** It does not type into a password, one-time-code or payment field, or a field the page masks (`secret_field`); Crescent judges this by the field's type, its `autocomplete` and its name, so a field that only sounds secret is refused too. It does not press a file input or what opens one, a frame or what is in one, a menu or colour chooser (use `select` for a list), or a Crescent page. `press` has no Control, Command or Alt, and no function keys (`unsupported`), and its keys are given to the page only: they are no shortcut of the browser.

**What an act causes** is said in the reply. `newTab` says that the page opened a tab or a window. A tab is the session's in most cases (see [Page sessions](#page-sessions)); a window is not, except in a throwaway session. A dialog stays for you to answer, and while one is open an act answers `busy`. A download goes on as any other, and the reply names it. If the page goes to another page, the reply says `navigated` and the old references end; if it goes to another site, it names it, and Crescent asks about that site before the next command.

**An act is done once, one at a time.** A second command for a tab that is being acted on answers `busy`. When input was sent and it is not known that the act was done, the reply holds `"confirmed": false`, the command does not say `Done`, and it ends with exit code 6: look at the page before you do it again. Moving the pointer and putting the keyboard somewhere count as input, since the page can notice them. **Stop** ends an act where it is: what was pressed or typed by then stays. So does taking the site's permission back.

**Known limits of this version.** Date, time, colour and range fields are not filled. A list takes one choice. What is inside a closed shadow root is not reached. A page can still change something between the last look and the input, and can turn a field into a password while the text is being put into it. Into a field, text is put in as a whole character, so the page hears no `keypress` for it, and a page that stops a key's `keydown` does not stop the text.

**What is replied.** The `tab`, and what applies: `changed` (`select`, `check`, `uncheck`), `checked`, `typed`, `navigated`, `navigating`, `site`, `refsValid`, `newTab`, `dialog`, `download`, `tabClosed`, `confirmed` (only when false), `keyUpSent` (only when false). The script log holds the length of a typed text, never the text, the key or the chosen value, and it names a site only for a command that was allowed to act on it.

### When Crescent asks you

When a script asks for something that needs your permission, Crescent asks you in its window. The dialog says:

* what is asked, and for `commands run` which command;
* the program that asked, with its process id. Its name is what the program says about itself. For the tool this is `crescent`;
* what started that program, as your system reports it: the full path of the app macOS holds responsible, such as your terminal or editor, else of the program's parent; on Linux of its parent. When the system gives no file, you see the name alone, marked as the one the program gives, which any program can choose;
* the Profile, and for a command with several windows open, the window.

It opens in a window of the Profile the request is for, one that is on screen before a minimized one. A command is asked about in the window it will run in. A window that already has a dialog or a sheet open is not covered with another: the question waits until that one closes. The tool prints `Waiting for you to allow this in Crescent…` and waits up to a minute.

A site and a tab have dialogs of their own, described under [Allowing a site](#allowing-a-site) and [Handing a tab over](#handing-a-tab-over). For everything else, the buttons, from left to right:

| Button | What it allows |
| --- | --- |
| **Always allow** | Every script, from now on, until you remove it in Settings. A website can never be allowed this way. |
| **Allow all scripts until I quit** | Every script, not only this one, until you quit Crescent. |
| **Allow once** | This one run of the tool. |
| **Not now** (the default) | Nothing. Crescent does not ask for the same thing again for ten minutes. Closing the dialog or its window does the same. |

**Not now** is the rightmost button and has the focus, so a click or a Return meant for the main button of another dialog allows nothing.

The allow buttons ignore clicks and keys for the first half second that you can see the dialog and type into it, so that something you were already doing cannot allow anything. The half second starts again each time the dialog comes back: from behind another app, from a minimized window or from another desktop.

One dialog shows at a time and three more requests may wait. One more is refused. If there is no normal window to ask in, the request is refused and Crescent opens none. A request that waits and gets no answer is refused after a minute, and that is not a "Not now". The same minute holds for a request that waits while Crescent is still reading what you allowed, for instance while macOS asks for your keychain password (`timed_out`). A request that will not wait (`wait: false`) is answered at once, and its question goes away after the same minute, or when its connection closes. Every one of these refusals is `grant_required`, with `prompt` saying what happened: `shown`, `queued` (it waits behind another question or dialog), `timed_out`, `denied` or `blocked`.

### Settings › Advanced › Scripts

The page has:

* the switch for the channel;
* what you allowed scripts, with a **Remove** button for each;
* what you refused since Crescent started, with an **Allow** button, which allows it for every script until you remove it;
* the recent activity, from the script log: one group for each run, the newest ten, with at most eight lines in each, and on each line who asked. `crescent log` prints more, the last 200 lines. The program's name is its own claim.

A run that has a connection or a [session](#page-sessions) open has a **Stop this script** button. It closes the connections of that run, ends the sessions it used, and takes back what you allowed it once or for its session. A question it is waiting for goes away. Its tabs stay open. Other scripts go on, and what you allowed every script stays in the list above. The page then says what was stopped. The program itself is not ended: if it goes on running, it can connect again, with nothing of what was taken back. A run is all requests with one [`CRESCENT_CAUSE`](#the-script-log), so two programs that give the same one are stopped together. The other way round, one connection or session can serve two runs, such as a program that changes its cause while it is connected: stopping either run closes it for both. If a run you want to stop has no button, press **Refresh**.

Turning the switch off ends every **Allow once** and **Allow all scripts until I quit**, and takes away any question on screen.

Your **Always allow** choices are kept in `Crescent Control/grants` in the browser's data folder. What protects that file depends on your system.

* **macOS.** The file is sealed with a key that is not in it. Crescent keeps the key in your **login keychain**, as "Crescent Control Grants", one item for each data folder. It opens that keychain by its own place in your home folder, so a program cannot send it to a keychain of its own by changing the keychain list, the default keychain or `HOME`. Before Crescent reads the key, it checks that the item is still its own: that only this copy of Crescent may use it without your password. An item that another program made or changed is not read, nothing in the list is allowed, Settings says so, and your next **Always allow** makes a new item with a new key. A file that was changed, sealed with another key, made for another data folder, or is an older copy that was put back counts as empty, and Settings says so.
  * **If macOS asks for your password about "Crescent Control Grants" and you did not expect it, choose Deny.** Then delete the item in Keychain Access and allow things again. Crescent checks the item before it reads it, but a program that swaps the item between the check and the read can still make that dialog appear.
  * A change is saved only once the keychain has taken it. While one waits, Settings says that it is not saved yet, and what happens next:
    * **The keychain is locked:** unlock your login keychain and Crescent saves it.
    * **You said no while the keychain was unlocked:** Crescent does not ask again while it stays unlocked. It saves the change with your next one, or after the keychain is next locked and unlocked again (for example after the Mac sleeps), when macOS may ask again.
  * A removal deletes the saved list at once, before the keychain is asked, so what you removed stays removed. But if you quit before the change is saved, **everything you had allowed "always" before is lost** and has to be allowed again.
  * If the keychain was locked when Crescent started, the saved list was not read. Removing something then takes the whole saved list with it: your earlier **Always allow** choices are lost, and Settings says so. If you then quit before the change is saved, what you allowed since is lost too.
  * You can move the app. Allow things again after you move the data folder. A development build that is not signed by a developer has a new identity after each rebuild, and treats its item as another program's.
  * A copy started with `--use-mock-keychain`, which the tests use, saves nothing: what you allow "always" lasts until you quit, and Settings says so on each line.
* **What this does not stop on macOS.** A program that replaces your whole login keychain file with one whose password it knows can make its own list. You would notice: your other saved passwords and items are gone. A program that puts back an older copy of the whole keychain file together with the older list brings back what you removed. And if you remove something while the keychain is locked and quit before unlocking it, a copy of the list that a program kept from before would be accepted at the next start: what you removed can come back. Unlock the keychain while Crescent still runs.
* **Linux.** The file is not sealed. It is plain text that only your account can open, and **any program you run can edit it and allow itself**. The system's secret service gives its secrets to any program of yours, so sealing the file with it would protect nothing. Settings says this too.

A program that runs as you can still delete the file or the Keychain item. That takes your choices away and allows nothing.

A request may name a Profile (`--profile`), by folder name or by name. Without one, it is for the Profile of the window named with `--window`, where the command takes one, else the Profile of the normal window you used last. A private window is never the target. A Profile that is not open is refused (`profile_not_open`): the browser does not open one for a script.

One program may hold up to 8 connections at a time, together with every other. A program that sends five wrong tokens in a row makes Crescent stop listening for 30 seconds.

### The script log

Each request is written to `Crescent Control/script-log.jsonl` in the browser's data folder, one JSON object a line, refused requests too: when, who asked (the name the program gives itself, its process id and file name, and the full path of what started it), which request, which command for `commands run`, the ids of the tabs or the Space it named or acted on, which Profile, and whether it was allowed. A request that waited for your answer has the verdict `asked`, and `code` says how it ended. One that was refused because the list of what is allowed was not read in time has the verdict `not_loaded`. It holds no token, no typed text, no page text and no full address. `crescent log` prints its recent lines. The file is yours alone (mode 0600). When it reaches 1 MiB it is renamed to `script-log.1.jsonl`, the one before that to `script-log.2.jsonl`, and the oldest is deleted. What a throwaway session does is marked `throwaway`, with no site, and a request for one that was refused names no site either; `eval` leaves the length and a SHA-256 of the script, never the script or what it gave. A request that fails before the hello, such as one with a wrong token, is not in the log.

### Which browser is asked

Every command here but `instances` asks one browser. It is chosen by the first of these that is there:

1. `--user-data-dir <folder>`
2. the `CRESCENT_USER_DATA_DIR` variable
3. the `CRESCENT_CONTROL_ENDPOINT` variable, the path of a browser's `endpoint.json`
4. the data folder of the app the tool is inside (macOS only)

The fourth is not used when the app names the release's data folder, `Crescent`, without being a release, as a build of an older source tree can. `status` then reports `not_running` and says why.

A folder or path must be written in full. One of these that is set and cannot be used is an error: the tool does not go on to the next and reach a browser you did not mean. On Linux the tool is in no app, so name the folder with one of the first three. The tool never starts Crescent.

`--profile <name>` names the Profile the request is for. `--json` prints one line: `{"success":true,"data":{…}}`, or `{"success":false,"error":"…","code":"…"}`. A refusal for a missing grant also has `grant` and `prompt`. When nothing is running, a command that asks a browser adds `instances`, what `crescent instances` would list. The other commands on this page keep their own JSON shape for now.

The tool finds a browser through small private files: the folder `Crescent Control` in the browser's data folder, and a run folder in your temporary folder (`$XDG_RUNTIME_DIR/crescent` on Linux). Those folders must be yours with mode 0700 and the files 0600. The tool does not use a file that is open to others, that belongs to another user or that is a link. It connects only to a socket named after the browser's process, in a folder of yours with mode 0700 that is itself no link (links in the folders above it are followed), and it sends the launch's token only when your own user (on macOS and Linux, that very process) is listening there. It is that last check, of who is listening, that keeps the token from other users. Beside the socket, the browser's small `<process id>.json` must name the same data folder as the `endpoint.json` that was read, or the tool reports `not_running` and sends nothing: after a crash the process id can go to another copy of Crescent. So `CRESCENT_CONTROL_ENDPOINT` must be the file where the browser wrote it, not a copy of it. That folder is where the browser said it listens, so a script that cron or ssh started reaches the browser even when its `XDG_RUNTIME_DIR` differs. `crescent instances` lists only the browsers in the run folder of the shell it runs in.

A script can retry after exit code 3: the request reached no browser. It must not simply retry after `connection_lost` or `timeout` (exit code 1): the browser may have done what was asked, so check first. `never_allowed`, `not_for_scripts`, `command_not_runnable` and `eval_not_allowed` end with 4, like a missing grant: asking again does not help.

Set `CRESCENT_CAUSE` to give several runs one id in the browser's script log (at most 64 letters, digits, `.`, `:`, `-` or `_`). Without it each run has its own. It only groups lines of the log: it never carries a permission from one run to another.

## Skills for agents

A skill is a folder with a `SKILL.md` that an agent reads when your request matches it. Crescent ships six:

* `crescent` is the guide to your config folder, and to [the command line](cli.md) of the running browser, with whole scripts to start from. It lists every setting, link rule, command, shortcut and theme key that exists, the hard rules (the agent never edits the app, never touches your Profiles, cookies, passwords or sync keys, backs a file up before changing it, and runs `crescent config check` after every edit), and example requests with the exact edits.
* `crescent-make-theme` makes a theme from a description, keeps the text readable (contrast 7:1 for text on its background, 3:1 for accents) and checks the result.
* `crescent-make-boost` makes a [SuperBoost](superboost.md) for a site. You turn its script on yourself.
* `crescent-make-mod` makes a [mod](mods.md) from `crescent mods new`. You turn it on yourself.
* `crescent-make-page` makes a [page of your own](pages.md) and says when it opens. You allow what it loads.
* `crescent-diagnose-crash` looks for the cause when Crescent stopped, from the [crash note](crash-note.md) you give it. It asks before it opens a report, sends nothing, and drafts an issue that you read and send yourself.

Link them into your agents with:

```sh
crescent skills install
```

With no `--agent`, this links the skills for every agent whose folder already exists (`~/.claude`, `~/.codex`, `~/.agents`, `~/.pi`, `~/.gemini`). `--agent codex` (or several, joined with commas, such as `--agent claude,pi`) names the agents instead and makes the skills folder if it is missing. `--all` does every agent. `--dry-run` shows what would be done and does nothing. `--json` is for a program.

| Agent | Skills folder |
| --- | --- |
| Claude Code | `~/.claude/skills` |
| Codex | `~/.codex/skills` |
| The shared agents folder | `~/.agents/skills` |
| Pi | `~/.pi/agent/skills` |
| Gemini CLI | `~/.gemini/skills` |

Crescent makes a link to the skill folder inside the app, not a copy, so an update of Crescent updates the skills too.

What these commands promise: they run as you, in your own home, and they never damage your files by mistake. They write nothing outside the agents' skills folders (no notes of their own, no hidden files, no lock), and they will not overwrite or remove anything that is not provably Crescent's. They are not built to stop another program of yours that is deliberately changing the same files at the same instant; such a program could delete those files itself.

A skill is Crescent's in an agent's folder only when the entry is named exactly like a skill this app ships (compared letter for letter, so `Crescent` is not `crescent` even on a Mac that ignores case) and it is a link that points exactly at that skill inside the app you are running. Nothing else is Crescent's. `install` makes a link only where the name is free. If something else is already under that name (a folder of yours, a file, a link somewhere else), it says so, leaves it alone and ends with exit code 1. `remove` takes away only links that are Crescent's, after looking at each once more, and leaves everything else.

Links that came from an older Crescent, a Crescent in another place, or a skill that Crescent no longer ships are not Crescent's by that rule, and Crescent will not delete them. It recognises them by their target (a path ending in `/Contents/Resources/defaults/agents/skills/<the link's own name>`) and lists each one with its path, its target and a line you can copy to remove it yourself, such as `rm '/Users/you/.claude/skills/crescent'`. While any of them exists, `install` and `remove` end with exit code 1, so a script does not take a leftover for a success; `status` lists them and ends with 0. A link of yours into some other project's `defaults/agents/skills` is not one of these and is never touched.

If Crescent cannot find its own app (its own path cannot be resolved), it says so, ends with exit code 1 and does not guess which links are its own or old: without its own skills folder found and fully read it never prints a `rm` line. If Crescent cannot look at an entry in an agent's skills folder (a link whose target cannot be read, say), or cannot look at one of its own shipped skills, it says which, with the path and the reason, and ends with exit code 1 instead of guessing (a folder that can be read but not searched, a `SKILL.md` that cannot be opened, a listing that stops half-way, a `defaults` folder that cannot be looked at: none of these is taken for "not there"; such an entry has the state `unknown` in JSON, and nothing is done to it); `install` and `remove` then change nothing for the shipped skills they could not inspect.

A name that is not valid UTF-8 is shown with each bad byte written `\xNN`, flagged `nameNotUtf8`, and gets no `rm` line (two different files could share one). So does a name holding a terminal control character such as a backspace (flagged `nameHasControl`, shown with those bytes written `\xNN`), since on screen it could look like another file. Crescent's shipped skills must be real folders inside the app: if any folder from `defaults` down to `agents/skills` is a link, every `skills` command stops with exit 1 and classifies nothing. `crescent config check` reports `folderExists` as `true`, `false` or `null` (unknown, when looking at the folder failed), and its text and summary always say when something could not be checked.

Crescent does not write through a link. If `~/.codex`, or the `skills` folder inside it, is a link to somewhere else, or `~/.codex` is a link that leads nowhere, that agent is skipped with the reason, and the command ends with exit code 1. (Your home folder itself may be a link.)

```sh
crescent skills status    # what each agent has: installed, not installed, or yours; and old Crescent links
crescent skills remove    # remove only the links that are Crescent's, nothing else
```

`status` looks at every agent. `install` and `remove` take the same `--agent`, `--all`, `--dry-run` and `--json` options. With `--json`, a failure before any agent is looked at (no home folder, the app's skills not found, an unknown agent) is also JSON, with `ok` false, the `exitCode` and an `error` message.

## Exit codes

Every command ends with one of these codes. A command that does not exist ends with 127. The table is the same text `crescent commands --json` gives under `exitCodes`, and a test keeps the two equal.

| Command | Code | Meaning |
| --- | --- | --- |
| `commands` | 0 | The list was printed. |
| `commands` | 2 | The command was used wrongly. |
| `commands run` | 0 | The command ran. |
| `commands run` | 1 | The browser answered with an error (no such id or window, or the command is not available there now), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `commands run` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `commands run` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `commands run` | 4 | The browser refused: a grant is missing or was denied, no script may run this command (one that closes tabs is such a command), or this Crescent cannot run it from a script. |
| `commands run` | 5 | The tool and the running browser speak different versions of the protocol. |
| `commands list` | 0 | The list was printed; it may be empty. |
| `commands list` | 1 | The browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `commands list` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `commands list` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `commands list` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `commands list` | 5 | The tool and the running browser speak different versions of the protocol. |
| `theme render` | 0 | The templates were rendered (or, with --check, would be), and no template or target is in error. |
| `theme render` | 1 | A template does not render, `local/themed.toml` does not read, a target was refused or could not be written, the note of what was written could not be saved, the hook is paused, the browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. A target left alone because its file was changed is not an error. |
| `theme render` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `theme render` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `theme render` | 4 | The browser refused: a grant is missing or was denied. |
| `theme render` | 5 | The tool and the running browser speak different versions of the protocol. |
| `theme look` | 0 | The pictures were written, and every contrast check passed. |
| `theme look` | 1 | The pictures were written and a contrast check failed; or there is no such theme, it has a mistake and does not load, a picture could not be written, another look is being drawn, the browser answered with an error, its reply could not be used, or it did not answer in time. |
| `theme look` | 2 | The command was used wrongly (no folder can have that name, --out is no folder that is there, or it holds a file with the name of one of the pictures), or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `theme look` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `theme look` | 4 | The browser refused: a grant is missing or was denied. |
| `theme look` | 5 | The tool and the running browser speak different versions of the protocol. |
| `status` | 0 | The browser answered. |
| `status` | 1 | The browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `status` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `status` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `status` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `status` | 5 | The tool and the running browser speak different versions of the protocol. |
| `instances` | 0 | The list was printed; it may be empty. |
| `instances` | 2 | The command was used wrongly. |
| `instances` | 3 | The run folder is not safe to use or cannot be listed. |
| `tabs list` | 0 | The list was printed; it may be empty. |
| `tabs list` | 1 | The browser answered with an error (no such Space or folder, a name that two of them have, or no window), its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `tabs list` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tabs list` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tabs list` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tabs list` | 5 | The tool and the running browser speak different versions of the protocol. |
| `spaces list` | 0 | The list was printed; it may be empty. |
| `spaces list` | 1 | The browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `spaces list` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `spaces list` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `spaces list` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `spaces list` | 5 | The tool and the running browser speak different versions of the protocol. |
| `pins list` | 0 | The list was printed; it may be empty. |
| `pins list` | 1 | The browser answered with an error (no such Space or folder, a name that two of them have, or no window), its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `pins list` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `pins list` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `pins list` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `pins list` | 5 | The tool and the running browser speak different versions of the protocol. |
| `folders list` | 0 | The list was printed; it may be empty. |
| `folders list` | 1 | The browser answered with an error (no such Space or folder, a name that two of them have, or no window), its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `folders list` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `folders list` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `folders list` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `folders list` | 5 | The tool and the running browser speak different versions of the protocol. |
| `log` | 0 | The list was printed; it may be empty. |
| `log` | 1 | The browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `log` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `log` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `log` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `log` | 5 | The tool and the running browser speak different versions of the protocol. |
| `mode list` | 0 | The list was printed; it may be empty. |
| `mode list` | 1 | The browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `mode list` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `mode list` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `mode list` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `mode list` | 5 | The tool and the running browser speak different versions of the protocol. |
| `mode set` | 0 | The mode is on, or was already. |
| `mode set` | 1 | The browser answered with an error (no such mode, its file does not read, or Crescent is in safe mode), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `mode set` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `mode set` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `mode set` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `mode set` | 5 | The tool and the running browser speak different versions of the protocol. |
| `mode off` | 0 | No mode is on. |
| `mode off` | 1 | The browser answered with an error (Crescent is in safe mode), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `mode off` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `mode off` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `mode off` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `mode off` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tabs open` | 0 | The tab was opened. |
| `tabs open` | 1 | The browser answered with an error (no such Space or window), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tabs open` | 2 | The command was used wrongly or the address is not http or https, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tabs open` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tabs open` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tabs open` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tabs close` | 0 | Each tab was closed, or left open with the reason (a page that asks before it is left is never waited for). |
| `tabs close` | 1 | Nothing was done to any tab (an id names none or more than one, there is no window, a tab is in a split view, or a tab group would be left with no tab), something was refused, the reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tabs close` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tabs close` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tabs close` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tabs close` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tabs archive` | 0 | Each tab was archived, or left open with the reason. |
| `tabs archive` | 1 | Nothing was done to any tab (an id names none or more than one, or a pin, a Favorite, a tab in a split view or the last tab of a tab group), something was refused, the reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tabs archive` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tabs archive` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tabs archive` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tabs archive` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tabs mute` | 0 | Each tab was muted or unmuted. |
| `tabs mute` | 1 | Nothing was done to any tab (an id names none or more than one, or there is no window), something was refused, the reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tabs mute` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tabs mute` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tabs mute` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tabs mute` | 5 | The tool and the running browser speak different versions of the protocol. |
| `spaces new` | 0 | The Space was made. |
| `spaces new` | 1 | The browser answered with an error (a name it cannot take, or no room for another Space), the Space was made and the window could not show it, the reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `spaces new` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `spaces new` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `spaces new` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `spaces new` | 5 | The tool and the running browser speak different versions of the protocol. |
| `spaces switch` | 0 | The window shows the Space. |
| `spaces switch` | 1 | The browser answered with an error (no such Space or window, a name that two Spaces have, or a window that cannot change Spaces), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `spaces switch` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `spaces switch` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `spaces switch` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `spaces switch` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tabs move` | 0 | Each tab was moved, or was there already. |
| `tabs move` | 1 | Nothing was done (an id or a name stands for none or for more than one, or there is no window), something was refused, the reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tabs move` | 2 | The command was used wrongly or names a thing it does not move (a Favorite, a split pane, a tab of a tab group or a Live Folder's item), or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tabs move` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tabs move` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tabs move` | 5 | The tool and the running browser speak different versions of the protocol. |
| `pins add` | 0 | The pin was added. |
| `pins add` | 1 | The browser answered with an error (no such Space or folder, a name it cannot take, a limit, or no window), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `pins add` | 2 | The command was used wrongly or the address is not http or https, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `pins add` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `pins add` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `pins add` | 5 | The tool and the running browser speak different versions of the protocol. |
| `pins move` | 0 | The pin was moved, or was there already. |
| `pins move` | 1 | Nothing was done (an id or a name stands for none or for more than one, or there is no window), something was refused, the reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `pins move` | 2 | The command was used wrongly or names a thing it does not move (a tab that is no pin, a Favorite, a split pane or a Live Folder's item), or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `pins move` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `pins move` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `pins move` | 5 | The tool and the running browser speak different versions of the protocol. |
| `pin` | 0 | The tab was pinned, or was a pin already. |
| `pin` | 1 | Nothing was done (an id or a name stands for none or for more than one, or there is no window), something was refused, the reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `pin` | 2 | The command was used wrongly or asks what it does not do (to pin a split pane or a tab of a tab group, or to put a pin or a Favorite in a folder), or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `pin` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `pin` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `pin` | 5 | The tool and the running browser speak different versions of the protocol. |
| `folders new` | 0 | The folder was made. |
| `folders new` | 1 | The browser answered with an error (no such Space or folder, a name it cannot take, a limit, or no window), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `folders new` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `folders new` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `folders new` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `folders new` | 5 | The tool and the running browser speak different versions of the protocol. |
| `folders move` | 0 | The folder was moved, or was there already. |
| `folders move` | 1 | The browser answered with an error (no such folder, a name that two have, or folders too deep), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `folders move` | 2 | The command was used wrongly, or puts a folder into itself, into one it holds or into another Space, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `folders move` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `folders move` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `folders move` | 5 | The tool and the running browser speak different versions of the protocol. |
| `open` | 0 | The page loaded, or is still loading. |
| `open` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `open` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `open` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `open` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `open` | 5 | The tool and the running browser speak different versions of the protocol. |
| `back` | 0 | The page loaded, or is still loading. |
| `back` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `back` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `back` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `back` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `back` | 5 | The tool and the running browser speak different versions of the protocol. |
| `forward` | 0 | The page loaded, or is still loading. |
| `forward` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `forward` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `forward` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `forward` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `forward` | 5 | The tool and the running browser speak different versions of the protocol. |
| `reload` | 0 | The page loaded, or is still loading. |
| `reload` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `reload` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `reload` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `reload` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `reload` | 5 | The tool and the running browser speak different versions of the protocol. |
| `close` | 0 | The session ended, or there was none. |
| `close` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `close` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `close` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `close` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `close` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tab` | 0 | The list was printed, or the tab is active. |
| `tab` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tab` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tab` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tab` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tab` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tab new` | 0 | The tab was opened. |
| `tab new` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tab new` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tab new` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tab new` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tab new` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tab close` | 0 | The tab was closed. |
| `tab close` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tab close` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tab close` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tab close` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tab close` | 5 | The tool and the running browser speak different versions of the protocol. |
| `tab adopt` | 0 | The session has the tab. |
| `tab adopt` | 1 | The browser answered with an error (no tab in the session, a page that did not load, no window, or too many sessions), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `tab adopt` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `tab adopt` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `tab adopt` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `tab adopt` | 5 | The tool and the running browser speak different versions of the protocol. |
| `snapshot` | 0 | The tree was printed. |
| `snapshot` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `snapshot` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `snapshot` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `snapshot` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `snapshot` | 5 | The tool and the running browser speak different versions of the protocol. |
| `get text` | 0 | It was read. |
| `get text` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `get text` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `get text` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `get text` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `get text` | 5 | The tool and the running browser speak different versions of the protocol. |
| `get html` | 1 | Always: the command is not in this version. The tool says so (`unsupported`), and asks no browser. |
| `get html` | 2 | The command was used wrongly. |
| `get value` | 0 | It was read. |
| `get value` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `get value` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `get value` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `get value` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `get value` | 5 | The tool and the running browser speak different versions of the protocol. |
| `get attr` | 0 | It was read. |
| `get attr` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `get attr` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `get attr` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `get attr` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `get attr` | 5 | The tool and the running browser speak different versions of the protocol. |
| `get title` | 0 | It was read. |
| `get title` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `get title` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `get title` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `get title` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `get title` | 5 | The tool and the running browser speak different versions of the protocol. |
| `get url` | 0 | It was read. |
| `get url` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `get url` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `get url` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `get url` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `get url` | 5 | The tool and the running browser speak different versions of the protocol. |
| `get count` | 0 | It was read. |
| `get count` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `get count` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `get count` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `get count` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `get count` | 5 | The tool and the running browser speak different versions of the protocol. |
| `get box` | 0 | It was read. |
| `get box` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `get box` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `get box` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `get box` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `get box` | 5 | The tool and the running browser speak different versions of the protocol. |
| `is visible` | 0 | It was read. |
| `is visible` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `is visible` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `is visible` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `is visible` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `is visible` | 5 | The tool and the running browser speak different versions of the protocol. |
| `is enabled` | 0 | It was read. |
| `is enabled` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `is enabled` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `is enabled` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `is enabled` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `is enabled` | 5 | The tool and the running browser speak different versions of the protocol. |
| `is checked` | 0 | It was read. |
| `is checked` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `is checked` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `is checked` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `is checked` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `is checked` | 5 | The tool and the running browser speak different versions of the protocol. |
| `wait` | 0 | What was waited for happened. |
| `wait` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, a field that holds a secret, a wait that ran out, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection first. Nothing on the page was changed. |
| `wait` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `wait` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `wait` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `wait` | 5 | The tool and the running browser speak different versions of the protocol. |
| `eval` | 0 | It ran, and what it gave was printed as JSON. |
| `eval` | 1 | The browser answered with an error (the script threw, took more than ten seconds, or gave more than 1 MiB or something JSON does not have; the tab went elsewhere; no tab in the session), its reply could not be used, it did not answer in time, or it closed the connection. What the script did until then is not undone. |
| `eval` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `eval` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `eval` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `eval` | 5 | The tool and the running browser speak different versions of the protocol. |
| `screenshot` | 0 | The picture was written, and its full path printed. |
| `screenshot` | 1 | The browser answered with an error (no tab in the session, a page that went away, a picture too large to give), its reply could not be used, it did not answer in time, it closed the connection, or the file could not be written. No other file was changed. |
| `screenshot` | 2 | The command was used wrongly, something is at that path already, its folder is not there or cannot be used, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `screenshot` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `screenshot` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `screenshot` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record start` | 0 | It is filming: the first picture is taken. |
| `record start` | 1 | The browser answered with an error (nothing is recorded, or something is already; the recording is not a script's; no page to film; a disk that is too full), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `record start` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record start` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record start` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record start` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record pause` | 0 | It is paused. |
| `record pause` | 1 | The browser answered with an error (nothing is recorded, or something is already; the recording is not a script's; no page to film; a disk that is too full), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `record pause` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record pause` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record pause` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record pause` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record resume` | 0 | It is filming. |
| `record resume` | 1 | The browser answered with an error (nothing is recorded, or something is already; the recording is not a script's; no page to film; a disk that is too full), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `record resume` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record resume` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record resume` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record resume` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record mark` | 0 | The moment has its name. |
| `record mark` | 1 | The browser answered with an error (nothing is recorded, or something is already; the recording is not a script's; no page to film; a disk that is too full), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `record mark` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record mark` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record mark` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record mark` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record stop` | 0 | The video is there, and its full path printed. |
| `record stop` | 1 | The browser answered with an error (no such recording of a script's, or another video is being made), its reply could not be used, it did not answer in time, or the file could not be written. The recording is kept for seven days: `crescent record list`. |
| `record stop` | 2 | The command was used wrongly, something is at that path already, its folder is not there or cannot be used, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record stop` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record stop` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record stop` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record finish` | 0 | The video is there, and its full path printed. |
| `record finish` | 1 | The browser answered with an error (no such recording of a script's, or another video is being made), its reply could not be used, it did not answer in time, or the file could not be written. The recording is kept for seven days: `crescent record list`. |
| `record finish` | 2 | The command was used wrongly, something is at that path already, its folder is not there or cannot be used, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record finish` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record finish` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record finish` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record restart` | 0 | The new one is filming. |
| `record restart` | 1 | The browser answered with an error (nothing is recorded, or something is already; the recording is not a script's; no page to film; a disk that is too full), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `record restart` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record restart` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record restart` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record restart` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record cancel` | 0 | It is gone. |
| `record cancel` | 1 | The browser answered with an error (nothing is recorded, or something is already; the recording is not a script's; no page to film; a disk that is too full), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `record cancel` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record cancel` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record cancel` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record cancel` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record status` | 0 | The state was printed. |
| `record status` | 1 | The browser answered with an error (nothing is recorded, or something is already; the recording is not a script's; no page to film; a disk that is too full), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. |
| `record status` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record status` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record status` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record status` | 5 | The tool and the running browser speak different versions of the protocol. |
| `record list` | 0 | The list was printed; it may be empty. |
| `record list` | 1 | The browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `record list` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `record list` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `record list` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `record list` | 5 | The tool and the running browser speak different versions of the protocol. |
| `click` | 0 | It was pressed. |
| `click` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `click` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `click` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `click` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `click` | 5 | The tool and the running browser speak different versions of the protocol. |
| `click` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `dblclick` | 0 | It was pressed. |
| `dblclick` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `dblclick` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `dblclick` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `dblclick` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `dblclick` | 5 | The tool and the running browser speak different versions of the protocol. |
| `dblclick` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `fill` | 0 | The field was filled. |
| `fill` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `fill` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `fill` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `fill` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `fill` | 5 | The tool and the running browser speak different versions of the protocol. |
| `fill` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `type` | 0 | It was typed. |
| `type` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `type` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `type` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `type` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `type` | 5 | The tool and the running browser speak different versions of the protocol. |
| `type` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `press` | 0 | The key was pressed. |
| `press` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `press` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `press` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `press` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `press` | 5 | The tool and the running browser speak different versions of the protocol. |
| `press` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `hover` | 0 | The pointer is over it. |
| `hover` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `hover` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `hover` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `hover` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `hover` | 5 | The tool and the running browser speak different versions of the protocol. |
| `hover` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `focus` | 0 | It has the keyboard. |
| `focus` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `focus` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `focus` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `focus` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `focus` | 5 | The tool and the running browser speak different versions of the protocol. |
| `focus` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `select` | 0 | It was chosen. |
| `select` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `select` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `select` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `select` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `select` | 5 | The tool and the running browser speak different versions of the protocol. |
| `select` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `check` | 0 | It is ticked. |
| `check` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `check` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `check` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `check` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `check` | 5 | The tool and the running browser speak different versions of the protocol. |
| `check` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `uncheck` | 0 | It is not ticked. |
| `uncheck` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `uncheck` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `uncheck` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `uncheck` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `uncheck` | 5 | The tool and the running browser speak different versions of the protocol. |
| `uncheck` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `scroll` | 0 | The wheel was turned. |
| `scroll` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `scroll` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `scroll` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `scroll` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `scroll` | 5 | The tool and the running browser speak different versions of the protocol. |
| `scroll` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `scrollintoview` | 0 | It is in view. |
| `scrollintoview` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `scrollintoview` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `scrollintoview` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `scrollintoview` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `scrollintoview` | 5 | The tool and the running browser speak different versions of the protocol. |
| `scrollintoview` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `find role` | 0 | One element matched and it was done. |
| `find role` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `find role` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `find role` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `find role` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `find role` | 5 | The tool and the running browser speak different versions of the protocol. |
| `find role` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `find text` | 0 | One element matched and it was done. |
| `find text` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `find text` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `find text` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `find text` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `find text` | 5 | The tool and the running browser speak different versions of the protocol. |
| `find text` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `find label` | 0 | One element matched and it was done. |
| `find label` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `find label` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `find label` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `find label` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `find label` | 5 | The tool and the running browser speak different versions of the protocol. |
| `find label` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `find placeholder` | 0 | One element matched and it was done. |
| `find placeholder` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `find placeholder` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `find placeholder` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `find placeholder` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `find placeholder` | 5 | The tool and the running browser speak different versions of the protocol. |
| `find placeholder` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `find testid` | 0 | One element matched and it was done. |
| `find testid` | 1 | The browser answered with an error (no tab in the session, a ref that is gone, an element that is not there, is covered or takes no such act, a field that holds a secret, or a page that went away), its reply could not be used, it did not answer in time, or it closed the connection after it got the request, so it may have acted. An act is never sent twice: look at the page before you run it again. |
| `find testid` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `find testid` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `find testid` | 4 | The browser refused: a grant is missing or was denied, or no script may do this. |
| `find testid` | 5 | The tool and the running browser speak different versions of the protocol. |
| `find testid` | 6 | Input was sent to the page, and it is not known that the act was done. Look at the page before you run it again. |
| `config check` | 0 | Every file loaded. Warnings are listed but do not change the code. |
| `config check` | 1 | A file, a theme (your own, or the one Follow Omarchy offers), a page or `pages.toml` has an error, something in the config folder could not be looked at, or Crescent's shipped defaults were not found or could not be looked at. |
| `config check` | 2 | The command was used wrongly. |
| `config check` | 3 | There is no config folder: none could be chosen, or the chosen one does not exist or cannot be read. |
| `config reload` | 0 | The files were read, and none has a mistake or a warning. |
| `config reload` | 1 | The files were read and one has a mistake or a warning, there is no config folder or safe mode leaves it unread, the browser answered with an error, its reply could not be used, it did not answer in time, or it closed the connection after it got the request. |
| `config reload` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR, CRESCENT_CONTROL_ENDPOINT or CRESCENT_CAUSE holds something that cannot be used. |
| `config reload` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `config reload` | 4 | The browser refused: a grant is missing or was denied. |
| `config reload` | 5 | The tool and the running browser speak different versions of the protocol. |
| `config history` | 0 | The list was printed; it may be empty. |
| `config history` | 1 | There is no history yet, it is damaged or cannot be read, a later version of Crescent wrote it, or it is of another config folder. |
| `config history` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR or CRESCENT_CONTROL_ENDPOINT holds something that cannot be used. |
| `config history` | 3 | There is no config folder or no data folder: none could be chosen. |
| `config diff` | 0 | The change was shown. A version that was not kept, or not any more, is named with the reason. |
| `config diff` | 1 | There is no such change, a version could not be read, or the history cannot be used (see config history). |
| `config diff` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR or CRESCENT_CONTROL_ENDPOINT holds something that cannot be used. |
| `config diff` | 3 | There is no config folder or no data folder: none could be chosen. |
| `config restore` | 0 | The file is as it was then, or was already. |
| `config restore` | 1 | The file was left as it is, with the reason: it is code (its old text is printed) or a mod, there was no such file then, that version was not kept, what is there now could not be recorded, Crescent is open or it cannot be told that it is not, there is no such change, or the history cannot be used (see config history). |
| `config restore` | 2 | The command was used wrongly, or CRESCENT_USER_DATA_DIR or CRESCENT_CONTROL_ENDPOINT holds something that cannot be used. |
| `config restore` | 3 | There is no config folder or no data folder: none could be chosen, or the config folder does not exist or cannot be read. |
| `mods validate` | 0 | The mod passes every check. Warnings are listed but do not change the code. |
| `mods validate` | 1 | The mod has an error, needs a newer Crescent, or its folder could not be read. |
| `mods validate` | 2 | The command was used wrongly. |
| `mods list` | 0 | The mods were listed. |
| `mods list` | 1 | Something in mods/ could not be looked at. |
| `mods list` | 2 | The command was used wrongly. |
| `mods list` | 3 | There is no config folder: none could be chosen, or the chosen one does not exist or cannot be read. |
| `mods add` | 0 | The mod waits for a person to review it in Crescent. |
| `mods add` | 1 | The browser answered with an error (the folder or the repository is not a mod that can be taken, or it could not be fetched), or did not answer. |
| `mods add` | 2 | The command was used wrongly. |
| `mods add` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `mods add` | 4 | The browser refused: a grant is missing or was denied. |
| `mods add` | 5 | The tool and the running browser speak different versions of the protocol. |
| `mods update` | 0 | The mod waits for a person to review it in Crescent. |
| `mods update` | 1 | The browser answered with an error (the folder or the repository is not a mod that can be taken, or it could not be fetched), or did not answer. |
| `mods update` | 2 | The command was used wrongly. |
| `mods update` | 3 | No browser got the request: none is running for that data folder, its files or its socket are not safe to use, or it closed the connection first. |
| `mods update` | 4 | The browser refused: a grant is missing or was denied. |
| `mods update` | 5 | The tool and the running browser speak different versions of the protocol. |
| `mods new` | 0 | The folder was made. |
| `mods new` | 1 | Nothing was made: the id is not allowed, the folder is already there, or it could not be written. |
| `mods new` | 2 | The command was used wrongly, or --kind is not one of the four. |
| `mods new` | 3 | There is no config folder: none could be chosen, or the chosen one does not exist or cannot be read. |
| `mods remove` | 0 | The folder was moved. |
| `mods remove` | 1 | Nothing was moved: --yes was not given, there is no such mod, what is there is a link or a file, or it could not be moved. |
| `mods remove` | 2 | The command was used wrongly. |
| `mods remove` | 3 | There is no config folder: none could be chosen, or the chosen one does not exist or cannot be read. |
| `skills install` | 0 | Every skill is linked, or was already. |
| `skills install` | 1 | Something was not done: a link could not be made, something of yours is already under a skill's name (it is left alone and listed), an old Crescent link was found (it is listed, never removed), an agent's folder or an entry in it could not be used or read, a new link could not be read back (it is taken away again), or this program's own place could not be found out, or Crescent's skills were not found or could not all be read. |
| `skills install` | 2 | The command was used wrongly. |
| `skills status` | 0 | The state was printed. Something of yours under a skill's name, and old Crescent links, are listed and do not change the code. |
| `skills status` | 1 | Something could not be looked at, or Crescent's skills were not found: this program's own place, Crescent's skills, an agent's folder, or an entry in it. Nothing is classified then. |
| `skills status` | 2 | The command was used wrongly. |
| `skills remove` | 0 | Every link of Crescent's was removed. Anything else is left alone. |
| `skills remove` | 1 | Something was not done: a link could not be removed or read, an old Crescent link is still there (it is listed with a line to remove it by hand), an agent's folder or an entry in it could not be used or read, or this program's own place could not be found out, or Crescent's skills were not found or could not all be read. |
| `skills remove` | 2 | The command was used wrongly. |

An option that takes a value may be given once; giving it twice is a usage error (exit 2). The one exception is `--agent`, which may be repeated: every value is checked, and if any of them names no agent nothing is done.

If you move or delete Crescent Browser, run `crescent skills remove` first. Links that are left behind point at nothing; `crescent skills status` lists them with a line to remove each by hand, and the next `crescent skills install` from the new place makes its own links only where the name is free (so remove the old ones first).

## What an agent can do with them

In the running browser, an agent can do what any script can, and Crescent asks you about it in the same way: see [What Crescent asks you](cli.md#what-crescent-asks-you) and [What a script can never do](cli.md#what-a-script-can-never-do).

In your files, an agent can change anything that lives in your config folder: add, change and remove settings, link rules, command-bar entries, shortcuts and Live Folders that a program fills, and write or adjust a theme. It checks each change with `crescent config check` and reads `config-status.json` to see what the browser made of it. It cannot do more than the files allow: it cannot approve code that came from somewhere else, or change your Profiles. A request the files cannot do is declined in plain words, without a workaround. A theme an agent writes is applied from Settings, where you choose it.

The paths of Codex, the shared agents folder, Pi and Gemini CLI have not been confirmed against those tools' own documentation yet; Claude Code's is. If one of them does not pick up the skills, tell us which folder it reads.
