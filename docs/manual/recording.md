<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Record a page

Crescent can film what you do with your pages and give you a video you can send: a demo, a how-to, or a bug as it happens. It works on macOS so far.

Choose **File > Record Page**, or type "Record Page" in the command bar. The filming begins at once. It has no key of its own; you can give it one in [`keybindings.toml`](keybindings.md) under the name `capture.record_page`.

## What is filmed

The page area of the window you began in, as you see it. Switch tabs, open a split or a Peek, and the recording goes on. The sidebar, the address bar, other windows and other programs are not in it. Private windows cannot be recorded, and neither can a page that your organization protects from pictures; if one comes up, the film stands still until it is gone.

What is in passwords, card fields and one-time codes is covered while you record. **A secret that a page shows as plain text is filmed as it is.** So is a field that does not say what it is for.

## While it runs

The foot of the sidebar shows the time and **Stop**, and so does the menu bar at the top of the screen, also when the sidebar is hidden. Click the time for more:

| Choice | What it does |
| --- | --- |
| Pause Recording | Nothing is filmed until you resume, and the video has no gap. |
| Delete Recording | Ends it and keeps nothing. |
| Record the Page's Sound | What the filmed pages play. On at first. |
| Record the Microphone | Your voice. Off at first; macOS asks you the first time. |
| Background | The page as a window on **Dawn**, **Dusk**, **Night** or **Paper**. **None** lets the page fill the video. |

You can change these in the middle. They are remembered for the next time. The background is the one that is chosen when you stop.

A recording ends by itself after an hour, when its window closes, when the disk is almost full, or after an hour of pause. What was filmed is kept.

## The video

When you stop, Crescent makes the video: it zooms in on what you click and marks each click with a ring. Your pauses stay in. Then it is in your downloads folder, as `Crescent Recording <date> at <time>.mp4`, and Finder shows it to you. Nothing is sent anywhere.

Crescent keeps the plain film for seven days. If Crescent or the computer stops in the middle, the video is made from what there is soon after the next start.

## Scripts and coding agents

They record with [`crescent record`](agents.md#recording-pages), and have to ask you. When one films, the same places say **A script is recording**, and you can stop it there. Their recordings have no sound. They cannot see, stop or change yours.
