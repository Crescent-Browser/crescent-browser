"""Who may read and write entry rows, and who may turn that on (docs/plans/v0.2/entry-sync.md, row 5).

The core has two actions, `entryRecords` and `entryCommand`. One object of the browser asks for them, chromium/crescent/entry_sync_host.cc, through one door, config_sync_glue.cc. It
runs only while the person's switch is on, and one line of Settings writes that switch. So no file, script, command, mod or bundle can turn it on or send a row.
"""
from pathlib import Path
import re
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
CORE = "native/core/sync/"
BROWSER = "chromium/crescent/"
SOURCES = (".cc", ".h", ".mm", ".swift", ".js", ".mjs", ".ts", ".tsx", ".html", ".patch", ".kt", ".py")


def without_comments(text):
    # Whole-line and trailing `//` comments. (An address in a string has no space before its slashes.)
    return re.sub(r"(^|\s)//.*", r"\1", text)


def files():
    listed = subprocess.run(["git", "ls-files", "-co", "--exclude-standard", "--", "chromium", "ios", "native", "packages"], cwd=ROOT, check=True, capture_output=True, text=True).stdout
    for name in sorted(set(listed.splitlines())):
        path = ROOT / name
        if path.suffix in SOURCES and path.is_file():
            yield name, path


TEXTS = {name: without_comments(path.read_text(errors="replace")) for name, path in files()}


def naming(pattern, leave_out=lambda name: False):
    return sorted(name for name, text in TEXTS.items() if re.search(pattern, text) and not leave_out(name))


def is_test(name):
    return name.endswith(("_smoke.cc", "_test.cc")) or "/test/" in name


class EntrySyncCallersTest(unittest.TestCase):
    def test_the_core_has_the_actions(self):
        for name in ("desktop.cc", "desktop_replica.cc"):
            self.assertIn('action == "entryRecords"', TEXTS[CORE + name])
            self.assertIn('action == "entryCommand"', TEXTS[CORE + name])

    def test_only_the_state_machine_names_them(self):
        # The Hub, the replica and the state machine. Nothing outside the core spells an action: the browser hands on what the state machine asks for.
        self.assertEqual(naming(r"\"entryRecords\"|\"entryCommand\"", is_test), [CORE + "desktop.cc", CORE + "desktop_replica.cc", CORE + "entry_host.cc"])

    def test_nothing_in_the_browser_makes_or_reads_a_row_itself(self):
        in_core = lambda name: name.startswith(CORE) or is_test(name)
        self.assertEqual(naming(r"entry_rows\.h|\bEntryCommandArguments\b|\bMakeEntryCommand\b|\bReadEntryRecords\b|\bReadEntryOrder\b", in_core), [])

    def test_the_core_makes_a_command_in_one_place(self):
        makers = {}
        for path in sorted((ROOT / CORE).glob("*.cc")):
            count = len(re.findall(r"\bMakeEntryCommand\(|\bMakeEntry\(", path.read_text()))
            if count:
                makers[path.name] = count
        self.assertEqual(makers, {"desktop.cc": 3, "desktop_replica.cc": 3, "entry_rows.cc": 1})

    def test_one_object_runs_the_state_machine(self):
        self.assertEqual(naming(r"\bEntryHosts?\b", lambda name: name.startswith(CORE)), [BROWSER + "entry_sync_host.h"])
        self.assertEqual(naming(r"make_unique<EntrySyncHost>|\bnew EntrySyncHost\b", is_test), [BROWSER + "theme_sync_browser.cc"])
        self.assertEqual(naming(r"\bAskReplicaForEntries\(", lambda name: name.startswith(CORE) or is_test(name)), [BROWSER + "config_sync_glue.cc"])

    def test_the_files_are_asked_for_by_that_object_only(self):
        door = r"(->|\.)(ReadEntries|WriteEntries|NoteEntrySend|ChangeEntryNotes)\("
        self.assertEqual(naming(door, is_test), [BROWSER + "entry_sync_host.cc"])
        parts = r"\b(ReadConfigEntries|WriteConfigEntries|NoteConfigEntrySend|ChangeConfigEntryNotes)\("
        self.assertEqual(naming(parts, is_test), [BROWSER + name for name in ("config_entries.cc", "config_entries.h", "config_service.cc")])


    def test_the_vault_is_asked_with_the_passes_token(self):
        # AskTheVault has no token: a command that entry sync posted through it could still be made after the switch went off.
        browser = TEXTS[BROWSER + "theme_sync_browser.cc"]
        self.assertIn("entries.call = base::BindRepeating(&AskTheVaultWhile);", browser)
        self.assertEqual(naming(r"\bAskTheVaultWhile\b", is_test), [BROWSER + name for name in ("config_sync_glue.cc", "config_sync_glue.h", "theme_sync_browser.cc")])


class TheSwitchTest(unittest.TestCase):
    PREF = r"kSyncCustomizationsPref|crescent\.sync\.customizations"

    def test_who_names_it(self):
        self.assertEqual(
            naming(self.PREF, is_test),
            [BROWSER + name for name in ("config_sync_glue.cc", "settings_view.cc", "theme_sync_browser.cc", "workspace_prefs.h")],
        )

    def test_it_is_off_until_it_is_turned_on(self):
        self.assertIn("RegisterBooleanPref(kSyncCustomizationsPref, false)", TEXTS[BROWSER + "workspace_prefs.h"])

    def test_only_the_switch_in_settings_writes_it(self):
        for name in ("config_sync_glue.cc", "theme_sync_browser.cc", "settings_view.cc", "workspace_prefs.h"):
            self.assertNotRegex(TEXTS[BROWSER + name], r"(Set\w*|ClearPref|Update)\s*\(\s*(crescent::)?kSyncCustomizationsPref", name)
        settings = TEXTS[BROWSER + "settings_view.cc"]
        # One row, the one that Settings' switches have: its callback writes the pref when the person presses it.
        self.assertEqual(len(re.findall(r"Bool\([^;]*kSyncCustomizationsPref", settings)), 1)
        self.assertIn("Bool(card, kEntrySyncSwitchName, local, kSyncCustomizationsPref)", settings)

    def test_no_file_has_a_key_for_it(self):
        # native/core/config/test/settings_map_test.cc holds the map itself to this.
        self.assertEqual(naming(r"(?<!u)\"customizations\"", is_test), [BROWSER + "config_sync_glue.cc"])

    def test_a_program_cannot_reach_it(self):
        for name, text in TEXTS.items():
            if name.startswith(("native/core/control/", "native/core/config/")) and not is_test(name):
                self.assertNotRegex(text, r"EntrySyncAnswer|sync\.customizations|entryCommand", name)


if __name__ == "__main__":
    unittest.main()
