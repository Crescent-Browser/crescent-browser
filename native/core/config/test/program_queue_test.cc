// Copyright 2026 Crescent Authors. MIT License.
// Tests for program_queue.h (how many programs run at once and what happens to the next), and for the rest of what the runner decides in the core: a program's
// environment, how a run is told, and the programs section of config-status.json. Nothing is started.
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "native/core/config/hooks.h"
#include "native/core/config/loader.h"
#include "native/core/config/program_queue.h"
#include "native/core/config/program_rules.h"
#include "native/core/config/program_status.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

// Fills a queue and keeps the runs it handed out.
struct Fixture {
  ProgramQueue queue;
  uint64_t last = 0;
  uint64_t Add(ScriptKind kind, std::string_view key = "", ProgramAdmitted* answer = nullptr) {
    const uint64_t run = ++last;
    ProgramAdmitted admitted = queue.Add(run, kind, key);
    if (answer) *answer = admitted;
    return run;
  }
};

void Commands() {
  g_section = "commands";
  Fixture f;
  ProgramAdmitted answer;
  std::vector<uint64_t> started;
  for (int i = 0; i < 4; ++i) {
    started.push_back(f.Add(ScriptKind::kCommand, "", &answer));
    Check(answer.admission == ProgramAdmission::kStart, "the first four commands start");
  }
  Check(f.queue.running(ScriptKind::kCommand) == 4, "four run");
  const uint64_t fifth = f.Add(ScriptKind::kCommand, "", &answer);
  Check(answer.admission == ProgramAdmission::kWait && f.queue.Waits(fifth), "the fifth waits");
  std::vector<uint64_t> waiting = {fifth};
  for (int i = 1; i < 16; ++i) {
    waiting.push_back(f.Add(ScriptKind::kCommand, "", &answer));
    Check(answer.admission == ProgramAdmission::kWait, "sixteen wait");
  }
  Check(f.queue.waiting(ScriptKind::kCommand) == 16, "16 wait");
  const uint64_t seventeenth = f.Add(ScriptKind::kCommand, "", &answer);
  Check(answer.admission == ProgramAdmission::kRefused && !f.queue.Waits(seventeenth) && !f.queue.Runs(seventeenth), "the 17th waiting is refused");
  CheckEq(answer.message, "too many programs are waiting", "and told so");
  Check(f.queue.waiting(ScriptKind::kCommand) == 16, "a refused run does not wait");
  Check(!f.queue.Next().has_value(), "nothing starts while four run");

  f.queue.Done(started[2]);
  const auto next = f.queue.Next();
  Check(next.has_value() && *next == fifth, "the one that waited longest starts first");
  Check(!f.queue.Next().has_value(), "and only one place was free");
  Check(f.queue.running(ScriptKind::kCommand) == 4 && f.queue.waiting(ScriptKind::kCommand) == 15, "four run, fifteen wait");
  const uint64_t again = f.Add(ScriptKind::kCommand, "", &answer);
  Check(answer.admission == ProgramAdmission::kWait && f.queue.Waits(again), "room is made by the first that waits, not by the newest");

  // A run that waits can be taken out; so can one that runs.
  Check(f.queue.Remove(waiting[3]) && !f.queue.Waits(waiting[3]), "a waiting run is removed");
  Check(f.queue.Remove(started[0]) && !f.queue.Runs(started[0]), "a running run is removed");
  Check(!f.queue.Remove(9999), "an unknown run is not");
  const std::vector<uint64_t> dropped = f.queue.TakeWaiting();
  Check(!dropped.empty() && f.queue.waiting() == 0, "a quit takes what waits");
  Check(dropped.front() == waiting[1], "oldest first");
}

void Providers() {
  g_section = "providers";
  Fixture f;
  ProgramAdmitted answer;
  const uint64_t a1 = f.Add(ScriptKind::kProvider, "a", &answer);
  Check(answer.admission == ProgramAdmission::kStart, "a provider starts");
  const uint64_t a2 = f.Add(ScriptKind::kProvider, "a", &answer);
  Check(answer.admission == ProgramAdmission::kWait && f.queue.Waits(a2), "a second query of the same provider waits: one at once for each");
  const uint64_t a3 = f.Add(ScriptKind::kProvider, "a", &answer);
  Check(answer.admission == ProgramAdmission::kWait && answer.replaced.size() == 1 && answer.replaced[0] == a2, "a new query replaces the one waiting");
  Check(!f.queue.Waits(a2) && f.queue.Waits(a3) && f.queue.waiting(ScriptKind::kProvider) == 1, "only the newest waits");
  const uint64_t b1 = f.Add(ScriptKind::kProvider, "b", &answer);
  Check(answer.admission == ProgramAdmission::kStart && answer.replaced.empty(), "another provider starts: two in all");
  const uint64_t c1 = f.Add(ScriptKind::kProvider, "c", &answer);
  Check(answer.admission == ProgramAdmission::kWait && f.queue.Waits(c1), "a third provider waits: two at once in all");
  const uint64_t c2 = f.Add(ScriptKind::kProvider, "c", &answer);
  Check(answer.replaced.size() == 1 && answer.replaced[0] == c1, "and its newer query replaces its own");
  Check(f.queue.waiting(ScriptKind::kProvider) == 2, "one waits for each provider");

  f.queue.Done(a1);
  auto next = f.queue.Next();
  Check(next.has_value() && *next == a3, "a provider's query goes on when its own ended: the oldest that waits");
  Check(!f.queue.Next().has_value(), "two run again");
  f.queue.Done(b1);
  next = f.queue.Next();
  Check(next.has_value() && *next == c2, "and the third provider's when room is made");

  // Commands, Live Folders and widgets have counts of their own.
  const uint64_t command = f.Add(ScriptKind::kCommand, "", &answer);
  Check(answer.admission == ProgramAdmission::kStart && f.queue.Runs(command), "two providers running leave a command free");
}

// A query held back by its own provider (one at a time for each) waits ahead of one that is free to start: when room is made, the free one goes first.
void ABlockedProviderDoesNotHoldUpAnEligibleOne() {
  g_section = "blocked provider";
  Fixture f;
  ProgramAdmitted answer;
  const uint64_t a1 = f.Add(ScriptKind::kProvider, "a");
  const uint64_t b1 = f.Add(ScriptKind::kProvider, "b");
  const uint64_t a2 = f.Add(ScriptKind::kProvider, "a", &answer);
  Check(answer.admission == ProgramAdmission::kWait, "a's second query waits: a1 runs");
  const uint64_t c1 = f.Add(ScriptKind::kProvider, "c", &answer);
  Check(answer.admission == ProgramAdmission::kWait, "and c waits behind it: two run in all");
  Check(!f.queue.Next().has_value(), "nothing starts while a1 and b1 run");
  f.queue.Done(b1);
  // Room for one: a2 is first in line, but a1 still runs, so a2 may not start. c1 may.
  const auto next = f.queue.Next();
  Check(next.has_value() && *next == c1, "c1 starts although a2 waited longer: a2 is held by a1");
  Check(f.queue.Waits(a2) && !f.queue.Next().has_value(), "a2 still waits, and nothing else may start");
  f.queue.Done(a1);
  const auto then = f.queue.Next();
  Check(then.has_value() && *then == a2, "and starts when a1 has ended");
}

// A provider's run that was told to stop, and whose group still has processes, is released: its provider may start again, and it is still one of the two.
void AReleasedRunStillCountsAmongTheTwo() {
  g_section = "released";
  Fixture f;
  ProgramAdmitted answer;
  const uint64_t a1 = f.Add(ScriptKind::kProvider, "a");
  const uint64_t a2 = f.Add(ScriptKind::kProvider, "a", &answer);
  Check(answer.admission == ProgramAdmission::kWait, "a's second query waits for the first");
  f.queue.Release(a2);
  Check(f.queue.Waits(a2) && !f.queue.Next().has_value(), "releasing a run that waits changes nothing");
  f.queue.Release(a1);
  Check(f.queue.Runs(a1) && f.queue.running(ScriptKind::kProvider) == 1, "a released run is still counted");
  auto next = f.queue.Next();
  Check(next.has_value() && *next == a2, "and its provider's next query starts");
  const uint64_t a3 = f.Add(ScriptKind::kProvider, "a", &answer);
  Check(answer.admission == ProgramAdmission::kWait, "one at a time for a provider still: a2 is not released");
  f.queue.Release(a2);
  Check(!f.queue.Next().has_value() && f.queue.Waits(a3), "two released runs are the two: nothing more starts");
  const uint64_t b1 = f.Add(ScriptKind::kProvider, "b", &answer);
  Check(answer.admission == ProgramAdmission::kWait, "not another provider either");
  f.queue.Done(a1);
  next = f.queue.Next();
  Check(next.has_value() && *next == a3 && !f.queue.Next().has_value(), "when a released run is gone, one place is free");
  f.queue.Done(a2);
  next = f.queue.Next();
  Check(next.has_value() && *next == b1, "and then the other");
  f.queue.Release(9999);
  Check(f.queue.running() == 2, "releasing a run nobody knows does nothing");
}

void LiveFoldersAndWidgets() {
  g_section = "live folders and widgets";
  Fixture f;
  ProgramAdmitted answer;
  const uint64_t first = f.Add(ScriptKind::kLiveFolder, "", &answer);
  Check(answer.admission == ProgramAdmission::kStart, "a Live Folder starts");
  std::vector<uint64_t> queued;
  for (size_t i = 0; i < 64; ++i) {  // the literal, not the constant: the cap is a number the manual states
    queued.push_back(f.Add(ScriptKind::kLiveFolder, "", &answer));
    Check(answer.admission == ProgramAdmission::kWait, "the others queue");
  }
  f.Add(ScriptKind::kLiveFolder, "", &answer);
  Check(answer.admission == ProgramAdmission::kRefused, "a queue has a cap: 64 wait, the 65th is refused");
  Check(f.queue.waiting(ScriptKind::kLiveFolder) == 64 && kMaxWaitingLiveFolderRuns == 64, "and the cap is 64");
  CheckEq(answer.message, "too many Live Folder refreshes are waiting", "and says so");
  f.queue.Done(first);
  const auto next = f.queue.Next();
  Check(next.has_value() && *next == queued[0], "in order");

  Fixture w;
  Check(w.queue.Add(1, ScriptKind::kWidget, "").admission == ProgramAdmission::kStart, "a widget starts");
  Check(w.queue.Add(2, ScriptKind::kWidget, "").admission == ProgramAdmission::kStart, "so does a second");
  const ProgramAdmitted third = w.queue.Add(3, ScriptKind::kWidget, "");
  Check(third.admission == ProgramAdmission::kSkipped && !w.queue.Waits(3) && !w.queue.Runs(3), "the third tick is skipped");
  CheckEq(third.message, "two widgets are running already, so this tick is skipped", "and says so");
  Check(w.queue.waiting() == 0, "a skipped tick does not wait");
  w.queue.Done(1);
  Check(w.queue.Add(4, ScriptKind::kWidget, "").admission == ProgramAdmission::kStart, "room again");

  Fixture p;
  Check(p.queue.Add(1, ScriptKind::kPage, "").admission == ProgramAdmission::kStart, "a page section starts");
  Check(p.queue.Add(2, ScriptKind::kPage, "").admission == ProgramAdmission::kStart, "so does a second");
  for (size_t i = 0; i < kMaxWaitingPageRuns; ++i) Check(p.queue.Add(3 + i, ScriptKind::kPage, "").admission == ProgramAdmission::kWait, "the others wait");
  const ProgramAdmitted over = p.queue.Add(100, ScriptKind::kPage, "");
  Check(over.admission == ProgramAdmission::kRefused && kMaxWaitingPageRuns == 48, "and the queue has a cap");
  CheckEq(over.message, "too many page sections are waiting", "and says so");
}

// Each kind counts its own: four commands, two providers, a Live Folder and two widgets can all run at once.
void KindsDoNotShareACount() {
  g_section = "kinds";
  Fixture f;
  ProgramAdmitted answer;
  for (int i = 0; i < 4; ++i) f.Add(ScriptKind::kCommand);
  f.Add(ScriptKind::kProvider, "a", &answer);
  Check(answer.admission == ProgramAdmission::kStart, "a provider starts beside four commands");
  f.Add(ScriptKind::kProvider, "b", &answer);
  Check(answer.admission == ProgramAdmission::kStart, "so does a second one");
  f.Add(ScriptKind::kLiveFolder, "", &answer);
  Check(answer.admission == ProgramAdmission::kStart, "and a Live Folder");
  f.Add(ScriptKind::kWidget, "", &answer);
  f.Add(ScriptKind::kWidget, "", &answer);
  Check(answer.admission == ProgramAdmission::kStart, "and two widgets");
  Check(f.queue.running() == 9, "nine run in all");
  f.Add(ScriptKind::kCommand, "", &answer);
  Check(answer.admission == ProgramAdmission::kWait, "a fifth command waits for a command to end, not for the others");
  f.Add(ScriptKind::kProvider, "c", &answer);
  Check(answer.admission == ProgramAdmission::kWait, "a third provider waits for a provider to end");
}

void Environment() {
  g_section = "environment";
  const std::map<std::string, std::string> browser = {{"HOME", "/h"},       {"PATH", "/usr/bin"}, {"USER", "ada"},    {"LANG", "en_US.UTF-8"},
                                                      {"SECRET_TOKEN", "x"}, {"CRESCENT_EVENT", "stale"}, {"DISPLAY", ":0"}};
  auto listed = [](const std::map<std::string, std::string>& values) {
    std::string out;
    for (const auto& [name, value] : values) out += name + " ";
    return out;
  };
  const auto environment = ProgramEnvironment(browser, "/h/.config/crescent", ScriptKind::kLiveFolder, "user.feed", false);
  CheckEq(listed(environment), "CRESCENT_CONFIG_DIR CRESCENT_ID CRESCENT_KIND HOME LANG PATH USER ", "HookEnvironment's list, with the kind and id and no event");
  Check(environment.at("CRESCENT_KIND") == "live_folder" && environment.at("CRESCENT_ID") == "user.feed" && environment.at("CRESCENT_CONFIG_DIR") == "/h/.config/crescent",
        "the values");
  Check(environment.at("PATH") == "/usr/bin", "PATH as it is");
  Check(!environment.contains("CRESCENT_EVENT") && !environment.contains("SECRET_TOKEN"), "an event of the browser's own environment is not inherited, and nothing else is");
  CheckEq(listed(ProgramEnvironment(browser, "/c", ScriptKind::kCommand, "user.a", true)), "CRESCENT_CONFIG_DIR CRESCENT_ID CRESCENT_KIND DISPLAY HOME LANG PATH USER ",
          "on Linux also the desktop session's");
  const std::map<std::string, std::string> hook = HookEnvironment(browser, "/c", HookEvent::kPostUpdate, false);
  const std::map<std::string, std::string> program = ProgramEnvironment(browser, "/c", ScriptKind::kCommand, "user.a", false);
  size_t shared = 0;
  for (const auto& [name, value] : program) shared += hook.count(name) != 0 && hook.at(name) == value ? 1 : 0;
  Check(shared == program.size() - 2 && hook.size() == shared + 1, "a hook and a program are given the same names and values, but for what names the run");
  const char* const kinds[] = {"command", "provider", "live_folder", "widget", "page"};
  const ScriptKind all[] = {ScriptKind::kCommand, ScriptKind::kProvider, ScriptKind::kLiveFolder, ScriptKind::kWidget, ScriptKind::kPage};
  for (size_t i = 0; i < 5; ++i) CheckEq(ProgramEnvironment({}, "/c", all[i], "x", false).at("CRESCENT_KIND"), kinds[i], std::string("kind ") + kinds[i]);
  CheckEq(ProgramEnvironment({}, "/c", ScriptKind::kCommand, std::string_view("a\0b", 3), false).at("CRESCENT_ID"), "a", "an id ends at a NUL");
  Check(ProgramEnvironment({}, "/c", ScriptKind::kCommand, "x", true).size() == 3, "a name the browser does not have is not made up");
}

void RunText() {
  g_section = "run text";
  HookRun worked;
  CheckEq(ProgramRunText(ScriptKind::kCommand, worked, false), "", "a run that worked says nothing");
  HookRun failed;
  failed.code = 3;
  CheckEq(ProgramRunText(ScriptKind::kCommand, failed, false), "exited with 3", "an exit code");
  HookRun timed;
  timed.outcome = HookRun::Outcome::kTimedOut;
  CheckEq(ProgramRunText(ScriptKind::kProvider, timed, false), "timed out", "a timeout");
  CheckEq(ProgramRunText(ScriptKind::kProvider, worked, true), "printed more than 64 KiB", "too much output fails even a run that exited 0");
  CheckEq(ProgramRunText(ScriptKind::kLiveFolder, timed, true), "printed more than 256 KiB", "with the kind's own number");
  CheckEq(ProgramRunText(ScriptKind::kWidget, worked, true), "printed more than 8 KiB", "the widget's");
  HookRun unreadable;
  unreadable.outcome = HookRun::Outcome::kUnknown;
  CheckEq(ProgramRunText(ScriptKind::kCommand, unreadable, false), "the program's end could not be read", "an end that could not be read says so");
  CheckEq(ProgramEndText(unreadable), "the program's end could not be read", "also as the end alone");
  CheckEq(HookRunText(unreadable), "ended with an unknown result", "and hooks keep their own words for it");
}

void Status() {
  g_section = "status";
  StatusDocument document;
  const std::string empty = BuildStatusJson(document);
  Check(empty.find("programs") == std::string::npos, "nothing declared: no key");
  CheckEq(empty, "{\n  \"version\": 1,\n  \"folder\": null,\n  \"folderExists\": false,\n  \"files\": []\n}\n", "and the document is what it was");

  ProgramEntry ready;
  ready.kind = "command";
  ready.id = "user.note";
  ready.file = "commands.jsonc";
  ready.program = "scripts/note.sh";
  ProgramEntry blocked = ready;
  blocked.kind = "provider";
  blocked.id = "user.find";
  blocked.file = "local/commands.jsonc";
  blocked.program = "/opt/find \"it\"";
  blocked.skipped = "Turn on Run my programs in Settings > Advanced";
  ProgramEntry ran = ready;
  ran.id = "user.done";
  HookRun run;
  run.time = "2026-12-15T10:00:00Z";
  run.last_error_line = "no \"notes\"";
  ran.last_run = run;
  ProgramEntry timed = ready;
  timed.id = "user.slow";
  run.outcome = HookRun::Outcome::kTimedOut;
  run.last_error_line = "";
  timed.last_run = run;
  ProgramEntry loud = ready;
  loud.kind = "live_folder";
  loud.id = "user.feed";
  run.outcome = HookRun::Outcome::kExited;
  run.last_error_line = "";
  loud.last_run = run;
  loud.over_limit = "printed more than 256 KiB";
  ProgramEntry failed = ready;
  failed.id = "user.bad";
  HookRun bad;
  bad.code = 3;
  bad.time = "2026-12-15T10:05:00Z";
  bad.last_error_line = "boom";
  failed.last_run = bad;
  ProgramEntry lost = ready;
  lost.id = "user.lost";
  HookRun unreadable;
  unreadable.outcome = HookRun::Outcome::kUnknown;
  unreadable.time = "2026-12-15T10:06:00Z";
  lost.last_run = unreadable;
  document.programs = {ready, blocked, ran, failed, timed, loud, lost};
  const std::string json = BuildStatusJson(document);
  Check(json.find(",\n  \"programs\": [\n    {\"kind\": \"command\", \"id\": \"user.note\", \"file\": \"commands.jsonc\", \"program\": \"scripts/note.sh\"},\n") != std::string::npos,
        "the section sits in the document, one item for each program: " + json);
  Check(json.find("{\"kind\": \"provider\", \"id\": \"user.find\", \"file\": \"local/commands.jsonc\", \"program\": \"/opt/find \\\"it\\\"\", \"skipped\": \"Turn on Run my programs in Settings > Advanced\"},") !=
            std::string::npos,
        "why one is skipped, escaped");
  Check(json.find("\"id\": \"user.done\", \"file\": \"commands.jsonc\", \"program\": \"scripts/note.sh\", \"lastRun\": {\"time\": \"2026-12-15T10:00:00Z\", \"exit\": 0, \"stderr\": \"no \\\"notes\\\"\"}},") !=
            std::string::npos,
        "the last run, as hooks tell it");
  Check(json.find("\"id\": \"user.bad\", \"file\": \"commands.jsonc\", \"program\": \"scripts/note.sh\", \"lastRun\": {\"time\": \"2026-12-15T10:05:00Z\", \"exit\": 3, \"stderr\": \"boom\"}},") != std::string::npos,
        "a failure keeps its exit code and the last line of stderr");
  Check(json.find("\"id\": \"user.slow\"") != std::string::npos && json.find("\"exit\": \"timed out\", \"stderr\": \"\"}},") != std::string::npos, "a timeout in words");
  Check(json.find("\"exit\": \"printed more than 256 KiB\"") != std::string::npos, "too much output in words, whatever the exit");
  Check(json.find("\"id\": \"user.lost\"") != std::string::npos && json.find("\"exit\": \"the program's end could not be read\"") != std::string::npos,
        "an end that could not be read says so");
  Check(json.ends_with("}\n  ]\n}\n"), "the array closes inside the document");
  Check(json.find("\"hooks\"") == std::string::npos, "and the rest of the document is not touched");
  document.hooks = HooksStatus();
  const std::string both = BuildStatusJson(document);
  Check(both.find("\"hooks\"") < both.find("\"programs\""), "programs follow hooks");
}

// Which run is shown for an entry: only a run of that very program.
void LastRuns() {
  g_section = "last runs";
  ProgramEntry entry;
  entry.kind = "command";
  entry.id = "user.note";
  entry.file = "commands.jsonc";
  entry.program = "scripts/note.sh";
  entry.resolved = "/cfg/crescent/scripts/note.sh";
  entry.real = "/cfg/crescent/scripts/note.sh";
  ProgramLastRun last;
  last.kind = entry.kind;
  last.id = entry.id;
  last.file = entry.file;
  last.program = entry.program;
  last.resolved = entry.resolved;
  last.real = entry.real;
  Check(LastRunIsOf(last, entry), "a run of the same program is the entry's");
  ProgramLastRun other = last;
  other.kind = "provider";
  Check(!LastRunIsOf(other, entry), "not another kind's");
  other = last;
  other.id = "user.other";
  Check(!LastRunIsOf(other, entry), "not another id's");
  // A local/ entry replaces the shared one of the same id: the shared one's run is not the new entry's.
  ProgramEntry local = entry;
  local.file = "local/commands.jsonc";
  Check(!LastRunIsOf(last, local), "not one declared in another file (the local/ twin replaced it)");
  local = entry;
  local.program = "scripts/other.sh";
  local.resolved = "/cfg/crescent/scripts/other.sh";
  local.real = "/cfg/crescent/scripts/other.sh";
  Check(!LastRunIsOf(last, local), "not one of another program");
  // The same file named another way is the same program.
  local = entry;
  local.program = "/cfg/crescent/scripts/note.sh";
  Check(LastRunIsOf(last, local), "the same file written another way is still the entry's run");
  local = entry;
  local.real = "/opt/tools/note.sh";
  Check(!LastRunIsOf(last, local), "not one that names the same words but is another file");
  // A folder link (scripts/ -> another folder) keeps the written path and changes the file.
  local = entry;
  local.real = "/data/folder-b/note.sh";
  other = last;
  other.real = "/data/folder-a/note.sh";
  Check(!LastRunIsOf(other, local), "not one of the file a folder link pointed at before it was pointed elsewhere");
  local = entry;
  local.real = "";
  Check(!LastRunIsOf(last, local), "and none for an entry whose real path could not be worked out");
  other = last;
  other.real = "";
  Check(!LastRunIsOf(other, local), "even if the run's is empty too");
  local = entry;
  Check(!LastRunIsOf(other, local), "nor for a run whose real path could not be worked out");
}

}  // namespace

int main() {
  Commands();
  Providers();
  ABlockedProviderDoesNotHoldUpAnEligibleOne();
  AReleasedRunStillCountsAmongTheTwo();
  LiveFoldersAndWidgets();
  KindsDoNotShareACount();
  Environment();
  RunText();
  Status();
  LastRuns();
  std::printf("program queue: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
