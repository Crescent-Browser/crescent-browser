<!-- Copyright 2026 Crescent Authors. MIT License. -->
# settings.toml

`settings.toml` holds the settings that Settings also has. It is TOML. A key you write here applies to **every Profile** and wins over what each Profile chose; take the line out and each Profile goes back to its own choice. A key you do not write is left to each Profile, as before. A key that does not exist, or a value that is not allowed, is ignored on its own (the other keys still apply) and shows up as a warning in `crescent config check`.

Values are words in quotes, `true` or `false`, or a small whole number, never a number Crescent stores inside. The sections are `[appearance]`, `[sidebar]`, `[peek]`, `[little_crescent]`, `[search]`, `[content_blocking]`, `[scripts]` and `[sync]`.

```toml
# settings.toml
[appearance]
tab_size = "compact"

[sidebar]
side = "right"
```

## Every setting

| Key | Allowed values | What it does |
| --- | --- | --- |
| `appearance.mode` | `"spectrum"`, `"mono"` | The colour mode of the Prism theme: prismatic, or graphite with no hue. |
| `appearance.page_frame` | `"rounded"`, `"square"`, `"edge"` | How the page sits in the window: a rounded card, a square card, or edge to edge. |
| `appearance.favorite_columns` | 3, 4 (5 and 6 still read, as 4) | How many Favorites sit in a row of the sidebar. |
| `appearance.dim_unloaded` | `true`, `false` | Draw tabs that are not loaded dimmer. |
| `appearance.tab_size` | `"compact"`, `"default"`, `"large"` | How tall the sidebar's rows are. |
| `appearance.tab_spacing` | `"tight"`, `"default"`, `"roomy"` | The room between the sidebar's rows. |
| `sidebar.side` | `"left"`, `"right"` | Which edge of the window the sidebar is on. |
| `sidebar.edge_reveal` | `true`, `false` | With the sidebar hidden, show it floating when the pointer touches the window's edge. |
| `peek.shift_click` | `true`, `false` | Shift-click a link to open it in Peek. |
| `peek.leaving_pins` | `true`, `false` | Open a link that leaves a pinned tab's site in Peek. |
| `peek.new_tabs` | `true`, `false` | Open a link or button that opens a new tab in Peek. |
| `peek.size` | `"compact"`, `"standard"`, `"large"` | How big the Peek card is. |
| `peek.dim` | `"off"`, `"light"`, `"standard"`, `"strong"` | How much the page behind a Peek card is dimmed. |
| `little_crescent.open_links` | `true`, `false` | Open links from other apps in Little Crescent, a small window, instead of a tab. |
| `little_crescent.idle_minutes` | 0, 10, 60, 720 | Close Little Crescent after this many idle minutes; 0 means never. |
| `little_crescent.hotkey` | `"off"`, `"control_option_space"`, `"control_option_command_space"` | A key combination that opens Little Crescent from any app (macOS only). |
| `little_crescent.remember_site_space` | `true`, `false` | Remember the last Space picked for each site. |
| `search.suggestions` | `true`, `false` | Include search engine suggestions. |
| `search.hide_ai_overviews` | `true`, `false` | Google searches from the command bar show Web results, without AI Overviews. |
| `search.hide_ai_other_engines` | `true`, `false` | The same for DuckDuckGo and Brave Search. |
| `search.safe_search` | `true`, `false` | Ask search engines to filter explicit results for searches from the command bar. |
| `search.private_engine` | a short word in quotes | The keyword of the search engine that private windows search with, such as `"duckduckgo.com"`; `""` means the default engine. Up to 64 bytes, no spaces. |
| `content_blocking.ads_and_trackers` | `true`, `false` | Block ads and trackers. One setting for the whole browser. |
| `content_blocking.cookie_banners` | `true`, `false` | Block cookie banners. One setting for the whole browser. |
| `sync.themes` | `true`, `false` | Keep the themes folder the same on the person's computers through their Hub. Turning it on is the person's choice: ask first. |
| `scripts.control` | `true`, `false` | Let programs on this computer talk to the running browser, such as `crescent status`, `crescent commands run`, `crescent tabs list|open|close|archive|mute|move`, `crescent spaces list|new|switch`, `crescent pins list|add|move`, `crescent pin`, `crescent folders list|new|move`, and the page sessions: `crescent open|back|forward|reload|close` and `crescent tab`, with which a script also reads a page: `crescent snapshot`, `get`, `is`, `wait` and `screenshot`. On a site the person allowed it also acts: `click`, `dblclick`, `fill`, `type`, `press`, `hover`, `focus`, `select`, `check`, `uncheck`, `scroll`, `scrollintoview` and `find`. `crescent open --isolated <url>` starts a throwaway session in a window of its own, with nothing of the person's, where no site is asked about and `crescent eval` runs. Also in Settings › Advanced › Scripts. Off by default while it is being tested. Turning it on is the person's choice: ask them to do it. How to use it: [cli.md](cli.md). |

`content_blocking`, `sync` and `scripts` belong to the whole browser, not to a Profile, so without a line the default applies. The shipped example, `settings.toml` in `Contents/Resources/defaults/` inside the app, lists every setting with its default as a comment. You may read it. Never edit it.

The person can keep nine of these the same on their computers with **Sync my customizations** (Settings > Account): `appearance.page_frame`, `favorite_columns`, `dim_unloaded`, `tab_size` and `tab_spacing`, `sidebar.side` and `edge_reveal`, `peek.size` and `peek.dim`. While it is on, a line you change or take out of the file changes on their other computers too, or Crescent asks them. The same switch does this for [`rules.toml`](rules.md), [`commands.jsonc`](commands.md) (each command waits there until the person adds it), [`menus.toml`](menus.md), the panels and mod widgets of `layout.toml` and the [modes](modes.md). `config-status.json` says so under `entrySync`. Only the person can turn it on or off, in Crescent's own window.

If the file is a link, is read-only, or has a mistake in it, Settings cannot write it; and when Settings changes a setting that is in the file it rewrites that one line and keeps a copy as `settings.toml.bak`. Do not rely on that copy: make your own backup first.

The full manual page is `docs/manual/config-folder.md` in Crescent's source.
