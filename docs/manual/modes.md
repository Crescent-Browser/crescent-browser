<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Modes

A mode is a set of settings, rules and sidebar widgets that you turn on together and off again, such as "Focus" or "Writing". Turning it off gives you back exactly what you had: a mode never writes into your own files or settings.

## A mode's file

Each mode is one file, `modes/<name>.toml` in [your config folder](config-folder.md). The name has `a-z`, `0-9` and `-`, starts with a letter or a digit, is at most 32 bytes and is not `off`. At most 32 modes are read, each at most 64 KiB.

```toml
title = "Focus"                  # optional; the file's name otherwise

[settings.appearance]            # settings of settings.toml (see "Settings a mode cannot set" below)
tab_size = "compact"

[settings.sidebar]
side = "right"

[rule.quiet-x]                   # a rule, written as in rules.toml
site = "x.com"
keep_loaded = false

[rule.gh-prs]                    # the id of a rule of yours: with only this line, the rule is off while the mode is on
disabled = true

[widget.timer]                   # a mod's line in the sidebar
slot = "sidebar.top"
source = "mod:alex.pomodoro/timer"

[widget.prs]                     # hides your widget of this id
hidden = true
```

* **Settings.** A setting the mode writes wins over `settings.toml` and over what each Profile chose. Settings shows "Set by the mode Focus" under it and its control is off. A setting the mode does not write is yours as usual.
* **Rules.** A rule with the id of one of yours takes its place. `disabled = true` switches yours off. The mode's other rules come before all of yours.
* **Widgets.** A widget with the id of one of yours takes its place; a new one is added; `hidden = true` hides one. The limits of `layout.toml` hold, and what is over them is left out of the mode. A mode cannot run a program, so `exec` is refused.
* **Nothing else.** A mode holds no key, command, menu, download rule or panel, and no code. What else is written is ignored and listed as a warning.

## Settings a mode cannot set

A mode only changes what the browser holds in memory, so that off, a crash and a restart give everything back. These settings reach further than that, so write them in `settings.toml`:

| Setting | Why not |
| --- | --- |
| `appearance.mode` | The colour mode is written into themed files, Chromium's preferences and the theme hooks. So a mode cannot change colours at all. |
| `content_blocking.ads_and_trackers`, `content_blocking.cookie_banners` | The content blocker stores them and keeps lasting rules. |
| `little_crescent.hotkey` | It takes a shortcut from the whole computer. |
| `[settings.sync]` | It sends data away. |
| `[settings.scripts]` | It lets other programs drive the browser. |

## Turning a mode on and off

| By | How |
| --- | --- |
| The command bar (Cmd+T) | Each mode is a row "Mode: Focus", marked "On" while it is. Return turns it on, or off when it is on. `@actions` lists them. |
| The commands | **Turn Mode Off** (`mode.off`) and **Show Modes** (`mode.show`, which opens the bar listing them) |
| A key | `"Mod+Alt+F" = "mode:focus"` in [`keybindings.toml`](keybindings.md): on, and off again. A mode that is not there, or does not read, gives a notice that says so. |
| A chain | `{ "mode": "focus" }` or `{ "mode": "off" }` as a step in [`commands.jsonc`](commands.md) |
| [The command line](cli.md) | `crescent mode set focus` and `crescent mode off`. `crescent mode list` lists them, with `--json` for a program. |
| The sidebar | While a mode is on, a pill at the foot of the sidebar names it. A click lists the modes and **Off**. |
| Settings | **Advanced > Mode** |

## While a mode is on

One mode is on at a time, for the whole browser, Private windows included (Private and Guest windows draw no sidebar widgets, with or without a mode). A Guest window cannot switch modes and shows no mode rows or pill.

Which mode is on is kept on this computer only: it is in no file, and is never synced. The modes themselves can be [the same on your computers](sync-customizations.md#modes). It is on again after a restart. The choice is written to disk as you switch; if the browser crashes within that moment, the next start has the choice before it.

Two modes with the same title, or a title that is also a command's name or "Off", are shown with their file name: "Focus (deep.toml)".

You can edit the mode's file while it is on; the change applies when you save. A file with a mistake keeps the last version that read; after a restart, until it reads again, nothing of the mode applies. If you delete the file, the mode turns off and Settings' status line says so. Your own files can be edited as usual, and take effect where the mode does not.

[Safe mode](config-folder.md#safe-mode) has no mode. The next ordinary start has the mode you had.

`crescent config check` reads every mode's file, and `config-status.json` says which mode is on (`mode`).
