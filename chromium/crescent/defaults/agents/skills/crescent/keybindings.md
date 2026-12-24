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

## Other triggers

A line can also name a sequence, a held modifier, a side button or a three-finger swipe. The value is what any line takes.

* The first key of a sequence does nothing alone: a command it ran by itself (such as Find Next on `Mod+G`) no longer runs from it. Say so when you write one. Crescent waits 1.5 s for the next key and shows what can follow. A key with Cmd or Ctrl that is not a next step ends the wait and does what it always does; in a text field a dead key, or a key an input method would compose with, is the field's and not the sequence's.
* A held modifier runs its line once, after 0.4 s alone. Any other key, click or scroll before that ends it, and it starts again when every modifier is up. The page still sees the modifier. Suggest `hold:Alt` first, or `hold:Fn` (macOS has its own use for that key). With `hold:Cmd`, `hold:Ctrl` or `hold:Shift`, holding the key for a moment before a click or a shortcut runs the line too: say so before you write one. It does not run in a password field, in the command bar, under a Peek or while Sticky Keys is on.
* A side button or swipe with a line no longer goes back or forward. A button works over a page. A swipe needs the Trackpad settings to leave three fingers to apps.

```toml
# keybindings.toml
[macos]
"Mod+G A" = "space.previous"               # Mod+G, then A
"hold:Alt" = "sidebar.toggle"              # hold Alt alone
"gesture:swipe3_left" = "space.previous"   # a three-finger swipe

[all]
"mouse:4" = "tab.cycle_previous"           # the mouse's back button
```

* A sequence is two or three keys with one space between them. The first needs a modifier, like any key; later ones may be plain (`Mod+G A`). Never Escape or a key the system keeps. At most 100.
* `hold:` takes one of `Alt`, `Ctrl`, `Shift`, `Cmd`, `Fn`. `mouse:` takes `4` (back) or `5` (forward). `gesture:` takes `swipe3_left`, `swipe3_right`, `swipe3_up` or `swipe3_down`.
* Sequences, `hold:` and swipes work on macOS only: write them under `[macos]`.
* Of two sequences where one starts the other, the longer is skipped.
* `crescent config check` prints `warning:` for a line that is skipped, and `note:` for what a line takes over.

## The command names

A command's name is `subject.action`, such as `page.find`, `history.open`, `tab.new`, `space.next` or `command_bar.open`. The names never change from one version to the next. **To find the name of a command, read `keybindings.reference.toml` in the app's `Contents/Resources/defaults/` folder** (read-only): it lists every command with what it does, its group and its default keys. Do not guess a name: an unknown one is skipped with a warning.

A line may also name a mode, `mode:<name>` (`"Mod+Alt+F" = "mode:focus"`): the key turns it on, and off again when it is on (see [modes.md](modes.md)). A line may also name an entry of `commands.jsonc` by its id (such as `user.board`); the key then runs that entry: it opens its page or file, runs its steps, or starts its program (see [commands.md](commands.md)).

## Who gets the key first

A website may use the same key. A plain line gives the command its usual rule. `{ command = "...", priority = "browser" }` gives Crescent the key, `"website"` lets the page have it first, and `"both"` gives it to the page, and a second press runs the command.

## Presets and groups

`preset = "arc"` is Crescent's own keys. `preset = "chrome"` puts back Chrome's key wherever Crescent changed one. `omit_defaults = ["splits", "spaces"]` turns off the default keys of every command in those groups; the groups are `command_bar`, `tabs`, `tab_groups`, `spaces`, `splits`, `sidebar`, `windows`, `navigation`, `page`, `links`, `capture`, `library`, `developer`, `focus` and `app`.

Before you write a key, check that it is free enough: `crescent config check` warns when a line is skipped, and reading the reference file shows what a key does today.

The full manual page is `docs/manual/keybindings.md` in Crescent's source.
