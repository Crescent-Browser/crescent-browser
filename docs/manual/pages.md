<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Your own pages

Your own pages, one folder each in your [config folder](config-folder.md): `pages/<name>/page.toml`. A page is a few sections on one screen, such as the newest video of a channel you follow, a few prices, a calendar or a page of your own. `pages.toml` says which page opens when.

Open a page at `chrome://crescent-page/<name>`, or at `chrome://crescent-start/?page=<name>`, or let `pages.toml` open one in every new tab. **Settings > Pages** lists your pages, says which one opens now and why, and what comes next, with **Open** and **Open folder**. `crescent config check` checks the files: it reads `pages.toml` and every `page.toml`, says what is wrong with the line and column, and says in counts what each page would load from the web and what it would run. Of your pages it shows the folder names; it never repeats a title, an address, a key or a value you wrote, and gives the line and column instead. The rest of the report does not promise that: other files' messages can name a key, and the report starts with the path of your config folder. Read it before you paste it. The check itself fetches and runs nothing.

An agent can write one for you with the `crescent-make-page` skill ([agents](agents.md#skills-for-agents)).

## Make one

A page is a folder with a `page.toml`:

```toml
# pages/morning/page.toml
title = "Morning"
columns = 2           # 1 to 3
refresh = "15m"       # 5 minutes to 24 hours

[[section]]
id = "news"
kind = "feed"         # RSS, Atom or JSON Feed
feed = "https://news.example.com/feed.xml"
show = 5
```

* The folder's name is the page's name: 1 to 32 of `a-z`, `0-9` and `-`, and not `-` first. At most 16 pages are read, out of the first 256 entries of `pages/`. A folder that is skipped for its name is told by its place in `pages/`, not by its name.
* A page has up to 24 sections. Each has an `id` that is its own on that page and a `kind`: `unwatched`, `quotes`, `calendar`, `feed`, `script`, `html` or `mod`. The file `defaults/pages/morning/page.toml` in the app shows every kind and key.
* Web addresses must be `https`. An address of a computer on your own network, or one written as numbers, is not allowed.
* `title` and `columns` are optional, and a section may have a `title` of its own.
* A section that has a mistake is left out, and the page and `config check` say why. The rest of the page still works. A file that does not parse, or is larger than 64 KiB, is not read at all.

Pages come from your config folder, so every Profile of yours shows the same pages (not a Private or Guest window), and a pin of a page may be moved with its Space between Profiles.

## The sections

| Kind | Keys |
| --- | --- |
| `feed` | `feed`, `show` (1 to 50, default 5), `refresh` |
| `calendar` | `ics`, `days` (1 to 14), `refresh` |
| `quotes` | `symbols` (1 to 12), `source` (`script:<name>` or `mod:<id>`), `refresh`, `secrets` (with a script) |
| `script` | `run` (a file in `scripts/`), `every` (30 seconds to 24 hours), `secrets` |
| `html` | `file` (in the page's folder) |
| `mod` | `mod` |
| `unwatched` | `feed`, `show` (1 to 10), `refresh` |

On an open page:

* An edit of `page.toml` or of an html file shows within a few seconds, with no reload. A `page.toml` that stops reading keeps its last good version, and the page says why; it runs none of its programs until it reads again. So too while `pages/` cannot be listed. (A browser that has just started has no earlier version, and shows only the reason.)
* `html` shows a file of the page's folder, up to 256 KiB, in a frame where nothing runs: no script, no form, nothing loaded from the web. Inline styles and `data:` pictures work. Links in it do not open. A file with a `<link>` or `<base>` element or an `http-equiv` attribute is refused. All the html files of all pages together are at most 16 MiB. A link to a file is not followed.
* `script` shows what `scripts/<run>` prints, at most 64 KiB, within 30 seconds. It runs only while its page is shown (the visible tab of a window that is shown): when the page is first shown and then once every `every`, however often the page is opened or reloaded, and only with [Run my programs](programs.md) on. While that is off, the section says that it needs your OK. A page that is closed, or hidden for 5 seconds, has its running program stopped.
* `mod` shows what a mod sends with [`chrome.crescent.pages`](mods.md#what-a-mod-can-call-chromecrescent).
* `feed` shows the newest items of an RSS, Atom or JSON Feed address. `calendar` shows the events of an iCalendar address for today, or for the next `days`. `quotes` shows the prices your own script or a mod sends.
* `unwatched` shows the newest entries of a feed, up to `show`, that you have not opened in this Profile. It needs a second OK on the page: **Allow history** names the sites whose history is read (the feed's site; for YouTube, `youtube.com` and `youtu.be`). The history is compared inside the browser, on this computer: the page is given the entries it shows and nothing of your history. **Stop reading history** takes it back. The OK is for this page and exactly those sites, so a page that names other sites asks again. Removing a page from `pages/` forgets its OKs, this one and the one to load. An entry counts as opened when its address was visited: `http` or `https`, with or without `www.`, and for a YouTube video by the video's id. A link that redirects elsewhere, a visit on another device and history you deleted count as not opened. Entries on another site than the feed's are not looked up. Crescent looks at the newest 20,000 addresses of each site in your history. What you opened before those counts as not opened.
* A calendar's `ics` may be a [secret](secrets.md), written `{secret:NAME}` and nothing else. The page asks you to allow that secret, never learns the address, and an error does not say it. `secrets = ["NAME"]` gives secrets to the script of a section. If a name is not set, the section says which.
* A Private or Guest window shows nothing of your pages and fetches nothing for them.
* You can pin a page like any other. Its pin stays on this computer: it is never synced or sent to a phone.
* Pages are not shown on Windows yet.

## What a script prints

One JSON object:

```json page-data
{"v": 1, "layout": "list", "items": [{"title": "Build passed", "subtitle": "main", "url": "https://example.com/1", "badge": "ok", "tone": "accent"}]}
```

`layout` is `list` (`items`), `table` (`columns` and `rows`), `stat` (`stats`, each a `label`, a `value` and a `delta`), `text` (`text`) or `quotes` (`quotes`, each a `symbol`, a `price` and a `change`). Every text is shown as plain text. An item, row or stat that is wrong is left out, and the section says how many. `updated`, a time such as `2026-12-13T08:00:00Z`, is optional.

## What a page loads from the web

A `feed` or `calendar` section loads nothing until you press **Allow** on the page. The page names the sites first. Your answer is kept on this computer only. It is not in the config folder and is never synced, so no file, script or mod can give it. A new site in the page asks again. **Stop loading** takes it back. The answer is for the page's name, and every Profile of this browser shares it.

Once you allow a site:

* A request goes to an `https` address only, with no cookie, sign-in or referrer. The site sees your network address, the name `CrescentPages/1.0` and `Accept-Language: en`, the same for everyone.
* Addresses on this computer or your local network are never loaded, also when a public name points to one. Behind a proxy, the proxy looks up names, so Crescent can only refuse the names and numbers that are local as written.
* Limit: a few special addresses (a translated or multicast one) are only seen to be special after the site answered. The request has been sent by then; the answer is thrown away.
* Closing the page, or **Stop loading** anywhere, stops what is on its way.
* At most 3 redirects, each to `https`. A redirect may lead to another public site. A redirect from a secret address may only go to the very same place: the same `https`, the same full name and the same port. `calendar.example.com` to `www.example.com` is refused.
* At most 2 MiB and 20 seconds. At most four requests at once. One address is loaded at most once a minute.
* A section loads again every `refresh` while its page is open. Nothing loaded is written to disk.
* If a load fails, the section keeps what it last had and says so.

A `feed` may be the address of a web page that names its feed. That feed is loaded only if its site is one you allowed for the page. Otherwise the section names the site, and you put the feed's own address in `page.toml`. Feeds must be UTF-8. RSS 1.0 is not read. A network log that you start yourself (`chrome://net-export`) records these requests like any other.

A calendar shows single events and repeats by day, week, month and year, with `EXDATE` and changed single dates. An event with a rule Crescent cannot follow is not shown, and the section says how many. A time with no zone is in your computer's zone.

## The start page

A new tab shows Crescent's own start page unless `pages.toml` names another: a page of yours, or the start page of a [mod](mods.md) that is on.

## When pages open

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
* At most 64 entries are used, and the file is at most 64 KiB. The entries after those 64 are left out, and `config check` says so.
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
