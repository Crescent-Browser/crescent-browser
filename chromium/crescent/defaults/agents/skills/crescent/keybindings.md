<!-- Copyright 2026 Crescent Authors. MIT License. -->
# keybindings.toml

`keybindings.toml` holds the person's own keyboard shortcuts, one line for each key. Crescent reads it again whenever it is saved. Settings > Shortcuts writes into it too, in this computer's own section, so read the file before you edit and keep what is there.

```toml
# keybindings.toml
preset = "arc"                    # or "chrome"
omit_defaults = []                # groups whose default keys to turn off

[all]                             # every computer
"Mod+Alt+9" = "page.find"         # one more key for Find
"Mod+Shift+J" = ""                # this key does nothing
"Mod+Alt+8" = { command = "history.open", priority = "browser" }

[linux]                           # also [macos] and [windows]
"Ctrl+Alt+K" = "user.board"       # an entry of commands.jsonc
```

## What a line does

Each line is one key, and the key does what the line says, whatever it did before.

* **A line adds a key.** The command keeps its other keys: `"Mod+K" = "page.find"` makes Find answer to Mod+K and still to Mod+F.
* **`""` turns a key off.** To move a command, write the new key and turn the old one off.
* A key that belonged to another command now belongs to yours.

The file is keyed by the chord, so the same key written twice in one section is a mistake: the first valid line counts and the other is listed.

## Sections

`[all]` applies on every computer. `[macos]`, `[linux]` and `[windows]` apply on that system only and win over `[all]` for the same key. Prefer `[all]` with `Mod`, and use a system's section only for what only that system has.

## Writing a key

Join names with `+`, such as `Mod+Shift+T`. The modifiers are `Mod` (Cmd on macOS, Ctrl elsewhere), `Ctrl`, `Alt` (Option on macOS), `Shift`, `Cmd` (macOS only), `Fn` (macOS only) and `Super` (Linux and Windows). The last name is a key: `A` to `Z`, `0` to `9`, `F1` to `F24` (`F1` to `F20` on macOS), punctuation by name (`Comma`, `Period`, `Slash`, `Backslash`, `Semicolon`, `Quote`, `Backquote`, `BracketLeft`, `BracketRight`, `Minus`, `Equal`), or `Space`, `Tab`, `Enter`, `Escape`, `Backspace`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Left`, `Right`, `Up`, `Down`.

A key that people type or move the cursor with needs `Mod`, `Cmd`, `Ctrl`, `Alt` or `Fn`; function keys may stand alone. A key the system keeps for itself (on macOS Cmd+Tab, Cmd+Space, Cmd+H, the screenshot keys and a few more; the manual page lists them for each system) cannot be bound: the line is skipped with a warning.

## The command names

A command's name is `subject.action`, such as `page.find`, `history.open`, `tab.new`, `space.next` or `command_bar.open`. The names never change from one version to the next. **To find the name of a command, read `keybindings.reference.toml` in the app's `Contents/Resources/defaults/` folder** (read-only): it lists every command with what it does, its group and its default keys. Do not guess a name: an unknown one is skipped with a warning.

A line may also name an entry of `commands.jsonc` by its id (such as `user.board`); the key then runs that entry: it opens its page or file, runs its steps, or starts its program (see [commands.md](commands.md)).

## Who gets the key first

A website may use the same key. A plain line gives the command its usual rule. `{ command = "...", priority = "browser" }` gives Crescent the key, `"website"` lets the page have it first, and `"both"` gives it to the page, and a second press runs the command.

## Presets and groups

`preset = "arc"` is Crescent's own keys. `preset = "chrome"` puts back Chrome's key wherever Crescent changed one. `omit_defaults = ["splits", "spaces"]` turns off the default keys of every command in those groups; the groups are `command_bar`, `tabs`, `tab_groups`, `spaces`, `splits`, `sidebar`, `windows`, `navigation`, `page`, `links`, `capture`, `library`, `developer`, `focus` and `app`.

Before you write a key, check that it is free enough: `crescent config check` warns when a line is skipped, and reading the reference file shows what a key does today.

The full manual page is `docs/manual/keybindings.md` in Crescent's source.
