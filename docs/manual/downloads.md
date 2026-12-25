<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Download rules

A download rule says where a file goes, what it is called and when it is cleaned up. On macOS it can also open the file for you. You write rules in `downloads.toml` in [your config folder](config-folder.md). With no rule, downloads work as they always have.

The browser reads `downloads.toml` again when you save it. A change counts for the downloads that start after it. `local/downloads.toml` is another file of the same shape, for this computer only. A rule there replaces the shared rule with the same id as a whole. If only a folder differs between your computers, name it in [`local/paths.toml`](config-folder.md#localpathstoml) instead.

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
| `open_with` | Opens the file once, when the download completes: `"default"`, or `"{path:name}"` for an app you named in `local/paths.toml`. macOS only. See [Opening a file](#opening-a-file). |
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

A rule changes where a file goes and what it is called. It never changes a warning. Crescent's own warnings and Safe Browsing's lookup of the addresses are as they always are, and the row of the download offers the same choices. A rule's folder and name are chosen before those.

## Opening a file

```toml
[download.notes]
site = "example.com"
type = "txt"
open_with = "default"            # the app macOS uses for this type

[download.papers]
type = "pdf"
folder = "{downloads}/Papers"
open_with = "{path:preview}"     # preview = "/System/Applications/Preview.app" in local/paths.toml
```

Crescent opens the file one time, when the download completes. It does not open it later: not after a restart, and not for a download that was resumed after one.

**Which types.** Nothing else is ever opened: no archives, disk images, installers, programs, web pages or Office files.

| `open_with` | Types |
| --- | --- |
| `"default"` | png, jpg, jpeg, gif, webp, heic, heif, bmp, tif, tiff, avif, txt, log |
| `"{path:name}"` | these, and pdf, mp3, m4a, wav, flac, mp4, m4v, webm, ogg |

What is in the file has to fit its name. A web page called `notes.txt` is not opened. A `txt` or `log` file has to be plain text in UTF-8 from the first byte to the last. For the other types Crescent looks only at how the file starts; the rest is up to the app that shows it.

**Which app.** `{path:name}` has to be an app (`.app`) that is on this computer, and that only you or the system can change, the program inside it and its `Info.plist` too. An app that reaches either of them through a link is not used. If you change the app's place in `paths.toml` during a download, that download still uses the old one. It needs **Run my programs** in Settings > Advanced. To run a program or a script on a finished download, use a `download-finished` hook.

**When it is not opened.** Crescent opens a file only when it knows all of this. If one is missing, the file stays where it is, a notice says why, and Settings > Advanced shows the last reason.

* You clicked a link or a button in a page, and the download started right after. A page that starts a download by itself opens nothing. Neither does an address you typed, **Save Link As**, or a download you started again.
* No extension or script started it, and no script, developer tools or other debugger was on a page of a normal window in the five minutes before it started. For the five minutes after you write the first rule with `open_with`, that is not known, so nothing is opened. Taking a snapshot or a full-page capture counts too.
* It was not interrupted on the way. A download that went on later, by itself or because you resumed it, is not opened.
* Every address on the way was `https`, and the site's service worker did not answer for the server. A service worker can take the file from anywhere, so this holds even if it only passed the file on.
* Safe Browsing is on, the malware list it keeps on this computer is up to date, and none of the download's addresses is on it. This is about the addresses only. The list Crescent has today is a general malware list, not one made for downloads, and nobody looked for malware in the file itself. In the first minutes after a start the list may not be up to date yet. In rare cases an address looks like one on the list and is not; the file is then not opened either.
* Crescent has no warning for the file, and you did not have to keep it despite one.
* You have not opened, moved or removed it in Downloads meanwhile, and the window's Profile is still open.
* The file on disk is, byte for byte, the one that was downloaded. It is at most 2 GiB, has macOS's quarantine mark, and is in the folder it was to go to.
* The file is on a disk of this computer, or one plugged into it, not on a network volume.
* There is room for it: Crescent asks for at most three openings a minute, for all rules together. A file over that is left alone, not opened later.

The file keeps its quarantine mark. If another file takes its name while it is being opened, macOS is still given the file that was downloaded.

**What Crescent cannot tell.**

* Whether the file is harmless. An app that shows it has to withstand a broken or hostile file.
* A debugger or a script that clicked, and let go more than five minutes before the site answered.
* Which download your click was for. A page or an extension can use your click to start another download. That is why a rule opens only types that an app shows and does not run, and only for the sites and types you wrote down.
* That another program of yours edits the file in the moment between Crescent's last look and the app's reading. Crescent makes no copy, because you would then edit the copy.
* That another program of yours replaces the app in the moment after it was checked.

On Linux and Windows nothing is opened yet. Settings says so.

## Cleaning up

A file that a rule with `clean_after_days` placed is moved to the **Trash**, never deleted. You can put it back from the Trash. Crescent says which files it moved, and the Library marks each one **Moved to the Trash by rule** and the rule's id.

**Which files.** Only a file whose folder or name a rule gave and that stayed there. A file is left out if you chose its place in the Save panel, if an extension named it, if it is larger than 2 GiB, or if Crescent cannot show that the file on disk is, byte for byte, the one it downloaded. To show that, Crescent reads the file once when the download completes. A rule with only `clean_after_days` cleans up nothing. A file that you or a rule opened usually stays, because macOS notes on the file when it was last opened.

**When.** Crescent looks a minute after it starts and every six hours, at the files of the Profiles that are open. The days are counted from the first look that saw the file. A look moves nothing if it is the first, if the clock went back, or if the one before it was more than two days ago, for instance because the computer was off; the next look goes on as before. A clock that went back starts the count of days again. A clock that is wrong forwards by hours can make a file go early; you can put it back from the Trash.

**Only the same file.** It is moved only while it is the same file on disk (not another one with its name), in the same folder, with the same size, time of writing and time of change. A file you renamed, moved, replaced or edited is never touched. Other things that change what the system keeps about a file, such as a tag, keep it too. If Crescent cannot tell, it leaves the file.

Changing or removing the rule changes what happens to the files it placed. If the move to the Trash fails, Crescent tries again a day later, and gives up after three tries. If the browser stops in the middle of a move, that file is not tried again. It remembers at most 5,000 files and forgets the oldest first; a forgotten file is never moved. If the file that keeps this list is damaged, Crescent sets it aside, next to it with `damaged` in its name, and starts a new one: the files listed there stay where they are.

On Linux and Windows nothing is removed yet.

## Private and guest windows

Download rules do not apply there.

## Ask where to save each file

With this setting on, the rule's folder and name are what the Save panel starts with. Your answer wins.
