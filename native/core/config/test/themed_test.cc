// Copyright 2026 Crescent Authors. MIT License.
// Tests for themed.h and themed_status.h: local/themed.toml, where a target may be, the hash rule, the hook's arguments, and what a pass says of itself.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "native/core/config/hooks.h"
#include "native/core/config/loader.h"
#include "native/core/config/theme_template.h"
#include "native/core/config/themed.h"

using namespace crescent::config;  // NOLINT: a test of one header

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

Value ParseOrDie(const std::string& text) {
  ParseResult parsed = Parse(text);
  Check(parsed.ok, "the test file parses: " + parsed.error.message);
  return parsed.ok ? parsed.value : Value();
}

bool Mentions(const std::vector<std::string>& warnings, const std::string& part) {
  for (const std::string& warning : warnings) {
    if (warning.find(part) != std::string::npos) return true;
  }
  return false;
}

PlaceInputs Inputs() {
  PlaceInputs inputs;
  inputs.os = Os::kMac;
  inputs.home = "/Users/example";
  inputs.config_folder = "/Users/example/.config/crescent";
  inputs.paths = {{"notes", "~/Notes"}};
  return inputs;
}

ThemedFolders Folders() {
  ThemedFolders folders;
  folders.os = Os::kMac;
  folders.app_bundle = "/Applications/Crescent Browser.app";
  folders.data_folder = "/Users/example/Library/Application Support/Crescent";
  folders.config_folder = "/Users/example/.config/crescent";
  return folders;
}

void TestConfig() {
  ThemedConfig empty = ReadThemedConfig(ParseOrDie(""));
  Check(empty.follow == ThemedFollow::kProfile && empty.targets.empty() && empty.warnings.empty(), "no file: follow the Profile, no targets, no warning");

  ThemedConfig config = ReadThemedConfig(ParseOrDie("[themed]\nfollow = \"space\"\n\n[target.obsidian]\ntemplate = \"obsidian.css\"\npath = \"~/Notes/.obsidian/snippets/crescent.css\"\n\n"
                                                    "[target.alacritty]\ntemplate = \"colors.toml\"\npath = \"/tmp/a/colors.toml\"\n"));
  Check(config.follow == ThemedFollow::kSpace, "follow = \"space\"");
  Check(config.warnings.empty(), "a good file has no warning");
  Check(config.targets.size() == 2 && config.targets[0].name == "obsidian" && config.targets[1].name == "alacritty", "targets in the file's order");
  CheckEq(config.targets[0].template_name, "obsidian.css", "the template is an output name");
  CheckEq(config.targets[0].path, "~/Notes/.obsidian/snippets/crescent.css", "the path is kept as it was written");

  // A wrong follow, or a wrong shape anywhere, makes the file an error as a whole: no target is used. An unknown key is only a warning.
  config = ReadThemedConfig(ParseOrDie("[themed]\nfollow = \"sometimes\"\n"));
  Check(config.follow == ThemedFollow::kProfile && Mentions(config.errors, "themed.follow"), "a bad follow is an error and the default stays");
  config = ReadThemedConfig(ParseOrDie("[themed]\nfollow = 3\nother = 1\n"));
  Check(Mentions(config.errors, "themed.follow") && Mentions(config.warnings, "themed.other") && !Mentions(config.errors, "themed.other"), "a follow that is not text is an error; an unknown key of [themed] a warning");
  config = ReadThemedConfig(ParseOrDie("[stuff]\nx = 1\n"));
  Check(Mentions(config.warnings, "unknown key \"stuff\"") && config.errors.empty(), "an unknown top-level key is a warning only");
  config = ReadThemedConfig(ParseOrDie("target = 3\n"));
  Check(Mentions(config.errors, "target must be a table") && config.warnings.empty(), "target that is not a table is an error");
  config = ReadThemedConfig(ParseOrDie("themed = 1\n"));
  Check(Mentions(config.errors, "themed must be a table"), "themed that is not a table is an error");

  // A target with a mistake makes the file an error, and no target of it is used (the others too: the file is wrong as a whole).
  const struct {
    const char* text;
    const char* mentions;
    const char* what;
  } wrong[] = {
      {"[target.\"Bad Name\"]\ntemplate = \"a.css\"\npath = \"/x/a.css\"\n", "\"Bad Name\" is not a name", "a bad target name"},
      {"[target.nopath]\ntemplate = \"a.css\"\n", "target.nopath: has no path", "no path"},
      {"[target.notemplate]\npath = \"/x/a.css\"\n", "target.notemplate: has no template", "no template"},
      {"[target.slash]\ntemplate = \"dir/a.css\"\npath = \"/x/a.css\"\n", "target.slash.template", "a template with a slash"},
      {"[target.dotdot]\ntemplate = \"..\"\npath = \"/x/a.css\"\n", "target.dotdot.template", "a template that is .."},
      {"[target.device]\ntemplate = \"nul\"\npath = \"/x/a.css\"\n", "target.device.template", "a template whose output is a device name"},
      {"[target.empty]\ntemplate = \"a.css\"\npath = \"\"\n", "target.empty.path", "an empty path"},
      {"[target.num]\ntemplate = 4\npath = \"/x\"\n", "target.num.template", "a template that is not text"},
      {"[target.num]\ntemplate = \"a.css\"\npath = 4\n", "target.num.path", "a path that is not text"},
      {"[target.t]\ntemplate = \"a.css\"\npath = \"/x/a\\u0000b\"\n", "target.t.path", "a path with a NUL"},
      {"[target]\nnum = 1\n", "target.num: must be a table", "a target that is not a table"},
  };
  for (const auto& item : wrong) {
    config = ReadThemedConfig(ParseOrDie(std::string(item.text) + "[target.good]\ntemplate = \"a.css\"\npath = \"/x/a.css\"\n"));
    Check(Mentions(config.errors, item.mentions) && config.targets.empty(), std::string(item.what) + ": an error, and no target is used");
  }
  config = ReadThemedConfig(ParseOrDie("[target.extra]\ntemplate = \"a.css\"\npath = \"/x/a.css\"\nmode = 1\n[target.good]\ntemplate = \"a.css\"\npath = \"/x/b.css\"\n"));
  Check(config.targets.size() == 2 && config.errors.empty() && Mentions(config.warnings, "target.extra.mode: unknown key"), "an unknown key of a target is a warning only: the targets are kept");

  // At most kMaxThemedTargets: more is an error.
  std::string many;
  for (size_t i = 0; i < kMaxThemedTargets; ++i) many += "[target.t" + std::to_string(i) + "]\ntemplate = \"a.css\"\npath = \"/x/" + std::to_string(i) + "\"\n";
  config = ReadThemedConfig(ParseOrDie(many));
  Check(config.targets.size() == kMaxThemedTargets && config.errors.empty(), "64 targets are fine");
  config = ReadThemedConfig(ParseOrDie(many + "[target.over]\ntemplate = \"a.css\"\npath = \"/x/over\"\n"));
  Check(config.targets.empty() && config.errors.size() == 1, "one over the limit is an error");
  // Errors are kept to a number; the rest is counted.
  std::string bad;
  for (size_t i = 0; i < kMaxThemedWarnings + 5; ++i) bad += "[target.t" + std::to_string(i) + "]\ntemplate = \"a.css\"\n";
  config = ReadThemedConfig(ParseOrDie(bad));
  Check(config.errors.size() == kMaxThemedWarnings && config.more_errors == 5, "errors are limited, and the rest counted");
}

void TestInside() {
  Check(ThemedPathInside(Os::kLinux, "/a/b/c", "/a/b"), "below");
  Check(ThemedPathInside(Os::kLinux, "/a/b", "/a/b"), "the folder itself");
  Check(!ThemedPathInside(Os::kLinux, "/a/bc", "/a/b"), "a longer name is not below");
  Check(!ThemedPathInside(Os::kLinux, "/a/B/c", "/a/b"), "Linux tells case apart");
  Check(ThemedPathInside(Os::kMac, "/a/B/c", "/a/b"), "macOS does not");
  Check(ThemedPathInside(Os::kLinux, "/a/b//c/", "/a/b/"), "repeated and trailing separators");
  Check(ThemedPathInside(Os::kWindows, "C:\\Users\\Example\\App\\f.css", "c:/users/example/app"), "Windows: both separators, no case");
  Check(ThemedPathInside(Os::kLinux, "/a", "/"), "everything is below the root");
  Check(!ThemedPathInside(Os::kLinux, "/a", ""), "an empty folder holds nothing");
  Check(ThemedSamePath(Os::kMac, "/a/b/", "/A/b"), "the same path");
}

void TestJudge() {
  const PlaceInputs inputs = Inputs();
  const ThemedFolders folders = Folders();
  auto judge = [&](const std::string& text) { return JudgeThemedTargetPath(text, inputs, folders); };

  ThemedPathJudgement ok = judge("~/Notes/.obsidian/snippets/crescent.css");
  Check(ok.ok && ok.path == "/Users/example/Notes/.obsidian/snippets/crescent.css", "~/ is filled in");
  ok = judge("{path:notes}/crescent.css");
  Check(ok.ok && ok.path == "/Users/example/Notes/crescent.css", "a place of local/paths.toml");
  ok = judge("/opt/themes/x.css");
  Check(ok.ok && ok.path == "/opt/themes/x.css", "an absolute path");

  ThemedPathJudgement refused = judge("notes/x.css");
  Check(!refused.ok && refused.reason == ThemedReason::kRefusedPath, "a relative path is refused");
  refused = judge("./x.css");
  Check(!refused.ok && refused.reason == ThemedReason::kRefusedPath, "a ./ path is refused");
  refused = judge("~/Notes/../Secrets/x.css");
  Check(!refused.ok && refused.reason == ThemedReason::kRefusedPath && refused.message.find("..") != std::string::npos, ".. is refused");
  refused = judge("~x/y");
  Check(!refused.ok && refused.reason == ThemedReason::kRefusedPath, "~user is not a home folder");
  refused = judge("{path:nowhere}/x.css");
  Check(!refused.ok && refused.reason == ThemedReason::kNoPlace, "an unknown place is NO_PLACE");
  refused = judge("/Applications/Crescent Browser.app/Contents/Resources/defaults/x.css");
  Check(!refused.ok && refused.reason == ThemedReason::kRefusedPath && refused.message.find("app") != std::string::npos, "inside the app is refused");
  refused = judge("/Applications/Crescent Browser.app");
  Check(!refused.ok, "the app itself");
  refused = judge("/applications/crescent browser.app/x");
  Check(!refused.ok, "macOS does not tell case apart for the app");
  refused = judge("~/Library/Application Support/Crescent/Default/Preferences");
  Check(!refused.ok && refused.message.find("data folder") != std::string::npos, "inside the data folder is refused");
  refused = judge("~/.config/crescent/settings.toml");
  Check(!refused.ok && refused.message.find("config folder") != std::string::npos, "inside the config folder is refused");
  refused = judge("~/.config/crescent/themed/x.css");
  Check(!refused.ok, "themed/ itself is the config folder");
  refused = judge("~/.config/crescent/themed/out");
  Check(!refused.ok, "themed/out itself is not a file to write");
  refused = judge("~/.config/crescent/local/themed.toml");
  Check(!refused.ok, "local/ is the config folder");
  ok = judge("~/.config/crescent/themed/out/copy.css");
  Check(ok.ok, "below themed/out/ is allowed");
  ok = judge("~/.config/crescent-other/x.css");
  Check(ok.ok, "a folder that only starts with the same letters is not the config folder");

  // On Linux the case matters.
  ThemedFolders linux = folders;
  linux.os = Os::kLinux;
  PlaceInputs linux_inputs = inputs;
  linux_inputs.os = Os::kLinux;
  Check(JudgeThemedTargetPath("/applications/crescent browser.app/x", linux_inputs, linux).ok, "Linux tells case apart");

  // Windows paths.
  ThemedFolders windows;
  windows.os = Os::kWindows;
  windows.app_bundle = "C:\\Program Files\\Crescent";
  windows.data_folder = "C:\\Users\\example\\AppData\\Local\\Crescent\\User Data";
  windows.config_folder = "C:\\Users\\example\\AppData\\Roaming\\crescent";
  PlaceInputs windows_inputs;
  windows_inputs.os = Os::kWindows;
  windows_inputs.home = "C:\\Users\\x";
  Check(!JudgeThemedPath("C:/Program Files/Crescent/x.css", windows).ok, "Windows: the app, written with slashes");
  Check(!JudgeThemedPath("c:\\users\\example\\appdata\\roaming\\CRESCENT\\settings.toml", windows).ok, "Windows: the config folder, any case");
  Check(JudgeThemedPath("D:\\Notes\\x.css", windows).ok, "Windows: another drive");
  // No target is written on Windows in this version: every one is refused, with a reason of its own.
  const ThemedPathJudgement on_windows = JudgeThemedTargetPath("D:\\Notes\\x.css", windows_inputs, windows);
  Check(!on_windows.ok && on_windows.reason == ThemedReason::kNotOnThisSystem && !on_windows.message.empty(), "Windows: a target is refused as NOT_ON_THIS_SYSTEM");
  Check(std::string(ThemedReasonCode(ThemedReason::kNotOnThisSystem)) == "NOT_ON_THIS_SYSTEM" && std::string(ThemedReasonCode(ThemedReason::kNoExchange)) == "NO_EXCHANGE", "the codes of the two new reasons");

  // No folders known: only the form is judged.
  ThemedFolders none;
  none.os = Os::kMac;
  Check(JudgeThemedPath("/x/y", none).ok, "no folder to keep out of");
  Check(!JudgeThemedPath("x/y", none).ok, "still absolute");
}

ThemedTargetFacts Facts(const std::string& current, const std::string& recorded, const std::string& output) {
  ThemedTargetFacts facts;
  facts.exists = true;
  facts.current_hash = current;
  facts.recorded_hash = recorded;
  facts.output_hash = output;
  return facts;
}

void TestDecide() {
  ThemedTargetFacts facts;
  facts.output_hash = "new";
  ThemedDecision decision = DecideThemedTarget(facts);
  Check(decision.action == ThemedAction::kWrite && decision.reason == ThemedReason::kNone, "no file: write it");

  facts.parent_is_folder = false;
  decision = DecideThemedTarget(facts);
  Check(decision.action == ThemedAction::kRefuse && decision.reason == ThemedReason::kNoParent, "no folder: NO_PARENT, and Crescent makes none");
  decision = DecideThemedTarget(facts, /*replace=*/true);
  Check(decision.action == ThemedAction::kRefuse && decision.reason == ThemedReason::kNoParent, "Replace does not make a folder either");

  facts = Facts("old", "old", "new");
  facts.plain_file = false;
  decision = DecideThemedTarget(facts);
  Check(decision.action == ThemedAction::kRefuse && decision.reason == ThemedReason::kTargetLink, "a link, a hard link or not a plain file: TARGET_LINK");
  decision = DecideThemedTarget(facts, /*replace=*/true);
  Check(decision.action == ThemedAction::kRefuse && decision.reason == ThemedReason::kTargetLink, "Replace does not write through a link");

  decision = DecideThemedTarget(Facts("old", "old", "new"));
  Check(decision.action == ThemedAction::kWrite, "the file holds what Crescent wrote: written over");
  decision = DecideThemedTarget(Facts("new", "new", "new"));
  Check(decision.action == ThemedAction::kUnchanged && !decision.adopt, "the same output: nothing is written");
  // A file Crescent did not write is never taken, also when it holds today's output.
  decision = DecideThemedTarget(Facts("new", "", "new"));
  Check(decision.action == ThemedAction::kLeave && decision.reason == ThemedReason::kTargetChanged && decision.ask, "no record, bytes equal to the output: still TARGET_CHANGED, and asked");
  decision = DecideThemedTarget(Facts("new", "other", "new"));
  Check(decision.action == ThemedAction::kLeave && decision.reason == ThemedReason::kTargetChanged && !decision.adopt, "another hash on record, bytes equal to the output: TARGET_CHANGED, not adopted");
  facts = Facts("new", "", "new");
  facts.readable = false;
  decision = DecideThemedTarget(facts);
  Check(decision.action == ThemedAction::kLeave, "an unreadable file is TARGET_CHANGED");
  decision = DecideThemedTarget(Facts("new", "", "new"), /*replace=*/true);
  Check(decision.action == ThemedAction::kUnchanged && decision.adopt, "the person's Replace of a file that holds the output only records it");
  decision = DecideThemedTarget(Facts("by hand", "old", "new"));
  Check(decision.ask, "a left file is asked about");
  ThemedTargetFacts left = Facts("by hand", "old", "new");
  left.left_hash = "by hand";
  decision = DecideThemedTarget(left);
  Check(decision.action == ThemedAction::kLeave && decision.reason == ThemedReason::kTargetChanged && !decision.ask, "after Leave it is still reported and not asked about");
  left.current_hash = "by hand again";
  decision = DecideThemedTarget(left);
  Check(decision.ask, "a file that changed after Leave is asked about again");
  ThemedTargetFacts unsafe = Facts("old", "old", "new");
  unsafe.safe = false;
  decision = DecideThemedTarget(unsafe);
  Check(decision.action == ThemedAction::kRefuse && decision.reason == ThemedReason::kTargetUnsafe, "another user's file, or one with a setuid, setgid or sticky bit: TARGET_UNSAFE");
  decision = DecideThemedTarget(unsafe, /*replace=*/true);
  Check(decision.action == ThemedAction::kRefuse && decision.reason == ThemedReason::kTargetUnsafe, "Replace does not write it either");

  decision = DecideThemedTarget(Facts("by hand", "old", "new"));
  Check(decision.action == ThemedAction::kLeave && decision.reason == ThemedReason::kTargetChanged, "edited by hand: left, TARGET_CHANGED");
  decision = DecideThemedTarget(Facts("by hand", "", "new"));
  Check(decision.action == ThemedAction::kLeave && decision.reason == ThemedReason::kTargetChanged, "first use over an existing file: left");
  facts = Facts("", "old", "new");
  facts.readable = false;
  decision = DecideThemedTarget(facts);
  Check(decision.action == ThemedAction::kLeave && decision.reason == ThemedReason::kTargetChanged, "a file that cannot be read is left");
  decision = DecideThemedTarget(Facts("", "", "new"));
  Check(decision.action == ThemedAction::kLeave, "an empty hash never matches an empty record");
  decision = DecideThemedTarget(Facts("by hand", "old", "new"), /*replace=*/true);
  Check(decision.action == ThemedAction::kWrite, "Replace writes over a file that was changed");
  decision = DecideThemedTarget(Facts("new", "", "new"), /*replace=*/true);
  Check(decision.action == ThemedAction::kUnchanged, "Replace of a file that holds the output writes nothing");
}

// Runs one pass the way the service does: the asks, the end of the pass, and (when the guard says so) the hook, which lasts `hook_ms`.
bool RunPass(ThemedHookGuard* guard, int64_t* now, int64_t hook_ms) {
  *now += 2000;  // the pass
  const bool run = guard->PassEnded(*now, true);
  if (run) {
    guard->HookStarted(*now);
    *now += hook_ms;
    guard->HookEnded(*now);
  }
  return run;
}

void TestGuard() {
  ThemedHookGuard guard;
  // The first pass (not started by the hook): runs.
  guard.NoteAsk(0);
  Check(guard.PassEnded(100, true), "a pass that wrote runs the hook");
  Check(!guard.PassEnded(200, false), "a pass that wrote nothing never does");
  // A hook that edits its own input: each ask follows the end of the last run.
  ThemedHookGuard loop;
  int64_t now = 0;
  loop.NoteAsk(now);
  int runs = 0;
  if (RunPass(&loop, &now, 500)) ++runs;
  for (int i = 0; i < 20; ++i) {
    loop.NoteAsk(now + 500);  // the hook edited a template just as it ended
    if (RunPass(&loop, &now, 500)) ++runs; else break;
  }
  Check(loop.paused(), "the hook is paused");
  Check(runs == 1 + kThemedHookEchoLimit, "after the first pass it ran for kThemedHookEchoLimit passes it started, and not once more");
  loop.NoteAsk(now + 500);
  Check(!loop.PassEnded(now + 3000, true) && loop.paused(), "an ask that follows the hook does not unpause it");
  // A change that did not follow the hook (late enough after it ended): the hook may run again.
  loop.NoteAsk(now + kThemedHookEchoMs + 1);
  Check(!loop.paused(), "an ask long after the hook ended unpauses it");
  Check(loop.PassEnded(now + kThemedHookEchoMs + 2000, true), "and the hook runs");

  // A hook that works for 11 s and then edits its template: the ask comes while it runs, or just after, and follows it. (Measured from the start it would look late.)
  ThemedHookGuard slow;
  now = 0;
  slow.NoteAsk(now);
  Check(RunPass(&slow, &now, 0), "a first pass runs the hook");
  slow.HookStarted(now);  // the hook is running...
  const int64_t started = now;
  slow.NoteAsk(started + 11000);  // ...and edits its template 11 s into its run
  slow.HookEnded(started + 11500);
  Check(slow.PassEnded(started + 13000, true), "the pass the edit started runs the hook (echo 1)");
  slow.HookStarted(started + 13000);
  slow.NoteAsk(started + 13000 + 11000);
  slow.HookEnded(started + 13000 + 11500);
  Check(slow.PassEnded(started + 40000, true), "echo 2");
  slow.HookStarted(started + 40000);
  slow.NoteAsk(started + 40000 + 11000);
  slow.HookEnded(started + 40000 + 11500);
  Check(slow.PassEnded(started + 60000, true), "echo 3");
  slow.HookStarted(started + 60000);
  slow.NoteAsk(started + 60000 + 11000);
  slow.HookEnded(started + 60000 + 11500);
  Check(!slow.PassEnded(started + 80000, true) && slow.paused(), "echo 4: paused, though each edit came more than 10 s after the hook started");
  // An ask more than kThemedHookEchoMs after the hook ended is the person's.
  ThemedHookGuard late;
  late.NoteAsk(0);
  Check(late.PassEnded(10, true), "first");
  late.HookStarted(10);
  late.HookEnded(500);
  late.NoteAsk(500 + kThemedHookEchoMs + 1);
  Check(late.PassEnded(20000, true), "second");
  late.HookStarted(20000);
  late.HookEnded(20500);
  Check(late.PassEnded(30000, true), "a pass nobody asked for is not an echo: runs");
  // An ask that comes 5 s after a long hook ended (25 s after it started) is the hook's: the window is counted from the end.
  ThemedHookGuard after;
  after.NoteAsk(0);
  Check(after.PassEnded(10, true), "first");
  int64_t base = 10;
  bool paused_after = false;
  for (int i = 0; i < 6 && !paused_after; ++i) {
    after.HookStarted(base);
    after.HookEnded(base + 20000);
    after.NoteAsk(base + 25000);  // 5 s after the end, 25 s after the start
    base += 30000;
    after.PassEnded(base, true);
    paused_after = after.paused();
  }
  Check(paused_after, "asks 5 s after the hook ended, though 25 s after it started, are the hook's own: it is paused");
  // A hook that never says it ended is taken to have ended after kThemedHookRunMaxMs, so an ask long after that is the person's, again and again.
  ThemedHookGuard stuck;
  stuck.NoteAsk(0);
  Check(stuck.PassEnded(10, true), "first");
  int64_t at = 10;
  bool every_run = true;
  for (int i = 0; i < 6; ++i) {
    stuck.HookStarted(at);
    stuck.NoteAsk(at + kThemedHookRunMaxMs + kThemedHookEchoMs + 1);  // a hook that never ended: an ask long after it could have is not its doing
    at += 200000;
    every_run = every_run && stuck.PassEnded(at, true);
  }
  Check(every_run && !stuck.paused(), "a hook that never ended does not make every later ask its echo");
  stuck.HookStarted(at);
  stuck.NoteAsk(at + kThemedHookRunMaxMs + kThemedHookEchoMs + 1);
  stuck.NoteAsk(at + 5000);
  Check(stuck.PassEnded(at + 300000, true), "(and one that came earlier does not make the pass the person's)");
}

void TestStatus() {
  ThemedStatus status;
  Check(!ThemedHasProblem(status) && ThemedStatusLine(status).empty(), "an empty pass has no problem");
  status.targets_error = "line 3: not a table";
  Check(ThemedHasProblem(status) && ThemedStatusLine(status).find("local/themed.toml: line 3") != std::string::npos, "a local/themed.toml that does not read is a problem, and the line says so");
  Check(BuildThemedJson(status).find("\"targetsError\": \"line 3: not a table\"") != std::string::npos, "and the JSON carries it");
  status.targets_error.clear();
  status.record_failed = true;
  Check(ThemedHasProblem(status) && BuildThemedJson(status).find("\"recordFailed\": true") != std::string::npos, "a record that was not saved is a problem");
  status.record_failed = false;
  status.hook_paused = true;
  Check(ThemedHasProblem(status) && BuildThemedJson(status).find("\"hookPaused\": true") != std::string::npos, "a paused hook is a problem");
  status.hook_paused = false;
  Check(!ThemedHasProblem(status), "and the flags are only that");

  ThemedTemplateStatus good;
  good.name = "a.css.tpl";
  good.output = "a.css";
  good.source = "user";
  good.ok = true;
  good.path = "/c/themed/out/a.css";
  good.state = ThemedState::kWritten;
  status.templates.push_back(good);
  ThemedTargetStatus target;
  target.name = "obsidian";
  target.template_name = "a.css";
  target.path = "~/n/a.css";
  target.resolved = "/home/x/n/a.css";
  target.state = ThemedState::kWritten;
  status.targets.push_back(target);
  status.files_written = 2;
  Check(!ThemedHasProblem(status) && ThemedStatusLine(status).empty(), "a pass that wrote everything has no problem");
  const std::vector<std::string> paths = ThemedHookPaths(status);
  Check(paths.size() == 2 && paths[0] == "/c/themed/out/a.css" && paths[1] == "/home/x/n/a.css", "the hook is told the outputs first, then the targets");

  status.templates[0].state = ThemedState::kUnchanged;
  status.targets[0].state = ThemedState::kLeft;
  status.targets[0].reason = ThemedReason::kTargetChanged;
  status.targets[0].message = "changed by something else";
  Check(ThemedHookPaths(status).empty(), "nothing written, nothing for the hook");
  Check(!ThemedHasProblem(status), "a target that was left is not a problem");
  CheckEq(ThemedStatusLine(status), "templates: target obsidian: changed by something else", "but Settings says so");

  ThemedTemplateStatus bad;
  bad.name = "b.css.tpl";
  bad.output = "b.css";
  bad.source = "shipped";
  bad.ok = false;
  bad.line = 3;
  bad.column = 5;
  bad.error = "unknown name \"nope\"";
  status.templates.push_back(bad);
  Check(ThemedHasProblem(status), "a template that does not render is a problem");
  CheckEq(ThemedStatusLine(status), "templates: b.css.tpl, line 3: unknown name \"nope\" (and 1 more)", "the first problem first, the others counted");

  status = ThemedStatus();
  status.targets.push_back(target);
  status.targets[0].state = ThemedState::kRefused;
  status.targets[0].reason = ThemedReason::kRefusedPath;
  Check(ThemedHasProblem(status), "a refused target is a problem");
  status.targets[0].state = ThemedState::kFailed;
  Check(ThemedHasProblem(status), "a failed target is a problem");
  status = ThemedStatus();
  status.templates.push_back(good);
  status.templates[0].state = ThemedState::kFailed;
  status.templates[0].reason = ThemedReason::kWriteFailed;
  Check(ThemedHasProblem(status), "an output that could not be written is a problem");

  std::vector<std::string> many;
  ThemedStatus long_status;
  for (size_t i = 0; i < kMaxThemedHookPaths + 10; ++i) {
    ThemedTemplateStatus item = good;
    item.path = "/c/out/" + std::to_string(i);
    long_status.templates.push_back(item);
  }
  Check(ThemedHookPaths(long_status).size() == kMaxThemedHookPaths, "the hook is told of at most 128 files");
}

void TestJson() {
  ThemedStatus status;
  status.follow = "space";
  ThemedTemplateStatus good;
  good.name = "a.css.tpl";
  good.output = "a.css";
  good.source = "user";
  good.ok = true;
  good.path = "/c/themed/out/a.css";
  good.state = ThemedState::kWritten;
  ThemedTemplateStatus bad;
  bad.name = "b.css.tpl";
  bad.output = "b.css";
  bad.source = "shipped";
  bad.line = 3;
  bad.column = 5;
  bad.error = "unknown name \"nope\"";
  status.templates = {good, bad};
  ThemedTargetStatus target;
  target.name = "obsidian";
  target.template_name = "a.css";
  target.path = "~/n/a.css";
  target.state = ThemedState::kLeft;
  target.reason = ThemedReason::kTargetChanged;
  target.message = "it changed";
  status.targets.push_back(target);
  status.warnings = {"one \"quoted\""};
  const std::string json = BuildThemedJson(status, 2);
  Check(json.find("\"follow\": \"space\"") != std::string::npos, "follow");
  Check(json.find("\"written\": true") != std::string::npos, "a written output");
  Check(json.find("\"error\": {") != std::string::npos && json.find("\"line\": 3") != std::string::npos && json.find("\"column\": 5") != std::string::npos, "a template's error has its place");
  Check(json.find("\"reason\": \"TARGET_CHANGED\"") != std::string::npos, "the reason's code");
  Check(json.find("\"state\": \"left\"") != std::string::npos, "the state's name");
  Check(json.find("one \\\"quoted\\\"") != std::string::npos, "a warning is escaped");
  Check(json.ends_with("\n  }"), "the closing brace is under the key");

  StatusDocument document;
  document.folder = "/c";
  document.themed = status;
  const std::string whole = BuildStatusJson(document);
  Check(whole.find("\"themed\": {") != std::string::npos, "config-status.json lists the pass");
  document.themed = std::nullopt;
  Check(BuildStatusJson(document).find("\"themed\"") == std::string::npos, "and nothing before the first pass");

  // Every reason has a code and a sentence; the codes are the words the design names.
  const std::vector<ThemedReason> reasons = {ThemedReason::kTargetChanged, ThemedReason::kTargetLink,   ThemedReason::kNoParent,      ThemedReason::kRefusedPath,
                                             ThemedReason::kNoTemplate,    ThemedReason::kTemplateError, ThemedReason::kWriteFailed, ThemedReason::kDuplicatePath,
                                             ThemedReason::kNoPlace,       ThemedReason::kBackupExists};
  for (const ThemedReason reason : reasons) {
    Check(std::string(ThemedReasonCode(reason)).size() > 3 && std::string(ThemedReasonMessage(reason)).size() > 10, "a code and a sentence for each reason");
  }
  CheckEq(ThemedReasonCode(ThemedReason::kTargetChanged), "TARGET_CHANGED", "the design's code");
  CheckEq(ThemedReasonCode(ThemedReason::kTargetLink), "TARGET_LINK", "the design's code");
  CheckEq(ThemedReasonCode(ThemedReason::kNoParent), "NO_PARENT", "the design's code");
  CheckEq(ThemedReasonCode(ThemedReason::kRefusedPath), "REFUSED_PATH", "the design's code");
  CheckEq(ThemedStateName(ThemedState::kWouldWrite), "would-write", "a state's name");
}

void TestHook() {
  const HookInvocation hook = ThemedWrittenHook({"/c/themed/out/a.css", "/home/x/a.css"});
  Check(hook.event == HookEvent::kThemedWritten && hook.arguments.size() == 2 && hook.arguments[1] == "/home/x/a.css", "the event and its arguments");
  CheckEq(HookEventName(HookEvent::kThemedWritten), "themed-written", "the event's name");
  CheckEq(HookEventFolderName(HookEvent::kThemedWritten), "themed-written.d", "the folder of the event");
  Check(!IsStateHookEvent(HookEvent::kThemedWritten), "it is not a state event: every pass is told");
  bool listed = false;
  for (const HookEvent event : kHookEvents) listed = listed || event == HookEvent::kThemedWritten;
  Check(listed, "it is in the list of events, so the status and the folders see it");
  std::vector<std::string> many(200, "/x");
  Check(ThemedWrittenHook(many).arguments.size() == 128, "at most 128 arguments");
  Check(ThemedWrittenHook({std::string("/a\0b", 4)}).arguments[0] == "/a", "an argument ends at its first NUL");
}

std::string ReadAll(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

size_t CountOf(const std::string& text, const std::string& part) {
  size_t count = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) ++count;
  return count;
}

// The templates Crescent ships (defaults/themed): they render in both modes with a name that needs escaping, hold every colour of the window, and are the
// templates the manual says they are.
void TestShipped(const std::string& folder) {
  for (const char* file : {"colors.css.tpl", "colors.json.tpl"}) {
    const std::string source = ReadAll(folder + "/" + file);
    Check(!source.empty(), std::string("the shipped template is there: ") + file);
    const auto output = ThemeTemplateOutputName(file);
    Check(output.has_value() && (*output == "colors.css" || *output == "colors.json"), std::string("it is a template by its name: ") + file);
    for (const bool light : {false, true}) {
      TemplateLook look;
      look.light = light;
      look.name = "Night \"Blue\"";
      uint32_t color = 0xFF102030;
      for (const TemplateToken& token : kTemplateTokens) {
        TokenValue value;
        value.name = std::string(token.name);
        value.color = color;
        color += 0x00010203;
        look.colors.push_back(value);
      }
      const RenderedTemplate rendered = RenderTemplate(source, MakeTemplateColours(look, std::nullopt));
      Check(rendered.ok, std::string(file) + " renders: " + rendered.error.message);
      if (!rendered.ok) continue;
      Check(rendered.output.find("{{") == std::string::npos, std::string(file) + " leaves no placeholder");
      if (output && *output == "colors.css") {
        Check(CountOf(rendered.output, "--crescent-") == kTemplateTokens.size() + 1, "colors.css has a variable for each colour and the scheme");
        Check(rendered.output.find(std::string("--crescent-scheme: ") + (light ? "light" : "dark")) != std::string::npos, "colors.css says the mode");
      } else {
        Check(rendered.output.find("\"name\": \"Night \\\"Blue\\\"\"") != std::string::npos, "colors.json escapes the name");
        Check(rendered.output.find(std::string("\"mode\": \"") + (light ? "light" : "dark") + "\"") != std::string::npos, "colors.json says the mode");
        Check(CountOf(rendered.output, "{") == CountOf(rendered.output, "}"), "colors.json's braces match");
      }
    }
    if (output && *output == "colors.css") {
      for (const TemplateToken& token : kTemplateTokens) Check(source.find("crescent_" + std::string(token.name) + " }}") != std::string::npos, "colors.css has " + std::string(token.name));
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: themed_test <the shipped defaults/themed folder>\n");
    return 2;
  }
  TestConfig();
  TestInside();
  TestJudge();
  TestDecide();
  TestGuard();
  TestStatus();
  TestJson();
  TestHook();
  TestShipped(argv[1]);
  std::printf("themed_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
