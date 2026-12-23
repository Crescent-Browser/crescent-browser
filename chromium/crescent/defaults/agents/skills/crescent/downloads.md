<!-- Copyright 2026 Crescent Authors. MIT License. -->
# downloads.toml

Rules for downloads: where a file goes, what it is called, and when it is moved to the Trash. Opening a file (`open_with`) is not built yet: do not promise it.

The browser applies a change to the downloads that start after you save. It does not read `local/downloads.toml` yet. On Windows only `name` works. `clean_after_days` needs `folder` or `name` in the same rule.

## A rule

```toml
# downloads.toml
[download.installers]
type = "installer"
folder = "{downloads}/Installers"
clean_after_days = 7

[download.bank]
site = "mybank.com"
type = "pdf"
folder = "~/Documents/Bank"
name = "{date}-{name}"
```

- The table's name is the id: lowercase letters, digits, `_` and `-`, at most 48 bytes.
- It needs `site` (one site or a list of up to 10) or `type` (an extension without the dot, a kind, or a list of up to 20). Kinds: `image`, `video`, `audio`, `archive`, `document`, `installer`.
- It needs at least one of `folder`, `name`, `open_with` and `clean_after_days` (1 to 365).
- `order` (default 0, lower first) and `profile` are optional.
- The first matching rule wins as a whole. Put the narrow rule first, or give it a lower `order`.

## Folders

`~/…`, `{home}`, `{downloads}`, `{documents}`, `{desktop}`, `{path:name}` or a full path. A folder written here must be inside the home folder. For a folder outside it, name it in `local/paths.toml` and write `{path:name}`. Never refused folders to get around: the home folder itself, anything with a leading dot, `~/Library`, `AppData`, Crescent's folders, app bundles and system folders.

## Names

`name` is the name without the extension, built from `{name}`, `{date}`, `{time}`, `{site}` and `{host}` and plain text. No `/`.

## Opening

`open_with` is read and checked, and nothing is opened: opening is not built yet. Say so if the person asks for it. A rule cannot turn a warning off; do not suggest that it can.

## Clean-after

`clean_after_days` moves the file to the Trash (never deletes it), on macOS, only while it is the same untouched file a rule placed. A file the person renamed, moved or edited stays, and so does one chosen in the Save panel, named by an extension or larger than 2 GiB. After the computer was off for more than two days, the first look moves nothing.

## Check

Run `crescent config check`. A wrong table is a warning and is ignored on its own. An unknown `{path:name}` or a refused folder is a warning too.
