# Page recording

Films what a person or a tool does with pages and gives back one video file with a list of what was done, and a finished video made of both. Planned for v0.2.1. macOS first.

Built: the recorder core, the cover of private fields, the finished video, `crescent record` for scripts with its permission, and **Record Page** for people, with sound. For people it is explained in [the manual](../../manual/recording.md).

## What is filmed

- **The window:** the page area as the person sees it. Tab switches, splits and Peeks are just the next picture.
- **Where a tool works:** the film goes with the page a tool acts on, also when that tab is not in front. A page it opens in front and a Peek over it come into the film. When the filmed page closes, the film goes on with the page shown in the window.

One encoder runs from start to stop. Only the source of its pictures changes, so the file has no cuts. The size is fixed at the start; a page of another size is fitted in. The film never goes from one Profile into another or into a private window, and a start without a page chooses no private window.

Pictures go from the compositor to the hardware encoder in the same graphics memory, up to 30 a second, and only when something changed. A still page costs next to nothing.

A film of a window is cut from a picture of its whole page area, in which Crescent's own bars lie too: only the pages are in the film (`FilmedPartOf`), and not the bars with their addresses. That takes one copy, made by the video hardware and off the browser's main thread (5 to 8 ms for a picture of a Retina window). When the pages take another place, as when the sidebar is hidden or a split opens, the film stands still for 100 ms, so that no bar comes into it meanwhile. Between two pages that are one above the other the lower one's bar is still seen.

## What is kept out

- What is in passwords, card fields, one-time codes and fields the page shows as dots is not painted while a recording runs, in any page of any window. Covering only the filmed page would be too late for a page that comes into the film already drawn.
- So are card numbers and keys that a page shows as plain text, in any frame: `crescent_secret_finder.h` finds them in the text of a whole paragraph, so also where one goes over several lines or elements, and the painter puts a bar there and cuts the rest away. It finds what is surely one: a number with a card's first digits, length, groups and check digit; a key with a well-known beginning; a signed token; a private key, also when a page puts each of its lines in a block of its own. It would rather miss one than cover ordinary words.
- A page that was open at the start is held out of the pictures until it has drawn again, so what it showed before is not in the first one. Going back to a page that was kept as it was left does the same. A frame that the page does not show cannot draw, so the page waits again when that frame is shown.
- "It has drawn" can come a little before the picture is on the screen. The recorder allows 150 ms for that, which is the one place where the cover rests on a time.
- The list never has what was typed, an address or a page's title. It has where and when something was pressed, and the names of Enter, Tab and Escape.
- A tool's screenshots and its highlights of elements do not show in the film.

Known gaps, all filmed as they are: a secret in plain text that is none of these kinds, one that a page cuts into pieces with something between them, one that is typed and not complete yet, a field that says nothing about what it is for (the boxes of a code after the first one often do not), editable page content, canvas and PDF fields. A page in a `<fencedframe>` that was open before the recording is not covered. In a list of several rows the chosen row can be seen, without its text. In a text area the bar is as tall as the text.

- A page that may not be captured (an organization's rule, or a page that forbids it) cannot begin a recording: `capture_blocked`. While one is among the filmed pages, no picture is taken and it is not heard; the last picture stands. A picture that was taken up to 150 ms after it left is not used either.

## Presses wait for the film

Tools press within a millisecond of finding a button, often before the page has reached the screen. While a recording runs, a press waits until the film has a picture of the page as it is, never longer than 300 ms. Commands of one tool stay in order, and so do actions asked for through accessibility.

A picture on a new surface that was taken after the page drew counts. The compositor may also send its last picture again under a new time; that one counts only when it was asked for at least 20 ms after the page drew.

## The finished video

The film stays clean. `finish` makes a second file of it, `finished.mp4`, 60 pictures a second, in about an eighth of its length; a still moment costs nothing. It can be made again in another look without filming again.

- **Cursor.** A tool presses without moving a pointer, and faster than an eye follows. So its cursor is made up, and the film is held still where there is no time for the way. A person's own way is taken as it was, and nothing is held.
- **Rings** where something is pressed, also when no cursor is asked for, **zoom** to what is used (at most 1.7 times), and the names of marks as **captions**.
- **Waits** of a tool in which nothing is done are left out, unless the film has sound. Those of a person stay unless asked: they may be explaining.
- **Frame and background.** Without one (the usual), the page fills the video. With one (`dawn`, `dusk`, `night`, `paper`) the page is a window with a slim title bar, rounded corners and a shadow, in a 1920 by 1080 picture. Above and below it 26, 64 (the usual) or 130 points are free (`narrow`, `medium`, `wide`). Close up, the camera stays within the page, so the last picture stays 1.6 s longer while the camera goes back to show all of it. The backgrounds are drawn by Crescent: no picture of Apple's or of anybody else's is shipped. A person can also have their own picture (`picture`) or the one on their desktop (`desktop`) there; scripts cannot, since a desktop may show somebody's family. What cannot be read becomes Dusk, and the receipt says what was drawn.
- **The desktop's picture** (`desktop_picture*`) is asked of `NSWorkspace`, which needs no permission. For a colour, an album and every desktop of Apple's that moves or is drawn it names a stand-in, so then the system's own list (`com.apple.wallpaper/Store/Index.plist`) says what is shown. That list is not documented: nothing in it is taken for granted, and a desktop that is not understood has no picture. A file with a light and a dark version gives the one of the moment.
- **No Dock, menu bar or desktop icons.** In 91 published demo videos, looked at in three places each, five showed a Dock or taskbar, left over from a recording of the whole screen, and none had one added. Recorders offer to hide them. The title bar is empty unless a title is given, because an address may be private.

`page_recording_edit.*` plans (numbers only), `page_recording_finish.*` draws with Core Image and the hardware encoder. The numbers of the film's colours go through unchanged.

## By hand

**Record Page** (`capture.record_page`) starts and stops, from the File menu, the command bar, or a key the person gives it. No script can run that command. It films the window, for an hour at most.

- **Before it starts** a card (`record_setup_card.*`) shows the window's pages in the look that is chosen, with the background, the margin, the title bar and the sounds to choose. It is laid out and drawn by the code that makes the video (`RecordingPreview`), from a picture of the pages that is taken again each second and kept nowhere. The command, run again, starts, so a key of one's own pressed twice records at once. Scripts see no card.
- **While it runs** there is a row at the foot of the sidebar and an item in the menu bar of the screen, both with the time and a menu: stop, pause, delete, the page's sound, the microphone, the background, the frame. They show for a script's recording too, whose menu can only stop it. The row stays for ten minutes after the video was saved, for another look: the video is made again and takes the place of the first, unless somebody changed that file. The choices are kept for the whole browser (`record_page_prefs.h`), not synced.
- **After it** the video is made at once, with no time cut out, and copied to the downloads folder. Finder shows it only when the person stopped the recording themselves. The receipt says `saved` once the copy is there. 45 seconds after a start, what is from before that start and not saved is made up for: a video that is there is copied, one that is not is made. It goes to the downloads folder of the Profile used last. One that fails then as well is left alone.
- `record_page.*` is the logic, `record_row.*` the row, `record_page_indicator*` the item in the menu bar.

## Sound

The person's recordings have it, and a script's when it asks with `--sound`: what the filmed pages play, never the microphone. The question to the person says so for every script.

- The pages that are filmed are heard, each through the audio service by the group its streams have, as Chromium does when it casts a tab. They go on playing. Other tabs are not heard, nor is a page that is muted: the audio service would give what it plays all the same.
- The microphone is the computer's usual one, with echo cancellation, so that the loudspeakers are not heard twice. It opens when it is chosen, and only after macOS allowed it. While the recording is paused nothing listens.
- `RecordingMix` lays all of it on the clock of the film: each piece where it was heard, silence between, pauses left out. A sound card whose clock is a little off is led back by single samples, so that an hour has no gap.
- It has its own file, `sound.m4a`. A still page sends no pictures, and one writer for both would hold the sound back. A recording in which nothing was heard has no such file. The finished video takes each stretch of sound along with its stretch of film.
- A source that fails is silent from there on. The film goes on.

## The calls

One recording at a time. Every answer is an object with `state`, or with `error`, and then nothing was done.

| Call | Answer |
| --- | --- |
| start | when the first picture is in the film: `id`, size, `startedAt`. Errors: `already_recording` (with the `id` that runs), `no_window`, `disk_low`, `no_picture`, `capture_blocked`, `encoder_failed`, `cannot_write` |
| pause, resume | the status. Twice is the same as once. A pause leaves no gap |
| mark | names this moment |
| stop | the receipt, after the file was opened again and a picture was decoded. Asked again, the same receipt |
| cancel | stops and deletes. A start that is cancelled or stopped before its first picture answers with `cancelled` |
| restart | stop, then start again where the film is now; the first receipt is under `stopped`. All takes together are no longer than the first may have been. With nothing running, `no_recording`; when what was filmed is gone, `no_window` |
| finish | when the finished video is there: `finished` with its `file`, length, size, and how many zooms, presses and captions. Without an `id`, of the newest. Errors: `already_finishing`, `no_recording`, `disk_low`, `finish_failed` with the `problem`, `cancelled`. Another recording may run meanwhile. The longest film it takes is three hours. Taking a request back answers `cancelling` while the work winds down |
| status, list | what runs, and what is kept, also from earlier runs |

The receipt says why the recording ended (`requested`, `max_length`, `paused_too_long`, `disk_low`, `window_closed`, `encoder_failed`, `crescent_stopped`), how long the film is, how many pictures were written and dropped, the marks, and how long presses waited.

## Who may do what

`page_recording_service.*` is the one way in, for scripts and for the person. Every recording says who made it (`by`: `script` or `person`).

- A script sees, stops and finishes only what scripts filmed. They share it: the channel does not tell one script from another for longer than a command, and anything that runs as this user can read the files. A recording that runs for the person is `already_recording` to it, without the id.
- The person may stop any.
- Scripts have `crescent record start`, `stop`, `pause`, `resume`, `mark`, `cancel`, `restart`, `status`, `list` and `finish`, all through the control channel. `record start` in a throwaway session films that session's page and asks for nothing more than the session did. Anything else can show the person's pages, so it needs `page.record`, which asks in the browser. It never falls back from one to the other.
- **Stop all scripts**, stopping one script, or the end of the session that is filmed ends a script's film. It is kept.
- `record stop <file>` gives the finished video in one call. Recordings are one of the things a script may do only on a Mac for now; elsewhere the answer is `unsupported`.

The questions Crescent asks take no press that a program makes through accessibility, so an agent that can press buttons on the screen cannot allow itself to film.

## Files

`<folder>/<id>/` has `film.mp4`, `events.jsonl`, `recording.json`, `sound.m4a` when something was heard, and, once asked for, `finished.mp4`, for this person only. The film is written in parts of two seconds: after a crash or a quit in the middle it plays, and the next start lists it as `unfinished`. One that cannot be read is kept too and says `verified: false`; only an empty one is removed. A recording is deleted seven days after it ended.

It ends by itself after 10 minutes unless another length was asked for (60 at most), below 512 MB of free space (2 GB are needed to start), and after an hour of pause.

## Still to do

- Windows and Linux. What is missing there is what macOS does for it here: writing H.264 (`page_recording_film_mac.mm`), drawing the finished video (`page_recording_finish_mac.mm`) and the item in the menu bar. The plan of a video, the files, the mix of sounds and the capture are portable. `desktop_picture_win.cc` already finds the desktop's picture on Windows; it has been compiled and linked against the Windows headers, and has not run.
- A real microphone and a person's own "Allow once" have not been tried.

## Tests

- `page_recording_smoke`: the clock, the limits, real films of made-up pictures, one cut off in the middle, the mix of sounds, the plan and the making of a finished video, and the files.
- With `--use-fake-device-for-media-stream` the microphone is Chromium's beeps, never the room. `--disable-audio-output` keeps a test quiet and its sound in the film; `--mute-audio` makes both silent.
- `page_recording_finish_tool <folder of a recording> <video>` makes one without a browser, to try a look.
- `--crescent-page-recorder-orders=<folder>` lets a test give orders through files to a running copy. It is not in official builds: a switch that films without asking must not be there.
