<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Secrets

A secret is a value that should not stand in a file: a token, a password, a private calendar address. You give it a name in Crescent, and your config files hold only the name.

## Set one

**Settings > Advanced > Secrets** lists your secrets, says which entries use each one, and lists the names that your files ask for and that are not set yet. **Add**, **Replace** and **Remove** are there and nowhere else. No file, script, mod, page or `crescent` command can set, read or list one.

* A name has only `A-Z`, `0-9` and `_`, does not start with a digit, and is at most 64 long.
* A value is one line of at most 4,096 bytes. At most 100 secrets are kept.
* A value is never shown again. If you forget it, replace it.
* If another window replaced or removed a secret while your question was open, nothing is done, and Settings says that it was changed meanwhile.
* There is one list for the whole browser, not one for each Profile. Guest and Private windows do not show it.

## Use one

**A page's calendar.** The whole address is the secret:

```toml
# pages/morning/page.toml
title = "Morning"

[[section]]
id = "today"
kind = "calendar"
ics = "{secret:WORK_CALENDAR}"
```

The page asks you to allow "the address in your secret WORK_CALENDAR". It is never told the address, and an error does not name it or its site. A redirect is followed only on the same site (the same scheme, name and port), so that no other site learns the address.

Some calendars repeat their own address in an event. A title that does is shown as "(not shown: it repeats the calendar's secret address)", and a place is left out. An event's description and link are never shown. Crescent looks for the whole address after the site's name. It does not know a part of it, such as the key alone.

If you replace the secret with an address on another site, the page does not ask you again: you allowed the secret, whatever it holds.

**A program of yours.** `secrets` names what one entry's program gets:

```toml
# live-folders.toml
[live.review]
name = "To review"
space = "Work"
run = ["scripts/prs-to-review"]
secrets = ["GIT_TOKEN"]
```

That program's run finds the value in its environment as `CRESCENT_SECRET_GIT_TOKEN`. No other run does. `secrets` works on a command that has a `run`, a `run` step or a `provider`, on a Live Folder, and on a page's `script` section (or a `quotes` section filled by a script). At most 16 names. For a command with `steps`, each program of the entry gets them. A [widget](widgets.md) with `exec` may name them too.

If a name is not set, the program does not start, and the entry says which name is missing. After you add it, a page and a widget try again at once. A Live Folder tries again at its next turn, or when you choose **Refresh Now** in its menu.

**When you replace or remove one**, what has already started keeps the value it was given: a program that runs, a request that is on its way. What starts after that gets the new value. A provider's program that runs is stopped and asked again, and the rows it gave before are forgotten. Rows that the command bar shows at that moment stay until you type. A widget's program that names it runs again at once, and the line stays until it answers.

**Nowhere else.** `{secret:NAME}` is refused in every other place: a command's `url`, `open` or arguments, a rule, a download rule. An address that opens in a tab would show it and stay in your history, and other programs can read a program's arguments. [Hooks](config-folder.md#hooks), mods, SuperBoosts and your coding agents get no secrets.

## What Crescent does with a value

It is kept in the browser's data folder, in `Crescent Secrets`, sealed with a key that your system's keychain protects. It is not in your config folder, a status file, a log of Crescent's, the undo history or sync. The names are not sealed.

What this does not protect against:

* **A program can print or send what it got.** Read a script before you give it a secret. What it prints is shown and kept like any other output.
* **Programs that it starts** get the same environment, unless it clears it.
* **Other programs under your account** can look at the environment of a running program.
* **The site's name.** Chromium's own network files may keep the name of a calendar's site, not the address. A network log that you start yourself (`chrome://net-export`) records whole addresses. A report of a crash of Chromium's network process, if you turned such reports on, may hold the start of the last address it asked for.
* On Linux, how well the key is protected depends on the desktop's keyring. Without one, Chromium uses a fixed key.

## When they cannot be read

"Your secrets are locked" means that the system did not give Crescent its key. Nothing is lost. Choose **Try again** and allow it.

"Your secrets cannot all be read" means that the file is damaged, or that this computer's key is another one now, for example because the data folder came from another computer. Crescent changes nothing by itself. Remove the secrets that do not work and add them again. If the list stays empty and nothing can be added, quit Crescent, move the folder `Crescent Secrets` out of the data folder, and start again.

Until then, everything that uses a secret says that your secrets cannot be read. It does not say that they are not set.

## A value left in a file

`crescent config check` warns about a line that looks like it holds a token, a key, a password or a signed address: "line 7 looks like it holds …". It never repeats the line. It is a guess: it knows common shapes only.

## Code from elsewhere

A script that came from elsewhere and asks for secrets lists their names before you approve it, and a name added later needs a new approval ([code from elsewhere](code-from-elsewhere.md)).

## Not yet

Secrets are not on Windows, where programs and pages do not run yet. The command-line tool has no command for them.
