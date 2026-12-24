---
name: crescent-diagnose-crash
description: "Find out why the person's installed Crescent Browser stopped, from the crash note they give you: read the note, compare it with the config folder, try safe mode, put back one file at a time, and draft an issue that the person reads and sends themselves. Never opens a crash file on its own and never sends anything. Triggers: Crescent crashed, why did Crescent stop, Crescent closes by itself, Crescent does not start, Crescent crash note, diagnose a Crescent crash, report a Crescent bug, what broke my Crescent."
---
<!-- Copyright 2026 Crescent Authors. MIT License. -->

# Find out why Crescent stopped

The person has a **crash note**: a short text that Crescent makes, and sends to nobody. You read it, look for the cause in the config folder, and tell them what you found. The rules of the `crescent` skill apply: change only files in the config folder, back a file up before you change it, and ask before deleting anything.

## Hard rules

1. **Send nothing.** Not the note, not a file, not an issue. No command here sends, and you use none that does (`gh`, `curl`, a mail program, an upload). You write a draft; the person sends it.
2. **Never open, read, copy or list a crash file** (`.dmp`, in the folder the note names) unless the person tells you to, after you told them this: it holds parts of Crescent's memory, so it can hold addresses, text they typed and passwords, and what you read goes to whoever runs you.
3. **Ask before you open the system report** (on macOS, in `~/Library/Logs/DiagnosticReports`). It is text, and it has the names of folders and of the computer's libraries in it. Other apps' reports are in the same folder: open only the one the person agreed to.
4. **Do not close or restart Crescent yourself.** Ask the person: they may have work open.

## 1. Read the note

No note yet? Ask for it: the button **Crash note…** in the bubble that says Crescent didn't shut down correctly, or **Settings > Advanced > Crash note…**, then **Copy**.

* **The first line** is about the last run. **"A session is still to be restored"** can be about an earlier stop.
* **"No crash files found"**: Crescent may not have crashed. A forced quit, a full disk, no memory left or the computer going off look the same. Ask what the person was doing.
* **Crash files** gives times, for every part of Crescent. A tab that crashed alone is in the list too, and the note cannot tell which it was. A time close to the stop is the one that counts. After **"The list is not complete"**, do not conclude anything from a file that is missing.
* **Early stops in a row**: Crescent stopped within its first minute that many times. Two or more point at something that is loaded at the start: a mod, a SuperBoost, a config file. `not known` is normal for a copy started with `--user-data-dir`.
* **Config problems** names a file and a line. A mistake in a file does not stop Crescent, but it says what was edited last.
* **On** counts the mods, SuperBoosts and hooks, and names none. `crescent mods list` names the mods and says which are on, while Crescent runs. A mod is somebody's own code, so look at the mods first.
* **Changed before it** lists what changed in the config folder before this start, the newest first: when, how (`a file edit`, `Settings`, `while Crescent was closed`, `sync`, `approval`, `update`, `undo`) and which files. Crescent cannot tell the person's editor from an agent's: both are `a file edit`. It is `not known` on Windows, and where no history is kept.
* **`not known`** anywhere means that Crescent could not read that fact. Do not guess it.

## 2. Look at the config folder

```sh
crescent config check
```

It reads the folder as it is now, also when Crescent is in safe mode. Then see what changed before the stop, and what one of those changes did:

```sh
crescent config history --days 7
crescent config diff 12
```

A file under "Not recorded yet" was changed after the last record. The person sees the same list in **Settings > Advanced > Changes** (macOS and Linux). If there is no history, use the files' own times and the `.bak` copies beside them. Ask the person what they, or an agent, changed.

## 3. Try safe mode

Safe mode starts Crescent without the config folder, and changes nothing in it. Ask the person to quit Crescent, and to hold the Option key while it opens (macOS), or to start it with `--crescent-safe-mode`.

* **It still stops:** the config folder is not the cause. Go to step 5.
* **It stays open:** something in the folder is. Go to step 4.

## 4. Put back one thing at a time

One change, one start, one answer. Two changes at once tell you nothing.

1. Begin with what changed last, then what the note says is on: ask the person to turn the mods off in **Settings > Mods**, one after the other. If Crescent stops before they can, ask whether you may move the folder `mods/<id>` out of the config folder, and put it back afterwards.
2. For a file, copy it first (`cp rules.toml rules.toml.$(date +%s).bak`), then put back the older copy, or take out the part that is new. With a history and Crescent closed, `crescent config restore rules.toml --before 12` does both: it keeps the file that was there and prints its place. It refuses while Crescent is open, also in safe mode: then the person puts the file back in **Settings > Advanced > Changes**, or you edit it with the old text from `crescent config diff 12`. It never writes code: a hook or a script goes back in Settings only. Tell the person which file it is.
3. Ask them to start Crescent normally (**Restart Normally** in the safe mode dialog does that) and to do again what they did when it stopped.
4. When it stops again, put that file back as it was and go to the next one. When it does not, you have the cause: say which file and which part.

Leave everything else as you found it. Do not touch Crescent's data folder, its preferences or the app.

## 5. Draft an issue, as text

When the cause is Crescent itself, or stays unknown, write a draft in the conversation:

* what happened, and what the person was doing, in their words
* the steps that make it happen again, if there are any
* what you tried, and what came of it
* the crash note, whole

Leave out addresses, titles, names, paths and anything from a config file that the person has not agreed to. Leave out the crash file and the system report: name them, and do not attach them.

**Show the person the whole draft and ask them to read it. They send it themselves, word for word as they approved it.** Do not open the page of an issue with the text filled in, and do not offer to send it for them.
