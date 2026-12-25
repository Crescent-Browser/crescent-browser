<!-- Copyright 2026 Crescent Authors. MIT License. -->
# downloads.toml

Rules for downloads: where a file goes, what it is called, when it is moved to the Trash, and on macOS whether it is opened.

The browser applies a change to the downloads that start after you save. `local/downloads.toml` is laid over this file by id, for this computer only: a rule there replaces the shared one with the same id as a whole. On Windows only `name` works. `clean_after_days` needs `folder` or `name` in the same rule.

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

`open_with` opens the finished file once, on macOS only. A rule cannot turn a warning off; do not suggest that it can.

- `"default"` is the system's app, and opens only png, jpg, jpeg, gif, webp, heic, heif, bmp, tif, tiff, avif, txt and log.
- `"{path:name}"` is an app (`.app`) named in `local/paths.toml`. It also opens pdf, mp3, m4a, wav, flac, mp4, m4v, webm and ogg. It needs **Run my programs** in Settings > Advanced, which only the person can turn on. It is never a program or a script: for those use a `download-finished` hook.
- Nothing else is opened, whatever the rule says: no archives, installers, web pages or Office files.
- The file is opened only after the person's own click in a page, over https on every step, with Safe Browsing on, its malware list up to date and no address of the download on it, and at most three files in a minute. The list may be a general one, and only addresses are looked up in it: never say that the file was checked or is safe. A download that a script, an extension or `crescent` starts is not opened, nor any that starts within five minutes of a debugger, DevTools or a script session on a page, nor one that was interrupted, nor a file on a network volume. When a file was not opened, a notice and Settings > Advanced say why.

## Clean-after

`clean_after_days` moves the file to the Trash (never deletes it), on macOS, only while it is the same untouched file a rule placed. A file the person renamed, moved or edited stays, and so does one chosen in the Save panel, named by an extension or larger than 2 GiB. After the computer was off for more than two days, the first look moves nothing.

## Check

Run `crescent config check`. A wrong table is a warning and is ignored on its own. An unknown `{path:name}` or a refused folder is a warning too.
