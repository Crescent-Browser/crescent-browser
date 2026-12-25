<!-- Copyright 2026 Crescent Authors. MIT License. -->
# menus.toml

`menus.toml` changes how Crescent's commands read in the command bar (Cmd+T) and in Settings > Shortcuts. It renames a command, hides it, or makes groups of your own with the commands the person picks. It is TOML, and every table is called `menu.<id>`. The id is the table's path, written without quotes: `[menu.work.ci]` is the id `work.ci`.

The macOS menu bar at the top of the screen keeps Crescent's own names. A new title shows only in the command bar and in Settings > Shortcuts, where it reads "Done · Archive Tab". Do not tell the person that `menus.toml` renames a menu bar item.

```toml
# menus.toml
[menu.tab.archive]
title = "Done"
aliases = ["fin"]

[menu.site.toggle_blocking]
hidden = true

[menu.work]
title = "Work"
aliases = ["w"]

[menu.work.board]
command = "user.board"
order = 10

[menu.work.ci]
title = "CI"

[menu.work.ci.standup]
command = "user.standup"
title = "Standup notes"
```

## Three kinds of table

| Kind | How you know it | Keys |
| --- | --- | --- |
| Override | The id is a command's id (`tab.archive`, as Settings > Shortcuts and `docs/manual/keybindings.md` list them), an action's id (`split.add_left`) or an entry's id in `commands.jsonc` (`user.board`). | `title`, `hidden`, `aliases` |
| Row | It has `command`: a command's id or an entry's id. A row is one more place for the command. | `command`, `title`, `hidden`, `aliases`, `order` |
| Group | It has no `command` and is not an override. It needs a `title`. In the command bar it is one row, "Work ›". | `title`, `hidden`, `aliases`, `order` |

* `title` is 1 to 200 bytes on one line. A row without one shows the command's own name.
* `hidden = true` takes the command out of the command bar's search, out of `@actions` and out of every list, and a row that names it is not shown either (`crescent config check` warns: "names tab.archive, which is hidden; the row is not shown"). Its keys still work, and a `steps` entry in `commands.jsonc` may name it, and the step runs. A hidden entry of `commands.jsonc` is still found by its alias and a space: `doc ` finds a hidden search entry with the alias `doc`, and a key bound to it types exactly that (never its title: an entry with no alias has no word to type). The entry a key was bound to is the first row and is selected while the first word in the field is still the word the key typed, ahead of an action or a page that has the same name. In `local/menus.toml` an empty `[menu.tab.archive]` changes nothing. In a group, `hidden` leaves the group or the row out.
* `aliases` is up to 3 words, one word each, the rule of `commands.jsonc`. Typing the old name of a renamed command still finds it.
* `order` is a whole number, lower first, 0 if left out. Tables with the same number keep the file's order.

## What the person sees

Typing `@actions` lists the groups first. Return or Tab on a group goes in, and typing a group's alias and Tab does the same. Backspace in an empty field goes up one level. Escape leaves the menu. An empty group says "Nothing in this menu yet". A row shows only when the ordinary lists of that bar would offer its command here and now. Typing filters a group and keeps its order; the old name of a renamed command still finds its row. A row for a search entry says "type what to search".

## Rules to keep

1. The first part of every command id (`tab`, `space`, `split`, `site`, …) and the words `user` and `crescent` belong to Crescent. Under them only an override is allowed. `[menu.tab.done]` is refused ("tab.done is not a command; a group of your own cannot be called tab"). Do not make a group with such a name.
2. Write the id without quotes. `[menu."work.ci"]` is refused.
3. A plain key (`title = "Work"`) is a field and a table (`[menu.work.title]`) is a table inside `work`: the type decides, never the name. Do not write a table where a field belongs, and do not give a group a child called `title`. `[menu.user.jira]` and `[menu.user.jira.board]` are two tables, each its own.
4. A row's `command` must be a command's id, or an entry that is in `commands.jsonc`. A row that names a `provider` is kept and left out of the bar, and the check says so: a provider runs only after its alias. A `[menu.…]` table may still rename, hide or give an alias to a provider entry.
5. At most 500 tables, 4 levels (`menu.a.b.c.d`) and 20 warnings. An id is at most 48 bytes.
6. A table that is wrong is ignored on its own, with one warning ("menu.work: needs a title"), and so is everything under it. Every other table still applies. A mistake in the writing of the file itself (a bracket that is not closed) makes the whole file unreadable until it is fixed, and Crescent keeps the last menus that read cleanly.
7. `local/menus.toml` holds menus for this computer only: a table there replaces the shared table with the same id as a whole, and the tables under it stay. With the same `order`, the tables the local file writes come after the shared ones it leaves alone. The browser and `crescent config check` both read it.
8. While the person has **Sync my customizations** on (Settings > Account), a table you change here changes on their other computers too, and one you take out is asked about first. A table that names a program stays on this computer. A row that came from another computer and names a command that starts a program does nothing here, and says so in its title. Do not edit such a table only to make it run: ask the person first. Put what is for this computer alone in `local/menus.toml`, which never syncs.
9. No page of Settings edits `menus.toml`. While the person syncs their customizations, Crescent writes in it what their other computers send, so read it again before you edit it. In safe mode the browser does not read it, but `crescent config check` always reads the folder, with or without `CRESCENT_SAFE_MODE`, so use it to look for a problem in the file.

Give the person the way back: the backup's name, as for every file.

The full manual page is the "Your own menus" section of `docs/manual/commands.md` in Crescent's source.
