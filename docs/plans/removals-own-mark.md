# 7.4 again: every deleted thing carries its own mark

(Proposal, 2026-12-25, after the second review of the core at 52a48d13, which reproduced losses that all come from one thing: what went with a deletion is known only to the computer that deleted, in a list (`went`, the watch) that can be wrong, late or lost.)

**The rule.** When the person deletes a Space or folder, each thing in it that they had (pins, splits' pages, folders, the Space) is trashed on its own, with its own marker: `node.trash` with the mark of 7.10, contents first, the container last. Nothing is deleted by being inside something.

**So the shared state itself says what was not deleted.** Under a container that is in the Trash WITH a mark, whatever is still there (its parent chain leads through that container) was not deleted by anybody: an *orphan*. No list, no watch, no memory of the deleting computer. (Under a container trashed without a mark, by an older version or a phone, things are deleted with it, as today. Held tabs, Today and Archive rows are no orphans.)

**Orphans go to the nearest live place.** Any computer that follows this rule and sees an orphan in the CONFIRMED tree, in a Profile it publishes, sends one `node.move` to the nearest live place: the closest live folder or Space above the container as its own record knows it, else the first eligible live Space of that Profile (not a made-up or pristine Home). No such place: nothing, and it is looked at again each round, for as long as it takes. A folder that would have to change Space is made again under an id derived from its own (if that id is free or already that folder; else its pages go to the place itself), its contents are moved, and the old, now empty folder is trashed with a mark: nothing is left waiting. Commands are cut by the publisher's own byte-aware batching. A move already waiting in the outbox is not queued twice.

**The receiving side** needs no special action. A thing trashed with its own mark is removed here, also when this computer had moved or renamed it and not sent that: the person deleted it. A container is removed only when nothing is left in it here. Something this computer added and has not sent keeps the container on this screen for a moment; it is published where it is (under the trashed container, which the reducer allows), is then an orphan like any other, is moved out on the Hub, follows here by the ordinary move, and the container goes. The container is never brought back out of the Trash for it.

**Undo** by the person: the things are present again, and each is moved back out of the Trash by the publisher as a returning pin is now. No `clean_below` for marked things: what was deleted on its own is in the Trash on its own.

**A marker** ends when the confirmed state shows its own thing in the Trash directly (or purged, or closed as a tab); a thing that is only hidden under somebody else's container gets its own trash all the same.

**What goes:** RemovalWatch, went, chain, RepairRemovals' waiting list, kRescue, out_first, "kept", taken_from_hub, the 30-day rule, saving anything before a send. `removals.json` keeps only the finished marker ids.

**What it costs:** a deleted Space of 500 pages is 500 small operations in two or three commands instead of one. The Trash holds the pages side by side instead of a Space with pages in it. If the host forgets the marker of one thing in a deleted Space, that thing comes back in another Space: the safe side.

**Accepted:** a thing deleted here while another computer moved it elsewhere at the same time is deleted. A move of an orphan that waits in a queue while somebody deletes that page on purpose brings it back once.
