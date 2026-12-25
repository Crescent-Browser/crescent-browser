<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Rules

`rules.toml`, in [the config folder](config-folder.md), holds rules about pages: which Space a link opens in, where Cmd+D pins a page, whether Peek is on, when a tab is archived, whether it stays loaded, and tags.

Crescent asks the rules when the thing happens, with the address and title the page has then. A change to the file applies to the next link, Cmd+D, click or archive pass: nothing you already have is moved, archived or unloaded when you save it, except that `keep_loaded` is looked at again at once. A Private or Guest window has no rules. Without a `rules.toml` nothing is different.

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

`archive_after` offers the five choices Settings has. It takes the place of the Profile's choice for a matching tab of Today, also when that choice is Never. Pins, split views, groups, the tab in front and pages that are playing or would ask before leaving are never archived, as always. An archived tab is in the Archive like any other. It waits for the same things as the Profile's time ([The Archive](archive.md)), and also while the tab has a Peek open or is kept loaded.

`peek = false` turns Peek off for links on matching pages; `peek = true` turns it on there even when Settings has it off. It is the page the link is on that is matched, not the page it goes to. It covers all three ways a link opens in Peek: Shift-click, a link that leaves a pin's site, and a link that opens a new tab.

`keep_loaded = true` keeps a matching tab loaded while it matches. Its menu says `Keep Loaded (rule <id>)`, checked, and cannot be unchecked there. It is not saved with the tab, so after Crescent restarts a sleeping pin is not loaded until you open it. At most 25 tabs of a window are kept by rules, the first that match (in the sidebar's order when the rules are read), and when one stops matching the next that waited takes its place; `config-status.json` says when there are more.

Tags are only for other rules (`tagged`). They are worked out each time a page is asked about, and nothing shows or stores them.

### pin_to

The first part is a Space's name, or `.` for the Space the tab is in (`"./Reading"`). The rest is a path of folders. `"Work"` alone pins at the top of that Space. The same target can be written as a table:

```toml
# rules.toml
[rule.reviews]
site = "github.com"
pin_to = { space = "Work", folder = ["Reviews", "Mine"] }
```

A `/` inside a name is written `\/`. TOML does not allow that in double quotes, so write the value in single quotes: `pin_to = 'Work/Input\/Output'`. In the table form a `/` is written as it is.

Names are matched as `links.toml` matches a Space's name: capitals of Latin, Greek and Cyrillic letters and spaces at the ends do not matter. A name that two Spaces share is refused, for `space` and for `pin_to`. When two folders in one place have the name, the first one in the sidebar is used. Nothing is ever created: if the Space or a folder on the way is not there, the pin goes where it would without the rule, with a message such as `No Space named Work in this Profile` or `Work has no folder Reviews`. A later rule does not take its place.

A rule's `pin_to` is for a tab that Cmd+D pins. It does nothing to a tab that is pinned already, and nothing when you pin by dragging or from a menu. When the pin goes to another Space, the window stays where it is and says where the pin went. A split pane stays where it is.

## Order

1. Rules are sorted by `order` (a whole number, 0 if you leave it out, lower first). Rules with the same `order` keep their order in the file.
2. They are read once, in that order. A rule that matches adds and removes its tags at once, so a later rule can use `tagged`.
3. For every other action, the first matching rule that sets it wins. A later rule cannot change it. For `space`, a rule that names a Space the Profile does not have, or a name two Spaces share, is passed over, so a later rule can name another. Its tags and other actions still apply.

For a link from another app the order is: rules that set `space`, then `links.toml`, then the Profile's own rules in Settings. The first match wins. With no window open, a rule's `space` still applies: the link opens in that Space of the new window. A route of `links.toml` or Settings does not then.

A link that arrives while Crescent is still starting waits for the rules to be read, for at most a second and a half; then it opens as it would with no rule.

## From links.toml

**Settings > Links > Copy as Rules** puts the routes of `links.toml` on the clipboard as rules, ready to paste at the end of `rules.toml`; afterwards, take the routes out of `links.toml`. It is off, and says why, when a route names a Space name that two Spaces of an open Profile share, or when `links.toml` has a mistake.

## On your other computers

With **Sync my customizations** on, your rules are the same on your computers. See [Sync your customizations](sync-customizations.md#rules-and-menus). The order in the file does not sync, so give rules an `order` where it matters.

## This computer only

`local/rules.toml` is laid over `rules.toml`. A rule there replaces the shared rule with the same id as a whole, and the rules of the local file come after the shared ones.

## When something is wrong

A rule with a key that is not listed, a value of the wrong kind, no condition or no action is ignored on its own, and every other rule still applies. `crescent config check` says which and why, for example `rules.toml: rule figma: needs a condition: site, contains, title, tagged or profile`. It lists at most 20 problems for each file and counts the rest. At most 200 rules are used, counted in the order of the file.

Two more messages keep a rule and tell you about it:

* `rule b never sets pin_to: rule a matches the same pages first`. Two rules have the same conditions and set an action differently; the earlier one wins. Nothing is said when a tag added between the two may let the later rule match a page the earlier one did not.
* `rule b sets space only when the Space Work is missing: rule a matches the same pages first`. The same for `space`: the later rule is used only in a Profile that has no Space of the earlier one's name (here `Work`).
* `rule x: the title is not known when a link arrives`. The rule has `title` or `tagged`, and its only action is `space`.

A mistake in the file's writing itself (a bracket or a quote that is not closed) means the file cannot be read; the check names the line.

A rule that names a Profile, Space or folder that is not there is listed in `config-status.json` and in Settings > Links, and the page behaves as without that rule. The check cannot know the names of your Profiles, Spaces or folders. It also reads a `site` more simply than the browser does.
