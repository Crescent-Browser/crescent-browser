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

### themes/

Your own themes, one folder each: `themes/<name>/crescent.toml`. See [Themes](themes.md).

### themed/

Templates that turn your theme into files other apps read: `themed/<name>.tpl`, written to `themed/out/<name>`. Crescent writes only in `themed/out/`; the rest of the folder is yours. A template of yours with the same file name as one Crescent ships is used instead. Which files go where is in [`local/themed.toml`](#localthemedtoml). See [Theme templates](themes.md#theme-templates).

### settings.toml

Appearance, the sidebar, Peek, Little Crescent, search options, content blocking, [theme sync](themes.md#sync-your-themes) and [whether programs may talk to the running browser](agents.md#let-programs-talk-to-the-running-browser), in [TOML](https://toml.io):

```toml
[appearance]
tab_size = "compact"   # compact, default or large

[sidebar]
side = "right"
```

The example file lists every setting with its allowed values.

### theme-backups/

Made by [theme sync](themes.md#sync-your-themes): what a theme's folder held before sync replaced or removed it, the newest 10 of each theme.

### config-backups/ and .sync-marker

Two names Crescent keeps for itself, for syncing more of this folder than your themes. Nothing writes them in this version. `config-backups/<file or folder>/<date and time>/` will hold a copy of a file or an entry of `mods/` or `scripts/` before sync replaces or removes it (times are in UTC, the newest 10 of each). `.sync-marker` is a small file with a random id that says which folder this is, so that a copy of the folder restored from a backup is not mistaken for the one that was synced. Neither is a config file: Crescent never reads them as settings, never syncs them, and `crescent config check` does not report them. While `.sync-marker` is being written, Crescent makes a file named `.sync-marker.new-` and sixteen letters and digits beside it; a crash can leave one behind, and it is safe to delete. If you keep this folder in a dotfiles repository, you can leave both out of it.

### Which account this folder syncs with

When you sync (so far, [your themes](themes.md#sync-your-themes)), Crescent remembers on this computer which account's Hub the config folder syncs with: the first one that was in use while sync was on. That note is not kept in the config folder, so copying your dotfiles to another computer does not carry it. If another account's Hub is in use, sync pauses and **Settings > Account** asks whether to sync with it instead; moving adds to both sides and deletes nothing. `config-status.json` says `configSync.link` is `same`, `other`, `unknown` or `none`. Two copies of Crescent that keep separate data but share one config folder each keep their own note, so signed in to different accounts they can mix their themes through the folder: give each its own folder.

### links.toml

Rules that send a link from another app to a Space you choose. The first rule that matches wins, and these come before the rules you add in **Settings > Links**.

```toml
[[route]]
site = "github.com"    # or: contains = "jira"
space = "Work"         # the Space's name, as the sidebar shows it
```

Add `profile = "Personal"` to use a rule in one Profile only. Add `id = "github-work"` to name a rule for syncing later: lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 48 bytes. A rule without an id works the same and is never synced; Crescent never writes an id into your file. A rule whose id is wrong, or that an earlier rule already has, is ignored and listed as a warning in Settings > Links and in `config-status.json`. Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration applies (see [Updates](#updates)).

### rules.toml

Rules about pages: where Cmd+D pins one, whether Peek is on, when it is archived, whether it stays loaded, and tags that later rules can use. Every table is called `rule.<id>`:

```toml
[rule.gh-prs]
site = "github.com"
contains = "/pull/"
pin_to = "Work/Reviews"
tag = ["+work"]
```

**This version reads and checks the file, and the browser does not act on it yet**; a later version will. The whole file is described in [Rules](rules.md). A link from another app is routed by `links.toml` today. Settings never changes `rules.toml`. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

### layout.toml

Widgets: small lines of text in the sidebar, each a `[widget.<id>]` table with a `slot` (`sidebar.top`, under the Favorites, or `sidebar.bottom`, above the footer) and one of `source` and `exec`.

* `source = "mod:<mod id>/<widget id>"` places a line that a mod declares and fills ([mods](agents.md#what-a-mod-can-call-chromecrescent)). The mod must be on. Its manifest says what a click does: open its panel, open an `https` page, or tell the mod. `title`, `order` and `hidden` apply; `interval` and `on_click` are refused.
* `exec` names a program of yours. **This version checks it and does not run it**, and draws nothing for it.

A line shows a mark of a mod, a text, a badge and a tooltip as plain text; the tooltip says which mod it is from. It takes no room while its mod has sent nothing or an empty text, and there is none in a Private window. In a collapsed sidebar it shows the badge, or a dot. The last text stays while the mod sleeps, goes when the mod is turned off, and is empty again after Crescent restarts until the mod sends it. `config-status.json` lists under `mods` what each placed line says, up to about 5 seconds late. A mod that sends more often than it may keeps its last accepted value. The keys are written out in the example (**Copy example**). `crescent config check` and Settings report a widget that is wrong, and `config-status.json` lists each program widget under `programs`. Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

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

A program in `scripts/` starts only while **Run my programs** is on (Settings > Advanced > Programs) and it meets the rules in [Programs Crescent runs](programs.md). Commands (`run` entries) and Live Folders filled by a program ([Live Folders](live-folders.md)) start them. Nothing looks a program up on `PATH`. The note [scripts/README](../../chromium/crescent/defaults/scripts/README) that comes with Crescent says where a script goes and what it gets. Crescent ships no scripts and never writes into `scripts/`.

Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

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

The macOS menu bar keeps Crescent's own names. A table that is wrong is ignored on its own, with one warning, and every other table still applies. `hidden = true` takes a command out of the command bar's search and lists, and a row of yours that names it is not shown either; its keys, and an entry's alias followed by a space, keep working. The whole file is described in [Commands](commands.md#your-own-menus). Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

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

**The browser does not apply these rules yet.** `crescent config check` reads them.

### keybindings.toml

Your own keyboard shortcuts, one line for each key:

```toml
[all]
"Mod+Alt+9" = "page.find"   # one more key for Find
"Mod+Shift+J" = ""          # this key does nothing
```

[Keyboard shortcuts](keybindings.md#your-own-file) describes the whole file: sections for each system, the key names, presets, and the keys the system keeps. **Settings > Shortcuts** shows these keys and writes its changes here, into this computer's own section ([how](keybindings.md#the-file-and-settings--shortcuts)).

### pages/ and pages.toml

Your own pages, one folder each: `pages/<name>/page.toml`. A page is a few sections on one screen, such as the newest video of a channel you follow, a few prices, a calendar or a page of your own. `pages.toml` says which page opens when.

Open a page at `chrome://crescent-page/<name>`, or at `chrome://crescent-start/?page=<name>`, or let `pages.toml` open one in every new tab. **Settings > Pages** lists your pages, says which one opens now and why, and what comes next, with **Open** and **Open folder**. `crescent config check` checks the files: it reads `pages.toml` and every `page.toml`, says what is wrong with the line and column, and says in counts what each page would load from the web and what it would run. What it says about your pages and `pages.toml` never repeats a title, an address, a name, a key or a value you wrote; it gives the line and column instead. The rest of the report does not promise that: other files' messages can name a key, and the report starts with the path of your config folder. Read it before you paste it. The check itself fetches and runs nothing.

A page:

```toml
# pages/morning/page.toml
title = "Morning"
columns = 2           # 1 to 3
refresh = "15m"       # 5 minutes to 24 hours

[[section]]
id = "pint"
kind = "unwatched"    # new videos of a channel that you have not watched
feed = "https://www.youtube.com/@example"
show = 1
```

* The folder's name is the page's name: 1 to 32 of `a-z`, `0-9` and `-`. At most 16 pages are read, out of the first 256 entries of `pages/`. A folder that is skipped for its name is told by its place in `pages/`, not by its name.
* A page has up to 24 sections. Each has an `id` that is its own on that page and a `kind`: `unwatched`, `quotes`, `calendar`, `feed`, `script`, `html` or `mod`. The file `defaults/pages/morning/page.toml` in the app shows every kind and key.
* Web addresses must be `https`. An address of a computer on your own network, or one written as numbers, is not allowed.
* A section that has a mistake is left out, and the page and `config check` say why. The rest of the page still works. A file that does not parse is not read at all.

Pages come from your config folder, so every Profile of yours shows the same pages (not a Private or Guest window), and a pin of a page may be moved with its Space between Profiles.

On an open page:

* An edit of `page.toml` or of an html file shows within a few seconds, with no reload. A `page.toml` that stops reading keeps its last good version, and the page says why; it runs none of its programs until it reads again. So too while `pages/` cannot be listed. (A browser that has just started has no earlier version, and shows only the reason.)
* `html` shows a file of the page's folder, up to 256 KiB, in a frame where nothing runs: no script, no form, nothing loaded from the web. Inline styles and `data:` pictures work. Links in it do not open. A file with a `<link>` or `<base>` element or an `http-equiv` attribute is refused. All the html files of all pages together are at most 16 MiB. A link to a file is not followed.
* `script` shows what `scripts/<run>` prints, at most 64 KiB, within 30 seconds. It runs only while its page is shown (the visible tab of a window that is shown): when the page is first shown and then once every `every`, however often the page is opened or reloaded, and only with [Run my programs](programs.md) on. A page that is closed, or hidden for 5 seconds, has its running program stopped. Until then the section says it needs your OK.
* `mod` shows what a mod sends with [`chrome.crescent.pages`](agents.md#what-a-mod-can-call-chromecrescent).
* `feed` shows the newest items of an RSS, Atom or JSON Feed address. `calendar` shows the events of an iCalendar address for today, or for the next `days`. `quotes` shows the prices your own script or a mod sends.
* `unwatched` shows the newest entries of a feed, up to `show`, that you have not opened in this Profile. It needs a second OK on the page: **Allow history** names the sites whose history is read (the feed's site; for YouTube, `youtube.com` and `youtu.be`). The history is compared inside the browser, on this computer: the page is given the entries it shows and nothing of your history. **Stop reading history** takes it back. The OK is for this page and exactly those sites, so a page that names other sites asks again. Removing a page from `pages/` forgets its OKs, this one and the one to load. An entry counts as opened when its address was visited: `http` or `https`, with or without `www.`, and for a YouTube video by the video's id. A link that redirects elsewhere, a visit on another device and history you deleted count as not opened. Entries on another site than the feed's are not looked up.
* A calendar whose address is a secret, `{secret:NAME}`, comes in a later version and the page says so.
* A Private or Guest window shows nothing of your pages and fetches nothing for them.
* You can pin a page like any other. Its pin stays on this computer: it is never synced or sent to a phone.
* Pages are not shown on Windows yet.

What a script prints is one JSON object:

```json
{"v": 1, "layout": "list", "items": [{"title": "Build passed", "subtitle": "main", "url": "https://example.com/1", "badge": "ok", "tone": "accent"}]}
```

`layout` is `list` (`items`), `table` (`columns` and `rows`), `stat` (`stats`, each a `label`, a `value` and a `delta`), `text` (`text`) or `quotes` (`quotes`, each a `symbol`, a `price` and a `change`). Every text is shown as plain text. An item, row or stat that is wrong is left out, and the section says how many. `updated`, a time such as `2026-12-13T08:00:00Z`, is optional.

#### What a page loads from the web

A `feed` or `calendar` section loads nothing until you press **Allow** on the page. The page names the sites first. Your answer is kept on this computer only. It is not in the config folder and is never synced, so no file, script or mod can give it. A new site in the page asks again. **Stop loading** takes it back. The answer is for the page's name, and every Profile of this browser shares it.

Once you allow a site:

* A request goes to an `https` address only, with no cookie, sign-in or referrer. The site sees your network address, the name `CrescentPages/1.0` and `Accept-Language: en`, the same for everyone.
* Addresses on this computer or your local network are never loaded, also when a public name points to one. Behind a proxy, the proxy looks up names, so Crescent can only refuse the names and numbers that are local as written.
* Limit: a few special addresses (a translated or multicast one) are only seen to be special after the site answered. The request has been sent by then; the answer is thrown away.
* Closing the page, or **Stop loading** anywhere, stops what is on its way.
* At most 3 redirects, each to `https`. A redirect may lead to another public site.
* At most 2 MiB and 20 seconds. At most four requests at once. One address is loaded at most once a minute.
* A section loads again every `refresh` while its page is open. Nothing loaded is written to disk.
* If a load fails, the section keeps what it last had and says so.

A `feed` may be the address of a web page that names its feed. That feed is loaded only if its site is one you allowed for the page. Otherwise the section names the site, and you put the feed's own address in `page.toml`. Feeds must be UTF-8. RSS 1.0 is not read. A network log that you start yourself (`chrome://net-export`) records these requests like any other.

A calendar shows single events and repeats by day, week, month and year, with `EXDATE` and changed single dates. An event with a rule Crescent cannot follow is not shown, and the section says how many. A time with no zone is in your computer's zone.

When pages open:

```toml
# pages.toml
tz = "local"          # or a name such as "Europe/London"
default = ""          # the page when nothing matches. "" is Crescent's own start page

[[open]]
page = "morning"
days = "mon-fri"      # "daily", "sat", "fri-mon", or a list: ["mon", "wed-fri"]
from = "06:00"        # in quotes. Included
to = "11:00"          # not included. A `to` before `from` runs past midnight
on = ["new_tab"]      # "launch", "new_tab". Left out: both
```

* The first entry that matches wins.
* Write each entry as `[[open]]`. That is the only form. If `open` is anything else (`[open]`, `[open.<name>]` tables, a number, or a mix of the two forms), the whole file is rejected, and `config check` says so. When Crescent reads `pages.toml`, it keeps using the schedule it had until you fix the file.
* `pages.toml` must be a file of its own with one name. A link to a file, or a second name for one, is not read. Your config folder itself may be a link.
* A web address on this computer or your local network is not allowed: `localhost`, a name with no dot, and names ending in `.localhost`, `.local`, `.internal`, `.home.arpa`, `.lan` or `.localdomain`.
* A change to `pages.toml`, the clock passing a time, or a mod turned off changes only the next new tab. An open tab keeps what it shows. The one exception: a tab showing the start page of a mod that was turned off shows the empty page.
* A tab showing a page from here is still a new tab until you use it: the address bar asks for an address, it is not kept or synced as a tab of its own, and typing on it opens the command bar. On a page of yours, Space scrolls and Enter follows a link.
* A click, a scroll or a key press in the page makes it an ordinary tab: it gets its row, is kept and archived like others, and shows the page's address. Typing that goes to the command bar does not count, and neither does a shortcut of the browser.
* A session saves a used tab as it is. An unused one asks `pages.toml` again when it is restored.
* `page = "mod:<id>"` opens the start page of a mod that is on. On a mod's page, typing goes to the page.
* A scheduled page that has no folder, does not read, or belongs to a mod that is off is passed over, and the next entry that matches is used, then `default`, then the empty page. Settings > Pages and `config-status.json` (`pagesSchedule`) say why.
* Opening a new tab never waits for a file or a program. A tab opened before your files are read shows the empty page, and the scheduled page once they are, if nobody has touched the tab. If pages or mods take more than 5 seconds to load, what is not there is passed over.
* `on = ["launch"]` is for the tabs that starting the browser opens. A tab you open afterwards is `new_tab`.
* The clock is the one of the time zone. When the clocks change, an hour that does not exist matches nothing, and an hour that happens twice matches both times.
* An entry with any mistake is left out, and `config check` says why. It is never kept with the wrong key ignored, so a misspelled `from` does not turn a morning rule into an all-day one.
* A private or Guest window and safe mode always show Crescent's own start page. An extension's or a policy's own new tab page comes before `pages.toml`.
* `defaults/pages/pages.example.toml` in the app is an example.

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

`local/` is for this computer only. It may be a symbolic link (on Windows, also a junction) to a folder elsewhere, directly or through other links: Crescent sees an edit of `local/paths.toml` or `local/layout.toml` behind a linked `local/`, and a link pointed somewhere else, within about 2 seconds, on every system, whatever the size and time stamps of the file. That holds for a file there that is itself a link too, and for a file that is replaced by a folder or by a link, or that is gone. The other files in a linked `local/` are read when the system says they changed. The browser does not read `local/commands.jsonc` while it runs; `crescent config check` reads it, each time it runs. On Windows, a link there that is pointed at another name of the same file is not noticed; the text is the same, so nothing in Crescent goes stale. A file there has the same shape as the file next to it: `local/commands.jsonc` is another commands file. Where both have an entry with the same id, the one in `local/` replaces the shared entry as a whole. It is not mixed field by field.

`local/menus.toml` is another menus file. A table there replaces the shared table with the same id as a whole, and the tables under it stay; an empty table for a command, an action or an entry changes nothing, so it does not take away the shared file's rename or hide. `crescent config check` reads it and says which file each problem is in: what is wrong with a table is said by the file that has it, every table of the local file is checked on its own, and the warning about a row that names a hidden command is said by the file that has the row. **The browser does not read `local/menus.toml` yet**, as it does not read `local/commands.jsonc`.

`local/live-folders.toml` is another Live Folders file, laid over the shared one by id as `local/menus.toml` is. `crescent config check` reads it. **The browser does not read it yet.**

`local/rules.toml` is another rules file. A rule there replaces the shared rule with the same id as a whole, and its rules come after the shared ones. `crescent config check` reads it; the browser does not act on either rules file yet ([Rules](rules.md#this-computer-only)).

`local/downloads.toml` is another download rules file, laid over the shared one by id in the same way. Its rules that replace nothing come after the shared ones. A folder written in it must still be inside your home folder. `crescent config check` reads it. **The browser does not read it yet.**

`local/layout.toml` is another layout file, laid over `layout.toml` by id (a panel's table by its name, as a widget's is): a widget there replaces the shared one with the same id as a whole, and one that holds only `hidden = true` hides it on this computer. Crescent and `crescent config check` both read it. It has its own line in the status, and while it cannot be read its last good widgets stay. If `local/` itself leads nowhere (a drive that is not connected, or a link to itself), Crescent says `local/layout.toml` cannot be reached only if it has read the file since it started, and keeps its last good widgets. Otherwise only `local/paths.toml` says so: a file that was never seen may well not exist, and most people have no `local/layout.toml`. `crescent config check` reads each file once, so it lists no `local/layout.toml` there; it still lists the other `local/` files as unreadable, as it did before there were widgets.

`crescent config check` reads `local/commands.jsonc` when the file is there. **The browser does not read `local/commands.jsonc` at all yet**: an entry that exists only there is checked and never offered, and an entry there that replaces a shared one has no effect in the browser. What the check says about `local/commands.jsonc` is what it will do once the browser reads it, which comes in a later release.

`settings.toml`, `links.toml` and `keybindings.toml` have no `local/` file.

### local/paths.toml

Names a folder or a program on this computer, so another file can say `{path:finance}` instead of a path that only exists here. The file does not sync.

```toml
[paths]
finance = "/Volumes/Work/Finance"
notes   = "~/Documents/Notes"
```

A name is lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 32 bytes. At most 100 names. A value is an absolute path or starts with `~/`. A path cannot contain `..`.

Nothing in the browser uses a place yet. `crescent config check` reports a name or a path it will not accept. An unknown `{path:name}` in a later file is left unused until this computer has that name, rather than failing the whole file.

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

A mistake never stops the browser. If a file cannot be read, Crescent keeps the values from the last time it could (after a restart, its own defaults) until you fix it. A single wrong entry is ignored and the rest still apply.

### Safe mode

Crescent starts in safe mode when two starts in a row ended badly. A start ended badly when Crescent stopped or crashed before it had been open for 60 seconds, without a normal quit. After two of those, the next start does not read your config folder. This automatic count works on macOS and Linux only; Windows has no count, so it uses the switch or the variable below. A copy started with `--user-data-dir` neither reads nor writes that count: its starts are not counted, and opening your own folder later without `--user-data-dir` is not affected by them. So a test copy that is killed quickly never enters safe mode. That copy can still be started with the switch.

You can ask for safe mode yourself. On macOS, hold the Option key while Crescent opens. On every system, start it with `--crescent-safe-mode`, or set `CRESCENT_SAFE_MODE=1` for that start. Only the browser skips the folder in safe mode: `crescent config check` always reads it, `CRESCENT_SAFE_MODE` or not, so it still reports what is wrong with a file you are fixing.

A dialog says which of those it was. It lists the names at the top of the folder (it keeps `settings.toml`, `keybindings.toml`, `links.toml`, `commands.jsonc`, `menus.toml`, `rules.toml`, `live-folders.toml`, `downloads.toml` and `layout.toml` on the list however long it is, and says "and 12 more" when it leaves names out), and how many themes, hooks, scripts and modes are there. It does not open the files, and it does not follow a link: a folder inside it that is a link to another place is listed by its name, and what is on the other side is not counted. If the config folder itself is a link, or a link lies between your home folder and it (on Windows, a symbolic link or a junction), the dialog lists nothing and says so in one line; **Open Config Folder** still opens it. Nothing in the folder is changed. Profiles, tabs, pins, extensions, history and passwords stay as they were. Settings that come from `settings.toml` are at Crescent's defaults for this run, because that file was not read. That includes the two content-blocking switches: they are on for this run whatever you had set, and the values you set are kept, not erased, so they are back at the next ordinary start. Things that would write to the folder are off, with the reason: **Save as Theme**, the shortcut editor, and the Settings rows that write `settings.toml`. A change that was waiting for an ordinary start, such as a new version's one-time migration of your looks, waits for one.

**Continue** is the default button: it keeps this start as it is. **Restart Normally** opens Crescent again with the folder. Nothing changes when you press it: Crescent asks to restart, and only when it is really quitting does it make the next start an ordinary one. If the restart is cancelled (a page that asks to stay open, for instance), you are still in this safe-mode run and nothing was changed. One case is not caught yet: on macOS, if the restart waits for a download and you choose to wait, Crescent still counts the restart as asked for, so the next restart in that same run (an update's, for instance) also opens normally. You can keep holding Option: that restart does not look at it, and nothing else asks for safe mode, so it opens normally. Crescent never changes its own environment, so if you started it with `CRESCENT_SAFE_MODE=1`, the variable is still set for it; the restart carries a one-time switch that wins over the variable, and starting Crescent from that shell again is safe mode again. **Open Config Folder** shows the folder so you can fix a file. It never makes the folder; if it is not there, it says so. While safe mode lasts, the sidebar shows **Safe mode**, and **Settings > Advanced** shows the same reason. `config-status.json` has `safeMode` with `on`, `reason` (`early_exits`, `option` or `switch`) and `skipped`.

**Settings > Advanced > Config folder** shows the first problem, with the line number, and one more line when a hook or a migration was skipped or failed. Warnings about link rules are also in **Settings > Links**.

For the whole picture, open `config-status.json` in Crescent's data folder (on macOS `~/Library/Application Support/Crescent/`). It lists each file with its state, errors and warnings, the hooks with how they last ran, and what migrations did at the last start. It is handy for a script or an assistant that edits your files and wants to check the result.
