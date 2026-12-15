# Command layer (portable half)

Issue #69: one place where every change to tabs, Spaces, folders, pins and settings is decided, done, recorded and, if the person asks, taken back. This
directory holds what needs no browser. The browser supplies an `Executor` (prefs for Spaces and folders, the pin stash for pins, the tab strip for splits and
Today) and calls `CommandLayer::Apply`; everything around that lives here.

| File | What it is |
| --- | --- |
| `command.h` / `.cc` | `Command`: exactly the command of sync protocol v2 (`{v:2, id, actor, cause, at, ops}`), so the same value goes to the executors and to `DeviceCore::Command`, and a remote device's command arrives in the same form. Actor types: `user`, `import`, `sync`, `script`; `agent` is reserved. |
| `policy.h` / `.cc` | Deny by default. A command from another device (origin remote) was authenticated by the journal and keeps the actor its author gave it, as provenance: it always passes. A local command: a person may do everything, an import everything except purge, a script nothing until the person grants it verbs (and, for settings, collections) in a table kept on this device, and `sync` (the transport, never an author) and `agent` (reserved) nothing. Only a `user` actor may edit the table. |
| `layer.h` / `.cc` | `Apply`: shape check (the sync core's own), command ids used once, policy for every op (a command with one op not allowed does not half run), execute, journal, notify observers. Remote commands are flagged by their origin, whoever their actor is, so the sync outbox does not send them back, and they are never undoable here. `Undo`, `Redo` and `UndoCause` (bulk, newest first, across actors) keep one history per actor, refuse (`CONFLICT`) to restore what someone else has written since, and are themselves recorded commands whose cause is the command they undo. A purge cannot be undone and is reported, not skipped. A record whose inverse cannot all be applied (`UNDO_PARTIAL`, `UNDO_FAILED`) is spent after reporting which ops did not apply, so it does not strand the history behind it. |
| `inverse.h` / `.cc` | `InverseBetween(before, after)`: the ops that put every node and record a command changed back the way it was, worked out from the states before and after so it includes the reducer's own side effects (a split that loses a pane dissolves; undo brings it back whole). A create is taken back by trashing the node; a page that changed type on leaving the Archive or Trash is moved back through a container that gives the old type; a purge, or a command whose undo would need more than the 256 ops of a command, is not undoable (reported as `NOT_UNDOABLE`, and what it changed conflicts with older commands that touched the same nodes). |
| `test/command_test.cc` | The layer with the sync core's reducer as the executor: commands are checked against what the sync core accepts, then applied, denied, journalled and undone. |

Not here (they need a Chromium build): the executors, converting the existing prefs and stash call sites to `Apply`, the AppleScript gate, the Settings table
editor, and the bridge that hands local commands to the sync core and applies remote ones.

```
npm run test:core     # builds and runs this with the other core tests
```

Known limits of the reference inverse (a real executor decides its own `touched` set and inverse): undo restores what a command changed, one node at a time. It does not notice another actor's later additions inside a container the command created (undoing the folder's creation trashes the folder with that pin inside; the pin is in the Trash, not lost), and an archived split whose tabs became pins on leaving the Archive is not restored tab by tab. Beyond that: A command that exchanges panes between two full splits through a temporary place can be
reported as `UNDO_PARTIAL` (`SPLIT_FULL`): both destinations are full until one pane leaves, and the inverse does not park one. Nothing is lost silently: the
result says which ops did not apply.
