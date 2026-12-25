"""The commands of mods' own pages (mods.page.<mod id>) are wired as those of their panels are, and what a click on a mod's sidebar line runs.

command_bar.cc and mod_panels.cc cannot run without a browser. The rules are in mod_panels_policy.h, which mod_panels_smoke runs. This reads the sources (comments
removed).
"""
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import menu_command_bar_wiring_test as source  # noqa: E402  the readers of a C++ source

CRESCENT = Path(__file__).resolve().parents[1] / "chromium" / "crescent"


def flat(text):
    return re.sub(r"\s+", " ", text)


class ModPageWiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        read = lambda name: source.strip_comments((CRESCENT / name).read_text())
        cls.bar, cls.panels, cls.config, cls.mods = read("command_bar.cc"), read("mod_panels.cc"), read("config_service.cc"), read("mods_service.cc")

    def test_a_key_and_a_row_take_both_commands_of_a_mod(self):
        self.assertIn("if (config::IsModCommandId(id)) { RunModCommand(browser, id); return; }", flat(source.body_of(self.bar, "RunCommandFileEntry")))
        self.assertIn("RunModCommand(window.get(), id)", source.body_of(self.bar, "CommandBar::RunModPanelRow"))
        self.assertNotIn("IsModPanelCommandId", self.bar, "a place that takes the panels' commands and not the pages'")

    def test_the_page_opens_in_no_private_window_and_goes_to_the_tab_that_has_it(self):
        run = flat(source.body_of(self.bar, "OpenModPage"))
        self.assertTrue(run.lstrip("{ ").startswith("if (browser->GetProfile()->IsOffTheRecord()) return;"))
        self.assertIn("window->GetProfile() == browser->GetProfile()", run)
        self.assertLess(run.index("tab_in(browser)"), run.index("ForEachCurrentBrowserWindowInterfaceOrderedByActivation"), "this window's tab comes first")
        self.assertLess(run.index("if (found) {"), run.index("::Navigate(&params)"))
        pages = flat(source.body_of(self.panels, "RunningPageMods"))
        self.assertIn("if (!profile || profile->IsOffTheRecord()) return mods;", pages)
        self.assertIn("if (!status.running ||", pages)

    def test_the_files_are_told_which_pages_are_on(self):
        self.assertIn("ids.runs.push_back(config::ModPageCommandId(mod))", source.body_of(self.config, "CommandEntryKeyIds"))
        told = flat(source.body_of(self.mods, "ModsService::OnEngineChanged"))
        self.assertIn("if (status.running && std::ranges::find(status.kinds, config::ModKind::kPage) != status.kinds.end()) pages.push_back(status.id);", told)
        self.assertLess(told.index("pages.push_back("), told.index("config::ModKind::kPanel"), "a mod with no panel is passed over before its page is noted")

    def test_a_click_on_a_mods_line_opens_its_panel_as_a_key_does(self):
        # RunCommandById answers for the commands of the registry alone, and a mod's are not in it: a click through it only ever said that the panel cannot be opened.
        rows = source.strip_comments((CRESCENT / "sidebar_widgets.cc").read_text())
        self.assertIn("RunCommandFileEntry(browser, config::ModPanelCommandId(row.mod_id));", source.body_of(rows, "RunWidgetClick"))
        self.assertNotIn("RunCommandById", source.body_of(rows, "RunWidgetClick"))


if __name__ == "__main__":
    unittest.main()
