<!-- Copyright 2026 Crescent Authors. MIT License. -->
# themes/

A theme is a folder in `themes/` in the config folder: `themes/<id>/crescent.toml`, or an Omarchy-style `themes/<id>/colors.toml`, or both. **To make or change one, use the `crescent-make-theme` skill**; this page is the short version.

* The folder's name is the theme's id: up to 32 of `a-z`, `0-9` and `-`, starting with a letter or digit. `prism`, `afterglow`, `lumen`, `eclipse`, `meridian` and `omarchy` are taken. Never write into the shipped themes in the app.
* Crescent watches the folder: a saved file repaints the windows that use the theme within about a second, and a new folder is a new theme.
* A theme with a mistake still loads where it can, and the wrong line is left out with a warning. A theme that does not load keeps its last good version on screen while Crescent runs.
* The person chooses a theme in Settings > Profiles (on the Profile's page, at the top). You may not choose it for them by editing Crescent's preferences; tell them where to click.

```toml
# crescent.toml
name = "Harbor"
base = "afterglow"     # everything Afterglow has, plus what follows

[shades.storm]
name = "Storm"
primary = "#5F7894"
secondary = "#2B3A4C"
accent = "#5B8FD6"
```

The command bar takes its look from the active Space. A theme sets its border and line in `[tokens]`: `bar_outline`, `bar_outline_width`, `bar_line`, `bar_line_colors`, `bar_line_width`, `bar_line_edge`, `bar_radius`, `bar_selection`. All are optional.

Check it with `crescent config check`: each theme is listed with its errors and warnings. Then look at it with `crescent theme look <id>`: the running browser draws it without using it, and the command prints where the pictures are and what each contrast check gave. Exit 1 means that a check failed or that there is no picture, and it says which.

## themed/ and local/themed.toml

A template in `themed/<name>.tpl` is filled with the colours on screen and written to `themed/out/<name>`, again each time the theme changes. Crescent ships `colors.css.tpl` and `colors.json.tpl`; a file of the same name in `themed/` is used instead. Write only `themed/*.tpl` and `local/themed.toml`: never write in `themed/out/`, and never write a file that a target names, because Crescent owns what it wrote there.

```toml
# local/themed.toml (this computer only)
[themed]
follow = "profile"     # or "space"

[target.notes]
template = "colors.css"
path = "~/Notes/.obsidian/snippets/crescent.css"   # full path, ~/, or {path:name}; the folder must exist
```

Targets are written on macOS and Linux only; on Windows each is refused with `NOT_ON_THIS_SYSTEM` and `themed/out/` is still written. A target is never written inside the app, the data folder or the config folder (judged by what a folder is, not by its spelling), and a file that is not what Crescent wrote is left alone and asked about in Settings > Appearance (**Replace** or **Leave**), even when its bytes are what the template gives. No command can replace such a file: tell the person to answer there. Replace keeps the old file itself as `<file>.crescent-bak` and refuses, before writing, if that name is taken. A `local/themed.toml` with a wrong shape (a target with no `template` or `path`, a value of the wrong type) is an error: no target is written until it is mended. A hook that edits its own template is paused after a few runs. `crescent theme render --check` says what would be written and writes nothing; `crescent theme render` asks the running browser to render now. A `themed-written` hook runs after files were written.

The full manual page is `docs/manual/themes.md` in Crescent's source.
