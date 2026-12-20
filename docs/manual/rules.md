<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Rules

`rules.toml`, in [the config folder](config-folder.md), holds rules about pages: which Space a link opens in, where Cmd+D pins a page, whether Peek is on, when a tab is archived, whether it stays loaded, and tags.

**This version of Crescent reads and checks the file. The browser does not act on a rule yet**; a later version will. Until then, send links from other apps to a Space with [`links.toml`](config-folder.md#linkstoml).

To start from Crescent's commented example, choose **Settings > Advanced > Config folder > Copy example** on the `rules.toml` row. To check what you wrote, run [`crescent config check`](agents.md).

```toml
# rules.toml
[rule.gh-prs]
site = "github.com"
contains = "/pull/"
pin_to = "Work/Reviews"        # where Cmd+D puts it
tag = ["+work"]

[rule.figma]
site = ["figma.com", "figjam.com"]
archive_after = "never"
keep_loaded = true

[rule.docs-peek]
title = "RFC"
tagged = "work"                # set by an earlier rule
peek = false

[rule.jira-links]
contains = "jira"
space = "Work"
profile = "Personal"
order = -10
```

Each rule is one `[rule.<id>]` table. The id is lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 48 bytes.

## Conditions

A rule matches when every condition it writes holds. It needs at least one.

| Key | Matches |
| --- | --- |
| `site` | A website, or a list of up to 10. The page's host is that domain or a subdomain, as in `links.toml`. An IP address matches only itself. |
| `contains` | Text found in the address's host, path or query. Capitals do not matter for the letters `A` to `Z` only: `café` does not match `CAFÉ`. This is how `links.toml` compares it, so a moved route matches the same addresses. At most 200 bytes. |
| `title` | Text found in the tab's title. Capitals do not matter, in any alphabet; accents do. At most 200 bytes. |
| `tagged` | A tag that an earlier rule added. |
| `profile` | Only this Profile, by its name in **Settings > Profiles**. |

`site` and `contains` look at web pages (`http` and `https`) only.

## Actions

A rule needs at least one.

| Key | Value | Decided when |
| --- | --- | --- |
| `space` | A Space's name | A link arrives from another app |
| `pin_to` | `"Space/Folder/Sub"` | Cmd+D pins the tab |
| `peek` | `true`, `false` | A link is clicked on a matching page |
| `archive_after` | `"never"`, `"12h"`, `"24h"`, `"7d"`, `"30d"` | Each auto-archive pass |
| `keep_loaded` | `true`, `false` | The tab's address or title changes, and when the rules are read again |
| `tag` | A list of `"+name"` and `"-name"` | At once, as the rules are read |

A tag's name is lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 32 bytes. A tab holds at most 16 tags; a tag added past that is left out.

`archive_after` offers the five choices Settings has. `peek = false` turns Peek off on matching pages; `peek = true` turns it on there even when Settings has it off.

### pin_to

The first part is a Space's name, or `.` for the Space the tab is in (`"./Reading"`). The rest is a path of folders. `"Work"` alone pins at the top of that Space. The same target can be written as a table:

```toml
# rules.toml
[rule.reviews]
site = "github.com"
pin_to = { space = "Work", folder = ["Reviews", "Mine"] }
```

A `/` inside a name is written `\/`. TOML does not allow that in double quotes, so write the value in single quotes: `pin_to = 'Work/Input\/Output'`. In the table form a `/` is written as it is.

Names are matched as `links.toml` matches a Space's name: capitals of Latin, Greek and Cyrillic letters and spaces at the ends do not matter. When two Spaces or folders have the name, the first one in the sidebar is used. Nothing is ever created: if the Space or a folder on the way is not there, the pin goes where it would without the rule, with a message such as `No Space named Work in this Profile` or `Work has no folder Reviews`. A later rule does not take its place.

## Order

1. Rules are sorted by `order` (a whole number, 0 if you leave it out, lower first). Rules with the same `order` keep their order in the file.
2. They are read once, in that order. A rule that matches adds and removes its tags at once, so a later rule can use `tagged`.
3. For every other action, the first matching rule that sets it wins. A later rule cannot change it. For `space`, a rule that names a Space the Profile does not have is passed over, as in `links.toml`, so a later rule can name another. Its tags and other actions still apply.

For a link from another app the order is: rules that set `space`, then `links.toml`, then the Profile's own rules in Settings. The first match wins.

## Routes moved from links.toml

A later version can move the routes of `links.toml` into `rules.toml`, from **Settings > Links**. This version does not.

* Each route becomes a rule, `link-1`, `link-2` and so on. They are rules like the ones you write.
* They count toward the 200-rule limit. The limit is counted in the order of the file, so in a nearly full file write new rules above them.
* Their `order` is the largest there is, `9223372036854775807`, with a comment that says so. A lower `order` comes first, and rules with the same `order` keep their order in the file. So every rule with a smaller `order` comes before them. A rule with that same `order`, written below them, comes after them.

## This computer only

`local/rules.toml` is laid over `rules.toml`. A rule there replaces the shared rule with the same id as a whole, and the rules of the local file come after the shared ones.

## When something is wrong

A rule with a key that is not listed, a value of the wrong kind, no condition or no action is ignored on its own, and every other rule still applies. `crescent config check` says which and why, for example `rules.toml: rule figma: needs a condition: site, contains, title, tagged or profile`. It lists at most 20 problems for each file and counts the rest. At most 200 rules are used, counted in the order of the file.

Two more messages keep a rule and tell you about it:

* `rule b never sets pin_to: rule a matches the same pages first`. Two rules have the same conditions and set an action differently; the earlier one wins. Nothing is said when a tag added between the two may let the later rule match a page the earlier one did not.
* `rule b sets space only when the Space Work is missing: rule a matches the same pages first`. The same for `space`: the later rule is used only in a Profile that has no Space of the earlier one's name (here `Work`).
* `rule x: the title is not known when a link arrives`. The rule has `title` or `tagged`, and its only action is `space`.

A mistake in the file's writing itself (a bracket or a quote that is not closed) means the file cannot be read; the check names the line.

The check cannot know the names of your Profiles, Spaces or folders. It also reads a `site` more simply than the browser does.
