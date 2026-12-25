"""Nothing in the browser reads or writes entry rows yet (docs/plans/v0.2/entry-sync.md, rows 2, 3 and 5).

The core has `entryRecords` and `entryCommand`, and its guard lets such a row out. Until the protocol names these rows nobody may call them, so no computer can send one. Row 5 is
what calls them; it takes this test away.
"""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
# The names of the two actions, and of everything in entry_rows.h that makes or reads one.
NAMES = re.compile(r"entryRecords|entryCommand|entry_rows\.h|EntryCommandArguments|MakeEntryCommand|ReadEntryRecords")
SOURCES = (".cc", ".h", ".mm", ".swift", ".js", ".mjs", ".ts", ".tsx", ".html", ".patch", ".kt")
# Where the core itself is, and what tests it.
CORE = "native/core/sync/"


def mentions():
    found = []
    for top in ("chromium", "ios", "native", "packages"):
        for path in sorted((ROOT / top).rglob("*")) if (ROOT / top).is_dir() else []:
            name = path.relative_to(ROOT).as_posix()
            if path.suffix not in SOURCES or "/node_modules/" in name or name.startswith(CORE) or not path.is_file():
                continue
            if NAMES.search(path.read_text(errors="replace")):
                found.append(name)
    return found


class EntrySyncNotWiredTest(unittest.TestCase):
    def test_the_core_has_the_actions(self):
        for name in ("desktop.cc", "desktop_replica.cc"):
            text = (ROOT / CORE / name).read_text()
            self.assertIn('action == "entryRecords"', text)
            self.assertIn('action == "entryCommand"', text)

    def test_nothing_else_names_them(self):
        self.assertEqual(mentions(), [])

    def test_the_core_does_not_call_them_by_itself(self):
        # In the core the command is made in one place, and that place is reached from the two actions only.
        makers = {}
        for path in sorted((ROOT / CORE).glob("*.cc")):
            count = len(re.findall(r"\bMakeEntryCommand\(|\bMakeEntry\(", path.read_text()))
            if count:
                makers[path.name] = count
        self.assertEqual(makers, {"desktop.cc": 3, "desktop_replica.cc": 3, "entry_rows.cc": 1})


if __name__ == "__main__":
    unittest.main()
