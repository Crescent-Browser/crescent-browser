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

A macOS menu shows a command's first key; a command may have more. Shift+Cmd+C copies the clean URL. On a page with none to copy (a `data:` page, say, where **Copy Clean URL** is greyed) it inspects an element instead, as Option+Cmd+C does everywhere. This lasts only while **Inspect Element** has a key of its own: if you clear its keys, or give them to other commands, Shift+Cmd+C does nothing on such a page. Giving Shift+Cmd+C to another command turns this off too.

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

A line may name a [mode](modes.md), `"Mod+Alt+F" = "mode:focus"`: the key turns Focus on, and off again when it is on. A key for a mode that is not there says "There is no mode focus". `mode.off` and `mode.show` are ordinary commands.

A line may name an entry of [`commands.jsonc`](config-folder.md#commandsjsonc) by its id, whatever its kind but one. A `url` entry opens its page in a new tab. An `open` entry opens its page or file as it says, in a new tab when it does not say where. A `steps` entry runs its steps one after another, and a `run` entry starts its program (when Run my programs is on). For an entry that takes text (`{query}`), the key opens the command bar with the entry's alias typed. An entry limited to some sites does not run elsewhere: for a chain, a program or a page with a place a notice says so.

A `provider` entry is the one kind a key does not run: it runs only after its alias in the command bar. A line that names one is read and does nothing (the shipped key for that command stays), and `crescent config check` and `config-status.json` say "is an entry this version does not run from a key".

A key has no command bar to show why an entry did not run, so a notice says it: "Standup is still running", "Standup stopped at step 2: split.create is not available now", "Note: Turn on Run my programs in Settings > Advanced". A private or guest window says "Note is not offered in a private window" for an entry that would give `{url}`, `{host}` or `{title}` to a program ([which ones](commands.md#private-and-guest-windows)). [Commands](commands.md) says what each kind does.

A line may also name a mod's side panel: `mods.panel.<mod id>`, `mods.panel.close` or `mods.panel.toggle_last` (for example `"Mod+Ctrl+Alt+9" = "mods.panel.alex.pomodoro"`). `mods.page.<mod id>` opens the mod's own page in the same way. While the mod is off the line does nothing, the key keeps what it did, and `config-status.json` says why. The same goes for a Profile where the mod is not on, and for a Private window: there the key is as if the file did not bind it. Settings > Shortcuts does not list these commands.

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
| Mod+Alt+N | Add Split View | macOS, where Little Crescent has this key otherwise |
| Mod+E | nothing | macOS. Chrome's Cmd+E (Use Selection for Find) is not a command and cannot be put back |
| Mod+Alt+C | nothing | Linux, where it is Inspect Element's key |
| Mod+Shift+4 | nothing | Windows, where it is Inspect Element's key |
| Mod+Comma | nothing | Windows, where it opens Settings |

### Turning off groups

`omit_defaults = ["splits", "spaces"]` turns off the default keys of every command in those groups. Lines of your own, and the preset's keys for other groups, still apply. The groups are `command_bar`, `tabs`, `tab_groups`, `spaces`, `splits`, `sidebar`, `windows`, `navigation`, `page`, `links`, `capture`, `library`, `developer`, `focus` and `app`.

### Keys the system keeps

These cannot be bound or turned off, because the system acts on them before Crescent can. A line for one is skipped with a warning.

- macOS: Cmd+Tab, Cmd+Shift+Tab, Cmd+Backquote, Cmd+Shift+Backquote, Cmd+Space, Cmd+Alt+Space, Cmd+Ctrl+Space, Cmd+Alt+Escape, Cmd+Alt+Shift+Escape, Cmd+Ctrl+Q, Cmd+Shift+Q, Cmd+Alt+Shift+Q, Cmd+H, Cmd+Alt+H, the screenshot keys (Cmd+Shift+3, 4 and 5, Cmd+Ctrl+Shift+3 and 4), and Ctrl with an arrow (desktops and Mission Control).
- Linux: every Super key, Alt+Tab, Alt+Shift+Tab, Ctrl+Alt+Delete, and Ctrl+Alt+F1 to F12 (text consoles).
- Windows: every Super (Windows) key, Alt+Tab, Alt+Shift+Tab, Alt+Escape, Ctrl+Escape, Ctrl+Shift+Escape and Ctrl+Alt+Delete.

Your system's own settings, or another program, may take other keys; Crescent cannot know those. On Windows, Ctrl+Alt is AltGr on many keyboard layouts: such a line works, with a warning.

### More ways to trigger

A line can also name a sequence of keys, a modifier held alone, a side button of the mouse or a three-finger swipe. The value is what any line takes: a command, one of your own, `""`, or a table with `priority`.

```toml
# keybindings.toml
[macos]
"Mod+G A" = "space.previous"               # Mod+G, then A
"Mod+G S" = "space.next"                   # Mod+G, then S
"hold:Alt" = "sidebar.toggle"              # hold Option alone
"gesture:swipe3_left" = "space.previous"   # a three-finger swipe

[all]
"mouse:4" = "tab.cycle_previous"           # the mouse's back button
```

| Trigger | Written | Rules |
| --- | --- | --- |
| Sequence | two or three keys with one space between them | The first key is written like any other (it needs `Mod`, `Ctrl` or `Alt`, unless it is a function key). Later keys may be plain. No key in it may be Escape or one the system keeps. Two words that read as one key's name, such as `F 1` or `Right Shift`, are a mistake in one key and never a sequence. At most 100 sequences. macOS only. |
| Hold | `hold:Alt`, `hold:Ctrl`, `hold:Shift`, `hold:Cmd`, `hold:Fn` | One modifier held alone for 0.4 seconds. macOS only. |
| Mouse | `mouse:4`, `mouse:5` | The back and forward side buttons. |
| Swipe | `gesture:swipe3_left`, `gesture:swipe3_right`, `gesture:swipe3_up`, `gesture:swipe3_down` | Three fingers. macOS only. |

On Linux and Windows a line that cannot work there is skipped, with the reason. Write those lines under `[macos]` if the file is shared.

**Clashes.** A skipped line is a warning with its line number:

- The same trigger twice in one section: the first counts.
- One sequence that is the start of another (`Mod+G A` and `Mod+G A B`): the longer one. To switch off a sequence of `[all]` on one computer, write it with `""` in that computer's section.
- `hold:` with anything but one modifier: `hold works with one modifier key for now`.
- All lines together can run at most 200 different entries (your own commands, SuperBoost commands and mod panels). Keys count first, then sequences, buttons and swipes, then held modifiers. A line that names one more is skipped.

**Sequences in the browser.** After the first key Crescent waits 1.5 seconds for the next, and shows what can follow (`⌘G:  A Previous Space   S Next Space`). After a second key of a three-key sequence it waits 1.5 seconds again.

- The first key of a sequence does nothing alone, and neither the page nor Crescent gets it. A line that binds that key alone is skipped, with a warning. A default key there is off: `Mod+G` no longer runs Find Next, and its menu item shows no key.
- A key that is not a next step ends the wait. One with Cmd or Ctrl then does what it always does, at once: Cmd+Q quits, Cmd+W closes, Cmd+S saves. A plain key, or one with Shift or Option, goes nowhere. So does Escape, except in full screen, where it also leaves full screen. The keys pressed before it are not handed to the page.
- A click, a menu that opens, a dialog, the window closing or losing the keyboard, Crescent going to the back, and a change of `keybindings.toml` (more than a comment) also end it. So does time: the next key is then an ordinary key.
- Dead keys and input methods come first. Where the focus takes text, a dead key never starts or continues a sequence, and nor does a key that an input method would compose with: the text field gets it. So an Option chord that is a dead key on your present keyboard (Option+E on the U.S. layout) does not start a sequence while a text field has the focus. With an input method on, type the later keys outside a text field, or use keys with Cmd or Ctrl.
- A held key counts once, and the release of a key a sequence took does not reach the page either.
- A shortcut saved in Settings that is [not in the file yet](#shortcuts-saved-by-earlier-versions) wins over a sequence that starts with its key. The sequence works again once that choice is gone.
- Where Crescent looks for the first key, the same things come first as for a single key: a page that holds keys with Keyboard Lock, and an extension's shortcut.
- A sequence works in an ordinary browser window, not in a Little Crescent window or a web app's window.
- Keys that are in no sequence are not held back or changed.
- A sequence whose command is not there (a mod's panel in a Profile without that mod) is as if its line were not in the file: a line or default for its first key alone works there again.

**Held modifiers in the browser.** Hold the modifier alone for 0.4 seconds and its line runs, once, however long you go on holding.

- Anything else before that ends it: another key, another modifier, the other key of the same modifier, a click, a drag, a scroll (also one that is still rolling), a swipe or a pinch. It starts again only when every modifier is up.
- It does not start with a modifier that was already down when the window came to the front, or that goes down while a key or a mouse button is down.
- It works in an ordinary browser window that has the keyboard. It does not work while a menu, a sheet, a dialog, a Peek, a page's question for a permission, the command bar or a recorder of shortcuts is open, while a sequence waits for its next key, or while an input method composes text. A page that holds the key with Keyboard Lock keeps it.
- It does not work in a password field, or while another app has secure input on (a terminal with Secure Keyboard Entry, for example): macOS may then not say which keys are down. It does not work while **Sticky Keys** is on, because a tap then looks like a hold.
- Caps Lock is not a modifier here. A modifier you moved to another key in **System Settings > Keyboard > Modifier Keys** counts as what it became.
- Nothing is taken away: the page sees the modifier go down and up as before, and every key with it does what it did. The page may act on the modifier too, and cannot stop the line, so `priority` does not apply. Only Keyboard Lock keeps the modifier for the page.
- What Crescent does with a held modifier goes on beside it. Ctrl+Tab still shows your recent tabs until you let go of Ctrl, a click with Cmd or Shift still does what it does, and holding Cmd+Q still quits: the key or click ends the hold. But if you hold the modifier for 0.4 seconds first, its line runs, and then the key or click works too. Crescent shows no hints or numbers for a modifier held alone; a website may, and still does. Option held while Crescent *opens* is [safe mode](config-folder.md), and runs no line.
- **`hold:Alt` or `hold:Fn` is the better choice.** With `hold:Cmd`, `hold:Ctrl` or `hold:Shift`, holding the key for a moment before a click or a shortcut runs the line too. The Keybindings file tab says so beside such a line. macOS has its own use for Fn (the globe key): choose **Do Nothing** in **System Settings > Keyboard > Press globe key to** if you bind `hold:Fn`.
- With no `hold:` line, Crescent does not watch for any of this. With one, it watches which modifiers are down, and other keys, clicks and scrolls only during the 0.4 seconds. It keeps and logs no key.

**Buttons and swipes in the browser.** A side button works over a page, in an ordinary window; the command runs as the button comes up over the page it went down on. A button or swipe with a line does that and no longer goes back or forward; with `""` it does nothing; without a line it does what it did. Only a three-finger swipe on a trackpad counts. macOS gives Crescent one only when the system does not use it itself: in **System Settings > Trackpad > More Gestures**, "Swipe between pages" needs three fingers, and Mission Control and the full-screen app swipes need another number. `priority` does not apply to sequences, buttons or swipes: they never go to the page first.

**Notes.** `crescent config check` notes under `keybindings.toml` what a line takes over (`Mod+G no longer runs Find Next; it starts a sequence`, `replaces Back on that button`). Notes are not counted as warnings and do not show in **Settings > Advanced**. [The Keybindings file tab](#the-keybindings-file-tab) says the same things beside the lines.

### Mistakes

A wrong line (an unknown command, a key that cannot exist on this computer, a key the system keeps, the same key twice) is skipped on its own and every other line applies. For a key written twice in one section, the first valid line counts, and the other is listed. The problems are listed with their line numbers in `config-status.json`, and the first one in **Settings > Advanced**.

If the file cannot be read at all (a quote that is not closed, say), Crescent keeps the keys from the last version that could, and says which line is wrong. After a restart there are none of your own until the file is fixed. Crescent's default keys are never lost.

### The file and Settings > Shortcuts

Settings > Shortcuts shows what `keybindings.toml` and the defaults give, and changes made there are lines in the file. There is no second list somewhere else.

Each row shows the command's keys and where each comes from: **Default** (Crescent's own), **Preset** (your `preset` line) or **File** (a line of yours). Keys that Settings cannot record, such as Cmd+Q or `Fn` keys, still show when the file gives them.

- **Record a key** and it replaces the command's keys: one line for the new key, and a `""` line for each default or preset key it replaces. Other keys you had written for that command are removed. Who gets the key first is written on the same line, as `{ command = "…", priority = "…" }`, when you choose it.
- **A key that is in use** is refused, whether a default, the preset or your file gives it, however your file spells it (`Mod+J`, `Cmd+J`). A default key your file turned off is free.
- **Lines of a sequence or another [trigger](#more-ways-to-trigger)** show in the command's row (`⌘G A · File`, `Hold Option · File`), and are never written or removed by Settings. It refuses to record the first key of a sequence, or to set that key's priority.
- **Reset This Shortcut** gives the command its default and preset keys on this computer. It removes the lines of your own section that bind the command, and the `""` lines for its default and preset keys. It **never changes `[all]`**: where a line there would still change the command, it adds a line to your section that says otherwise (`""` for a key that `[all]` adds to the command), so other computers sharing the file keep theirs. If a line of yours gave one of its default keys to another command, that line stays and Settings says so.
- **Reset All Shortcuts** does that for every command. Lines for your own commands (`user.`) and `preset` stay.

Settings writes only into this computer's own section (`[macos]`, `[linux]` or `[windows]`), using `Mod` for Cmd on macOS and Ctrl elsewhere. It never changes `[all]`, a line that binds another command, or a line Crescent skips as a mistake. A change in Settings also never gives another command a key: if removing a line would hand its key to one (through `[all]`, or through a second spelling of the key that Crescent was skipping, such as `cmd+j` below `Mod+J`), the line stays and says `""` instead. (A default key goes back to the command it belongs to.) A line you wrote in your own section for the same key is changed where it stands. Your other lines and your comments stay as they are; a comment at the end of a removed line stays on a line of its own. The version before the change is saved as `keybindings.toml.bak`, and the new file keeps the old one's permissions.

#### The Keybindings file tab

**Settings > Shortcuts > Keybindings file** shows the file itself. Under each line that does something, a few words say what it does on this computer:

| The note | What it means |
| --- | --- |
| `adds a key for Find in Page` | The key did nothing before. A held modifier says `adds a held key for …`, and for Cmd, Ctrl and Shift also that `hold:Alt` or `hold:Fn` is the better choice. |
| `was Downloads` | The key was Downloads by default (your preset counted in). |
| `the same as the default` | The line changes nothing. |
| `line 31 in [macos] wins` | Another line, or a choice saved in Settings, decides. |
| `not used on this Mac` | The line is in the section of another system. |
| a sentence with a warning sign | The line is skipped, or has a mistake, and why. What starts with `on macOS:` (or another system) is wrong there and not here. |

- A bar marks a line that changes a default, and a sign marks a warning. **Only changes** hides every other line.
- The tab only shows the file. **Open in Editor** opens it in the app your system uses for `.toml` files, **Show in Folder** shows where it is, and **Open Config Folder** is there while you have no file yet. If the name leads to a folder or to something the system would start as a program, Open in Editor refuses. On Windows it also refuses a link: open the file it leads to yourself.
- Save the file in your editor and the tab follows, and stays at the line you were reading. A file with a mistake that stops it from being read is shown too, with the reason at the line; the keys of the last version that could be read stay.
- It shows the first 2,000 lines, and the first 400 bytes of a line. Control characters, and the marks that turn the reading direction round, show as spaces.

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
