"""Check the actual staged desktop bindings for copy-command collisions.

The macOS Cocoa map has its compiled smoke test. This checks the non-macOS
table on any build host, so a macOS-only QA pass cannot hide a Windows/Linux
binding that overwrites another command in BrowserView::LoadAccelerators.
"""
from pathlib import Path
import re
import unittest


class CopyShortcutDefaultsTest(unittest.TestCase):
    def test_desktop_copy_commands_have_distinct_defaults(self):
        source = Path(__file__).resolve().parents[1] / ".cache/chromium/src"
        table_path = source / "chrome/browser/ui/accelerator_table.cc"
        if not table_path.is_file():
            self.skipTest("needs the Chromium checkout (.cache/chromium/src), which hosted CI does not have")
        table = table_path.read_text()
        entries = re.findall(
            r"\{ui::(VKEY_\w+),\s*((?:ui::EF_\w+|[\s|])+),\s*"
            r"crescent::(kCopy\w+Command)\}", table)
        self.assertEqual({command for _, _, command in entries}, {
            "kCopyCleanURLCommand", "kCopyMarkdownLinkCommand", "kCopyQuoteCommand"})
        # EF_PLATFORM_ACCELERATOR is Control on both Windows and Linux.
        keys = {}
        for key, expression, command in entries:
            modifiers = frozenset(flag.replace("EF_PLATFORM_ACCELERATOR", "EF_CONTROL_DOWN")
                                 for flag in re.findall(r"EF_\w+", expression))
            chord = (key, modifiers)
            self.assertNotIn(chord, keys,
                             f"{command} overwrites {keys.get(chord)} for {chord}")
            keys[chord] = command


if __name__ == "__main__":
    unittest.main()
