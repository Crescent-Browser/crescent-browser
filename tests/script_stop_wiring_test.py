"""Settings' "Stop this script" (docs/plans/v0.2/cli-and-agents.md, section 2.7) and the foot of the sidebar's "Stop all scripts" are there and call the service.

settings_view.cc cannot run without a browser. What the button does is ControlService::StopScript, which control_smoke runs. This reads the sources (comments removed).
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


class ScriptStopWiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        read = lambda name: source.strip_comments((CRESCENT / name).read_text())
        cls.settings, cls.service, cls.row = read("settings_view.cc"), read("control_service.cc"), read("script_row.cc")
        cls.dispatcher = read("control_dispatcher.cc")

    def test_a_run_with_something_to_stop_has_the_button(self):
        card = flat(source.body_of(self.settings, "ScriptsCard"))
        self.assertIn("const control::ScriptRun script = control::RunOf(run); if (!service->HasScript(script)) continue;", card)
        self.assertIn('base::BindRepeating(&SettingsView::StopScript, weak_.GetWeakPtr(), script), u"Stop this script")', card)
        self.assertIn("One that another run used too is closed for both.", card)
        self.assertIn("if (!script_stopped_.empty()) Note(recent, script_stopped_);", card)

    def test_the_button_stops_and_says_so(self):
        stop = flat(source.body_of(self.settings, "StopScript"))
        self.assertIn("script_stopped_ = base::UTF8ToUTF16(service->StopScript(script)); GetViewAccessibility().AnnouncePolitely(script_stopped_);", stop)

    def test_the_connections_close_and_what_they_posted_is_dropped(self):
        self.assertIn("listener_.AsyncCall(&ControlListener::CloseThese) .WithArgs(stopped.connections)", flat(self.service))
        self.assertIn("|| closing_.contains(call.connection)) return;", flat(source.body_of(self.service, "ControlService::Request")))

    def test_so_is_what_the_script_posted_on_a_connection_not_known_to_be_its(self):
        stop = flat(source.body_of(self.service, "ControlService::StopScript"))
        self.assertIn("stopping_.push_back(run);", stop)
        self.assertIn(".Then(base::BindOnce(&ControlService::StopSeen, weak_.GetWeakPtr(), generation_, run));", stop)
        request = flat(source.body_of(self.service, "ControlService::Request"))
        self.assertLess(request.index("std::ranges::find(stopping_, run) != stopping_.end()"), request.index("dispatcher_->Dispatch("))

    def test_what_is_allowed_for_a_session_is_the_scripts_that_asked(self):
        answered = flat(source.body_of(self.dispatcher, "ControlDispatcher::Answered"))
        self.assertLess(answered.index("runs_.Used(front->ask.session, "), answered.index("grants_->Answer("), "the answer settles the ask, and then nothing says whose it was")

    def test_stop_all_stays(self):
        self.assertIn('u"Stop all scripts"', self.row)
        self.assertIn("StopAllScripts();", self.row)


if __name__ == "__main__":
    unittest.main()
