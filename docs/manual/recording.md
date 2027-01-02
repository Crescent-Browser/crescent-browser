<!-- Copyright 2026 Crescent Authors. MIT License. -->
# Record a page

Crescent can film what you do with your pages and give you a video you can send: a demo, a how-to, or a bug as it happens. It works on macOS so far.

Choose **File > Record Page**, or type "Record Page" in the command bar. A card shows your page as it will look in the video; press **Start Recording** when you like it. The command has no key of its own; you can give it one in [`keybindings.toml`](keybindings.md) under the name `capture.record_page`.

## Before it starts

The card shows your page as it is now, and changes as you choose. Nothing is filmed or kept until you start.

| Choice | What it does |
| --- | --- |
| Background | The page as a window on **Dawn**, **Dusk**, **Night** or **Paper**, on **Your Desktop Picture**, or on a picture of your own with **+**. **None** lets the page fill the video. |
| Margin | How much of the background shows around the window: **Narrow**, **Medium** or **Wide**. |
| Title bar | The bar with the three round buttons on top of the window. |
| The page's sound | What you hear of the filmed pages: not a tab you muted, or a site whose sound you blocked. On at first. |
| Microphone | Your voice. Off at first; macOS asks you the first time. |

Your choices are remembered, so the next time Return is enough. Running the command again while the card is open starts too. You can drag the card aside and make the page ready meanwhile; **Cancel** or Esc closes it. The preview shows the whole window: the cursor, the zoom and the rings come with the video.

## What is filmed

The pages of the window you began in, as you see them. Switch tabs, open a split or a Peek, and the recording goes on. The sidebar, the address bar, other windows and other programs are not in it. In a split with one page above the other, the lower page's own bar, with its address, is between the two and is filmed. Private windows cannot be recorded, and neither can a page that your organization protects from pictures; if one comes up, the film stands still and hears nothing of it until it is gone.

What is in passwords, card fields and one-time codes is covered while you record. So are card numbers and keys that a page shows as plain text: a key that says what it is by how it begins (such as `ghp_…`, `sk_live_…` or `AKIA…`), a signed token and a private key. A grey bar takes their place in every window for as long as you record; the page itself is not changed.

**Any other secret is filmed as it is**: a password written out as text, a code in a message, a name or an address, and what is in a picture, a video or a drawing surface such as a map. So is what you type into a field that does not say what it is for: a card number there is covered once its last digit is in, and not before.

## While it runs

The foot of the sidebar shows the time and **Stop**. The menu bar at the top of the screen shows the time too, also when the sidebar is hidden. Click the time in either place for more:

| Choice | What it does |
| --- | --- |
| Pause Recording | Nothing is filmed and the microphone is off until you resume. The video has no gap. |
| Delete Recording | Ends it and keeps nothing. |
| Record the Page's Sound, Record the Microphone | As on the card, from now on. |
| Background, Frame | As on the card. **Frame** has the margin and the title bar. |

The video gets the look that is chosen when you stop.

**Your Desktop Picture** is the one on the screen your window is on. Of a desktop that moves, it is the first picture. Where your Mac shows only a colour, a photo album or a desktop it draws itself, there is no picture to read, and the video is on **Dusk**; choose one of your own then. Crescent reads the file on your Mac and keeps no copy. Other people see it in the video, and a picture that came with your Mac belongs to Apple: think of that before you publish.

A recording ends by itself after an hour, when its window closes, when the disk is almost full, or after an hour of pause. What was filmed is kept.

## The video

When you stop, Crescent makes the video: it zooms in on what you click and marks each click with a ring. Your pauses stay in. Then it is in your downloads folder, as `Crescent Recording <date> at <time>.mp4`, and Finder shows it to you. If that folder cannot be used, it goes to your Mac's own Downloads folder. Nothing is sent anywhere.

**Another look afterwards.** For ten minutes the foot of the sidebar says **Recording saved**. Click it to choose another background, margin or title bar: Crescent makes the video again from the plain film, and the new one takes the place of the first. If you changed or moved that file meanwhile, it is left alone and the new one is saved beside it. **Done** puts the line away, and so does the next recording.

When a recording ended by itself, Finder stays closed and a line in the window says where the video is.

Crescent keeps the plain film for seven days. If Crescent or the computer stops in the middle, or the video could not be saved, Crescent makes up for it soon after its next start. A video that was not made yet gets the look that is chosen then.

## Scripts and coding agents

They record with [`crescent record`](agents.md#recording-pages), and have to ask you. When one films, the same places say **A script is recording**, and you can stop it there. They can record what the pages play, never your microphone, and cannot use your desktop picture. They cannot see, stop or change yours.
