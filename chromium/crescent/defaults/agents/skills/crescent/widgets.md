<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Widgets: `layout.toml`

A widget is one line of text in the sidebar. One of the person's programs prints it (`exec`), or a mod fills it (`source`; use the `crescent-make-mod` skill). At most 12, and 6 in each slot.

```toml
[widget.prs]
slot = "sidebar.top"                    # needed: under the Favorites; "sidebar.bottom" is above the footer
title = "Pull requests"                 # its name in the tooltip and for a screen reader
exec = ["scripts/open-prs"]             # needed: the program and its arguments, no shell, no placeholders
interval = "5m"                         # 30s to 24h, default 5m
on_click = "https://github.com/pulls"   # an http or https address, a command's id, or an entry of commands.jsonc
order = 10                              # lower first, with the mods' lines
```

`secrets = ["API_TOKEN"]` gives the program a secret by name, and `hidden = true` hides the line and stops the program. `[widget.<id>]` in `local/layout.toml` replaces the one with the same id on this computer alone; use it for a program at a full path. A widget with `exec` is never sent to the person's other computers, and a mode cannot have one.

## The program

It follows the rules of [programs.md](programs.md): show the person the whole script and say how often it will run before you write it, make it executable, never put a secret in it, and never turn on **Run my programs** yourself.

It has 10 seconds and prints at most 8 KiB:

* the first line of its output is the text, at most 200 bytes; or
* JSON: `{"text": "3 to review", "tooltip": "one is old", "class": "warning"}`. `text` is needed. `class` is `ok`, `warning`, `critical` or `muted`.

End with something other than 0 when it could not find out: the last text then stays, marked as not up to date, and Crescent waits longer each time before it tries again. Do not print an error as the text.

It runs once for all windows, and only while one of them shows the sidebar. A Private window shows no widgets.

## Check it

`crescent config check` says what is wrong with a table. `config-status.json` lists the program under `programs` with why it does not run (`skipped`) and how it last ended (`lastRun`). What the line says is in no file: ask the person.
