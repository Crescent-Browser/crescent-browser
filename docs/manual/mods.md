<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Mods

A mod adds something of your own to Crescent: a side panel beside the page, a line in the sidebar, a start page or a page. It is a small Chrome extension (manifest version 3) in `mods/` of your [config folder](config-folder.md), with a `crescent` key in its `manifest.json`. **A mod is code that runs in the browser, so it is off until you turn it on.** Mods are not available on Windows yet, and never run in Private windows.

An agent can write one for you with the `crescent-make-mod` skill ([agents](agents.md#skills-for-agents)).

## Make one

```sh
crescent mods new alex.pomodoro
```

This makes `mods/alex.pomodoro/`, a small working mod with a side panel. If it says the config folder does not exist, choose **Settings > Advanced > Open config folder**, which makes it, and run it again. `--kind` picks `panel` (the default), `sidebar_widget`, `start_page` or `page`; a mod may have several. The id is `<user>.<name>`, each 1 to 32 of `a-z`, `0-9` and `-`, and it is the folder's name. Edit the files, check them with `crescent mods validate`, then turn it on in **Settings › Mods**.

## The manifest

This one adds a sidebar line to the panel. Start from `crescent mods new alex.pomodoro --kind panel`, which makes `manifest.json`, `panel.html` and `crescent-theme.js`; replace the manifest with this one and add `worker.js`.

```json manifest.json
{
  "manifest_version": 3,
  "name": "Pomodoro",
  "version": "0.1.0",
  "description": "A timer in the side panel and a line in the sidebar.",
  "permissions": ["crescent", "sidePanel"],
  "side_panel": { "default_path": "panel.html" },
  "background": { "service_worker": "worker.js" },
  "crescent": {
    "v": 1,
    "id": "alex.pomodoro",
    "kinds": ["panel", "sidebar_widget"],
    "entries": {
      "panel": { "title": "Pomodoro" },
      "sidebar_widget": [{ "id": "timer", "title": "Pomodoro", "on_click": "panel" }]
    },
    "permissions": ["widgets"]
  }
}
```

`"crescent"` is always in `permissions`. `crescent.permissions` names what the mod may ask Crescent for, and you are shown each one before you turn it on.

```js
// mods/alex.pomodoro/worker.js
const fill = () => chrome.crescent.widgets.set('timer', {text: '25:00'});
fill();
chrome.runtime.onStartup.addListener(fill);
```

Once it is turned on and `layout.toml` places the line (below), you see the line in the sidebar, and a click on it opens the panel.

## The kinds

* **A panel** is the page named by `side_panel.default_path`, with the `sidePanel` permission. Open it with its command, **Pomodoro panel** (`mods.panel.alex.pomodoro`), from the command bar or a key in [`keybindings.toml`](keybindings.md#your-own-commands). [`layout.toml`](config-folder.md#where-a-mods-panel-sits) can say its side and width.
* **A sidebar line** is declared in `crescent.entries.sidebar_widget` and filled by the mod. You place it in [`layout.toml`](config-folder.md#layouttoml):

```toml
# layout.toml
[widget.timer]
slot = "sidebar.top"
source = "mod:alex.pomodoro/timer"
```

* **A start page** is `crescent.entries.start_page`. It opens in a new tab only when [`pages.toml`](pages.md#when-pages-open) says so: `default = "mod:alex.pomodoro"`, or an `[[open]]` entry.
* **A page** (`crescent.entries.page`) is opened by a command with the page's title, `mods.page.<mod id>` (**Focus stats**, `mods.page.alex.pomodoro`), from the command bar, a key in [`keybindings.toml`](keybindings.md#your-own-commands) or a row of [`menus.toml`](config-folder.md#menustoml). It opens in a tab, or goes to the tab that has it. The command is there while the mod is on in that Profile, and never in a Private or Guest window. When a mod lists more than one page, the command opens the first; link to the others from it. To show a mod's data on a [page of yours](pages.md), use a `mod` section and `chrome.crescent.pages`.

## Permissions

A mod may list only these of Chromium's permissions: `crescent`, `sidePanel`, `storage`, `alarms`, `idle`, `notifications`, `clipboardWrite` and `tabs` (only `tabs` may be optional). Every other one is an error. Crescent's own are `spaces.read`, `spaces.switch`, `tabs.read`, `tabs.open`, `pins.read`, `pins.write`, `folders.read`, `widgets`, `pages`, and, as optional ones only, `history.visited` and `history.search` with `crescent.history_hosts`. The two history ones are not given at turn-on: see [Settings › Mods](#turn-it-on-settings--mods). Ask for as few as you can.

## Check it

```sh
crescent mods validate ~/.config/crescent/mods/alex.pomodoro
crescent mods list
```

These commands, and `mods new`, work on the folder. None of them turns a mod on, and none can: a mod is off until a person turns it on in Crescent, where what it asks for is shown first.

`crescent mods validate <folder>` reads the folder the way the browser does (the same keys, the same limits, the same refusals) and says what is wrong, naming the key. It also says what the mod can do when it is on, what it asks for later, how many files it has, and its content hash. It changes nothing. The folder can be anywhere, not only in `mods/`, but its name must be the mod's id. Files and folders whose names start with a dot are not part of a mod; they are counted and left out. A page, a popup or the service worker whose file has a `#`, a `?` or a `%` with two hexadecimal digits in its name is an error too: its address would name another file. A link anywhere in the folder is an error, and a link at `mods/` itself is refused by `list` and by `new`: nothing behind it is looked at or written. Every entry looked at counts, hidden ones and folders too, against one budget for the whole folder, and `validate` stops with an error once a mod's folder has more than 5,000 entries. A file that cannot be read whole (it is too large, it grew while it was read, or the file system fails) is an error, and then there is no hash and no preview: `state` is `problem`. A file with more than one name (a hard link) is an error and is not read; for `manifest.json` that means nothing in it is shown. The config folder is opened once (a link to it, such as a dotfile manager's, is followed then), and `mods/` and everything below it are never reached through a link. Any key of `manifest.json` that a mod may not use is an error that names it, and so is any permission of Chromium's that is not on the [short list](#permissions) (`windows` and the other aliases and unknown names included), `match_about_blank` and `match_origin_as_fallback` in a content script, and a port in a site (`host_permissions`, `optional_host_permissions` and content-script `matches`). `--json` prints `version`, `command`, `ok`, `exitCode`, `folder`, `state` (`ok`, `needs_newer` or `problem`), `id`, `name`, `modVersion`, `kinds`, `files`, `hiddenEntries`, `hash`, `asks`, `errorCount`, `warningCount`, `moreProblems`, `problems` (each with `code`, `severity`, `key` and `message`) and `fsProblems`. The codes are `MANIFEST`, `ID`, `ENTRY`, `PERMISSION`, `REFUSED_KEY`, `FILES` and `HISTORY`.

`crescent mods list` lists the folders in `mods/` with each one's state: its name, version and kinds when it can be loaded, or the first thing wrong with it. Folders whose names are not a mod's id, and ids that start with `crescent.` (those are for the mods Crescent ships), are listed as skipped with the reason. It takes `--dir <folder>` for another config folder and `--json`. When Crescent is running and reads the same config folder, it also says which mods are on in the Profile (`--profile` and `--user-data-dir` choose which to ask); when no browser answers it says so, and the list is the same. With `--json` each mod has `profileState` (`off`, `on`, `changed`, `cannot_load`, `needs_newer`, `held_back`, or `null` when no browser said).

`crescent mods new <id>` makes `mods/<id>` with a small working mod that passes `mods validate`: a `manifest.json`, the page it names and `crescent-theme.js`, which gives the page Crescent's colours as CSS variables. `--kind` is `panel` (the default), `sidebar_widget`, `start_page` or `page`. It refuses an id that is not allowed, an id that starts with `crescent.`, and a folder that is already there, whatever is in it, and writes nothing then.

`crescent mods remove <id> --yes` moves `mods/<id>` to `config-backups/mods/<id>/<date and time>/<id>` in the config folder and prints the place. **What the mod saved in Crescent goes too, and that cannot be undone:** the browser unloads the mod and deletes its saved data, in each Profile, a moment later where the Profile is open and else when you open it next. The same happens when you delete the folder yourself. Without `--yes` nothing is moved, and the command says what would go. To have the mod again, move the folder back: it is off then, and starts with nothing saved. A Profile that you did not open in between never saw that the folder was gone: there the mod's switch and what it saved are as they were. A link or a file under that name stays, and so does anything else in `mods/`. Lines of your files that name the mod (a key, a widget, a page) stay too, and do nothing.

**What the browser does with a mod.** Crescent reads `mods/` when it starts and a moment after anything under it changes. A mod that passes every check gets a copy in the Profile's `Crescent Mods` folder. The copy is made from the files that were read (the folder is not copied a second time, so a file you save a moment later is not in it) and is read back before it is used. The copy is read-only, and it is read back once more just before each load: a copy that was changed is not loaded, and Crescent makes it again from the folder. Nothing else can load from that folder: Chromium refuses any extension there that Crescent did not just load itself. A mod is off until a person turns it on in **Settings › Mods**, and nothing in the config folder can turn one on. A mod that is on runs from its copy, with developer mode off (a plain unpacked extension still needs it), with no access to your files and none in Private windows. If you change a mod that is on so that its content hash changes, the mod is turned off and listed as changed: "Changed since you turned it on. It is off until you review it and turn it on again." Saving a file with the same content changes nothing. If you remove the mod's folder, the mod is unloaded and its copies are removed. **What the mod has saved is deleted too**, and putting the folder back does not bring it back (except in a Profile that was not open while the folder was gone). To stop a mod and keep what it has saved, turn it off in Settings and leave its folder where it is. A link or a hard link in a mod, a folder whose name is not the mod's id, an id that starts with `crescent.`, and any error in `mods validate` keep a mod from being loaded. If Crescent cannot read `mods/` (the config folder is not there, or `mods/` is a link), or cannot read one mod's folder, it changes nothing: what was running keeps running. A Private or Guest window never loads a mod, and safe mode loads none. Crescent never changes an extension it did not install: if another extension already has a mod's id, the mod does not load. Mods are not available on Windows yet.

## Turn it on: Settings › Mods

The page lists every mod in `mods/` with its name, version, kinds, state and problem. Each Profile keeps its own switch. Turning a mod on opens **Turn on “name”?**: what the mod can do as soon as it is on, what Chromium asks for later, and, when you turned on other content under this id before, that this replaces it, with each new permission marked **New**. An optional permission or site that you allowed this mod before, and that the browser still has, is listed as "Allowed earlier, and allowed again"; if the browser has more stored when you press than the dialog showed, nothing is turned on. The button turns on exactly the files the dialog was made from; if the folder changed while you read, nothing is turned on and you look again. It takes only your own press. **Show files** shows the mod's files whole, and **Open folder** opens its folder. A mod that changed since you turned it on has a **Review…** button. The page also lists, under **Code from elsewhere**, what waits for you to approve (mods, SuperBoosts' scripts and scripts).

A mod's own `crescent.optional_permissions` are `history.visited` and `history.search`: the dialog shows them first, with the sites, and gives nothing yet. Crescent asks in a second window when the mod first uses one. Chromium's optional permissions, such as `tabs`, are asked for by Chromium when the mod needs them.

## Adding a mod from a folder or a git repository

```sh
crescent mods add ~/Downloads/alex.pomodoro
crescent mods add https://example.org/alex/pomodoro
crescent mods update alex.pomodoro
```

These need the running browser, and you allow them there the first time. They put the mod where code from elsewhere waits, and nothing else: **you approve it in Settings › Mods**, which puts it in `mods/`, switched off, and then you turn it on. A git repository is cloned shallowly with hooks and submodules off, with no password ever asked for, only over `https`, up to 64 MiB (everything it writes counts) and 60 seconds, and without its `.git` folder. Redirects are not followed: for an address that redirects, use the new one. The mod is at the top of the repository. If `Crescent Sync`, where it is fetched to, is a link, nothing is fetched. `update` fetches again from where the approved version came from (or, before an approval, from the newest one that waits). A mod you wrote here has no such place.

## What a mod can call: `chrome.crescent`

A mod that is on can call `chrome.crescent`. It is a small API that only Crescent's mods get. This is what ships now:

* `chrome.crescent.theme.get()` gives the look of the page that calls it, as the same names and values that a page gets as `--crescent-*` CSS variables: the look of its tab's Space, or, for a side panel, of the Space that its window shows. Two windows of one Profile can be in differently themed Spaces, and each page gets its own. A call that comes from no page (a service worker) gets the look the Profile shows. A side panel gets the look of the Space that shows in the window it is open in. Mods do not run in Private windows, and a Private window in front never changes what a mod is told: the look of the Profile is that of the regular window used last. `chrome.crescent.theme.onChanged` has no argument. It fires when the look of at least one page of the mod (or of its service worker) may have changed, once for one change; each listener calls `theme.get()` and gets the look of its own page. One event reaches every page of a mod, and pages can be in differently themed Spaces, also in one window, so the event cannot say which look. A mod may always use these two.
* `chrome.crescent.spaces.list()` gives the user's Spaces as `{id, name, icon, profile}`. `spaces.getActive()` gives the Space that a window is showing. While the sidebar's "Create a Space" panel is open, the window shows a Space that is not made yet; a mod is told the Space the window showed before, so it never gets an id that `spaces.list()` does not have. If that Space is deleted in another window while the panel is open, there is no value, and `spaces.onActiveChanged` fires with an empty `spaceId`. When the Space is created, the window changes to it and `spaces.onActiveChanged` fires. It takes an optional window id. Without one it uses the regular window used most recently. A Private or Guest window is not one of these: asking for its id gives `NOT_AVAILABLE`, and focusing one changes nothing a mod is told. `spaces.onChanged` fires when the list changes, and `spaces.onActiveChanged` fires with `{windowId, spaceId}` when a window shows another Space. A mod needs `spaces.read` in `crescent.permissions` for these four.
* `chrome.crescent.spaces.switch(spaceId, windowId)` shows a Space in a window, as choosing it in the sidebar does. Without a window id it uses the regular window used most recently. It needs `spaces.switch`.
* `chrome.crescent.tabs.list({space, windowId})` says where each tab of the normal windows is: `{tabId, windowId, spaceId, pinned, folderId, split}`. It gives no address and no title; `chrome.tabs` has those, under its own `tabs` permission. A Favorite has an empty `spaceId` and is listed for every Space. `tabs.getSpace(tabId)` gives a tab's Space. Both need `tabs.read`.
* `chrome.crescent.tabs.open({url, space, active})` opens a tab in the regular window used most recently and gives its id. The address must be `http` or `https`, with no user name or password. The tab is selected, except when `space` is a Space the window does not show: then it opens behind, and `active: true` also needs `spaces.switch`. While the window's "Create a Space" panel is open, the tab is added behind, to the Space the panel was opened from (or the one you name), and `active: true` gives `BUSY`. It needs `tabs.open`.
* `chrome.crescent.pins.list({space})` gives the pins as `{id, title, url, spaceId, folderId, favorite}`, Favorites first (`pins.read`). `url` and `title` are what is saved with the pin, never the page its tab shows now; either is empty when nothing is saved. A pin made a moment ago can have no title yet. `pins.add({tabId, folder})` pins an open tab, as the Pin command does, into a folder of its Space if you name one, and gives the pin's id (`pins.write`). It refuses a tab that is pinned already, a tab whose address (or the one the pin would save) is not `http` or `https`, a pane of a split view and a tab in a tab group, all with the same message as for a tab that is not there.
* `chrome.crescent.folders.list({space})` gives the sidebar folders as `{id, name, spaceId, parentId}` (`folders.read`), in the order Crescent keeps them, which need not be the sidebar's. A Live Folder still named by its feed is called "Live Folder".
* `chrome.crescent.pages.list()` gives the [pages](pages.md) that have a `mod` section naming this mod, as `{name, title, sections: [{id}]}`, with those sections only. `pages.setSection(page, section, data)` fills one: `data` is the same object a page's script prints, at most 64 KiB, and is refused whole with `BAD_ARGUMENTS` when it cannot be read or holds more than 4,000 values or six levels. An open page shows what was sent within a quarter of a second, and what is sent faster than that is shown together. A call made while the pages are still being read is `BUSY`: make it again. Any other section is `NOT_AVAILABLE`. `pages.onShown` fires with `{page}` when a page with a section of this mod is shown. What a mod sent is kept while the browser runs and the mod is on (it is dropped the moment the mod is turned off, changed or removed), so send it again after a start. A mod needs `pages` in `crescent.permissions`.
* `chrome.crescent.widgets.set(id, {text, badge, tooltip, tone})` fills one of the lines the mod's manifest declares under `crescent.entries.sidebar_widget`; `widgets.onClicked` fires with `{id}` for a line whose `on_click` is `"event"`. Both need `widgets`. `text` is required, at most 80 characters; `badge` at most 4; `tooltip` at most 200; `tone` is `normal`, `accent` or `warn`. Control, text-direction and invisible characters are refused, and everything is drawn as plain text. An empty text and badge take the line away. A mod may call `set` at most 120 times in 10 seconds, calls that are refused included. A call over that is refused with `LIMIT`, and the last accepted value stays on screen: send the newest one again later. Every row has a small mark of a mod, and its tooltip and screen reader name end with "from" and the mod's name. A widget's `title` may hold no control, text-direction or invisible character. An `open` address Chromium cannot read is listed as a problem of the mod, and a click gives a note. The line is seen only where the person placed it with [`layout.toml`](config-folder.md#layouttoml). The last text stays while the worker sleeps and is dropped when the mod is turned off; after Crescent restarts, set it again (`runtime.onStartup`). A widget's `on_click` of `{"open": ...}` must be an `https` address.
* `chrome.crescent.history.visited({urls})` gives a `true` or `false` for each of 1 to 200 addresses, and `history.search({host, text, since, max})` gives up to 100 `{url, title, lastVisit}` of one site, newest first. Both see only the sites in `crescent.history_hosts` (and the names under them), in the last 90 days of this Profile on this computer. Both look at the newest 5,000 addresses visited on a site; an address that redirects or answered 404 does not count. `text` is words that the address or title must all have, in any case. Declare the permission in `crescent.optional_permissions`. The first call of one you were not yet allowed fails with `PERMISSION`, and Crescent asks you in its window (once per start of the browser and turn-on of the mod); call again after you answer. A call during which history was deleted fails with `BUSY`; call again. Turning the mod off takes it back. Chromium's own extension activity log, which only its developer switch turns on, records calls. A site that many people share (`co.uk`, `github.io`) cannot be named. A mod may ask at most 20 times in 10 seconds (`LIMIT`). What a mod has read it keeps: Crescent cannot promise what a mod does with it.

There are no events for tabs, pins and folders. Making Spaces and folders, closing tabs and the rest of the API are not there yet.

A mod that loops is stopped: `tabs.open`, `pins.add` and `spaces.switch` together may change at most 20 things in 10 seconds. A call that is refused, or changes nothing, does not count. Nothing a mod reads or is told includes a Private window, a Guest window or another Profile, and their tab and window ids are answered like ids that nothing has.

The API is there only for a mod that is on, in the Profile where it is on. Every call checks that first. A call that is not allowed fails with a message that starts with a code, then a colon and a sentence:

* `PERMISSION(spaces.read): ...` says the mod did not ask for what the call needs, and names the permission in brackets.
* `NOT_AVAILABLE: ...` says the caller is not a mod that is on, the call is not there (Private and Guest windows, and Windows, where mods are not available yet), or what it names does not exist.
* `BAD_ARGUMENTS: ...` says the arguments are wrong, such as an address that is not `http` or `https`.
* `LIMIT: ...` says the mod changed too much in too short a time. Try again in a few seconds.
* `BUSY: ...` says a window is asking which page a new split shows, and nothing may change under it.

An extension that you load by hand from `chrome://extensions` is not a mod. It sees `chrome.crescent`, and every call fails with `NOT_AVAILABLE: Add this extension as a mod: put it in mods/`. The same happens to a mod that is off or has changed since it was turned on. A call that needs an optional permission you have not allowed fails with `PERMISSION`.

Read the code and the permission with `/^([A-Z_]+)(?:\(([a-z.]+)\))?: /`. They will not change. The sentence after them may. Crescent keeps the last 10 refused calls of each mod (the method, the code, the permission and the time) in memory. `config-status.json` has them: `mods[]` lists every mod of every open Profile with its `id`, `profile`, `state`, `on`, `running`, `problems` and `refused` (each with `method`, `code`, `permission` and `time`).

A Space's history is not part of the API.
