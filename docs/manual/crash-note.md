<!-- Copyright 2026 Crescent Authors. MIT License. -->
# When Crescent stops unexpectedly

After a crash, or when Crescent was stopped from outside, the next start shows a bubble: "Crescent didn't shut down correctly". **Restore** opens your tabs again. **Crash note…** beside it shows what Crescent knows about the stop, as text. The bubble stays open, so you can press **Restore** afterwards.

The same note is at **Settings > Advanced > Crash note…**, at any time, also in safe mode.

## What you can do with it

* **Copy** puts the text on the clipboard.
* **Save…** writes it to a file you choose. On macOS and Linux only you can read that file.
* **Show crash files** opens the folder with the crash files.

**Crescent sends nothing.** You decide who gets the note: a friend, a coding agent, an issue you write yourself.

```text
Crescent stopped unexpectedly. A session is still to be restored.
Version 0.2.0 (build 9), Chromium 160.0.8171.0, macOS 27.0, arm64
Crash files: 23 Dec 09:14, 23 Dec 09:02. Early stops in a row: 2. Safe mode: off.
Config problems: rules.toml line 12, column 3.
On: 2 mods, 3 SuperBoosts, 1 hook. Run my programs: on.
Changed before it:
  23 Dec 08:55  a file edit  rules.toml, 1 SuperBoost
  22 Dec 18:40  Settings  settings.toml
System report, if there is one: in ~/Library/Logs/DiagnosticReports
Crash files are in: ~/Library/Application Support/Crescent/Crashpad
A crash file holds parts of Crescent's memory: addresses, text, maybe passwords.
Do not send one to anybody you would not show those.
To let an agent look: the skill crescent-diagnose-crash says how.
```

## How to read it

* **The first line** is about the last time that Crescent ran. It is "not known" when there was none before, or when its record is lost. **A session is still to be restored** means that the bubble has no answer yet. It can be about an earlier stop.
* **Crash files** are the times when one was written, the newest first. A tab that crashed alone has one too, and the note cannot tell which it was. If none is found, Crescent may have been stopped from outside: a forced quit, or the computer going off. **The list is not complete** means that there may be more: Crescent could not look at all of them.
* **Early stops in a row** counts the starts that ended within a minute. After two, the next start is in [safe mode](config-folder.md#safe-mode). A copy started with `--user-data-dir` is not counted, and Windows has no count.
* **Config problems** gives the file, the line and the column. **Settings > Advanced > Config folder** has the message.
* **On** is what is on at the moment you open the note: mods, SuperBoosts and hooks, each as a number. Safe mode loads none of them, so it says "not known" there. Mods are also "not known" while Crescent still reads them.
* **Changed before it** is what changed in the config folder before this start, the newest first and at most ten: when, who made the change and which files. It comes from the [history of your config files](changes.md). It is there in safe mode too. It is "not known" on Windows, and when Crescent keeps no history or cannot read it.
* **Not known** anywhere means that Crescent could not find out. On Linux and Windows that is always so for Crescent's own version and build. The note opens all the same.

## What is never in it

Addresses, page titles, the names of your Profiles, Spaces, SuperBoosts and mods, the names of files that you chose yourself, the text of your config files and of their error messages, your user name and the path of your home folder. Read the note before you give it away all the same.

**The note has the times of the crash files and the names of two folders.** It names no single file. Crescent opens no crash file, and copies none. On macOS the system writes its own report of a crash, as text, in the folder the note names. Crescent does not look into that folder, so it does not know whether there is one.

## Finding the cause

1. Start in [safe mode](config-folder.md#safe-mode). If Crescent stays open there, the cause is something in your config folder.
2. Turn your mods off, one after the other. Then undo what changed last, in [**Settings > Advanced > Changes**](changes.md). It says what changed and when.
3. If you work with a coding agent, `crescent skills install` gives it the skill `crescent-diagnose-crash`. Give it the note. It asks before it opens a report, and drafts an issue that you read and send yourself.
