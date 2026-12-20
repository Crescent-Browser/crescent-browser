<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Download rules

A download rule says where a file goes, what it is called, what opens it and when it is cleaned up. You write rules in `downloads.toml` in [your config folder](config-folder.md). With no rule, downloads work as they always have.

**The browser does not act on download rules yet.** `crescent config check` reads and checks the file. This page says what the rules do when the browser applies them, which comes in a later release.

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
open_with = "default"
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
| `open_with` | Opens the file when the download completes: `"default"` for the system's app, or `{path:name}` for an app or a program in `local/paths.toml`. See [Opening a file](#opening-a-file). |
| `clean_after_days` | 1 to 365. Moves the file to the Trash this many days after the download. See [Cleaning up](#cleaning-up). |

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

Crescent looks at the folder again when the download completes. If it is not the folder that was checked, the file stays where it landed, it is not opened or cleaned up, and Crescent says why.

A missing folder is made when a download needs it. A rule never replaces a file that is there: a second `invoice.pdf` becomes `invoice (1).pdf`, as always.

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

A rule changes where a file goes and what it is called. It never changes a warning. Crescent's checks and Safe Browsing look at the download as they always do, and the row of the download offers the same choices. A rule's folder and name are chosen before those checks. A rule opens a file only after the download is complete and the verdict about it is final.

## Opening a file

`open_with` opens a file once, when its download completes. What it opens depends on who does the opening, and is judged by the last extension of the finished file's name:

| `open_with` | It opens |
| --- | --- |
| `"default"`, the system's app | Images (png, jpg, jpeg, gif, webp, heic, heif, bmp, tif, tiff, avif) and plain text (txt, log). |
| `{path:name}`, an app you chose | The same, and pdf, mp3, m4a, wav, flac, mp4, m4v, webm, ogg. |

A PDF can carry actions, such as scripts and links that open, so it needs a viewer you chose. So do audio and video.

Every other type is left alone, whichever you write, and so is a type Crescent does not know. That includes archives (macOS unpacks a zip as it opens it), disk images, installers, programs, scripts, shortcut and link files, `html`, `svg`, `epub`, Office and OpenDocument files, RTF and CSV. So `report.pdf.exe` is not opened.

It also never opens:

* a file Crescent warned about, even if you chose to keep it, or a file that has not been checked;
* a file whose addresses Safe Browsing did not check, for example with Safe Browsing off;
* a file that came over an insecure connection, even for one step of a redirect;
* a file that is marked as able to run, or one of a type Crescent would not open by itself;
* a file that is not the one it downloaded, such as another file it finds at the same name when it looks, just before opening it;
* on macOS and Linux, a file whose name ends in a dot or a space;
* on Windows, a file whose path has a stream or a device name in it;
* anything from a private or guest window.

A `{path:name}` app or program also needs **Settings > Advanced > Programs > Run my programs**, and does not run on Windows.

## Cleaning up

A file that a rule with `clean_after_days` placed is moved to the **Trash**, never deleted, once that many days have passed by your computer's clock. Crescent looks from time to time while it runs. A look moves nothing if it is the first, if the clock went back, or if the one before it was more than two days ago, so a file can go a little later than its day. It can also go early. If Crescent has looked at a file and your clock then jumps forward by more than two days, the look that meets the jump moves nothing, but the next one can move the file to the Trash before its time. With `clean_after_days` of 1 or 2, a smaller jump can do the same at the next look. It is moved only while it is provably the same file: the same file on disk (not another one with its name), in the same folder, with the same size, time of writing and time of change. A file you renamed, moved, replaced or edited is never touched. Other things that change what the system keeps about a file, such as a tag, keep it too. If Crescent cannot tell, it leaves the file. Changing or removing the rule changes what happens to the files it placed. If the move to the Trash fails, Crescent tries again a day later, and gives up after three tries. It remembers at most 5,000 files and forgets the oldest first; a forgotten file is never moved. On Linux and Windows nothing is removed yet.

## Private and guest windows

Download rules do not apply there.

## Ask where to save each file

With this setting on, the rule's folder and name are what the Save panel starts with. Your answer wins.
