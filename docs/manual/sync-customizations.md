<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Sync your customizations

Crescent can keep some settings of [`settings.toml`](config-folder.md#settingstoml), your [rules](rules.md), your [commands](commands.md), your [menus](commands.md#your-own-menus), the panels and widgets of your mods in [`layout.toml`](config-folder.md#layouttoml) and your [modes](modes.md) the same on your computers, through your personal Hub. When you change one in its file here, it changes in the file there. A command is different: the other computer asks you first.

It is off until you turn it on, on each computer: **Settings > Account > Sync my customizations**. Only that switch turns it on. There is no line for it in `settings.toml`, and no command, script, mod or shared file can press it.

It works on macOS and Linux. Windows does not have it yet. Your own themes have [a switch of their own](themes.md#sync-your-themes).

## What syncs

Every rule of `rules.toml`, every table of `menus.toml`, the commands of `commands.jsonc` that open an address or run Crescent's own commands, the panels and widgets of `layout.toml`, every mode in `modes/`, and nine settings. The settings are all about how Crescent looks:

| In `settings.toml` | What it is |
| --- | --- |
| `appearance.page_frame` | the margin around the page |
| `appearance.favorite_columns` | Favorites in a row |
| `appearance.dim_unloaded` | dimmed tabs that are not loaded |
| `appearance.tab_size`, `appearance.tab_spacing` | the size of tabs, and the room between them |
| `sidebar.side`, `sidebar.edge_reveal` | the side of the sidebar, and whether it opens from the window's edge |
| `peek.size`, `peek.dim` | the size of Peek, and how dark the page behind it gets |

Only what is written in the file syncs. A choice that you made in Settings and that is not in the file stays in its Profile.

**Nothing else leaves this computer this way.** Not your comments, the order in the file, the other settings, the files in `local/`, nor anything that names a program, a file or a folder. A setting that is not in the table does not sync, even if another computer sends one.

### Rules and menus

Each rule and each table of `menus.toml` goes by itself. A group and the entries in it are separate, so you can change one here and another there.

* **A new one is written at the end of the file there.** The order in the file is not synced. If it matters, give the rules or entries an `order`.
* **A rule that arrives works as if you had typed it.** It uses names of Spaces, folders and Profiles. If a name is not there on that computer, that part of the rule does nothing, as always.
* **A menu entry waits for its command.** One that names an entry of yours in `commands.jsonc`, such as `user.board`, arrives when the other computer has an entry with that id. If the command waits there too, add it, and the menu entry follows by itself.
* **What starts a program stays here.** A menu entry is not sent when its command runs a program or a script, opens a file or an app, or is a chain with such a step. A few of Crescent's own commands count too, such as the ones that turn a SuperBoost or a mode on or off.
* **What looks like a password or a key stays here**, for example an address with a token in it. The name of the table or of the mode counts too. This holds for every kind of entry on this page.
* **`local/rules.toml` and `local/menus.toml` never sync.** Use them for what is for one computer.

A menu entry that came from another computer starts no program here, whatever happens later. Say `user.board` opens a page when the entry arrives, and you then change `user.board` to run a script. The entry in the menu now says that it came from another computer and may not start a program, and Return on it does nothing. To use it, make it yours: change something in its table in `menus.toml`, such as its title. The command itself, its key and its alias work as before.

Another computer of yours can also give one of Crescent's commands another name, or hide it from the command bar. Settings lists those under the switch, so you can see who called it that.

### Commands

Each entry of `commands.jsonc` goes by itself, under its `id`.

**A command from another computer waits until you add it.** Until then it is not in the file here and does nothing: no key, alias or menu entry can start it. **Settings > Account** shows all of it: its title, the whole address or each step, where the text you type goes, the words it answers to and the sites it is for. Nothing is shortened, and a character that cannot be seen is shown as its number.

* **Add** writes it at the end of `commands.jsonc` here. It works at once.
* **Leave it out** writes nothing. Crescent does not ask again about this version of it. When the command changes on your other computer, it asks about the new one.
* **A changed command asks too.** The one you have goes on until you press **Change**. **Leave it as it is** keeps yours. That is for this computer only: your other computers keep theirs.
* **You see at most five at a time.** **Show the next ones** goes on to the next five, and you can leave the first ones open. There is no button that adds all of them.
* **A click counts once.** If the file cannot be written then, for example because it is read-only, nothing is added later by itself. The question comes back and says why.
* **A command that you removed everywhere goes here without a question**, if you did not change it here. If you did, Crescent asks.

If you changed a command here too, **Use this computer's** offers yours to your other computers. It waits there for a click, as every command does. If yours cannot be sent, for example because it holds the path of your home folder, you see **Leave it as it is** in its place. It is the same when your other computers removed the command: **Remove** takes it out here too.

If the file here already has the same command, there is nothing to ask.

**These commands sync:** one with `url`, one with `open` and a web address, and one with `steps` that only run Crescent's own commands, open web addresses and wait. With them go `title`, `aliases`, `sites` and `notify`. Everything else stays on this computer, and Settings says why:

* `run` and `provider`, a path in `open`, and `secrets` or `timeout`, in the entry or in one of its steps;
* a step that turns a mode, a SuperBoost or a script on or off, or that names another entry of `commands.jsonc`;
* an address whose site is not written in plain letters, and an alias with a dot, a slash or a colon, because it can pass for an address;
* the path of your home folder anywhere in the entry;
* an `id` of more than 56 characters, and an entry with a mistake.

**A word that is taken holds it back.** If an alias of the command is the word of a search engine here, or of another command, or of a menu entry for another command, the card says which word it is and there is no **Add**. A word that this command already answers to here, by its entry or by `menus.toml`, stays its own. Change the word on one of the two. Crescent has to know the search engines of every Profile for this, so it may ask you to open a window of each Profile first. **Add** then appears by itself.

**An entry of yours that runs a program is never replaced.** Say both computers have `user.docs`, and here it runs a script. Nothing arrives for it then, nothing is asked, and nothing is sent.

When you change a command by hand here, it is sent like everything else, and your other computers ask. When you press **Change**, the entry is written anew: a comment inside its braces goes, and every other line of the file stays.

`local/commands.jsonc` never syncs. If it has an entry with the same `id`, this computer uses that one, whatever is in `commands.jsonc`, and the card says so. When that entry has a mistake, neither is used, and the card says that. It counts for your menus too: a menu entry that names a command of that file can arrive here, and one whose command starts a program here is not sent.

### Panels and widgets

Each `[panel.<name>]` and each `[widget.<name>]` of `layout.toml` goes by itself.

* **Mods do not sync.** Only the place of a panel or a line does. On a computer without the mod nothing is shown, and it appears when you add the mod there.
* **`open_at_start` is up to each computer.** It is not sent, and a panel that changes here keeps the one it has here. If a panel is removed everywhere, its `open_at_start` goes with it.
* **A widget goes only with `source = "mod:..."` or `hidden = true`.** One with `exec` runs a program, so it stays here, and no other computer can send you one, change yours or take it out.
* **`local/layout.toml` never syncs.**

### Modes

Each file `modes/<name>.toml` goes as a whole: its title, settings, rules and widgets are one entry. The comments in the file here stay when it changes.

* **Which mode is on is up to each computer.** A mode that arrives does not turn itself on. A change of the mode that is on applies at once, as when you save its file. If you remove that mode everywhere, it turns off.
* **A mode with another setting stays here.** Only the nine settings of the table above may be in a mode that syncs. With any other one, for example `peek.shift_click`, the whole mode stays on this computer.
* **So does a mode with a line that Crescent does not read.** `crescent config check` names the line. Take it out, and the mode is sent.
* **The name is the mode.** If you rename the file, Crescent asks whether to remove the old name on your other computers, and sends the new one.
* **The order of the rules in a mode does not sync.** If two of its rules are for the same page, give them an `order`, or the other computer may apply the other one first.
* **A change of comments alone does not count.** If you remove a mode on one computer and only changed its comments on another, it goes there too. The text is in `config-backups/`.
* **Crescent reads 32 modes.** If you add a file at the very moment another mode arrives, there can be 33. Crescent then reads the first 32 and says so.
* **One file does not hold up the others.** A mode that cannot be read, or that is a link, waits alone. If the whole folder `modes/` is gone, Crescent takes no mode for removed: it says so in Settings and waits until the folder is back.

## How it goes

A change is sent when the file has been left alone for 10 seconds, and it arrives when the other computer next looks: every 30 seconds while the Hub answers. Only the value, the rule or the table changes there; of a mode, the parts that differ. The comments and everything else in the file stay. When a rule or a table goes, a comment right above it, or at the end of one of its lines, goes with it. The file as it was is in `config-backups/`.

* The file as it was is kept in [`config-backups/`](config-folder.md#config-backups-and-sync-marker). So is the file of a mode that was removed.
* The change is in [Changes](changes.md) as **sync**, and you can undo it there. An undo is an edit like any other, so it goes to your other computers too.
* If the computer stops in the middle of a change, a file whose name starts with `.crescent-tmp-` can stay in the folder. Do not delete it: it can be your last save. Crescent puts it back, or moves it to `config-backups/`, when sync runs next. If it is still there after that, look into it and keep what you need.
* If you save the file at the very moment that a change is written, nothing is lost. One save is in place, the other is in `config-backups/saves/`, and Settings says so. It lists the newest 20 there; older ones stay in the folder until you take them.
* Right before a change is sent, after it has heard from the Hub, Crescent looks at the file once more. If you edited or undid it since, it is not sent, and Crescent starts over with what the file says now.

## When Crescent asks

Crescent never decides by the time of a change. It asks in **Settings > Account**, and until you answer, nothing is written or sent for that setting, rule, table or mode. Settings, rules, menus, panels, widgets and modes each have their own questions, and each command has one of its own.

It never asks about something that stays on this computer: what starts a program, a mode with a setting that does not sync, or what looks like a secret. Whatever your other computers do with it, it stays here as it is, and Settings says why.

**It is different here and there.** You changed it on two computers, or it differed when you turned sync on. The question shows both versions.

* **Use the others'** changes it on this computer.
* **Use this computer's** changes it on your other computers.

Crescent also asks this about a group of `menus.toml` that another computer took out while something in it stays here, for example an entry that you changed. The group and what is in it are then one question.

**It is gone from the file here.** You took the line out, or deleted the file of a mode.

* **Remove on all computers** takes it out of the file everywhere. A setting is then what each Profile has, or the default.
* **Put them back** writes it into the file here again.

**One answer is for all that the question names.** All the rules that differ are one question, and all the rules that are gone are another. It is the same for settings, menus, panels, widgets and modes. You cannot answer for one rule and not for the next. To do that, edit the file yourself first, so that the rule is the same on both computers.

**A long question is cut short.** It shows the first ten with what they say, then the names of up to forty more, and then only how many are left. A long text is cut and ends with “…”. Where a table differs, it shows at most three of the lines that differ. Your answer still holds for all of them, also for what is not shown. To read everything before you answer:

* The names of all are in `config-status.json`, under `entrySync`, in `differs` and `gone` ([Messages](#messages)).
* What this computer has is in its own file, such as `rules.toml`. What the others have is in the same file on the other computer.

Commands are not cut like this: each one has its own card, which shows all of it.

An answer is for exactly the versions that the question was made from. If one of them changes before you press the button, nothing happens and Crescent asks again. A question is answered once: with Settings open in two windows, the first press counts.

Crescent also asks about everything that differs, and about everything that your other computers have and the file here lacks, after you put back an older copy of your config folder or put another folder in its place, and when it lost its own notes. The first time you turn sync on it does not ask about what is missing here: it writes it into the file. Commands always wait.

## Copying Crescent to another computer

If you copy Crescent's data folder to another computer, the switch goes with it, as every setting does. That computer still syncs nothing until you connect it to your Hub yourself.

## Turning it off

Nothing is written on this computer from then on, and no new change is sent, not even one that was being prepared at that moment. What was already sent stays on your other computers.

One thing can still go out. A change that Crescent had already put in its queue for the Hub, for example because the Hub could not be reached, stays in the queue with your tabs and pins, and is sent with them. Turning the switch off does not take it back. Settings names each such setting until it has gone. If you do not want it on your other computers, change it back there after it arrives, or turn the switch on again and undo it here.

It also stands still in [safe mode](config-folder.md), while your Hub is being moved to another computer, and when another account's Hub is in use. See [Which account this folder syncs with](config-folder.md#which-account-this-folder-syncs-with).

## Messages

| Settings says | What it means |
| --- | --- |
| Settings: 7 synced, 1 waiting | how many of the nine are in the file and the same everywhere. Rules, Commands, Menus, Panels, Widgets and Modes have a line of their own. A command that you have not added yet is one that waits. `not synced` counts those that wait for nothing: each has a line that says why, for example a command that starts a program, or one that you left out |
| Waits until your Hub can be reached. | it is sent later, by itself |
| A change was being written in the config folder that had this name before … | Crescent was stopped while it wrote, and since then another folder has taken the place of that one. Put the first one back. If it is gone for good, quit Crescent and delete `Crescent Entry Sync.json` in Crescent's data folder: Crescent then asks about everything that differs |
| Has a mistake, so it is not sent. | Crescent cannot read the value; `crescent config check` says why |
| Names a program on this computer. | the command, or the command of the menu entry, starts a program, so the entry stays here |
| Taken out on your other computers. It names a program on this computer … | your other computers do not take out what starts a program here; take it out of `menus.toml` yourself if you do not want it |
| Looks like it holds a secret. | take the secret out, and it is sent. If it is in the name of the table, Settings shows only its first characters: `ghp_…` |
| Names a command that is not on this computer. | add the entry to `commands.jsonc` here, or correct the name. For a step, it is a name that is no command of Crescent |
| The group it is in is missing, or is held back itself. | it follows when its group is there |
| Past the most entries that Crescent reads from this file. | 200 rules, 200 commands (`commands.jsonc` and `local/commands.jsonc` together), or 500 tables in `menus.toml`; for panels and widgets, the limits of `layout.toml` |
| Past the most modes that Crescent reads. | 32; remove one, and it follows |
| Holds something that stays on this computer. | a widget with `exec`, a mode with a setting that does not sync, or a command with a step that turns something on that can run a program |
| Left out on this computer. … | you pressed **Leave it out** or **Leave it as it is**. To have the command after all, write it into `commands.jsonc` yourself; if it says the same as on your other computers, both are in step |
| Commands 1 to 5 of the 7 that wait. | **Show the next ones** shows the others |
| The file it goes into is read-only. | make `commands.jsonc` writable, then press the button again |
| Its file was changed in the same moment. | nothing was written; look at the question once more and press again |
| A copy of its file could not be kept, so nothing was changed. | Crescent keeps the old file in `config-backups/` first; press again when that folder can be written |
| Its file could not be written. | nothing was added; press again when the disk has room |
| Both read the same. They are only written in another way. | for example an alias in capital letters. Both do the same, so either answer is right |
| It answers to `gh`, which is the word of a search engine here … | the command cannot be added while the word is taken. Change the word there or here |
| Its name is too long to sync. | give the command an `id` of at most 56 characters |
| Runs another of your commands … | a step names an entry of `commands.jsonc`. Write what that entry does as steps of this one |
| Opens a site whose name is not in plain letters … | write the address with the `xn--` name of the site, if you want it to sync |
| Answers to a word with a dot, a slash or a colon … | such a word can pass for an address; take it out of `aliases` |
| Holds the path of your home folder … | the other computer has another home folder; the entry is for this one |
| Crescent could not find out where your home folder is … | no command leaves this computer until it can. Commands from your other computers can still be added |
| Another panel in layout.toml is for the same mod. | a mod has one panel; remove one of the two tables |
| Its file is a link, or not a file of your own. | put the mode's file itself into `modes/`. Sync does not write through a link |
| The name of its file has capital letters. … | name it `focus.toml`, not `Focus.toml` |
| There is no modes folder in your config folder any more … | put the folder back. If the modes are gone for good, make an empty folder `modes`, and Crescent asks about each |
| No group any more on your other computers, but entries in it are still here. | the group was removed there, or its table became an entry. Move the entries out of it in `menus.toml`, or remove them. Then it changes here too, by itself |
| From your other computers: tab.archive is called “Done” | another computer renamed or hid this command; change it in `menus.toml` |
| Your other computer's version needs a newer Crescent. | update Crescent here |
| This Crescent cannot use your other computer's version. | the value is one that the file here cannot have. Change it on the other computer |
| Written in a way Crescent does not change. | for example a whole section on one line in braces; write it as in the example file |
| You have reached the limit for synced customizations. | take some out on all computers |
| Your library is full, so this was not synced. | remove something large that syncs, and it goes |

`config-status.json` in Crescent's data folder has the same under `entrySync`: each setting, rule (`rule.figma`), command (`cmd.user.docs`), table (`menu.work.ci`), panel (`panel.notes`), widget (`widget.timer`) and mode (`mode.focus`) with `synced` and, where there is one, a `reason` and a `message`; the names that are asked about in `differs` and `gone`, and in `arrived` the commands that wait until you add or leave them; and `problem`. It has no values.
