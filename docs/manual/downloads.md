<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Download rules

A download rule says where a file goes, what it is called and when it is cleaned up. Opening the file for you (`open_with`) is not built yet. You write rules in `downloads.toml` in [your config folder](config-folder.md). With no rule, downloads work as they always have.

The browser reads `downloads.toml` again when you save it. A change counts for the downloads that start after it. `local/downloads.toml` is checked by `crescent config check`, but the browser does not read it yet: keep what differs between computers in [`local/paths.toml`](config-folder.md#localpathstoml).

Rules apply to downloads that start in a window. A download an extension starts, an extension being installed, and a file saved with Save Page As are left as they are.

## Write one

Each rule is a table called `download.<id>`. The id is the table's name: lowercase letters, digits, `_` and `-`, starting with a letter or digit, at most 48 bytes.

```toml
# downloads.toml
[download.bank]
site = "mybank.com"
type = "pdf"
folder = "{path:finance}"        # a folder you named in local/paths.toml
name = "{date}-{name}"

[download.installers]
type = "installer"
folder = "{downloads}/Installers"
clean_after_days = 7

[download.figures]
type = "image"
site = "figma.com"
folder = "~/Pictures/Figma"
```

A rule needs `site` or `type`, or both.

| Key | What it matches |
| --- | --- |
| `site` | A site, or a list of up to 10: a domain such as `github.com`, or an IP address written in full (`192.0.2.8`, not `192.0.2.010` or `0x7f.1`). It matches the site of the page the download started on, or the site the file came from. A site also covers its subdomains. |
| `type` | A file extension without the dot (`pdf`, `tar.gz`), a kind, or a list of up to 20. Capital letters do not matter. |

The kinds are:

| Kind | Extensions |
| --- | --- |
| `image` | jpg, jpeg, jpe, png, gif, webp, avif, heic, heif, bmp, tif, tiff, svg, ico, jxl |
| `video` | mp4, m4v, mov, mkv, webm, avi, wmv, flv, mpg, mpeg, 3gp, ogv |
| `audio` | mp3, m4a, aac, flac, wav, ogg, oga, opus, aif, aiff, wma |
| `archive` | zip, rar, 7z, tar, gz, tgz, bz2, tbz, tbz2, xz, txz, zst, tzst |
| `document` | pdf, doc, docx, xls, xlsx, ppt, pptx, odt, ods, odp, rtf, txt, md, csv, tsv, pages, numbers, key, epub |
| `installer` | dmg, pkg, mpkg, exe, msi, msix, msixbundle, appx, appxbundle, deb, rpm, appimage, flatpak, flatpakref, snap, apk, iso |

A rule needs at least one action.

| Key | What it does |
| --- | --- |
| `folder` | Where the file goes. See [Folders](#folders). |
| `name` | The new name, without its extension. See [Names](#names). |
| `open_with` | Not built yet: the key is read and checked, and nothing is opened. See [Opening a file](#opening-a-file). |
| `clean_after_days` | 1 to 365. Moves the file to the Trash after this many days. It needs `folder` or `name` in the same rule. See [Cleaning up](#cleaning-up). |

A rule may also have `order` (a whole number, default 0, lower is looked at first) and `profile` (the name of one Profile).

## Which rule wins

The first rule that matches wins, as a whole. Rules do not add up: the folder of one rule is never mixed with the name of another. Rules are looked at by `order`, then by their place in the file.

If the rule that wins cannot be used, because its folder is refused or unknown, it does nothing. No later rule takes its place. The download goes where it would with no rules, and Crescent says why.

At most 100 rules are used. A table that is wrong in any way is ignored on its own, with one warning, and every other table still applies.

## Folders

`folder` is written as `~/…`, `{home}`, `{downloads}`, `{documents}`, `{desktop}`, `{path:name}`, or a full path. All but a full path may be followed by `/sub/folders`. `..` is not allowed.

A folder written in `downloads.toml` must be inside your home folder, with the capital letters your home folder has. This is true for `{downloads}` too: if your Downloads folder is on another disk, name it in [`local/paths.toml`](config-folder.md#localpathstoml) and use `{path:name}`. A folder outside your home folder is possible only that way. The names in that file are written on this computer and are never synced.

Some folders are always refused, after links are followed:

* your home folder itself;
* any path with a name that starts with a dot;
* `~/Library` on macOS, and `AppData` on Windows;
* on Windows, a path with a device name such as `NUL` or `COM1` in it (with any extension), a stream (a `:` after the drive), a `\\?\` or `\\.\` prefix, or a network path without both a server and a share;
* Crescent's config folder and the browser's data folder;
* anything inside an app bundle;
* `/`, `/System`, `/Library`, `/usr`, `/bin`, `/sbin`, `/etc`, `/private/etc`, and the Windows system folders.

Crescent looks at the folder again right before it takes a name in it. For a rule that cleans up, it looks once more when the download completes. If it is not the folder that was checked, the file is not cleaned up, and Crescent says why. These looks do not cover a folder swapped at the very moment the browser gives the file its name, or a program of yours that changes folders on purpose to get between them.

If a policy sets your download folder, a rule does not move the file. Its `name` still applies, and so does `clean_after_days` when the rule gives a name. On Windows a rule's folder and `clean_after_days` do nothing yet; `name` works.

A missing folder is made when a download needs it. Where a rule gave the folder or the name, a file that is there is not replaced, even if an extension asks for that: a second `invoice.pdf` becomes `invoice (1).pdf`. A place you choose yourself in the Save panel is yours, with what the panel asks you.

## Names

`name` is a template for the file name without its extension. The extension is always the one the download already had, the whole of a double one such as `.tar.gz`.

| Placeholder | Value |
| --- | --- |
| `{name}` | the original name, without the extension |
| `{date}` | the date, `2026-12-13` |
| `{time}` | the time, `141502` |
| `{site}` | the site of the page the download started on |
| `{host}` | the host the file came from |

The name is made safe after it is filled. `/`, `\`, control characters and characters that reorder text are taken out. `< > : " | ? *` become `_`. A name that starts with a dot starts with `_` instead. A name Windows reserves, such as `CON` or `COM1`, gets `_` in front. A name is at most 200 bytes with its extension. If nothing is left, the original name is kept. A download with no extension gets none: dots in its new name become `_`.

## Warnings stay

A rule changes where a file goes and what it is called. It never changes a warning. Crescent's checks and Safe Browsing look at the download as they always do, and the row of the download offers the same choices. A rule's folder and name are chosen before those checks.

## Opening a file

`open_with` is not built yet. A rule that has it gives its folder and name, and opens nothing. Settings says so for each such rule.

## Cleaning up

A file that a rule with `clean_after_days` placed is moved to the **Trash**, never deleted. You can put it back from the Trash. Crescent says which files it moved, and the Library marks each one **Moved to the Trash by rule** and the rule's id.

**Which files.** Only a file whose folder or name a rule gave and that stayed there. A file is left out if you chose its place in the Save panel, if an extension named it, if it is larger than 2 GiB, or if Crescent cannot show that the file on disk is, byte for byte, the one it downloaded. To show that, Crescent reads the file once when the download completes. A rule with only `clean_after_days` cleans up nothing.

**When.** Crescent looks a minute after it starts and every six hours, at the files of the Profiles that are open. The days are counted from the first look that saw the file. A look moves nothing if it is the first, if the clock went back, or if the one before it was more than two days ago, for instance because the computer was off; the next look goes on as before. A clock that went back starts the count of days again. A clock that is wrong forwards by hours can make a file go early; you can put it back from the Trash.

**Only the same file.** It is moved only while it is the same file on disk (not another one with its name), in the same folder, with the same size, time of writing and time of change. A file you renamed, moved, replaced or edited is never touched. Other things that change what the system keeps about a file, such as a tag, keep it too. If Crescent cannot tell, it leaves the file.

Changing or removing the rule changes what happens to the files it placed. If the move to the Trash fails, Crescent tries again a day later, and gives up after three tries. If the browser stops in the middle of a move, that file is not tried again. It remembers at most 5,000 files and forgets the oldest first; a forgotten file is never moved. If the file that keeps this list is damaged, Crescent sets it aside, next to it with `damaged` in its name, and starts a new one: the files listed there stay where they are.

On Linux and Windows nothing is removed yet.

## Private and guest windows

Download rules do not apply there.

## Ask where to save each file

With this setting on, the rule's folder and name are what the Save panel starts with. Your answer wins.
