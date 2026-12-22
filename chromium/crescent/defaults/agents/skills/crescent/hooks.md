<!-- Copyright 2026 Crescent Authors. MIT License. -->
# hooks/

A hook is a program of the person's own in the `hooks/` folder, which Crescent runs when something happens. Crescent ships none and never copies, changes or resets them. **A hook is code that runs later, on its own: show the person the whole script, and say when it runs, before you write it.**

```
hooks/<event>      one executable file
hooks/<event>.d/*  every executable file in the folder, in the order of their names
```

| Event | The program gets |
| --- | --- |
| `space-switched` | the Space's name and id |
| `theme-changed` | the theme (its id, such as `afterglow`, or the name of your theme's folder) and the colour mode |
| `download-finished` | the full path of the file |
| `profile-switched` | the Profile's name |
| `post-update` | the old version and the new one |
| `themed-written` | the full path of each file the theme templates wrote (at most 128): `themed/out/` first, then the targets of `local/themed.toml` |

The events `space-switched`, `theme-changed` and `profile-switched` describe the front normal window; if one happens again within half a second, only the last one runs. Private and guest windows never run a hook. Nothing runs for what a start does by itself. A `themed-written` hook that edits a template or `local/themed.toml` starts another run (one seen while the hook runs, or within ten seconds after it ended); after three such runs in a row it is paused until a change that did not come from it.

## Writing one

```sh
#!/bin/sh
# hooks/download-finished: remember every download
echo "$(date) $1" >> "$HOME/downloads.log"
```

Then `chmod +x hooks/download-finished`.

* A hook is run directly, with no shell: start a script with `#!`.
* It must belong to the person, be executable, and be writable by nobody else, and so must every folder above it. Otherwise Crescent skips it and says why in `config-status.json`.
* **The arguments are text a website can choose** (a download's name). Always quote `"$1"`. Never `eval` it, and never paste it into `sh -c` or `osascript -e`.
* A name that starts with a dot, or ends in `~`, `.bak`, `.swp` or `.disabled`, is skipped. Only the END of the name counts: `log.bak.1734` is not skipped and runs. Back a hook up as `log.1734.bak`, or put the copy outside the `<event>.d` folder, and never leave a copy of a hook program in one under another name (a copy keeps its executable bit).
* A hook is stopped after 30 seconds, and runs in the config folder with only a small environment (HOME, PATH, LANG and a few more, `CRESCENT_CONFIG_DIR` and `CRESCENT_EVENT`). Use full paths.
* On macOS a hook has none of Crescent's permissions: reading or moving a file in Downloads, Documents or Desktop makes macOS ask about the script's program.
* Hooks run on macOS and Linux for now.

To see what Crescent made of a hook and how it last ended, read `config-status.json`: the `hooks` section lists each event's files, why one is skipped, and the last run. `crescent config check` does not look at hooks.

The full manual page is `docs/manual/config-folder.md` in Crescent's source, and the note Crescent ships is `defaults/hooks/README` in the app.
