---
name: crescent-make-page
description: "Make a page of the person's own for Crescent Browser: a folder in pages/ with a page.toml of feeds, a calendar, prices, a script's output or a note, and a pages.toml that says when it opens. Use it to build a morning page or a dashboard and check it. Triggers: make a Crescent page, make a Crescent dashboard, morning page in Crescent, show my feeds in Crescent, show my calendar on a new tab, change the Crescent start page, open a page at a time of day in Crescent."
---
<!-- Copyright 2026 Crescent Authors. MIT License. -->

# Make a page

A page is a folder `pages/<name>/` in the person's config folder with a `page.toml`: a few sections on one screen. `pages.toml` says which page opens in a new tab, and when. The rules of the `crescent` skill apply: change only files in the config folder, back up a file before you change it, and ask before deleting anything.

**A page loads nothing from the web until the person presses Allow, and runs no program unless Run my programs is on. You never press either, and never edit preferences to do it.** Pages are not shown on Windows yet.

## 1. Pick the sections

| Kind | Keys | What it shows |
| --- | --- | --- |
| `feed` | `feed`, `show` (1 to 50, default 5), `refresh` | An RSS, Atom or JSON Feed |
| `calendar` | `ics`, `days` (1 to 14), `refresh` | An iCalendar address |
| `quotes` | `symbols` (1 to 12), `source`, `refresh` | Prices from your script or a mod |
| `script` | `run`, `every` (30s to 24h) | What a file in `scripts/` prints |
| `html` | `file` | A file in the page's folder, with no script |
| `mod` | `mod` | What a mod sends |
| `unwatched` | `feed`, `show` (1 to 10), `refresh` | Entries of a feed that the person has not opened in this Profile |

**Order matters.** A page that you write or schedule can start a program at once when **Run my programs** is already on, or load from sites the person allowed for a page of that name before. So make a draft that only has `html`, and add the rest when they have agreed.

A private calendar address is a secret. Write `ics = "{secret:NAME}"` with a name you choose (`A-Z`, `0-9`, `_`), and ask the person to add it in **Settings > Advanced > Secrets**. A script gets the ones named in its section's `secrets = ["NAME"]`, as `CRESCENT_SECRET_NAME`. Never ask for the value, and never write one in a file.

## 2. Make a draft

The folder's name is the page's id: 1 to 32 of `a-z`, `0-9` and `-`, not starting with `-`. At most 16 pages. Find the config folder with `crescent config check --json`. If the page's folder exists it is the person's: read it first.

```toml
# pages/morning/page.toml
v = 1
title = "Morning"
columns = 2

[[section]]
id = "note"
kind = "html"
file = "note.html"
```

```html
<!-- pages/morning/note.html -->
<!doctype html>
<meta charset="utf-8">
<p style="font: 14px system-ui">Water the plants.</p>
```

An `html` file is at most 256 KiB, with no `<link>`, `<base>` or `http-equiv`; scripts in it do not run. Run `crescent config check`, then ask the person to open **Settings › Pages** and press **Open**.

## 3. Add what runs or loads

First say what each section will run or load, and add it, here or in `pages.toml`, only after they agree:

* `script`, and `quotes` with `script:<name>`: runs that file of `scripts/`.
* `feed`, `calendar`: loads the address. It comes from the person; never invent one.
* `unwatched`: loads the feed, and reads the history of its site.
* `mod`, and `quotes` with `mod:<id>`: shows what a mod sends. Add it only once a mod that is on has the `pages` permission and calls `setSection` (`kind = "mod"`, `mod = "<id>"`).

```toml
# pages/morning/page.toml
v = 1
title = "Morning"
columns = 2
refresh = "15m"

[[section]]
id = "news"
kind = "feed"
title = "News"
feed = "https://news.example.com/feed.xml"
show = 5

[[section]]
id = "today"
kind = "calendar"
ics = "https://calendar.example.com/me.ics"
days = 1

[[section]]
id = "stocks"
kind = "quotes"
symbols = ["AAPL"]
source = "script:quotes"

[[section]]
id = "ci"
kind = "script"
run = "ci-status"
every = "5m"

[[section]]
id = "note"
kind = "html"
file = "note.html"
```

* `columns` is 1 to 3; `refresh` is 5m to 24h (default 15m). Each `[[section]]` has an `id` of its own; any may have a `title`. At most 24 sections. A section with a mistake is left out with a warning.
* Addresses must be `https`, never a local name or a number.
* `page.toml` is at most 64 KiB.

Make each program the page names, and make it executable (`chmod +x scripts/ci-status scripts/quotes`). Show it to the person first. It has 30 seconds, prints at most 64 KiB, and prints one JSON object. These two print fixed text: change them to get it from the source the person names.

```sh
#!/bin/sh
# scripts/ci-status
printf '%s' '{"v": 1, "layout": "list", "items": [{"title": "Build passed", "subtitle": "main", "url": "https://ci.example.com/1", "badge": "ok", "tone": "accent"}]}'
```

```json page-data
{"v": 1, "layout": "list", "items": [{"title": "Build passed", "subtitle": "main", "url": "https://ci.example.com/1", "badge": "ok", "tone": "accent"}]}
```

`layout` is `list` (`items`), `table` (`columns` and `rows`), `stat` (`stats`, each `label`, `value`, `delta`), `text` (`text`) or `quotes`. A `quotes` section takes only `quotes`:

```sh
#!/bin/sh
# scripts/quotes
printf '%s' '{"v": 1, "layout": "quotes", "quotes": [{"symbol": "AAPL", "price": "231.40", "change": "+1.2%"}]}'
```

```json page-data
{"v": 1, "layout": "quotes", "quotes": [{"symbol": "AAPL", "price": "231.40", "change": "+1.2%"}]}
```

## 4. Say when it opens

```toml
# pages.toml
tz = "local"
default = ""

[[open]]
page = "morning"
days = "mon-fri"
from = "06:00"
to = "11:00"
on = ["new_tab"]
```

The first entry that matches wins; write each as `[[open]]`. `days` is `"daily"`, a day, a range such as `"fri-mon"` or a list; `from` is included and `to` is not; a `to` before `from` runs past midnight; `on` is `"launch"` and `"new_tab"`. `page` is a page's name, `"mod:<id>"` (a mod's start page) or `""` (Crescent's own). `default` is used when nothing matches.

## 5. Check it

Run `crescent config check`. It reads `pages.toml` and every page and says what is wrong, with the line. Of the pages it shows the folder names, the config folder's path and counts, not titles or addresses. Fix every warning. It fetches and runs nothing.

## 6. Hand it over

Tell the person to open **Settings > Pages** and press **Open** (or go to `chrome://crescent-page/morning`). On the page they press **Allow** to load the sites it names; **Stop loading** takes it back. For `unwatched` they also press **Allow history**; **Stop reading history** takes it back. For programs they turn on **Run my programs** in Settings > Advanced; until then the section says it needs their OK. To keep the page, they pin it like any page (Cmd+D); the pin stays on this computer.

The full manual page is `docs/manual/pages.md` in Crescent's source.
