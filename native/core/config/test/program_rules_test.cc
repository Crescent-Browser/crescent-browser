// Copyright 2026 Crescent Authors. MIT License.
// Tests for program_rules.h. Nothing is started.
#include <cctype>
#include <cstdio>
#include <string>

#include "native/core/config/hooks.h"
#include "native/core/config/program_rules.h"

using crescent::config::DeclaringFileRefusal;
using crescent::config::OpenedProgramSkipReason;
using crescent::config::DeclaresPrograms;
using crescent::config::HookFileFacts;
using crescent::config::HookFileType;
using crescent::config::HookFolderFacts;
using crescent::config::HookSkipReason;
using crescent::config::LimitsFor;
using crescent::config::Os;
using crescent::config::ProgramFacts;
using crescent::config::OpensAsProgram;
using crescent::config::ProgramOverLimitText;
using crescent::config::ProgramSkipReason;
using crescent::config::ProgramStartRefusal;
using crescent::config::ScriptKind;
using crescent::config::ScriptKindName;
using crescent::config::kProgramEnvId;
using crescent::config::kProgramEnvKind;
using crescent::config::kProgramsPlatformMessage;
using crescent::config::kProgramsSwitchMessage;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

HookFolderFacts Folder(uint32_t owner, uint32_t mode, bool acl = false, std::string path = "/f") {
  return {std::move(path), owner, mode, acl};
}

HookFileFacts Good() {
  HookFileFacts facts;
  facts.owner = 501;
  facts.mode = 0755;
  facts.folders = {Folder(501, 0755), Folder(0, 0755, false, "/")};
  facts.head = "#!/bin/sh";
  return facts;
}

ProgramFacts Program(const HookFileFacts& file, std::string name = "add-note", bool under_scripts = false) {
  ProgramFacts facts;
  facts.file = file;
  facts.name = std::move(name);
  facts.under_scripts = under_scripts;
  return facts;
}

void Skip() {
  CheckEq(ProgramSkipReason(Program(Good()), 501), "", "an ordinary program may start");
  HookFileFacts mode = Good();
  mode.mode = 0644;
  CheckEq(ProgramSkipReason(Program(mode), 501), "it is not executable (chmod +x)", "it has to be executable");
  mode = Good();
  mode.mode = 0775;
  CheckEq(ProgramSkipReason(Program(mode), 501), "others can write to it (chmod go-w)", "group writable");
  mode = Good();
  mode.acl_writable = true;
  CheckEq(ProgramSkipReason(Program(mode), 501), "an access list lets others write to it (ls -le)", "an access list");
  mode = Good();
  mode.owner = 502;
  CheckEq(ProgramSkipReason(Program(mode), 501), "it is not owned by you", "another user");
  mode.link = true;
  CheckEq(ProgramSkipReason(Program(mode), 501), "it is a link to a file that belongs to another user", "a link to another user");
  mode = Good();
  mode.owner = 0;
  mode.mode = 0755;
  CheckEq(ProgramSkipReason(Program(mode), 501), "", "root may own it");
  Check(!HookSkipReason("add-note", mode, 501).empty(), "a hook still refuses a root-owned file that is not a link");
  mode.mode = 0700;
  CheckEq(ProgramSkipReason(Program(mode), 501), "it is not executable (chmod +x)", "root's file must be executable by others");
  mode = Good();
  mode.type = HookFileType::kFolder;
  CheckEq(ProgramSkipReason(Program(mode), 501), "it is a folder", "a folder");
  mode = Good();
  mode.readable = false;
  CheckEq(ProgramSkipReason(Program(mode), 501), "it can't be read", "unreadable");
  mode = Good();
  mode.head = "not a program";
  CheckEq(ProgramSkipReason(Program(mode), 501), "it does not start with #! and is not a program", "the first bytes");
  mode = Good();
  mode.folders = {Folder(502, 0755, false, "/bad")};
  Check(ProgramSkipReason(Program(mode), 501).find("/bad") != std::string::npos, "a folder in the chain");

  CheckEq(ProgramSkipReason(Program(Good(), "a.bak", true), 501), "its name ends in .bak", "under scripts/ the name is checked");
  CheckEq(ProgramSkipReason(Program(Good(), "a.bak", false), 501), "", "elsewhere a .bak name is the caller's");
  mode = Good();
  mode.type = HookFileType::kFolder;
  CheckEq(ProgramSkipReason(Program(mode, ".hidden", true), 501), "its name starts with a dot", "the name is checked before the type");
}

void Declaring() {
  CheckEq(DeclaringFileRefusal("commands.jsonc", Good(), 501), "", "a file you own, even when it is not executable");
  HookFileFacts mode = Good();
  mode.mode = 0644;
  mode.head = "not a program";
  CheckEq(DeclaringFileRefusal("commands.jsonc", mode, 501), "", "a declaring file does not have to look like a program");
  mode = Good();
  mode.mode = 0666;
  const std::string writable = DeclaringFileRefusal("commands.jsonc", mode, 501);
  CheckEq(writable, "commands.jsonc can be changed by other users of this computer, so its programs do not run", "the sentence");
  Check(writable.find("chmod") == std::string::npos, "the sentence does not name chmod");
  mode = Good();
  mode.owner = 0;
  CheckEq(DeclaringFileRefusal("live-folders.toml", mode, 501), "", "root may own the declaring file");
  mode.folders = {Folder(501, 0777, false, "/shared")};
  const std::string folder = DeclaringFileRefusal("local/commands.jsonc", mode, 501);
  CheckEq(folder, "local/commands.jsonc can be changed by other users of this computer, so its programs do not run", "a folder other people can write");
  Check(DeclaresPrograms("commands.jsonc") && DeclaresPrograms("local/commands.jsonc") && DeclaresPrograms("live-folders.toml") && DeclaresPrograms("local/layout.toml"),
        "the files that declare a program");
  Check(!DeclaresPrograms("rules.toml") && !DeclaresPrograms("menus.toml") && !DeclaresPrograms("settings.toml") && !DeclaresPrograms("local/settings.toml"),
        "a rule, a menu and a setting do not");
}

void StartAndLimits() {
  CheckEq(ProgramStartRefusal(Os::kWindows, true), kProgramsPlatformMessage, "Windows refuses even when the switch is on");
  CheckEq(std::string(kProgramsPlatformMessage), "programs run on macOS and Linux for now", "the platform sentence");
  CheckEq(ProgramStartRefusal(Os::kMac, false), kProgramsSwitchMessage, "the switch");
  CheckEq(std::string(kProgramsSwitchMessage), "Turn on Run my programs in Settings > Advanced", "the switch sentence");
  CheckEq(ProgramStartRefusal(Os::kLinux, true), "", "Linux with the switch on");
  CheckEq(ProgramStartRefusal(Os::kMac, true), "", "macOS with the switch on");
  CheckEq(std::string(ScriptKindName(ScriptKind::kCommand)), "command", "command");
  CheckEq(std::string(ScriptKindName(ScriptKind::kProvider)), "provider", "provider");
  CheckEq(std::string(ScriptKindName(ScriptKind::kLiveFolder)), "live_folder", "live_folder");
  CheckEq(std::string(ScriptKindName(ScriptKind::kWidget)), "widget", "widget");
  CheckEq(std::string(kProgramEnvKind), "CRESCENT_KIND", "CRESCENT_KIND");
  CheckEq(std::string(kProgramEnvId), "CRESCENT_ID", "CRESCENT_ID");

  const crescent::config::ProgramLimits command = LimitsFor(ScriptKind::kCommand);
  Check(command.timeout_ms == 30000 && command.min_timeout_ms == 1000 && command.max_timeout_ms == 300000, "a command runs for 30s, and timeout is 1 to 300");
  Check(command.keep_bytes == 64u * 1024u && !command.keep_head && command.at_once == 4 && command.waiting == 16, "a command keeps the last 64 KiB, 4 at once, 16 waiting");
  const crescent::config::ProgramLimits provider = LimitsFor(ScriptKind::kProvider);
  Check(provider.timeout_ms == 2000 && provider.min_timeout_ms == 200 && provider.max_timeout_ms == 10000, "a provider's timeout");
  Check(provider.keep_bytes == 64u * 1024u && provider.keep_head && provider.at_once == 1 && provider.at_once_all == 2 && provider.waiting == 0, "a provider keeps the first 64 KiB");
  const crescent::config::ProgramLimits live = LimitsFor(ScriptKind::kLiveFolder);
  Check(live.timeout_ms == 30000 && live.keep_bytes == 256u * 1024u && live.keep_head && live.at_once == 1, "a Live Folder");
  const crescent::config::ProgramLimits widget = LimitsFor(ScriptKind::kWidget);
  Check(widget.timeout_ms == 10000 && widget.keep_bytes == 8u * 1024u && widget.at_once == 2, "a widget");
  CheckEq(ProgramOverLimitText(ScriptKind::kProvider), "printed more than 64 KiB", "the provider's limit");
  CheckEq(ProgramOverLimitText(ScriptKind::kLiveFolder), "printed more than 256 KiB", "the Live Folder's limit");
  CheckEq(ProgramOverLimitText(ScriptKind::kWidget), "printed more than 8 KiB", "the widget's limit");
}

}  // namespace

// What an `open` path must not start while Run my programs is off.
void OpenPaths() {
  for (const char* name : {"Notes.app", "NOTES.APP", "setup.pkg", "Setup.mpkg"}) Check(OpensAsProgram(name, /*folder=*/true, false), std::string("a folder the system runs: ") + name);
  for (const char* name : {"plain", "app", "x.app.d", "run.command", "a.tool", "w.terminal", "Notes.ap"}) Check(!OpensAsProgram(name, /*folder=*/true, false), std::string("a plain folder: ") + name);
  // Every folder has execute bits; they say nothing about what opening it does.
  Check(!OpensAsProgram("Documents", /*folder=*/true, /*executable=*/true), "a folder's execute bit does not count");
  for (const char* name : {"tool", "a.txt", "photo.jpg", "x.app"}) Check(OpensAsProgram(name, false, /*executable=*/true), std::string("a file with an execute bit: ") + name);
  for (const char* name : {"run.command", "Run.COMMAND", "a.tool", "w.terminal", "setup.pkg", "setup.mpkg", ".command"}) {
    Check(OpensAsProgram(name, false, false), std::string("a file the system runs by its name: ") + name);
  }
  // Location files point the system at something else, and these scripts are run by an interpreter or a launcher when they are opened.
  for (const char* name : {"n.webloc", "n.fileloc", "n.inetloc", "a.jar", "a.desktop", "a.py", "a.sh", "a.zsh", "a.bash", "a.pl", "a.rb", "a.applescript", "a.scpt",
                           "a.workflow", "a.action"}) {
    Check(OpensAsProgram(name, false, false), std::string("a launcher or a script: ") + name);
    std::string upper = name;
    for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    Check(OpensAsProgram(upper, false, false), "whatever the case: " + upper);
  }
  for (const char* name : {"Flow.workflow", "Do.Action"}) Check(OpensAsProgram(name, /*folder=*/true, false), std::string("a bundle the system installs or runs: ") + name);
  for (const char* name : {"notes.py", "scripts.sh", "site.webloc", "a.jar"}) Check(!OpensAsProgram(name, /*folder=*/true, false), std::string("a folder with a script's ending: ") + name);
  for (const char* name : {"notes.txt", "command", "a.commands", "tool", "a.app", "py", "a.pyc.txt", "a.shx", "a.pkg.txt", ""}) Check(!OpensAsProgram(name, false, false), std::string("a document: ") + name);
}

// What an `open` path may start, once it counts as a program: a run's ownership rules, without the ones about executing it.
void Opened() {
  HookFileFacts facts = Good();
  facts.mode = 0644;
  facts.head = "text";
  CheckEq(OpenedProgramSkipReason(facts, 501), "", "a file you own needs no execute bit and no first bytes");
  facts.owner = 0;
  CheckEq(OpenedProgramSkipReason(facts, 501), "", "root may own it");
  facts.owner = 502;
  CheckEq(OpenedProgramSkipReason(facts, 501), "it is not owned by you", "another user's file");
  facts.link = true;
  CheckEq(OpenedProgramSkipReason(facts, 501), "it is a link to a file that belongs to another user", "a link to another user's file");
  facts = Good();
  facts.mode = 0664;
  CheckEq(OpenedProgramSkipReason(facts, 501), "others can write to it (chmod go-w)", "the group can write it");
  facts.mode = 0646;
  CheckEq(OpenedProgramSkipReason(facts, 501), "others can write to it (chmod go-w)", "anyone can write it");
  facts = Good();
  facts.acl_writable = true;
  CheckEq(OpenedProgramSkipReason(facts, 501), "an access list lets others write to it (ls -le)", "an access list");
  facts = Good();
  facts.folders = {{.path = "/shared", .owner = 501, .mode = 0777}};
  CheckEq(OpenedProgramSkipReason(facts, 501), "others can write to the folder /shared (chmod go-w)", "your own file in a folder others can write");
  facts.folders = {{.path = "/theirs", .owner = 502, .mode = 0755}};
  CheckEq(OpenedProgramSkipReason(facts, 501), "the folder /theirs belongs to another user", "a folder of another user");
  facts = Good();
  facts.readable = false;
  CheckEq(OpenedProgramSkipReason(facts, 501), "it can't be read", "a file that cannot be read");
  // A bundle is a folder, and nothing opens it to read it.
  facts.type = HookFileType::kFolder;
  CheckEq(OpenedProgramSkipReason(facts, 501), "", "an app is a folder");
  facts.mode = 0775;
  CheckEq(OpenedProgramSkipReason(facts, 501), "others can write to it (chmod go-w)", "a bundle others can write");
  facts.type = HookFileType::kOther;
  CheckEq(OpenedProgramSkipReason(facts, 501), "it is not a regular file", "a pipe");
  facts.type = HookFileType::kBrokenLink;
  CheckEq(OpenedProgramSkipReason(facts, 501), "it is a link to nothing", "a broken link");
  facts.type = HookFileType::kUnreadable;
  CheckEq(OpenedProgramSkipReason(facts, 501), "it cannot be looked at", "what cannot be looked at");
}

int main() {
  Skip();
  Opened();
  Declaring();
  StartAndLimits();
  OpenPaths();
  std::printf("program rules: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
