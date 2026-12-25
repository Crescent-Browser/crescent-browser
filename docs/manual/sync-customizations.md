<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Sync your customizations

Crescent can keep some settings of [`settings.toml`](config-folder.md#settingstoml) the same on your computers, through your personal Hub. When you change one in the file here, it changes in the file there.

It is off until you turn it on, on each computer: **Settings > Account > Sync my customizations**. Only that switch turns it on. There is no line for it in `settings.toml`, and no command, script, mod or shared file can press it.

It works on macOS and Linux. Windows does not have it yet. Your own themes have [a switch of their own](themes.md#sync-your-themes).

## What syncs

Nine settings, all of them about how Crescent looks:

| In `settings.toml` | What it is |
| --- | --- |
| `appearance.page_frame` | the margin around the page |
| `appearance.favorite_columns` | Favorites in a row |
| `appearance.dim_unloaded` | dimmed tabs that are not loaded |
| `appearance.tab_size`, `appearance.tab_spacing` | the size of tabs, and the room between them |
| `sidebar.side`, `sidebar.edge_reveal` | the side of the sidebar, and whether it opens from the window's edge |
| `peek.size`, `peek.dim` | the size of Peek, and how dark the page behind it gets |

Only what is written in `settings.toml` syncs. A choice that you made in Settings and that is not in the file stays in its Profile.

**Nothing else leaves this computer this way.** Not your comments, the order of the lines, the other settings, nor anything that names a program, a file or a folder. A setting that is not in the table does not sync, even if another computer sends one.

## How it goes

A change is sent when the file has been left alone for 10 seconds, and it arrives when the other computer next looks: every 30 seconds while the Hub answers. Only the value changes there. Its comments and everything else in the file stay.

* The file as it was is kept in [`config-backups/`](config-folder.md#config-backups-and-sync-marker).
* The change is in [Changes](changes.md) as **sync**, and you can undo it there. An undo is an edit like any other, so it goes to your other computers too.
* If you save the file at the very moment that a change is written, nothing is lost. One save is in place, the other is in `config-backups/saves/`, and Settings says so. It lists the newest 20 there; older ones stay in the folder until you take them.
* Right before a change is sent, after it has heard from the Hub, Crescent looks at the file once more. If you edited or undid it since, it is not sent, and Crescent starts over with what the file says now.

## When Crescent asks

Crescent never decides by the time of a change. It asks in **Settings > Account**, and until you answer, nothing is written or sent for that setting.

**It is different here and there.** You changed it on two computers, or it differed when you turned sync on. The question shows both values.

* **Use the others'** changes it on this computer.
* **Use this computer's** changes it on your other computers.

**It is gone from the file here.** You took the line out.

* **Remove on all computers** takes it out of the file everywhere. The setting is then what each Profile has, or the default.
* **Put them back** writes it into the file here again.

An answer is for exactly the values that you see. If one of them changes before you press the button, nothing happens and Crescent asks again. A question is answered once: with Settings open in two windows, the first press counts.

Crescent also asks about everything that differs, and about everything that your other computers have and the file here lacks, after you put back an older copy of your config folder or put another folder in its place, and when it lost its own notes. The first time you turn sync on it does not ask about what is missing here: it writes it into the file.

## Copying Crescent to another computer

If you copy Crescent's data folder to another computer, the switch goes with it, as every setting does. That computer still syncs nothing until you connect it to your Hub yourself.

## Turning it off

Nothing is written on this computer from then on, and no new change is sent, not even one that was being prepared at that moment. What was already sent stays on your other computers.

One thing can still go out. A change that Crescent had already put in its queue for the Hub, for example because the Hub could not be reached, stays in the queue with your tabs and pins, and is sent with them. Turning the switch off does not take it back. Settings names each such setting until it has gone. If you do not want it on your other computers, change it back there after it arrives, or turn the switch on again and undo it here.

It also stands still in [safe mode](config-folder.md), while your Hub is being moved to another computer, and when another account's Hub is in use. See [Which account this folder syncs with](config-folder.md#which-account-this-folder-syncs-with).

## Messages

| Settings says | What it means |
| --- | --- |
| Settings: 7 synced, 1 waiting | how many of the nine are in the file and the same everywhere |
| Waits until your Hub can be reached. | it is sent later, by itself |
| A change was being written in the config folder that had this name before … | Crescent was stopped while it wrote, and since then another folder has taken the place of that one. Put the first one back. If it is gone for good, quit Crescent and delete `Crescent Entry Sync.json` in Crescent's data folder: Crescent then asks about everything that differs |
| Has a mistake, so it is not sent. | Crescent cannot read the value; `crescent config check` says why |
| Your other computer's version needs a newer Crescent. | update Crescent here |
| Written in a way Crescent does not change. | for example a whole section on one line in braces; write it as in the example file |
| You have reached the limit for synced customizations. | take some out on all computers |
| Your library is full, so this was not synced. | remove something large that syncs, and it goes |

`config-status.json` in Crescent's data folder has the same under `entrySync`: each setting with `synced` and, where there is one, a `reason` and a `message`; the names that are asked about in `differs` and `gone`; and `problem`. It has no values.
