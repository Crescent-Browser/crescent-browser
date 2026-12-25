"""The config service reads every local/ overlay everywhere it reads one (v0.2: local/menus.toml of entry sync row 6 first, then all six).

config_service.cc cannot run without Chromium, so config_service_smoke and menus_file_smoke say what it does. This reads the source (comments removed) and checks,
function by function, that no overlay has been left out of one of them: the list of files that are read, the pairing with the shared file, the load that lays one
over the other, the look at a linked local/, and the news to the rest of the browser. It also checks that a change of an overlay alone writes config-status.json.
"""
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import menu_command_bar_wiring_test as source  # noqa: E402  the readers of a C++ source

ROOT = Path(__file__).resolve().parents[1]
OVERLAYS = ("kLocalCommandsFileName", "kLocalMenusFileName", "kLocalLiveFoldersFileName", "kLocalRulesFileName", "kLocalDownloadsFileName", "kLocalLayoutFileName")


def flat(text):
    return re.sub(r"\s+", " ", text)


class LocalMenusWiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.service = source.strip_comments((ROOT / "chromium/crescent/config_service.cc").read_text())

    def body(self, name):
        return flat(source.body_of(self.service, name))

    def test_every_overlay_is_read_and_looked_at(self):
        # One rule says which files have an overlay (HasLocalOverlay, loader.h), and both lists are made from it.
        self.assertIn("for (const char* name : config::kKnownFiles) { if (std::string overlay = LocalOverlayOf(name); !overlay.empty()) names.push_back(", self.body("FilesRead"))
        self.assertIn("return config::HasLocalOverlay(name) ? config::LocalFileName(name) : std::string();", self.body("LocalOverlayOf"))
        self.assertIn("return !SharedFileOf(name).empty();", self.body("IsLocalOverlayFile"))

    def test_the_load_has_every_overlay(self):
        body = self.body("LoadOne")
        for overlay in OVERLAYS:
            self.assertIn(f"overlay = ReadOne(config::{overlay}, &entries_[config::{overlay}]", body, f"LoadOne leaves out {overlay}")
        for combine in ("CombineCommandFiles", "CombineMenuFiles", "CombineLiveFolderFiles", "CombineRuleFiles", "CombineDownloadFiles", "CombineLayoutFiles"):
            self.assertIn(f"config::{combine}(", body, f"{combine} is what `crescent config check` uses")
        for alone in ("ResolveCommands", "ResolveLiveFolders", "ResolveDownloads"):
            self.assertNotIn(f"config::{alone}(", self.service, "the shared file read alone would leave its overlay out")

    def test_an_overlay_is_listed_after_its_own_shared_file(self):
        self.assertIn("const std::string_view shared_name = SharedFileOf(update.name);", self.body("ConfigService::OnUpdates"))
        self.assertIn("return config::HasLocalOverlay(shared) ? shared : std::string_view();", self.body("SharedFileOf"))

    def test_the_load_lays_one_over_the_other(self):
        body = self.body("LoadOne")
        self.assertIn("overlay = ReadOne(config::kLocalMenusFileName, &entries_[config::kLocalMenusFileName]);", body)
        self.assertIn("config::CombineMenuFiles(output.merged, overlay->output.merged, key_ids.runs, key_ids.waits)", body)
        self.assertNotIn("config::ResolveMenus(", self.service, "menus.toml read alone would leave local/menus.toml out")

    def test_the_look_uses_what_it_found(self):
        body = self.body("LookAtLocal")
        self.assertIn("bool differs = LocalFileDiffers(config::kPathsFileName);", body)
        self.assertIn("if (const std::string overlay = LocalOverlayOf(name); !overlay.empty() && LocalFileDiffers(overlay)) differs = true;", body)
        self.assertIn("if (!differs && !moved) return;", body)

    def test_a_look_that_found_something_asks_for_a_read(self):
        self.assertTrue(self.body("LookAtLocal").rstrip("} ").endswith("!moved) return; ++g_local_look_reloads; ScheduleReload();"), "the look finds a change and does not ask for a read")
        self.assertTrue(self.body("OnLocalLook").rstrip("} ").endswith("if (g_hold_back_local_look) return; LookAtLocal();"), "the timer's look does not look")
        self.assertIn("local_look_timer_.Start(FROM_HERE, kLocalLook, base::BindRepeating(&Worker::OnLocalLook,", self.body("UpdateLocalFolderWatcher"))

    def test_a_link_that_went_after_the_reads_gets_one_more_look(self):
        self.assertIn("local_linked_ = found.linked;", self.body("NoteFollowedFolder"), "what the reads went through is not noted")
        self.assertIn("if (!linked) { local_look_timer_.Stop(); if (std::exchange(local_linked_, false)) LookAtLocal(); }", self.body("UpdateLocalFolderWatcher"))
        self.assertIn("UpdateLocalFolderWatcher();", self.body("EnsureWatchers"), "nothing looks at local/ after the reads")
        reload = self.body("Reload")
        self.assertLess(reload.index("NoteFollowedFolder();"), reload.index("LoadOne(name)"))
        self.assertLess(reload.index("RunAfterReadsHook();"), reload.index("EnsureWatchers();"))

    def test_the_manual_says_where_a_replaced_table_goes(self):
        for page in ("commands.md", "config-folder.md"):
            text = (ROOT / "docs/manual" / page).read_text()
            self.assertIn("a local table that replaces a shared one takes its place in the local file, not the shared one's place", text, page)

    def test_a_change_of_an_overlay_alone_is_told_and_written(self):
        after_change = self.body("ReloadAfterChange")
        self.assertIn("if (menus_changed) AddUpdate(&batch, config::kMenusFileName);", after_change)
        self.assertIn("!LocalOverlayOf(file).empty() || layout_changed || menus_changed", after_change)
        self.assertIn("status_changed = status_changed || entry.status != before || !overlay.empty();", self.body("Reload"))

    def test_the_program_of_a_live_folder_follows_its_place(self):
        # {path:name} in live-folders.toml: read with the places of local/paths.toml, and again when that file changes, on both ways a change is seen.
        body = self.body("LoadOne")
        live = body[body.index("name == config::kLiveFoldersFileName"):]
        self.assertIn("const config::CommandContext places = ProgramPlaces(); config::CombinedLiveFolders combined = config::CombineLiveFolderFiles(output.merged, overlay->output.merged, &places);", live)
        after_change = self.body("ReloadAfterChange")
        self.assertIn("const bool live_changed = changed && file == config::kPathsFileName && LoadOne(config::kLiveFoldersFileName);", after_change)
        self.assertIn("if (live_changed) AddUpdate(&batch, config::kLiveFoldersFileName);", after_change)
        reload = self.body("Reload")
        self.assertIn("const bool live_stale = name == config::kLiveFoldersFileName && changed.contains(config::kPathsFileName);", reload)
        self.assertIn("&& !live_stale &&", reload)
        engine = source.strip_comments((ROOT / "chromium/crescent/live_folder_engine.cc").read_text())
        self.assertIn("request.argv = config::LiveRunArguments(entry);", engine, "the runner knows no place of local/paths.toml")


if __name__ == "__main__":
    unittest.main()
