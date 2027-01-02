<!-- Copyright 2026 Crescent Authors. MIT License. -->
# The command line

`crescent` is a small program that comes inside Crescent. You type commands to it in a terminal, or write them in a script, and it asks the browser that is running to do things: list your tabs, open a page, read it, fill in a form, take a picture. You decide what a script may do, and you can stop it at any time.

This page is for someone who has never used it. The full reference, command by command, is in [The running browser](agents.md#the-running-browser). What `crescent` does with your files rather than with the running browser is in [Crescent and your coding agents](agents.md) and [Mods](mods.md).

## Where it is

On macOS the program is inside the app. Make a link to it in a folder of your own, and tell the terminal to look for commands in that folder. (The list of folders where it looks is called `PATH`.)

```sh
mkdir -p ~/.local/bin
ln -s "/Applications/Crescent Browser.app/Contents/MacOS/crescent" ~/.local/bin/crescent
echo 'export PATH="$HOME/.local/bin:$PATH"' >> ~/.zprofile
```

Leave out the last line if `~/.local/bin` is on your `PATH` already. Then open a new terminal window and try it:

```sh
crescent --help
```

## Turn it on

Crescent does not answer programs until you let it. Open **Settings › Advanced › Scripts** and turn on **Let programs talk to this browser**. The switch is for the whole browser and stays on until you turn it off. In safe mode, and on Windows, there is no answer whatever the switch says.

## The first command

```sh
crescent status
```

It says that Crescent is running, its version and your Profiles. If it says that no running Crescent was found, open Crescent and look at the switch. `crescent` never starts the browser by itself.

Three things help with every command:

* `crescent tabs list --help` explains one command and does nothing else.
* `--json` gives an answer for a program to read. See [JSON and exit codes](#json-and-exit-codes).
* `--profile "Work"` says which **Profile** is meant. A Profile is a separate part of Crescent, for one person or for work, with its own tabs, sign-ins and passwords. Without the option, a command is for the Profile of the window you used last. If you have more than one and change between them, give `--profile` with every command.

## Tabs, Spaces, pins and folders

A **Space** is one set of tabs in the sidebar, with a name. The tabs that you pinned are at its top. **Today** is the part below them, with the tabs that you did not pin.

```sh
crescent tabs list
crescent spaces list
crescent pins list
crescent folders list
```

These change nothing. Each tab, Space, pin and folder has an id. The lists of tabs and pins have addresses and titles only when you have allowed scripts to read them. If you have not, `--urls` makes Crescent ask you:

```sh
crescent tabs list --urls
```

Make a Space, and put something in it:

```sh
crescent spaces new Reading
crescent spaces switch Reading
crescent tabs open https://example.com/
crescent tabs open https://example.com/ --space Reading --background
crescent folders new Reviews --space Reading
crescent pins add https://example.com/ --name Example --folder Reviews
```

To change what you already have, name a tab by its id, by the first 8 characters of it or more, or by `active` for the one you are looking at. Crescent asks you before a script does any of these, unless you have allowed it:

```sh
crescent tabs mute active
crescent tabs move active --space Reading
crescent pin active
```

`crescent tabs close <id>` and `crescent tabs archive <id>` are for Today tabs. Both send the tab to the [Archive](archive.md), as when you close it. A script never closes a pin, a Favorite, a tab in a split view, or a tab whose page asks before it is left.

**Crescent's own commands**, the ones that have keyboard shortcuts, run by their [name](keybindings.md):

```sh
crescent commands run sidebar.toggle
```

`crescent commands list` lists Crescent's own commands (not your entries in `commands.jsonc`, nor the panels and pages of mods: `commands run` does not take those), and says which ones a script may run. Many run without asking. Some ask you first, such as `downloads.open`. Some never run from a script: those that quit Crescent, clear your data, close tabs or work on split views.

**Your [modes](modes.md)** go on and off by the name of their file. This shows them:

```sh
crescent mode list
```

`crescent mode set focus` turns on the mode of `modes/focus.toml`, and `crescent mode off` turns it off.

**Your config folder.** Crescent reads a file by itself soon after you save it. A script that must know that it was read asks for it, and is told what is wrong in any file:

```sh
crescent config reload
```

## Open a page and read it

A script works in tabs of its own. A set of such tabs is a **session**, and it has a name that you choose:

```sh
crescent open https://example.com/ --session notes
```

The tab opens behind the one you are looking at, in your Profile, so a site that knows you knows this tab too. An address with no `https://` or `http://` gets `https://`, so write `http://localhost:3000` in full for a page on your own computer.

The first command of a session also prints a line that starts with `export CRESCENT_SESSION_KEY=`. Copy it into the terminal and run it. It lets Crescent know the session again, so that you can allow a site for the whole session and not only for one command.

Now read the page. Crescent asks you about the site, unless you have allowed it:

```sh
crescent get title --session notes
crescent get text h1 --session notes
crescent snapshot --session notes
```

`h1` is a CSS selector: it says which part of the page you mean, here the main heading. `snapshot` prints the whole page as lines of text.

`wait` waits until something is there, at most 25 seconds if you do not say otherwise:

```sh
crescent wait h1 --session notes
crescent wait --text "Example Domain" --timeout 5000 --session notes
```

**What a script sees when it reads.** `snapshot` and `get` do not read what is inside a frame, which is a page within the page, and never a password, payment or code field. A snapshot says only that a field is filled, not with what. `get value` reads what is in a plain field. A [picture](#pictures) shows more: all that is visible.

To let a script use a tab that you already have open, run this. Crescent asks you when the session first takes the tab:

```sh
crescent tab adopt active --session notes
```

## Throwaway sessions

A throwaway session has a window of its own with nothing of yours: no cookies, no sign-ins, no saved passwords, no extensions. Use one for a page that you are building, for a site that needs no sign-in, or to try things out:

```sh
crescent open --isolated https://example.com/ --session form
crescent eval "document.title" --session form
```

Only the first command says `--isolated`; the others find the session by its name. Crescent does not ask you about any site in it, since nothing in it is yours. It still uses your network.

It is also the only place where a script may run its own JavaScript, with `eval`. That JavaScript can read all that the page's own scripts can, also a password that is typed there. So do not sign in in a throwaway window that a script opened.

When the session ends, its window closes, and its cookies and downloads are deleted. More is in [Throwaway sessions](agents.md#throwaway-sessions).

## Act on a page

To try this safely, turn the page of the throwaway session into a small form. It sends nothing anywhere:

```sh
crescent eval 'document.body.innerHTML = `
  <h1>Sample form</h1>
  <p><label>Name <input id="name"></label></p>
  <p><label>Email <input id="email"></label></p>
  <p><label>Country <select id="country"><option>France<option>Portugal</select></label></p>
  <p><label><input type="checkbox" id="agree"> I agree</label></p>
  <p><button id="send">Send</button></p>`;
document.querySelector("#send").onclick = () =>
  document.body.append("Thank you, " + document.querySelector("#name").value + ".");
"ready"' --session form
```

Fill it in and press the button. `#name` is the field with that id, and `find` looks for what you see on the page:

```sh
crescent fill "#name" "Ada Lovelace" --session form
crescent find label "Email" fill "ada@example.com" --session form
crescent select "#country" "Portugal" --session form
crescent check "#agree" --session form
crescent press Tab --session form
crescent scroll down --session form
crescent find role button click --name "Send" --session form
crescent wait --text "Thank you" --timeout 5000 --session form
```

You can also name a thing by its reference. This prints what can be pressed or filled in, each with one, such as `[ref=e12]`:

```sh
crescent snapshot -i --session form
```

Take the reference of the **Send** button from your own list, and write it with an `@`. Yours has another number than this one:

```sh
crescent click @e12 --session form
```

References end when the page changes or when you take another snapshot.

On a site in your own Profile, a script needs **Read and control** for all of this. A field of one line refuses a text with a line break.

**A click can open a tab.** The new tab belongs to the session. `crescent tab --session form` lists it, and `crescent tab t2 --session form` makes it the active one. If it shows another site of your own Profile, Crescent asks you about that site first. See [Page sessions](agents.md#page-sessions) for the cases where a new tab stays yours.

**An act is done once.** Sometimes Crescent has moved the pointer, pressed or typed, but cannot be sure what came of it. The command then ends with exit code 6. Look at the page before you run it again, or a form may be sent twice.

## Pictures

```sh
crescent screenshot --session form
crescent screenshot page.png --full --session form
```

The command prints where the picture is. Without a name it goes to a new folder in your temporary folder. A picture shows all that is visible on the page, also what is in frames and what you typed in it. The command never writes over a file: if `page.png` is there already, it ends with exit code 2 and takes no picture.

`--full` takes the whole page and not only the part in view. A very long page is cut at the bottom, and the command says so. With `--json`, `path` is the exact path of the file, and `cut` is true when the page was cut. More is in [Taking a picture of a page](agents.md#taking-a-picture-of-a-page).

To see how a theme looks before you choose it, there is `crescent theme look <id>`. See [Look at a theme before you use it](themes.md#look-at-a-theme-before-you-use-it).

## Film what is done

```sh
crescent record start --session form
crescent record mark "Fill in the form"
crescent fill "#name" "Ada" --session form
crescent record stop form.mp4
```

Crescent asks you before it films, and shows that it does. The video has a cursor, moves closer to what is used, and shows each `mark` as a caption. `--background dusk` shows the page as a window on a background. To see the same recording in another look, run `crescent record finish --background night --out night.mp4`: nothing is filmed again. More is in [Recording pages](agents.md#recording-pages).

## When you are done

End your sessions:

```sh
crescent close --session form
crescent close --session notes
```

The throwaway window closes. The tabs of `notes` stay open; `crescent close --tabs --session notes` closes the ones that the session opened.

## What Crescent asks you

Some things need no permission: `status`, the lists without addresses, opening a tab, making or showing a Space, adding a pin or a folder, and everything in a throwaway session. For the rest Crescent shows a question in its window, unless you have allowed it already, and the command waits up to a minute for your answer.

| A script wants to | Crescent asks |
| --- | --- |
| Read the addresses and titles of your tabs and pins | Once, for all of them |
| Close or archive tabs | Once, for all tabs |
| Move or mute tabs, move pins and folders, pin a tab | Once, for all of these |
| Run one of Crescent's commands that acts on what you have open | Once, for all commands of that kind |
| Put a mod where you review it | Once |
| Film your pages, with the sound they play (`record start`) | Once, and never for always |
| Read a site's pages or take pictures of them | For each site, in each Profile |
| Click, type or submit on a site, or go back, forward or reload there | For each site, in each Profile |
| Use a tab that you have open | When a session first takes that tab |

How long "once" lasts depends on the button:

| Button | What it allows |
| --- | --- |
| **Always allow** | Every script, until you remove it in Settings. Never offered for a site or for filming. |
| **Allow all scripts until I quit**, or for a site **Allow until I quit** | Every script, until you quit Crescent. |
| **Allow for this script session** | Only for a site, and only when the script showed the session's key: this session, until it ends, 15 minutes pass without use, or 4 hours pass. |
| **Allow once** | This one run of `crescent`. The next command asks again. |
| **Let it use this tab** | This tab, until the session ends. Its site is asked about apart. |
| **Not now** | Nothing. Crescent does not ask for the same thing again for ten minutes. |

For a site you also choose between **Read only** and **Read and control**. A site means all of its addresses: `https://example.com` covers `https://docs.example.com`, and not `http://example.com`. What you allow for a site holds in the Profile where you were asked. The other permissions hold in all your Profiles.

The question names the program that asks and what started it, such as your terminal. If you did not start anything, choose **Not now**.

## See it, stop it, take it back

A tab that a script uses has a border, a mark in the sidebar, and a bar that says **A script is using this tab**, with **Stop**. The foot of the sidebar says how many scripts are connected, and has **Stop all scripts** in its menu.

| What you do | What ends | What stays |
| --- | --- | --- |
| **Stop** on a tab | The script loses that tab, and what you allowed its session on that site. On a tab of a throwaway session, the whole session ends and its window closes. | The session's other tabs in your Profile, and what you allowed until you quit, or always. |
| **Stop this script**, in **Settings › Advanced › Scripts** | The connections and sessions of that one run, and what you allowed it once or for its session. | The other scripts, and what you allowed until you quit, or always. |
| **Stop all scripts** | Every session there is, and what you allowed once or for a session. | What you allowed until you quit, or always. A script can start a new session and use it without asking. |
| **Remove** in Settings › Advanced › Scripts | That permission. | The sessions. |
| Turn off the switch there | All script access: every session, and every permission but **Always allow**. | What you chose **Always allow** for. It holds again when you turn the switch on. |

What was already pressed or typed stays done. So to keep a script out for good, stop it, then remove what you allowed, or turn the switch off.

**Settings › Advanced › Scripts** also lists what you refused, with an **Allow** button.

## What a script can never do

Whatever you allow, a script that uses `crescent` cannot:

* read your passwords, payment cards, cookies or browsing history: there is no command for them;
* type into a password, payment or one-time-code field, or read what one holds (in a throwaway session, `eval` can);
* have Crescent fill in what you saved: nothing is filled in while a script holds the tab;
* answer Crescent's own questions, or change what scripts are allowed to do;
* approve a mod or other [code that comes from elsewhere](code-from-elsewhere.md);
* use a private or Guest window;
* use Crescent's own pages, such as Settings;
* run its own JavaScript in your tabs: `eval` works only in a throwaway session.

There are limits to this promise:

* It is about `crescent`. Another program that runs as you is not held by it. A program that you gave Accessibility rights in macOS can press any button on your screen, also Crescent's.
* On a site where you are signed in, a script that you gave **Read and control** can do what you can do there with a mouse and a keyboard. Pressing **Sign in** in a form that was filled in before you handed the tab over signs in.
* A picture shows what is visible on the page. If the page shows a secret in plain text, so does the picture.
* Crescent knows a secret field by its type and its name. A site that calls its password field something else and shows what is typed is not recognised.

## The log

```sh
crescent log
```

It prints the last 200 things that scripts asked for, also those that were refused: when, which program, what, and whether it was allowed. **Settings › Advanced › Scripts** shows the newest of them: ten groups at most, one for each run of a script, with at most eight lines in each. A longer group ends with how many more there are. The log holds no typed text, no page text and no full address. More is in [The script log](agents.md#the-script-log).

## Changes to your config folder

Crescent records the changes of your [config folder](config-folder.md#changes-and-how-to-undo-one) on this computer. These commands read that history. They need no permission and no switch. `history` and `diff` work whether Crescent is open or closed. `restore` works only while it is closed:

```sh
crescent config history --days 2
crescent config diff 12
crescent config restore rules.toml --before 12
```

* `history` lists the changes, the newest first: the number, the time, who made it as far as Crescent can tell, and the files. It says when a version was not kept, and why.
* `diff` shows what the change with that number did to each file. A line that ends in `\x0d` has a Windows line end.
* `restore` puts one file back as it was before that change. The file that was there is not lost: the command prints where it is now, and the command that takes the step back.

`restore` never writes a hook, a script or a script of a SuperBoost. It prints the old text, and you put it back in Settings. It removes no file either, and mods cannot be put back.

`restore` first records what you changed since, so that can be undone too.

**While Crescent is open, `restore` changes nothing** and says so, also in safe mode. Put the file back in **Settings > Advanced > Changes**, or read the old text with `crescent config diff` and edit the file. Or quit Crescent and run `restore` again. If Crescent stopped badly and `restore` cannot tell that it is closed, open it and quit it once.

If Crescent's data folder is on a disk that cannot lock a folder, as some network disks cannot, `restore` does not work there.

A `crescent` that is not inside the app has to be told where Crescent's data folder is, with `--user-data-dir`.

## JSON and exit codes

With `--json`, a command about the running browser prints one line:

```json
{"success": true, "data": {"tab": "t1", "loaded": true}}
```

or, when it failed:

```json
{"success": false, "error": "The front window has no active tab to act on. Nothing was done.", "code": "not_found"}
```

`error` is a sentence for a person and may change. `code` is for a program and keeps its meaning. Without `--json`, the answer goes to the normal output, and errors and notes go to the error output.

Every command also ends with a number, its exit code. In a shell it is in `$?`.

| Exit | What it means | `code` with `--json` |
| --- | --- | --- |
| 0 | It was done. | |
| 1 | What you named is not there, or is not the only one. | `not_found`, `ambiguous`, `unknown_command`, `unknown_ref`, `option_not_found`, `tab_gone`, `profile_not_open`, `no_window` |
| 1 | It cannot be done with this tab, field or page. | `not_archivable`, `tab_in_split`, `tab_pinned`, `tab_would_ask`, `private_window`, `secret_field`, `not_editable`, `read_only`, `disabled`, `not_checkable`, `malformed_value`, `invalid_name`, `command_disabled`, `unsupported` |
| 1 | It cannot be done now. | `busy`, `tab_locked`, `element_covered`, `element_hidden`, `limit_reached` |
| 1 | The page did not load or went away, or the JavaScript failed. | `navigation_failed`, `eval_failed` |
| 1 | It is too large. | `too_large` |
| 1 | Crescent did not answer in time or went away. It may have done it: look before you try again. | `timeout`, `connection_lost` |
| 1 | Something went wrong in Crescent or in the tool. | `bad_request`, `internal` |
| 2 | The command is written wrongly. Nothing was done. | `bad_args`, `bad_selector`, `unknown_verb` |
| 3 | No running browser could be asked. Nothing was done, and you can try again. | `not_running`, `connect_failed`, `bad_token` |
| 4 | You did not allow it. | `grant_required`, `site_not_allowed` |
| 4 | No script may do it. | `never_allowed`, `not_for_scripts`, `command_not_runnable`, `eval_not_allowed` |
| 5 | The tool and the browser are of different versions. Restart Crescent. | `version_mismatch` |
| 6 | Something was pressed or typed, and it is not known that the act was done. | |
| 127 | There is no such command. | |

Things to know when you write a script:

* **`success` can be true when the exit code is not 0.** With exit code 6, `data` has `"confirmed": false`. When some of the tabs or pins that you named were left alone, the exit code is 1, and each has its own `result` in `data`. So look at the exit code first.
* **With exit code 0, look for `tabsLeft`.** `tabs close`, `tabs archive` and `close --tabs` leave some tabs open, such as pins, and that is no failure. `tabsLeft` in `data` lists them, each with a `reason`.
* A command that does not exist gives 127. Its answer with `--json` has another shape, with `ok` and `exitCode`, and no `code`.
* **`--json` goes before `--`.** What comes after `--` is text for the command, not an option.
* `crescent is visible h1` ends with 0 for both answers and prints `true` or `false`.
* The commands about files, such as `crescent config check`, have a JSON shape of their own. [Exit codes](agents.md#exit-codes) lists what every command ends with.

## In a script

With `--json`, the key of a new session is in `data.sessionKey`. `plutil`, which macOS has, takes it out. The script keeps the exit code of `get`, so that the `close` after it does not hide a failure:

```sh
reply=$(crescent open https://example.com/ --session script --json) || exit
CRESCENT_SESSION_KEY=$(printf '%s' "$reply" | plutil -extract data.sessionKey raw -o - -) || exit
export CRESCENT_SESSION_KEY
code=0
crescent get text h1 --session script || code=$?
crescent close --session script
exit "$code"
```

Only the command that starts a session gets its key, so use a name that no other session has. If you have more than one Profile, give every command, `close` too, the same `--profile`: a session is found only in its own Profile.

Put a value that comes from somewhere else in double quotes and after `--`, so that a text which starts with a dash is not taken for an option:

```sh
crescent fill "#name" --session form --json -- "$name"
```

Four whole scripts come with Crescent: the tabs of a Space as JSON, a table of a page as JSON, a form that is filled in and sent once, and a picture of a page. They are in the `crescent` skill, in the file `cli-examples.md`:

```sh
open "/Applications/Crescent Browser.app/Contents/Resources/defaults/agents/skills/crescent"
```

If you work with a coding agent, `crescent skills install` gives it that skill, and the agent learns these commands from it. See [Skills for agents](agents.md#skills-for-agents).

## Limits

* A Profile has at most four sessions, throwaway ones included. A session ends after an hour in which no command used it.
* A script reads and acts on the page in the session's active tab. `crescent tab` lists the session's tabs, and `crescent tab t2` makes another one active.
* In your own Profile, tabs that a page opens join the session until it has 20 tabs.
* `crescent` does not reach into frames, and it does not fill in date, time, colour and range fields.
* `press` has no Command, Control or Option, and no function keys.
* `crescent get html` and `crescent wait --load networkidle` are not there yet.
* A `wait` lasts at most 60 seconds, a script for `eval` at most ten.
* A script cannot delete, rename or reorder pins and folders.
* `crescent` asks one browser. If you run several copies of Crescent, see [Which browser is asked](agents.md#which-browser-is-asked).
