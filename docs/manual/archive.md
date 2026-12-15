<!-- Copyright 2026 Crescent Authors. MIT License. -->
# The Archive

Archived tabs are kept for 60 days. Each computer's Archive is its own, as in Arc: a tab you closed on one computer is not in another computer's Archive, and what leaves the Archive after 60 days leaves only this computer's.

- **What expires.** A closed tab, split view, tab group or window in the Archive whose closing time is 60 days ago, and the pages an import brought to the Archive. The browser removes them when it has started, every few minutes while it runs (and after the computer wakes from sleep), and when you open the Archive. They are gone for good: Recently Closed in the History menu draws on the same list, so they leave it too.
- **What never expires.** Pins, Favorites and the tabs you have open. The History of pages you visited is a separate list and is not touched. An entry whose closing time is unknown, or is in the future (the computer's clock was set back), is kept. The Archive counts time by its own clock, which moves on no more than 2 days between two moments the browser saw: if the computer was asleep or the browser closed for longer than that, or the computer's clock jumped forward, only 2 days of the gap count, so entries are kept a little longer, never removed early.
- **Saved pages (snapshots).** A snapshot file nothing uses any more, such as one whose Archive entry has expired, is deleted 30 days after nothing used it. Settings › Advanced › Snapshots can delete files at once. See [page-snapshots.md](../page-snapshots.md), section 6.
