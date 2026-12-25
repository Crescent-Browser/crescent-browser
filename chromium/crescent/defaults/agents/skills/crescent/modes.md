<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Modes

A mode is a set of settings, rules and sidebar widgets the person turns on together and off again, such as "Focus". Each is one file, `modes/<name>.toml` in the config folder. The name has `a-z`, `0-9` and `-`, is at most 32 bytes and is not `off`. A mode is never written into the person's own files, so turning it off gives back what they had.

```toml
# modes/focus.toml
title = "Focus"                  # optional; the file's name otherwise

[settings.sidebar]               # settings of settings.toml, except those listed below
side = "right"

[rule.quiet-x]                   # a rule, written as in rules.toml
site = "x.com"
keep_loaded = false

[widget.prs]                     # hides the person's widget of this id while the mode is on
hidden = true
```

A mode cannot set `appearance.mode` (so it changes no colours), `content_blocking.ads_and_trackers`, `content_blocking.cookie_banners`, `little_crescent.hotkey`, `[settings.sync]` or `[settings.scripts]`: their values reach beyond the browser's memory. Such a line is ignored with a warning.

A widget in a mode may only be a mod's line (`slot` and `source = "mod:..."`) or `hidden = true`: a mode runs no program. A mode holds no key, command, menu, download rule or code. After an edit, run `crescent config check`.

A Guest window cannot switch modes. **You do not turn a mode on by editing a file.** The person does: the command bar row "Mode: Focus", the pill in the sidebar, Settings > Advanced, `crescent mode set focus` and `crescent mode off` in a terminal, a key (`"Mod+Alt+F" = "mode:focus"` in `keybindings.toml`; the key turns it off again) or a step `{ "mode": "focus" }` or `{ "mode": "off" }` in `commands.jsonc`. `mode.off` turns the mode off and `mode.show` lists the modes. While a mode sets a setting, Settings shows "Set by the mode Focus" and the setting cannot be changed there.

A change made in `settings.toml` while a mode is on takes effect where the mode does not set the key, and in full once the mode is off.

While the person has **Sync my customizations** on (Settings > Account), a mode's file you change here changes on their other computers too, and one you delete or rename is asked about first. A mode syncs as a whole, and only if its settings are all among the nine in [settings.md](settings.md) and `crescent config check` has nothing to say about it. Which mode is on never syncs. Name the file in small letters.
