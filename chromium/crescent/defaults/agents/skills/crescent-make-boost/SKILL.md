---
name: crescent-make-boost
description: "Make a SuperBoost for the person's installed Crescent Browser: a folder in the config folder that restyles one site, hides parts of it, or adds a script to it. Use it to make a site calmer, wider, denser or easier to read, to hide a banner or sidebar for good, or to add a small command to a site, then check it. Triggers: make a Crescent SuperBoost, boost a website in Crescent, restyle a site in Crescent, hide this banner in Crescent, add a user script in Crescent, add a user style in Crescent, run a script on one site in Crescent."
---
<!-- Copyright 2026 Crescent Authors. MIT License. -->

# Make a SuperBoost

A SuperBoost is a folder in `superboosts/` inside the person's config folder. You write plain-text files in it and Crescent puts them on the site's pages within about a second (on Windows, at the next start). The rules of the `crescent` skill apply: change only files in the config folder, never touch anything in the app, back up a file before you change it, and ask before deleting anything.

**A script is code that acts as the person on that site. CSS you may write; a script runs only after the person turns its Scripts switch on. Never turn it on, never tell them it is on, and never edit Crescent's preferences.**

## 1. Pick the files

* **`style.css`**: your CSS. Use it for almost everything: widen, recolor, hide.
* **`boost.toml`**: which pages, and `[vars]`. Optional: without it, the folder's name is the site.
* **`zap.css`**: parts hidden with **Zap** (the person presses them on the page). It goes on after `style.css`. You rarely write it.
* **`script.js`**: only when CSS cannot do it. It needs the person's click.

## 2. Make the folder

Find the config folder with `crescent config check --json` (the `status.folder` field). The folder's name is the boost's id: 1 to 64 of `a-z`, `0-9`, `.` and `-`, starting with a letter or a digit. Name it after the site, such as `superboosts/notes.example/`. If it already exists it is the person's: read it, change it only if they asked, and back the file up first (`cp style.css style.css.$(date +%s).bak`, a name that ends in `.bak`).

**For a new boost save `boost.toml` first**: without it a `style.css` is on every page of the site the folder is named after. **In a boost that exists, keep `enabled` as it is**: turning it on can start its approved script. The person does that with the switch.

```toml
# superboosts/notes.example/boost.toml
v = 1
name = "Calm notes"
enabled = true
sites = ["notes.example"]
paths = ["/app/*"]
exclude = ["/app/print*"]
frames = "top"
run_at = "idle"
world = "isolated"
permissions = ["tabs.open"]

[command.new-note]
title = "New note"
key = "Mod+Alt+Shift+N"

[vars]
leading = 1.6
```

```css
/* superboosts/notes.example/style.css */
main { max-width: 60rem; margin: 0 auto; }
.sidebar-ad { display: none !important; }
body { line-height: var(--boost-leading); color: var(--crescent-page-text); }
```

* `v = 1`. Keys go above the first `[table]`. **The boost applies to no page** when a top key is unknown; `sites`, `paths`, `exclude` or `enabled` is under a `[table]`; no entry of `sites` or `paths` reads; an entry of `exclude` does not read; or the file does not parse (a boost that worked keeps its last good version). An `enabled` that is not `true` or `false` turns it off. Any other mistake is a warning: that part is left out or takes its default, and the boost still runs.
* `sites` are host names (no `https://`, port or path); `"*.example.com"` covers the host and its subdomains. Only `https` pages unless `http = true`. `paths` and `exclude` start with `/`; `*` matches anything. Leave them out for every page.
* `frames` is `"top"` (default) or `"all"`; `run_at` is `"start"`, `"end"` or `"idle"` (default); `world` is `"isolated"` (default) or `"main"`.
* `[vars]` becomes `var(--boost-<name>)` in your CSS. The `--crescent-*` theme variables are there too.
* CSS is on the page before the first paint only when the boost has no `paths`, no `exclude` and no site that takes in the Chrome Web Store (`*.google.com`). Otherwise it goes on once the page has loaded.
* Limits: `style.css` and `zap.css` 256 KiB each, `script.js` 512 KiB, `boost.toml` 64 KiB, 50 `sites`, 50 `paths`, 50 `exclude`, 20 commands, 50 vars.
* CSS that loads something (`url()` or `@import` from a host) sends that host a request for each page. Avoid it, and say so if you cannot.

A Zap line, if the person made one, looks like this. Keep your hand off it unless they asked:

```css
/* superboosts/notes.example/zap.css */
/* zapped 2026-12-22 */
div[data-testid="promo"] { display: none !important; }
```

## 3. A script, only if needed

Show the person the whole script before you write it. It runs inside a function on the boost's pages, in a world of its own, and reads and changes the page's elements.

```js
// superboosts/notes.example/script.js
crescent.onCommand.addListener(name => {
  if (name === 'new-note') crescent.tabs.open({url: 'https://notes.example/app/new'});
});
```

It may call:

| Call | Needs in `permissions` |
| --- | --- |
| `crescent.vars`, `crescent.theme.get()`, `crescent.storage.get/set/remove`, `crescent.onCommand.addListener` | nothing |
| `crescent.spaces.list()`, `.getActive()` | `spaces.read` |
| `crescent.spaces.switch(id)` | `spaces.switch` |
| `crescent.tabs.list()`, `.getSpace(id)` | `tabs.read` |
| `crescent.tabs.open({url, space, active})` | `tabs.open` |
| `crescent.pins.list()` | `pins.read` |
| `crescent.pins.add({tabId, folder})` | `pins.write` |
| `crescent.folders.list()` | `folders.read` |

Ask for the fewest. All calls return promises. `[command.<name>]` adds a command to the command bar on the boost's pages; `key` is a default, and `keybindings.toml` can change it:

```toml
# keybindings.toml
[all]
"Mod+Alt+Shift+M" = "boost.notes.example.new-note"
```

`world = "main"` puts the script in the page's own world, with no `crescent` object and no commands.

## 4. Check it

Run `crescent config check`. Each boost is listed with its warnings and errors. A warning means something was ignored: fix it. A boost that stops reading keeps its last good version on the page while Crescent runs.

**Look at your CSS in a throwaway session.** It has a window of its own, signed in nowhere and with no SuperBoost, so you put the CSS on the page yourself. Nobody is asked, and nothing of the person's changes. In the boost's folder:

```sh
(
  set -eu
  css=$(python3 -c 'import json, sys; print(json.dumps(open(sys.argv[1], encoding="utf-8").read()))' style.css)
  session="boost-look-$(python3 -c 'import secrets; print(secrets.token_hex(8))')"
  running=$(crescent status --json)
  profile=$(printf '%s' "$running" | python3 -c 'import json, sys; print(next(one["dir"] for one in json.load(sys.stdin)["data"]["profiles"] if one["active"]))')
  set -- --session "$session" "--profile=$profile"
  trap 'crescent close "$@" >/dev/null 2>&1 || true' EXIT
  trap 'exit 130' HUP INT TERM
  crescent open --isolated https://notes.example/app/ "$@"
  crescent screenshot "$@"
  crescent eval "{ const sheet = new CSSStyleSheet(); sheet.replaceSync($css); document.adoptedStyleSheets = [...document.adoptedStyleSheets, sheet]; }" "$@"
  crescent screenshot "$@"
)
```

Run the whole block at once. The session has a new name each time, because a name that is in use would take over that session and then close it. The Profile is asked for once and named in every command: a session is found only in its own Profile, and the person may go to a window of another one meanwhile. The block stops at the first step that fails, and closes its own session in any case.

Each `screenshot` prints where its picture is: the first is the page as it was, the second with your CSS. Open both. What this does not show:

* A page behind a sign-in. Do not sign in there. Ask the person to look instead.
* `[vars]` and the theme variables. `var(--boost-leading)` has no value there, so put `:root { --boost-leading: 1.6; }` in front of the CSS in a copy outside the config folder, and look at the copy.
* An `@import`, a script, and whether `sites` and `paths` are right.

It needs a running Crescent that lets programs talk to it. With exit 3, see `cli.md` of the `crescent` skill.

Then look at the boost itself. Ask the person to open the site. If they let programs talk to the running browser, `crescent open https://notes.example/app/` opens it in a tab of your own, with no other permission. Reading the page (`crescent is visible ".sidebar-ad"`, `crescent get box main`) also needs their permission for that site: Crescent asks them, and they answer, you never do.

## 5. Tell the person

Name the folder and what changes. CSS is already on. For a script say: **press the bolt button in the page bar (or open Settings > SuperBoosts) and turn on Scripts for this boost.** The popover shows where it runs and what it may ask for. Any change to `script.js`, or to `sites`, `http`, `paths`, `exclude`, `frames`, `world` or `permissions`, turns the switch off again. Scripts do not run on Windows. To switch a boost off, they press the bolt button, or run **Toggle SuperBoost on This Site**.

The full manual page is `docs/manual/superboost.md` in Crescent's source.
