<!-- Copyright 2026 Crescent Authors. MIT License. -->
# SuperBoost

A SuperBoost is your own CSS for a site. It is a folder in your [config folder](config-folder.md), and Crescent puts the CSS on the site's pages. There is nothing to install: write a file, and the page changes.

This version applies the **CSS** of a SuperBoost (`style.css` and `zap.css`). `script.js` and a boost's commands are read and checked, but nothing runs them yet.

## Make one

1. Open the config folder (**Settings > Advanced > Open config folder**) and make a folder `superboosts/notes.example/` in it. The folder's name is the boost's id: 1 to 64 of `a-z`, `0-9`, `.` and `-`, starting with a letter or a digit.
2. In it, write a file called `style.css`:

```css
body { max-width: 60rem; margin: 0 auto; }
```

3. Save the file. Every page of `notes.example` that is open changes within about a second, and so does every page you open. There is no need to restart or to reload.

With no `boost.toml`, or one without `sites`, the folder's name is the site. That is the smallest SuperBoost: a folder named after a site, with a `style.css` in it.

## The files

| File | What it is |
| --- | --- |
| `boost.toml` | Which pages the boost is for, and whether it is on. Optional. |
| `style.css` | Your CSS, up to 256 KiB. |
| `zap.css` | The elements you have zapped, as CSS. It goes on last, so it wins over `style.css`. Up to 256 KiB. |
| `script.js` | A script. Not run yet. |

The CSS goes on in this order: the `[vars]` of `boost.toml`, then `style.css`, then `zap.css`. A `[vars]` entry `density = "compact"` is `var(--boost-density)` in your CSS.

An example with every key of `boost.toml` explained comes with Crescent, in `Contents/Resources/defaults/superboosts/` on macOS. Copy it into your own `superboosts/` folder under a new name; do not edit the original, an update replaces it.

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
/* zapped 2026-12-22 */
div[data-testid="meet-sidebar"] { display: none !important; }
```

Crescent makes the folder when there is none, with nothing else in it, so a Zap turns on nothing but itself. On an `http` page it also writes a `boost.toml` with `http = true`. A boost that is off is left off: turn it on before you zap. A boost that is not for the page, a linked or read-only file, and a `zap.css` with something unfinished in it (an open comment or bracket) are refused, with the reason.

**Taking one back.** The list behind the bolt button shows the Zaps of each boost, each with a **Remove** button. Removing takes out that rule and its comment line and nothing else. You can also delete the lines by hand. Your own rules in `zap.css` stay as they are; a rule you wrote in exactly the form above is listed too.

Zap never works in a private window, on the Chrome Web Store or on Crescent's own pages, and it cannot zap the whole page. It cannot reach inside a frame (the frame as a whole can be zapped) or inside a component's closed parts. A page can choose not to let the pointer through to Zap.

**A site that changes later can make a Zap match something else**, or nothing. The rule names the part by what it looked like when you pressed it. Remove the Zap and pick again.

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
* **A link that leads nowhere** (a `boost.toml`, `style.css` or `zap.css`, or the boost's folder, that is a link to a file that is not there) counts as a file that cannot be read, not as no file: the boost stays as it last worked. A boost whose `boost.toml` goes missing in this way never falls back to the folder's name as its site.
* **CSS that loads something** (a `url()` or an `@import` of another host, in `style.css`, in `zap.css` or in a `[vars]` value) is applied; a stylesheet that loads from a host sends that host a request for each page. Crescent says where from. Use CSS that stands on its own where you can.

**Settings > SuperBoosts** shows these messages under the boost. The popover shows the one of a boost that keeps its last good version. `crescent config check` reads your `superboosts/` folder too, and lists each boost with its warnings, among them CSS that loads from a host (with the file and line, and what to do about a `var()` that the page can point at an image). A boost that does not load is an error there.

## Together with Boosts in Library

The Boosts of the Library are kept in your Profile and are a different thing. Both apply: a page of a site that has a Boost of the Library and a SuperBoost gets both stylesheets, and turning one off does not turn the other off.

## Limits

* At most 200 SuperBoosts are read, the first ones by name. `boost.toml` is up to 64 KiB.
* On Windows the config folder's changes are not seen while Crescent runs: a boost you changed is read at the next start.
* A tab that Crescent brings back at start gets the CSS as soon as the engine has it, which may be a moment after the page appears.
