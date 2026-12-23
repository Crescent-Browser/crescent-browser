<!-- Copyright 2026 Crescent Authors. MIT License. -->
# links.toml

`links.toml` holds link rules: a link that comes from another app (a chat, a mail, a terminal) opens as a tab in the Space you choose, instead of in Little Crescent. It is TOML, and each rule is one `[[route]]` table.

```toml
# links.toml
[[route]]
site = "github.com"
space = "Work"

[[route]]
contains = "jira"
space = "Work"
profile = "Personal"
id = "jira-personal"
```

## The keys of a rule

| Key | What it is |
| --- | --- |
| `site` | A website. It matches that site and its subdomains: `"github.com"` matches `gist.github.com`. A whole address is fine; Crescent keeps the site. |
| `contains` | Some text. It matches a link that has it anywhere in its site, path or query. |
| `space` | The Space's name, as the sidebar shows it. Capitals of Latin, Greek and Cyrillic letters and spaces at the ends do not matter. |
| `profile` | Optional. Only this Profile uses the rule (its name as Settings > Profiles shows it). Without it every Profile does. |
| `id` | Optional. A name for the rule that syncing will use later: lowercase letters, digits, `-` and `_`, starting with a letter or digit, at most 48 bytes (`"github-work"`). A rule without one works the same and is never synced. Never invent or add ids to the person's file unless they ask; a wrong id, or one an earlier rule already has, ignores the rule (`route 4: id "work" is already used by route 2`). |

Write exactly one of `site` and `contains`. A rule with both or neither, an empty or very long value, an unknown key, or a value that is not text in quotes is ignored on its own, and `crescent config check` says which rule ("route 3: ..."). At most 50 rules are used.

## Order

For a link, the rules of [`rules.toml`](rules.md) that set `space` come first. Then the file's rules that apply to the Profile come, in the order written, then the Profile's own rules from Settings > Links. The first rule that matches wins. So write the more specific rule first.

A rule whose Space the Profile does not have is skipped for that Profile, and a rule whose `profile` names no Profile is reported. `crescent config check` cannot know the Profiles' or Spaces' names (only the running browser does): check `config-status.json` after the edit, and ask the person for the exact names if you are not sure. Settings never writes this file.

The full manual page is `docs/manual/config-folder.md` in Crescent's source.
