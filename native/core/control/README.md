# The control channel, portable half

How a program on the same computer talks to a running Crescent. The design is Part A of [docs/plans/v0.2/cli-and-agents.md](../../../docs/plans/v0.2/cli-and-agents.md). This folder is C++20 with POSIX calls and no Chromium: the `crescent` tool uses it now and the browser will use the same code. CMake builds it on macOS and Linux (`crescent_control_core`), and `chromium/crescent/BUILD.gn` builds it as `control_core`. Windows is left out.

The browser's half is in `chromium/crescent/control_*`: the service, the listener, one connection, the dispatcher and the smoke (`control_smoke`). The rules it follows that need no Chromium are in `server.h` and `server_files.h` here. The grants' rules are in `grants.h`; the browser keeps them in `control_grants.*` (smoked in `control_smoke`) and asks with `control_prompt.*`. Of the verbs that act, `commands run`, `config reload`, `theme render` (and `theme check` and `theme look`, which write nothing but their line in the script log), `tabs open`, `tabs close`, `tabs archive`, `tabs mute`, `tabs move`, `spaces new`, `spaces switch`, `pins add`, `pin`, `pins move`, `folders new` and `folders move` have handlers, as have the page session verbs (`open`, `back`, `forward`, `reload`, `close` and `tab …`) and the verbs that read a page (`snapshot`, `get …`, `is …`, `wait` and `screenshot`); the lists and `log` are read.

## Files

* `protocol.h`, `protocol.cc`: the wire format. One JSON object per line over a Unix socket: a hello with the launch's token, then requests, replies and progress lines. Error codes, exit codes, limits, versions.
* `verbs_table.h`, `verbs.h`, `verbs.cc`: every verb, with its words on the command line, its arguments, its capability and the ops of the command layer it stands for. Most have no handler yet.
* `verbs.lock`: the released verbs.
* `grants.h`, `grants.cc`: the three lifetimes of a grant, the queue of prompts, the rest after "Not now", what Settings lists, the words and buttons of the prompt, and when the half second of its guard runs.
* `grants_file.h`, `grants_file.cc`: the sealed file of the "always" grants where the system keeps a key for Crescent (macOS): its format, and when a file is refused.
* `grants_item.h`, `grants_item.cc`: the system's item that holds that key: when it is Crescent's own, and how it is read and written. The browser gives the item.
* `capabilities.h`, `capabilities.cc`: what a script may ask for, the defaults, what is never allowed, sites, and the shape of the grant table.
* `command_classes.h`, `command_classes.cc`: safe, ask or never for every command id.
* `script_log.h`, `script_log.cc`: one line of the script log, redacted.
* `script_runs.h`, `script_runs.cc`: which open connections and page sessions belong to one run of a script, for "Stop this script" in Settings, and what it says after.
* `listing.h`, `listing.cc`: what `tabs list`, `spaces list`, `pins list`, `folders list` and `log` answer: which windows count, how a Space or folder is named, what is left out without `tabs.read` (a folder name a feed gave among it), and how a long list is cut.
* `actions.h`, `actions.cc`: what the verbs that change tabs, Spaces, pins and folders do: which addresses may be opened or pinned, how a tab is named by its id and a folder by its path, what is not moved, that every id is checked before anything is done, and the replies. What the browser has to do for them is `ActionHost`.
* `page_session.h`, `page_session.cc`: the page sessions: their names, tab ids and labels, which tab a session holds, which page that a tab opened joins it (`AddOpened`, up to 20 tabs), and when it ends. A throwaway session (`--isolated`) is named by its place, such as `Default/isolated-3`, wherever a Profile's directory would be: its tabs and windows are looked up by it, and only what is the Profile's as a whole (the grants, the log, the limit of four) goes by the directory in it.
* `page_verbs.h`, `page_verbs.cc`: what the page session verbs do: which tab a call is about, what it needs allowed, and the replies. What the browser has to do for them is `PageHost`.
* `record.h`, `record.cc`: the `record` verbs: their arguments, what each asks the recorder for, and the recorder's refusals in words.
* `page_rules.h`, `page_rules.cc`: the one list of protocol methods a session may send (eleven: what reading and acting need) and the addresses it may attach to.
* `snapshot_text.h`, `snapshot_text.cc`: the page's accessibility tree as a plain struct, and the text of a snapshot made from it: the lines, the references (`@e1`), what `-i` keeps, that no frame is entered, that no value of an editable control is shown (only `[filled]`), which names are left out, and the cuts. No Chromium: the tests feed it recorded trees.
* `page_read.h`, `page_read.cc`: what the read verbs ask for: selectors and references (a selector is parsed against a short grammar, and what is not in it is refused), the one list of attributes a script may read, the arguments each verb takes, the fixed functions that run in the page (a list the test checks word by word), and how a finished read is turned into the reply and the tab's new references (one counter for the browser run, so no number is given twice).
* `page_reader.h`, `page_reader.cc`: one read, step by step, through a `CdpPort` (a read opened on a tab's page, one protocol message for it, its close, and time). A read is bound to the site that was allowed and the document it began in, checked before every step and before it answers; the port sends for it only while the page has that document and is not going to another; it holds its objects in a group of its own. The browser gives the port; the tests give a fake that answers from recorded replies.
* `page_act.h`, `page_act.cc`: the verbs that act (`click`, `fill`, `press`, `find` and the rest): the keys and arguments they take, the fixed functions that judge a field and what is over a point, and the steps of `PageReader` that send the input. Nothing is pressed until the element was looked at, input goes only to the main frame's document, what is down is let go on every way out, and input is never sent twice. The browser tells it what an act caused (`CdpPort::Effects`).
* `script_opening.h`, `script_opening.cc`: whose click opened a page. It is told what a script sent to a page, what the page heard and when the page got a user activation, and says whether the one that a new tab takes was the script's. With anything of the person's in that time, or anything it cannot place, it says no. A press that only lets a button go is nobody's click.
* `run_dir.h`, `run_dir.cc`: the run folder, the endpoint and instance files, and which browser a call is for.
* `server.h`, `server.cc`: the browser's rules: lines and their limit, the hello and the wrong-token lockout, which Profile a request is for, the capability a request needs, the window a request acts in, and the answers of `status`, `config reload`, `mode list`, `mode set`, `theme check`, `theme render`, `theme look`, `commands list`, `commands run`, `mods list`, `mods add` and `mods update`. `theme check` and `theme look` need `status`; `theme render` needs `config.reload`; `mods list` needs `status`; `mods add` and `mods update` need `mods.add`, which the person is asked for. They only put a mod in quarantine: no verb approves or turns one on.
* `server_files.h`, `server_files.cc`: the files the browser writes: the private folders, `<pid>.json` and `endpoint.json`, their removal at quit and after a crash, the script log with its rotation, and the folders of throwaway sessions' downloads. Such a folder is in the record `throwaway-sessions` before it is made, and after a crash only what the record names is removed.

## Wire rules

* `v` is the major version. Fields are only added; a reader ignores one it does not know. Two sides use the highest version both have.
* An argument a verb does not take is `bad_args`. It is never ignored.
* A request line is at most 1 MiB and a reply line at most 32 MiB, without the newline.
* The JSON is `native/core/sync/json.h`, which has no fractions or exponents. A verb that returns sizes or a script's result must send whole numbers or strings.
* The token is compared in constant time (`TokenMatches`).
* The reply to a hello carries `connection`, an id of that connection. "Allow once" belongs to it, never to `cause`, which the client chooses and the script log shows. It is never logged and never printed.
* Every reply to a request carries the request's `id`, a refusal too.
* A client keeps its side of the connection open until it has the reply. One that ends its sending side while its request is held for the person is treated as gone: the connection closes and the question is taken away. So `nc -N`, which half-closes after its input, loses such a request.

## theme.look

`{"theme": "<id>"}` gives `id`, `name`, `passed`, `pictures` (`mode`, `width`, `height` and `png` in base64, one or two), `checks` (`mode`, `name`, `ratio`, `needed`, `passed`), `warnings` and, when some are left out, `moreWarnings`.

* The id must be one a theme folder can have (`config::IsThemeId`), else `bad_args`. A theme that is not there is `not_found`; one that does not load is `malformed_value`, with the reason.
* The browser is told no path. The tool writes the pictures (`RunThemeLook` in `../cli/verbs_browser.cc`).
* A picture is at most 2 MiB of PNG (`kMaxThemeLookPictureBytes`), counted before it is made Base64. With a larger one the answer is `too_large`, and nothing of the look is sent.
* The tool trusts no reply. Before it makes a file it checks that the id is the one it asked for, that the pictures and the checks are of the same modes, that each picture is a whole PNG of the size the reply names, by its chunks and their checksums, and that each verdict is what the ratios say (`ContrastHundredths`, `LookPictures`). It writes both pictures under private names, then publishes each without replacing anything (`WriteLook`). It never removes a file under a public name.
* The ratios are strings with one or two decimals, rounded down (`ContrastText`), so a check that failed never reads as one that passed.
* One look at a time in the whole browser: another one meanwhile is `busy`. The browser rests 250 ms after a look before it begins the next, and answers `timeout` after ten seconds. A look that nobody waits for any more (its caller went, its time is over, or the person stopped all scripts) is told to stop and makes room for the next, and what it still answers is thrown away. The browser can be stuck reading a theme on a volume that does not answer, so at most two looks are under way there: beyond that the answer is `busy`.

## Adding a verb

Add it to `verbs_table.h` and append its line to `verbs.lock`. A line in the lock is never removed or changed. The test fails when the two differ. A verb whose capability is new also needs a row in `capabilities.cc`.

## Adding a command id

Give it a class in `command_classes.cc`. The test fails while an id of `command_ids.lock` has none. A command that reveals data, or acts on accounts, sync or Profiles, is `never`; write the reason beside the table.

## The script log

`LogLine` records who asked, the verb, the Profile, the tab, the site and the verdict. It never records typed text, page text or a full address. `fill` and `type` record a length, `eval` a length and a SHA-256, and the verbs that open an address record its site. Words a caller chose (client name, cause, chat id) are kept only when short and plain. What started the caller is kept as the whole path the system gives, cleaned (`ShownProgram`). `ScriptLogFile` (`server_files.h`) writes and rotates the file; the browser calls it on a background sequence.

## Grants

`GrantTable` is only the shape of what the browser stores (`grants_file.h`; a plain file on Linux). Only the `user` actor changes it. It holds "always" grants alone. A per-site grant cannot be held "always", so a table that has one is refused whole.

The verb table holds `tabs.close` for `tab close`, so a check of the row alone asks. The session code lowers it to `open`, for a tab the session itself opened and no other (`CapabilityToCloseSessionTab`).

## Finding the browser

A folder is opened without following a link, checked on that descriptor, and its files are opened from it. A socket cannot be opened that way, so the caller asks the system who is on the other end of the connection (`PeerOf`, `PeerAccepted`) before it sends the token. The endpoint's socket must be called `<its pid>.sock`, in a folder that passes the private-folder check, and pass the socket check there. It need not be the caller's run folder, which only `ListInstances` looks in. `<pid>.json` beside that socket must name the data folder the endpoint file is in: after a crash the process id, and so the socket's name, can go to another data folder's browser. The peer's process is compared on macOS (`LOCAL_PEERPID`) and Linux (`SO_PEERCRED`).

## Tests

`test/control_test.cc` (`ctest -R crescent_control`). It works in temporary folders only.

`test/read_test.cc` (`ctest -R crescent_read`) checks the snapshot text from recorded trees, the references, the secrets and frames rules, the selectors and arguments, the fixed page functions, and every step of the reader against a fake port.

`test/act_test.cc` (`ctest -R crescent_act`) checks the keys, the arguments, every step of the acts against a fake port, and whose click opened a page; `test/act_functions_test.cjs` runs the act functions against a stub of a page.
