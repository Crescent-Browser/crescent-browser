# Entry sync: customizations between a person's own computers

Design for the sync parts of steps 5 and 9 of `docs/plans/customization-v0.2.md`. Rows 1 and 4 of section 7 are built, and nothing calls them. Row 3, which opens the guard, and row 2, the specification, are built on branches of their own. Where building them showed that a point does not work, the text below says what was built.

- A claim about existing code has a file and a line. It was read, not run.
- **(U)** marks a guess, or something that was not checked.
- Everything else is a proposal.
- Short names: `sync/` is `native/core/sync/`, `config/` is `native/core/config/`, `browser/` is `chromium/crescent/`, `SPEC` is `packages/protocol/SPEC.md`.

## 0. One page

1. **One entry is one row**, `cfg.<kind>.<id>`, in the vault's `settings` collection. An entry that does not fit is held.
2. **Values travel, not text.** Comments, order in the file and spacing stay on each computer.
3. **A command is made only while the Hub answers and nothing else waits**, one at a time.
4. **Nothing is decided by the clock.** Two different edits, or an edit and a deletion, are asked.
5. **An entry missing from a file is not a deletion.** It is held, and Settings asks once for each file.
6. **What arrives without a click only changes how Crescent looks**, at first: nine settings.
7. **Off by default**, one switch in Settings. It has no key in `settings.toml`: no file, script, mod or bundle may turn it on. (The first text had `[sync] customizations`.)
8. **The order:** settings, then rules and menus, then panels, mod widgets and modes.

## 1. The transport

### 1.1 Rows

A row is a `collection.put` on `settings` with scope `all` and reader version 2. Older browsers and phones keep such a row and do not change it: any key of the pattern with a value up to 4096 bytes is valid (`sync/model.cc:581-591`), and the row is part of the state and its hash (SPEC:408-410). Nothing changes on the wire or in `crescent_sync.h`.

There are two shapes and no others:

```json
{"v":1,"value":<the entry's value>}
{"v":1,"deleted":true,"hash":"<64 hex: the version that was deleted>"}
```

- A deletion is a put of the second shape. `collection.delete` is never used, so a missing row says nothing.
- The hash of an entry is the SHA-256 of the canonical JSON of its value. The reader computes it. The live row does not carry it.
- A row's canonical value is at most 4096 bytes, wrapper included. A larger entry is held as "Too large to sync". There are no parts.

This is not the shape of theme records, which have a head and base64 parts (`sync/record_sync.h:40-41`).

### 1.2 The guard

A joined computer may send only what its guard lets through (`PushRefusal`, `sync/desktop_replica.cc`). It gets one more case, only at the moment of sending: a command that `entryCommand` made here. That is asked in two ways. The name of its attempt was kept with it, and the whole command is to the letter the one that is made (`EntryRows::Made`): **exactly one op** (`EntryOpsAllowed`), a put, with a known kind, a valid id, scope `all`, one of the two shapes, and within the size. The theme rule is no example here: it allows many ops in one command (`sync/record_sync.cc:513`).

A command about entry rows alone that is not such a one, for example from another build, is taken back (1.4), so it holds nothing up. One that also names something else is refused and kept, as every unknown command is. No build ever queued one.

`command`, the action that queues everything else, refuses every op on a `cfg.` row, on the Hub's own computer too. So only `entryCommand` can queue one, and it asks the questions of 1.4 first.

### 1.3 The size

- A row counts as key + canonical value + scope + 32 bytes (SPEC:204, `sync/record_sync.cc:65`). A deletion counts about 160 bytes.
- **All `cfg.` rows together, deletions included, may hold 1 MiB.** The state holds 16 MiB (`sync/model.h:72`), shared with pins, pages and phones.
- The sender's core checks this and the whole state just before it makes the command. Past the cap no entry is sent. A deletion may still be sent, and so may a write that does not make the row larger, or a full list could never shrink. So the total can pass the cap: by deletions, and by two writes at once that did not see each other.
- The planner looks at each entry alone. It does not add up what one pass sends: `entryCommand` checks again, with the state of its moment (1.4, step 6).
- A bad computer can ignore the cap. The state's own limit then holds.

**What a refusal for storage looks like:**

| Where | What happens | What the person sees |
| --- | --- | --- |
| The state is over 16 MiB, on any Hub | The Hub accepts the command, and every computer drops the op as `STATE_FULL` (`sync/model.cc:846`). The row stays as it was | "Your library is full, so this was not synced." The check above makes this rare |
| Personal Hub, its store cannot be written | It answers `UNAVAILABLE` (`sync/hub.cc:835`). The command stays queued and is sent again (`sync/core.cc:493`) | "One change is still on its way" |
| Crescent Cloud, the plan's space is used up | The service answers `STORAGE_FULL` (`packages/cloud/worker/vault.mjs:480`, `:904`). This computer's queue stops: pins and tabs wait behind it (`sync/core.cc:483`) | The text that exists: "Your Crescent Cloud storage is full. Changes not sent yet are kept on this Mac." (`browser/cloud_account_policy.h:151`) |

In the last case the entry is not the cause: the next pin would have been refused too. No second entry is queued behind it.

### 1.4 One command at a time

A queued command is durable and has a number in this computer's sequence, which must be used before anything behind it can go. So it is made as late as possible, and looked at once more before it is sent ("Taken back", below).

**What can be asked today:**

- `status` answers `core.pending`, every command not yet seen in the Hub's journal, and `core.outbox`, those not yet delivered (`sync/core.cc:286`, `:289`). Pins and tabs count too. `pending == 0` is "nothing waits".
- "Connected" can only be known from a pull that has just finished. `SyncPull` does one (`sync/desktop_replica.cc:1157`).
- A full sync answers `complete` when it has reached the Hub's head, sent everything and pulled its own commands back (`sync/hub_client.cc:307`).

No action today joins these. Today's `command` queues whether or not the Hub answers. So there is one new action, `entryCommand`. It runs as one task on the replica's sequence, where nothing comes between:

1. The vault must be the one the plan was made for, else `WRONG_VAULT`.
2. `EntryOpsAllowed`, else `UNSAFE_OP`. For a setting the reader of `settings.toml` must take the value too.
3. On a joined computer at least one Profile must be linked, else `NOT_LINKED`: without a link the queue lets no such command out, and it would block all that follows. Then pull. If that is not `complete`, `NOT_CONNECTED`.
4. `pending` must be 0, else `QUEUE_BUSY`.
5. The row must still be what the plan saw, by its version **and its journal number** (`EntryStep::record_seq`), else `STALE_RECORD`. The same version written once more is another row: an answer to delete it was not about that one. A row that cannot be read, or a setting whose value the reader of `settings.toml` refuses, is not written over. The computer record has the same check (`sync/desktop_replica.cc:1782`).
6. The cap of 1.3, else `VAULT_FULL`.
7. The caller must still want it, else `NOT_WANTED`. The pull of step 3 can take long, and the switch can go off meanwhile. That is asked through a callback (`CallTextWhile`) and is no part of the arguments. The caller answers it by looking at the file again too (`EntryLastLook`): the person can edit or undo during that pull. Another value, a line that is back, or another folder is `NOT_WANTED`.
8. Make the command, then sync. That sync pulls first, which can take as long. So the same question is asked once more after it, right before the command goes out (`EntryRows::HoldTo`). If the answer is no, the command is taken back (below) and the answer is `NOT_WANTED`. The Hub's own computer asks at the same two moments: it has no pull over the network, but the Hub takes the command only after a second pull there too.
9. Answer `confirmed` only if that sync is `complete`. Else `waiting`.

Its arguments are `{"vault","attempt","command","over","overSeq"}` and nothing else. The command is `{"actor","ops"}` as `EntryCommand` makes it, with no id and no time of the caller's (`EntryCommandArguments` in `sync/entry_rows.h`).

After a refusal of the steps above the command was not made. After any other error (`STORAGE`, `CRYPTO`, `INTERNAL`) it is not known, and the caller calls neither half of `NoteEntrySent` (`ReadEntryCommandAnswer` says which it is).

**The answer is a hint, not the truth.** It can be lost, a full vault drops an accepted command, and another computer's command can cross it. So the notes remember the command before it is made (`EntrySent` in `sync/entry_sync.h`: what was sent, over which version and journal number of the row, and the size of the state). The next look at the rows says what became of it:

| The row now | What is concluded |
| --- | --- |
| the version that was sent, and the command was made | It is the base |
| the version that was sent, and it is not known that the command was made | The base is "unsure": another computer may have written the same. Asked if it differs |
| as it was, and the command was made | It was taken back or dropped. Where it does not fit now it is held as "library is full", until it is edited or fits. Else it is sent again |
| as it was, and the command was not made, or that is not known | Planned again |
| anything else, or the row's number is not known any more | The base is "unsure" (2.1): asked |

**Each command is an attempt with its own name**, made of the id of the notes and a number, and never given twice. An answer counts only for the attempt that the notes wait for. A command that is seen waiting names its attempt too, and counts for no other. Else the late "not made" of an old attempt could clear what is remembered of a newer one.

Without this, a lost answer, followed by an edit that put the old value back, looked like "not changed here", and the record overwrote the edit.

After a refusal in steps 1 to 6 nothing was queued. On the Hub's own computer the pull is from the Hub in the same process. It sends nothing either: what waits there is `QUEUE_BUSY`, whether or not the Hub would take it.

**Taken back.** The first request of a command can be lost. Then another computer writes the row, this one comes back, pulls that write, and would still send the old command over it. So after every pull that reached the Hub's head, and right before anything is sent, a command that waits is asked the questions of steps 5 and 6 again: was the row written since the command was made, can it still be read, is there room? If the answer is no, and the journal does not have the command, it is taken back:

- **Its number is used all the same**, by a command with no effect: the deletion of the tenth part of a theme (`theme.<x>:9`, with an id made from the command's). A theme has at most nine parts, so nobody writes that row. The head's own key would not do: a member could give a theme that id, and the command would delete it. The Hub reads no command, so it takes this one. Every reducer does nothing for it and notes nothing, and it needs no newer reader. Every guard there has been lets it out. Pins and tabs behind it go on.
- **It keeps the command's id.** If the old request was still under way and arrives first, the Hub refuses the other one with `COMMAND_REUSED`. The next pull brings the old command back, and it leaves the queue. If it arrives second, the Hub refuses it. Either way the number is used once. SPEC 6.15 has a table of every answer: also when the old one is already in a snapshot, and when the epoch moved on.
- **Only a command that holds entry rows alone** is taken back. One that holds anything else beside them is held by the guard of a joined computer, with what is behind it, and nothing of it is thrown away. The Hub's own computer has no guard, and no build makes such a command.
- **The row of a command that waits is always watched**, whatever its kind and however many rows there are. So a build that does not know the kind can run in between, and a vault with more rows than are kept does not take the same command back at every start.
- `entryRecords` says so (`takenBack`), until the row is written or the next command for it is made. Without that, a row that is as it was would look as if a full vault had dropped the command. The plan then judges the entry anew: it is asked about, or sent again.
- **A no that cannot be saved.** The disk can fail while a command is taken back. The command as it was made is then in the queue again. The process remembers the no (`EntryRows`), so it never sends that command: each later sync tries to take it back first, and sends nothing as long as that fails. The answer is `waiting`, which is true. Until it is taken back the queue behind it waits too.
- **After a restart in that state** nobody knows of the no. The command goes out by the rule for a command that waits (its row was not written since). The notes say that it was sent, so what the person changed after it is an edit after a send, and goes out next. In the end the last save is on all computers. In between they had the older value, or lacked the setting.
- When this happens inside `entryCommand`, between its two pulls, the answer is the refusal: `STALE_RECORD` or `VAULT_FULL`, and the command was not made.
- A command whose attempt is not known (an older Crescent ran in between, or what is kept beside the state was lost) is taken back too, and planned again.
- After a long absence the vault comes as a snapshot, and the row's number is that of the snapshot. So a command that waited longer than the journal reaches is always taken back, and the person is asked. That holds for a new row too: no row is to be seen, but one can have been written and deleted outright before the snapshot. Such a command is planned again. The number of the snapshot is kept, so an ordinary restart takes nothing back.

**The limit.** The Hub cannot ask any of this. A write that reaches it between that last pull and the command is still replaced unseen. The time for it is one request, not days. The computers that hold the replaced version are asked (2.1). Only a condition that the Hub checks can close this (1.5; not built).

**A Hub that is moving** takes no command but its own computer's. That computer sees it first, and answers `MOVING` or `MOVE_IN_PROGRESS`. A joined computer cannot see it: pulls go on as always (`sync/hub.cc`, `Hub::Pull` asks neither `RefuseWhenHosting` nor `RefuseWhenFrozen`), `hello` and `handover` do not say it, and `move/status` answers "aborted" to every device but the one that takes the role (`sync/hub_server.cc`, `HandleMove`). Only `ack` is refused, and only during a move to or from Crescent Cloud. So an entry can be queued then. It waits with everything else, since a pin would be refused too, and is looked at again when the Hub takes commands once more.

A pass sends at most 20 entries and looks again soon. Each costs a few round trips, so a first sync of 200 rules takes minutes **(U)**.

**What remains.** Crescent can crash, or the connection can drop, between steps 7 and 8. Then **one** command waits in the queue.

- It is sent at the next connection, or taken back if the row was written meanwhile. It is sent also if the switch is off by then. It goes only to its own vault: the queue belongs to that pairing.
- Settings names it: "Rule `figma` is still on its way to your other computers."
- If the person goes back to an older Crescent before it was delivered, the older guard refuses it. That computer then sends nothing more, pins and tabs included, until Crescent is updated again. On the Hub's own computer nothing holds it: the older build can send it as it was made. This cannot be removed without a change to the older build. The release notes say to let sync finish first.

**A menu entry whose command became a program meanwhile** follows the same rule. Until the command is made, the last look also compares `commands.jsonc` and `local/commands.jsonc` with the ones the entry was read with (`EntryCommandFiles`). When either is another one, nothing is made and all is planned again. A command that is in the queue already, after a push that failed, still goes out later. That is no risk for the others: the row holds the name of a command and not what it does, and the computer that receives it asks its own commands (5.2).

**Turning the switch off** says: "What was already sent stays on your other computers." If one command waits, the line above follows.

### 1.5 The contract

SPEC:325 says a joined desktop "sends of the collections only this". With entry rows that would be untrue. So the text lands before anything sends. The owner has allowed it. The table is the plan as it was; what row 2 did of it is below.

| Where | Change |
| --- | --- |
| SPEC:79, SPEC:81 (3.3) | A device resends the exact bytes, and may seal a command again only when the epoch moved on. One more case: after a pull to the head that does not have the command, it may seal **a command with no effect** under the same `commandId` and `deviceSeq` (1.4). Both Hubs and both reducers take it today; the text does not name it |
| SPEC 8.2, SPEC 10 | **A condition checked by the Hub**, for the limit in 1.4. The Hub cannot read a command, so it can only be about numbers. The smallest form seems to be a parameter of the request and not of the envelope: `POST /v2/ops?ifHead=<n>` is refused, with nothing stored, when the Hub's head is no longer n. The journal and the readers do not change **(U)** |
| SPEC 8.9 | A Hub that holds writes says so in the answer to a pull, so that a joined computer can wait before it queues (1.4). Not needed for safety |
| SPEC:325, SPEC:359 | Name the entry rows of 6.15. The first also misses the look rows today |
| SPEC, a new 6.15 before `:408` | The kinds, keys, two shapes, sizes, who may send, what a reader ignores |
| SPEC:395 | `customizations` is a switch name; it fits the pattern. `cfg` stays 1: nothing reads it, and the switch says which computers sync entries |
| `vectors/entry-records.json`, `manifest.json`, `src/entries.mjs`, `scripts/vectors/entries.mjs`, a test | New. No existing vector changes |

**Built (row 2):** all of it but two lines. The condition that the Hub checks and the sign in the answer to a pull are not in the specification: they change the wire, and the limit of 1.4 stays. Two more sentences had to change: SPEC 10.5, which also says that a client sends the same bytes again, and the list of files in SPEC 14. `cfg` 2 was planned and left out: nothing reads the number, and it would change `dev-records.json`.

The other way, hiding entries in `look.` rows, needs no text and is not recommended: they would use up the 1024 look rows a vault may hold (`sync/look_sync.h:30`).

## 2. Conflicts and deletes

### 2.1 The rule

For each id there are three states: **here** (in the file), **record** (in the vault) and **base** (what the two last had in common). A state is a hash, "deleted", or nothing. A base can also be **unsure**: the entry was here, and what the two had in common is not known.

**What is not known is never taken for "no".** A record says whether a command of this computer's for it still waits, and which versions were replaced unseen. If the caller could not tell, the planner asks, or it holds the entry as "on its way" where a command was sent. That an entry was here is noted at the first look, before anything holds it, and also when no row of it exists yet. Else an entry that was held or refused at first and then taken out would come back unasked, as soon as another computer publishes one. That the two were the same is noted too, as "unsure", when it is not known whether a command waits. Else an old value that is put back here later would look unchanged, and the record would replace it.

| Case | What happens |
| --- | --- |
| here = record | In step. The base is set to it |
| here = base, the record changed | The record is taken. A record that says deleted removes the entry here |
| record = base, changed here | Sent |
| a base, and **gone here** | Held as removed here, whatever the record is now: 2.2 |
| both changed, and differ | **Asked** |
| the base is unsure, and they differ or it is gone here | **Asked** |
| no record, whatever the base | Sent. The base is "unsure" until the command is known to be the row |
| no base, not here, a live record | Taken |
| no base, both there, and differ | **Asked**, and the base is unsure from then on. If the person takes the entry out while the question is open, the record does not take its place |
| here = base, and a command that had not seen this version replaced it | **Asked**: see below |
| the record is not usable here | Nothing is sent or taken: 4.4 |

**Commands that did not see each other.** A command can wait in a queue for days, and two computers can send at the same moment. The later one then replaces a version its writer never saw, and the third computer, or the first, would take it without a question. The journal shows this: the command's `baseSeq` is below the number of the row it replaces, and another device wrote that.

**Such a write breaks the chain.** What was seen before it proves nothing any more. A has X. B read X and wrote Y. C's command, made before X was there, writes Z over Y. B had seen X, but C had not, and Z is C's. So after such a write no earlier version counts as seen, and every computer whose base is one of them is asked, also one where nobody edited anything. That is a question more than needed when C had seen X and only missed Y. The simpler rule was taken, because such writes are rare now (1.4). From that write on, what is seen counts again.

So a record says either that every writer had seen what was there (`EntryRecord::unseen` is there and empty), or it lists what was seen since (`seen`). A base among those is followed, and any other is asked. `entryRecords` supplies them. The planner still takes a list of versions in `unseen`, as in row 1; the core no longer fills one in.

**When the story of a row is not known whole.** A computer that took a row from a snapshot has not seen how it came to be: one that just joined, or one that was away longer than the journal reaches (90 days). So has one where an older Crescent ran in between. Its record then has no `unseen`, but `seen`: the versions it does know to have been replaced by somebody who had seen them. A base among those is followed. Any other is asked. Without `seen`, a computer that joined late would be asked about every change of the others for ever.

A base without a row counts as no base. It is kept in the notes, because rows never vanish. An entry made again after its deletion was synced is sent: its base says "deleted", and the record still does.

The rule for themes sends an edit over a newer record and lets an edit beat a deletion (`StepFor`, `sync/record_sync.cc:141`). That is the clock deciding. So entries get a small planner of their own, a pure function over three maps. Kept from the engine are the quiet time (`sync/record_host.h:102`), the waits after a failure (`:130`) and the folder's marker (`:85`).

### 2.2 The questions

There are two, each at most once for a file. They stay until they are answered. No answer is a fine answer.

> **3 rules are different on this computer and on your others:** `figma`, `jira`, `news`
> [Use the others'] [Use this computer's]

> **2 rules are gone from rules.toml here:** `figma`, `news`
> [Remove on all computers] [Put them back]

- The first shows both versions of each entry. "Deleted" is a version.
- An answer is bound to the ids, to the two versions shown for each, and to the journal number of the row. If one of them changed since, that id is asked again, also when the row holds the same value once more. The same value here again needs no number: it is what the person was shown. A row whose number is not known (0) takes no answer.
- Each question has an id that no other question of the run has. It stays while the entry, both versions, the number, the vault and the config folder are the same. A press is for that id, counts once, and does nothing when the question is not open any more: another window answered it, or it is another question by now.
- "Use the others'" and "Put them back" take the record. The other two send.
- **Limit.** "Use the others'" was pressed for B, and C has come meanwhile. When the press is carried out before C is known here, B is written, and C arrives as any later change does, without a question. The person gave up the local value, the replaced file is kept, and C is an ordinary later change.
- A missing or an empty file is the second question too.
- Removing an entry with a button in Settings is explicit: the button says "on all your computers", and the deletion is sent. The settings have no such button today: nothing in the product calls `RemoveValue` (`browser/config_service.cc:3799`).

So missing entries, however many, delete nothing by themselves, and there is no threshold.

### 2.3 The cases

| Case | What happens |
| --- | --- |
| Off for months | Unchanged entries follow the vault. Entries changed on both sides are asked |
| Off for longer than the journal reaches (90 days) | The vault comes as a snapshot. Every entry whose row changed meanwhile is asked, also if it is unchanged here: whether its version was replaced unseen is not known |
| Renamed id | The new one is sent. The old one is asked about as gone |
| Two computers made one id | Equal values: in step. Else asked |
| The file does not parse, is a link, cannot be read, is over 1 MiB | Nothing is sent, taken or asked for this file. Other files go on |
| Safe mode | The host is not made (`browser/theme_sync_browser.cc:63`). Nothing is read |
| The vault was made anew, or a Move to another account | The notes name their vault. Under another vault every base is forgotten before anything else. Nothing is deleted, differences are asked |
| The config folder was replaced or restored from an old copy | The marker is missing, another, or older (`RecordFolderChanged`, `sync/record_host.h:85`), and the notes had something in common with the vault for this path: all of that, and every row there is now, is unsure. Differences are asked, and so is what the folder lacks |
| The first use | The notes have nothing in common with the vault for this folder. What only the vault has is written into the file, without a question. Under another vault, another device or another path of the config folder it is a first use again |
| The data folder is copied to another computer | It takes the switch with it, as it does every setting. The new computer still has to be connected by a person |
| The notes are missing, or older than the checkpoint (3.1) | Every entry that was noted, or has a row, is unsure: each difference is asked |
| Another folder is at the same path since the file was read | The plan is not written and not sent: plan again |
| The file is edited or undone after it was read | Nothing of that is sent. The file, the folder and its marker are looked at once more on the config folder's sequence before each command, also between two of one pass, and again by the vault itself after each of its pulls (1.4, steps 7 and 8). If the entry has another value, or is there or gone against the plan, nothing goes out, and all is planned again. An edit after the last of these looks is an edit after a send: the next pass sends it. A command that waits because the Hub is away goes out later without another look |
| The switch goes off, the link or the party changes, no answer comes, Crescent quits | The pass is given up as a whole, also when all is as before a moment later. Its token is looked at right before the exchange of a file, also when a write that was cut short is settled, and by the vault right before a command is made and right before it is sent. A move that holds the Hub or pauses the pairing sets it before the freeze is queued |
| An editor saves its old text over a change that arrived | A new entry that vanished is asked about. An entry that went back to its old value looks like an edit and **is sent**. This limit stays; each computer that takes it keeps a copy |

An entry that changed less than 10 seconds ago is left alone, and so is its whole file.

## 3. Writing files

### 3.1 The intent

The notes are one file in the browser's data folder: the vault, the device, the marker, the bases, the commands of 1.4, the answers of 2.2 until they are carried out, and at most one **intent** for each file. Notes of a later format, and notes that are damaged, are never taken for empty ones: entry sync then does not run. Damaged is also: over 8 MiB (looked at before parsing), a count below 0, a name of a file beside that `PublishFile` does not make, an intent with the entry of another file.

**The notes on the disk are the ones that count.** They are read and written only on the config folder's file sequence, and no caller hands in notes of its own. A read that was asked for before a write answered then sees what the write left. A plan made from older notes is not written: plan again.

**Lost and old notes.** The notes have an id, and a count that every save raises. The caller keeps both somewhere else, in the Profile's preferences: the **checkpoint**. Notes that are missing, have another id, or have a lower count are lost. What they knew, and every key that has a row or a command that waits, is unsure from then on, and the notes get a new id. It is a first use only when there are no notes and no checkpoint. Notes without a checkpoint are also taken as lost: that costs questions, and nothing else. While the rows are not known yet, nothing is done.

What the checkpoint does not see:

- It is written a little after the notes. Notes that are older by only the saves of the last moment before a crash pass as the newest.
- If the preferences and the notes are put back together, from one backup, both are old and agree. The marker of the config folder tells it when the folder was put back too, and nothing tells it when only the data folder was.
- An entry that has no row and no command, and is taken out between the loss and the next look, is not known any more. If another computer publishes one, it is taken.

1. Read the file and plan. The folder that was read is remembered by what it is (volume and number), not by its path. A write into another one is refused.
2. Make the new text in memory. Check it (4.3).
3. Flush the folder. A volume that cannot flush a folder cannot say when a new name is on the disk: nothing is written there, and Settings says so. Then copy the file to `config-backups/` (`browser/config_sync_files.h:75`). It keeps ten (`sync/record_host.h:29`). No copy, no write.
4. Write the new text whole into a file beside it, under a random name.
5. Save the intent: the file, the hash of the old text, the hash of the new text, which files the two are (their number and time), the name of the file beside it, the path of the config folder and which folder that is (device and number), and the entries with their versions.
6. Exchange the two (3.2). Where there was no file, the new one gets the name only if nothing has it by then.
7. Move the old file into `config-backups/` (3.2). If that fails, it stays where it is, and the intent stays.
8. Flush the folders, whatever came of the write: the one the old file is in now, then the config folder. If that fails, the intent stays.
9. Renew the marker of the config folder, and flush the folder. If that fails, the intent stays. The marker comes after the file: a backup of the folder that is made between the two has the new settings and the old marker, and is asked about when it is put back. The other way round it would have the old settings and the marker of now, and nobody would notice.
10. Save the new bases and the marker and drop the intent, in one write. Without the flush, a power failure could bring the old text back under the new bases, and the old value would be sent as an edit.

On macOS every flush here, also of the new text and of the notes, is `F_FULLFSYNC`: with `fsync` alone the drive may write a later step first. Where that is not supported it is `fsync`.

At the next start, and before any plan, an intent is settled:

| The file is | What happens |
| --- | --- |
| the new text | The entries become the base |
| another, and the file beside it still holds the new text | The exchange was not made. The intent is dropped, and the bases stay |
| another, and the file beside it is gone or has the old text | An entry that has the version of the intent gets it as its base. The others become unsure |
| not the new file, and the file beside it is neither the old nor the new one | Every entry of the file, and of the one beside it, becomes unsure |

First the file beside it is dealt with, and nothing is removed: whatever it is, it is moved into `config-backups/` (3.2). If it is neither the old nor the new file, it is a save of the person's. The text alone does not tell: a person can save the old text once more. So a file with the old text that is another file, or that was written to since, is a save too.

- If the file is the new one, that save was not put back yet. The two are exchanged again.
- Else there were two saves, and a stop can come at any moment of putting them right. **Nothing tells which of the two is the later.** So the file stays as it is, the other save is moved, all their entries are unsure, and a sentence tells the person where it is. "Unsure" is saved before the move, because after it nothing shows that there were two. The intent loses its entries in the same save, so that a stop after it cannot make them certain again.

Before the files are exchanged here, the caller is asked whether the pass is still wanted, as for the write itself. If not, nothing is moved and the intent stays for the next time. A write that settles its own exchange does not ask: that only puts a save of the person's back, and with the switch off there may be no next time for long. When bases move, the marker is renewed here too, before the notes are saved.

A base also moves without a write, when the file and the row are the same already. Then the marker is renewed right before those notes are saved. And when an older copy of the folder was found, the notes are saved first and the marker is written after them: else a stop between the two would leave an old folder with a new marker, and notes that do not know it yet.

Only the name in the intent is ever looked at, never a name that looks right. The folder is flushed here too, before the notes say that it is settled. If the folder was moved to a volume that cannot flush it, the intent does not stay for ever: it goes, and every entry of the file is unsure.

If the file cannot be read at that moment, or does not parse, the intent stays and nothing is planned for the file.

**The config folder.** An intent holds for the folder it was begun in, and for no other. While that folder is not there, or another one is at its path, the intent stays, nothing is changed in the notes or in the folder that is there, and Settings says so: the first one may be on a disk that comes back, with a save of the person's beside the file. The folder is known by its device and its number. A device can have another number after a restart, which is just when an intent is settled. So with the same folder number, one of the write's two files, with its number and time, counts for the device. When the notes are bound to another folder (`BindEntryNotes`), its intents go, and the caller gets the path of each file that may have been left there. The caller tells the person before it saves the notes.

Without the intent, a crash after step 6 would leave a taken value on an old base. If the record then went back to that base, the taken value would be sent as an edit. The third line of the table was "keep the old base" at first. That took the new value again over one the person had put back after the crash.

**What is left:**

- A crash between steps 4 and 5 leaves the file beside it for good. It does no harm, and nothing removes it.
- When the notes are lost while a save of the person's is beside the file, the save stays there under its `.crescent-tmp-` name, and nobody is told.
- A disk that says it has flushed and has not is not covered.
- While the config folder of an open write is not there, nothing of that file syncs, and Settings says why. A new folder at the same path is not enough to go on, and neither is a copy of the old one: it has another number. The way out is to put the folder back, to use a config folder at another path, or to delete the notes, after which everything that differs is asked.
- After a restart that gave the disk another number, an intent whose two files were both replaced meanwhile is not known to be of this folder. It stays in the same way.
- What `left_behind` names may be gone, or hold the text of Crescent's own write. Row 5 looks whether the file is there, and says "may".

### 3.2 The replacement

`ReplaceUserFile` in the config service looks once more, then renames. A save in between is lost, and its comment says so (`browser/config_service.cc:1898`).

`PublishFile` (`native/core/fs/publish.h:112`) does better, and theme templates use it. It **exchanges** the two files and then looks at the one it took out. If that is not the file the plan was made from, it exchanges them back and answers `kChanged`. The person's save is then in place, and the pass plans again. What comes back in this second exchange is looked at too: if it is not the new text, the person saved once more in between. Then the later save gets the name, nothing is removed, and 3.1 sets the other one aside.

**No file that had the name is ever removed by the write.** An editor may have opened it while it had the name, and may write into it later. So it is moved, by a rename, and stays the same file:

| Where | What | How long |
| --- | --- | --- |
| `config-backups/replaced/<file>/<time>/` | what a write that arrived replaced | the newest 10, and every one that is younger than 30 days by the clock at the next move |
| `config-backups/saves/<file>/<time>/` | a save of the person's that is not in place | Crescent never removes one |

Both go from the config folder that was opened and compared, not from its path. When another folder has the path by then, nothing of it is copied, moved or removed, and the intent stays.

The copy of 3.1 is made all the same: it is what the file held, whatever is written into the old file later.

Where there was no file, the new one gets the name by a rename that does not replace. A volume that has no such rename is refused, like one that cannot exchange. `PublishFile` can also use a link there and remove the first name after it, and theme templates do. Entry sync does not: after a stop, "the person deleted the new file" and "it never had the name" would look the same.

So entry sync writes through a new call of the config service, on the same file sequence as Settings' writes, that uses `PublishFile`. The person's own `.bak` is not touched.

**What is left:**

- The 30 days follow the clock at the move. A clock that is set forward for a time makes the files older than they are.
- For a moment the name holds the new text before it is taken back. A program that reads then sees it.
- An editor that holds the old file open and writes into it after the last look writes into `config-backups/replaced/`. The save is not lost, but it is not in place, and nobody is told: Crescent does not look at that file again.
- A volume that cannot exchange two files, cannot rename without replacing, or cannot flush a folder: nothing is written, and Settings says so.
- The sentence about a save that was set aside is given once. A crash can lose it. So the card lists what is in `config-backups/saves/`, and does not rely on the sentence.
- A file that its owner may not write to is not replaced, although the folder would allow it. This is looked at again right before the exchange. A change by another program of the same user after that look is not covered.
- A folder that is put in the place of the config folder while a copy for `config-backups/` is made can get that copy. It is a copy, never the person's own file, and nothing in that folder is moved or changed.
- When the folder of the saves changed, all of its names are read once. After that at most 60 of them are looked at.
- A write that was cut short, with a save of the person's beside the file, is settled by the next pass. With the switch off there is none until it is on again. The save stays beside the file under its `.crescent-tmp-*` name until then.
- `config-backups/` and names of the form `.crescent-tmp-*` are Crescent's own places, as in theme sync: old copies there are removed (not those in `saves/`), and a person should keep nothing in them.
- `PublishFile` is for POSIX systems (`native/core/fs/publish.h:3`), and so are the backups. So on Windows entry sync is not offered in v0.2. On Linux only a Hub's own computer takes part, because the joined path is built for macOS only (`browser/config_sync_glue.cc:65`, `:112`).

### 3.3 The editors

`SetValue` and `RemoveValue` change one key and no other byte (`config/toml.h:158`, `:160`). That is enough for settings, with one exception, which is held as "Written in a way Crescent does not change": a key inside an inline table (`appearance = { tab_size = "large" }`), because the editor writes that table again whole. When a key is taken out, a comment on its line stays, on a line of its own. Rules and menus need the two editors that are being built now: set a whole table, and remove one, which is refused today (`config/README.md:115-116`). Their names are not known here **(U)**. An entry written in a form they refuse is held as "Written in a way Crescent does not change".

## 4. The contract of an adapter

An adapter is what one kind of entry adds: a few functions and a table of refusals. Every adapter keeps these rules.

**4.1 Raw values.** The hash is of the value as it is written in the file, in canonical JSON. It is not of what the reader made of it: `favorite_columns = 5` travels as 5, also where a reader shows it as 4. The same function hashes an entry from the file and a value from the vault. A float, a date or a key that canonical JSON cannot hold (`config/canonical_json.cc:94`) is held.

**4.2 Presence is not the reader's result.** The adapter first lists what the parsed file holds, then asks the reader about each. An entry the reader refuses, or one that is not a table, is **there**: it is held, and it is never "gone". Text that does not parse gives no list at all.

**4.3 The whole candidate is checked.** Before a file is written, the real reader of that file reads the whole new text. Each changed entry must be read without a warning and have the hash of its record. Every other entry must have the hash it had, and there must be no new warning. Otherwise nothing is written.

**4.4 A record this build cannot use** has a later `v`, an unknown shape, an unknown field or a value the reader refuses. It is **unsupported**. It is not a deletion, it is not taken, and nothing is sent over it, also not an edit made here. The entry says "Your other computer's version needs a newer Crescent". A row whose kind or key is not known is ignored.

**4.5 The exact JSON.**

| Kind | Key | `value` |
| --- | --- | --- |
| setting | `cfg.set.<section>.<key>` | the value alone: `"compact"`, `true`, `4` |
| rule | `cfg.rule.<id>` | the table's fields: `{"site":"figma.com","space":"Design"}` |
| menu node | `cfg.menu.<dotted id>` | the node's plain fields. A child table is its own entry (`config/menus_map.h:27-28`) |
| panel | `cfg.panel.<id>` | the table's fields |
| widget | `cfg.widget.<id>` | the table's fields |
| mode | `cfg.mode.<id>` | the whole file as one table. Its comments do not travel |
| command | `cfg.cmd.<id>` | the entry without its `id` (step 9) |

A key is at most 64 characters. An entry id is at most 48 bytes (`config/entry_id.h:21`), so every key fits.

**4.6 The loop test.** Two computers with one Hub: one with this build, one with a build that knows one field less. Random edits, removals, restarts, lost answers and answers to questions. Then no more edits. After a bounded number of passes neither sends a command and neither writes a file. The same runs with a third computer that has no entry sync, whose state hash must stay equal.

Two more tests for each adapter. Every file operation fails once, and no entry is lost or deleted anywhere. And for each rule here, a one-line change that removes it makes a named test fail.

## 5. What may arrive without a click

### 5.1 Settings, key by key

All keys of the shipped map (`config/settings_map.cc:52`). The list of those that sync is fixed in the core and used when sending and when taking. A key added to the map later does not sync until someone adds it to the list.

| Key | | Why |
| --- | --- | --- |
| `appearance.page_frame` | **syncs** | Looks. See below for the hook |
| `appearance.favorite_columns` | **syncs** | Looks |
| `appearance.dim_unloaded` | **syncs** | Looks |
| `appearance.tab_size` | **syncs** | Looks |
| `appearance.tab_spacing` | **syncs** | Looks |
| `sidebar.side` | **syncs** | Looks |
| `sidebar.edge_reveal` | **syncs** | Shows the sidebar when the pointer is at the edge |
| `peek.size` | **syncs** | Looks |
| `peek.dim` | **syncs** | Looks |
| `appearance.mode` | local | Runs the `theme-changed` hook and writes theme templates |
| `peek.shift_click` | local | Decides where a link opens (question 2) |
| `peek.leaving_pins` | local | the same |
| `peek.new_tabs` | local | the same |
| `little_crescent.open_links` | local | Links from other programs open in another kind of window (`browser/quick_window.cc:1449`) |
| `little_crescent.idle_minutes` | local | Closes windows (`browser/quick_window.cc:1186`) |
| `little_crescent.hotkey` | local | Takes a shortcut from the whole computer |
| `little_crescent.remember_site_space` | local | Decides which Space a link opens in |
| `search.suggestions` | local | Sends what is typed |
| `search.hide_ai_overviews` | local | Changes the address that is sent (`browser/command_bar_scope.h:128`) |
| `search.hide_ai_other_engines` | local | the same |
| `search.safe_search` | local | the same (`browser/command_bar_scope.h:39`) |
| `search.private_engine` | local | Decides who gets the search |
| `content_blocking.ads_and_trackers` | local | Decides which requests leave the computer |
| `content_blocking.cookie_banners` | local | the same |
| `sync.themes` | local | Sends data away. (`Sync my customizations` is no setting of the file) |
| `scripts.control` | local | Lets programs drive the browser |

Most of these settings belong to a Profile until the person writes them into the file (`browser/file_settings.h:4-11`). Only what is in `settings.toml` syncs, and one that arrives applies to every Profile here. The card says "the looks in settings.toml".

**The hook.** A change of `page_frame` ends in `ApplyCrescentTheme` like a change of theme (`browser/settings_services.cc:199`, `:322`), and that asks the hooks to look again (`browser/theme_apply.cc:277`). No hook runs from it: the hook fires only if the theme or the colour mode differs from last time (`config/hooks.cc:92`), and the templates run only if the resolved look differs (`browser/themed_service.cc:83`). A test holds this for all nine keys. `appearance.mode` does change that state. Cutting the hook there would need a second path through the theme code, so the key is left out.

### 5.2 Rules, menus and the rest

**Rules** have six actions, and none runs a program (`config/rules_map.h:9`). A rule may move a link to another Space or archive a page earlier.

**Menus.** An entry that arrived may name only a **plain** command:

- a command or action of Crescent's own list; or
- a `url` entry, an `open` entry with an address, or a chain of only these.

Not plain are `run`, `provider`, an `open` with a path, and a chain that has or names one. `CommandRunsProgram` (`config/commands_map.cc:1906`) is close but does not count an `open` with a path, so this is a new check beside it.

**The check is built** (`config/program_check.h`), and is asked in the three places below. It answers "no program", "a program" with the way there, or "not known", which counts as a program. It holds back four of Crescent's own commands that the list above lets through: `superboost.toggle_site` (a SuperBoost may hold a script), `url.email` (opens the mail app), `page.go_home` (the Home page is a setting or a launch flag, and can be a file) and `mode.off` (what a mode brings is not looked at, as for a `mode` step). A mod's panel is held back too. It does not count what this computer does by itself at an event, such as the person's own hooks: a rule that moves a page to another Space can set off `space-switched`, as a click can.

**What "a program" means here (decided 2026-12-23).** It is the person's: a command line, a script of the config folder, a hook, an app, a mod's or a SuperBoost's own code. Crescent's own page code is part of the browser and does not count, such as the picker of `superboost.zap` and the reader of `snapshot.take`.

**Known limit: a web address is "no program".** A site can redirect to an address of an app, and the app starts if the person has allowed that site to open it always. Any link does the same, so this is not held back.

It is asked three times:

1. **When sending.** A row that names another command is held: "Names a program on this computer".
2. **When it arrives.** Then it is not written, and held. So is a row that names a command this computer does not have, because the reader refuses it (`config/menus_map.cc:444`). Commands sync since step 9 ([step-9.md](step-9.md)), and each waits for a click, so such a row is written after the click.
3. **When it is used.** `commands.jsonc` can change later, so that a harmless name becomes a program. The bar asks when it lists the row (`browser/command_bar.cc:1945`) and again when the row is run, beside the question whether programs may run (`browser/command_actions.cc:359`). It then says "This menu entry came from another computer, and the command runs a program here."

For the third, the notes remember the version sync wrote. While the entry still has that hash, it counts as arrived. Once the person edits it here, it is theirs. If the notes cannot be read, every row counts as arrived. An override that arrived does not rename or hide an entry that is not plain.

**Built** (row 6), with these words for the third: the row's title says "came from another computer, so it may not start a program", and Return does nothing. The mark is `EntryNotes::arrived`, beside the bases and not one of them: it outlives the vault, and the first edit here ends it. A command that is missing here and one that starts a program here both hold a row that arrives, and it is written by itself once `commands.jsonc` allows it.

**Panels.** `open_at_start` is taken out before the hash is made, ignored in a record, and kept as it is here. It is the one field that is not raw. **Widgets** travel only with `source = "mod:…"` or `hidden`; one with `exec` is held at both ends. The core holds this already (`EntryMayTravel` in `sync/entry_sync.h`), when a command is made, before it is sent and for a row that arrives. An entry of this computer that does not travel has the reason `STAYS_HERE`. **Modes** travel only if every setting in them is on the list of 5.1 and every widget passes this rule. Which mode is on never travels. This is in SPEC 6.15 already, so that no client sends another mode before row 7 is built.

**Built** (row 7). A mode is held as well when its reader leaves anything of it out, so a field that a later version would run does not arrive unseen. A mode has no command, hook, key or script, and a widget that travels has no `on_click`: nothing that arrives here can start a program, and no mark like `EntryNotes::arrived` is needed. A `modes/` that is missing after this computer had modes is not taken for a removal: all modes wait until there is one, also an empty one.

What stays on this computer (a program, something local, a secret) is held with its reason, whatever the others do. It is never a question and never removed: an answer "Use the others'" would take away what was never sent.

Known limits of row 7, which stay:

- **The order of the rules in a mode does not sync**, as in `rules.toml`. The value has its keys sorted, so two computers can both say "synced" and apply another rule first. Rules that overlap need an `order`.
- **After a crash in the middle of a removal** a save of the person's can keep its temporary name (`.crescent-tmp-…`) in `modes/` until sync runs again. If another `modes/` was in the place for a pass meanwhile, it keeps it for good. Nothing is deleted.
- **A change of comments alone is no edit.** It does not keep a mode that was removed elsewhere. The text is in `config-backups/`.
- **33 modes.** A file that the person adds at the very moment a mode arrives can make one too many. The browser reads the first 32 and says so.
- **What is held or cannot be settled is tried again at every look**: in memory, or with one move that fails.

`local/` files never sync. The browser reads `local/menus.toml` and lays it over `menus.toml` (built for row 6). So a menu entry that arrived is beneath this computer's own, and a row that is run may be of either file: only one of `menus.toml` can have arrived.

### 5.3 A bad computer of the same account

It has the vault's keys, and can already change pins, tabs and themes. With this it can also change the nine looks, change or remove rules and menus, and give one of Crescent's commands a false name in the bar (question 3).

It cannot run a program, change a setting that decides what leaves the computer, turn on a mod or a mode, or turn on a sync switch.

It can send deletions for everything. An entry not changed here then goes, and the copy in `config-backups/` stays. Eleven changes push the oldest copy out. That is a limit of this design. The answer to a stolen computer is to remove it from the vault.

### 5.4 Secrets

The nine settings hold no free text, so the first step needs no scanner. Rules and menus do: every string of an entry goes through `LooksLikeSecret` before it is sent. The id goes through it too, for every kind, since the key of the row says it: such an entry is held here, and a row with such an id is not taken. A hit holds the entry and names it, never the text: Settings and `config-status.json` have the first four characters of such an id. **Built** (`config/secret_scan.h`), and asked by both adapters.

## 6. In the browser

### 6.1 The host that exists

`ThemeSyncHost` cannot take a second kind as it is: its notes, plan, files and commands have theme types throughout (`browser/theme_sync_host.cc:29`, `:44`). Making it general is a refactor, and this design does not do it.

What does exist is a second, smaller object beside it. `ConfigSyncLink` keeps this computer's record with its own passes. It uses the same call to the vault, the same place, link and party, stops while a Move runs, and waits for a fresh pull after one (`browser/theme_sync_browser.cc:83`, `:90`).

**Entry sync is a third object of that kind**, with one adapter for each kind of entry.

The theme host needs one small change. Only it adopts the account link, judges it, and offers the Move, and only while theme sync is on (`browser/theme_sync_host.cc:797`, `:916`). It must do these also when only `customizations` is on, and then stop before the theme records (`:1170`). That is `ThemeSyncHost::Place::link_on`, and a pass that ends after the gate.

A Move needs nothing new for the notes. They name their vault, and under another vault they are emptied and saved before anything is planned. Entry sync does not run until the Move is on the disk.

### 6.2 What Settings shows

One card under Theme sync in Settings › Account:

- the switch **Sync my customizations**, with one sentence that says what syncs;
- one line for each file: "Settings: 7 synced, 1 waiting, 1 not synced": waiting for an answer or on its way, and held for a reason;
- the entries that are held, with the reason;
- the questions of 2.2.

`config-status.json` lists ids and reasons and no values.

**Built** so for `settings.toml`, with three lines more, and a focus that stays on its button while the card is drawn again: what is not known ("What Crescent remembered … was missing or old, so it asks"), the newest 20 saves that are in `config-backups/saves/` (the folder is read again only when it changed), and, after the switch went off, the names of what may still arrive.

**Row 6 added** a line and the two questions for each file, the names of the commands that another computer renamed or hid, and, where more than three entries of a file are held for one reason, one line for all of them. A question names ten entries with their values and forty more by name.

| Held because | Words |
| --- | --- |
| a menu entry names a command that is not here | "Names a command that is not on this computer." |
| it was removed elsewhere and names a program here by now | "Taken out on your other computers. It names a program on this computer, so it stays here." |
| its group is missing or held | "The group it is in is missing, or is held back itself." |
| past what the file's reader reads | "Past the most entries that Crescent reads from this file." |
| a group that is none any more on the others, with entries in it here | "No group any more on your other computers, but entries in it are still here. Take those out of it in menus.toml, and this follows." |
| over one row | "Too large to sync." |
| past the cap | "You have reached the limit for synced customizations." |
| names a program or a path | "Names a program on this computer." |
| the scanner hit | "Looks like it holds a secret. Take it out, and this syncs." |
| a widget or a mode that does not travel (1.2) | "Holds something that stays on this computer." |
| the reader refuses it | "Has a mistake, so it is not sent." |
| the record is of a later format | "Your other computer's version needs a newer Crescent." |
| the record is of this format, and the reader refuses its value | "This Crescent cannot use your other computer's version." |
| other changes wait, or no Hub | "Waits until your Hub can be reached." |

## 7. The rows

Lines include tests and are guesses **(U)**.

| Row | What | Lines | Needs | Before the owner's word? |
| --- | --- | --- | --- | --- |
| **1** | Core, pure: the two shapes, the sizes, the planner of 2.1, the notes with the intent, `EntryOpsAllowed` as a function nobody calls yet | 900 | – | **build and merge** |
| **2** | SPEC 6.15 and the other changes of 1.5, vectors, the JavaScript reference; the core reads the vectors | 450 | the shapes of 1 | The owner has allowed it. **Built**, without the condition that the Hub checks and without the sign in the answer to a pull (1.5) |
| **3** | Core: `entryRecords`, `entryCommand`, the line in the guard, for replica and Hub. `entryRecords` gives each row its journal number, whether a command of this computer's for it is not back yet, and the versions replaced unseen (2.1). The first and the last are kept beside the state: a stored state has neither. If that cannot be read, the story is unknown and all else goes on. All three must be filled in; what is left out is unknown and is asked. A row that was loaded gets the number of the state it was loaded with, never 0. A key that was sent and has no row gets a record too, or nobody says whether its command waits. `entryCommand` takes the name of the attempt (1.4) and keeps it with the command, and `waiting` is that name: "" when nothing waits, "?" for a command of ours whose name is not known. **Built** (`sync/entry_rows.h`), with `seen` for a row whose story is not known whole (2.1), and with commands that are taken back (1.4) | 500 | 1, 2 | build, **not merge**: it opens the guard |
| **4** | Files: the config service's write through `PublishFile`, backups, settling an intent, the settings adapter with its list | 700 | 1 | **build and merge** |
| **5** | Browser: the entry sync object, the change in the theme host, the switch, the card, the questions, the computer record. It keeps the checkpoint in the preferences after every answer, and never lets it go back for one id. It names the keys of the rows, and of the commands that wait. It renews the marker before the first plan. It drops a take when the row's journal number is another one than in the plan (`EntryStep::record_seq`), and plans the file again. The card lists `config-backups/saves/`. **Built** (`sync/entry_host.h`, `browser/entry_sync_host.h`). The rows are asked for again after the file was read, so a plan is always made from the rows of that moment, and a take cannot be older than its row | 1,100 | 3, 4 | build, **not merge.** With it settings sync: **the first useful step** |
| **6** | Rules and menus: two adapters, the plain check in three places, the scanner, the Remove button. **Built** (`sync/entry_tables.h`, `sync/entry_hosts.h`). "Remove" is the answer "Remove on all computers" to the question about an entry that is gone from its file; there is no button for one that is still in it | 1,000 | 5, the two editors, the scanner | only the check and `local/menus.toml` |
| **7** | Panels, mod widgets, modes. **Built** (`MakeLayoutAdapter` in `sync/entry_tables.h`, `sync/entry_modes.h`). SPEC 6.15 got the sentence about `open_at_start` | 700 | 6 | no |

Rows 1 and 4 can be merged at once, and nothing calls them. If time runs out, stop after 5 or after 6.

Tests beside those of 4.6:

- each line of 2.1 and 3.1;
- the guard refuses two ops, a mixture, a `collection.delete` and an unknown shape, when queued and when sent;
- `entryCommand` with a Hub that stops at each of its steps, and a crash between steps 7 and 8;
- a save by an editor during the exchange;
- no hook and no template for any of the nine keys;
- a command that becomes a program after its menu row arrived.

## 8. After that

Planned in [step-9.md](step-9.md), which replaces this section where the two differ. What must be true first:

- **`commands.jsonc`.** **Built** (rows 9.1 to 9.3 of step 9), without chains that name another command of the person's. There is an editor for one object of the list; today Crescent never writes the file. Only `url`, `open` with an address, and chains of these travel. No `crescent.` entry travels: it would change where a name of Crescent's own leads.
- **SuperBoosts without a script.** A CSS file is often larger than one row **(U)**, so parts or another store come first. Hub files will not do: a Hub deletes a file that no node names for 30 days (SPEC:504). The receiver decides itself what counts as code. `enabled` stays local.
- **SuperBoosts with a script.** As above, plus a switch of its own. What arrives goes to the quarantine of the code trust path and runs only after a click on that computer for that exact text.
- **Mods.** Only a reference travels: address and commit. The click "Get it here" runs the steps of adding a mod. A record never removes or turns on a mod.

**Left out of v0.2:** `downloads.toml` (moves and deletes files), `keybindings.toml` (keyboards and systems differ), `links.toml` (arrays of tables), `live-folders.toml`, hooks, templates and pages (programs, paths or scripts), merging inside an entry, order in the file, a settings file for one computer.

## 9. Questions for the owner

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | May `packages/protocol/` get section 6.15, its vectors and the changed lines of 1.5? | **Yes.** Rows 2, 3, 5, 6 and 7 wait for it. **Allowed, and built** |
| 2 | Do the three Peek switches join the nine settings? They open nothing by themselves, but they decide where a clicked link opens | **Not in the first step.** Adding a key later is one line |
| 3 | May a menu entry that arrives rename or hide one of Crescent's own commands? It is what many will use menus for. A bad computer could give "Close Window" the name "New Tab" | **Yes**, and Settings lists what another computer renamed. If no, overrides stay local and row 6 is smaller. **Built as recommended**; the owner has not said it yet. To turn it round, hold every override in `MenusAdapter::List` and `Takes` |

## 10. Not verified

- Rows 1 and 3 to 7 were built and their core tests run. The parts of rows 4 to 7 in the browser were not built with Chromium when they were written; `docs/implementation-status.md` says what was tried since.
- How long 20 commands take, and whether a Hub limits their rate.
- What an older build shows when its queue stops on an entry command.
- That a Hub of today ignores a parameter it does not know on `POST /v2/ops` (1.5).
- How often two computers really cross at the Hub, so how often the broken chain of 2.1 costs a question.
- That a third object beside the theme host needs no more of it than 6.1 says.
- The sizes in section 7.
