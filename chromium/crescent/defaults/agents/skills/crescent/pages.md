<!-- Copyright 2026 Crescent Authors. MIT License. -->
# pages/ and pages.toml

A page is a folder `pages/<name>/` with a `page.toml` of up to 24 sections (`feed`, `unwatched`, `calendar`, `quotes`, `script`, `html`, `mod`). `pages.toml` says which one a new tab opens. **To make or change one, use the `crescent-make-page` skill**; this page is the short version.

* The person presses **Allow** on a page before it loads anything (**Allow history** too for `unwatched`), and turns on **Run my programs** (Settings > Advanced) before it runs a script. Never do any of it for them.
* Once those are given, a saved page can load and run at once. Draft with `html` only, and add the rest when the person has agreed.
* A private calendar address is `ics = "{secret:NAME}"`: the person adds NAME in **Settings > Advanced > Secrets**. Never ask for the address or write it in a file.
* The first `[[open]]` entry that matches wins; `default` is used when none does.
* `crescent config check` reads `pages.toml` and every page. It shows the pages' folder names and the config folder's path, not titles or addresses.

```toml
# pages/morning/page.toml
title = "Morning"

[[section]]
id = "news"
kind = "feed"
feed = "https://news.example.com/feed.xml"
```

```toml
# pages.toml
[[open]]
page = "morning"
days = "mon-fri"
from = "06:00"
to = "11:00"
```

The full manual page is `docs/manual/pages.md` in Crescent's source.
