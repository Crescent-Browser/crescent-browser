// Copyright 2026 Crescent Authors. MIT License.
// Tests for program_rules.h. Nothing is started.
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

#include "native/core/config/hooks.h"
#include "native/core/config/program_rules.h"

using crescent::config::DeclaringFileRefusal;
using crescent::config::AppFolders;
using crescent::config::OpenedPath;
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

// A path with no link on it, outside every app folder.
std::string Skipped(const HookFileFacts& facts) {
  OpenedPath opened;
  opened.written = opened.real = "/f/thing.app";
  opened.file = facts;
  return OpenedProgramSkipReason(opened, 501, "/home/me");
}

// What an `open` path may start, once it counts as a program: a run's ownership rules, without the ones about executing it.
void Opened() {
  HookFileFacts facts = Good();
  facts.mode = 0644;
  facts.head = "text";
  CheckEq(Skipped(facts), "", "a file you own needs no execute bit and no first bytes");
  facts.owner = 0;
  CheckEq(Skipped(facts), "", "root may own it");
  facts.owner = 502;
  CheckEq(Skipped(facts), "it is not owned by you", "another user's file");
  facts.link = true;
  CheckEq(Skipped(facts), "it is a link to a file that belongs to another user", "a link to another user's file");
  facts = Good();
  facts.mode = 0664;
  CheckEq(Skipped(facts), "others can write to it (chmod go-w)", "the group can write it");
  facts.mode = 0646;
  CheckEq(Skipped(facts), "others can write to it (chmod go-w)", "anyone can write it");
  facts = Good();
  facts.acl_writable = true;
  CheckEq(Skipped(facts), "an access list lets others write to it (ls -le)", "an access list");
  facts = Good();
  facts.folders = {{.path = "/shared", .owner = 501, .mode = 0777}};
  CheckEq(Skipped(facts), "others can write to the folder /shared (chmod go-w)", "your own file in a folder others can write");
  facts.folders = {{.path = "/theirs", .owner = 502, .mode = 0755}};
  CheckEq(Skipped(facts), "the folder /theirs belongs to another user", "a folder of another user");
  facts = Good();
  facts.readable = false;
  CheckEq(Skipped(facts), "it can't be read", "a file that cannot be read");
  // A bundle is a folder, and nothing opens it to read it.
  facts.type = HookFileType::kFolder;
  CheckEq(Skipped(facts), "", "an app is a folder");
  facts.mode = 0775;
  CheckEq(Skipped(facts), "others can write to it (chmod go-w)", "a bundle others can write");
  facts.type = HookFileType::kOther;
  CheckEq(Skipped(facts), "it is not a regular file", "a pipe");
  facts.type = HookFileType::kBrokenLink;
  CheckEq(Skipped(facts), "it is a link to nothing", "a broken link");
  facts.type = HookFileType::kUnreadable;
  CheckEq(Skipped(facts), "it cannot be looked at", "what cannot be looked at");
}

// The folders above `path` as a Mac has them, the nearest first: /Applications is the admin group's, and Cryptexes can be written by anyone.
std::vector<HookFolderFacts> FoldersAbove(std::string path) {
  std::vector<HookFolderFacts> folders;
  while (path.size() > 1) {
    const size_t slash = path.rfind('/');
    path = slash == 0 ? "/" : path.substr(0, slash);
    uint32_t mode = 0755;
    if (path == "/Applications") mode = 0775;
    if (path == "/System/Volumes/Preboot/Cryptexes") mode = 0777;
    folders.push_back(Folder(0, mode, false, path));
  }
  return folders;
}

// An app bundle root owns, with no link on the way.
OpenedPath App(const std::string& path) {
  OpenedPath opened;
  opened.written = opened.real = path;
  opened.file.type = HookFileType::kFolder;
  opened.file.owner = 0;
  opened.file.mode = 0755;
  opened.file.folders = FoldersAbove(path);
  return opened;
}

std::string Why(const OpenedPath& opened, const std::string& home = "/home/me") { return OpenedProgramSkipReason(opened, 501, home); }

// `opened` with the folder `path` changed, wherever it stands in either chain.
OpenedPath With(OpenedPath opened, const std::string& path, uint32_t owner, uint32_t mode, bool acl = false) {
  bool found = false;
  for (auto* chain : {&opened.file.folders, &opened.written_folders}) {
    for (HookFolderFacts& folder : *chain) {
      if (folder.path != path) continue;
      folder = Folder(owner, mode, acl, path);
      found = true;
    }
  }
  Check(found, "the test changes a folder that is in the chain: " + path);
  return opened;
}

void AppBundles() {
  const std::vector<std::string> folders = {"/Applications", "/System/Applications", "/System/Volumes/Preboot/Cryptexes/App/System/Applications", "/home/me/Applications"};
  Check(AppFolders("/home/me") == folders && AppFolders("/home/me/") == folders, "the system's app folders, and ~/Applications");
  Check(AppFolders("").size() == 3 && AppFolders("/").size() == 3 && AppFolders("me").size() == 3, "with no home there is no ~/Applications");

  // In each app folder, the folders above the bundle are not looked at, whoever owns them and whoever can write them.
  for (const std::string& folder : folders) {
    OpenedPath opened = App(folder + "/Tool.app");
    for (HookFolderFacts& above : opened.file.folders) above = Folder(502, 0777, true, above.path);
    CheckEq(Why(opened), "", "an app in " + folder);
  }
  CheckEq(Why(App("/Applications/Tool.APP")), "", "the ending in any case");
  CheckEq(Why(App("/home/me/Applications/Tool.app"), ""), "", "a sound chain needs no home");
  CheckEq(Why(With(App("/home/me/Applications/Tool.app"), "/home/me/Applications", 501, 0775), ""), "others can write to the folder /home/me/Applications (chmod go-w)",
          "with no home, ~/Applications is a folder like any other");

  // The bundle itself keeps every rule.
  OpenedPath opened = App("/Applications/Tool.app");
  opened.file.owner = 501;
  CheckEq(Why(opened), "", "your own app");
  opened.file.owner = 502;
  CheckEq(Why(opened), "it is not owned by you", "an app another user owns");
  opened = App("/Applications/Tool.app");
  opened.file.mode = 0775;
  CheckEq(Why(opened), "others can write to it (chmod go-w)", "a group-writable bundle");
  opened.file.mode = 01757;
  CheckEq(Why(opened), "others can write to it (chmod go-w)", "a bundle anyone can write, sticky or not");
  opened = App("/Applications/Tool.app");
  opened.file.acl_writable = true;
  CheckEq(Why(opened), "an access list lets others write to it (ls -le)", "an access list on the bundle");

  // Folders between the app folder and the bundle are held to the bundle's rules.
  opened = App("/Applications/Utilities/Tool.app");
  CheckEq(Why(opened), "", "an app in /Applications/Utilities");
  const std::string utilities = "/Applications/Utilities";
  CheckEq(Why(With(opened, utilities, 0, 0775)), "others can write to the folder /Applications/Utilities (chmod go-w)", "a group-writable folder between");
  CheckEq(Why(With(opened, utilities, 502, 0755)), "the folder /Applications/Utilities belongs to another user", "another user's folder between");
  CheckEq(Why(With(opened, utilities, 0, 0755, true)), "an access list lets others write to the folder /Applications/Utilities (ls -lde)", "an access list between");
  CheckEq(Why(With(opened, utilities, 0, 01777)), "others can write to the folder /Applications/Utilities (chmod go-w)", "a sticky bit does not excuse a folder between");
  CheckEq(Why(With(App("/Applications/A/B/Tool.app"), "/Applications/A", 0, 0775)), "others can write to the folder /Applications/A (chmod go-w)", "every folder between");

  // Only an app bundle has this: a script, a program or a launcher inside an app folder keeps the whole chain.
  const std::string by_applications = "others can write to the folder /Applications (chmod go-w)";
  for (const char* name : {"/Applications/run.command", "/Applications/tool", "/Applications/n.webloc", "/Applications/Tool.app", "/Applications/Tool.app/Contents/MacOS/tool"}) {
    opened = App(name);
    opened.file.type = HookFileType::kRegular;
    CheckEq(Why(opened), by_applications, std::string("a file, not a bundle: ") + name);
  }
  for (const char* name : {"/Applications/setup.pkg", "/Applications/Flow.workflow", "/Applications/Do.action", "/Applications/Tool.app.pkg"}) {
    CheckEq(Why(App(name)), by_applications, std::string("another bundle: ") + name);
  }

  // A folder that only looks like an app folder is not one.
  CheckEq(Why(With(App("/Applications2/Tool.app"), "/Applications2", 0, 0775)), "others can write to the folder /Applications2 (chmod go-w)", "/Applications2");
  opened = With(App("/tmp/Applications/Tool.app"), "/tmp", 0, 01777);
  CheckEq(Why(With(opened, "/tmp/Applications", 501, 0775)), "others can write to the folder /tmp/Applications (chmod go-w)", "/tmp/Applications");
  CheckEq(Why(With(App("/home/other/Applications/Tool.app"), "/home/other/Applications", 501, 0775)), "others can write to the folder /home/other/Applications (chmod go-w)",
          "another home's Applications");

  // Safari: a link in /Applications to a folder under one anyone can write. Neither chain counts above its app folder.
  opened = App("/System/Volumes/Preboot/Cryptexes/App/System/Applications/Safari.app");
  opened.written = "/Applications/Safari.app";
  opened.written_folders = FoldersAbove(opened.written);
  CheckEq(Why(opened), "", "Safari");
  // A link from a folder of your own to an app is as good as its folders, and one from a folder others can write is not.
  opened = App("/Applications/Tool.app");
  opened.written = "/home/me/bin/Tool.app";
  opened.written_folders = FoldersAbove(opened.written);
  CheckEq(Why(opened), "", "a link from your own folder");
  CheckEq(Why(With(opened, "/home/me/bin", 501, 0777)), "others can write to the folder /home/me/bin (chmod go-w)", "a link from a folder others can write");
  // A link under an app folder that goes through a folder inside it: that folder is held to the bundle's rules.
  opened.written = "/Applications/Links/Tool.app";
  opened.written_folders = FoldersAbove(opened.written);
  CheckEq(Why(With(opened, "/Applications/Links", 0, 01777)), "others can write to the folder /Applications/Links (chmod go-w)", "a link in a folder between");
  // A link under an app folder to a folder whose path only begins like it: that one is checked.
  opened = App("/home/me/Applications/Links/Tool.app");
  opened.written_folders = FoldersAbove(opened.written);
  opened.written_folders.push_back(Folder(501, 0777, false, "/home/me/App"));
  CheckEq(Why(opened), "others can write to the folder /home/me/App (chmod go-w)", "a folder is above an app folder only by whole names");
  // A link out of the app folders is an app like any other.
  opened = App("/opt/Tool.app");
  opened.written = "/Applications/Tool.app";
  opened.written_folders = FoldersAbove(opened.written);
  CheckEq(Why(opened), by_applications, "a link in /Applications to an app that is elsewhere");
}

int main() {
  Skip();
  Opened();
  AppBundles();
  Declaring();
  StartAndLimits();
  OpenPaths();
  std::printf("program rules: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
