<!-- Copyright 2026 Crescent Authors. MIT License. -->
# rules.toml

`rules.toml` holds rules about pages. **This version of Crescent reads and checks the file, and the browser does not act on a rule yet.** Say so before you write one: nothing the person can see will change. For a link from another app that should open in a Space, use [`links.toml`](links.md), which works today.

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
| `contains` | Text in the address's site, path or query. Capitals do not matter; accents do. At most 200 bytes. |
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

Rules are read by `order` (a whole number, default 0, lower first), then by place in the file. A rule that matches adds its tags at once. For every other action the first matching rule that sets it wins, so write the more specific rule first. A `space` the Profile does not have is passed over.

`local/rules.toml` holds rules for this computer only: a rule there replaces the shared rule with the same id, and its rules come after.

A rule that is wrong is ignored on its own, and `crescent config check` says why ("rule figma: ..."). It cannot know the Profiles', Spaces' or folders' names. At most 200 rules are used. Settings never writes this file.

The full manual page is `docs/manual/rules.md` in Crescent's source.
