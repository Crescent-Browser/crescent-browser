<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Keyboard shortcuts

To change a shortcut, open **Settings > Shortcuts**, choose the command and press the new keys. Settings writes the change into a file, [`keybindings.toml`](#your-own-file), which you can also write yourself. By hand it can do more: bind any command, give a command several keys, turn off whole groups and run your own commands.

## Command names

Every command has a name, such as `command_bar.open`, `space.next`, `split.close_pane`, `tab.archive` or `url.copy_markdown`. The names stay the same from one version of Crescent to the next, and so do the names of the groups the commands are in.

A command's name is `subject.action`, in lowercase letters, digits and `_`, with one dot. The subject is what the command acts on (`tab`, `space`, `split`, `url`, `page`), plural where it is a list (`downloads`, `bookmarks`, `extensions`). The action says what it does:

- `open` is for a page or a window (`history.open`, `task_manager.open`), `show` for a panel or a menu (`archive.show`, `app.show_menu`). The command bar is the exception: `command_bar.open`.
- `new` makes a tab, window or document; `create` makes a Space, a tab group or a split.
- `next`, `previous`, `back`, `forward`, `in` and `out` are a step in that direction.
- Numbered commands end in the number: `tab.select_1`, `space.select_2`.

`space.select_2` goes to the second icon of the sidebar's bottom row, counting every Space of every Profile in the order the row shows them (a Profile that is not loaded counts as one icon, and switching to it loads it, as a click does). Drag any icon there to any place in the row: the numbers follow it. The order of the Spaces inside one Profile syncs to your other computers; how the Profiles are mixed in the row is kept on this computer only.

No command name starts with `user.` or `crescent.`: those belong to the entries of `commands.jsonc`.

Crescent lists them all in `keybindings.reference.toml`, which comes with the app (on macOS in `Crescent Browser.app/Contents/Resources/defaults/`; the file is also in [the source](../../chromium/crescent/defaults/keybindings.reference.toml)). For each command it gives what it does, its group, its default keys on macOS, Linux and Windows, and who gets the key first when a website uses it too. Look there to see what a key does today. The file is replaced with every update, and editing it changes nothing.

Crescent's menus and shortcuts take their default keys from this same list, so what it says is what the keys do. A few keys are Chromium's own and are not in it: text editing, Escape, and the number-pad and media keys that repeat a listed one.

A macOS menu shows a command's first key; a command may have more. Shift+Cmd+C copies the clean URL of the page you see, on every page that has one: also while it loads, when it failed, and on a pin that is not loaded yet. On a page with none to copy (a blank new tab, a `data:` page) it shows "This page has no link to copy" and does nothing else; Inspect Element has its own key, Option+Cmd+C.

Windows differs in some places. Ctrl+1 to Ctrl+9 select tabs there, as in other browsers, so Spaces and split views use Alt: **Alt+1** to **Alt+9** go to a Space, **Alt+Page Down** and **Alt+Page Up** to the next and previous one; **Alt+Shift+Equal** adds a page to the right, **Alt+Shift+Minus** closes a split page, **Alt+Shift+1** to **4** go to one, and **Alt+Shift+]** and **[** to the next and previous one. **Alt+Shift+E** opens a blank window and **Alt+Shift+L** a Little Crescent window, **Alt+Shift+S** takes a snapshot, **Ctrl+Shift+2** captures an area and **Ctrl+Comma** opens Settings.

Two more differ because Ctrl+Alt there is AltGr, which types characters on many keyboards: **Copy URL as Markdown** is Ctrl+Shift+X and **Inspect Element** is Ctrl+Shift+4. A website that uses Ctrl+Shift+X itself does not get it, since Crescent takes that key first; one that uses Ctrl+Shift+4 does.

## Your own file

`keybindings.toml` goes in [your config folder](config-folder.md) and serves every Profile. Crescent reads it again whenever you save it, menus included; no restart is needed. Without the file, nothing changes.

```toml
preset = "arc"                    # or "chrome"
omit_defaults = []                # groups whose default keys to turn off

[all]                             # every computer
"Mod+Alt+9" = "page.find"         # one more key for Find
"Mod+Shift+J" = ""                # this key does nothing
"Mod+Alt+8" = { command = "history.open", priority = "browser" }

[linux]                           # also [macos] and [windows]
"Ctrl+Alt+K" = "user.board"       # one of your own commands
```

### What a line does

Each line is one key. The key does what the line says, whatever it did before, and nothing else changes:

- **A line adds a key.** The command keeps its other keys. With `"Mod+K" = "page.find"`, Find answers to Mod+K and still to Mod+F.
- **`""` turns a key off.** To move a command, write the new key and turn the old one off.
- A key that belonged to another command now belongs to yours.

Menus and labels show the first key you wrote for a command.

### Sections

`[all]` applies on every computer. `[macos]`, `[linux]` and `[windows]` apply on that system only, and win over `[all]` for the same key. A file can be copied from one computer to another: the other systems' sections are checked and otherwise left alone.

### How keys are written

Join names with `+`, such as `Mod+Shift+T`.

- Modifiers: `Mod` (Cmd on macOS, Ctrl elsewhere), `Ctrl`, `Alt` (Option on macOS), `Shift`, `Cmd` (macOS only), `Fn` (macOS only) and `Super` (which Linux and Windows keep for themselves).
- Letters `A` to `Z` and digits `0` to `9`: the key that types that character on your keyboard layout.
- Function keys `F1` to `F24` (`F1` to `F20` on macOS).
- Punctuation by name: `Comma` `,` , `Period` `.` , `Slash` `/` , `Backslash` `\` , `Semicolon` `;` , `Quote` `'` , `Backquote` `` ` `` , `BracketLeft` `[` , `BracketRight` `]` , `Minus` `-` , `Equal` `=`.
- Other keys: `Space`, `Tab`, `Enter`, `Escape`, `Backspace`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Left`, `Right`, `Up`, `Down`.

A key that people type or move with needs `Mod`, `Cmd`, `Ctrl`, `Alt` or `Fn`; function keys and `Shift+Escape` may stand alone. `Fn` (the Globe key) cannot be used with the function keys, the arrows, Home, End, Page Up, Page Down, Backspace or Delete: the keyboard uses it to type those keys, so write the key without it. macOS keeps some `Fn` keys for itself (the emoji picker, for example). On macOS, Option with a letter types a character, which a binding takes away.

### Who gets the key first

A website may use the same key. A plain line gives the command its usual rule (the `priority` in `keybindings.reference.toml`): Crescent's own window, tab, sidebar, Space, split and Little Crescent commands (Pin / Unpin Tab and Show / Hide Sidebar included) are `"browser"` first, so a web app such as Google Sheets or Docs never takes ⌘D or ⌘S from them; Find and Print are `"both"`; the page-level ones (reload, zoom, Back, Save As, DevTools) are `"website"` first. `{ command = "…", priority = "browser" }` gives Crescent the key; `"website"` lets the page have it first; `"both"` gives it to the page, and a second press runs the command.

### Your own commands

A line may name an entry of [`commands.jsonc`](config-folder.md#commandsjsonc) by its id. The key opens the entry's page in a new tab. For an entry that takes text (`{query}`), the key opens the command bar with the entry's alias typed. An entry limited to some sites does nothing elsewhere.

### Presets

`preset = "arc"` is Crescent's own keys, the same as no preset.

`preset = "chrome"` puts back Chrome's key wherever Crescent changed one. Crescent's commands that held these keys are left without them; add lines for the ones you want.

| Key | With `"chrome"` | |
| --- | --- | --- |
| Mod+T | New Tab | in Crescent's windows this opens the command bar, as the + button does; File > New Tab shows it |
| Mod+L | Focus the address bar | |
| Mod+S | Save Page As | |
| Mod+Shift+S | nothing | |
| Mod+D | Bookmark this tab | |
| Mod+Shift+C | Inspect element | on macOS the menu goes on showing Cmd+Alt+C, which works too, as in Chrome |
| Mod+Shift+D | Bookmark all tabs | macOS; elsewhere it is that already |
| Mod+Alt+Left, Mod+Alt+Right | Previous tab, next tab | macOS |
| Mod+Alt+Up, Mod+Alt+Down | Previous, next part of the window | macOS |
| Mod+Shift+2 | nothing | macOS and Windows |
| Mod+E | nothing | macOS. Chrome's Cmd+E (Use Selection for Find) is not a command and cannot be put back |
| Mod+Alt+C | nothing | Linux, where it is Inspect Element's key |
| Mod+Shift+4 | nothing | Windows, where it is Inspect Element's key |
| F7 | Turn Caret Browsing on or off | Crescent gives it no key: pressed by mistake, F7 asked a question. Its switch is in Settings > Accessibility, "Navigate pages with a text cursor" |
| Mod+Comma | nothing | Windows, where it opens Settings |

### Turning off groups

`omit_defaults = ["splits", "spaces"]` turns off the default keys of every command in those groups. Lines of your own, and the preset's keys for other groups, still apply. The groups are `command_bar`, `tabs`, `tab_groups`, `spaces`, `splits`, `sidebar`, `windows`, `navigation`, `page`, `links`, `capture`, `library`, `developer`, `focus` and `app`.

### Keys the system keeps

These cannot be bound or turned off, because the system acts on them before Crescent can. A line for one is skipped with a warning.

- macOS: Cmd+Tab, Cmd+Shift+Tab, Cmd+Backquote, Cmd+Shift+Backquote, Cmd+Space, Cmd+Alt+Space, Cmd+Ctrl+Space, Cmd+Alt+Escape, Cmd+Alt+Shift+Escape, Cmd+Ctrl+Q, Cmd+Shift+Q, Cmd+Alt+Shift+Q, Cmd+H, Cmd+Alt+H, the screenshot keys (Cmd+Shift+3, 4 and 5, Cmd+Ctrl+Shift+3 and 4), and Ctrl with an arrow (desktops and Mission Control).
- Linux: every Super key, Alt+Tab, Alt+Shift+Tab, Ctrl+Alt+Delete, and Ctrl+Alt+F1 to F12 (text consoles).
- Windows: every Super (Windows) key, Alt+Tab, Alt+Shift+Tab, Alt+Escape, Ctrl+Escape, Ctrl+Shift+Escape and Ctrl+Alt+Delete.

Your system's own settings, or another program, may take other keys; Crescent cannot know those. On Windows, Ctrl+Alt is AltGr on many keyboard layouts: such a line works, with a warning.

### Mistakes

A wrong line (an unknown command, a key that cannot exist on this computer, a key the system keeps, the same key twice) is skipped on its own and every other line applies. For a key written twice in one section, the first valid line counts, and the other is listed. The problems are listed with their line numbers in `config-status.json`, and the first one in **Settings > Advanced**.

If the file cannot be read at all (a quote that is not closed, say), Crescent keeps the keys from the last version that could, and says which line is wrong. After a restart there are none of your own until the file is fixed. Crescent's default keys are never lost.

### The file and Settings > Shortcuts

Settings > Shortcuts shows what `keybindings.toml` and the defaults give, and changes made there are lines in the file. There is no second list somewhere else.

Each row shows the command's keys and where each comes from: **Default** (Crescent's own), **Preset** (your `preset` line) or **File** (a line of yours). Keys that Settings cannot record, such as Cmd+Q or `Fn` keys, still show when the file gives them.

- **Record a key** and it replaces the command's keys: one line for the new key, and a `""` line for each default or preset key it replaces. Other keys you had written for that command are removed. Who gets the key first is written on the same line, as `{ command = "…", priority = "…" }`, when you choose it.
- **A key that is in use** is refused, whether a default, the preset or your file gives it, however your file spells it (`Mod+J`, `Cmd+J`). A default key your file turned off is free.
- **Reset This Shortcut** gives the command its default and preset keys on this computer. It removes the lines of your own section that bind the command, and the `""` lines for its default and preset keys. It **never changes `[all]`**: where a line there would still change the command, it adds a line to your section that says otherwise (`""` for a key that `[all]` adds to the command), so other computers sharing the file keep theirs. If a line of yours gave one of its default keys to another command, that line stays and Settings says so.
- **Reset All Shortcuts** does that for every command. Lines for your own commands (`user.`) and `preset` stay.

Settings writes only into this computer's own section (`[macos]`, `[linux]` or `[windows]`), using `Mod` for Cmd on macOS and Ctrl elsewhere. It never changes `[all]`, a line that binds another command, or a line Crescent skips as a mistake. A change in Settings also never gives another command a key: if removing a line would hand its key to one (through `[all]`, or through a second spelling of the key that Crescent was skipping, such as `cmd+j` below `Mod+J`), the line stays and says `""` instead. (A default key goes back to the command it belongs to.) A line you wrote in your own section for the same key is changed where it stands. Your other lines and your comments stay as they are; a comment at the end of a removed line stays on a line of its own. The version before the change is saved as `keybindings.toml.bak`, and the new file keeps the old one's permissions.

#### When Settings does not write the file

Settings says why in one line and writes nothing. The rows go on showing the last keys that could be read.

- The file or your config folder is a link, or belongs to another user.
- The file or your config folder is read-only, or the file has a mistake in it, cannot be read, or is larger than 1 MiB.
- This copy of Crescent was started with its own data folder (`--user-data-dir`).
- Your section is written as an inline table (`macos = { … }`). Write it as a `[macos]` section.
- The change would mean rewriting a line that binds another command, a line Crescent skips as a mistake, or a line written in a way Settings cannot change.
- The keys would not come out as asked, for example when your section already has the 1,000 lines Crescent reads.
- The file has an owner, group or other permissions that Crescent cannot give to a new file.
- The file was saved by something else while Settings was writing it. Try again.
- There is no file yet, and the disk cannot create one safely (some network and removable disks). Create `keybindings.toml` yourself.

While one of the first three applies, **Reset All Shortcuts** is off.

#### Shortcuts saved by earlier versions

Earlier versions kept the choices made in Settings inside the browser's own data. The first start of this version writes them into your section of `keybindings.toml`, once: the new keys with who gets them first, and `""` lines for the default keys they replaced, under the comment `# Moved from Settings › Shortcuts`. The move begins once `keybindings.toml` can be read: while the file has a mistake or cannot be read, nothing is recorded, and the move is made later against the file as it then is (a line already in it stays, as always). Crescent remembers that it has done this in `Shortcuts Move.json`, in its data folder; the comment is only for you. If Crescent stops while writing, or the write fails, a later try writes them only if the file is still exactly as it was; once you have saved it yourself, your file is left as it is, and `config-status.json` says so. If `Shortcuts Move.json` cannot be written, nothing is moved. If your file already has a line for one of those keys, your line stays. A choice that is not written, or that Crescent can no longer read (a command that is gone, say), is listed in `config-status.json`. A copy of all the old choices is kept in the browser's data (`crescent.shortcut_overrides_backup` in `Local State`).

If the file cannot be written then, the old choices go on applying, shown as **Settings** in the list, and `config-status.json` says why. Crescent tries again at the next start, and before the next change you make in Settings; if they still cannot move, that change is not made, **Reset All Shortcuts** included.

The file's keys work in Crescent's ordinary and private windows, not in installed web apps or pop-up windows. Number-pad and media keys that do the same as a default key are not changed by turning that key off.
