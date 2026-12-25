<!-- Copyright 2026 Crescent Authors. MIT License. -->
# mods/

A mod is a folder in `mods/` of the config folder: a Chrome extension's `manifest.json` with a `crescent` key, plus the pages and scripts it names. **A mod is code that runs in the browser. Never turn one on, and never tell the person it is on: only a click in Crescent's own window does, where what the mod asks for is shown first.** A person turns a mod on in **Settings › Mods**, after reading what it asks for. To make one, use the `crescent-make-mod` skill; this page is the reference.

`new`, `validate` and `list` work on `mods/`. `add` and `update` do not write there: they put the mod where code from elsewhere waits, and the person's approval puts it in `mods/`. None of them turns anything on.

```sh
crescent mods new alex.pomodoro            # a small working mod, switched off
crescent mods validate mods/alex.pomodoro  # the browser's own check, with the key of each problem
crescent mods list                         # every mod in mods/, whether it can be loaded, and whether it is on (when Crescent runs)
crescent mods add <folder | https git url>   # puts a mod where the person reviews it; only they can approve it
crescent mods update <id>                    # fetches it again from where it came from, for review
crescent mods remove <id> --yes             # moves mods/<id> to config-backups/; Crescent deletes what the mod saved
```

`mods add` and `mods update` need the running browser and the person's permission (they allow it there the first time). Neither installs or turns on anything: tell the person to open Settings › Mods and press Review.

`mods remove` moves the folder, and Crescent then deletes what the mod saved in every Profile, which cannot be undone. Ask the person first, say that, and only then run it with `--yes`. Do not delete a mod's folder yourself.

Start from `crescent mods new <id>`. The id is `<user>.<name>`, each of 1 to 32 of `a-z`, `0-9` and `-`, and it is also the folder's name. Ids that start with `crescent.` are for the mods Crescent ships; do not use one. `--kind` is `panel` (the default), `sidebar_widget`, `start_page` or `page`. Edit the files it made, then run `crescent mods validate` on the folder after every edit. Exit 0 means no error; a warning means one thing is ignored or odd, so read it.

## manifest.json

This is the file `crescent mods new alex.pomodoro --kind panel` makes, with a permission added.

```json manifest.json
{
  "manifest_version": 3,
  "name": "Pomodoro",
  "version": "0.1.0",
  "description": "A timer in the side panel.",
  "permissions": ["crescent", "sidePanel"],
  "side_panel": { "default_path": "panel.html" },
  "crescent": {
    "v": 1,
    "id": "alex.pomodoro",
    "kinds": ["panel"],
    "entries": {
      "panel": { "title": "Pomodoro" }
    },
    "permissions": ["spaces.read"]
  }
}
```

* The file is strict JSON: no comments, no trailing commas, no repeated key. **Only these keys are allowed at the top, and every other is an error that names it:** `manifest_version` (3), `name`, `version`, `description`, `version_name`, `short_name`, `homepage_url`, `minimum_chrome_version`, `icons`, `permissions`, `optional_permissions`, `host_permissions`, `optional_host_permissions`, `content_scripts`, `content_security_policy` (only `extension_pages`), `background` (`service_worker`, and `type` that is `classic` or `module`), `side_panel`, `action`, `options_ui`, `options_page`, `incognito` (only `"not_allowed"`) and `crescent`. Refused on purpose: `chrome_url_overrides`, `externally_connectable`, `update_url`, `key`, `oauth2`, `sandbox`, `devtools_page`, `chrome_settings_overrides`, `web_accessible_resources`, `commands`, `omnibox`, `declarative_net_request`, `storage` and `file_browser_handlers`, and the permissions `nativeMessaging` and `debugger`. In a content script, `match_about_blank` and `match_origin_as_fallback` are refused too (any value): a mod's scripts run only in frames that have the address of a page that matches. Do not add a key to get around this: say it cannot be done.
* `permissions` and `optional_permissions` may hold only these names, and every other is an error that names it, "not available to mods yet": `crescent`, `sidePanel`, `storage`, `alarms`, `idle`, `notifications`, `clipboardWrite` and `tabs`. Only `tabs` may be in `optional_permissions`. `contextMenus`, `activeTab`, `webRequest`, `scripting`, `declarativeNetRequest`, `declarativeNetRequestWithHostAccess`, `unlimitedStorage` and `windows` (Chromium treats it as `tabs`) are refused: say it cannot be done, and do not look for another name that does the same. What the person is told: `tabs` "See the addresses, titles and icons of your open tabs, also while they load", `notifications` "Show notifications", `clipboardWrite` "Put text on your clipboard", `idle` "Know when you are away", `alarms` "Run on a timer", `storage` "Keep its own data", `sidePanel` "Show a panel beside your page".
* A site is named without a port: `https://example.test/*` is fine, and `https://example.test:8443/*` and `https://example.test:*/*` are errors, in `host_permissions`, `optional_host_permissions` and a content script's `matches`.
* A file with more than one name (a hard link) is an error, and `manifest.json` with one is not read at all.
* `crescent.v` is 1. A mod with a higher number needs a newer Crescent, and nothing else of it is read. `crescent.id` is the mod's id and must be the folder's name.
* `kinds` lists what the mod fills, and `entries` has one entry for each. `panel` needs `side_panel.default_path` and the `sidePanel` permission. `sidebar_widget` is a list of lines (`id`, `title`, and `on_click`: `"event"`, `"panel"` or `{ "open": "https://..." }`). `start_page` is `{ "path", "title" }`. `page` is a list of `{ "id", "path", "title" }`.
* A mod's own code may always use `chrome.crescent.theme.get()` and `theme.onChanged` (the event has no argument: call `theme.get()` when it fires, because each page of a mod can be in a differently themed Space; a page also gets the theme as `--crescent-*` CSS variables from `crescent-theme.js`). Every other part of `chrome.crescent` needs its permission listed in `crescent.permissions`, or, for the two history ones, in `crescent.optional_permissions`: the first call fails with `PERMISSION` and Crescent asks the person in its window; call again after they answer.

What can be called now, and what each call needs. Nothing else is there yet. Every call returns a promise.

| Call | Permission |
| --- | --- |
| `theme.get()`, event `theme.onChanged` | none |
| `spaces.list()`, `spaces.getActive(windowId?)`, events `spaces.onChanged`, `spaces.onActiveChanged` | `spaces.read` |
| `spaces.switch(spaceId, windowId?)` | `spaces.switch` |
| `tabs.list({space?, windowId?})` gives `[{tabId, windowId, spaceId, pinned, folderId, split}]`, with no address or title; `tabs.getSpace(tabId)` | `tabs.read` |
| `tabs.open({url, space?, active?})` gives the new tab's id | `tabs.open` |
| `pins.list({space?})` gives `[{id, title, url, spaceId, folderId, favorite}]` | `pins.read` |
| `pins.add({tabId, folder?})` pins an open tab and gives the pin's id | `pins.write` |
| `folders.list({space?})` gives `[{id, name, spaceId, parentId}]` | `folders.read` |
| `widgets.set(id, {text, badge?, tooltip?, tone?})`, event `widgets.onClicked` with `{id}` (for `on_click: "event"`) | `widgets` |
| `pages.list()`, `pages.setSection(page, section, data)`, event `pages.onShown` with `{page}` | `pages` |
| `history.visited({urls})` gives a `true` or `false` for each of 1 to 200 addresses | `history.visited` (optional) |
| `history.search({host, text?, since?, max?})` gives up to 100 `{url, title, lastVisit}` of one site | `history.search` (optional) |

* `widgets.set` fills a line the manifest declares. `text` is at most 80 characters, `badge` 4, `tooltip` 200, `tone` `normal`, `accent` or `warn`; an empty text and badge take the line away; at most 120 calls in 10 seconds. The line shows only where `layout.toml` places it (`[widget.<id>]`, `slot`, `source = "mod:<mod id>/<widget id>"`), and the text is gone after a restart until the mod sends it again.
* `pages.setSection` fills a `kind = "mod"` section of one of the person's pages that names this mod; `data` is what a page's script prints, at most 64 KiB.
* `page` is a list of the mod's own pages. The command `mods.page.<mod id>`, by the first page's title, opens that page in a tab or goes to the tab that has it, while the mod is on. The others are reached by links from it. A `start_page` opens from `pages.toml` (`page` or `default = "mod:<mod id>"`).

* History calls see only the sites in `crescent.history_hosts` (and names under them), the last 90 days of this Profile on this computer; at most 20 calls in 10 seconds. `BUSY: ...` means history was deleted during the call.
* There are no events for tabs, pins or folders. Read them when you need them.
* `tabs.open` and `pins.add` take only `http` and `https` addresses, with no user name or password. `tabs.open` with a `space` the window does not show opens the tab behind; `active: true` there also needs `spaces.switch`. While the window is making a Space, the tab goes behind and `active: true` answers `BUSY: ...`.
* `pins.add` refuses a tab that is already pinned, with the same message as for a tab it cannot pin or cannot find.
* `pins.list` gives only what is saved with a pin, so `url` and `title` can be empty.
* `tabs.open`, `pins.add` and `spaces.switch` together may change at most 20 things in 10 seconds (`LIMIT: ...`); refused calls and calls that change nothing do not count. While a window asks which page a new split shows, they answer `BUSY: ...`.
* Nothing of a Private window or of another Profile is ever in an answer. Their ids are answered like ids that do not exist.

| Permission | What the person is told |
| --- | --- |
| `spaces.read` | See the names of your Spaces |
| `tabs.read` | See which tabs are in which Space |
| `pins.read` | See your pins and Favorites, with their addresses |
| `folders.read` | See the names of your folders |
| `tabs.open` | Open pages |
| `pins.write` | Pin tabs |
| `spaces.switch` | Switch between your Spaces |
| `widgets` | Show a line in your sidebar |
| `pages` | Fill sections of your pages |
| `history.visited` | See which pages on the sites you name you have visited (optional only, with `history_hosts`) |
| `history.search` | The same, with their titles (optional only, with `history_hosts`) |

Ask for the fewest. A history permission is only ever optional, names its sites in `crescent.history_hosts` (no `*`, at most 20), and cannot be combined with site access (`host_permissions`, content scripts, `activeTab`), `tabs.open`, `pins.write` or the network permissions: the mod is then kept from sending what it reads anywhere.

## What `validate` says

Each line has a code and the key it is about: `MANIFEST` (the file or a key is wrong), `ID`, `ENTRY` (an entry or a file it names), `PERMISSION`, `REFUSED_KEY`, `FILES` (a link, a program, too many or too large files, a bad file name) and `HISTORY`. Fix the first error and run it again; later ones may go away. Files and folders whose names start with a dot are not part of a mod. A link anywhere in the folder is an error: copy the file instead. A compiled program is an error too.

`--json` gives the same as data (`state`, `problems` with `code`, `key` and `message`, `asks`, `hash`). The hash is what Crescent shows the person and compares on an update, so it changes whenever any file changes.

## What not to do

* Do not copy a mod from somewhere else into `mods/` for the person without showing them its `crescent mods validate` output and its permissions.
* Do not add permissions "just in case", host access, or content scripts when a panel will do.
* Do not claim a mod is on or working unless `crescent mods list` says so. Only a person's click in Settings › Mods turns one on.
