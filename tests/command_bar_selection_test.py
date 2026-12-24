"""Return in the command bar never runs a row the person did not see selected (chromium/crescent/command_bar_selection.h).

Which row stays selected is a pure function with its own test (crescent_config_command_bar_selection). command_bar.cc cannot run without Chromium, so this reads its source
(comments removed) and checks that the bar asks that function whenever its rows are made again, gives each row an identity that holds what Return does with it, makes the
rows again once for all the files one save changed, and runs nothing between a change and that.
"""
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import menu_command_bar_wiring_test as source  # noqa: E402  the readers of a C++ source

ROOT = Path(__file__).resolve().parents[1]


class CommandBarSelectionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bar = source.strip_comments((ROOT / "chromium/crescent/command_bar.cc").read_text())

    def body(self, name):
        return re.sub(r"\s+", " ", source.body_of(self.bar, name))

    def test_the_rows_say_who_made_them_again(self):
        self.assertEqual(len(re.findall(r"\bBuildRows\(\)", self.bar)), 0)
        for name in ("CommandBar::ShowResults", "CommandBar::StartQuery"):
            self.assertIn("BuildRows(BarRefresh::kResults);", self.body(name), name)
            self.assertNotIn("kElsewhere", self.body(name), name)
        for name in ("CommandBar::EnterMenuGroup", "CommandBar::RefreshNow", "CommandBar::RunUserCommand"):
            self.assertIn("BuildRows(BarRefresh::kElsewhere);", self.body(name), name)
            self.assertNotIn("kResults", self.body(name), name)

    def test_the_selection_is_kept_by_identity(self):
        build = self.body("CommandBar::BuildRows")
        self.assertIn("for (const Row& row : rows_) shown.push_back(row.identity);", build)
        self.assertLess(build.index("shown.push_back"), build.index("rows_ = std::move(rows);"), "the old rows are read after they have gone")
        self.assertIn(".chosen = user_moved_, .lost = selection_lost_, .fresh = selection_fresh_}", build)
        self.assertIn("row.identity = IdentityOf(row); identities.push_back(row.identity);", build)
        self.assertIn("selected_ = after.index; user_moved_ = after.chosen; selection_lost_ = after.lost; selection_fresh_ = after.fresh;", build)
        self.assertEqual(len(re.findall(r"\bselected_ = ", build)), 1)
        self.assertNotIn("Select(", self.body("CommandBar::OnProviderRows"), "a provider's rows have a rule of their own")

    def test_an_identity_holds_what_return_does(self):
        identity = self.body("CommandBar::IdentityOf")
        for part in ("row.match.destination_url", "row.match.search_terms_args->search_terms", "row.tab->GetHandle()", "row.space_id", "row.folder_id", "row.menu_group", "row.command", "row.left",
                     "row.user_id", "row.user_text", "row.runnable", "row.provider_value", "row.provider_label", "EntryRunsNow(browser_.get(), row.user_id)", "BarSearchAddress(",
                     "active_mode_id()", "SiteBlockingCommandName(", "SuperBoostCommandName(", "IsSuperBoostZapping("):
            self.assertIn(part, identity)
        self.assertNotIn("row.title", identity, "a rename would lose the selection")
        self.assertIn("BarEntryRuns(*entry, files.entries(), CommandPlaces(browser))", self.body("EntryRunsNow"))

    def test_return_runs_a_selected_row_or_selects_one(self):
        keys = self.body("CommandBar::HandleKeyEvent")
        self.assertIn("case ui::VKEY_RETURN: if (event.is_repeat()) return true; if (selected_ >= 0 && selected_ < static_cast<int>(rows_.size())) { RunRow(selected_); } "
                      "else if (selection_lost_) { Move(1); } else { RunVerbatim(); } return true;", keys)
        self.assertNotIn("RunRow", self.body("CommandBar::Move"))

    def test_only_the_person_ends_a_lost_selection(self):
        lose = self.body("CommandBar::LoseSelection")
        self.assertLess(lose.index("ResetSelection();"), lose.index("selection_lost_ = true; selection_fresh_ = false;"))
        self.assertIn("selection_lost_ = false; selection_fresh_ = true;", self.body("CommandBar::ResetSelection"))
        self.assertIn("user_moved_ = true; selection_lost_ = false; selection_fresh_ = false; Select(index, announce);", self.body("CommandBar::ChooseRow"))
        for name in ("CommandBar::Move", "CommandBar::OnRowHovered"):
            self.assertIn("ChooseRow(index, ", self.body(name), name)
        for name in ("CommandBar::ContentsChanged", "CommandBar::Type", "CommandBar::AcceptInline"):
            self.assertIn("ResetSelection();", self.body(name), name)

    def test_one_save_makes_the_rows_again_once(self):
        # commands.jsonc and the menus it changes are told one after the other in one task: both ask, and one posted task answers.
        self.assertEqual(self.body("CommandBar::OnCommandEntriesChanged").strip("{} "), "ScheduleRefresh();")
        self.assertEqual(self.body("CommandBar::OnMenusChanged").strip("{} "), "menus_changed_ = true; ScheduleRefresh();")
        schedule = self.body("CommandBar::ScheduleRefresh")
        self.assertIn("if (closing_ || refresh_pending_) return; refresh_pending_ = true;", schedule)
        self.assertIn("PostTask(FROM_HERE, base::BindOnce(&CommandBar::RefreshNow, weak_.GetWeakPtr()))", schedule)
        self.assertIn("if (!std::exchange(refresh_pending_, false)) return;", self.body("CommandBar::RefreshNow"))

    def test_no_row_of_the_old_list_runs_meanwhile(self):
        self.assertIn("if (closing_ || refresh_pending_ || index < 0 ||", self.body("CommandBar::RunRow"))
        # A click, or an accessibility action: the refresh deletes the view that is in its own event, so it is made in a later task, and the row runs if it is the same.
        clicked = self.body("CommandBar::OnRowActivated")
        self.assertIn("if (!refresh_pending_) { RunRow(index); return; }", clicked)
        self.assertIn("base::BindOnce(&CommandBar::RunRowIfStillThere, weak_.GetWeakPtr(), rows_[index].identity)", clicked)
        self.assertNotIn("RefreshNow", clicked)
        self.assertIn("RefreshNow(); for (size_t i = 0; i < rows_.size(); ++i) { if (rows_[i].identity != identity) continue; RunRow(static_cast<int>(i)); return; }",
                      self.body("CommandBar::RunRowIfStillThere"))
        keys = self.body("CommandBar::HandleKeyEvent")
        self.assertIn("if (event.type() == ui::EventType::kKeyPressed) RefreshNow();", keys)
        self.assertLess(keys.index("RefreshNow();"), keys.index("case ui::VKEY_RETURN"))

    def test_results_never_come_before_the_refresh_of_a_file(self):
        self.assertIn("if (refresh_pending_) RefreshNow(); else BuildRows(BarRefresh::kResults); MaybeInlineAutocomplete();", self.body("CommandBar::ShowResults"))
        for name in ("CommandBar::OnProviderRows", "CommandBar::OnResultChanged"):
            self.assertIn("ShowResults();", self.body(name), name)
            self.assertNotIn("BuildRows", self.body(name), name)

    def test_what_runs_after_the_bar_closed_is_what_was_accepted(self):
        run = self.body("CommandBar::RunUserCommand")
        self.assertLess(run.index("std::string runs = EntryRunsNow(browser, chosen.id);"), run.index("Close( false);"))
        task = run[run.index("PostTask("):]
        self.assertRegex(task, r"if \(EntryRunsNow\(window\.get\(\), entry\.id\) != runs\) \{ [^}]*return; \} RunCommandEntry\(")
        self.assertIn("std::move(runs)", task)

    def test_a_change_of_the_named_places_makes_the_rows_again(self):
        self.assertIn("files_subscription_ = CommandFileEntries::Get().SubscribeFiles(base::BindRepeating(&CommandBar::OnCommandEntriesChanged, weak_.GetWeakPtr()));", re.sub(r"\s+", " ", self.bar))

    def test_a_provider_is_asked_again_when_a_place_it_names_changed(self):
        providers = source.strip_comments((ROOT / "chromium/crescent/command_providers.cc").read_text())
        update = re.sub(r"\s+", " ", source.body_of(providers, "ProviderSession::Update"))
        self.assertIn("if (context.places) content += BarNamedPlaces(content, context.places.Run());", update)
        self.assertLess(update.index("BarNamedPlaces("), update.index("content == content_ && query == query_) return;"))

    def test_a_deleted_row_hands_the_selection_on(self):
        keys = self.body("CommandBar::HandleKeyEvent")
        self.assertIn("deleted_ = row.identity; autocomplete_->DeleteMatch(match);", keys)
        self.assertIn("BarSelectionAfter(why, before, shown, identities, first, deleted_)", self.body("CommandBar::BuildRows"))
        self.assertIn("deleted_.clear();", self.body("CommandBar::ResetSelection"))

    def test_the_row_that_stays_selected_keeps_a_place(self):
        build = self.body("CommandBar::BuildRows")
        self.assertIn("const bool stays = before.index >= 0 && !before.fresh && (before.chosen || why == BarRefresh::kElsewhere); "
                      "keep_ = stays ? rows_[before.index].identity : std::string();", build)
        self.assertLess(build.index("keep_ = "), build.index("AppendTypedRows("))
        self.assertIn("if (IdentityOf(rows[i]) == keep_) return i;", self.body("CommandBar::KeptIn"))
        typed = self.body("CommandBar::AppendTypedRows")
        led = typed.index("order = CommandBarMergeOrderLed(std::move(scores), max_rows_, reserved, leading);")
        near = typed.index("if (search) CommandBarKeepSearchNear(&order, *search, leading.size());")
        self.assertLess(led, near)
        self.assertLess(near, typed.index("BarOrderKeeping(std::move(order), max_rows_, KeptIn(candidates))"))
        zero = self.body("CommandBar::AppendZeroStateRows")
        self.assertIn("BarOrderKeeping(std::move(order), max_rows_, KeptIn(*rows))", zero)
        self.assertIn("if (suggestions >= 2 && IdentityOf(row) != keep_) continue;", zero)
        self.assertIn("BarOrderKeeping(CommandBarMergeOrder(found, limit), limit, kept)", self.body("BestRows"))
        for name in ("CommandBar::ActionRows", "CommandBar::PlaceRows"):
            self.assertIn("const std::optional<size_t> kept = KeptIn(rows); return BestRows(", self.body(name), name)

    def test_a_pointer_that_moved_chooses_the_selected_row_too(self):
        flat = re.sub(r"\s+", " ", self.bar)
        self.assertIn("views::View::ConvertPointToScreen(this, &at); hover_.Run(this, at);", flat)
        self.assertNotIn("if (!selected_) hover_", flat)
        # The title's container would take the movement over the title: the row is the target of every event in it, and keeps the texts' tooltips.
        self.assertIn("activate_(std::move(activate)) { SetEventTargeter(std::make_unique<views::ViewTargeter>(this));", flat)
        self.assertIn("views::View* TargetForRect(views::View* root, const gfx::Rect& rect) override { return root; }", flat)
        self.assertIn("if (!pointer_.Moved(at.x(), at.y())) return;", self.body("CommandBar::OnRowHovered"))
        show = self.body("CommandBar::Show")
        self.assertLess(show.index("pointer_.Moved("), show.index("StartQuery("))


if __name__ == "__main__":
    unittest.main()
