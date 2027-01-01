# Page recording

Films what a person or a tool does with pages and gives back one video file with a list of what was done. Planned for v0.2.1. macOS first.

Built: the recorder core and the cover of private fields, without a button, a command or a permission. Nothing in Crescent starts a recording yet; only a test can.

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

## The calls

One recording at a time. Every answer is an object with `state`, or with `error`, and then nothing was done.

| Call | Answer |
| --- | --- |
| start | when the first picture is in the film: `id`, size, `startedAt`. Errors: `already_recording` (with the `id` that runs), `no_window`, `disk_low`, `no_picture`, `encoder_failed`, `cannot_write` |
| pause, resume | the status. Twice is the same as once. A pause leaves no gap |
| mark | names this moment |
| stop | the receipt, after the file was opened again and a picture was decoded. Asked again, the same receipt |
| cancel | stops and deletes. A start that is cancelled or stopped before its first picture answers with `cancelled` |
| restart | stop, then start; the first receipt is under `stopped` |
| status, list | what runs, and what is kept, also from earlier runs |

The receipt says why the recording ended (`requested`, `max_length`, `paused_too_long`, `disk_low`, `window_closed`, `encoder_failed`, `crescent_stopped`), how long the film is, how many pictures were written and dropped, the marks, and how long presses waited.

## Files

`<folder>/<id>/` has `film.mp4`, `events.jsonl` and `recording.json`, for this person only. The film is written in parts of two seconds: after a crash or a quit in the middle it plays, and the next start lists it as `unfinished`. One that cannot be read is kept too and says `verified: false`; only an empty one is removed. A recording is deleted seven days after it ended.

It ends by itself after 10 minutes unless another length was asked for (60 at most), below 512 MB of free space (2 GB are needed to start), and after an hour of pause.

## Still to do

- Starting it: a command and a button for people, `record` in `crescent` and its MCP server for tools, and the permission for both. What calls the recorder must have asked first.
- The finished video: cursor, zoom, rings around clicks. The list has what it needs.
- Sound, Windows and Linux.

## Tests

- `page_recording_smoke`: the clock, the limits, real films of made-up pictures, one cut off in the middle, and the files.
- `--crescent-page-recorder-orders=<folder>` lets a test give orders through files to a running copy. It is not in official builds: a switch that films without asking must not be there.
