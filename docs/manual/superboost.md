<!-- Copyright 2026 Crescent Authors. MIT License. -->
# SuperBoost

A SuperBoost is your own CSS, and if you want a script, for a site. It is a folder in your [config folder](config-folder.md), and Crescent puts it on the site's pages. There is nothing to install: write a file, and the page changes. A script also needs you to [turn it on](#scripts). An agent can write one for you with the `crescent-make-boost` skill ([agents](agents.md#skills-for-agents)). To add something of your own to Crescent itself, see [Mods](mods.md) and [your own pages](pages.md).

## Make one

1. Open the config folder (**Settings > Advanced > Open config folder**) and make a folder `superboosts/notes.example/` in it. The folder's name is the boost's id: 1 to 64 of `a-z`, `0-9`, `.` and `-`, starting with a letter or a digit.
2. In it, write a file called `style.css`:

```css
/* superboosts/notes.example/style.css */
body { max-width: 60rem; margin: 0 auto; }
```

3. Save the file. Every page of `notes.example` that is open changes within about a second (on Windows, at the next start), and so does every page you open. There is no need to restart or to reload.

With no `boost.toml`, or one without `sites`, the folder's name is the site. That is the smallest SuperBoost: a folder named after a site, with a `style.css` in it.

## The files

| File | What it is |
| --- | --- |
| `boost.toml` | Which pages the boost is for, and whether it is on. Optional. |
| `style.css` | Your CSS, up to 256 KiB. |
| `zap.css` | The elements you have zapped, as CSS. It goes on last, so it wins over `style.css`. Up to 256 KiB. |
| `script.js` | A script, up to 512 KiB. It runs only with the boost's [Scripts switch](#scripts) on. |

The CSS goes on in this order: the `[vars]` of `boost.toml`, then `style.css`, then `zap.css`. A `[vars]` entry `density = "compact"` is `var(--boost-density)` in your CSS.

An example with every key of `boost.toml` explained comes with Crescent, in `Contents/Resources/defaults/superboosts/` on macOS. Copy it into your own `superboosts/` folder under a new name; do not edit the original, an update replaces it.

## boost.toml

Every key is optional. The boost applies to no page when a top key is unknown; `sites`, `paths`, `exclude` or `enabled` is under a `[table]`; no entry of `sites` or `paths` reads; an entry of `exclude` does not read; or the file does not parse (a boost that worked keeps its last good version). An `enabled` that is not `true` or `false` turns it off. Any other mistake is a warning: that part is left out or takes its default, and the boost still runs.

```toml
# superboosts/notes.example/boost.toml
v = 1
name = "Calm notes"
sites = ["notes.example"]
paths = ["/app/*"]
permissions = ["tabs.open"]

[command.new-note]
title = "New note"

[vars]
leading = 1.6
```

```js
// superboosts/notes.example/script.js
crescent.onCommand.addListener(name => {
  if (name === 'new-note') crescent.tabs.open({url: 'https://notes.example/app/new'});
});
```

`crescent config check` reads your boosts and says what is wrong with each.

## Switch one on or off

* **On the page bar.** A page that a SuperBoost is for, on or off, has a button with a bolt. It is solid while one of the page's boosts is on. Press it for a switch for each boost, and **Edit CSS…**, which opens the boost's folder. Turning a boost off takes its CSS off the page at once, without a reload. A narrow page bar leaves the button out; the command below does the same.
* **With the command** `superboost.toggle_site` (**Toggle SuperBoost on This Site** in the command bar). With one boost for the page it switches it; with several it opens the same list. It has no default key: give it one in `keybindings.toml`. A script can run it with `crescent commands run superboost.toggle_site` (it asks you first). With several boosts for the page it says which, and switches none.
* **In Settings > SuperBoosts**, which lists every folder of `superboosts/`, with its sites, its state, why it did not load, its switch and **Edit CSS…**.

The switch writes `enabled` in the boost's `boost.toml` and changes nothing else in it: your comments and the order of the keys stay. A folder with no `boost.toml` gets one, with a comment that says who made it. The file as it was is kept as `boost.toml.bak`. The switch is off, with the reason under it, when the file cannot be written: the config folder, `superboosts/`, the boost's folder or `boost.toml` is a link, the file is read-only, or this copy of Crescent runs with its own data folder. It is also off while a boost keeps its last good version, until you fix the file, and every switch is off while `superboosts/` cannot be listed.

A switch writes only over the `boost.toml` it was shown from. If the file has changed, gone or appeared since, nothing is written and a notice says so: press again. A second press while the first is still being written is refused the same way. In full screen with no page bar, the command with several boosts shows a notice that names them.

The Boosts in Library are separate. Both apply.

## Zap: hide a part of a page for good

Zap hides one part of a page, such as a banner or a side panel, and keeps it hidden.

**A Zap is for the whole site, not for one page**, as a boost is: every path and port of the host. While you pick, Crescent says so ("Hidden on all of example.com"). If the site's boost is also for other sites or for frames, or only for some pages, it says that too, before you press.

1. Start it: press **Zap…** in the list behind the bolt button, or run `superboost.zap` (**Zap an Element** in the command bar; it has no default key). A site that has no SuperBoost yet has no bolt button, so use the command there.
2. Move the pointer. What is under it is outlined. Press it: it is gone, and stays gone.
3. Press more, or press **Esc** to finish. **⌘Z** (Ctrl+Z on Windows and Linux) takes back the last one, also several times. A press or an undo made while the one before is still being saved does nothing.

**Shift+press** hides the element and the others of the same kind beside it, such as every card of a list.

Picking also ends when you leave the page, when its tab or split pane is no longer the active one, when you press **Remove** in the list, and when you run the command again. **Esc** ends it wherever the keyboard is in that window. A page cannot keep **Esc** or **⌘Z** from working. A press hides nothing on the dark area around a dialog, or where the outlined part has moved away; if the page removes or changes Crescent's outline, picking ends.

A Zap is one rule in `superboosts/<site>/zap.css`, where `<site>` is the page's host:

```css
/* superboosts/notes.example/zap.css */
/* zapped 2026-12-22 */
div[data-testid="meet-sidebar"] { display: none !important; }
```

Crescent makes the folder when there is none, with nothing else in it, so a Zap turns on nothing but itself. On an `http` page it also writes a `boost.toml` with `http = true`. A boost that is off is left off: turn it on before you zap. A boost that is not for the page, a linked or read-only file, and a `zap.css` with something unfinished in it (an open comment or bracket) are refused, with the reason.

**Taking one back.** The list behind the bolt button shows the Zaps of each boost, each with a **Remove** button. Removing takes out that rule and its comment line and nothing else. You can also delete the lines by hand. Your own rules in `zap.css` stay as they are; a rule you wrote in exactly the form above is listed too.

Zap never works in a private window, on the Chrome Web Store or on Crescent's own pages, and it cannot zap the whole page. It cannot reach inside a frame (the frame as a whole can be zapped) or inside a component's closed parts. A page can choose not to let the pointer through to Zap.

**A site that changes later can make a Zap match something else**, or nothing. The rule names the part by what it looked like when you pressed it. Remove the Zap and pick again.

## Scripts

A boost's `script.js` does not run until you turn its **Scripts** switch on, in the bolt button's popover or in Settings > SuperBoosts. The popover says first where it will run and what it may ask Crescent for. A script acts as you on the site: it can read the page and do what you could do there, so read it first.

**Scripts do not run on Windows in this version.** The check of code from elsewhere is not built there, so no boost's script runs there and the switch cannot be turned on. The CSS works.

The switch is for exactly the script you turned it on for. It goes off when Crescent sees other bytes in `script.js`, even one, or another `sites`, `http`, `paths`, `exclude`, `frames`, `world` or `permissions` in `boost.toml`. It then stays off until you turn it on, also when the old file comes back. The popover says why. The CSS stays on. A change that is undone before Crescent reads the folder is not seen, and removing `script.js` leaves the switch as it was: there is nothing to run. The switch is kept in your Profile, never in the config folder, so another Profile and another computer ask again. A boost that you [approve as code from elsewhere](code-from-elsewhere.md) is switched on in the Profile you approved it in.

While the boost's folder, `boost.toml` or `script.js` cannot be read, the script does not run. The CSS keeps its last good version.

* **Where it runs.** On the boost's pages only, in the top frame unless `frames = "all"`, when `run_at` says, and in documents that are HTML. Never in a private or Guest window, on the Chrome Web Store, on an extension or `chrome:` page, or in safe mode. A page's own security policy does not stop it. The script runs inside a function, so what it declares at the top is its own and not a global.
* **Turning it off** stops it from the next load. A page that starts to load in the moment the switch goes off may still run it; it can then ask Crescent for nothing. What has already run in an open page is still there; the popover offers **Reload**. A page that ran an earlier version of the script can ask Crescent for nothing until you reload it.
* **At most ten boosts for one page.** The browser cannot keep more scripts apart. When more than ten boosts with scripts name sites that meet, the first ten by folder name run, and the popover and Settings name the ones left out.

### What is apart and what is shared

Each boost's script has a world of its own. **JavaScript values and messages are apart:** neither the page nor another boost sees the script's variables or functions, or what it asks Crescent for. **The page's document is shared:** the script reads and changes the same elements the page shows. The page sees those changes, and it can change what the script reads. Do not trust what a script finds in a page.

With `world = "main"` the script runs in the page's own world instead, where the page can see and change all of it, and it has no `crescent` object.

### What a script may call

A script in its own world has a `crescent` object. Calls return promises.

| Call | Needs in `permissions` |
| --- | --- |
| `crescent.vars` (the `[vars]` of `boost.toml`) | nothing |
| `crescent.theme.get()` | nothing |
| `crescent.storage.get(key)`, `.set(key, value)`, `.remove(key)` | nothing. Each boost has its own, up to 1 MiB, and all boosts of a Profile together have 10 MiB |
| `crescent.spaces.list()`, `.getActive()` | `spaces.read` |
| `crescent.spaces.switch(id)` | `spaces.switch` |
| `crescent.tabs.list()`, `.getSpace(id)` | `tabs.read` |
| `crescent.tabs.open({url, space, active})` | `tabs.open` |
| `crescent.pins.list()` | `pins.read` |
| `crescent.pins.add({tabId, folder})` | `pins.write` |
| `crescent.folders.list()` | `folders.read` |
| `crescent.onCommand.addListener(name => …)` | nothing |

**What a boost has saved stays when you remove the boost.** It is kept in the Profile under the boost's folder name, and it goes on taking room of the 10 MiB. A boost that you later give the same folder name finds it again. To delete it, let the script call `crescent.storage.remove(key)` for each key before you remove the folder.

The limit on how often Crescent is asked to open, pin or switch is one for all boosts together.

The browser answers a call only for a boost whose script is on and runs at the address of the document that asks. It cannot tell the boosts of one document apart if the page's own process is taken over by an attacker: such a process could use the permissions of any boost that runs in that document.

### Commands and keys

`[command.<name>]` in `boost.toml` adds a command to the command bar, on the pages where the boost's script runs. Running it calls the script's `onCommand` listeners with `<name>`. Its `key` is a default:

* A line in `keybindings.toml` for the key or for the command (`boost.<id>.<name>`) wins, and a key that Crescent, the system or editing already uses is not taken.
* The page gets the key first. Only when the page does not use it does it run the command.
* Two boosts for different sites may ask for the same key: on each page it runs the one that is there. On a page where both are, it runs neither, and the popover says so.

`crescent commands run` does not run a boost's commands.

## Which pages

`sites` names the hosts. `"*.example.com"` covers `example.com` and its subdomains. Only `https` pages, unless `http = true`. `paths` limits the boost to some paths of the site (`"/mail/*"`) and `exclude` takes some out. `enabled = false` keeps the boost in its folder and applies none of it.

A SuperBoost applies to web pages that are HTML. (The engine hands a boost's CSS out by address, so a document of another kind at one of its pages can have it for a moment; Crescent then takes it off.) It does not apply to a PDF, an image, the source of a page (`view-source:`), Crescent's own pages, the Chrome Web Store (`chromewebstore.google.com`, and `chrome.google.com/webstore`), a private window or a Guest window. A boost for `*.google.com` is for every Google site except the store.

## When the CSS arrives

* **A boost with no `paths` and no `exclude`** is handed to the browser's own engine. Its CSS is on the page before the page's first script runs and before the first paint, so the page never shows in its own colours first. A page cannot remove it, and a page whose security policy allows no style of its own (`style-src 'none'`) is still styled: the CSS is yours, not the page's.
* **A boost with `paths` or `exclude`** is put on each page by Crescent once the page has loaded, because the engine cannot tell paths. A page can show in its own colours for a moment first. When a page moves out of the boost's paths without a reload (a single-page site), the CSS comes off, and when it moves back it goes on again.
* **A boost for a whole family of sites that includes the Chrome Web Store** (`*.google.com`) is put on each page by Crescent too, in the same way: that is how the store stays out of it, whatever the pattern says.
* `frames = "all"` styles frames inside the page too, for both kinds. A frame is judged by its own address: in a boost with `paths`, a frame is styled only when its own path is one of them. Turning the boost off takes the CSS off every frame.

A boost that is turned off, or whose file you change, changes the pages that are open at once, without a reload.

## The theme variables

A page that a SuperBoost applies to also gets the same `--crescent-*` variables that Crescent's own pages draw with, for the look of the Space the tab is in (`var(--crescent-accent)`, and so on). They follow the Space: when its look changes, the page's variables change. A page that no boost applies to never has them, and a page can't ask for them.

## A mistake keeps the last good version

* **A file that stops reading cleanly** (a `boost.toml` that does not parse, a CSS file that is too large or is not UTF-8 text, a file that is a pipe) leaves the boost as it last worked. Crescent keeps that version until you fix the file, or until you quit: a boost that has never read cleanly is not applied.
* **A folder you remove** takes the boost away.
* **A folder whose name is not an id** (capitals, spaces) is skipped.
* **A link that leads nowhere** (a `boost.toml`, `style.css`, `zap.css` or `script.js`, or the boost's folder, that is a link to a file that is not there) counts as a file that cannot be read, not as no file: the boost stays as it last worked. A boost whose `boost.toml` goes missing in this way never falls back to the folder's name as its site.
* **CSS that loads something** (a `url()` or an `@import` of another host, in `style.css`, in `zap.css` or in a `[vars]` value) is applied; a stylesheet that loads from a host sends that host a request for each page. Crescent says where from. Use CSS that stands on its own where you can.

**Settings > SuperBoosts** shows these messages under the boost. The popover shows the one of a boost that keeps its last good version. `crescent config check` reads your `superboosts/` folder too, and lists each boost with its warnings, among them CSS that loads from a host (with the file and line, and what to do about a `var()` that the page can point at an image). A boost that does not load is an error there.

## Together with Boosts in Library

The Boosts of the Library are kept in your Profile and are a different thing. Both apply: a page of a site that has a Boost of the Library and a SuperBoost gets both stylesheets, and turning one off does not turn the other off.

## Limits

* A script with `paths` or `exclude` is checked against the address the page has when the script is put on it. A page that changes its own address before an `idle` script runs can have the script at an address outside `paths`.
* At most 200 SuperBoosts are read, the first ones by name. `boost.toml` is up to 64 KiB.
* On Windows the config folder's changes are not seen while Crescent runs: a boost you changed is read at the next start.
* A tab that Crescent brings back at start gets the CSS as soon as the engine has it, which may be a moment after the page appears.
