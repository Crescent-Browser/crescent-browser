<!-- Copyright 2026 Crescent Authors. MIT License. -->
# The config folder

You can change much of how Crescent Browser behaves by editing plain-text files in one folder. You never have to: Settings works without them, and Crescent makes no file until you change something that lives in one, or ask for an example.

The folder is yours. Updates keep your changes.

## Where it is

| Computer | Folder |
| --- | --- |
| macOS and Linux | `~/.config/crescent/` (or `$XDG_CONFIG_HOME/crescent/` when that is set) |
| Windows | `%APPDATA%\Crescent\config\` |

Crescent runs on macOS today. The Linux and Windows places are where those versions will look.

To open it, choose **Settings > Advanced > Open config folder**.

To use another folder, set the environment variable `CRESCENT_CONFIG_DIR` to a full path before Crescent starts (the command-line switch `--crescent-config-dir=<path>` does the same). It must be an absolute path, and not your whole home folder or the top of the disk; otherwise Crescent uses no folder at all and says why. An app opened from the Dock does not see variables set in a terminal, so this is mostly for running a second copy or testing.

## The files

Each file is optional. A file holds only what you want different; everything else comes from Crescent's own defaults, which are inside the app and are replaced with each update. Do not edit those.

Changes are picked up while Crescent runs, [themes](themes.md#change-a-theme-while-crescent-runs) included. There is no need to restart.

### themes/

Your own themes, one folder each: `themes/<name>/crescent.toml`. See [Themes](themes.md).

### settings.toml

Appearance, the sidebar, Peek, Little Crescent, search options, content blocking and [theme sync](themes.md#sync-your-themes), in [TOML](https://toml.io):

```toml
[appearance]
tab_size = "compact"   # compact, default or large

[sidebar]
side = "right"
```

The example file lists every setting with its allowed values.

### theme-backups/

Made by [theme sync](themes.md#sync-your-themes): what a theme's folder held before sync replaced or removed it, the newest 10 of each theme.

### links.toml

Rules that send a link from another app to a Space you choose. The first rule that matches wins, and these come before the rules you add in **Settings > Links**.

```toml
[[route]]
site = "github.com"    # or: contains = "jira"
space = "Work"         # the Space's name, as the sidebar shows it
```

Add `profile = "Personal"` to use a rule in one Profile only. Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration applies (see [Updates](#updates)).

### commands.jsonc

Your own entries in the command bar, in JSON with comments:

```jsonc
{
  "commands": [
    { "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] },
  ],
}
```

Type `gh crescent` in the command bar and press Return. Your ids start with `user.`. Settings never changes this file. Crescent writes it only for **Copy example** and **Reset…** (when you ask) and when a new version's migration replaces an example you have not changed (see [Updates](#updates)).

### keybindings.toml

Your own keyboard shortcuts, one line for each key:

```toml
[all]
"Mod+Alt+9" = "page.find"   # one more key for Find
"Mod+Shift+J" = ""          # this key does nothing
```

[Keyboard shortcuts](keybindings.md#your-own-file) describes the whole file: sections for each system, the key names, presets, and the keys the system keeps. **Settings > Shortcuts** shows these keys and writes its changes here, into this computer's own section ([how](keybindings.md#the-file-and-settings--shortcuts)).

### hooks/

Your own programs, run when something happens. See [Hooks](#hooks) below.

## Files and Settings

When a file sets a setting, the file is what counts.

* A setting in `settings.toml` applies to **every Profile**, whatever each Profile had chosen. Settings shows "Set in settings.toml for every Profile" under it. Changing it there changes that one line of your file and keeps your comments and layout. Before it does, Crescent saves the file as `settings.toml.bak` (one copy, replaced each time).
* Take the line out, and each Profile goes back to its own choice.
* A setting the file does not mention stays each Profile's own, as before.
* The two content-blocking switches are one setting for the whole browser. They live in `settings.toml`, and turning one in Settings writes it there, creating the file if you have none.
* If the file is a link, read-only or has a mistake in it, Settings does not write it. The control is off, and the line under it says why.

If you had changed a content-blocking switch before `settings.toml` could hold it, Crescent moved it into the file once. A copy of the file from before is kept as `settings.toml.before-upgrade`.

## Examples, reset and backups

**Settings > Advanced > Config folder** has one row each for `settings.toml`, `links.toml` and `commands.jsonc`:

| The row says | You can |
| --- | --- |
| Not created | **Copy example**: puts Crescent's commented example in your folder. It sets nothing, and it never replaces a file that is there. |
| Set in file | **Reset…**: puts the example in the file's place, after you confirm. |
| Linked (managed elsewhere) | Nothing. The file, or its folder, is a link (a dotfile manager's, say), or the file has a second name (a hard link), so Crescent does not change it. |
| Read-only, or Can't be read | Nothing. Change the file yourself first. |

**Reset** keeps your old file in the same folder first, as `<file>.bak.<time>` (for example `settings.toml.bak.1790000000`; a number such as `-1` is added rather than replacing an older backup). It then shows the lines that changed. If your file was already the example, nothing happens and no backup is made.

To get your old file back, rename the backup to the file's name. Crescent never deletes these backups; remove them when you like. A backup holds everything that was written in the file. The new file does not keep extended attributes, access lists or Finder tags you had put on the old one.

## Updates

Updates keep your changes. Installing one replaces the app and its defaults and writes nothing in your folder.

Now and then a new version renames or removes a setting. It may then include a **migration**: a small list of changes, applied once when the new version first starts. A migration can only:

* replace a file that is still exactly an example, as **Copy example** or **Reset…** wrote it, with the current example (`settings.toml`, `links.toml` or `commands.jsonc`); or
* rename a setting, remove one, or rename a value, in `settings.toml` or `links.toml`, keeping your comments, after saving your file as `<file>.bak.<time>`.

It never changes a file that is a link or has a hard link, is in a linked folder or is read-only. It never edits a file with a mistake in it: the migrations of that file wait, and run the next time Crescent starts after you fix it. Where you wrote something in a way a migration does not edit (a table where it expected a single value, or the new name already in use), your lines stay as they are, and `config-status.json` says which. A new installation has nothing to migrate.

If two copies of Crescent use the same folder with different browser data folders, each applies a migration once; the second time changes nothing.

## Hooks

A hook is a program of yours in `hooks/`, run when something happens:

```
hooks/<event>      one executable file
hooks/<event>.d/*  every executable file in the folder, in the order of their names
```

| Event | The program gets |
| --- | --- |
| `space-switched` | the Space's name and id |
| `theme-changed` | the theme's id (`afterglow`, or your theme's folder name) and colour mode. It runs when the front window shows another theme or colour mode, not when you edit a theme's files, or when Omarchy's colours change under Follow Omarchy |
| `download-finished` | the full path of the file |
| `profile-switched` | the Profile's name |
| `post-update` | the old version and the new one |

For example, `hooks/download-finished` (make it executable with `chmod +x`):

```sh
#!/bin/sh
echo "$(date) $1" >> "$HOME/downloads.log"
```

Nothing runs until you put a hook there; Crescent ships none and never copies, changes or resets them. The full rules are in the note that comes with Crescent, [hooks/README](../../chromium/crescent/defaults/hooks/README). In short:

* A hook is run directly, with no shell. It must be yours, executable, and writable by nobody else, and so must the folders above it.
* **The arguments are text you do not control** (a website chooses a download's name). Always quote `"$1"`; never `eval` it or paste it into another command.
* A hook is stopped after 30 seconds. Private and guest windows run none.
* **On macOS a hook has none of Crescent's permissions.** A hook that reads or moves a file in Downloads, Documents or Desktop gets its own permission prompt, for the script's program, and waits for your answer.
* Hooks run on macOS and Linux for now.

## When something is wrong

A mistake never stops the browser. If a file cannot be read, Crescent keeps the values from the last time it could (after a restart, its own defaults) until you fix it. A single wrong entry is ignored and the rest still apply.

**Settings > Advanced > Config folder** shows the first problem, with the line number, and one more line when a hook or a migration was skipped or failed. Warnings about link rules are also in **Settings > Links**.

For the whole picture, open `config-status.json` in Crescent's data folder (on macOS `~/Library/Application Support/Crescent/`). It lists each file with its state, errors and warnings, the hooks with how they last ran, and what migrations did at the last start. It is handy for a script or an assistant that edits your files and wants to check the result.
