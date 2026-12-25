<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Share your setup

You can put themes, SuperBoosts, mods, commands and keys of yours in one file and give it to somebody. They look at what is in it, tick what they want, and add it to theirs. The file ends in `.crescent-bundle`. It is plain text (JSON), so anybody can read it.

**Crescent sends nothing.** It writes a file, and you give it to whomever you like.

Both buttons are in **Settings > Advanced**, under **Share your setup**. They are the only way: no link, no download, no drop on a window and no `crescent` command opens such a file. macOS and Linux only for now.

## Make a file

1. Press **Share my setup…**. The window lists what you have. Nothing is ticked.
2. **Show** opens the text of a file. Look at it before you tick the item. A line that begins with **Look at this** says what you may not want to give away, such as your login name.
3. Tick what you want to share. Below the list you see how many things are in the file and how large it is.
4. **Save…** asks where. Only you can read the new file; its rights are yours to change. A file with that name is replaced only when you said so, and only while it is still the one that you saw. A link is not replaced. If a program saves the old file at that very moment, that save is kept beside the new file, and the window says under which name.

**These stay here** lists what cannot leave, and why. These never do:

* `settings.toml`, and everything in `local/`;
* an item with something in it that looks like a password or a token;
* an item with the path of your home folder in it;
* a command that starts a program, and a key for one;
* keys under `[macos]`, `[linux]` and `[windows]`. Only keys under `[all]` that work on all three can be shared;
* a file or a folder that is a link.

Crescent cannot find every secret. Read what you tick.

## Add from a file

1. Press **Open a shared file…** and choose the file.
2. The window shows what is in it, in groups. **Will be added** and **Code** have a box to tick. **Not added** says why for each, or that you have it already. Nothing is ticked.
3. Tick what you want, and press **Add**. The window then says for each what happened.

What you should know:

* **Nothing of yours is replaced.** When the name, the key or the word is taken, yours stays and the item is not added.
* **A theme** is added and not used. Choose it for a Profile in Settings > Profiles.
* **A SuperBoost** is added switched off. Turn it on when you have looked at it.
* **Mods, and SuperBoosts with a script** or with CSS that loads something from the network, are code. They [wait for your review](code-from-elsewhere.md) and do not run before you approve them.
* **Commands and keys** go into `commands.jsonc` and `keybindings.toml`. The rest of both files stays as it is, and a copy of the old file is kept in `config-backups/`. A command that starts a program is never added.
* **A key** is not added when you, or Settings, already said something about its command.
* A file is not signed. Crescent cannot tell who made it.

Crescent looks at your config folder again right before each write. If something changed since the window opened, that item is not written and the window says so. Open the file again to see how it is now.

You can close the window while it is adding. It goes on, and the line in Settings says how it ended.

## If something does not work

* **There is no Share your setup in Settings** on Windows. Crescent for Windows can neither make such a file nor add from one yet.
* **The buttons are off** in [safe mode](config-folder.md#safe-mode), and in a copy of Crescent that was started with its own `--user-data-dir` and uses your usual config folder. The line below them says which. They are not shown in a private or a Guest window.
* **"Nothing can be shared now"** means that Crescent could not find out where your home folder is, for example because the server that knows the accounts does not answer. It cannot look for the path in your files then. Try again later.
* **"… is in place, but the disk did not confirm that it is saved"** means that the item was added, and that a crash or a power cut now could take it back. Look whether it is still there when your computer has started again.
* **"… cannot be used"** means that the file is damaged, was changed by hand in a wrong way, is larger than 16 MB, has more than 200 items, or has more than 500 files in one theme or SuperBoost. Nothing of it is read then.
* **A command with an alias is refused, or a theme is, because something is not known.** Crescent must know the search words and themes of all your Profiles, so that nothing new gets in their way. The search words of a Profile are known only when it is open. Open a window of each Profile and try again.
* **A window names a folder called `.crescent-adding-…`** in `themes/` or `superboosts/`. Crescent stopped while it was adding something. It removes such a folder by itself when nothing but its own files is in it. This one has something else in it, or a file that was changed or cut short, so it stays. Look at it, and remove it yourself. Until then nothing in it is used.
* **A mistake in one of your config files** can stop commands and keys from being added. The reason names the file. See [When something is wrong](config-folder.md#when-something-is-wrong).
