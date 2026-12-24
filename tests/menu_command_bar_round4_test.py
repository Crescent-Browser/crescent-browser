"""Round 4 of v0.2 PR 3.7 (menus.toml): the wiring of what the review of round 3 found in the command bar, read the way tests/menu_command_bar_wiring_test.py reads it.

The same limit as that test: the sources are read, comments removed, and a call or an order of statements is checked; the handlers are not run (the live pass in a browser
does that). What each check protects:
  * the entry a key was bound to has the highest score there is, and nothing between the entry's row and the list on screen changes a score: the cut of the actions to the
    best few (ActionRows -> BestRows) and the merge with the autocomplete matches (AppendTypedRows) are both by score, so that one number puts the row first in both;
  * the first row is selected, and the arrow keys' choice is kept when the autocomplete results arrive (BuildRows);
  * every function of the menus_file_smoke that a test is written in is called from its main.
"""
from pathlib import Path
import re
import unittest

from menu_command_bar_wiring_test import body_of, strip_comments

ROOT = Path(__file__).resolve().parents[1]
CRESCENT = ROOT / "chromium" / "crescent"


class BoundEntryLeadsTheListTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bar = strip_comments((CRESCENT / "command_bar.cc").read_text())
        cls.entries = strip_comments((CRESCENT / "command_file_entries.h").read_text())

    def test_the_bound_entry_has_the_highest_score_there_is(self):
        self.assertRegex(self.entries, r"inline constexpr int kCommandBarBoundEntryScore = std::numeric_limits<int>::max\(\);")
        self.assertIn("#include <limits>", self.entries)
        match = body_of(self.entries, "MatchCommandEntries")
        self.assertRegex(match, r"const auto led = \[bound_id\]\(const config::CommandEntry& entry, int score\) \{ return !bound_id\.empty\(\) && entry\.id == bound_id \? kCommandBarBoundEntryScore : score; \};")
        # Given at the end of each of the three ways a row is scored, after the rules that cap it: a template with no text yet is capped below the alias score, and the bound
        # one is not.
        self.assertRegex(match, r"if \(!match\.runnable\) score = std::min\(score, kCommandBarAliasScore\);\s*match\.score = led\(entry, score\);")
        self.assertRegex(match, r"match\.score = led\(entry, match\.score\);\s*found\.push_back")
        # The typed alias with text is the template being used; an entry that waits (programs off, a place missing) is capped below the alias score, like a template with no text.
        self.assertRegex(match, r"match\.score = led\(entry, match\.runnable \? kCommandBarNameStartScore \+ 100 : kCommandBarAliasScore\);\s*found\.push_back")

    def test_autocomplete_never_reaches_the_bound_score(self):
        # A suggestion may score INT_MAX, and the merge keeps the first of a tie (autocomplete comes before the actions): its score stops one below.
        self.assertIn("scores.push_back(std::min(score, kCommandBarBoundEntryScore - 1));", self.bar)

    def test_the_rows_of_entries_reach_the_list_with_their_score(self):
        rows = body_of(self.bar, "CommandBar::AppendUserCommandRows")
        self.assertIn("found->push_back(match.score);", rows)
        self.assertNotRegex(rows, r"match\.score\s*=|std::min\(|std::max\(", "a score is changed between the entry's row and the list")

    def test_the_cut_of_the_actions_is_by_score_and_changes_none(self):
        actions = body_of(self.bar, "CommandBar::ActionRows")
        self.assertIn("AppendUserCommandRows(query, &rows, &found);", actions)
        self.assertRegex(actions, r"return BestRows\(std::move\(rows\), std::move\(found\),")
        self.assertNotRegex(actions, r"found\[[^\]]*\]\s*=[^=]|found\.at\(|std::min\(found|std::max\(found", "ActionRows changes a score after the rows are found")
        best = body_of(self.bar, "BestRows")
        self.assertIn("for (size_t index : BarOrderKeeping(CommandBarMergeOrder(found, limit), limit, kept))", best)
        self.assertIn("scores->push_back(found[index]);", best)

    def test_the_merge_with_the_autocomplete_matches_is_by_score_and_changes_none(self):
        typed = body_of(self.bar, "CommandBar::AppendTypedRows")
        self.assertRegex(typed, r"auto actions = scoped \? std::vector<Row>\(\) : ActionRows\(query, 3, &action_scores\);")
        self.assertRegex(typed, r"scores\.push_back\(action_scores\[i\]\);")
        self.assertNotRegex(typed, r"action_scores\[[^\]]*\]\s*=[^=]|std::min\(action_scores|std::max\(action_scores", "a score of an action is changed before the merge")
        # The merge holds the other scores below the rows the person asked for by name (a provider's), and keeps the highest score there is (command_bar_smoke).
        self.assertIn("CommandBarMergeOrderLed(std::move(scores), max_rows_, reserved, leading)", typed)
        # The best action keeps a row: it is the bound entry when there is one, and it is put first by its score.
        self.assertRegex(typed, r"if \(!actions\.empty\(\)\) reserved\.push_back\(candidates\.size\(\)\);")
        # @actions lists the actions on their own, by score.
        self.assertRegex(typed, r": ActionRows\(query, max_rows_, &found\);")

    def test_the_arrow_keys_choice_is_kept_and_the_first_row_is_selected_otherwise(self):
        build = body_of(self.bar, "CommandBar::BuildRows")
        # Which row that is, is decided by what it is (command_bar_selection_test.py), and the first row is number 0 but for the page's own address.
        self.assertIn("const int first = rows_.empty() || (IsZeroState() && !prefill_.empty()) ? -1 : 0;", build)
        self.assertIn("BarSelectionAfter(why, before, shown, identities, first, deleted_)", build)
        move = body_of(self.bar, "CommandBar::Move")
        self.assertLess(move.index("ChooseRow(index"), move.index("ScrollViewToVisible"))
        changed = body_of(self.bar, "CommandBar::ContentsChanged")
        self.assertIn("ResetSelection();", changed)


class SmokeCallsEverythingTest(unittest.TestCase):
    def test_every_test_function_of_the_menus_file_smoke_is_called(self):
        code = strip_comments((CRESCENT / "menus_file_smoke.cc").read_text())
        names = re.findall(r"^void ([A-Z]\w*)\(\) \{", code, re.M)
        self.assertGreater(len(names), 10)
        for name in names:
            self.assertTrue(re.search(r"^[ \t]+" + re.escape(name) + r"\(\);", code, re.M), "menus_file_smoke defines " + name + " and never calls it (an unused function fails the Chromium build, and a test that is never run proves nothing)")
        self.assertIn("ABoundEntryLeadsTheWholeList", names)


if __name__ == "__main__":
    unittest.main()
