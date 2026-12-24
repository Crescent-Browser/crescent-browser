"""Round 3 of v0.2 PR 3.7 (menus.toml): the wiring of what the review of round 2 found, read the way tests/menu_command_bar_wiring_test.py reads it.

The same limit as that test: the sources are read, comments removed, and a call or an order of statements is checked; the handlers are not run (the live pass in a browser
does that). What each check protects:
  * a key bound to a search entry hands the bar the entry and the word it typed, the bar keeps them while the first word typed is that word, drops them when the word is
    edited, and asks for the rows with them;
  * a subgroup that was open and has gone from the file forgets the row that was selected (the path got shorter); a rename keeps it;
  * the smoke that includes the shortcut catalog depends on the source set that has it.
"""
from pathlib import Path
import re
import unittest

from menu_command_bar_wiring_test import body_of, strip_comments

ROOT = Path(__file__).resolve().parents[1]
CRESCENT = ROOT / "chromium" / "crescent"


class BoundEntryWiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bar = strip_comments((CRESCENT / "command_bar.cc").read_text())
        cls.entries = strip_comments((CRESCENT / "command_file_entries.h").read_text())

    def test_the_key_hands_the_bar_the_entry_and_the_word(self):
        run = body_of(self.bar, "RunCommandFileEntry")
        self.assertRegex(run, r"host->Open\(Mode::kNewTab, \{\}, press\.bar\.prefill,\s*true,\s*press\.bar\.bound_id,\s*press\.bar\.bound_word\)")

    def test_the_host_and_the_bar_carry_them(self):
        self.assertRegex(self.bar, r"bool pasted = false, std::string bound_entry = \{\}, std::u16string bound_word = \{\}\) \{")
        self.assertRegex(self.bar, r"pasted, std::move\(bound_entry\), std::move\(bound_word\)\);")
        self.assertIn("bound_entry_id_ = std::move(bound_entry);", self.bar)
        self.assertIn("bound_entry_word_ = std::move(bound_word);", self.bar)

    def test_editing_the_word_drops_the_entry_for_good(self):
        changed = body_of(self.bar, "CommandBar::ContentsChanged")
        self.assertRegex(changed, r"!bound_entry_id_\.empty\(\) && CommandEntryBoundTo\(bound_entry_id_, bound_entry_word_, user_text_\)\.empty\(\)\)\s*bound_entry_id_\.clear\(\);")
        # After the text is the new one, before the bar looks for what the text finds.
        self.assertLess(changed.index("user_text_ = new_contents;"), changed.index("bound_entry_id_.clear()"))
        self.assertLess(changed.index("bound_entry_id_.clear()"), changed.index("StartQuery("))

    def test_the_rows_of_entries_are_asked_for_with_the_bound_entry(self):
        rows = body_of(self.bar, "CommandBar::AppendUserCommandRows")
        self.assertIn("const std::string bound = CommandEntryBoundTo(bound_entry_id_, bound_entry_word_, user_text_);", rows)
        self.assertRegex(rows, r"CommandBarEntryRows\(entries, context, [^;]*&MenuFileEntries::Get\(\)\.resolved\(\), bound,\s*EntryMatchOptions\(browser_\.get\(\)\)\.wait_text\)\)")

    def test_the_plain_functions_use_it(self):
        match = body_of(self.entries, "MatchCommandEntries")
        # Round 4 made the bonus of one point the highest score (see menu_command_bar_round4_test.py): the three matches each give it.
        self.assertEqual(match.count("led(entry, "), 3, "the hidden, the typed-alias and the ordinary match each give the bound entry its score")
        self.assertIn("kCommandBarBoundEntryScore", match)
        rows = body_of(self.entries, "CommandBarEntryRows")
        self.assertIn("menus, bound_id, options)", rows)


class MenuChangeWiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bar = strip_comments((CRESCENT / "command_bar.cc").read_text())

    def test_a_shorter_path_forgets_the_selected_row_and_a_rename_keeps_it(self):
        changed = body_of(self.bar, "CommandBar::RefreshNow")
        self.assertIn("const bool trimmed = menu_path_.Trim(MenuFileEntries::Get().resolved());", changed)
        self.assertRegex(changed, r"if \(trimmed && menu_path_\.empty\(\)\)\s*\{\s*LeaveMenuGroup\(\s*true\);\s*LoseSelection\(\);\s*return;\s*\}")
        self.assertRegex(changed, r"if \(trimmed\) LoseSelection\(\);\s*ShowMenuLabels\(\);\s*BuildRows\(BarRefresh::kElsewhere\);")
        # The selection is lost for a shorter path only, with the bar still in a group or back in the ordinary list: a rename (no trim) reaches neither.
        menu_part = changed[:changed.index("UpdateKeywordHint()")]
        self.assertEqual(menu_part.count("LoseSelection()"), 2)
        self.assertNotIn("ResetSelection()", menu_part)


class BuildGraphTest(unittest.TestCase):
    def target(self, build, kind, name):
        start = build.index(f'{kind}("{name}")')
        return build[start:build.index("\n}\n", start)]

    def test_the_smoke_that_includes_the_shortcut_catalog_depends_on_its_source_set(self):
        build = (CRESCENT / "BUILD.gn").read_text()
        smoke = (CRESCENT / "menus_file_smoke.cc").read_text()
        self.assertIn('#include "crescent/settings_shortcut_catalog.h"', smoke)
        self.assertIn('"settings_shortcut_catalog.h"', self.target(build, "source_set", "sidebar_commands"))
        self.assertIn('":sidebar_commands"', self.target(build, "executable", "menus_file_smoke"))


if __name__ == "__main__":
    unittest.main()
