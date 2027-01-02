<!-- Copyright 2026 Crescent Authors. MIT License. -->
# v0.2.0 design: the CLI's control channel (step 4) and agent chats (step 8, use case 27)

Design of 2026-12-13. Design only: nothing here is built. Paths are relative to the repository root; Chromium paths are relative to `.cache/chromium/src`.

Each statement about existing code is marked **F** (found in this tree or in the Chromium 160 checkout) or **U** (not verified). Everything else is proposed.

Read with: `docs/plans/customization-v0.2.md` (the steps), issue #280 (the CLI's decisions), `research/customization/sync-design.md` (trust, secrets, what never syncs), `native/core/command/README.md` (actors and grants).

## 0. The design in one page

- **One channel.** The `crescent` tool talks to the running browser over a per-user local socket. The browser writes a small endpoint file in its data folder that names the socket and holds a token made at each launch. Requests and replies are one JSON object per line, versioned.
- **One dispatcher.** Every request, whether it comes from the CLI, from an agent chat or later from AppleScript, enters one `ControlDispatcher` in the browser. It checks the grant, shows the browser's own prompt when a grant is missing, runs the verb, and writes one line to the script log.
- **Actors.** CLI requests are the `script` actor, named `cli`. Requests from a chat Crescent started are `script`, named `chat`. `agent` stays reserved and denied (**F** `native/core/command/policy.h`).
- **Two kinds of verbs.** Plural nouns (`tabs`, `spaces`, `pins`, `folders`, `commands`, `config`) act on Crescent's own things. The page verbs use agent-browser's words unchanged (`snapshot`, `click @e1`, `tab new`, …).
- **Pages run inside the browser.** Page verbs go through Chromium's DevTools agent host in-process, with a fixed list of protocol methods. No debugging port or pipe is opened, and no caller can send a protocol message of its own.
- **Three things can never come out of this channel:** cookies, passwords and sync keys. Section 2.8 lists how each path is closed.
- **Agent chats** speak ACP to harnesses the person already installed. Crescent starts nothing until a chat is opened, runs no model, and gives the agent the same channel as the CLI. Every browser action still needs the browser's own prompt.

---

# Part A. Step 4: the control channel and verbs

## 1. What exists today

| Claim | Status |
| --- | --- |
| Step 1 adds a `crescent` tool in the app bundle with a self-describing command table, `commands --json`, `config check`, `skills` | **U** being built on `v0.2/cli-skills`; not read. File names below that touch it are proposals to align with that PR |
| The command layer has actors `user import sync script agent`, a deny-by-default grant table, a journal and per-actor undo | **F** `native/core/command/{command,policy,layer}.h` |
| The browser has no executor for the command layer; changes are tagged with `ScopedChangeOrigin` instead | **F** `chromium/crescent/change_origin.h`, `chromium/crescent/content_blocking_policy.h:16` |
| The grant table names sync ops (`node.create`, …) and collections, not CLI verbs | **F** `native/core/command/policy.h` |
| Stable command ids, append-only | **F** `native/core/config/command_registry_table.h`, `native/core/config/command_ids.lock` (126 ids) |
| An id maps to a browser command number; actions have number 0 | **F** `chromium/crescent/command_registry.h` (`CommandNumber`, `CommandStringId`) |
| A command runs with `chrome::ExecuteCommand(window, number)` | **F** `chromium/crescent/command_bar.cc:2362` |
| Spaces: pref `crescent.workspace_registry`; `CreateSpace`, `RenameSpace`; `SwitchSpace(browser, id)`, `ActiveSpace(browser)` | **F** `chromium/crescent/workspace_registry.h`, `workspace_commands.h:381-384` |
| Folders: pref `crescent.sidebar_folders`; `CreateSidebarFolder`, `MoveSidebarFolder`, `RenameSidebarFolder`; `DeleteFolderNow(profile, id)` | **F** `chromium/crescent/folder_registry.h`, `space_menu.h:82` |
| Pins: `RetainedProfilePins(profile)` reads them without a window; `AddUnloadedSpaceTabs(window, specs, space)` makes them; `MovePinToFolder`, `MoveTabsTo(tabs, MoveTarget)`, `ToggleFavorite` | **F** `chromium/crescent/window_pins.h`, `space_menu.h:86-93`, `workspace_commands.h:228,307-316`, `keyboard_parity.h:17` |
| Per-tab data: `TabSpace`, `SetTabSpace`, `TabFolder`, `SetTabFolder`, `TabArchiveIdentity`, `SavedURL`, `SetPinName` | **F** `chrome/browser/ui/tabs/crescent_stash.h` (from patch 0004) |
| Cmd+W is `tab.archive` (`IDC_CLOSE_TAB`); a pin with a saved address unloads and stays | **F** `command_ids.lock`, `chromium/crescent/pin_state.h` (`PageCloseFor`) |
| Bulk archive refuses pins, Favorites and split panes | **F** `chromium/crescent/bulk_tabs.h:104` |
| Config reload: `ConfigService::Get()->ReloadAll()`; the service starts in `StartBrowserService(user_data_dir)` | **F** `chromium/crescent/config_service.h:177,205`, patch `0004` line 294 |
| A sealed store keyed from the keychain | **F** `chromium/crescent/sync_sealed_store.h` |
| QA tools drive the browser over a loopback debugging port | **F** `tools/chromium-cdp-client.mjs` (refuses anything but `ws://127.0.0.1`), `tools/chromium-test-process.mjs:61` |
| Crescent removes Chromium's AI surfaces, including the actor stack; the no-AI smoke checks it | **F** `tools/chromium-no-ai-smoke.mjs:27-33` |
| No undo exists for pins, Spaces or folders | **F** (search; only the theme editor's `look_history.h`) |
| AppleScript | **F** `plan.json` SCOPE-12: "Local CLI/URL scheme alongside Arc-compatible AppleScript; no remote Hub control". No AppleScript code found |

## 2. How the CLI talks to the browser

### 2.1 The four options

| Option | For | Against | Verdict |
| --- | --- | --- | --- |
| **Unix socket, per-launch token** (named pipe on Windows) | Attaches to a browser that is already running. Peer user id is checkable (`net::UnixDomainServerSocket::AuthCallback` gives `Credentials{process_id, user_id}`, **F** `net/socket/unix_domain_server_socket_posix.h:37-46`). Any language can speak it. The CLI stays a small portable binary with no Chromium in it. Chromium already does this for its single-instance check (**F** `chrome/browser/process_singleton_posix.cc`: socket, cookie, symlink in the data folder). | We own the framing and the versioning. | **Chosen** |
| Mojo over a named platform channel (`mojo/public/cpp/platform/named_platform_channel.h`, **F**) | Typed interfaces. | The CLI would have to link `base` and Mojo, and Mojo's wire format is tied to the build. The CLI in the bundle can be newer than the running browser after an update, so the two must tolerate each other. Scripts in other languages could not connect. No authentication beyond the file mode. | No |
| DevTools `--remote-debugging-pipe` (**F** `content/browser/devtools/devtools_pipe_handler.h`) | Existing, complete. | The pipe is two descriptors the *parent* passes at launch, so nothing can attach to a browser the person started from the Dock. It is the whole protocol: `Network.getAllCookies` and `Storage.getCookies` exist (**F** `third_party/blink/public/devtools_protocol/domains/{Network,Storage}.pdl`), and a pipe client is trusted. It knows nothing of Spaces, pins or grants. | No, as a channel. Its in-process half is used for pages (section 4) |
| AppleScript | Arc scripts could be ported. | macOS only. The system asks once per calling app and then never again, so there is no per-verb or per-site prompt. No streaming, no JSON. | Not the channel. Later a thin front end onto the same dispatcher, actor `script:applescript` (section 2.9) |

### 2.2 Where the socket is, and which browser is targeted

A Unix socket path is limited to 104 bytes on macOS, and a `--user-data-dir` can be longer. So the socket does not live in the data folder; a pointer does. This is what `ProcessSingleton` does (**F** `process_singleton_posix.cc:1045-1065`).

```
<run dir>/                         0700, owned by the user
  <pid>.sock                       0600, the listening socket
  <pid>.json                       0600, {"pid","userDataDir","bundleId","channel"}   no token

<user data dir>/Crescent Control/  0700
  endpoint.json                    0600, written at each launch, removed at quit
  grants                           sealed store (section 2.6)
  script-log.jsonl                 0600 (section 2.7)
  sessions/<id>/                   temporary files of page sessions
```

`<run dir>` is the user's own temporary folder plus `crescent-control`: on macOS `confstr(_CS_DARWIN_USER_TEMP_DIR)`, on Linux `$XDG_RUNTIME_DIR/crescent`, else `/tmp/crescent-<uid>` (created 0700, refused if owned by anyone else or a symlink). The abstract socket namespace on Linux is never used, because it has no file mode.

`endpoint.json`:

```json
{"v":1,"pid":4312,"socket":"/var/folders/…/T/crescent-control/4312.sock",
 "token":"<32 random bytes, base64url>","protocol":{"min":1,"max":1},
 "browser":"0.2.0","startedAt":"2026-12-13T09:14:02Z"}
```

**Which browser a call reaches**, first match:

1. `--user-data-dir <path>`
2. `CRESCENT_USER_DATA_DIR`
3. `CRESCENT_CONTROL_ENDPOINT` (the path of an `endpoint.json`; Crescent sets it for agents it starts)
4. the default data folder of the app bundle the tool sits in. A `.dev` copy has its own, so a test copy's tool never reaches the person's own browser, and the reverse (**F** the hazard in the memory note "Test copy identity hazard").

The fourth rule is not used when the app names the release's data folder, `Crescent`, and is not `com.crescentbrowser.macos`, as a build of an older source tree can.

There is no guessing. If the chosen data folder has no live browser, the call fails with `not_running` and lists what `crescent instances` finds in `<run dir>`. The tool never starts the browser on its own; `crescent launch` (later) does that on request.

**Which Profile:** `--profile <name or directory>`; otherwise the Profile of the normal window used most recently. A private window is never a target, and a Profile that is not loaded is not loaded for a script (`profile_not_open`).

### 2.3 Authentication

Three checks, all required:

1. **File modes.** The run dir is 0700, the socket and `endpoint.json` 0600. The browser refuses to start the listener if any of them is a symlink or has another owner.
2. **Peer user.** The `AuthCallback` accepts a connection only when `Credentials.user_id == geteuid()`.
3. **Token.** The first line a client sends must carry the token from `endpoint.json`. It is compared in constant time. A wrong token closes the connection, and five wrong tokens from one process id close the listener for 30 seconds. A connection that closes without a hello (`instances`, and `status` when it looks for running browsers) does not count.

The tool checks the same things from its side. It opens each folder, checks it on that descriptor and opens the files from it. It takes only a socket called `<pid>.sock` after the process the endpoint names, in a folder that is the person's own, mode 0700 and no link, and checks the socket there. `<pid>.json` beside it must name the data folder the endpoint file is in, so that a process id used again by another data folder's browser does not get the token. That folder need not be the tool's own `<run dir>`: a script that cron, `su` or ssh started can have another `XDG_RUNTIME_DIR` than the browser. Only `instances` looks in the tool's `<run dir>`. The token is sent only when the system says the person's own user (on macOS and Linux, that process) is listening. The folder checks look at the last folder only: a link higher up is followed, and `connect` finds the socket by its path again. So it is the check of who is listening, not the folder check, that keeps the token from anyone else.

The token is what stops a same-user process that can reach the socket but cannot read the data folder, such as a sandboxed app or one of Chromium's own renderers. It also ties a connection to this launch.

What authentication does **not** do: tell one of the person's own programs from another. Every unsandboxed program the person runs can read `endpoint.json`. That is why reading tabs, closing things and touching pages need a click in the browser (section 2.6), and why the three secrets are closed off whatever was granted (section 2.8).

### 2.4 The wire format

UTF-8, one JSON object per line, no embedded newlines. A request line is at most 1 MiB (uploads later use a separate framed transfer). A reply is at most 32 MiB. One connection handles one request at a time; a client may open several.

**Hello** (first line each way):

```json
→ {"v":1,"hello":{"token":"…","client":{"name":"crescent","version":"0.2.0"},"chat":null}}
← {"v":1,"ok":true,"data":{"connection":"<random id>","browser":"0.2.0","protocol":{"min":1,"max":1},
                           "profiles":[{"dir":"Default","name":"Personal","active":true}]}}
```

`connection` is a random id the browser makes for this connection. The browser never logs it, the CLI never prints it, no request carries it, and it ends with the connection.

**Request and reply:**

```json
→ {"v":1,"id":"1","verb":"tabs.list","args":{"space":"Work"},
   "target":{"profile":"Default"},"session":"default","cause":"r-7f3a","wait":true}
← {"v":1,"id":"1","ok":true,"data":{"tabs":[…]}}
← {"v":1,"id":"1","ok":false,"error":{"code":"grant_required","message":"Reading tab addresses needs your OK in Crescent.",
                                      "grant":"tabs.read","prompt":"timed_out"}}
```

- `verb` is the dotted name from the verb table (section 3.1). `args` is an object checked against that verb's schema; an unknown key is `bad_args`, never ignored.
- `cause` is one id per CLI run, so the log groups a script's calls. The CLI makes it; a wrapper can pass `CRESCENT_CAUSE` to group several calls. No grant depends on it.
- Every reply to a request carries its `id`, a refusal too; the CLI takes no other.
- `wait` says whether to hold the request while a prompt is open (default true, at most 60 seconds).
- While a request waits, the browser may send progress lines: `{"v":1,"id":"1","event":"prompt_shown","data":{"grant":"tabs.read"}}`. The CLI prints "Waiting for you to allow this in Crescent…" on stderr.

**Versions.** `v` is the major version. Within a major version, fields are only added. The CLI in the bundle can be newer than a browser that has not restarted since an update, so a client must accept a browser whose `protocol.max` is lower than its own and send nothing that version lacks. A major mismatch is `version_mismatch`, and the message names the tool inside the running app.

**What the CLI prints.** With `--json`, every verb prints one object, in agent-browser's shape:

```json
{"success":true,"data":{…}}
{"success":false,"error":"Reading tab addresses needs your OK in Crescent.","code":"grant_required","grant":"tabs.read"}
```

**U:** the `success`/`data`/`error` envelope is from memory of agent-browser's README. The two pages fetched for this design document `code` on failures and fields such as `data.result` and `refsValid`, but not the envelope itself. PR 4.7 writes it as described here and pins it with the tool's tests (section 6). No recording of a real agent-browser is in the repository, so it is still unconfirmed.

### 2.5 Errors

Exit codes: `0` done, `1` the verb failed, `2` wrong usage (prints help, runs nothing), `3` no browser got the request (so a script may run it again), `4` refused (grant missing or denied, or a policy refusal: `never_allowed`, `command_not_runnable`, `eval_not_allowed`), `5` version mismatch, `6` an act's input was sent and it is not known that the act was done (the reply has `"confirmed": false`).

| Code | Meaning |
| --- | --- |
| `not_running`, `connect_failed`, `bad_token`, `version_mismatch` | channel |
| `connection_lost` (exit 1) | channel: the connection closed after the request was sent, so the browser may have acted |
| `bad_request`, `unknown_verb`, `bad_args`, `too_large` | shape |
| `grant_required` (with `grant`, and `prompt`: `shown`, `queued`, `timed_out`, `denied`, `blocked`), `never_allowed`, `not_for_scripts` (a command that closes tabs, unpins one, or works on split views) | permission |
| `profile_not_open`, `no_window`, `private_window` | target |
| `not_found`, `ambiguous` (with `candidates`), `not_archivable`, `last_space`, `invalid_name`, `limit_reached` | Crescent's own things |
| `unknown_command`, `command_not_runnable`, `command_disabled` | `commands run` |
| `busy` (a split view's picker is open in a window) | every verb that changes anything |
| `unknown_ref`, `tab_gone`, `tab_locked`, `tab_in_split`, `tab_pinned`, `tab_would_ask`, `site_not_allowed` (with `site`), `not_editable`, `read_only`, `disabled`, `not_checkable`, `option_not_found`, `not_multiple`, `element_covered`, `element_hidden`, `malformed_value`, `timeout`, `navigation_failed`, `secret_field`, `eval_not_allowed`, `eval_failed` (exit 1: the script threw, or gave back what JSON does not have), `unsupported` | pages. The names agent-browser documents are used as they are (**F** its commands page: `tab_gone`, `tab_locked`, `not_editable`, `read_only`, `disabled`, `malformed_value`, `not_checkable`, `option_not_found`, `ambiguous`, `not_multiple`) |
| `internal` | a bug; the message carries an id that is also in the log |

A message is one plain sentence saying what to do next. A refusal always names the exact grant (**F** issue #280: "A refused call returns a JSON error that names the exact grant").

### 2.6 Actors and grants

**Actors.**

| Caller | Actor | How the browser knows |
| --- | --- | --- |
| The `crescent` tool, or anything else that speaks the protocol | `script:cli` | default |
| A chat Crescent started (Part B) | `script:chat` | the hello carries `chat: "<chat id>:<secret>"`, a secret the browser made for that chat and put in the agent's environment |
| AppleScript, later | `script:applescript` | the Apple Event handler |
| anything claiming to be an agent | still `script` | `agent` is reserved and always denied (**F** `policy.cc`); `client.name` is metadata only (**F** issue #280) |

`script:chat` is a label, not a wall: another program of the person's could read the secret from the agent's environment. It exists so that grants given to a chat do not also go to every script, and so the log and the prompt can say which chat asked.

Each write a verb makes runs inside `ScopedChangeOrigin(ChangeActor::kScript, "cli")` (**F** `change_origin.h`), so existing code that tells the person's changes from others' (sounds, Archive records, content-blocking's refusal) sees a script.

**Why a new grant table.** The existing table grants sync ops. With no executor in the browser, a CLI verb cannot be turned into ops today. So step 4 adds a table of **capabilities** beside it, under the same rule: only a `user` actor edits it. Each verb also records the ops it stands for (`ops: ["node.create"]`), so that when the executors exist, the same request also goes through `CommandLayer::Apply` and the two tables are checked together.

**Capabilities.**

| Capability | Covers | Default |
| --- | --- | --- |
| `status` | `status`, `instances`, `commands list`, `log` | granted |
| `config.reload` | `config reload` | granted |
| `structure.read` | Spaces, folders and pins by name and structure. A pin's address and page title are left out unless `tabs.read` is granted | granted |
| `open` | open a URL in a new tab; `tab new`; `tab close` and `close --tabs` for tabs the session opened | granted |
| `spaces.write` | create a Space, switch Space | granted |
| `pins.add` | add a pin, create a folder | granted |
| `commands.safe` | `commands run` for ids of class `safe` (section 3.4) | granted |
| `tabs.read` | tab and pin addresses and titles | **prompt** |
| `tabs.close` | close, archive: anything the person had open, a tab a session adopted too | **prompt** |
| `tabs.adopt:<tab>` | `tab adopt <id\|active>`: a page session is given that one tab | **prompt**, asked each time, never stored |
| `organize` | move tabs, pins and folders; mute | **prompt** |
| `commands.all` | `commands run` for ids of class `ask` | **prompt** |
| `page.read:<site>` | `snapshot`, `get`, `is`, `wait`, `screenshot` on that site in the person's Profile | **prompt**, per site and Profile |
| `page.act:<site>` | the above plus `click`, `fill`, `type`, `press`, … | **prompt**, per site and Profile |
| `page.record` | `record start`: film pages into a video ([page-recording.md](page-recording.md)). Never offered for always | asked |
| `record.control` | what follows, for a recording a script was allowed to start | granted |
| `page.isolated` | every page verb, and `eval`, in a throwaway session (section 4.3) | granted |

The defaults are the ones issue #280 decided. Moves are behind a prompt because nothing can undo them yet.

**Never, whatever is granted** (`never_allowed`): cookies, passwords, autofill data, sync keys, the Recovery Kit, account and sync verbs, Profile create or delete, installing an extension, history, the grant table, any approval of code (sync-design 5.2 rule 5), `chrome:` pages, and raw protocol messages.

**The prompt.** A dialog owned by the browser window, built with views (`chromium/crescent/control_prompt.{h,cc}`).

```
A script wants to see your tabs' addresses and titles
Asked by: "crescent", as it calls itself
Started from: /System/Applications/Utilities/Terminal.app/Contents/MacOS/Terminal (pid 4302), as the system reports it
Program: /Applications/Crescent Browser.app/Contents/MacOS/crescent
Process ID: 4312
Profile: Personal

     [ Always allow ]   [ Allow all scripts until I quit ]   [ Allow once ]   [ Not now ]
```

- The default button is **Not now**, the rightmost, where macOS habit sends a click; **Always allow**, the broadest lasting grant, is the leftmost. Allow buttons take no input for the first 500 ms (`views::InputEventActivationProtector`, **F** `ui/views/input_event_activation_protector.h`), so a key or a click already on its way cannot approve. The time runs from when the dialog is in view and has the keyboard, not from when it was asked for, and again each time it comes back into view. A window that has a dialog or a sheet of its own is waited for: a second sheet would wait unseen behind it and then appear where the pointer is.
- "Started from" is what the system reports of the caller: on macOS the app it holds responsible for the process (`responsibility_get_pid_responsible_for_pid`), else the parent; on Linux the parent. It names what a person knows, since the program that connects is usually the `crescent` tool. It is the whole path of the program's file (`proc_pidpath`, `/proc/<pid>/exe`), because any program can be given another's name; a path longer than 1024 bytes keeps its beginning and its end and loses the middle. With no file (another user's process, or a deleted one) it is the name alone, marked as the program's own. It is in the script log too. It is not checked further and keys no grant.
- The window is of the request's Profile first, then one on screen before a minimized one, then one without a dialog. For `commands run` it is the window the command runs in.
- How long each button lasts (the owner's answer to question 18). The `cause` is never the key of a grant: the client chooses it and `log` shows it, so another script could copy it.
  - **Allow once** lasts for one connection (the `connection` id of the hello, so one CLI run). This is the rule for `tabs.read`, `tabs.close`, `organize` and `commands.all`.
  - **Allow all scripts until I quit** lasts for this launch. The button says "all scripts" because the grant goes to the actor `script:cli`, which is every script.
  - **Always allow** is stored. A site has no such button.
  - A chat (Part B) will have **Allow for this chat**. It is not built.
- **Page grants** (`page.read:<site>`, `page.act:<site>`), from PR 4.7 on. The button reads **Allow for this script session**, with a line under it saying when it ends.
  - The grant belongs to a page session and is keyed by a secret that the browser makes when the session starts. The secret is given only in that reply, printed as an `export` line. It is never in argv or in the script log.
  - It covers that session, that site and that Profile. It ends when the session closes, on **Stop** or **Stop all scripts**, at quit, after 15 minutes without use, or after 4 hours at most.
  - The tool prints it as `export CRESCENT_SESSION_KEY=…` and sends it back from that variable. It is never an argument.
  - A caller without the secret gets a grant for its one connection, and the button reads **Allow once**.
  - The browser makes no hard check of the caller's terminal session. The log records the pid and the session.
- One prompt at a time, at most three waiting; the rest get `grant_required` with `prompt: "blocked"`. After **Not now**, the same grant is not asked again for ten minutes of this launch; Settings shows it under "Asked and refused" with an Allow button. Closing the prompt or its window counts as **Not now**. A prompt that nobody answers for 60 seconds goes away, and that is not a refusal. This holds for a request sent with `wait: false` too, which is answered at once with `prompt: "shown"`, or `"queued"` when its question is not on screen yet. A request that needs a grant while the stored grants are still being read (macOS may be asking for the keychain's password) waits at most the same 60 seconds, `wait: false` included, and is then refused with `prompt: "timed_out"`. When there is no normal window to ask in, the request is refused and no window is opened.
- The prompt has no verb, is not a web page, and is not in any tab a page session can attach to. It is not reachable through the socket.

**Storage.** `<user data dir>/Crescent Control/grants`. A plain file could be edited by the very script it limits, so forging or editing it must need a secret that a program of the person's cannot get without the person's approval. What gives that differs by system.

- **macOS.** The whole table is sealed with AES-256-GCM. The key is 32 random bytes that Crescent keeps in a Keychain item of its own (service `Crescent Control Grants`, one for each data folder, the folder's path as the account), never in the file. It is apart from Chromium's "Safe Storage", and nothing in the file is taken as the key or as proof of it. A fixed label, the data folder and the file's number are authenticated with the table.
  - **One keychain.** The item is in the person's login keychain, opened by its path, `Library/Keychains/login.keychain-db` under the home folder the password database gives, and named to every call. The search list, the default keychain and `HOME` are never asked: a program of the person's can change all three without a question.
  - **Only Crescent's own item.** Before the value is asked for, the item's partition list must be exactly this copy's signing identity (`teamid:<team>`, or `cdhash:<hash>` for an ad-hoc copy) and its access list must trust no other program. A trusted program is compared by its code requirement (`SecTrustedApplicationCopyRequirement` against this copy's designated requirement), never by its path: macOS runs a copy from a disk image or from Downloads from a new path at each launch. The partition list's entry must hold that one authorization and nothing else. An access list that does not read counts as another program's. A program can replace the item's value, or make an item of its own, without any question, and then the partition list names that program. Such an item is not read (so nobody is asked), the file is treated as bad, Settings says so, and the next change the person makes deletes it and keeps a new key in a new item. Both lists are looked at again after the value is read. An ad-hoc test copy has a new identity after each rebuild, so it takes its own item for another program's.
  - **Writes.** Crescent's own item is changed in place. The new number goes to the item before the file is written, so no file is ever newer than the item's number, and a file numbered above it is refused. A stop between the two leaves a file older than the number, which is refused. A write that fails for any reason but a locked keychain deletes the saved file and drops the item, so that nothing removed comes back.
  - **A change that waits.** A change that removes something deletes the saved file before the key is asked for, so it holds at the next start even if the system never answers. When the keychain is locked or the person cancels its password, nothing more is asked of it (no second dialog), and Settings says that the change is not saved yet. A quit before it is saved loses every "always" grant of a table whose file was deleted: each has to be allowed again. A save that is only under way says nothing.
    - The task that failed reports whether the keychain was unlocked at that moment. **Locked:** Settings says to unlock it, and Crescent saves on the system's notice of an unlock, or when a look every 30 seconds, which asks the person nothing, finds it unlocked. **Unlocked** (the person said no): nothing is retried while the keychain stays unlocked, and the next change saves both; if a later look finds it locked, the wait turns into one for an unlock, and the unlock after it saves (and may ask again). A notice that arrives during a save is taken as that save's. One that is delivered only after such a save has failed can still start one more try.
    - The notice comes from one callback (`SecKeychainAddCallback`), added once a process, never removed and given no context: the system hands a notice to a timer that removing the callback does not cancel. It listens to the item's keychain only.
    - A file that was never read (the keychain was locked at the start) is read before it is written over. A removal made first deletes it, so the whole saved list goes, and Settings says so. A removal made while it is being read discards what the read gives.
- **Linux.** A plain file, mode 0600. The secret service hands its secrets to any program of the person's, so sealing would not protect the file. Any program the person runs can edit it, and the manual and Settings say so.

With `--use-mock-keychain` (tests, QA copies) nothing is stored: no file is read or written and "always" lasts until quit, because there is no key there that a program could not know. The key is asked for only when there is a file to read or a grant to write.

A file that does not open (forged, changed, another key, another data folder, another number, not a regular file of the person's own with one name) is treated as empty and reported in Settings. A locked Keychain leaves a file that has not been read as it is, unless the person removes something.

**Known limits.** A program that swaps the item between Crescent's check and its read can make a stray Keychain password dialog naming Crescent's grants item appear: the person should deny it. What is then read is not used. A removal made while the keychain is locked, with Crescent quit before it is unlocked, can be undone by a copy of the old file that a program kept. Crescent does not delete the item to close this: the delete begins with the same look-up as the read, which can show the unlock dialog a second time.

```json
{"v":1,"grants":[
  {"actor":"script:cli","cap":"tabs.read","since":"2026-12-13T09:20:11Z"},
  {"actor":"script:chat","cap":"organize","since":"…"}]}
```

The file holds "always" grants alone. A site cannot be allowed "always" (open question 3), so no `page.*` grant is ever stored, and a file that holds one is not read.

**Settings › Advanced › Scripts** lists the switch for the channel, the granted capabilities with a Remove button each (sites too, once page verbs exist), what was refused, and the recent activity (section 2.7). Only this page and the prompt write the table.

### 2.7 The script log

`<user data dir>/Crescent Control/script-log.jsonl`, 0600, kept to three files of 1 MiB. One line per request, written before the reply is sent:

```json
{"seq":812,"at":"2026-12-13T09:20:14.118Z","actor":"script:cli","client":"crescent 0.2.0","pid":4312,"exe":"crescent",
 "chat":null,"cause":"r-7f3a","verb":"page.click","profile":"Default","tab":"t2","site":"https://github.com",
 "verdict":"ok","code":"","ms":41}
```

- `from` and `from_pid`, when the system told what started the caller: the whole path of its file, cleaned, or its name marked as the program's own.
- `verdict` is `ok`, `error`, `denied`, `asked` (a prompt was shown; `code` then says how it ended), or `not_loaded` (refused because the stored grants had not been read: nobody was asked and nothing was decided).
- A line of `commands run` also has `command`, the id, when it is one of the registry's.
- **No content.** Never typed text, page text, full addresses, script source or results. `fill` and `type` record the length; `eval` records the length and a SHA-256; `open` records the site only.
- Settings shows the last 200 lines grouped by `cause`, with "Stop this script" (closes that client's connections and ends its "this time" grants). `crescent log --json` prints the same lines. PR 4.3 built the list in Settings and PR 4.4 `crescent log`, which leaves `site` out without `tabs.read`; "Stop this script" came after 0.2's other parts (`docs/implementation-status.md`).
- It never syncs (**F** sync-design 2.3 row 21: tier D).

### 2.8 Cookies, passwords and sync keys

No verb returns any of them. The paths that could leak them sideways, and how each is closed:

| Path | Closed by |
| --- | --- |
| A client sends its own protocol message (`Network.getAllCookies`) | There is no pass-through. The browser sends a fixed list of methods (section 4.6); a unit test fails if the code names a method outside the list |
| `eval "document.cookie"`, or reading tokens in page storage | `eval` does not run in the person's Profile at all in step 4 (section 4.5). It runs only in throwaway sessions, which hold none of the person's cookies |
| A script opens a sign-in page, the password manager fills it, the script clicks (which counts as the person's gesture) and reads the field | While a script controls a tab: password and payment autofill are off for it (`ChromePasswordManagerClient::IsFillingEnabled`, **F** declared in `chrome/browser/password_manager/chrome_password_manager_client.h:147`; the exact places are in "Not verified"), and `get value`, `get attr value` and `get html` refuse or blank a password field (`secret_field`) |
| `chrome://settings/passwords`, `chrome://password-manager`, the Hub's pages, the account pages | `MayAttachToURL` allows only `http` and `https`, and refuses Crescent's account origin (**F** `chromium/crescent/cloud_endpoints.h` has the hosts) and the local Hub's address |
| A screenshot of a password manager extension's popup | Page sessions attach to tabs only; an extension popup is not a tab, and `chrome-extension:` is refused |
| Files: `Cookies`, `Login Data`, `Crescent Sync/` | The channel has no file verb, and the browser never opens a path a client names (screenshots and downloads are handed over as bytes or by the CLI's own copy; section 4.7) |
| `commands run` of something that reveals data | Command classes (section 3.4): `browsing_data.clear`, `profile.show_menu` and the like are `never` |
| Keychain secrets of step 5 (`{secret:NAME}`) | No verb reads them; an agent's environment never gets `CRESCENT_SECRET_*` |

### 2.9 AppleScript, later

SCOPE-12 keeps "Arc-compatible AppleScript". It becomes a second front end: an Apple Event handler that builds the same request and calls the same `ControlDispatcher` with actor `script:applescript`. It gets the same grants, prompts and log. It is not part of step 4.

### 2.10 The switch

`settings.toml`: `[scripts] control = true`. Pref `crescent.control.enabled`. Off: no socket, no endpoint file, `not_running` with the hint "The control channel is off in Settings › Advanced › Scripts". Recommended default: **on** in the v0.2.0 release (issue #280 wants an agent to be useful on first use), and off on `next/v0.2` until step 4's own QA passes. A managed or locked-down install can keep it off.

## 3. Verbs for Crescent's own things

### 3.1 The verb table

One table, read by the CLI and the browser, in the style of `command_registry_table.h`:

```
// native/core/control/verbs_table.h
CRESCENT_VERB("tabs.list",   "tabs list",   kRead,  "structure.read", "",            "List the tabs of a Profile", …args…)
CRESCENT_VERB("tabs.archive","tabs archive",kWrite, "tabs.close",     "tab.archive", "Archive Today tabs", …)
```

Fields: the dotted name, the words typed, read or write, the capability, the command id it matches (may be empty), a summary, the arguments with types, examples. Step 1's `commands --json` and `--help --json` print it, so a new verb is described without more work. A lock file (`verbs.lock`, append-only, checked by ctest) keeps released names from changing, as `command_ids.lock` does.

### 3.2 Names, ids and the clash with agent-browser

agent-browser owns the word `tab` (`tab`, `tab new`, `tab t2`, `tab close`) and `open`. So:

- **Plural groups are Crescent's own things:** `tabs`, `spaces`, `pins`, `folders`, `commands`, `config`.
- **Singular `tab`, and every other page word, means what agent-browser means** (section 4).

Ids in replies:

| Thing | Id | Also accepted |
| --- | --- | --- |
| Tab, pin | its identity, a lowercase UUID (**F** `TabArchiveIdentity`, `RetainedPin::identity`) | a unique prefix of 8 or more characters; `t3` for a tab of the caller's page session; `active` |
| Space | UUID (**F** registry) | its name; `active` |
| Folder | UUID | a path of names, `Code/Reviews` (as sync-design 2.1 writes `pin_to`) |

A name is matched exactly, then without case if that is unique. Two matches is `ambiguous` with the candidates and their ids.

### 3.3 The verbs

Every verb takes `--json`, `--profile`, and prints a short table without `--json`.

| Typed | Does | Capability | Command id | Browser code |
| --- | --- | --- | --- | --- |
| `tabs list [--space S] [--today] [--pinned] [--older-than 7d] [--urls]` | Tabs of the Profile: id, window, Space, folder, pinned, favorite, loaded, muted, last viewed, split; `url`, `title` and a pin's `name` only with `tabs.read` (else `"redacted":["url","title"]`). Nothing asks for that unless `--urls` is given: without it no request could bring up the question | `structure.read` (+ `tabs.read`) | none | `TabStripModel` of each normal window; `TabSpace`, `TabFolder`, `TabViewedMs` (**F** `crescent_stash.h`) |
| `tabs open <url> [--space S] [--background] [--window new]` | A new Today tab. `http`, `https` only | `open` | like `tab.new`, without the Command Bar | `chrome::AddTabAt` (**F** `chrome/browser/ui/browser_tabstrip.h:45`), then `SetTabSpace` |
| `tabs close <id…>` | What Cmd+W does to each: a Today tab goes to the Archive; a pin, a tab in a split view and a page that asks before it is left are left open | `tabs.close` | `tab.archive` | `TabStripModel::CloseWebContentsAt` with the user-gesture close type |
| `tabs archive <id…>` | The same, but refuses pins, Favorites and split panes (`not_archivable`), so a clean-up script cannot unload pins by mistake | `tabs.close` | `tab.archive` | `CanBulkArchiveTab` (**F** `bulk_tabs.h:104`) |
| `tabs move <id…> --space S [--folder F] [--pin]` | Move to a Space, optionally into a folder as pins | `organize` | none (the Move to panel) | `MoveTabsTo(tabs, MoveTarget{space, folder, pin})` (**F** `workspace_commands.h:307-316`) |
| `tabs mute <id…> [--off]` | Mute or unmute | `organize` | none | `SetTabAudioMuted` (**F** `chrome/browser/ui/tabs/tab_muted_utils.h:34`) |
| `spaces list` | id, name, icon, colour, active in which window | `structure.read` | none | pref `crescent.workspace_registry` |
| `spaces new <name> [--switch]` | Create a Space, without the dialog | `spaces.write` | `space.create` | `CreateSpace` (**F** `workspace_registry.h`), then refresh every window |
| `spaces switch <S> [--window W]` | Show that Space in the window | `spaces.write` | `space.select_N`, `space.next` | `SwitchSpace` (**F** `workspace_commands.h:384`) |
| `pins list [--space S] [--folder F] [--urls]` | Pins and Favorites in order, with folder paths; `url`, `title` and `name` as for `tabs list` | `structure.read` (+ `tabs.read`) | none | `RetainedProfilePins(profile)` (**F** `window_pins.h`) |
| `pins add <url> [--space S] [--folder F] [--name N] [--favorite]` | A new unloaded pin | `pins.add` | none | `AddUnloadedSpaceTabs` with a `SpaceTabSpec` (**F** `space_menu.h:86-93`) |
| `pin [<tab>] [--folder F]` | Pin an open tab (default: the session's active tab), into a folder | `organize`; `pins.add` for a tab the session opened (a pin of a tab the person had open is a move, and nothing can undo it yet) | `tab.toggle_pin` | `TabStripModel::SetTabPinned`, then `MovePinToFolder` (**F** `workspace_commands.h:228`) |
| `pins move <id> [--space S] [--folder F]` | Move a pin | `organize` | none | `MovePinToFolder`, `MoveTabsTo` |
| `folders list [--space S]` | The tree | `structure.read` | none | pref `crescent.sidebar_folders` |
| `folders new <name> [--space S] [--parent F]` | Create | `pins.add` | none | `CreateSidebarFolder`, `MoveSidebarFolder` (**F** `folder_registry.h`) |
| `folders move <F> --parent <F2 or "">` | Re-parent | `organize` | none | `MoveSidebarFolder` |
| `commands list` | Step 1's `commands --json`, plus each id's run class | `status` | none | portable table |
| `commands run <id> [--window W]` | Run a command by its stable id | `commands.safe` or `commands.all` | the id itself | `CommandNumber(id)` → `chrome::ExecuteCommand` (**F**) |
| `config reload` | Read the config folder again now; replies with what `config check` would say | `config.reload` | none | `ConfigService::ReloadAll()` (**F**) |
| `status`, `instances`, `log` | The running browser, the known browsers, the script log | `status` | none | |

Not in step 4: deleting a Space, a folder or a pin; renaming; reordering within a list (pin order is not carried between windows today, **F** the apply-side notes); `theme apply`, `split`, `keys` (gathered in issue #280; each is one more row of the table and can follow). **`notify` is not built** (the owner skipped use case 20).

### 3.4 Classes for `commands run`

The registry holds 126 ids, from `page.reload` to `browsing_data.clear` and `app.quit`. A side table gives each a class, and ctest fails when an id has none:

| Class | Examples | Needs |
| --- | --- | --- |
| `safe` | `sidebar.toggle`, `space.next`, `split.create`, `zoom.in`, `page.reload`, `settings.open`, `archive.show` | `commands.safe` |
| `ask` | `url.copy_clean` and the other copy commands (they write the clipboard), `downloads.open` (it shows file names and where they came from). `tab.archive`, `today.clear`, `window.close`, `tab_group.close`, `split.close_pane` and `tab.toggle_pin` (unpinning closes the copy of the pin that is a pane in another window) are class `ask` too, but a script may not run them: `not_for_scripts`, since scripts close tabs with `tab close` or `tabs close`. Every `split.*` command is `not_for_scripts` too, whatever its class: split views are the person's | `commands.all` |
| `never` | `app.quit`, `browsing_data.clear`, `profile.show_menu`, `devtools.*`, `page.save_as`, `page.print*`, `file.open`, `window.new_private` | refused: `never_allowed` |

Commands with no number (actions such as `split.add_left`; **F** number 0 in `command_registry.h`) run through `RunCommandById` (`command_bar.cc`), the same code a `run` entry of the config folder uses. PR 4.3 built this with `commands run`.

## 4. Page automation in agent-browser's syntax

### 4.1 What ships in step 4

Facts about agent-browser's syntax come from its README and commands page, read on 2026-12-13 (**F** there). Where the two pages did not say, this is marked **U**.

**Step 4:**

| Group | Verbs |
| --- | --- |
| Go | `open <url>` (aliases `goto`, `navigate`), `back`, `forward`, `reload`, `close` |
| See | `snapshot`, `snapshot -i` |
| Act | `click`, `dblclick`, `fill <sel> <text>` (clears first), `type <sel> <text>`, `press <key>`, `hover`, `focus`, `select <sel> <value>`, `check`, `uncheck`, `scroll <dir> [px]`, `scrollintoview <sel>` |
| Wait | `wait <sel>`, `wait <ms>`, `wait --text`, `wait --url "**/x"`, `wait --load domcontentloaded\|load` (`networkidle` is not in v0.2, see 4.8) |
| Read | `get text\|html\|value\|attr\|title\|url\|count\|box`, `is visible\|enabled\|checked` |
| Find | `find role\|text\|label\|placeholder\|testid <action> [value]`, with `--name` and `--exact` |
| Capture | `screenshot [path] [--full]` |
| Tabs | `tab`, `tab new [url] [--label L]`, `tab <tN\|label>`, `tab close [tN\|label]` |
| Script | `eval <js>`, in throwaway sessions only |
| Global | `--json`, `--session <name>`, failures with `code` |

**Later** (each is a small PR on the same base): `snapshot --delta`, `screenshot --annotate`, `pdf <path>`, `upload`, `download` and `wait --download`, `frame`, `dialog`, `drag`, `mouse`, `keydown`/`keyup`, `wait --fn`, `wait … --state`, `find alt|title|first|last|nth`, `console`, `errors`, `batch`. `snapshot --delta` is left out of step 4 only because its output format was not on the pages read; it needs fixtures first.

**Never** (`unsupported`, with a sentence saying why): `cookies`, `storage`, `network`, `set headers|credentials`, `state`, `auth`, `clipboard`, `--cdp`, `--profile <path>`, `connect`, `trace`, `stream`, `chat`. These read secrets or open the raw protocol.

**Differences a script may notice,** all stricter:

- `open` navigates the session's active tab, as in agent-browser. With no tab yet, it opens one as `t1`. It never takes over a tab the person has open. When the active tab is one the person handed over, `open` needs `page.act` for the site it shows.
- `close` ends the session and detaches. It closes the tabs the session opened only with `--tabs`. That and `tab close` of such a tab need only `open`; `tab close` of an adopted tab needs `tabs.close`. The verb table holds `tabs.close` for `tab close`; the session code lowers it to `open` for a tab the session opened.
- Refs stop working after any change of the main document, back and forward included (`unknown_ref`, and `refsValid: false`). agent-browser keeps them when Chrome restores a cached document.
- Cross-site frames are shown as one line, not entered.

### 4.2 Sessions and tab ids

A session is an object in the browser, named by `--session` (default `default`) within one Profile. It holds:

- its tabs, each with an id `t1`, `t2`, … from a counter that never goes back, so an id is never reused (**F** agent-browser's rule);
- optional labels (start with a letter; letters, digits, `-`, `_`; never the form `t<N>`);
- the active tab;
- per tab, the last snapshot's refs.

The browser is the long-lived side, so there is no daemon: each `crescent` call is a short process, and the session waits in the browser. A session ends on `close`, after an hour without a call, or when the browser quits. Nothing of it is kept across a restart.

**Which tabs a session may touch:** only tabs it opened, and tabs the person handed over. `crescent tab adopt <id|active>` asks in the browser ("Let a script use the tab *Pricing – Acme*?") and gives the tab the next `tN`. This verb is Crescent's addition; nothing in agent-browser's syntax is changed by it.

Tabs a session opens are ordinary Today tabs in the window's active Space. They open in the background unless `--focus` is given.

### 4.3 Where it runs

| Where | Verdict |
| --- | --- |
| **The person's real windows and Profile** | **Default.** It is the reason to use Crescent for this and not agent-browser itself: the pages are the ones the person is signed in to. Guarded by a prompt per site |
| **A throwaway session**, `--isolated` | **Also in step 4.** An off-the-record context made for the session (`Profile::OTRProfileID::CreateUniqueForDevTools()`, **F** `chrome/browser/profiles/profile.h:98`, the same thing `Target.createBrowserContext` uses), in its own window. No cookies or sign-ins of the person's, nothing kept afterwards, no per-site prompt, `eval` allowed. Step 8's look tools use it |
| A separate, lasting automation Profile | **Not built.** It would be a second place where sign-ins pile up with nobody looking. A person who wants one can make a Profile named "Agents" and pass `--profile Agents`; nothing special is needed |

**The per-site prompt** (real Profile only). A site is scheme plus registrable domain (`net::SchemefulSite`, **F** `net/base/schemeful_site.h`).

```
A script wants to use pages on github.com
Asked by: crescent · started from Terminal (pid 4312) · tab "Pull requests"

It could read whatever you can see on github.com while you are signed in.

   (•) Read only          see the page, take pictures of it
   ( ) Read and control   also click, type and submit

     [ Allow until I quit ]   [ Allow for this script session ]   [ Not now ]
```

- There is no "Always allow" for a site in step 4 (an open question below).
- **Read only** is chosen to begin with. When a verb that acts was asked for and **Read only** is allowed, reading is granted and the verb is refused.
- The middle button reads **Allow once** for a caller without the session's secret (section 2.6).
- When a controlled tab goes to a site that was not allowed (the script clicked a link), the page loads as usual, but page verbs on it return `site_not_allowed` with the site, and the prompt is shown for that site.
- A frame from another site is one line in the snapshot (`- iframe "payment-frame" [ref=e3]`) and is not entered.
- Private windows are never used.

### 4.4 How the browser shows it

| Where | What |
| --- | --- |
| The tab's row in the sidebar | a small script mark, in the place the audio mark uses |
| The page | a thin accent border while a session is attached (Chromium has the same idea for its own actor, `chrome/browser/actor/ui/actor_border_view_controller.h`, **F**, which Crescent does not use) |
| The page bar | "A script is using this tab · **Stop**". Stop takes the tab from the session and ends what was allowed for its site, for the session and for single runs |
| The sidebar footer | "1 script connected" while any client has a session; its menu has **Stop all scripts**, which closes every connection and session |
| Settings › Advanced › Scripts | the activity list |

The person's own typing and clicking are never blocked. A throwaway session's window has the border and a title that says "Script session".

### 4.5 `eval`

- **Person's Profile: not available in step 4** (`eval_not_allowed`). Page JavaScript can read `document.cookie`, tokens in storage, and call the site as the person. No constraint on the script text can stop that, so the only honest rule is where it may run.
- **Throwaway session: allowed.** It runs in the page's main world with `Runtime.evaluate` (**F** `v8/include/js_protocol.pdl`): `awaitPromise`, `returnByValue`, no command-line API, not marked as a user gesture, ten seconds, result at most 1 MiB of JSON. The log records its length and hash.
- The read verbs (`get`, `is`, `find`, `wait --text`) never use the page's main world. They run fixed functions in an isolated world (`Page.createIsolatedWorld`, **F** `Page.pdl`), so a page cannot tamper with what the script is told, and `Runtime.enable` is never sent (a page can notice it).

**Decided in 4.10.** (1) The words are `open --isolated` and `tab new --isolated`; there is no `session start`. Later commands find the session by its name. (2) A name is one session of the Profile's, of either kind: `--isolated` for the name of an ordinary session, and `tab adopt` into a throwaway one, are refused. (3) A throwaway session that ended by anything but `close` keeps its name taken: the next call is `tab_gone`, since its script would otherwise go on in the person's Profile without knowing. (4) It ends with its last tab, its last normal window, Stop on any of its pages, Stop all, an hour with no call, `close`, the channel turned off, and quit. (5) Every tab in its windows is its own, whoever opened it, and a new tab never opens in a Peek there. (6) `Runtime.evaluate` is let through at three places, each by itself enough: the plan of the call, the reader, and the protocol client, which looks at the mark on the page's own browser context. A page never changes its context, so a tab that moves, an id that is used again or a window that is merged cannot carry a script to another page. (7) No extension the person allowed in private windows sees it, and it does not sign in with the computer's account or with a client certificate; all of this is for every context of that kind, those DevTools makes included (patch 0024). (8) Its downloads are refused until its own folder is there, and always where an organization says where downloads go or that each one asks. The download delegate asks a mark of the context, not a preference, which a policy would win over, before a download starts and again when it gets its place. Nobody is asked where to save. (9) The names in an object that `eval` gives are in alphabetical order. (10) A split view's picker that is open refuses starting one, as it does every other change. (11) `screenshot` writes a new file only: what is at the path stays, and the browser is not asked. A picture of a whole page is bounded as Crescent's own capture is (16 000 device pixels a side, 32 million in all), cut, and says so; its bytes are at most 24 MiB as base64. A page an organization protects from screenshots is `not_for_scripts`. One picture of a tab at a time, and none during an act. (12) With autofill off, no list of suggestions is shown at all in a controlled tab, a page's own `<datalist>` included: a script's keys could take one, and the lists have one door. What a person's page was filled with before it was handed over stays. Nothing is taken from a form that is sent from a controlled tab: no address, card or earlier entry.

### 4.6 Implementation inside the browser

**Chosen: Chromium's DevTools agent host, in-process.**

| Class or file | Use |
| --- | --- |
| `content::DevToolsAgentHost::GetOrCreateFor(web_contents)`, `AttachClient`, `DispatchProtocolMessage` (**F** `content/public/browser/devtools_agent_host.h:87,172,182`) | the per-tab protocol endpoint |
| `content::DevToolsAgentHostClient` (**F** `content/public/browser/devtools_agent_host_client.h`) | subclassed as `PageDevToolsClient`: `MayAttachToURL` → `http`/`https` and not a refused origin; `IsTrusted`, `MayReadLocalFiles`, `MayWriteLocalFiles`, `AllowUnsafeOperations` → false |
| `SimpleDevToolsProtocolClient` (**F** `components/devtools/simple_devtools_protocol_client/`) | base class: `AttachToWebContents`, `SendCommand`, `AddEventHandler` already written |
| `content::WebContentsObserver::PrimaryPageChanged` | drops refs on navigation |
| `WebContents::IncrementCapturerCount` (**F** `content/public/browser/web_contents.h:927`) | keeps a background tab drawing while a session reads or pictures it |
| `Profile::OTRProfileID::CreateUniqueForDevTools` | throwaway sessions |

**Built so far** (PR 4.7): `PageDevToolsClient` subclasses `DevToolsAgentHostClient` directly, not `SimpleDevToolsProtocolClient`, and the list (`native/core/control/page_rules.cc`) is empty, because no verb sends a method yet.

**The fixed list of protocol methods** (`kPageCdpMethods`; all **F** in `third_party/blink/public/devtools_protocol/domains/*.pdl` or `js_protocol.pdl`):

| Verb | Methods |
| --- | --- |
| `snapshot` | `Accessibility.getFullAXTree` (each node carries a `backendDOMNodeId`) |
| resolving `@eN`, a CSS selector or a `find` | `DOM.resolveNode`, `Runtime.callFunctionOn` in the isolated world |
| `click`, `dblclick`, `hover` | `DOM.scrollIntoViewIfNeeded`, `DOM.getNodeForLocation`, `Input.dispatchMouseEvent` |
| `fill`, `type`, `press` | `DOM.focus`, `Input.insertText`, `Input.dispatchKeyEvent` |
| `select`, `check`, `uncheck`, `get`, `is` | `Runtime.callFunctionOn` with fixed functions |
| `scroll` | `Input.dispatchMouseEvent` (wheel) |
| `wait --load` | `Runtime.callFunctionOn` with a fixed function that reads `document.readyState`; `networkidle` is not in v0.2: it would need `Page.setLifecycleEventsEnabled`, which turns on events in the page for as long as it is on |
| `open`, `back`, `forward`, `reload` | `content::NavigationController` directly, not the protocol |
| `screenshot` | `Page.captureScreenshot`, `Page.getLayoutMetrics` |
| later | `Page.printToPDF` (**F** `chrome/browser/devtools/protocol/page_handler.h:64`), `DOM.setFileInputFiles`, `DOM.getBoxModel` |

**Not chosen:**

- **Chromium's actor stack** (`chrome/browser/actor/`: `ActorKeyedService`, `ExecutionEngine`, `tools/click_tool_request.h` and the rest, **F**). It is the AI surface Crescent removes; it is built around Glic tasks, its own journal and a safety-list component that patch 0004 drops (**F** the patch removes `RegisterActorSafetyListsComponent`). Its observation format is not agent-browser's.
- **The `chrome.debugger` extension API** (`chrome/browser/extensions/api/debugger/debugger_api.h`, **F**). The same protocol with an extension's service worker in the middle. Its attach checks (`ExtensionMayAttachToURL`, `debugger_api.cc:202`) are a good model for `PageDevToolsClient`.
- **ChromeDriver / WebDriver.** A second process on a debugging port.
- **WebMCP.** Blink has it (`third_party/blink/renderer/core/script_tools/model_context.idl`, `domains/WebMCP.pdl`, **F**), off by default, and the no-AI smoke checks that nothing in the browser reads a page's tools. agent-browser has a `webmcp` verb; it is not in step 4, and turning WebMCP on is the owner's decision, not this design's.

**Snapshot text.** One line per node, two spaces per level, the form agent-browser's README shows:

```
- heading "Example Domain" [ref=e1] [level=1]
- paragraph: This domain is for use in documentation examples.
- link "Learn more" [ref=e2]
```

`snapshot -i` keeps only interactive roles (link, button, textbox, checkbox, radio, combobox, menuitem, tab, switch, slider …) and still numbers them. The writer is portable code (`native/core/control/snapshot_text.cc`) fed with plain structs, so it is tested without a browser. **U:** agent-browser's commands page shows a second form (`@e3 [Iframe] "payment-frame"`); the fixtures of PR 4.8 decide which one the current version prints for which flag.

The value of a field is never in a snapshot.

**Decided in 4.8.** A frame is the first form, `- iframe "Ads" [ref=e2]`, and it is only that: nothing is read from inside any frame, of the page's origin or not. A ref's number is never used again in a run of the browser (agent-browser starts again at `e1` with each snapshot; here a script that holds an old `@e1` gets `unknown_ref`, not another element), and a ref belongs to one session, one tab and one document. A snapshot never shows the value of an editable control; it shows its role and name, and `[filled]` when it holds something.

**The rule of 4.8: an allow-list, and fail closed.** Where a read can be told what to touch (a selector, an attribute, a control, a name, a protocol method), what is allowed is listed, and everything else is refused. A refusal that cannot be told from a mistake is still a refusal. The list is the place to widen; nothing is ever added by naming what is dangerous.

**Decided in 4.8, round 3.**

1. **Selectors are parsed, not scanned** (`RefusedSelector`, one parser for every verb). Allowed: type selectors, `#id`, `.class`, `*`; attribute selectors on an attribute of the list below, as presence or `=`, `~=`, `|=`, `^=`, `$=`, `*=`, with an optional ` i`; the combinators space, `>`, `+`, `~`; lists with `,`; the pseudo-classes `:checked`, `:disabled`, `:enabled`, `:first-child`, `:last-child`, `:only-child`, `:first-of-type`, `:last-of-type`, and `:nth-child()` and `:nth-of-type()` with `An+B`, `odd` or `even`. Refused as `bad_selector` (exit code 2) before anything is sent: comments, escapes, namespaces, every other pseudo-class and pseudo-element, every functional one (`:is`, `:where`, `:not`, `:has`, `of S`), and a selector over 512 bytes.
2. **One attribute list, for every element** (`get attr` and the selector parser): `id class name type role href src alt title lang dir for target rel width height colspan rowspan placeholder disabled checked required readonly hidden tabindex`, and `aria-*` but `aria-valuenow`, `aria-valuetext` and `aria-describedby`. A name that is not on it is `unsupported`.
3. **`get value` is allowed for these controls only:** `textarea`, `select`, and `input` of type text, search, email, url, tel, number, range, date, time, datetime-local, month, week or color. It is `secret_field` when `autocomplete` has any token other than `on`, `off`, `email`, `url`, `tel*`, `name`, `given-name`, `family-name`, `country*`, `postal-code`, `address-*`, `organization`, `language`, `bday*` and `sex`; and when the name, the id or the autocomplete holds (any case) `pass`, `pwd`, `pin`, `otp`, `code`, `token`, `secret`, `key`, `auth`, `card`, `cc`, `cvv`, `cvc`, `iban`, `ssn` or `account`. The check and the read are one call.
4. **An accessible name is shown only when every source of it is a known safe kind:** `aria-label`, `title`, `alt`, `placeholder`, or the text contents. A name with a source that is another element (`aria-labelledby`, `<label>`), an unknown kind, or no list of sources at all, is left out, and so is the name of anything with an editable control inside.
5. **A wait is for the document it began on.** Every `wait` (an element, a text, a load state) ends with `navigation_failed` when the tab has another document, a reload of the same site included. `wait --url` is for what the tab will have, and is held to the site only. `wait --load networkidle` is `unsupported`, and the lifecycle events are not turned on.
6. **Delivery is bound at the DevTools boundary.** The client sends a read's message only while the tab's committed main-frame document is the one the read began on and no navigation to another document is under way in the main frame; else the read ends `navigation_failed` and nothing is sent. `Runtime.releaseObjectGroup` goes only to that same document, and to none that is gone. Each way a read can end, a failure too, goes through the same last check, so a read that fails on another site is that site's `site_not_allowed`.
7. **A ref stays in the main frame's document.** Every function of the page that takes a node first checks `node.ownerDocument === document`, and answers `unknown_ref` if not. The main frame's id is the browser's (`GetDevToolsFrameToken` of the primary main frame), not `Page.getFrameTree`.
8. **Budgets at the producer.** Before the accessibility tree is asked for, a bounded count of the page's elements stops at 20,001; over 20,000 the page is too large to read and the tree is not asked for. Every function of the page has a budget of nodes visited and of time (250 ms): at the budget it stops, and a text says it was cut (`get value` and the count give an error). `get count` stops at 10,000 and answers `10000+`.
9. **A caller that goes away** has its read closed at once: the client drops what the read still waited for, not at the reply, and anything the read turned on is turned off.
10. **The site** a grant names is the schemeful site (`net::SchemefulSite`): the scheme and the registrable domain. Sibling subdomains and other ports of one registrable domain share a grant; another registrable domain needs its own. A tab that goes to another address of the same site goes on; to another site, it ends.
11. `get html` is `unsupported` with or without a selector.

**Known limits of v0.2 (4.8), cut to keep reading safe.** (1) `get html` is not there. (2) No frame is ever entered. (3) No editable control's value is shown in a snapshot, and the text typed into one is in no `get text` and no accessible name. (4) A name that comes from another element is lost, so a control wrapped in its `<label>` shows no name, and so does a field named by `aria-labelledby`. Names whose source the browser does not describe are lost too. (5) `get value` refuses by name, so a field whose name has `code`, `key`, `pin` or `account` in it is refused though it holds nothing secret (`postal-code` and `tel-area-code` among them). (6) A selector cannot use an unquoted attribute value that is not an identifier (`[colspan=2]` is refused; `[colspan="2"]` works), a pseudo-class not on the list, or `:not`. (7) `wait --load networkidle` is not there. (8) A reply from the page over 8 MiB is refused unparsed (`too_large`), and a page over 20,000 elements is too large to read. (9) A count over 10,000 says `10000+`. (10) The log has the site that was allowed.

**Decided in 4.9.** (1) What would be pressed is found by a fixed function in the isolated world (the element at the point, through open shadow roots), so `DOM.getContentQuads` is not sent. It is looked at before the pointer moves and again before the press; anything else there is `element_covered`, and an element that does not show is `element_hidden`. (2) Acting refuses more narrowly than `get value` does: a password, hidden, one-time-code or payment field by type, `autocomplete`, mask or name is `secret_field`. (3) A frame, a file input and a menu of the browser under the point are `unsupported`. (4) `press` takes no Control, Command or Alt; keys are given to the page alone, so they are no browser shortcut. (5) Input is never sent twice: when input was sent and it is not known that the act was done, the reply has `"confirmed": false` and the exit code is 6. A pointer move and `DOM.focus` count as input. (6) A tab that is behind is kept drawing while it is acted on. (7) `find` matches in the page's own function, not from the accessibility tree. (8) Input goes to the main frame's document only. Chromium routes a key to the frame that has the keyboard and a pointer event to the frame under the point, and the protocol cannot address the main frame's widget, so right before each key or text the browser is asked which frame has the keyboard and a function looks at the focused element, and before each pointer event the browser's hit test (`DOM.getNodeForLocation`) says what is under the point. A focused element that may hold a closed shadow root is refused. (9) A key goes down without text and the text follows a second look: `Input.insertText` into a field, a character event elsewhere and for Enter, since inserted text goes to the page's selection, which may be a field that no longer has the keyboard. (10) What is down is let go on every way out: the button by a press and a release with a count of 0 outside the window, which clicks nothing. (11) One act at a time on a tab (`busy`). (12) A permission taken back ends the act.

**Decided after 4.10: a page that a script's click opens.** In the person's Profile it is a tab of the session, behind, and not in a Peek. A page can open a tab only with a user activation, so what counts is who gave that: the script, when it sent the press or the key, the page heard it, and nothing of the person's was heard in the page for as long as an activation lasts (five seconds). In doubt the page is the person's and opens as before. The new tab gives no right to its site. A session takes such tabs while it has fewer than 20; there was no bound on the tabs of a session before, and there is none on what `tab new` opens. Pop-up windows stay outside the session.


### 4.7 Downloads, uploads, screenshots

**Rule: the browser never opens a path a client names.** The browser can hold file permissions from macOS that the calling terminal does not (Documents, Downloads, Full Disk Access); a script must not borrow them.

| What | Step 4 | Later |
| --- | --- | --- |
| `screenshot [path]` | The browser returns PNG bytes; the CLI writes the file itself (default: a file in its own temporary folder, path printed) | `--annotate` |
| A click that starts a download, person's Profile | Goes through the person's normal download handling: the same folder, the same warnings (**F** the download list and warnings of #192), marked "by a script" in the list. The script is told `{"download":{"name":"…","state":"started"}}` and nothing else | `download <sel> <path>`, `wait --download [path]`: the browser saves into its own folder; when it is done, the CLI copies it to `<path>` with its own rights |
| A download in a throwaway session | Saved under `Crescent Control/sessions/<id>/downloads/`, deleted when the session ends | the same copy step |
| `upload <sel> <files>` | Not shipped. A click that opens the file chooser shows the normal chooser to the person and returns a warning | The CLI opens each file itself and sends the bytes; the browser stores them under `sessions/<id>/uploads/` and gives that copy to `DOM.setFileInputFiles`. Needs `page.act` and its own tick in the site prompt |
| `pdf <path>` | Not shipped | bytes back to the CLI, as screenshots |

## 5. Files and classes

**Portable (`native/core/control/`, C++20, standard library and `native/core/sync/json.h`; built by CMake, staged into the Chromium tree like `native/core/command`):**

| File | Holds |
| --- | --- |
| `protocol.{h,cc}` | hello, request, reply, error codes, limits, version rules |
| `verbs_table.h`, `verbs.{h,cc}`, `verbs.lock` | the verb table and its argument check |
| `capabilities.{h,cc}` | capability names, defaults, the never list, the grant table's shape, "only a user edits" |
| `command_classes.{h,cc}` | safe / ask / never for every command id |
| `script_log.{h,cc}` | the log line and its redaction |
| `page_syntax.{h,cc}` | agent-browser's argv → a request; selectors, `@refs`, `tN`, labels |
| `snapshot_text.{h,cc}` | nodes → snapshot lines and the ref map |
| `test/control_test.cc` | all of the above |

**The CLI** (beside step 1's sources; **U** their names): `control_client.{h,cc}` (find the endpoint, connect, hello, one request), `verbs_browser.cc`, `verbs_page.cc`, `output.{h,cc}` (the table and the JSON envelope).

**Browser (`chromium/crescent/`):**

| File | Class | Role |
| --- | --- | --- |
| `control_service.{h,cc}` | `ControlService` | per data folder; starts with `ConfigService`; run dir, endpoint file, the switch |
| `control_socket_posix.cc` | `ControlListener` | `net::UnixDomainServerSocket` on the IO thread, the user check |
| `control_connection.{h,cc}` | `ControlConnection` | lines, limits, hello, the token |
| `control_dispatcher.{h,cc}` | `ControlDispatcher` | UI thread: target, grant, prompt, handler, log |
| `control_grants.{h,cc}` | `ControlGrants` | the sealed table, "this time" and "until I quit" grants |
| `control_prompt.{h,cc}` | `ControlPrompt` | the dialog |
| `control_verbs_{tabs,spaces,pins,commands}.cc` | | the handlers of section 3.3 |
| `page_session.{h,cc}` | `PageSessions`, `PageSession` | sessions, `tN`, labels, adoption |
| `page_devtools_client.{h,cc}` | `PageDevToolsClient` | the restricted client and the method list |
| `page_actions.{h,cc}`, `page_snapshot.{h,cc}`, `page_wait.{h,cc}` | | the verbs of section 4 |
| `page_indicator.{h,cc}` | | row mark, border, page bar text, footer count |
| `control_smoke.cc`, `page_session_smoke.cc` | | policy smokes |
| `settings_view.cc` (existing) | | the Scripts section |
| `tools/chromium-control-qa.mjs`, `tools/chromium-page-verbs-qa.mjs`, `tests/fixtures/agent-browser/` | | live checks and recorded fixtures |

## 6. Pull requests for step 4

Each is at most about 1,500 changed lines, into `next/v0.2`, branch `v0.2/<topic>`.

| # | Branch | What | Tests |
| --- | --- | --- | --- |
| 4.1 | `v0.2/control-protocol` | `native/core/control/`: protocol, verb table and lock, capabilities, command classes, log line. CLI: `control_client`, `status`, `instances`. No browser | ctest: shapes, limits, every command id has a class, the lock; a fake server in the test speaks to the real client |
| 4.2 | `v0.2/control-listener` | `ControlService`, listener, connection, endpoint file, the switch, the log writer; verbs `status`, `config reload`, `commands list` | smoke: wrong user id, wrong token, symlinked run dir, long data-folder path, oversize line, stale endpoint after a crash. Live: a `.dev` copy with its own `--user-data-dir`; two copies at once reach the right one |
| 4.3 | `v0.2/control-grants` | `ControlGrants`, `ControlPrompt`, Settings › Advanced › Scripts, and `commands run` (moved here from 4.5, so that the prompt has a real verb to ask for) | smoke: defaults, never list, a tampered file reads as empty, a script actor cannot write the table, refusal cool-down. Live: click each button; the 500 ms guard |
| 4.4 | `v0.2/control-read` | `tabs list`, `spaces list`, `pins list`, `folders list`, with redaction and `--urls` to ask for the addresses; `log` | live: two windows, two Profiles, a private window is absent; without `tabs.read` no address appears anywhere in the reply (a test greps the bytes) |
| 4.5 | `v0.2/control-tabs` | `tabs open/close/archive/mute`, `spaces new/switch` (`commands run` moved to 4.3) | live: a pin survives `close`, `archive` refuses it; Archive records name a script |
| 4.6 | `v0.2/control-pins` | `pins add/move`, `pin --folder`, `folders new/move`, `tabs move` | live: a pin added with one window open appears in a second window; names with clashes give `ambiguous`; the Hub publishes the change once |
| 4.7 | `v0.2/page-sessions` | `PageSessions`, `PageDevToolsClient`, `tab`, `tab new`, `tab tN`, `tab close`, `tab adopt`, `open`, `back`, `forward`, `reload`, `close`, the site prompt, the indicators | unit: the method list is exactly the allowed one; `MayAttachToURL` table. Live against a local fixture site (no network): ids never reused, an unadopted tab cannot be touched, Stop detaches. The JSON envelope is pinned by the tool's tests, written from section 4: no recordings of agent-browser are in the repository |
| 4.8 | `v0.2/page-read` | `snapshot`, `-i`, refs, `get`, `is`, `wait` | ctest: snapshot text from recorded trees; live: refs die on navigation; no field's value appears; a frame is one line and never entered; a ref of another tab or session is `unknown_ref`; a read that meets another site ends with `site_not_allowed`; a wait ends with `navigation_failed` when the same site is loaded again; a message is not sent to a document the read did not begin on; a selector outside the grammar is `bad_selector` |
| 4.9 | `v0.2/page-act` | `click`, `dblclick`, `fill`, `type`, `press`, `hover`, `focus`, `select`, `check`, `uncheck`, `scroll`, `scrollintoview`, `find` | live: each verb and each documented error code on fixture pages; a background tab still works |
| 4.10 | `v0.2/page-isolated` | `--isolated` sessions, `eval` there, `screenshot`, autofill off in controlled tabs | live: `eval` is refused in the real Profile; a saved password is not filled in a controlled tab (test Profile with a mock keychain); the throwaway session leaves no file behind |
| 4.11 | `v0.2/control-docs` | `docs/manual/cli.md`, the `crescent` skill's new sections, examples for use case 21 | the skill's examples run in the live harness |

Rules for all of them, from `docs/plans/customization-v0.2.md`: the reviewer comes from the other model family; a test must fail without the change; live tests use a `.dev` copy with its own `--user-data-dir` and `CRESCENT_CONFIG_DIR`, with `download.default_directory` set (**F** the memory note on test downloads); one Chromium build at a time.

## 7. Risks of step 4

| Risk | What is done about it |
| --- | --- |
| Any program of the person's can connect | By design. Reads of browsing, closes, moves and pages need a click; the three secrets are closed whatever is granted; the log shows everything |
| A program keeps a copy of the grants file from before the person removed a grant, and puts it back | macOS: each file carries a number, and the Keychain item is given the number before the file is written, so only the newest file is accepted. A removal deletes the saved file first. While it cannot reach a locked Keychain the item keeps the old number, so a kept copy is accepted if Crescent quits before the keychain is unlocked and the save is tried again. Linux: nothing, since any program of the person's can edit the file |
| A program puts its own key where Crescent looks: a keychain of its own first in the search list or as the default, another `HOME`, or a new value or item under the same name | macOS: the login keychain alone, by its path; an item is read only while its partition list and access list are this Crescent's own. What is left: a program that swaps the whole login keychain file for one whose password it knows (the person's other items vanish), or puts back an older copy of the keychain file with the older grants file |
| A script places the prompt where the person is about to click | It waits for other dialogs to close, and its allow buttons take no input until it has been in view for 500 ms |
| A program with macOS Accessibility rights could click the prompt | Outside what a browser can stop. The prompt's default is Not now, with a delay; the manual says who can do this |
| Prompt fatigue | Three scopes, one prompt at a time, a ten-minute rest after a refusal. While "this time" lasts for one connection, each page verb asks again (open question 18) |
| A click by a script counts as the person's gesture for the page (pop-ups, fullscreen, clipboard, autofill) | Autofill is off in controlled tabs; pop-ups open as session tabs; the rest is noted in the manual |
| A page can sometimes tell it is being driven | No `Runtime.enable`, isolated world for reads; not claimed to be invisible |
| agent-browser changes its syntax or output | Fixtures name the version they were recorded from; a refresh script re-records and shows the diff |
| No executor, so no undo and no journal in the command layer | Moves are behind a prompt; the log carries `cause`; each verb names its ops for the day executors exist. Issue #280's "socket writes appear in undo history" is **not met** in step 4 |
| Pin order differs between windows | Step 4 has no reorder verb |
| The CLI and the browser are different versions after an update | Additive protocol; version in the hello |
| An attached session keeps a background tab drawing | The capturer count is held only while a verb runs and for a few seconds after |
| A script floods the socket | Per-connection limits, at most 8 connections and 4 sessions per Profile |
| A script confirms a guess at the address of a Live Folder's item | Not closed. The item's pin id is an unkeyed hash of the folder's id and the address, and `pins list` gives ids without `tabs.read`. A keyed id would have to stay the same across computers |

---

# Part B. Step 8, use case 27: agent chats from Cmd+T

AGENTS.md says to build no AI feature until the owner designs one (**F**, owner update 2026-11-23). Use case 27 is such a design: the owner picked it on 2026-12-13. It adds no model and no service of Crescent's; with the switch off, nothing below exists at run time.

## 8. ACP, as checked

Read from agentclientprotocol.com on 2026-12-13 (session setup, initialization, tool calls, prompt turn, and the first part of the schema). **F** = seen there.

| Fact | Status |
| --- | --- |
| `initialize`: the client sends `protocolVersion` (integer, examples use 1), `clientCapabilities` (`fs.readTextFile`, `fs.writeTextFile`, `terminal`, all false by default), `clientInfo`. The agent answers `agentCapabilities` (`loadSession`, `promptCapabilities{image,audio,embeddedContext}`, `mcpCapabilities{http,sse}`, `sessionCapabilities`), `agentInfo`, `authMethods` | **F** |
| `session/new` takes `cwd` (absolute) **and `mcpServers`**. A stdio entry is `{name, command (absolute path), args, env:[{name,value}]}`. "All Agents MUST support the stdio transport"; `http` and `sse` need the matching capability. So **a client can pass MCP servers**, and every agent must accept the stdio kind | **F** |
| `session/new` can fail with `auth_required`, code -32000; `authenticate` takes a `methodId` from `authMethods` | **F** (the authentication page itself was not read) |
| `session/prompt`: `sessionId`, `prompt` (content blocks; every agent supports `text` and `resource_link`); the answer has `stopReason`: `end_turn`, `max_tokens`, `max_turn_requests`, `refusal`, `cancelled` | **F** |
| `session/update` kinds include `agent_message_chunk`, `agent_thought_chunk`, `user_message_chunk`, `tool_call`, `tool_call_update`, `plan`, `available_commands_update`, `current_mode_update` and more. A tool call has `toolCallId`, `title`, `kind` (`read edit delete move search execute think fetch switch_mode other`), `status` (`pending in_progress completed failed`), `content`, `locations`, `rawInput`, `rawOutput` | **F** |
| `session/request_permission`: `sessionId`, `toolCall`, `options[{optionId,name,kind}]` with kinds `allow_once allow_always reject_once reject_always`; the answer is `{"outcome":{"outcome":"selected","optionId":…}}` or `{"outcome":{"outcome":"cancelled"}}` | **F** |
| `session/cancel` is a notification; the agent then ends the turn with `cancelled` | **F** |
| `session/load` needs `loadSession`, takes `sessionId`, `cwd`, `mcpServers`, and replays the history as updates. `session/list` needs `sessionCapabilities.list`, takes `cwd` and `cursor`. `session/resume` and `session/close` have their own capabilities | **F**, except whether `session/list` is marked stable (**U**) |
| Messages are JSON-RPC 2.0, one per line on stdin and stdout, with stderr free for logs | **U** the transport page was not read; this is the common description. PR 8.1 confirms it against the spec and the fake agent |
| Launch commands: `gemini --acp`, `opencode acp`, `codex-acp`, `claude-agent-acp`, `copilot --acp --stdio` | from the brief. **F** the two adapters are now published as `@agentclientprotocol/claude-agent-acp` and `@agentclientprotocol/codex-acp` (the `@zed-industries/codex-acp` repository is archived); the Claude adapter needs the Claude CLI and honours `CLAUDE_CODE_EXECUTABLE`. **U** the other three flags, and whether each adapter reuses its CLI's stored sign-in |

## 9. Finding the harnesses

### 9.1 The table

Portable data (`native/core/acp/harnesses.h`); a new harness is one row:

| id | Title | Program, then arguments | Needs | Missing adapter hint |
| --- | --- | --- | --- | --- |
| `claude-code` | Claude Code | `claude-agent-acp` | `claude` | `npm install -g @agentclientprotocol/claude-agent-acp` |
| `codex` | Codex | `codex-acp` | `codex` | `npm install -g @agentclientprotocol/codex-acp` |
| `gemini` | Gemini CLI | `gemini --acp` | | |
| `opencode` | OpenCode | `opencode acp` | | |
| `copilot` | Copilot CLI | `copilot --acp --stdio` | | |

### 9.2 Detection: looking, not running

Detection only checks whether files exist. It runs no program, not even `--version`, and reads no credential file.

1. **Where programs are looked for.** A browser started from the Dock has only `/usr/bin:/bin:/usr/sbin:/sbin` on its `PATH`, and these tools live elsewhere. So the list is, in order:
   - a path the person wrote in `local/agents.toml`;
   - the `PATH` of the person's shell, read **once** when they turn agent chats on and when they press Refresh (`$SHELL -ilc 'printf %s "$PATH"'`, five seconds at most). Only `PATH` is kept, in Local State. Settings says "Crescent will ask your shell where your tools are";
   - a fixed list: `/opt/homebrew/bin`, `/usr/local/bin`, `~/.local/bin`, `~/.claude/local`, `~/.opencode/bin`, `~/.bun/bin`, `~/.volta/bin`, `~/.npm-global/bin`, `~/Library/pnpm`, `~/.local/share/mise/shims`, the newest `~/.nvm/versions/node/*/bin`.
2. **States:** `ready` (program found, and what it needs), `adapter_missing` (the CLI is there, the adapter is not), `not_found`.
3. **When:** on opening Settings › Agents or the panel, cached for a minute. Never at startup.

**Signed in or not** is not guessed from files. It is learned when a chat starts: `auth_required` shows "Sign in to Claude Code in your terminal, then try again", with the names from `authMethods`. Crescent never calls `authenticate` with a credential and never sees a token.

**A missing adapter:** the row is listed, greyed, with the one-line install command and a Copy button. Crescent does not install it and never runs `npx` (that would download and run code nobody approved).

### 9.3 `local/agents.toml` and settings

`local/` never syncs (**F** sync-design 2.1 already names `local/agents.toml` for this).

```toml
# ~/.config/crescent/local/agents.toml
[agent.claude-code]
command = ["/opt/homebrew/bin/claude-agent-acp"]   # full path, arguments as a list, no shell
enabled = true

[agent.goose]                                          # a harness Crescent does not know
title = "Goose"
command = ["/opt/homebrew/bin/goose", "acp"]
```

```toml
# settings.toml
[agents]
enabled = false          # the whole feature; off by default
new_tab_row = false      # "Ask Claude Code…" in Cmd+T
default = "claude-code"
idle_stop_minutes = 10
browser_tools = "mcp"    # "mcp", "cli" or "none" (section 11)
```

## 10. The UI

### 10.1 The Cmd+T row

With `[agents] enabled` and `new_tab_row` on, and when the typed text is not an address, the Command Bar's last row reads **Ask Claude Code: "compare these three pricing tabs"** (the default harness; Tab on the row changes harness). Enter opens the panel with a new chat and sends the text. Until Enter on that row, nothing leaves the Command Bar and no process starts.

It is built as a provider on the interface step 3 adds for command-bar providers (**U** its file names; today the rows are in `chromium/crescent/command_bar.cc`, **F**). Private windows have no row.

Two commands join the registry and `command_ids.lock`: `agents.show` (the panel) and `agents.new_chat`. No default key is proposed.

### 10.2 The panel

A side panel on the page's trailing edge, hosted the way step 7 hosts side-panel mods. The natural base is Chromium's side panel: a `SidePanelEntry` (**F** `chrome/browser/ui/side_panel/side_panel_entry.h`) in the window's `SidePanelCoordinator` (**F** `chrome/browser/ui/views/side_panel/side_panel_coordinator.h`), drawing a WebUI page through `SidePanelWebUIView` (**F** `side_panel_web_ui_view.h`). **U:** whether Chromium's side panel still shows correctly in Crescent's window; step 7 settles that, and this panel uses whatever it picks.

The page is `chrome://crescent-agents`, registered like `chrome://crescent-start` (**F** `chromium/crescent/start_page_ui.cc:164-184`), talking to the browser over a Mojo interface.

```
┌ Agents ──────────────────────────── + ┐
│ Claude Code                           │
│   ● Compare pricing tabs      now     │   ● running   ◐ waiting for you   ○ idle
│   ○ Make a dusk theme         2 d     │
│ Codex                                 │
│   ◐ Sort my Reading folder    5 min   │
│ Gemini CLI        adapter not found   │
└───────────────────────────────────────┘
```

Opening a chat shows the transcript:

- **Messages** are text chunks, joined as they arrive and drawn as Markdown by a renderer that passes no HTML. Remote images are not loaded. A link shows its full address and opens a tab only on a click.
- **Thoughts** (`agent_thought_chunk`) are folded by default.
- **Tool calls** are one row each: an icon for `kind`, the `title`, the `status`. Opening a row shows its `content` (text, a diff, command output) and `locations` as plain text.
- **Plans** are a checklist.
- **Permission requests** are a card in the transcript with one button per option the agent sent, labelled with the option's `name`. Reject options come first and hold the focus. While one waits, the chat's row and the sidebar footer show "waiting for you". Cancelling the turn answers every waiting request with `cancelled`, as the spec requires.
- **Header:** harness, the folder it works in, the mode if the agent has modes, Stop.
- **Composer:** text, and chips to attach the current tab or the selected tabs. An attached tab is sent as a `resource_link` (address and title). Page content is not sent by Crescent; the agent reads it through the browser tools, with a grant.

### 10.3 Two kinds of permission, kept apart

| | Asked by | About | Answered in |
| --- | --- | --- | --- |
| The agent's own | `session/request_permission` | its tools: run a command, edit a file | the card in the chat |
| Crescent's | the control dispatcher | a browser action | the browser's grant prompt of section 2.6, never the chat |

The chat shows a line that mirrors a waiting browser prompt ("Waiting for you: let Claude Code read github.com"), without buttons. Answering "allow always" on an agent's card grants nothing in the browser.

### 10.4 Where an agent works

Each chat has a folder: `<user data dir>/Crescent Agents/chats/<chat id>/work/`, mode 0700, made at the first prompt and passed as `cwd`. It is beside the Profiles, not inside one.

The chat's header can change it before the first prompt: **Chat folder** (default), **Config folder** (for "customize Crescent" requests; the shipped skills apply there), or **Choose…**. The choice is stored with the chat and is machine-local.

**Chats on disk:**

```
<user data dir>/Crescent Agents/
  chats.json                         index
  chats/<chat id>/work/              the agent's folder
  chats/<chat id>/transcript.jsonl   the updates Crescent received, for showing the chat again
```

```json
{"v":1,"chats":[{"id":"c-9f2e","harness":"claude-code","sessionId":"sess_abc","title":"Compare pricing tabs",
  "cwd":"…/chats/c-9f2e/work","profile":"<profile id>","createdAt":"…","updatedAt":"…"}]}
```

The list shows chats Crescent started. Reopening one uses `session/load` when the agent has `loadSession`, else `session/resume`, else the stored transcript is shown read-only with "This tool cannot reopen a chat" and a new session is offered. Listing the harness's *other* sessions with `session/list` is later, behind "Show sessions from this tool", because it needs the process running.

Nothing here syncs (**F** sync-design 2.3, "Agent harness panel": tier D).

## 11. How the agent acts on the browser

Both ways end at the same socket, the same dispatcher and the same grants, as actor `script:chat`.

| Way | How | For | Against |
| --- | --- | --- | --- |
| **CLI** | The agent runs `crescent …` in its own shell. Crescent puts the tool's folder on the agent's `PATH` and sets `CRESCENT_CONTROL_ENDPOINT` and `CRESCENT_CHAT` | No new code. The same skills as a terminal agent. Works for every harness | Each call may also raise the harness's own "run this command?" card. Output is text |
| **MCP** | `crescent mcp` is a small stdio MCP server that offers the verb table as tools and forwards to the socket. Crescent passes it in `mcpServers` at `session/new` | Typed tools the agent can discover. Its own cards name the tool. ACP requires every agent to take stdio servers (**F**) | One more process per session. Tool lists cost the agent context, so only a chosen set of about fifteen verbs is offered |

**Recommended: MCP by default, CLI always available.** `[agents] browser_tools` picks. The entry Crescent sends:

```json
{"name":"crescent","command":"/Applications/Crescent.app/Contents/MacOS/crescent","args":["mcp"],
 "env":[{"name":"CRESCENT_CONTROL_ENDPOINT","value":"…/Crescent Control/endpoint.json"},
        {"name":"CRESCENT_CHAT","value":"c-9f2e:<secret>"}]}
```

(**U** the tool's real path in the bundle; step 1 decides it.)

**Permissions.** Every browser action goes through section 2.6. In a chat, "Allow this time" reads "Allow for this chat". The CLI has no verb that grants, the MCP server has no such tool, and an ACP message cannot answer the browser's prompt.

**Attached tabs.** Attaching a tab in the composer is the person's own act in the browser's UI. It adopts that tab into the chat's page session and gives the chat **read-only** use of that tab's site for this chat. Control still needs the prompt.

**Profile.** A chat belongs to the Profile of the window it was started in. Its requests cannot name another Profile.

**What Crescent tells the agent about itself.** `clientCapabilities` are all false: Crescent offers no file or terminal service, so the agent uses its own. `clientInfo` is `{name:"crescent", version}`.

## 12. Resource use

- **Nothing starts until a chat is used.** No detection at startup, no process when the panel opens. The process starts at the first prompt of a chat, or when a stored chat is reopened and typed into.
- **One process per harness**, with its chats as sessions inside it.
- **Idle stop:** a harness with no turn running and no permission waiting for `idle_stop_minutes` (ten) is stopped: `session/close` where offered, stdin closed, TERM to its process group after two seconds, KILL after five.
- **Quit:** every agent's process group gets TERM, as hooks do (**F** `HookProcessGroups::Quit` in `chromium/crescent/hook_process.h`).
- **Limits:** three harness processes at once; a line from an agent at most 4 MiB; a transcript file at most 16 MiB, then older turns are dropped from the file (the harness keeps its own history).
- **Stop** in the header sends `session/cancel`; **Stop all agents** in the panel's menu ends every process.

**Starting the process.** Hooks already start programs the right way (**F** `hook_process.h`): the full path, no shell, a process group of its own, only descriptors 0 to 2, and on macOS "responsible for itself, so it gets none of the browser's privacy grants". Agents need the same plus a pipe on stdin and streamed reads. So that code is lifted into `StdioProcess` (`chromium/crescent/stdio_process.{h,cc}`), which hooks can move onto later.

The environment is built, not inherited: `HOME`, `USER`, `LOGNAME`, `SHELL`, `LANG`, `TMPDIR`, `TERM=dumb`, the `PATH` of section 9.2 with the tool's folder first, and the two `CRESCENT_*` values.

Lines from an agent are untrusted input to the browser process. They are parsed with `base::JSONReader` under a size and depth limit (**U** that the reader in Chromium 160 is the memory-safe one; if not, `services/data_decoder`, **F** `services/data_decoder/public/cpp/data_decoder.h`), then checked field by field by the portable ACP code.

## 13. Security

**The starting point.** An agent's process runs as the person. It can already read their files, run programs and use the network. Crescent cannot limit that and does not pretend to.

**What Crescent adds to an agent's reach,** and so must guard:

1. A view into pages where the person is signed in, and the power to act there. → per-site grants, read apart from control, by a click in the browser.
2. The person's tabs, pins and Spaces. → the capabilities of section 2.6.
3. Being started by the browser. → the browser's macOS privacy grants are not passed on (the process is responsible for itself).

**What Crescent must never hand over,** to a chat, the CLI or an MCP tool:

- cookies, passwords, autofill and payment data;
- sync keys, the vault key, the Recovery Kit, the account session (`<Profile>/Crescent Cloud/session`, **F** sync-design 1);
- keychain secrets of step 5: no `CRESCENT_SECRET_*` in an agent's environment;
- history;
- another Profile, a private window;
- the control token of another data folder;
- the power to grant, to approve code (**F** sync-design 5.2 rule 5: "an agent chat cannot approve"), to turn a mod on, or to change `[agents]` or `[scripts]` settings through the channel;
- raw DevTools protocol;
- the browser's own file permissions.

**Text from pages can steer an agent.** A page the agent reads may tell it to do something else. Crescent's part: grants are per site and given by the person, control is asked for apart from reading, every action is in the log, the transcript loads nothing remote, and a chat cannot widen its own reach.

**The no-AI smoke** (`tools/chromium-no-ai-smoke.mjs`) keeps passing and gains checks: with defaults there is no `Crescent Agents` folder, no child process, no row, and `chrome://crescent-agents` shows "turned off".

## 14. Files and classes for Part B

**Portable (`native/core/acp/`):**

| File | Holds |
| --- | --- |
| `jsonrpc.{h,cc}` | line framing, ids, requests, replies, notifications, limits |
| `messages.{h,cc}` | the ACP messages Crescent sends and accepts, with strict checks; unknown update kinds are kept as "other" and shown as a plain line |
| `client.{h,cc}` | `AcpClient`: the state machine (not started → initialized → session → turn → waiting permission), with no I/O of its own |
| `harnesses.h`, `detect.{h,cc}` | the table, and detection given a "does this file exist" function |
| `test/acp_test.cc`, `test/fake_agent.cc` | a scripted agent on stdio: every update kind, a permission request, `auth_required`, garbage lines, a hang |

**Browser (`chromium/crescent/`):**

| File | Class | Role |
| --- | --- | --- |
| `stdio_process.{h,cc}` | `StdioProcess` | start, pipes, process group, stop |
| `agent_host.{h,cc}` | `AgentHost` | one harness process, its `AcpClient`, its sessions, idle stop |
| `agent_service.{h,cc}` | `AgentService` | per data folder: detection, hosts, limits, quit |
| `agent_chats.{h,cc}` | `AgentChatStore` | `chats.json`, transcripts, folders |
| `agent_files.{h,cc}` | | `local/agents.toml`, `[agents]` keys (`native/core/config/settings_map.cc` gains the keys) |
| `agents_ui.{h,cc}`, `agents.mojom`, `agents_panel/` | `AgentsUI`, `AgentsPageHandler` | `chrome://crescent-agents` |
| `agent_command_row.{h,cc}` | | the Cmd+T row |
| `agent_browser_link.{h,cc}` | | the chat secret, the environment, the `mcpServers` entry, chat-scoped grants |
| `agents_smoke.cc`, `tools/chromium-agents-qa.mjs` | | checks, against the fake agent |

**CLI:** `mcp_server.cc` (`crescent mcp`).

## 15. Pull requests for use case 27

| # | Branch | What | Tests |
| --- | --- | --- | --- |
| 8.1 | `v0.2/acp-core` | `native/core/acp/`: framing, messages, `AcpClient`, harness table, detection, the fake agent | ctest: a full turn; every update kind; permission answered and cancelled; `auth_required`; a line too long; a reply that never comes |
| 8.2 | `v0.2/agent-hosts` | `StdioProcess`, `AgentHost`, `AgentService`, `local/agents.toml`, `[agents]` keys, reading the shell's `PATH` | smoke: nothing starts with the switch off or before a prompt; idle stop; quit kills the group; a full pipe does not hang the browser. Live: the fake agent, then one real harness on this Mac |
| 8.3 | `v0.2/agents-panel` | `AgentChatStore`, `chrome://crescent-agents`, the list, message chunks, the composer, Stop | live: two chats in one harness; restart and reopen; Markdown with HTML and a remote image shows neither |
| 8.4 | `v0.2/agents-tools` | tool-call rows, plans, permission cards, modes, the `auth_required` and missing-adapter states | live with the fake agent: each `kind` and `status`; cancel while a permission waits |
| 8.5 | `v0.2/agents-cmd-t` | the Cmd+T row, `agents.show`, `agents.new_chat`, attaching tabs | live: the row is absent by default and in private windows; typing alone starts no process |
| 8.6 | `v0.2/agents-browser` | `script:chat`, chat-scoped grants, the mirrored waiting line, `crescent mcp`, the `mcpServers` entry | live: an agent's `tabs list` raises the browser's prompt, not a card; a forged chat secret is `script:cli`; an attached tab is readable and not clickable; a chat cannot reach another Profile |
| 8.7 | `v0.2/agents-docs` | Settings › Agents, `docs/manual/agents.md`, the skill's section, the no-AI smoke's new checks, `session/load` | the smoke; reopen after a restart with a harness that has `loadSession` |

Step 8's other parts (look tools, crash to agent, history, undo, sharing) are not designed here.

## 16. Risks of Part B

| Risk | What is done about it |
| --- | --- |
| ACP is young; adapters move (two changed owner this year) | The harness table is data; unknown update kinds are shown, not fatal; `local/agents.toml` lets a person fix a command without an update |
| A harness prints something other than JSON on stdout | Such lines are dropped and counted; the last 64 KiB of stderr is shown in the chat's "Details" |
| Reading `PATH` runs the person's shell start-up files | Once, on turning the feature on or pressing Refresh, with a five-second limit, and Settings says so. `local/agents.toml` avoids it entirely |
| A program found on a guessed path is not the one the person meant | Settings shows the full path of each harness |
| The chat folder sits beside the Profiles | 0700, never inside a Profile; an open question offers another place |
| An agent runs for a long time or uses much memory | Stop, idle stop, three processes at most |
| "Crescent has AI now" | Off by default; the manual and Settings say Crescent runs no model and sends nothing itself |
| The agent's own cards and the browser's prompt confuse people | They look different and sit in different places; the chat mirrors the browser's prompt in words |
| Double prompts with the CLI way | MCP is the default |

---

# Open questions for the owner

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | Is the control channel on by default in v0.2.0? | Yes, with a switch in Settings › Advanced › Scripts. It listens only on a per-user socket, and everything that reads browsing or touches pages still needs a click. Off on `next/v0.2` until step 4's QA passes |
| 2 | Do page verbs run in the person's real Profile by default, or in a throwaway session unless asked? | Real Profile by default, with the per-site prompt. `--isolated` for a throwaway session. No special automation Profile |
| 3 | May a site be allowed "always"? | Not in step 4: "this time" and "until I quit" only. Add "always, read only" after people have used it |
| 4 | `eval` in the person's Profile? | No. Only in throwaway sessions. Page JavaScript can read cookies that are not HttpOnly, and "cookies are never read through this channel" could not be kept |
| 5 | Are moves (`tabs move`, `pins move`, `folders move`, mute) behind a prompt, though issue #280's defaults did not name them? | Yes, until undo exists |
| 6 | Issue #280 says socket writes appear in undo history as "Script". There are no executors, so step 4 cannot do it | Accept for step 4. The log has what is needed; build undo with step 8's "history, undo" |
| 7 | One JSON envelope for every verb, agent-browser's (`success`, `data`, `error`, `code`), including step 1's? | Yes, one shape. Confirm the envelope from agent-browser's source in PR 4.7 before step 1's output is released |
| 8 | Plural groups (`tabs list`) for Crescent's things and singular `tab` for agent-browser's session tabs | Yes. It is the only way to keep agent-browser's `tab` unchanged |
| 9 | `snapshot --delta` in step 4? | Right after, once fixtures show its exact output |
| 10 | Turn on WebMCP so `webmcp` can be added later? | Not now. It is one of the AI surfaces the no-AI smoke guards |
| 11 | How does an agent reach the browser in a chat? | MCP tools by default (ACP guarantees stdio MCP servers), the CLI always available |
| 12 | May Crescent read the shell's `PATH` once when agent chats are turned on? | Yes, and say so in Settings. Without it most installs are not found |
| 13 | Where is a chat's folder? | Under the browser's data folder, beside the Profiles. The other choice is `~/Crescent Agents/`, easier to find and further from the Profiles |
| 14 | Should a chat start in the harness's most careful mode (plan, ask) when it has one? The study left this open | Yes where the harness reports modes; the header shows the mode and the person changes it |
| 15 | Does attaching a tab to a prompt give that chat read-only use of the tab's site without a second prompt? | Yes. The person did it by hand in the browser's own UI, for that tab |
| 16 | A default key for the agents panel? | None for now; left-hand keys are scarce, and Cmd+T already reaches it |
| 17 | AppleScript (SCOPE-12) | After step 4, as a second front end on the same dispatcher. Not in v0.2.0 unless asked |
| 18 | **Answered by the owner.** What does "Allow this time" last for? Each page verb is its own `crescent` call, so this had to be answered before PR 4.3. (a) The connection: the strictest, but one prompt for every call, so `open`, "Allow this time", `snapshot` asks again. (b) The caller's terminal session, which the browser takes from the peer (`getsid` of the peer's pid from `SO_PEERCRED` or `LOCAL_PEERPID`), so the client cannot choose it: but every script in that session shares the grant, and a harness that gives each command its own session asks every time. (c) The browser's page session, for page verbs: one prompt for a run of page verbs, but the client names the session (`--session`, `default` unless given). That brings back the reason `cause` was refused (section 2.6): the client chooses the key. Every script that gives no `--session` shares `default`, and a session lasts while calls come within an hour, so for a site "this time" becomes nearly "until I quit". Verbs outside pages still need another rule. (c') As (c), with a secret the browser makes when the session starts and gives only in that reply, like a chat's secret: other scripts cannot learn it, but a script must keep it between its calls (an environment variable it passes on). (d) The connection, with the button renamed "Allow once": nothing is promised that is not kept, and the prompt on every call stays | **Answer:** (c') for page grants, as section 2.6 says ("Allow for this script session"); (d) for the others ("Allow once") |

# Not verified

- Step 1's file names, the tool's path in the bundle and its `--json` shape.
- agent-browser's JSON envelope, its default timeouts, the output of `snapshot --delta`, and which snapshot line form the current version prints. Its Security page was not read.
- ACP's transport page and authentication page; whether `session/list` is stable; `gemini --acp`, `opencode acp` and `copilot --acp --stdio` as exact flags; whether each adapter reuses its CLI's sign-in.
- Whether Chromium's side panel draws correctly in Crescent's window.
- The exact hook for turning password autofill off in one tab: found in 4.10 by reading, not run. `ChromePasswordManagerClient::IsFillingEnabled` (`chrome/browser/password_manager/chrome_password_manager_client.cc:305`) is asked before a page's password forms are looked up (`PasswordManager::CreateFormManager`, `password_manager.cc:1190`), by `navigator.credentials`, by the sign-in dialogs of servers and before saving. A form that was looked up before it turned false is still filled, so `ContentPasswordManagerDriver::PropagateFillDataOnParsingCompletion` needs the same question, and the lists of suggestions need `ChromeAutofillClient::ShowAutofillSuggestionsImpl`.
- How the Command Bar runs commands that have no number.
- That `base::JSONReader` in Chromium 160 is the memory-safe parser.
- Nothing here was run in a browser.
