<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Code that comes from elsewhere

A mod, a SuperBoost or a script can reach your computer from somewhere that is not you typing it: a folder someone sent you, a file from a friend, one day another computer. Crescent does not run any of it when it arrives. It waits, off, in a place Crescent never loads from, until you read it and press **Approve**.

This page is about that waiting place and that one button. Code you write yourself in your config folder is yours and needs no approval.

## Where it waits

Code from elsewhere waits in the folder `Crescent Sync/incoming/` inside Crescent's data folder (not in your config folder). Each item has a folder named for its kind and name, such as `mod.alex.pomodoro`, and below it one folder for each version, named by its hash. Next to each version is a small file that says where it came from.

* Files there can be read and written by you only, and none of them can be run.
* At most five versions of one item are kept, and 64 MiB in all. A version you approved is never the one that is dropped to make room.
* Nothing that loads or runs code looks there: not the mods, not the SuperBoosts, not your scripts and hooks, not the file watcher. They look in your config folder only.

A mod comes in with `crescent mods add <folder | https git address>`, and a newer version with `crescent mods update <id>` ([agents and mods](agents.md#adding-a-mod-from-a-folder-or-a-git-repository)). Both only put it here. There is no command yet for a SuperBoost or a script. Records from other computers and bundles come later. Hooks are not taken from elsewhere at all.

## Looking at it

**Settings > Mods**, under **Code from elsewhere**, lists what waits. **Review…** opens a window that says:

* what it is (a mod, a SuperBoost or a script), how many files, and how big;
* where it came from, in words, and that it is not signed;
* for a SuperBoost with a script, which sites the script runs inside;
* what it asks for, with anything new marked **New**;
* every file, with its size and what it is. A first version shows every file whole. A later version shows only what changed since the version you approved. A picture or a font is named with its size and kind, and only when its first bytes are what its name says. A file is never taken for data by its name alone: a file that the mod's manifest names as a script, a worker or a page is code whatever it is called, and anything that is not a known kind of data is shown in full as code.

Long text is shown in pieces, and a line that is cut between two pieces says "(this line goes on)", so the window never shows less than the file holds. You can select and copy the text. Anything that cannot be seen on a line, such as a space that does not show, is written out. Every kind of line end, including a lone carriage return and the two Unicode line separators, is shown as a line break, so code cannot hide after one. If a file changed only in its line endings, the window says so.

**Approve** works after half a second of the window being in front of you. The half second starts again when the window comes back to the front and when the button turns on. For a SuperBoost with a script, and for a script, it works only after you have scrolled to the end of the code.

Code that cannot be shown whole cannot be approved. If a file of code holds a NUL byte, is not valid UTF-8 text, or is too long for the window, or a piece of text could be cut by the window, the window says which file and why, and Approve stays off.

Approve is never the default button. The Return key does not press it. Click it with the pointer, tap it, or move the focus to it and press the space bar. A press counts only when the button saw it begin after the half second. A touch that is cancelled or turns into a scroll counts for nothing, and so does a press that was begun before the window went to the back. A press that no pointer or key made (a program asking a button to act for you, or the accessibility "press" action) does nothing.

**Not now** is the button that has the focus. It, the Esc key and closing the window all do the same: nothing changes. The version keeps waiting.

## What Approve does

Only your click does it. No command of the `crescent` tool, no script, no mod, no hook and no file in the config folder can approve anything.

* Exactly the files that were shown, byte for byte, are copied into your config folder: `mods/<name>/`, `superboosts/<site>/` or `scripts/<name>`.
* If something was already there, Crescent first keeps a copy of it in `config-backups/` (the same place edits keep theirs), then replaces it.
* Before anything in your config folder changes, a sealed note of what is about to happen is written in `Crescent Sync/code-trust`: which version, what was there, and the two random names the work will use. If it cannot be written or sealed (the Keychain did not give its key), nothing is copied.
* Then the files are put in place and read back from where they are. Only then is the approval recorded (which version, which counter, where from, and when) and the note removed. It is never synced and never in your config folder.
* If the files cannot be put in place, they are put back as they were and the note goes. A mod that was on is off then, and Crescent says so; it stays off until you turn it on.
* A mod that was turned on in a Profile starts off again when you approve a copy of it, even a copy identical to the one that was on.
* The approval is for the origin the window showed too. If the waiting version says another origin when you press, it is not approved and the window is shown again.
* **A mod stays off.** Approving copies it; you turn it on yourself in Settings. A SuperBoost's script and a script are as on as any file in your config folder, and a script still needs **Run my programs** ([Programs Crescent runs](programs.md)).
* **A mod stays off.** Approving copies it; you turn it on yourself in Settings. Approving a SuperBoost also turns its [Scripts switch](superboost.md#scripts) on, in the Profile you approved it in. A script of `scripts/` is as on as any file in your config folder, and still needs **Run my programs** ([Programs Crescent runs](programs.md)).

## After you edit it

An item you approved and then changed by hand, even by one letter, is yours from then on. The rules for your own code apply to it. A new version from elsewhere is shown to you again as a change against the version you approved.

## If something is wrong

* If Crescent cannot read its record of what you approved (the Keychain refused, or the file is damaged), it says so, puts nothing aside and approves nothing. It never takes an unreadable record for "never approved".
* If the note cannot be written, nothing is copied. If the files cannot be put in place, the old copy is as it was. Either way Crescent says so.
* If Crescent stopped in the middle of an approval, the next approval of that item, or opening this list in Settings, reads the note and finishes the job: when the new files are in place they are recorded as approved, and otherwise the old copy is put back and what was half done is removed. It acts on the names in the note and nothing else. A folder in your config folder whose name only looks like one of these (such as `.approving-draft`) is yours and is never touched. If the note cannot be acted on (someone changed the folder meanwhile), Crescent changes nothing, names the paths that need you, and a mod in that state stays off until Crescent finds the note settled.
* A review belongs to the Settings window that asked for it. If that window is closed before the review opens, the review is dropped and nothing changes. Reading and comparing a big version does not hold up the browser.
* The `Crescent Sync` folder, the config folder, and `mods/`, `superboosts/` and `scripts/` in it must be real folders. If one of them is a link, Crescent writes nothing through it and says so. (A config folder that a dotfile manager links in from elsewhere cannot take approvals; point Crescent at the real folder.)
* A Profile that is not open when you approve a mod keeps its own record of whether the mod is on, and decides at its first scan.
* If the `Crescent Sync` folder is moved away (the Hub does that when it moves to another computer), what waited is gone and what you approved is no longer recorded. The files in your config folder stay. Put the version back and approve it again.
