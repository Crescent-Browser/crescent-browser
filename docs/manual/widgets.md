<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Widgets

A widget is one small line of text in the sidebar. A [mod](mods.md) fills it, or one of your own programs does: how many pull requests wait for you, how full the disk is, who is on call. You place widgets in `layout.toml` in [your config folder](config-folder.md). This page is about the ones your programs fill.

Programs run only when **Settings > Advanced > Programs > Run my programs** is on, and only for files and programs that meet the rules in [Programs Crescent runs](programs.md).

## Make one

```toml
# layout.toml
[widget.prs]
slot = "sidebar.top"                      # or "sidebar.bottom"
title = "Pull requests"                   # optional
exec = ["scripts/open-prs"]               # the program and its arguments
interval = "5m"                           # optional: 30s to 24h, default 5m
on_click = "https://github.com/pulls"     # optional
order = 10                                # optional, lower first
```

`scripts/open-prs` can be:

```sh
#!/bin/sh
count=$(gh search prs --review-requested=@me --state=open --json url --jq length) || exit 1
echo "$count to review"
```

Make it executable: `chmod +x scripts/open-prs`.

| Key | What it is |
| --- | --- |
| `slot` | Needed. `sidebar.top` is under the Favorites, `sidebar.bottom` above the footer. |
| `exec` | Needed. The program and its arguments, a list of text. No shell, and no placeholders. The first item is `scripts/<name>`, `~/…`, `{path:name}/…` or a full path (see [Programs Crescent runs](programs.md#what-a-program-must-be)). |
| `interval` | How often, as a number and a unit: `30s`, `5m`, `1h`. |
| `title` | The name of the line, for its tooltip and for a screen reader. |
| `on_click` | What a click does: an `http` or `https` address, one of [Crescent's commands](keybindings.md), or the id of an entry of `commands.jsonc` or `local/commands.jsonc`. |
| `order` | A whole number, lower first. Your programs' lines and your mods' lines are one list. Lines with the same order keep the file's order. |
| `secrets` | The names of [secrets](secrets.md) the program gets, at most 16. |
| `hidden` | `true` hides the line, and its program does not run. One that runs at that moment is stopped. |

At most 12 widgets, 6 in each slot. A table that is wrong is ignored on its own, with one warning, and every other one still applies. `local/layout.toml` holds widgets for this computer alone ([The config folder](config-folder.md#local)). A widget with `exec` never [syncs](sync-customizations.md#panels-and-widgets), and a [mode](modes.md) cannot have one, but it can hide yours.

## What the program prints

At most 8 KiB, as UTF-8, in one of two forms.

**Text.** The first line is what the widget says. Later lines are ignored.

**JSON**, when the output starts with `{`:

```json
{ "text": "3 to review", "tooltip": "The oldest waits since Monday", "class": "warning" }
```

* `text` is needed, at most 200 bytes.
* `tooltip` is optional, one line of at most 1,000 bytes.
* `class` is optional: `ok` (green), `warning` (yellow), `critical` (red) or `muted` (dimmed). Any other word is ignored.

It is plain text. Nothing in it is read as a link, markup or a command, and a control character refuses the whole output. In a sidebar collapsed to icons a widget is a dot in its color; the tooltip has the text.

## When it runs

* **Once for the whole browser**, not once for each window or Profile. Every window shows the same line.
* **While a window shows the sidebar**: at once when the first one does, then at its `interval`, counted from the start of the run before. With every sidebar hidden, or every window minimized, nothing starts; a program that already runs may finish. After that, or after the computer slept, it runs once and not once for each time it missed.
* **Never twice at the same time.** It has 10 seconds. Two widgets run at once, and another one waits for them.
* **At once when you change it**: its program, an argument, its `secrets`, the place a `{path:name}` leads to, or which of the two files has it. The old text goes, and what an older run still says is dropped. Another `title`, `order`, `interval` or `on_click` keeps the text. When a secret that it names changes, it runs again at once.

An edit of the script itself is seen at the next run.

## When it does not work

A program that ends with anything but 0, takes too long, prints too much or prints nothing has failed. **The last text stays**, dimmed and with a small warning sign, and the tooltip says why and since when: "scripts/open-prs exited with 1 at 10:42. Last updated 10:32." A widget that never had a text shows its title, or its id.

Crescent then waits longer before it tries again: twice the interval, then four times, up to one hour. The next run that works brings the usual interval back.

No line at all has another reason:

* **Run my programs** is off. Then the lines go, and what they said is forgotten.
* The place of its `{path:name}` is not in `local/paths.toml` on this computer.
* The program has not answered yet, for the first time since Crescent started. Crescent keeps no text on the disk.
* It is a Private or Guest window: those show no widgets and never cause a run.

`config-status.json` lists each widget's program under `programs` with why it does not run and how it last ended ([Programs](programs.md#what-config-statusjson-says)). It has the last line of the program's error output, and never what the widget says.

## A click

A click opens the address of `on_click` in a new tab, or runs the command. The command follows its own rules, as from a key: an entry that runs a program needs **Run my programs** too, one that takes text opens the command bar, and one that cannot run now says so. Without `on_click` a click does nothing.
