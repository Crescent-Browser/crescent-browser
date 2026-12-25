<!-- Copyright 2026 Crescent Authors. MIT License. -->
# rules.toml

`rules.toml` holds rules about pages. A change applies to the next link, Cmd+D, click or archive pass; nothing already open is moved or archived when you save. A `space` rule comes before [`links.toml`](links.md). Private windows have no rules. `peek` is matched against the page the link is on. `archive_after` applies even when the Profile's own choice is Never, so say what a short time will close before you write one. At most 25 tabs of a window are kept loaded by rules. Tags only feed `tagged`: nothing shows them.

```toml
# rules.toml
[rule.gh-prs]
site = "github.com"
contains = "/pull/"
pin_to = "Work/Reviews"
tag = ["+work"]

[rule.figma]
site = ["figma.com", "figjam.com"]
archive_after = "never"
keep_loaded = true
```

Each rule is one `[rule.<id>]` table. The id is lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 48 bytes.

## Conditions

A rule matches when every condition it writes holds. It needs at least one.

| Key | Matches |
| --- | --- |
| `site` | A website, or a list of up to 10. The site and its subdomains. |
| `contains` | Text in the address's site, path or query. The ASCII capitals do not matter. At most 200 bytes. |
| `title` | Text in the tab's title. Capitals do not matter; accents do. At most 200 bytes. |
| `tagged` | A tag that an earlier rule added. |
| `profile` | Only this Profile, by name. |

## Actions

A rule needs at least one.

| Key | Value |
| --- | --- |
| `space` | A Space's name: a link from another app opens there. |
| `pin_to` | Where Cmd+D pins the page: `"Work/Reviews"`, `"Work"`, `"./Reading"` (the tab's own Space), or `{ space = "Work", folder = ["Reviews"] }`. A `/` inside a name is `\/`, in single quotes: `'Work/Input\/Output'`. |
| `peek` | `true` or `false`. |
| `archive_after` | `"never"`, `"12h"`, `"24h"`, `"7d"` or `"30d"`. |
| `keep_loaded` | `true` or `false`. |
| `tag` | A list such as `["+work", "-later"]`. |

## Order

Rules are read by `order` (a whole number, default 0, lower first), then by place in the file. A rule that matches adds its tags at once. For every other action the first matching rule that sets it wins, so write the more specific rule first. A `space` the Profile does not have, or a name two Spaces share, is passed over.

While the person has **Sync my customizations** on (Settings > Account), a rule you change here changes on their other computers too, and one you take out is asked about first. The place in the file does not sync, so write `order` where it matters.

`local/rules.toml` holds rules for this computer only and never syncs: a rule there replaces the shared rule with the same id, and its rules come after.

A rule that is wrong is ignored on its own, and `crescent config check` says why ("rule figma: ..."). It cannot know the Profiles', Spaces' or folders' names. At most 200 rules are used. Settings > Links > Copy as Rules gives the routes of `links.toml` as text for this file; do not move them unless the person asks.

The full manual page is `docs/manual/rules.md` in Crescent's source.
