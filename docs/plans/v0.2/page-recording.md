# Page recording

Films what a person or a tool does with pages and gives back one video file with a list of what was done, and a finished video made of both. Planned for v0.2.1. macOS first.

Built: the recorder core, the cover of private fields, the finished video, and `crescent record` for scripts with its permission. A person has no command or button yet.

## What is filmed

- **The window:** the page area as the person sees it. Tab switches, splits and Peeks are just the next picture.
- **Where a tool works:** the film goes with the page a tool acts on, also when that tab is not in front. A page it opens in front and a Peek over it come into the film. When the filmed page closes, the film goes on with the page shown in the window.

One encoder runs from start to stop. Only the source of its pictures changes, so the file has no cuts. The size is fixed at the start; a page of another size is fitted in. The film never goes from one Profile into another or into a private window, and a start without a page chooses no private window.

Pictures go from the compositor to the hardware encoder in the same graphics memory, up to 30 a second, and only when something changed. A still page costs next to nothing.

## What is kept out

- What is in passwords, card fields, one-time codes and fields the page shows as dots is not painted while a recording runs, in any page of any window. Covering only the filmed page would be too late for a page that comes into the film already drawn.
- A page that was open at the start is held out of the pictures until it has drawn again, so what it showed before is not in the first one. Going back to a page that was kept as it was left does the same. A frame that the page does not show cannot draw, so the page waits again when that frame is shown.
- "It has drawn" can come a little before the picture is on the screen. The recorder allows 150 ms for that, which is the one place where the cover rests on a time.
- The list never has what was typed, an address or a page's title. It has where and when something was pressed, and the names of Enter, Tab and Escape.
- A tool's screenshots and its highlights of elements do not show in the film.

Known gaps, all filmed as they are: a number that a page shows as plain text, a field that says nothing about what it is for (the boxes of a code after the first one often do not), editable page content, canvas and PDF fields. In a list of several rows the chosen row can be seen, without its text. In a text area the bar is as tall as the text.

## Presses wait for the film

Tools press within a millisecond of finding a button, often before the page has reached the screen. While a recording runs, a press waits until the film has a picture of the page as it is, never longer than 300 ms. Commands of one tool stay in order, and so do actions asked for through accessibility.

A picture on a new surface that was taken after the page drew counts. The compositor may also send its last picture again under a new time; that one counts only when it was asked for at least 20 ms after the page drew.

## The finished video

The film stays clean. `finish` makes a second file of it, `finished.mp4`, 60 pictures a second, in about an eighth of its length; a still moment costs nothing. It can be made again in another look without filming again.

- **Cursor.** A tool presses without moving a pointer, and faster than an eye follows. So its cursor is made up, and the film is held still where there is no time for the way. A person's own way is taken as it was, and nothing is held.
- **Rings** where something is pressed, also when no cursor is asked for, **zoom** to what is used (at most 1.7 times), and the names of marks as **captions**.
- **Waits** of a tool in which nothing is done are left out. Those of a person stay unless asked: they may be explaining.
- **Frame and background.** Without one (the usual), the page fills the video. With one (`dawn`, `dusk`, `night`, `paper`) the page is a window with a slim title bar, rounded corners and a shadow, in a 1920 by 1080 picture. Close up, the camera stays within the page. The backgrounds are drawn by Crescent: no picture of Apple's or of anybody else's is shipped. The title bar is empty unless a title is given, because an address may be private.

`page_recording_edit.*` plans (numbers only), `page_recording_finish.*` draws with Core Image and the hardware encoder. The numbers of the film's colours go through unchanged.

## The calls

One recording at a time. Every answer is an object with `state`, or with `error`, and then nothing was done.

| Call | Answer |
| --- | --- |
| start | when the first picture is in the film: `id`, size, `startedAt`. Errors: `already_recording` (with the `id` that runs), `no_window`, `disk_low`, `no_picture`, `encoder_failed`, `cannot_write` |
| pause, resume | the status. Twice is the same as once. A pause leaves no gap |
| mark | names this moment |
| stop | the receipt, after the file was opened again and a picture was decoded. Asked again, the same receipt |
| cancel | stops and deletes. A start that is cancelled or stopped before its first picture answers with `cancelled` |
| restart | stop, then start again where the film is now; the first receipt is under `stopped`. With nothing running, `no_recording` |
| finish | when the finished video is there: `finished` with its `file`, length, size, and how many zooms, presses and captions. Without an `id`, of the newest. Errors: `already_finishing`, `no_recording`, `disk_low`, `finish_failed` with the `problem`, `cancelled`. Another recording may run meanwhile. The longest film it takes is three hours. Taking a request back answers `cancelling` while the work winds down |
| status, list | what runs, and what is kept, also from earlier runs |

The receipt says why the recording ended (`requested`, `max_length`, `paused_too_long`, `disk_low`, `window_closed`, `encoder_failed`, `crescent_stopped`), how long the film is, how many pictures were written and dropped, the marks, and how long presses waited.

## Who may do what

`page_recording_service.*` is the one way in, for scripts and for the person. Every recording says who made it (`by`: `script` or `person`).

- A script sees, stops and finishes only what scripts filmed. A recording that runs for the person is `already_recording` to it, without the id.
- The person may stop any.
- Scripts have `crescent record start`, `stop`, `pause`, `resume`, `mark`, `cancel`, `restart`, `status`, `list` and `finish`, all through the control channel. `record start` in a throwaway session films that session's page and asks for nothing more than the session did. Anything else can show the person's pages, so it needs `page.record`, which asks in the browser. It never falls back from one to the other.
- **Stop all scripts**, stopping one script, or the end of the session that is filmed ends a script's film. It is kept.
- `record stop <file>` gives the finished video in one call. Recordings are one of the things a script may do only on a Mac for now; elsewhere the answer is `unsupported`.

The questions Crescent asks take no press that a program makes through accessibility, so an agent that can press buttons on the screen cannot allow itself to film.

## Files

`<folder>/<id>/` has `film.mp4`, `events.jsonl`, `recording.json` and, once asked for, `finished.mp4`, for this person only. The film is written in parts of two seconds: after a crash or a quit in the middle it plays, and the next start lists it as `unfinished`. One that cannot be read is kept too and says `verified: false`; only an empty one is removed. A recording is deleted seven days after it ended.

It ends by itself after 10 minutes unless another length was asked for (60 at most), below 512 MB of free space (2 GB are needed to start), and after an hour of pause.

## Still to do

- Starting it by hand: a command and a button for people.
- The person's own picture as a background, and the finished video on Windows and Linux.
- Sound, Windows and Linux.

## Tests

- `page_recording_smoke`: the clock, the limits, real films of made-up pictures, one cut off in the middle, the plan and the making of a finished video, and the files.
- `page_recording_finish_tool <folder of a recording> <video>` makes one without a browser, to try a look.
- `--crescent-page-recorder-orders=<folder>` lets a test give orders through files to a running copy. It is not in official builds: a switch that films without asking must not be there.
