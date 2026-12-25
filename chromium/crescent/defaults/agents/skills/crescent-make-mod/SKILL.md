---
name: crescent-make-mod
description: "Make a mod for the person's installed Crescent Browser: a small Chrome extension in the config folder with a side panel, a line in the sidebar, a start page or a page. Use it to start from crescent mods new, edit the manifest and files, ask for few permissions, check it, and leave turning it on to the person. Triggers: make a Crescent mod, Crescent side panel, Crescent sidebar widget, show a timer in the Crescent sidebar, make my own Crescent start page, add a panel to Crescent, write a Crescent extension mod."
---
<!-- Copyright 2026 Crescent Authors. MIT License. -->

# Make a mod

A mod is a folder in `mods/` of the person's config folder: a Chrome MV3 extension whose `manifest.json` has a `crescent` key. The rules of the `crescent` skill apply: change only files in the config folder, back up before you change, ask before deleting. Read [mods.md](../crescent/mods.md) in the `crescent` skill for the full list of keys and calls.

**A mod is code that runs in the browser. Never turn one on, never approve one, and never say it is on unless `crescent mods list` says so. Only the person does that, in Settings > Mods.** Mods do not run on Windows yet or in Private windows.

## 1. Pick the kinds

| Kind | What it fills | Entry and permission |
| --- | --- | --- |
| `panel` | A side panel beside the page | `side_panel.default_path`, `sidePanel` |
| `sidebar_widget` | A line in the sidebar (at most 8) | a `background` worker, `widgets` |
| `start_page` | A new tab's page | `entries.start_page.path` |
| `page` | Pages of the mod's own, the first opened by a command | `entries.page` |

One mod may have several.

## 2. Make the folder

```sh
crescent mods new alex.pomodoro --kind panel   # or sidebar_widget, start_page, page
```

The id is `<user>.<name>`, each 1 to 32 of `a-z`, `0-9` and `-`, and it is the folder's name. Ids that start with `crescent.` are not allowed. It makes a small working mod, switched off, and refuses a folder that is already there. If the person has a mod of that name, read it and ask before you change it. If it says the config folder does not exist, make the folder that `crescent config check --json` names (`mkdir -p`) and run it again; if the check says the folder was refused, stop and tell the person why.

## 3. Write the manifest

The example below is a mod with a panel, a sidebar line and a start page. Start it with `--kind panel`, which makes `crescent-theme.js`; its `manifest.json` and `panel.html` you replace, and `panel.js`, `start.html` and `worker.js` you add, all given here.

Strict JSON: no comments, no trailing commas. Add a kind, its entry and only the permissions it needs.

```json manifest.json
{
  "manifest_version": 3,
  "name": "Pomodoro",
  "version": "0.1.0",
  "description": "A timer in the sidebar, a panel and a start page.",
  "permissions": ["crescent", "sidePanel"],
  "side_panel": { "default_path": "panel.html" },
  "background": { "service_worker": "worker.js" },
  "crescent": {
    "v": 1,
    "id": "alex.pomodoro",
    "kinds": ["panel", "sidebar_widget", "start_page"],
    "entries": {
      "panel": { "title": "Pomodoro" },
      "sidebar_widget": [{ "id": "timer", "title": "Pomodoro", "on_click": "panel" }],
      "start_page": { "path": "start.html", "title": "Pomodoro" }
    },
    "permissions": ["spaces.read", "widgets"]
  }
}
```

* `"crescent"` is always in `permissions`. Ask for the fewest: the person is shown each one before they turn the mod on. Do not add host access or content scripts when a panel will do. `nativeMessaging`, `debugger` and other keys that reach outside are refused.
* `crescent.permissions`: `spaces.read`, `spaces.switch`, `tabs.read`, `tabs.open`, `pins.read`, `pins.write`, `folders.read`, `widgets`, `pages`. `theme.get()` needs none.
* A widget's `on_click` is `"event"`, `"panel"` or `{ "open": "https://..." }`.
* Limits: manifest 256 KiB, 2,000 files and 20 MiB in all, titles 100 bytes, `name` 200, `description` 400.

## 4. Write the files

Pages of an extension may not run inline script. Keep scripts in files. `crescent-theme.js` (made by `mods new`) gives a page the `--crescent-*` colours.

```html
<!-- mods/alex.pomodoro/panel.html -->
<!doctype html>
<meta charset="utf-8">
<title>Pomodoro</title>
<style>body { margin: 16px; font: 13px system-ui; color: var(--crescent-panel-text); background: var(--crescent-panel); }</style>
<script src="crescent-theme.js"></script>
<script src="panel.js" defer></script>
<ul id="spaces"></ul>
```

```js
// mods/alex.pomodoro/panel.js
chrome.crescent.spaces.list().then(spaces => {
  for (const space of spaces) {
    const item = document.createElement('li');
    item.textContent = space.name;
    document.getElementById('spaces').append(item);
  }
});
```

```html
<!-- mods/alex.pomodoro/start.html -->
<!doctype html>
<meta charset="utf-8">
<title>Pomodoro</title>
<style>body { margin: 48px; font: 15px system-ui; color: var(--crescent-page-text); background: var(--crescent-page-top); }</style>
<script src="crescent-theme.js"></script>
<h1>Focus</h1>
```

The widget's worker sleeps; the line stays. Set it again at start. `text` is at most 80 characters, `badge` 4, `tooltip` 200, `tone` `normal`, `accent` or `warn`; at most 120 calls in 10 seconds.

```js
// mods/alex.pomodoro/worker.js
const fill = () => chrome.crescent.widgets.set('timer', {text: '25:00', badge: '1', tone: 'accent'});
fill();
chrome.runtime.onStartup.addListener(fill);
```

The sidebar shows the line only where the person's `layout.toml` places it (at most 12 widgets, 6 to a slot). Add it for them:

```toml
# layout.toml
[widget.timer]
slot = "sidebar.top"
source = "mod:alex.pomodoro/timer"
order = 10
```

A start page opens only when `pages.toml` says so (`default` or an `[[open]]` entry):

```toml
# pages.toml
default = "mod:alex.pomodoro"
```

A panel opens with the command **Pomodoro panel** (`mods.panel.alex.pomodoro`), from the command bar or a key in `keybindings.toml`.

A page (`crescent.entries.page`) opens in a tab with a command that has the page's title (`mods.page.alex.pomodoro`), from the same places. With more than one page the command opens the first, so link to the others from it.

## 5. Check it

```sh
crescent mods validate mods/alex.pomodoro   # run from the config folder; exit 0 and no warning
crescent mods list
crescent config check                       # layout.toml and pages.toml
```

Fix the first error and run it again.

## 6. Hand it over

Tell the person: **open Settings > Mods, find Pomodoro, read what it asks for and turn it on.** Then they see the panel (run **Pomodoro panel**), the line in the sidebar, and the start page in a new tab. Each Profile has its own switch. A change to any file turns it off again until they press **Review…**.

A mod that comes from a folder outside `mods/` or from git goes in with `crescent mods add <folder | https git address>`, or `mods update <id>`. It needs the running browser and only puts the mod where the person reviews it: they approve it in Settings > Mods, then turn it on.

The full manual page is `docs/manual/mods.md` in Crescent's source.
