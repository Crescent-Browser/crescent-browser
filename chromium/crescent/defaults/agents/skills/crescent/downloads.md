<!-- Copyright 2026 Crescent Authors. MIT License. -->
# downloads.toml

Rules for downloads: where a file goes, what it is called, what opens it, and when it is moved to the Trash.

**The browser does not apply these rules yet.** `crescent config check` reads and checks the file. Tell the person that before you write one, and do not promise that a download will move.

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

`open_with = "default"` or `"{path:preview}"` (a name in `local/paths.toml`, and Run my programs on). `"default"` opens only images and plain text (txt, log). A `{path:name}` app also opens pdf, mp3, m4a, wav, flac, mp4, m4v, webm and ogg, so write one for those. Neither opens archives, programs, scripts, installers, disk images, Office files, unknown types, or files with a warning. A rule cannot turn a warning off; do not suggest that it can.

## Check

Run `crescent config check`. A wrong table is a warning and is ignored on its own. An unknown `{path:name}` or a refused folder is a warning too.
