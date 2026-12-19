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

Check it with `crescent config check`: each theme is listed with its errors and warnings.

The full manual page is `docs/manual/themes.md` in Crescent's source.
