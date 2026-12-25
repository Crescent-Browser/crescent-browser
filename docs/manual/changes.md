<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Changes to your config files, and undo

Crescent keeps the older versions of the text files in your [config folder](config-folder.md). So you can see what changed, and take a change back: your own, Settings', or one that a coding agent made.

It is at **Settings > Advanced > Changes**, on macOS and Linux. Windows does not have it yet.

## The list

The newest changes are first, by day. Each line has the time, the files and who made the change:

| It says | It was |
| --- | --- |
| a file edit | somebody saved the file: you in an editor, a script, a coding agent |
| while Crescent was closed | the file was another one when Crescent started again |
| Settings | you changed something in Crescent |
| sync | [theme sync](themes.md#sync-your-themes) or [your synced customizations](sync-customizations.md) brought it |
| shared file | you added something from a [shared file](share-setup.md) |
| approval | you approved [code from elsewhere](code-from-elsewhere.md) |
| update | a new version of Crescent changed a file, as [Updates](config-folder.md#updates) says |
| undo | you took a change back |

**Crescent cannot tell your editor from an agent's.** Both are "a file edit".

Several files that were saved together are one change. If you save a file twice in the same moment, only the last text is kept.

**Show…** opens a change with the lines that are new and the lines that are gone. Characters that show nothing, or that turn the direction of the text, are written out as codes. A long list is cut, and it says so.

## Taking a change back

There are two ways, both in the window that **Show…** opens:

* **Undo this change…** puts back the files of this one change. A file is left as it is, and named, when what is there now differs from what this change wrote.
* **Go back to before this…** puts back every file as it was just before this change. So it takes back everything that came after it too.

Both show first what would be done, file by file. Nothing happens until you press **Undo** or **Go back**. If a file changes while you read, that file is left. If you change what a command does (`commands.jsonc`) while you read, nothing more is done: open the change again. The same goes when you used **Forget history…** meanwhile, or when the history cannot be written any more.

**Files that can run something** come at the end of the list, under a line of their own: hooks, scripts, a SuperBoost's script, and files that name a program. Read them before you agree. Such a file is always shown whole, as it would be after the undo, with the changed lines marked. A tab is shown as an arrow, and an arrow of the file itself as `\u{2192}`. If the file is too long for that, it is left as it is.

Afterwards a window says for each file what was done, and where the file is that was there before: in [`config-backups/`](config-folder.md#config-backups-and-sync-marker) in your config folder. Nothing is deleted. The undo is a change in the list itself, so you can take it back too. If the file has something that [syncs](sync-customizations.md), the undo goes to your other computers, as an edit does. If it could not be written into the list, the window says so first.

**An undo switches nothing on.** Crescent treats the files as if you had edited them:

* A SuperBoost's script runs only when it is, byte for byte, the one you turned on. If it was another one in the meantime, turn it on again.
* A hook or a script that comes back does not run until you allow it (`chmod +x`). One that is there and may run keeps that right, as with any edit.
* Programs of `commands.jsonc` still need [**Run my programs**](programs.md).

### What an undo leaves out

* **Mods.** The list says that a mod changed. Its files are not kept.
* A file whose older version was not kept. It says why.
* A file below a folder that is a link.
* What is over 200 files at once. The window names the first of them; take the change back again for the rest.
* Tabs, pins, folders and Spaces. Closed tabs are in the [Archive](archive.md).
* What a program did outside the config folder.

## What is kept, and where

The versions are in Crescent's own data folder, in `config-history`. Only your user account can read them. They are on this computer only: nothing of them is synced or sent.

* Crescent keeps changes for 90 days. The newest 20 stay longer. If all versions together get larger than 64 MiB, the oldest go first.
* It keeps the config files, their copies in `local/`, and the text files in `themes/`, `themed/`, `modes/`, `pages/`, `superboosts/`, `hooks/` and `scripts/`.
* It does not keep files over 512 KiB, files that are not text, and links. The change names them.
* In [safe mode](config-folder.md#safe-mode) nothing is recorded. The next ordinary start finds what changed.
* A private window adds nothing.

### Passwords and keys

A file that looks like it holds a password, a token or a key is named, and nothing of its text is kept. A file whose name looks like one is left out, and the page says how many were.

**Crescent knows the shapes of such texts, and not their meaning.** A password that looks like an ordinary word, in a line that does not say it is one, is kept like any other text. Keep [secrets](secrets.md) out of the config files, and use **Forget history…** when one got in.

### Forget history…

It removes every kept version, after a question, and begins again with the files as they are now. If the secret is still in a file, take it out of the file first. Your files stay, and so do the copies in `config-backups/`: look there too. Until it is done, no window shows the list.

If something could not be removed, the page says so, and Crescent tries again at the next start.

## When it does not record

The page says "Changes are not being recorded" and why: the disk is full, say. Your config files work as always. If the list itself was damaged, Crescent puts it aside, begins a new one and says so once.

Only one program can work on the list. So `crescent config restore`, which puts back one file in a terminal, works while Crescent is closed. If you start Crescent at that moment, it waits a little and tries again. What you changed meanwhile is then in the list as well.

If Crescent's data folder is replaced by another one while Crescent runs, nothing is recorded until you start Crescent again.

If Crescent's data folder is inside your config folder, nothing is recorded: Crescent keeps the list out of that folder.
