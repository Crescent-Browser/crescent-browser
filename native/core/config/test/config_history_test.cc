// Copyright 2026 Crescent Authors. MIT License.
// Tests for the history of the config folder (v0.2 step 8, row 8.8): what is looked at, what is kept and held, a secret that leaves nothing, also in a name, the index and every way it
// can be wrong, a stop and a failure at every call of the file layer, pruning, reading while another process records, and forgetting. Real files, in a temporary folder.
#include "native/core/config/config_history.h"

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "native/core/config/migrations.h"
#include "native/core/config/secret_scan.h"
#include "native/core/config/test/config_history_testing.h"
#include "native/core/fs/fs.h"

using namespace history_test;

namespace {

// ---- The look ----

void TestLook() {
  const Place place;
  const std::map<std::string, std::string> kept = {
      {"settings.toml", "a = 1\n"}, {"commands.jsonc", "{}"}, {"keybindings.toml", ""}, {"local/paths.toml", "x = 1\n"}, {"local/menus.toml", "y = 1\n"},
      {"themes/harbor/crescent.toml", "z = 1\n"}, {"themes/harbor/deep/er/a.css", "a{}"}, {"themed/kitty.conf", "k"}, {"themed/sub/out/x", "not the out folder"}, {"modes/focus.toml", "t = 1\n"},
      {"pages/morning/page.toml", "v = 1\n"}, {"superboosts/mail/script.js", "1;"}, {"hooks/theme-changed", "#!/bin/sh\n"}, {"hooks/theme-changed.d/one", "#!/bin/sh\n"}, {"scripts/a b", "x"},
      {"themes/my.bakery.css", "b{}"}};
  for (const auto& [path, text] : kept) place.Put(path, text);
  for (const char* path : {"notes.txt", "settings.toml.bak", "settings.toml.bak.1790000000", "config-backups/settings.toml/x/settings.toml", "theme-backups/a/b/c", "themed/out/kitty.conf",
                           ".sync-marker", "themes/.hidden/a", "themes/a/.b", "themes/a/x.toml.bak", "themes/a/x.toml.bak.17-1", "local/settings.toml.bak", "local/other.toml", "local/themed.toml",
                           "themes.toml", "other/settings.toml", "mods/loose.txt", "mods/.hidden/a"}) {
    place.Put(path, "no");
  }
  place.Put("themes/pic.png", std::string("\x89PNG\r\n\x1a\n\0\0", 10));
  place.Put("themes/utf16.toml", std::string("t\0o\0k\0", 6));  // valid UTF-8, with NULs
  place.Put("themes/secret.toml", SecretText());
  place.Put("themes/most.css", std::string(kMaxHistoryFileBytes, 'a'));
  place.Put("themes/more.css", std::string(kMaxHistoryFileBytes + 1, 'a'));
  place.Put("mods/example.tidy/manifest.json", "{}");
  place.Put("outside", "outside");
  Check(symlink((place.config + "/outside").c_str(), (place.config + "/links.toml").c_str()) == 0, "a link");
  Check(symlink(place.root.c_str(), (place.config + "/themes/away").c_str()) == 0, "a link to a folder");
  Check(symlink("/nowhere/at/all", (place.config + "/themes/dangling").c_str()) == 0, "a link to nowhere");
  Check(link((place.config + "/outside").c_str(), (place.config + "/themes/second").c_str()) == 0, "a second name");
  Check(mkfifo((place.config + "/themes/pipe").c_str(), 0600) == 0, "a pipe");
  Check(mkdir((place.config + "/menus.toml").c_str(), 0755) == 0, "a folder with the name of a file");
  Write(place.config + "/themes/line\nbreak", "x");

  const std::map<std::string, std::string> before = Tree(place.data);
  const HistoryLook look = LookAtConfigFolder(place.config);
  Check(look.folder == HistoryLook::Folder::kThere, "look: the folder is there");
  std::map<std::string, std::string> want;
  for (const auto& [path, text] : kept) want[path] = "kept";
  want["themes/most.css"] = "kept";
  for (const char* path : {"themes/pic.png", "themes/utf16.toml"}) want[path] = "held:it is not a text";
  want["themes/secret.toml"] = "held:it looks like it holds a secret";
  want["themes/more.css"] = "held:it is too large, alone or together with the other files";
  for (const char* path : {"links.toml", "themes/away", "themes/dangling", "themes/second", "themes/pipe", "menus.toml"}) want[path] = std::string("held:") + HistoryHeldText(HistoryHeld::kLink);
  want["mods/example.tidy"] = "mod";
  std::string wanted;
  for (const auto& [path, shown] : want) wanted += path + "=" + shown + ";";
  Equal(ShowState(look.files), wanted, "look: every file, and what it is");
  for (const auto& [path, text] : kept) Check(look.files.at(path).id == Hash(text), "look: the hash of " + path);
  for (const auto& [path, version] : look.files) Check(version.kind != HistoryVersion::Kind::kHeld || version.id.empty(), "look: a held file has no hash: " + path);
  Check(look.unknown.size() == 1 && Has(look.unknown.begin()->first, "line"), "look: a name that cannot be kept is named");
  Check(Tree(place.data) == before, "look: nothing is written");

  for (const auto& [path, text] : kept) Check(IsHistoryPath(path), "IsHistoryPath: " + path);
  for (const char* path : {"", "/etc/passwd", "../settings.toml", "themes/../../x", "themes//a", "themes/", "themes", "local", "local/other.toml", "local/themed.toml", "local/a/settings.toml", "notes.txt",
                           "settings.toml.bak", "themes/.a", "themes/a.bak", "themes/a.bak.12", "themed/out/x", "mods/example.tidy", "mods/a/b", "config-backups/a", "themes/a\nb", "themes/\xff", "./settings.toml",
                           ".sync-marker", "local/local/paths.toml"}) {
    Check(!IsHistoryPath(path), std::string("IsHistoryPath refuses ") + path);
  }
  Check(!IsHistoryPath("themes/" + std::string(kMaxHistoryPathBytes, 'a')), "IsHistoryPath refuses a long path");

  // The config folder itself may be a link; local/ and the others may not.
  const Place linked;
  Run("rmdir '" + linked.config + "'");
  Check(symlink(place.config.c_str(), linked.config.c_str()) == 0, "the config folder is a link");
  Check(ShowState(LookAtConfigFolder(linked.config).files) == wanted, "look: a linked config folder is read");
  const Place parts;
  parts.Put("elsewhere/paths.toml", "x");
  Check(symlink("elsewhere", (parts.config + "/local").c_str()) == 0, "a linked local/");
  parts.Put("hooks", "a file");
  Equal(ShowState(LookAtConfigFolder(parts.config).files), std::string("hooks=held:") + HistoryHeldText(HistoryHeld::kLink) + ";local=held:" + HistoryHeldText(HistoryHeld::kLink) + ";",
        "look: a linked folder and a file in its place are named and not entered");
  Check(LookAtConfigFolder(parts.root + "/none").folder == HistoryLook::Folder::kMissing, "look: a folder that is not there");
  Check(LookAtConfigFolder(parts.config + "/hooks").folder == HistoryLook::Folder::kFailed, "look: a file is no folder");

  // The bounds.
  const Place many;
  for (int i = 0; i < 6; ++i) many.Put("themes/t" + std::to_string(i), std::string(10, 'a'));
  many.Put("settings.toml", "s");
  many.Put("hooks/h", "h");
  HistoryLimits limits;
  limits.files = 4;
  HistoryLook few = LookAtConfigFolder(many.config, limits);
  Equal(ShowState(few.files), "hooks/h=kept;settings.toml=kept;themes/t0=kept;themes/t1=kept;", "bounds: the first files, the settings and hooks before the themes");
  Check(few.unknown.size() == 4 && few.WhyUnknown("themes/t5") != nullptr && few.WhyUnknown("themes/t0") == nullptr, "bounds: the others are not known");
  limits = HistoryLimits();
  limits.entries = 5;
  few = LookAtConfigFolder(many.config, limits);
  Check(few.WhyUnknown("themes/t0") != nullptr && few.WhyUnknown("themes") != nullptr && few.WhyUnknown("themesx") == nullptr && few.files.size() == 2, "bounds: a folder with too many names is not known at all");
  limits = HistoryLimits();
  limits.look_bytes = 25;
  few = LookAtConfigFolder(many.config, limits);
  Equal(ShowState(few.files), "hooks/h=kept;settings.toml=kept;themes/t0=kept;themes/t1=kept;themes/t2=held:it is too large, alone or together with the other files;themes/t3=held:it is too large, alone or together with the other files;themes/t4=held:it is too large, alone or together with the other files;themes/t5=held:it is too large, alone or together with the other files;",
        "bounds: the bytes of one look");
  std::string deep = "themes";
  for (int i = 0; i < 20; ++i) deep += "/d";
  many.Put(deep + "/x", "x");
  few = LookAtConfigFolder(many.config);
  Check(few.WhyUnknown(deep + "/x") != nullptr && !few.files.contains(deep + "/x"), "bounds: a folder that is too deep is not known");

  // An error is not "gone".
  for (const auto& [op, path] : std::vector<std::pair<std::string, std::string>>{{"open", "/settings.toml"}, {"lstat", "/settings.toml"}, {"read", "/settings.toml"}, {"opendir", "/hooks"}, {"open", "/hooks"}, {"readdir", "/hooks"}}) {
    const fs::FaultHook hook = [&, op = op, path = path](const std::string& call, const std::string& at) { return call == op && at == many.config + path ? EIO : 0; };
    const fs::ScopedFaults faults(&hook);
    const HistoryLook look2 = LookAtConfigFolder(many.config);
    Check(look2.WhyUnknown(path.substr(1)) != nullptr && !look2.files.contains(path.substr(1)), "look: " + op + " " + path + " failed, so nothing is known");
  }
}

// ---- Recording ----

void TestRecord() {
  const Place place;
  place.Put("settings.toml", "one");
  place.Put("themes/a/crescent.toml", "a1");
  HistoryRecorder recorder(place.data, place.config);
  Check(ReadHistory(place.data).status == HistoryRead::Status::kNone, "record: nothing yet");
  HistoryRecorded done = recorder.Record(HistoryMoment::kStart, Now());
  Check(done.recorded && done.new_base && done.changes.empty() && done.damaged.empty() && done.not_looked_at == 0, "record: the first time makes a base: " + done.why);
  CheckWhole(place, "record: the base");
  HistoryRead read = ReadHistory(place.data);
  Check(read.index.lines().size() == 1 && read.index.lines()[0].base && read.index.folder() == place.config && read.index.last_n() == 1, "record: one line, a base with the folder's path");
  Equal(Read(place.index),
        "{\"at\":" + std::to_string(Now()) + ",\"files\":[{\"after\":\"" + Hash("one") + "\",\"path\":\"settings.toml\"},{\"after\":\"" + Hash("a1") + "\",\"path\":\"themes/a/crescent.toml\"}],\"folder\":\"" + place.config +
            "\",\"n\":1,\"source\":\"base\",\"v\":1}\n",
        "record: the bytes of a base");
  const std::string base = Read(place.index);

  done = recorder.Record(HistoryMoment::kReload, Now() + 1);
  Check(done.recorded && !done.new_base && done.changes.empty() && Read(place.index) == base, "record: nothing changed, nothing is written");

  place.Put("settings.toml", "two");
  done = recorder.Record(HistoryMoment::kReload, Now() + 2);
  Check(done.changes == std::vector<uint64_t>({2}), "record: a change is number 2");
  Equal(Read(place.index),
        base + "{\"at\":" + std::to_string(Now() + 2) + ",\"files\":[{\"after\":\"" + Hash("two") + "\",\"before\":\"" + Hash("one") + "\",\"path\":\"settings.toml\"}],\"n\":2,\"source\":\"edit\",\"v\":1}\n",
        "record: a line is added, and those before it are as they were");

  // Added, removed, and three sources in one look.
  recorder.NoteWrite("settings.toml", "three", HistorySource::kSettings);
  recorder.NoteWrite("superboosts/mail/boost.toml", "v = 1\n", HistorySource::kApproval);
  recorder.NoteWrite("superboosts/mail/script.js", "1;", HistorySource::kApproval);
  recorder.NoteWrite("themes/a/crescent.toml", std::nullopt, HistorySource::kSync);
  place.Put("settings.toml", "three");
  place.Put("superboosts/mail/boost.toml", "v = 1\n");
  place.Put("superboosts/mail/script.js", "1;");
  place.Put("hooks/x", "#!/bin/sh\n");
  place.Drop("themes/a");
  done = recorder.Record(HistoryMoment::kReload, Now() + 4);
  read = ReadHistory(place.data);
  Check(done.changes == std::vector<uint64_t>({3, 4, 5, 6}), "sources: one change for each");
  Equal(ShowLine(read.index.Change(3)), "edit hooks/x:-/kept", "sources: what nobody named is a file edit");
  Equal(ShowLine(read.index.Change(4)), "settings settings.toml:kept/kept", "sources: Settings");
  Equal(ShowLine(read.index.Change(5)), "sync themes/a/crescent.toml:kept/-", "sources: a removal");
  Equal(ShowLine(read.index.Change(6)), "approval superboosts/mail/boost.toml:-/kept superboosts/mail/script.js:-/kept", "sources: two files");
  Check(read.index.Change(1) == nullptr && read.index.Change(7) == nullptr, "a base is no change");

  place.Put("settings.toml", "ten");
  recorder.Record(HistoryMoment::kReload, Now() + 5);
  read = ReadHistory(place.data);

  // Another recorder goes on where this one stopped.
  place.Put("rules.toml", "r1");
  HistoryRecorder second(place.data, place.config);
  done = second.Record(HistoryMoment::kStart, Now() + 1000);
  Check(done.changes == std::vector<uint64_t>({8}) && !done.new_base, "restart: the numbers go on");
  place.Put("rules.toml", "r2");
  Check(second.Record(HistoryMoment::kAfterMigrations, Now() + 1001).changes == std::vector<uint64_t>({9}), "restart: the migrations");
  read = ReadHistory(place.data);
  Equal(ShowLine(read.index.Change(8)) + "|" + ShowLine(read.index.Change(9)), "closed rules.toml:-/kept|update rules.toml:kept/kept", "restart: what differs is while closed, and then the update's");
  // The first one sees that the index is another now.
  place.Put("rules.toml", "r3");
  Check(recorder.Record(HistoryMoment::kReload, Now() + 1002).changes == std::vector<uint64_t>({10}), "restart: a recorder reads an index that it did not write");
  CheckWhole(place, "restart");

  // The migrations ran before the first look: what they read counts for the start, and what is there now is a change of its own. Of a file without one the text of now counts.
  for (const bool fresh : {false, true}) {
    const Place late;
    late.Put("rules.toml", "r1");
    late.Put("menus.toml", "m1");
    late.Put("links.toml", "l1");
    if (!fresh) HistoryRecorder(late.data, late.config).Record(HistoryMoment::kStart, Now());
    // While Crescent was closed two files were edited, and then a migration changed one of these, and one that was not.
    late.Put("rules.toml", "r3");
    late.Put("menus.toml", "m2");
    late.Put("links.toml", "l2");
    HistoryRecorder start(late.data, late.config);
    const HistoryTexts were = {{"rules.toml", "r2"}, {"links.toml", "l1"}, {"notes.txt", "no file of the history"}};
    Check(start.Record(HistoryMoment::kStart, Now() + 1, were).recorded, "migrated: recorded as it was");
    Check(!There(late.store + "/objects/" + Hash("r3")) && !There(late.store + "/objects/" + Hash("l2")), "migrated: no version is kept that nothing names yet");
    start.NoteWrite("rules.toml", std::string("r3"), HistorySource::kUpdate);
    start.NoteWrite("links.toml", std::string("l2"), HistorySource::kUpdate);
    Check(start.Record(HistoryMoment::kReload, Now() + 1).recorded, "migrated: and as it is");
    const HistoryRead then = ReadHistory(late.data);
    std::string lines;
    for (const HistoryLine& line : then.index.lines()) lines += ShowLine(&line) + "|";
    const std::string base = "base links.toml:-/kept menus.toml:-/kept rules.toml:-/kept|", update = "update links.toml:kept/kept rules.toml:kept/kept|";
    Equal(lines, fresh ? base + update : base + "closed menus.toml:kept/kept rules.toml:kept/kept|" + update, "migrated: the changes and who made them");
    const uint64_t last = then.index.last_n();
    Check(Texts(late, *then.index.StateAfter(last - 1)) == std::map<std::string, std::string>({{"links.toml", "l1"}, {"menus.toml", "m2"}, {"rules.toml", "r2"}}), "migrated: the state before the update");
    Check(*then.index.StateAfter(last) == LookAtConfigFolder(late.config).files, "migrated: the last is the folder as it is");
    CheckWhole(late, "migrated");
  }

  // The state after each number.
  read = ReadHistory(place.data);
  Check(Texts(place, *read.index.StateAfter(1)) == std::map<std::string, std::string>({{"settings.toml", "one"}, {"themes/a/crescent.toml", "a1"}}), "state: after the base");
  Check(Texts(place, *read.index.StateAfter(3))["settings.toml"] == "two" && Texts(place, *read.index.StateAfter(4))["settings.toml"] == "three", "state: at a change");
  Check(*read.index.StateAfter(10) == LookAtConfigFolder(place.config).files, "state: the last is the folder as it is");
  Check(!read.index.StateAfter(11) && !read.index.StateAfter(0), "state: a number that is not there");

  // A file that is as it was is not read again; one with the same size and another text is.
  int opened = 0;
  const fs::FaultHook count = [&](const std::string& op, const std::string& path) {
    if (op == "read" && path.starts_with(place.config)) ++opened;
    return Quick(op);
  };
  {
    const fs::ScopedFaults faults(&count);
    recorder.Record(HistoryMoment::kReload, Now() + 1003);
    Check(opened == 0, "cache: nothing is read again: " + std::to_string(opened));
    place.Put("rules.toml", "r4");
    Check(recorder.Record(HistoryMoment::kReload, Now() + 1004).changes.size() == 1 && opened == 2, "cache: only the file that changed is read: " + std::to_string(opened));
    opened = 0;
    recorder.Record(HistoryMoment::kReload, static_cast<int64_t>(time(nullptr)));
    Check(opened > 0, "cache: a file that changed just now is read again");
  }

  // Another config folder is a new base, and going back is one too.
  const Place other;
  other.Put("settings.toml", "other");
  HistoryRecorder elsewhere(place.data, other.config);
  done = elsewhere.Record(HistoryMoment::kStart, Now() + 2000);
  read = ReadHistory(place.data);
  Check(done.new_base && read.index.folder() == other.config && read.index.lines().back().base, "another folder: a new base");
  Check(!read.index.InNewestFolder(10) && read.index.Change(10) != nullptr, "another folder: the changes of the first are still listed, and not its own");
  other.Put("settings.toml", "other 2");
  elsewhere.Record(HistoryMoment::kReload, Now() + 2001);
  read = ReadHistory(place.data);
  Check(read.index.InNewestFolder(read.index.last_n()), "another folder: its own changes");
  CheckWhole(place, "another folder");

  // A folder that is not there, or is empty.
  const Place gone;
  Run("rmdir '" + gone.config + "'");
  HistoryRecorder away(gone.data, gone.config);
  done = away.Record(HistoryMoment::kStart, Now());
  Check(done.recorded && !done.new_base && !There(gone.store), "no config folder: nothing is made");
  MakeDirs(gone.config);
  Check(away.Record(HistoryMoment::kReload, Now()).new_base, "no config folder: the base is made when it is there");
  gone.Put("settings.toml", "x");
  Check(away.Record(HistoryMoment::kReload, Now()).changes.size() == 1, "an empty folder has a base too");
  Run("mv '" + gone.config + "' '" + gone.config + "2'");
  const std::string kept = Read(gone.index);
  Check(away.Record(HistoryMoment::kReload, Now()).recorded && Read(gone.index) == kept, "the folder is away: nothing is said to be removed");

  // A mod is named when something in it changed.
  const Place mods;
  mods.Put("mods/example.tidy/manifest.json", "{}");
  HistoryRecorder modder(mods.data, mods.config);
  modder.Record(HistoryMoment::kStart, Now());
  mods.Put("mods/example.tidy/manifest.json", "{ }");
  modder.Record(HistoryMoment::kReload, Now());
  read = ReadHistory(mods.data);
  Equal(ShowLine(read.index.Change(2)), "edit mods/example.tidy:mod/mod", "a mod that changed is named");
  Check(!Has(Read(mods.index), "manifest") && fs::ListEntries(mods.store + "/objects").names.empty(), "and none of its files is kept");
}

// What cannot be looked at keeps its last version.
void TestUnknown() {
  const Place place;
  place.Put("settings.toml", "s");
  place.Put("hooks/a", "a");
  place.Put("hooks/b", "b");
  place.Put("mods/example.tidy/manifest.json", "{}");
  HistoryRecorder recorder(place.data, place.config);
  recorder.Record(HistoryMoment::kStart, Now());
  const std::string before = Read(place.index);
  for (const auto& [op, path] : std::vector<std::pair<std::string, std::string>>{{"lstat", "/settings.toml"}, {"opendir", "/hooks"}, {"open", "/hooks"}, {"readdir", "/hooks"}, {"lstat", "/hooks/a"},
                                                                          {"lstat", "/mods/example.tidy"}, {"open", "/mods/example.tidy"}, {"access", "/mods/example.tidy"}}) {
    const fs::FaultHook hook = [&, op = op, path = path](const std::string& call, const std::string& at) { return call == op && at == place.config + path ? EACCES : Quick(call); };
    const fs::ScopedFaults faults(&hook);
    const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now());
    Check(done.recorded && done.changes.empty() && done.not_looked_at == 1 && done.not_looked_at_lines.size() == 1 && Has(done.not_looked_at_lines[0], path.substr(1) + ": "), "unknown: " + op + " " + path);
    Check(Read(place.index) == before, "unknown: nothing is said to be gone: " + op + " " + path);
  }
  // A part of a mod: what is behind it may be as it was, so the mod is not said to have changed.
  place.Put("mods/example.tidy/assets/a.png", "a");
  recorder.Record(HistoryMoment::kReload, Now());
  const std::string with_assets = Read(place.index);
  Check(with_assets != before, "unknown: a new file in a mod is a change");
  for (const auto& [op, path] : std::vector<std::pair<std::string, std::string>>{{"open", "/assets"}, {"opendir", "/assets"}, {"readdir", "/assets"}, {"lstat", "/assets"}, {"lstat", "/assets/a.png"}, {"opendir", ""}}) {
    const fs::FaultHook hook = [&, op = op, path = path](const std::string& call, const std::string& at) { return call == op && at == place.config + "/mods/example.tidy" + path ? EACCES : Quick(call); };
    const fs::ScopedFaults faults(&hook);
    const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now());
    Check(done.recorded && done.changes.empty() && done.not_looked_at_lines.size() == 1 && Has(done.not_looked_at_lines[0], "mods/example.tidy: ") && Has(done.not_looked_at_lines[0], path.empty() ? "something in it" : path.substr(1)) &&
              Read(place.index) == with_assets,
          "unknown: a part of a mod: " + op + " " + path);
    recorder.NoteMod("example.tidy", HistorySource::kApproval);  // no note, for nothing is known
  }
  Check(recorder.Record(HistoryMoment::kReload, Now()).changes.empty(), "unknown: and when it can be looked at again it is as it was");
  // A file that is saved while it is read.
  place.Put("settings.toml", "s2");
  bool done_once = false;
  const fs::FaultHook grow = [&](const std::string& op, const std::string& path) {
    if (op == "read" && path == place.config + "/settings.toml" && !done_once) {
      done_once = true;
      Write(path, "s3 and more");
    }
    return Quick(op);
  };
  {
    const fs::ScopedFaults faults(&grow);
    const HistoryRecorded whole = recorder.Record(HistoryMoment::kReload, Now());
    Check(done_once && whole.recorded && whole.changes.size() == 1 && whole.not_looked_at == 0, "a file that changes while it is read is read again");
  }
  Check(ReadHistory(place.data).index.lines().back().files[0].after.id == Hash("s3 and more"), "and is recorded whole");
  Check(recorder.Record(HistoryMoment::kReload, Now()).changes.empty(), "once");
}

// ---- Secrets ----

void TestSecret() {
  Check(!LooksLikeSecret(SecretText()).empty(), "the text of the test looks like a secret");
  const Place place;
  // Looked for at every call of the file layer, so in the temporary files too.
  int looks = 0;
  const auto clean = [&](const std::string& when) {
    for (const auto& [path, bytes] : Tree(place.data)) {
      if (Has(bytes, Token()) || Has(bytes, Hash(SecretText())) || Has(path, Hash(SecretText())) || Has(bytes, Hash(Token()))) {
        Check(false, "secret: something of it is in " + path + ", " + when);
        return;
      }
    }
    ++looks;
  };
  bool inside = false;
  const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
    if (!inside && (op == "rename" || op == "fsync" || op == "unlink" || op == "write") && path.starts_with(place.data)) {
      inside = true;
      clean("at " + op);
      inside = false;
    }
    return Quick(op);
  };
  const fs::ScopedFaults faults(&hook);
  HistoryRecorder recorder(place.data, place.config);
  place.Put("rules.toml", SecretText());  // from the start
  place.Put("settings.toml", "clean 1");
  recorder.Record(HistoryMoment::kStart, Now());
  clean("in the base");
  place.Put("settings.toml", SecretText());  // it was clean before
  recorder.Record(HistoryMoment::kReload, Now());
  clean("after a clean version");
  HistoryRecorder after(place.data, place.config);
  after.Record(HistoryMoment::kStart, Now());
  clean("after a restart");
  place.Put("settings.toml", SecretText() + "# more\n");  // another text with a secret
  after.Record(HistoryMoment::kReload, Now());
  Check(!Has(Read(place.index), Hash(SecretText() + "# more\n")), "secret: nor of the next text");
  clean("after another text");
  place.Put("settings.toml", "clean 2");  // it becomes clean
  after.Record(HistoryMoment::kReload, Now());
  clean("when it is clean again");
  const HistoryRead read = ReadHistory(place.data);
  const std::string held = std::string("held:") + HistoryHeldText(HistoryHeld::kSecret);
  Equal(ShowLine(&read.index.lines()[0]), "base rules.toml:-/" + held + " settings.toml:-/kept", "secret: named in the base");
  Equal(ShowLine(read.index.Change(2)), "edit settings.toml:kept/" + held, "secret: named in the change");
  Equal(ShowLine(read.index.Change(3)), "edit settings.toml:" + held + "/" + held, "secret: a held file that was saved again is named");
  Equal(ShowLine(read.index.Change(4)), "edit settings.toml:" + held + "/kept", "secret: and when it is clean again");
  Check(read.index.last_n() == 4, "secret: the restart recorded nothing");
  Check(Has(Read(place.index), "\"before\":{\"held\":\"secret\"}"), "secret: the words of the index");
  const HistoryText text = ReadHistoryVersion(place.data, read.index.Change(2)->files[0].after);
  Check(text.status == HistoryText::Status::kNotKept && text.text.empty() && Has(text.why, "secret"), "secret: it cannot be read back");
  Check(looks > 20, "secret: it was looked for at each step: " + std::to_string(looks));
}

// A short password that no shape gives away but the name before it.
void TestShortSecret() {
  const std::string text = "#!/bin/sh\npassword=\"hunter2\"\n", clean = "#!/bin/sh\npassword=\"$1\"\n";
  const Place place;
  for (const char* path : {"hooks/a", "scripts/a.sh", "modes/a.toml", "superboosts/mail/script.js"}) place.Put(path, text);
  place.Put("hooks/b", clean);
  place.Put("modes/b.toml", "password = \"$1\"\n");  // no variable there
  HistoryRecorder recorder(place.data, place.config);
  Check(recorder.Record(HistoryMoment::kStart, Now()).recorded, "short: recorded");
  const std::string held = std::string("held:") + HistoryHeldText(HistoryHeld::kSecret);
  const HistoryRead read = ReadHistory(place.data);
  Equal(ShowLine(&read.index.lines()[0]), "base hooks/a:-/" + held + " hooks/b:-/kept modes/a.toml:-/" + held + " modes/b.toml:-/" + held + " scripts/a.sh:-/" + held + " superboosts/mail/script.js:-/" + held, "short: held back");
  for (const auto& [path, bytes] : Tree(place.data)) Check(!Has(bytes, "hunter2") && !Has(path + bytes, Hash(text)), "short: nothing of it is in " + path);
  // A write that was noted is judged as the file is.
  place.Put("modes/b.toml", "password = \"$2\"\n");
  recorder.NoteWrite("modes/b.toml", "password = \"$2\"\n", HistorySource::kSettings);
  recorder.Record(HistoryMoment::kReload, Now());
  Equal(ShowLine(ReadHistory(place.data).index.Change(2)), "settings modes/b.toml:" + held + "/" + held, "short: and its note is found");
}

// The folder of a mod is looked into through its own handle: another one in its place meanwhile is not taken for it.
void TestModHandle() {
  for (const bool noted : {false, true}) {
    const Place place;
    place.Put("mods/example.tidy/manifest.json", "{}");
    Write(place.root + "/away/example.tidy/manifest.json", "{ \"other\": 1 }");
    HistoryRecorder recorder(place.data, place.config);
    recorder.Record(HistoryMoment::kStart, Now());
    const std::string before = Read(place.index);
    int lists = 0;
    // mods/ becomes a link after it was opened and listed, just as the mod is looked at.
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      if (op == (noted ? "open" : "lstat") && path == place.config + "/mods/example.tidy" && lists++ == 0) {
        Check(rename((place.config + "/mods").c_str(), (place.root + "/was").c_str()) == 0 && symlink((place.root + "/away").c_str(), (place.config + "/mods").c_str()) == 0, "a link");
      }
      return Quick(op);
    };
    {
      const fs::ScopedFaults faults(&hook);
      if (noted) recorder.NoteMod("example.tidy", HistorySource::kApproval);
      if (!noted) Check(recorder.Record(HistoryMoment::kReload, Now()).changes.empty(), "mod handle: it is as it was");
    }
    Check(lists > 0 && Read(place.index) == before, "mod handle: nothing is recorded of the other folder");
    if (!noted) continue;
    // The note is of the mod that was open, and not of what the link leads to.
    unlink((place.config + "/mods").c_str());
    Check(rename((place.root + "/away").c_str(), (place.config + "/mods").c_str()) == 0, "the other one, in earnest");
    recorder.Record(HistoryMoment::kReload, Now());
    Equal(ShowLine(ReadHistory(place.data).index.Change(2)), "edit mods/example.tidy:mod/mod", "mod handle: the note is not for it");
  }
}

// ---- The index ----

std::string LineText(uint64_t n, const std::string& files, const std::string& source = "edit", const std::string& rest = "") {
  return "{\"at\":5,\"files\":[" + files + "]" + (source == "base" ? ",\"folder\":\"/c\"" : "") + ",\"n\":" + std::to_string(n) + ",\"source\":\"" + source + "\",\"v\":1" + rest + "}\n";
}

void TestIndex() {
  const std::string a = Hash("a"), b = Hash("b");
  const auto file = [](const std::string& path, const std::string& before, const std::string& after) {
    const auto side = [](const std::string& hash) { return hash.empty() ? std::string("null") : hash[0] == '{' ? hash : "\"" + hash + "\""; };
    return "{\"after\":" + side(after) + ",\"before\":" + side(before) + ",\"path\":\"" + path + "\"}";
  };
  const std::string base = LineText(7, "{\"after\":\"" + a + "\",\"path\":\"x\"}", "base");
  const std::string good = base + LineText(8, file("x", a, b)) + LineText(9, file("x", b, "") + "," + file("y", "", a), "settings");
  HistoryParse parsed = ParseHistoryIndex(good);
  Check(parsed.status == HistoryParse::Status::kOk && parsed.good_bytes == good.size() && parsed.index.lines().size() == 3 && parsed.highest_n == 9, "index: three good lines");
  std::string again;
  for (const HistoryLine& line : parsed.index.lines()) again += FormatHistoryLine(line);
  Equal(again, good, "index: written as it was read");

  // Each of these as the line after the base: with a good line after it the index is damaged; as the last it is what a stop left, and is not there.
  const std::string held = "{\"held\":\"secret\"}";
  const std::vector<std::pair<std::string, std::string>> wrong = {
      {"no JSON", "{\"at\":5,\n"},
      {"empty", "\n"},
      {"zeros", std::string(40, '\0') + "\n"},
      {"a list", "[]\n"},
      {"no version", "{\"at\":5,\"files\":[" + file("x", a, b) + "],\"n\":8,\"source\":\"edit\"}\n"},
      {"version 0", "{\"at\":5,\"files\":[" + file("x", a, b) + "],\"n\":8,\"source\":\"edit\",\"v\":0}\n"},
      {"the number is used", LineText(7, file("x", a, b))},
      {"a number is left out", LineText(9, file("x", a, b))},
      {"no number", "{\"at\":5,\"files\":[" + file("x", a, b) + "],\"source\":\"edit\",\"v\":1}\n"},
      {"an unknown source", LineText(8, file("x", a, b), "someone")},
      {"no files", LineText(8, "")},
      {"not from there", LineText(8, file("x", b, a))},
      {"a file from nowhere", LineText(8, file("z", a, b))},
      {"nothing changes", LineText(8, file("x", a, a))},
      {"twice", LineText(8, file("x", a, b) + "," + file("x", b, a))},
      {"out of order", LineText(8, file("y", "", b) + "," + file("x", a, b))},
      {"no hash", LineText(8, file("x", a, "abc"))},
      {"a hash with a path", LineText(8, file("x", a, "../" + a.substr(3)))},
      {"an unknown word", LineText(8, file("x", a, "{\"held\":\"other\"}"))},
      {"a path that leads out", LineText(8, file("../y", "", b))},
      {"a full path", LineText(8, file("/y", "", b))},
      {"a control character", LineText(8, file("a\\nb", "", b))},
      {"a comment", LineText(8, file("x", a, b), "edit", "/* */")},
      {"no before", LineText(8, "{\"after\":\"" + b + "\",\"path\":\"x\"}")},
      {"a base with nothing", LineText(8, "{\"after\":null,\"path\":\"x\"}", "base")},
      {"a time before time", "{\"at\":-5,\"files\":[" + file("x", a, b) + "],\"n\":8,\"source\":\"edit\",\"v\":1}\n"},
  };
  for (const auto& [what, line] : wrong) {
    parsed = ParseHistoryIndex(base + line);
    Check(parsed.status == HistoryParse::Status::kOk && parsed.good_bytes == base.size() && parsed.index.lines().size() == 1, "index: as the last line it is not there: " + what);
    parsed = ParseHistoryIndex(base + line + LineText(8, file("x", a, b)));
    Check(parsed.status == HistoryParse::Status::kDamaged && Has(parsed.why, "line 2") && parsed.index.lines().empty(), "index: in the middle it is damage: " + what);
    Check(ParseHistoryIndex(line + base).status == HistoryParse::Status::kDamaged, "index: as the first it is damage: " + what);
  }
  Check(ParseHistoryIndex("").status == HistoryParse::Status::kDamaged, "index: an empty one");
  Check(ParseHistoryIndex(LineText(1, file("x", "", a))).status == HistoryParse::Status::kDamaged, "index: a change with no base");
  Check(ParseHistoryIndex(base + LineText(8, file("x", a, held)) + LineText(9, file("x", held, held)) + LineText(10, file("x", held, b))).index.lines().size() == 4, "index: held versions, also one after the other");
  Check(ParseHistoryIndex(base + LineText(8, file("x", a, "{\"mod\":\"3:44~\"}")) + LineText(9, file("x", "{\"mod\":\"3:44~\"}", ""))).index.lines().size() == 3, "index: a mod's stamp");

  // Every length that a stop can leave of the last line.
  for (size_t size = base.size(); size < good.size(); ++size) {
    parsed = ParseHistoryIndex(std::string_view(good).substr(0, size));
    Check(parsed.status == HistoryParse::Status::kOk && parsed.good_bytes <= size && (parsed.good_bytes == base.size() || parsed.good_bytes == base.size() + LineText(8, file("x", a, b)).size()),
          "index: cut at " + std::to_string(size));
  }
  // A later version's, wherever it stands.
  const std::string newer = "{\"n\":8,\"v\":2,\"other\":1}\n";
  Check(ParseHistoryIndex(base + newer).status == HistoryParse::Status::kNewer && ParseHistoryIndex(base + newer + LineText(9, file("x", a, b))).status == HistoryParse::Status::kNewer, "index: a later version's is not damaged");
}

// The recorder on a store that is torn, damaged, newer, or not a store.
void TestDamage() {
  const auto fill = [](const Place& place) {
    HistoryRecorder recorder(place.data, place.config);
    place.Put("settings.toml", "one");
    recorder.Record(HistoryMoment::kStart, Now());
    place.Put("settings.toml", "two");
    recorder.Record(HistoryMoment::kReload, Now());
    place.Put("settings.toml", "three");
    recorder.Record(HistoryMoment::kReload, Now());
  };
  {
    const Place place;
    fill(place);
    const std::string whole = Read(place.index);
    const size_t last = whole.rfind('\n', whole.size() - 2) + 1;
    for (size_t size = last; size < whole.size(); size += 7) {
      Write(place.index, whole.substr(0, size));
      HistoryRecorder recorder(place.data, place.config);
      const HistoryRecorded done = recorder.Record(HistoryMoment::kStart, Now() + 1);
      const HistoryRead read = ReadHistory(place.data);
      Check(done.recorded && done.damaged.empty() && done.changes == std::vector<uint64_t>({3}) && ShowLine(read.index.Change(3)) == "closed settings.toml:kept/kept", "torn: the change is recorded again, cut at " + std::to_string(size));
      CheckWhole(place, "torn");
    }
  }
  for (const char* how : {"middle", "first", "empty", "large"}) {
    const Place place;
    fill(place);
    MakeDirs(place.data + "/config-history.damaged-12");
    Write(place.data + "/config-history.damaged-12/index.jsonl", "old");
    Write(place.data + "/config-history.damaged-12/" + kHistoryAsideMark, kHistoryMarkText);
    MakeDirs(place.data + "/config-history.damaged-notes");  // not a name of ours
    std::string text = Read(place.index);
    if (how == std::string("middle")) text[text.find('\n') + 12] = '#';
    if (how == std::string("first")) text[3] = '#';
    if (how == std::string("empty")) text.clear();
    HistoryLimits limits;
    if (how == std::string("large")) limits.spare_index_bytes = 0;
    if (how == std::string("large")) limits.index_bytes = 1000;
    if (how == std::string("large")) text += std::string(1000, 'x');
    Write(place.index, text);
    if (how != std::string("large")) Check(ReadHistory(place.data).status == HistoryRead::Status::kDamaged, std::string("damage: a reader says so: ") + how);
    HistoryRecorder recorder(place.data, place.config);
    HistoryRecorder small(place.data, place.config, limits);
    const HistoryRecorded done = (how == std::string("large") ? small : recorder).Record(HistoryMoment::kStart, Now() + 1);
    Check(done.recorded && done.new_base && done.damaged == "config-history.damaged-" + std::to_string(Now() + 1), std::string("damage: put aside, and a new base: ") + how + " " + done.why);
    Check(Read(place.data + "/" + done.damaged + "/index.jsonl") == text, "damage: kept as it was");
    Check(!There(place.data + "/config-history.damaged-12") && There(place.data + "/config-history.damaged-notes") && done.left_alone.empty(), "damage: one is kept, and a name that is not ours is left");
    const HistoryRead read = ReadHistory(place.data);
    if (how == std::string("middle")) Check(read.index.last_n() == 4, "damage: the numbers go on after the highest that can be read");
    CheckWhole(place, "damage");
    // One that was put aside goes after the days of every version.
    HistoryRecorder(place.data, place.config).Record(HistoryMoment::kStart, Now() + 89 * kDay);
    Check(There(place.data + "/" + done.damaged), "damage: still there after 89 days");
    HistoryRecorder(place.data, place.config).Record(HistoryMoment::kStart, Now() + 91 * kDay);
    Check(!There(place.data + "/" + done.damaged), "damage: gone after 91 days");
  }
  {
    // Two in one second.
    const Place place;
    fill(place);
    MakeDirs(place.data + "/config-history.damaged-" + std::to_string(Now()));
    Write(place.index, "x\ny\n");
    HistoryRecorder recorder(place.data, place.config);
    Equal(recorder.Record(HistoryMoment::kStart, Now()).damaged, "config-history.damaged-" + std::to_string(Now()) + "-1", "damage: a name that is taken is not used");
  }
  {
    const Place place;
    fill(place);
    const std::string text = Read(place.index) + "{\"n\":4,\"v\":2}\n";
    Write(place.index, text);
    const std::map<std::string, std::string> before = Tree(place.data);
    place.Put("settings.toml", "four");
    HistoryRecorder recorder(place.data, place.config);
    const HistoryRecorded done = recorder.Record(HistoryMoment::kStart, Now());
    Check(!done.recorded && Has(done.why, "later version") && Tree(place.data) == before, "newer: nothing is recorded, and nothing is touched");
    Check(ReadHistory(place.data).status == HistoryRead::Status::kNewer, "newer: a reader says so");
  }
  // Something else in the place of a part of the store. The file it leads to stays as it is.
  for (const char* what : {"", "/objects", "/index.jsonl"}) {
    for (const bool to_link : {true, false}) {
      const Place place;
      fill(place);
      const std::string at = place.store + what, away = place.root + "/away";
      Run("mv '" + at + "' '" + away + "'");
      if (to_link) {
        Check(symlink(away.c_str(), at.c_str()) == 0, "a link");
      } else if (std::string(what) == "/index.jsonl") {
        MakeDirs(at);
      } else {
        Write(at, "a file");
      }
      const std::map<std::string, std::string> before = Tree(place.root);
      HistoryRecorder recorder(place.data, place.config);
      const HistoryRecorded done = recorder.Record(HistoryMoment::kStart, Now());
      Check(!done.recorded && !done.why.empty() && Tree(place.root) == before, std::string("in its place: nothing is recorded or changed: ") + what + (to_link ? " link" : " other") + ": " + done.why);
      if (std::string(what) != "/objects") Check(ReadHistory(place.data).status == HistoryRead::Status::kFailed, std::string("in its place: a reader does not follow it: ") + what);
    }
  }
  {
    const Place place;
    fill(place);
    Run("mv '" + place.data + "' '" + place.data + "2'");
    Check(symlink((place.data + "2").c_str(), place.data.c_str()) == 0, "a linked data folder");
    HistoryRecorder recorder(place.data, place.config);
    Check(!recorder.Record(HistoryMoment::kStart, Now()).recorded && ReadHistory(place.data).status == HistoryRead::Status::kFailed, "a linked data folder is not followed");
    HistoryRecorder nowhere(place.root + "/none", place.config);
    Check(!nowhere.Record(HistoryMoment::kStart, Now()).recorded && !There(place.root + "/none"), "no data folder is not made");
  }
  {
    // Versions that are not what their names say, or are gone.
    const Place place;
    fill(place);
    const std::string objects = place.store + "/objects/";
    Write(objects + Hash("two"), "tvo");
    Check(unlink((objects + Hash("one")).c_str()) == 0, "one version is gone");
    const HistoryText bad = ReadHistoryVersion(place.data, HistoryVersion::Kept(Hash("two")));
    const HistoryText none = ReadHistoryVersion(place.data, HistoryVersion::Kept(Hash("one")));
    Check(bad.status == HistoryText::Status::kNotKept && bad.text.empty() && Has(bad.why, "not kept any more"), "objects: other bytes than the name says are not given");
    Check(none.status == HistoryText::Status::kNotKept && Has(none.why, "not kept any more"), "objects: one that is gone");
    Check(ReadHistoryVersion(place.data, HistoryVersion::Kept(Hash("three"))).text == "three", "objects: the rest works");
    Check(ReadHistoryVersion(place.data, HistoryVersion::Kept("../index.jsonl")).status == HistoryText::Status::kFailed, "objects: a name that is no hash opens nothing");
    Check(ReadHistoryVersion(place.data, HistoryVersion()).status == HistoryText::Status::kNoFile, "objects: no file");
    // Coming back to these texts puts them right.
    HistoryRecorder recorder(place.data, place.config);
    for (const char* text : {"two", "one"}) {
      place.Put("settings.toml", text);
      Check(recorder.Record(HistoryMoment::kReload, Now()).recorded, "objects: recorded");
      Check(ReadHistoryVersion(place.data, HistoryVersion::Kept(Hash(text))).text == text, "objects: a text that comes back is kept again");
    }
    // The store made open to others, and taken away under a recorder.
    Check(chmod(place.store.c_str(), 0755) == 0 && chmod((place.store + "/objects").c_str(), 0777) == 0, "modes");
    recorder.Record(HistoryMoment::kReload, Now());
    CheckWhole(place, "objects");
    Run("rm -rf '" + place.store + "'");
    const HistoryRecorded again = recorder.Record(HistoryMoment::kReload, Now());
    Check(again.recorded && again.new_base, "a store that was taken away starts again");
    CheckWhole(place, "taken away");
  }
}

// ---- A stop and a failure at every call ----

struct Scenario {
  std::string name;
  std::function<void(const Place&)> before;     // the store as it is, and what changed since
  std::function<bool(const Place&)> step;       // what is stopped; its answer: whether it says that all is recorded
  bool forgets = false;
};

std::vector<Scenario> Scenarios() {
  static HistoryLimits small;
  small.kept_changes = 2;
  small.days = 10;
  const auto base = [](const Place& place) {
    place.Put("settings.toml", "s1");
    place.Put("hooks/a", "a1");
    place.Put("themes/x/crescent.toml", "x1");
    HistoryRecorder recorder(place.data, place.config);
    recorder.Record(HistoryMoment::kStart, Now());
  };
  const auto edit = [](const Place& place) {
    place.Put("settings.toml", "s2");
    place.Put("rules.toml", "r1");
    place.Drop("hooks/a");
  };
  const auto record = [](const Place& place) {
    HistoryRecorder recorder(place.data, place.config);
    recorder.NoteWrite("rules.toml", "r1", HistorySource::kSettings);
    return recorder.Record(HistoryMoment::kReload, Now() + 20 * kDay).recorded;
  };
  const auto many = [base](const Place& place) {
    base(place);
    HistoryRecorder recorder(place.data, place.config);
    for (int i = 0; i < 5; ++i) {
      place.Put("rules.toml", "old " + std::to_string(i));
      recorder.Record(HistoryMoment::kReload, Now() + i);
    }
  };
  return {
      {"the first base", [edit](const Place& place) { place.Put("hooks/a", "a1"); edit(place); }, record},
      {"a change", [=](const Place& place) { base(place); edit(place); }, record},
      {"a torn line before it", [=](const Place& place) { base(place); edit(place); std::ofstream(place.index, std::ios::app) << "{\"at\":17"; }, record},
      {"a damaged version", [=](const Place& place) { base(place); edit(place); Write(place.store + "/objects/" + Hash("s2"), "other"); }, record},
      {"pruning", [=](const Place& place) { many(place); edit(place); },
       [](const Place& place) {
         HistoryRecorder recorder(place.data, place.config, small);
         return recorder.Record(HistoryMoment::kReload, Now() + 20 * kDay).recorded;
       }},
      {"another folder", [=](const Place& place) { base(place); edit(place); Run("cp -R '" + place.config + "' '" + place.root + "/other'"); },
       [](const Place& place) {
         HistoryRecorder recorder(place.data, place.root + "/other");
         return recorder.Record(HistoryMoment::kReload, Now() + 20 * kDay).recorded;
       }},
      {"damage", [=](const Place& place) { base(place); edit(place); Write(place.index, "x\ny\n"); }, record},
      {"forgetting", [=](const Place& place) { many(place); edit(place); Write(place.data + "/config-history.damaged-" + std::to_string(Now()) + "/" + kHistoryAsideMark, kHistoryMarkText); },
       [](const Place& place) {
         HistoryRecorder recorder(place.data, place.config);
         return recorder.Forget(Now() + 20 * kDay).forgotten;
       }, true},
  };
}

// Whether something of the store from before a Forget is still there: the scenario's old texts, or one that was put aside.
bool Old(const Place& place) {
  for (const auto& [path, bytes] : Tree(place.data)) {
    if (Has(bytes, "old ") || path.starts_with("config-history.")) return true;
  }
  return false;
}

// What has to hold after a stop or a failure, before anything else runs, and after the next start.
void CheckAfter(const Place& place, const std::map<std::string, std::string>& config, const std::string& what, bool damaged_before) {
  Check(Tree(place.config) == config, what + ": the config folder is as it was");
  HistoryRead read = ReadHistory(place.data);
  Check(read.status == HistoryRead::Status::kOk || read.status == HistoryRead::Status::kNone || (damaged_before && read.status == HistoryRead::Status::kDamaged), what + ": it reads, or there is none: " + read.why);
  HistoryState last;
  if (read.status == HistoryRead::Status::kOk) {
    last = *read.index.StateAfter(read.index.last_n());
    for (const HistoryLine& line : read.index.lines()) {
      for (const HistoryFile& file : line.files) {
        for (const HistoryVersion* version : {&file.before, &file.after}) {
          if (version->kind == HistoryVersion::Kind::kKept) Check(ReadHistoryVersion(place.data, *version).status == HistoryText::Status::kOk, what + ": what a line names is there: " + file.path);
        }
      }
    }
  }
  HistoryRecorder next(place.data, place.config);
  const HistoryRecorded done = next.Record(HistoryMoment::kStart, Now() + 20 * kDay + 1);
  Check(done.recorded && done.not_pruned.empty() && done.not_looked_at == 0, what + ": the next start records: " + done.why);
  read = ReadHistory(place.data);
  Check(read.status == HistoryRead::Status::kOk && *read.index.StateAfter(read.index.last_n()) == LookAtConfigFolder(place.config).files, what + ": and then the history is the folder as it is");
  CheckWhole(place, what + ", at the next start");
  for (const std::string& name : fs::ListEntries(place.data).names) Check(!name.starts_with("config-history.forgotten"), what + ": what a Forget began is ended at the next start");
}

// A place in one state, for as many tries as there are: each begins with the same files at the same paths.
class Again {
 public:
  explicit Again(const std::function<void(const Place&)>& before) : saved_(place_.root + ".saved") {
    before(place_);
    Copy(place_.root, saved_);
  }
  const Place& Fresh() {
    Remove(place_.root);
    Copy(saved_, place_.root);
    return place_;
  }

 private:
  static void Copy(const std::string& from, const std::string& to) {
    std::error_code error;
    std::filesystem::copy(from, to, std::filesystem::copy_options::recursive, error);
    if (error) Check(false, "a copy of the files: " + error.message());
    for (const char* folder : {"/data/config-history", "/data/config-history/objects"}) {
      if (There(to + folder)) chmod((to + folder).c_str(), 0700);
    }
  }
  const Place place_;
  const std::string saved_;
};

void TestStops() {
  size_t stops = 0;
  for (const Scenario& scenario : Scenarios()) {
    Again again(scenario.before);
    const Place& place = again.Fresh();
    const std::map<std::string, std::string> config = Tree(place.config);
    const bool damaged = ReadHistory(place.data).status == HistoryRead::Status::kDamaged;
    // The process ends before call `at` of those that change something.
    for (int at = 1; at <= 2000; ++at) {
      again.Fresh();
      const pid_t child = fork();
      if (child == 0) {
        int calls = 0;
        const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
          if (Changes(op) && ++calls == at) _exit(9);
          return Quick(op);
        };
        const fs::ScopedFaults faults(&hook);
        scenario.step(place);
        _exit(0);
      }
      int status = 0;
      waitpid(child, &status, 0);
      const std::string what = scenario.name + " stopped before call " + std::to_string(at);
      const bool begun = scenario.forgets && !There(place.store + "/objects/" + Hash("old 0"));  // the store that was there is not in its place any more
      CheckAfter(place, config, what, damaged);
      if (begun) Check(!Old(place), what + ": a Forget that was begun is ended by the next start");
      if (WIFEXITED(status) && WEXITSTATUS(status) == 0) break;
      Check(WIFEXITED(status) && WEXITSTATUS(status) == 9, scenario.name + ": the child was stopped, and did not crash");
      ++stops;
    }
    // Once more, with call `at` of all failing; and with every one from there on that changes something, as on a full disk.
    for (const int error : {EIO, ENOSPC}) {
      bool all_failed = true;
      for (int at = 1; at <= 2000 && all_failed; ++at) {
        again.Fresh();
        int calls = 0;
        std::string where;
        bool said = false;
        {
          const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
            calls += error == EIO || Changes(op) ? 1 : 0;
            if (error == EIO ? calls == at : Changes(op) && calls >= at) {
              if (where.empty()) where = op + " " + path;
              return error;
            }
            return Quick(op);
          };
          const fs::ScopedFaults faults(&hook);
          said = scenario.step(place);
        }
        if (calls < at) all_failed = false;
        const std::string what = scenario.name + " with a failure at call " + std::to_string(at) + " (" + where + ")";
        if (said && !scenario.forgets) {
          // It says that all is recorded: then it is, but for what it names.
          const HistoryRead read = ReadHistory(place.data);
          Check(read.status == HistoryRead::Status::kOk, what + ": recorded, so it reads: " + read.why);
        }
        if (said && scenario.forgets) Check(!Old(place), what + ": forgotten, so nothing is left");
        CheckAfter(place, config, what, damaged);
      }
      Check(!all_failed, scenario.name + " ends");
    }
  }
  Check(stops > 100, "every step was stopped: " + std::to_string(stops));
}

// A failure leaves the same recorder able to go on, and it never says "recorded" when the history has not what the folder has.
void TestFailuresInOneRun() {
  for (int at = 1; at < 2000; ++at) {
    const Place place;
    place.Put("settings.toml", "s1");
    HistoryRecorder recorder(place.data, place.config);
    recorder.Record(HistoryMoment::kStart, Now());
    place.Put("settings.toml", "s2");
    place.Put("rules.toml", SecretText());
    recorder.Record(HistoryMoment::kReload, Now() + 1);
    place.Put("settings.toml", "s3");
    place.Put("themes/a", "a");
    place.Put("rules.toml", SecretText() + "#");
    int calls = 0;
    std::string where;
    HistoryRecorded done;
    {
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
        if (++calls == at) {
          where = op + " " + path;
          return ENOSPC;
        }
        return Quick(op);
      };
      const fs::ScopedFaults faults(&hook);
      done = recorder.Record(HistoryMoment::kReload, Now() + 2);
    }
    const std::string what = "one run, a failure at call " + std::to_string(at) + " (" + where + ")";
    HistoryRead read = ReadHistory(place.data);
    const HistoryState now = LookAtConfigFolder(place.config).files;
    if (done.recorded) {
      for (const auto& [path, version] : now) {
        const HistoryState last = *read.index.StateAfter(read.index.last_n());
        const bool same = last.contains(path) && last.at(path) == version;
        Check(same || done.not_looked_at > 0, what + ": it says recorded, and has " + path);
      }
    } else {
      Check(!done.why.empty(), what + ": it says why");
    }
    const HistoryRecorded next = recorder.Record(HistoryMoment::kReload, Now() + 3);
    read = ReadHistory(place.data);
    Check(next.recorded && *read.index.StateAfter(read.index.last_n()) == now, what + ": the next one records what is there: " + next.why);
    bool held_twice = false;
    for (const HistoryLine& line : read.index.lines()) {
      for (const HistoryFile& file : line.files) held_twice = held_twice || (!line.base && file.path == "rules.toml" && file.before == file.after);
    }
    Check(held_twice, what + ": a held file that was saved again is not lost by the failure");
    CheckWhole(place, what, /*swept=*/false);
    if (calls < at) return;
  }
  Check(false, "one run does not end");
}

void TestDiskFull() {
  const Place place;
  place.Put("settings.toml", "s1");
  HistoryRecorder recorder(place.data, place.config);
  recorder.Record(HistoryMoment::kStart, Now());
  const std::map<std::string, std::string> before = Tree(place.data);
  for (int i = 0; i < 4; ++i) place.Put("themes/t" + std::to_string(i), "t" + std::to_string(i));
  int writes = 0;
  const fs::FaultHook hook = [&](const std::string& op, const std::string&) { return op == "write" && ++writes > 2 ? ENOSPC : Quick(op); };
  {
    const fs::ScopedFaults faults(&hook);
    const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now());
    Check(!done.recorded && Has(done.why, "No space left"), "full: it says why: " + done.why);
  }
  Check(Tree(place.data) == before, "full: what was written goes again");
  Check(recorder.Record(HistoryMoment::kReload, Now()).changes.size() == 1, "full: the next try records it");
  CheckWhole(place, "full");
}

// ---- Pruning ----

// Edits at random, with a list of what each number was. Whatever was pruned, what is left says the same.
void TestPruning() {
  std::mt19937 random(8);
  const auto pick = [&random](int below) { return static_cast<int>(random() % static_cast<unsigned>(below)); };
  int rewrites = 0;
  for (int round = 0; round < (Long() ? 12 : 3); ++round) {
    const Place place;
    HistoryLimits limits;
    limits.kept_changes = static_cast<size_t>(1 + pick(5));
    limits.days = 3 + pick(20);
    limits.object_bytes = static_cast<uint64_t>(round % 3 == 0 ? 4000 : 400000);
    limits.look_bytes = limits.object_bytes / 2;
    limits.index_bytes = round % 3 == 1 ? 6000 : 400000;
    HistoryRecorder recorder(place.data, place.config, limits);
    std::map<uint64_t, std::map<std::string, std::string>> known;
    std::vector<std::pair<uint64_t, int64_t>> made;
    int64_t now = Now();
    uint64_t first = 0;
    for (int step = 0; step < (Long() ? 60 : 40); ++step) {
      const int files = 1 + pick(3);
      for (int i = 0; i < files; ++i) {
        const std::string path = "themes/f" + std::to_string(pick(5));
        const int what = pick(8);
        if (what == 0) {
          place.Drop(path);
        } else if (what == 1) {
          place.Put(path, SecretText() + std::to_string(pick(100000)));
        } else {
          place.Put(path, std::string(static_cast<size_t>(pick(300)), static_cast<char>('a' + pick(3))) + std::to_string(pick(4)));
        }
      }
      now += pick(3) == 0 ? kDay * pick(3) : pick(1000);
      const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, now);
      Check(done.recorded && done.not_pruned.empty(), "prune: recorded: " + done.why + done.not_pruned);
      const HistoryRead read = ReadHistory(place.data);
      Check(read.status == HistoryRead::Status::kOk, "prune: it reads: " + read.why);
      if (read.status != HistoryRead::Status::kOk) return;
      const uint64_t last = read.index.last_n();
      known[last] = Texts(place, *read.index.StateAfter(last));
      std::map<std::string, std::string> folder;
      for (const auto& [path, version] : LookAtConfigFolder(place.config, limits).files) folder[path] = version.kind == HistoryVersion::Kind::kKept ? Read(place.config + "/" + path) : "<" + Show(version) + ">";
      Check(known[last] == folder, "prune: the last state is the folder");
      for (const uint64_t n : done.changes) made.push_back({n, now});
      if (read.index.lines().front().n != first && first != 0) ++rewrites;
      first = read.index.lines().front().n;
      Check(read.index.lines().front().base, "prune: a base is first");
      size_t changes = 0;
      for (const HistoryLine& line : read.index.lines()) {
        changes += line.base ? 0 : 1;
        if (known.contains(line.n)) Check(Texts(place, *read.index.StateAfter(line.n)) == known[line.n], "prune: number " + std::to_string(line.n) + " is what it was");
      }
      // The bounds.
      uint64_t bytes = 0;
      for (const auto& [name, text] : Tree(place.store + "/objects")) bytes += text.size();
      Check(bytes <= limits.object_bytes && Read(place.index).size() <= limits.index_bytes, "prune: within the bounds");
      const bool roomy = round % 3 == 2;
      for (const auto& [n, at] : made) {
        const bool newest = last - n < limits.kept_changes;
        if (roomy && (newest || at >= now - (limits.days - 1) * kDay)) Check(read.index.Change(n) != nullptr, "prune: a new change stays");
        if (!newest && at < now - limits.days * kDay) Check(read.index.Change(n) == nullptr, "prune: an old one goes");
      }
      if (roomy) Check(changes >= std::min(made.size(), limits.kept_changes), "prune: the newest stay");
      CheckWhole(place, "prune");
    }
  }
  Check(rewrites > (Long() ? 40 : 5), "prune: it was made shorter many times: " + std::to_string(rewrites));

  // The days alone, without a change: a start is enough. And the newest stay however old.
  const Place place;
  HistoryRecorder recorder(place.data, place.config);
  for (int i = 0; i < 25; ++i) {
    place.Put("settings.toml", "version " + std::to_string(i));
    recorder.Record(HistoryMoment::kReload, Now() + i);
  }
  Check(ReadHistory(place.data).index.lines().size() == 25, "days: a base and 24 changes");
  recorder.Record(HistoryMoment::kReload, Now() + 90 * kDay);
  Check(ReadHistory(place.data).index.lines().size() == 25, "days: nothing goes on the last day");
  HistoryRecorder(place.data, place.config).Record(HistoryMoment::kStart, Now() + 91 * kDay);
  const HistoryRead read = ReadHistory(place.data);
  Check(read.index.lines().size() == 21 && read.index.lines().front().n == 5 && read.index.Change(6) != nullptr, "days: the newest twenty stay, with their numbers");
  Check(!There(place.store + "/objects/" + Hash("version 3")) && There(place.store + "/objects/" + Hash("version 4")), "days: the older versions are gone");
  CheckWhole(place, "days");

  // An old version that cannot be removed: everything is recorded, and it is said.
  const Place stuck;
  HistoryLimits limits;
  limits.kept_changes = 1;
  limits.days = 1;
  HistoryRecorder keeper(stuck.data, stuck.config, limits);
  for (int i = 0; i < 4; ++i) {
    stuck.Put("settings.toml", "v" + std::to_string(i));
    keeper.Record(HistoryMoment::kReload, Now());
  }
  const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "unlink" && path.ends_with(Hash("v0")) ? EPERM : Quick(op); };
  {
    const fs::ScopedFaults faults(&hook);
    stuck.Put("settings.toml", "v4");
    const HistoryRecorded done = keeper.Record(HistoryMoment::kReload, Now() + 5 * kDay);
    Check(done.recorded && Has(done.not_pruned, "could not be removed") && There(stuck.store + "/objects/" + Hash("v0")), "stuck: it is said: " + done.not_pruned);
    Check(!keeper.Record(HistoryMoment::kReload, Now() + 5 * kDay).not_pruned.empty(), "stuck: and again");
  }
  Check(keeper.Record(HistoryMoment::kReload, Now() + 5 * kDay).not_pruned.empty() && !There(stuck.store + "/objects/" + Hash("v0")), "stuck: the next call removes it");
  CheckWhole(stuck, "stuck");
}

// The CLI reads while the browser records and prunes, in another process.
void TestReaders() {
  const Place place;
  const pid_t child = fork();
  if (child == 0) {
    const fs::ScopedFaults faults(&g_quick);
    HistoryLimits limits;
    limits.kept_changes = 3;
    limits.days = 1;
    HistoryRecorder recorder(place.data, place.config, limits);
    bool good = true;
    for (int i = 0; i < (Long() ? 600 : 80); ++i) {
      Write(place.config + "/settings.toml", "version " + std::to_string(i));
      Write(place.config + "/themes/t" + std::to_string(i % 7), std::string(static_cast<size_t>(i * 13 % 9000), 'x'));
      good = good && recorder.Record(HistoryMoment::kReload, Now() + i * 3 * 3600).recorded;
    }
    _exit(good ? 0 : 1);
  }
  int status = 0;
  size_t reads = 0, kept = 0, pruned = 0;
  while (waitpid(child, &status, WNOHANG) == 0) {
    const HistoryRead read = ReadHistory(place.data);
    Check(read.status == HistoryRead::Status::kOk || (reads == 0 && read.status == HistoryRead::Status::kNone), "reader: the index is always whole: " + read.why);
    if (read.status != HistoryRead::Status::kOk) continue;
    ++reads;
    for (const HistoryLine& line : read.index.lines()) {
      for (const HistoryFile& file : line.files) {
        if (file.after.kind != HistoryVersion::Kind::kKept) continue;
        const HistoryText text = ReadHistoryVersion(place.data, file.after);
        Check(text.status == HistoryText::Status::kOk || text.status == HistoryText::Status::kNotKept, "reader: a version is there or is not kept any more: " + text.why);
        if (text.status == HistoryText::Status::kOk) Check(Hash(text.text) == file.after.id, "reader: and is what its name says");
        ++(text.status == HistoryText::Status::kOk ? kept : pruned);
      }
    }
  }
  Check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "reader: the other process recorded everything");
  Check(reads > 5 && kept > 20, "reader: it did read meanwhile: " + std::to_string(reads) + " times, " + std::to_string(kept) + " versions, " + std::to_string(pruned) + " pruned meanwhile");
  CheckWhole(place, "reader");
}

// A file that is replaced, or goes, between the open and the fstat of a read: the opened file has no name then.
void TestReplacedWhileRead() {
  const Place place;
  place.Put("settings.toml", "s1");
  HistoryRecorder recorder(place.data, place.config);
  recorder.Record(HistoryMoment::kStart, Now());
  place.Put("settings.toml", "s2");
  recorder.Record(HistoryMoment::kReload, Now());
  int times = 0, done = 0;
  std::string target;
  std::function<void()> act;
  const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
    if (op == "fstat" && path.ends_with(target) && done < times) {
      ++done;
      act();
    }
    return Quick(op);
  };
  const fs::ScopedFaults faults(&hook);
  const auto replace = [&](const std::string& path, const std::string& text) {
    Write(place.root + "/new", text);
    Check(rename((place.root + "/new").c_str(), path.c_str()) == 0, "replaced: the file was replaced");
  };

  target = "/index.jsonl";
  act = [&] { replace(place.index, Read(place.index)); };
  times = 3;
  HistoryRead read = ReadHistory(place.data);
  Check(done == 3 && read.status == HistoryRead::Status::kOk && read.index.last_n() == 2, "replaced: the index is read again: " + read.why);
  done = 0;
  times = 1000;
  read = ReadHistory(place.data);
  Check(done < 1000 && read.status == HistoryRead::Status::kFailed && Has(read.why, "changed while it was read"), "replaced: an index that does not come to rest is no damage: " + read.why);

  target = "/" + Hash("s1");
  act = [&] { unlink((place.store + "/objects/" + Hash("s1")).c_str()); };
  done = 0;
  times = 1;
  const HistoryText text = ReadHistoryVersion(place.data, HistoryVersion::Kept(Hash("s1")));
  Check(done == 1 && text.status == HistoryText::Status::kNotKept && !Has(text.why, "damaged"), "replaced: a version that is pruned now is not kept any more: " + text.why);

  target = "/config/settings.toml";
  act = [&] { replace(place.config + "/settings.toml", "s4"); };
  place.Put("settings.toml", "s3");
  done = 0;
  recorder.Record(HistoryMoment::kReload, Now());
  read = ReadHistory(place.data);
  Equal(ShowLine(read.index.Change(3)), "edit settings.toml:kept/kept", "replaced: a config file that is saved now is no link");
  Check(done == 1 && read.index.Change(3)->files[0].after.id == Hash("s4"), "replaced: and what was saved is recorded");
  done = 0;
  times = 1000;
  const HistoryRecorded busy = recorder.Record(HistoryMoment::kReload, Now() + 10);
  Check(done < 1000 && busy.recorded && busy.changes.empty() && busy.not_looked_at == 1, "replaced: one that does not come to rest is not known, and not gone");
}

// What a power failure needs, which no test here can make: the versions are flushed before the line that names them, and a shorter index before a version goes.
void TestFlushOrder() {
  const Place place;
  HistoryLimits limits;
  limits.kept_changes = 1;
  limits.days = 1;
  std::vector<std::string> calls;
  const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
    if (path.starts_with(place.store)) calls.push_back(op + " " + path.substr(place.store.size()));
    return Quick(op);
  };
  const fs::ScopedFaults faults(&hook);
  // Where the first call from `from` on is that begins with `what`, and where the first flush of the folder `folder` is ("" is the store). calls.size(): nowhere.
  const auto first = [&](const std::string& what, size_t from) {
    while (from < calls.size() && !calls[from].starts_with(what)) ++from;
    return from;
  };
  const auto flush = [&](const std::string& folder, size_t from) {
    while (from < calls.size() && calls[from] != "fsync " + folder) ++from;
    return from;
  };
  HistoryRecorder recorder(place.data, place.config, limits);
  place.Put("settings.toml", "one");
  recorder.Record(HistoryMoment::kStart, Now());
  size_t written = first("rename /objects/", 0);
  size_t named = first("rename /.crescent-tmp-", 0);
  Check(written < named && flush("/objects", written) < named && named < calls.size(), "flush: the first versions are on the disk before the first index");
  calls.clear();
  place.Put("settings.toml", "two");
  recorder.Record(HistoryMoment::kReload, Now());
  written = first("rename /objects/", 0);
  named = first("write /index.jsonl", 0);
  Check(written < named && flush("/objects", written) < named && named < calls.size(), "flush: a version is on the disk before the line that names it");
  Check(first("fsync /index.jsonl", named) < calls.size(), "flush: and then the line");
  calls.clear();
  place.Put("settings.toml", "three");
  recorder.Record(HistoryMoment::kReload, Now() + 30 * kDay);
  const size_t replaced = first("rename /.crescent-tmp-", 0), gone = first("unlink /objects/", 0);
  Check(replaced < gone && flush("", replaced) < gone && gone < calls.size(), "flush: a shorter index is on the disk before a version goes");
}

void TestForget() {
  const Place place;
  HistoryRecorder recorder(place.data, place.config);
  for (const char* text : {"one", "two", "three"}) {
    place.Put("settings.toml", text);
    recorder.Record(HistoryMoment::kReload, Now());
  }
  MakeDirs(place.data + "/config-history.damaged-7/objects");
  Write(place.data + "/config-history.damaged-7/objects/a", "old");
  Write(place.data + "/config-history.damaged-7/" + kHistoryAsideMark, kHistoryMarkText);
  Write(place.data + "/Local State", "not ours");
  const HistoryRecorder::Forgotten done = recorder.Forget(Now() + 1);
  Check(done.forgotten && done.recorded.recorded && done.recorded.new_base, "forget: done, and it starts again: " + done.recorded.why);
  Equal(ShowLine(&ReadHistory(place.data).index.lines()[0]), "base settings.toml:-/kept", "forget: a base of what is there");
  Check(ReadHistory(place.data).index.last_n() == 4, "forget: the numbers go on");
  Check(fs::ListEntries(place.data).names == std::vector<std::string>({"Local State", "config-history"}), "forget: also what was put aside, and nothing else");
  Check(fs::ListEntries(place.store + "/objects").names == std::vector<std::string>({Hash("three")}), "forget: only what is there now is kept");
  CheckWhole(place, "forget");
  // Something cannot be removed: it does not say that it is forgotten.
  place.Put("settings.toml", "four");
  recorder.Record(HistoryMoment::kReload, Now() + 2);
  const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "unlink" && path.ends_with(Hash("three")) ? EPERM : Quick(op); };
  {
    const fs::ScopedFaults faults(&hook);
    const HistoryRecorder::Forgotten stuck = recorder.Forget(Now() + 3);
    Check(!stuck.forgotten && !stuck.recorded.why.empty() && ReadHistory(place.data).status == HistoryRead::Status::kNone, "forget: some of it is still there: " + stuck.recorded.why);
  }
  Check(recorder.Forget(Now() + 4).forgotten && !There(place.store + "/objects/" + Hash("three")), "forget: again");
  // A config folder that is away does not keep it.
  Run("mv '" + place.config + "' '" + place.config + "2'");
  Check(recorder.Forget(Now() + 5).forgotten && !There(place.store), "forget: also while the config folder is away");
  // One that was stopped is ended before the config folder is looked at, and also when that is away, cannot be opened or has a name that keeps it from being recorded.
  for (const std::string how : {"there", "away", "no folder", "a secret name"}) {
    const Place at;
    at.Put("settings.toml", "s");
    HistoryRecorder(at.data, at.config).Record(HistoryMoment::kStart, Now());
    Write(at.store + "/" + kHistoryForgetMark, kHistoryMarkText);
    Check(rename(at.store.c_str(), (at.data + "/config-history.forgotten").c_str()) == 0, "a Forget that was stopped");
    std::string config = at.config;
    if (how == "away" || how == "no folder") Run("mv '" + at.config + "' '" + at.config + "2'");
    if (how == "no folder") Write(at.config, "a file");
    if (how == "a secret name") Run("mv '" + at.config + "' '" + (config = at.root + "/" + Token()) + "'");
    HistoryRecorder next(at.data, config);
    const std::string old = at.data + "/config-history.forgotten/objects/" + Hash("s");
    {
      const fs::FaultHook stays = [&](const std::string& op, const std::string& path) { return op == "unlink" && path == old ? EPERM : Quick(op); };
      const fs::ScopedFaults faults(&stays);
      const HistoryRecorded done = next.Record(HistoryMoment::kStart, Now());
      Check(Has(done.not_forgotten, "could not be removed") && There(old), "forget: it is said that it is not ended: " + how + ": " + done.not_forgotten);
    }
    bool looked = false;
    const fs::FaultHook order = [&](const std::string& op, const std::string& path) {
      if (path.starts_with(config) && There(at.data + "/config-history.forgotten")) looked = true;
      return Quick(op);
    };
    const fs::ScopedFaults faults(&order);
    const HistoryRecorded done = next.Record(HistoryMoment::kStart, Now());
    Check(done.not_forgotten.empty() && !There(at.data + "/config-history.forgotten") && !looked, "forget: it is ended first: " + how + ": " + done.not_forgotten);
  }
  // Another program's link.
  Check(symlink(place.config.c_str(), place.store.c_str()) == 0, "a link");
  recorder.Forget(Now() + 6);
  Check(There(place.config + "2/settings.toml"), "forget: a link is not followed");
}

// The name of a folder is no sign that it is ours. Without the mark that was written before the rename it is left, with everything in it, and named.
void TestLeftAlone() {
  const Place place;
  place.Put("settings.toml", "one");
  HistoryRecorder(place.data, place.config).Record(HistoryMoment::kStart, Now());
  const std::string forgotten = place.data + "/config-history.forgotten", damaged = place.data + "/config-history.damaged-";
  Write(forgotten + "/thesis.txt", "mine");
  Write(forgotten + "/index.jsonl", "mine");  // like a store
  Write(forgotten + "-1/thesis.txt", "mine");
  Write(forgotten + "-1/" + kHistoryForgetMark, "a file of mine");  // no mark but its name
  Write(forgotten + "-2/thesis.txt", "mine");
  Write(forgotten + "-2/" + kHistoryAsideMark, kHistoryMarkText);  // the other mark
  Write(place.root + "/elsewhere/thesis.txt", "mine");
  Write(place.root + "/elsewhere/" + kHistoryForgetMark, kHistoryMarkText);
  Check(symlink((place.root + "/elsewhere").c_str(), (forgotten + "-3").c_str()) == 0, "a link");
  Write(forgotten + "-4", "a file");
  Write(damaged + "5/thesis.txt", "mine");
  Write(damaged + std::to_string(Now() + 50 * kDay) + "/thesis.txt", "mine");  // nor does it get another name
  // Names that Crescent never gives, even with a mark.
  const std::vector<std::string> others = {forgotten + "-old", forgotten + "-007", forgotten + "-0", forgotten + "-100", forgotten + "-", forgotten + "-1-1", forgotten + "2", damaged + "05", damaged + "5-0", damaged + "5-100", damaged + "5-1-1", damaged + "99999999999999999", damaged};
  for (const std::string& path : others) {
    Write(path + "/thesis.txt", "mine");
    for (const char* mark : {kHistoryForgetMark, kHistoryAsideMark}) Write(path + "/" + mark, kHistoryMarkText);
  }
  const auto rest = [&] {
    std::map<std::string, std::string> tree = Tree(place.data);
    std::erase_if(tree, [](const auto& file) { return file.first.starts_with("config-history/"); });
    return tree;
  };
  const std::map<std::string, std::string> before = rest();
  const std::vector<std::string> want = {"config-history.damaged-" + std::to_string(Now() + 50 * kDay), "config-history.damaged-5", "config-history.forgotten", "config-history.forgotten-1", "config-history.forgotten-2",
                                         "config-history.forgotten-3", "config-history.forgotten-4"};
  HistoryRecorder recorder(place.data, place.config);
  HistoryRecorded done = recorder.Record(HistoryMoment::kStart, Now() + 100);
  Check(done.recorded && done.not_forgotten.empty() && done.left_alone == want && rest() == before, "left alone: at a start: " + std::to_string(done.left_alone.size()) + done.why + done.not_forgotten);
  const HistoryRecorder::Forgotten forgot = recorder.Forget(Now() + 101);
  Check(forgot.forgotten && forgot.recorded.recorded && forgot.recorded.left_alone == want && rest() == before && forgot.recorded.new_base, "left alone: and by a Forget, which is done all the same: " + forgot.recorded.why);
  // The store is damaged: the ones of the person's stay then too.
  Write(place.index, "x\ny\n");
  done = recorder.Record(HistoryMoment::kReload, Now() + 102);
  Check(done.recorded && !done.damaged.empty() && Read(damaged + "5/thesis.txt") == "mine", "left alone: when another one is put aside");
  // An empty folder goes: so ends a removal that was stopped after its mark went.
  const Place empty;
  MakeDirs(empty.data + "/config-history.forgotten");
  done = HistoryRecorder(empty.data, empty.config).Record(HistoryMoment::kStart, Now());
  Check(!There(empty.data + "/config-history.forgotten") && done.left_alone.empty() && done.not_forgotten.empty(), "left alone: an empty one is nothing");
}

// A Forget that has its mark in the store and could not rename it: nothing is recorded into that, and the next time ends it.
void TestForgetMarked() {
  for (const bool stopped : {true, false}) {
    const Place place;
    place.Put("settings.toml", "one");
    HistoryRecorder recorder(place.data, place.config);
    recorder.Record(HistoryMoment::kStart, Now());
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      if (op != "rename" || path != place.store) return Quick(op);
      if (stopped) _exit(9);
      return EIO;
    };
    if (stopped) {
      const pid_t child = fork();
      if (child == 0) {
        const fs::ScopedFaults faults(&hook);
        recorder.Forget(Now());
        _exit(0);
      }
      int status = 0;
      waitpid(child, &status, 0);
      Check(WIFEXITED(status) && WEXITSTATUS(status) == 9, "marked: stopped before the rename");
    } else {
      const fs::ScopedFaults faults(&hook);
      const HistoryRecorder::Forgotten done = recorder.Forget(Now());
      Check(!done.forgotten && Has(done.recorded.why, "could not be removed"), "marked: it says that it did not work: " + done.recorded.why);
      place.Put("settings.toml", "two");
      const HistoryRecorded next = recorder.Record(HistoryMoment::kReload, Now());
      Check(!next.recorded && !next.why.empty() && !next.not_forgotten.empty() && !There(place.store + "/objects/" + Hash("two")), "marked: nothing is written into a store that is to go: " + next.why);
    }
    Check(Read(place.store + "/" + kHistoryForgetMark) == kHistoryMarkText && There(place.store + "/objects/" + Hash("one")), "marked: the store is there, with its mark");
    place.Put("settings.toml", "two");
    HistoryRecorder next(place.data, place.config);
    const HistoryRecorded done = next.Record(HistoryMoment::kStart, Now());
    Check(done.recorded && done.new_base && done.not_forgotten.empty() && !There(place.store + "/objects/" + Hash("one")) && fs::ListEntries(place.data).names == std::vector<std::string>({"config-history"}), "marked: the next start ends it: " + done.why);
    CheckWhole(place, "marked");
  }
}

// ---- Names that hold a secret ----

void TestNames() {
  const Place place;
  const std::string in_folder = Token() + ".toml";
  int looks = 0;
  const auto clean = [&](const std::string& when) {
    for (const auto& [path, bytes] : Tree(place.data)) {
      if (Has(path + bytes, Token()) || Has(path + bytes, Hash("themes/" + in_folder)) || Has(path + bytes, Hash(in_folder)) || Has(path + bytes, Hash(Token()))) return Check(false, "names: something of it is in " + path + ", " + when);
    }
    ++looks;
  };
  bool inside = false;
  const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
    if (!inside && Changes(op) && path.starts_with(place.data)) {
      inside = true;
      clean("at " + op);
      inside = false;
    }
    return Quick(op);
  };
  const fs::ScopedFaults faults(&hook);
  place.Put("settings.toml", "s1");
  place.Put("themes/" + in_folder, "a = 1\n");
  place.Put("themes/my-theme-" + Token() + ".toml", "a = 1\n");  // not only at the beginning of a name
  place.Put("hooks/" + Token() + "/a", "1");
  place.Put("hooks/" + Token() + "/b", "1");
  place.Put("mods/" + Token() + "/manifest.json", "{}");
  place.Put("themes/plain/crescent.toml", "a = 1\n");
  HistoryRecorder recorder(place.data, place.config);
  HistoryRecorded done = recorder.Record(HistoryMoment::kStart, Now());
  Check(done.recorded && done.names_left_out == 4 && done.not_looked_at == 0, "names: four are left out: " + std::to_string(done.names_left_out) + " " + done.why);
  Equal(ShowLine(&ReadHistory(place.data).index.lines()[0]), "base settings.toml:-/kept themes/plain/crescent.toml:-/kept", "names: the others are recorded");
  place.Put("themes/" + in_folder, "a = 2\n");
  Check(chmod((place.config + "/hooks/" + Token()).c_str(), 0) == 0, "a folder that cannot be listed");
  done = recorder.Record(HistoryMoment::kReload, Now());
  Check(done.recorded && done.changes.empty() && done.names_left_out == 4 && done.not_looked_at_lines.empty(), "names: nor are they named in an answer");
  chmod((place.config + "/hooks/" + Token()).c_str(), 0700);
  clean("at the end");
  Check(looks > 10, "names: it was looked for at each step: " + std::to_string(looks));
  Check(!IsHistoryPath("themes/" + in_folder) && !IsHistoryPath("hooks/x-" + Token() + "/a"), "names: such a path is none of the history's");
  // The config folder itself has such a name.
  Run("cp -R '" + place.config + "' '" + place.root + "/" + Token() + "'");
  HistoryRecorder named(place.data, place.root + "/" + Token());
  const std::map<std::string, std::string> before = Tree(place.data);
  done = named.Record(HistoryMoment::kStart, Now());
  Check(!done.recorded && Has(done.why, "looks like it holds a secret") && !Has(done.why, Token()) && Tree(place.data) == before, "names: a config folder with such a name is not recorded: " + done.why);
}

// ---- Versions in the store that cannot be read, or are bad ----

void TestObjects() {
  const Place place;
  place.Put("settings.toml", "one");
  HistoryRecorder recorder(place.data, place.config);
  recorder.Record(HistoryMoment::kStart, Now());
  place.Put("settings.toml", "two");
  recorder.Record(HistoryMoment::kReload, Now());
  const std::string object = place.store + "/objects/" + Hash("one");
  fs::Identity was, is;
  Check(fs::IdentityOf(object, &was), "objects: it is there");
  // The disk does not give it: nothing is known of it, so it stays, whatever call fails.
  place.Put("settings.toml", "one");
  for (const char* op : {"open", "fstat", "read"}) {
    const fs::FaultHook hook = [&, op = std::string(op)](const std::string& call, const std::string& path) { return call == op && path == object ? EIO : Quick(call); };
    const fs::ScopedFaults faults(&hook);
    const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now());
    Check(!done.recorded && Has(done.why, "could not be read"), std::string("objects: a version that cannot be read is no bad one: ") + op + ": " + done.why);
    Check(fs::IdentityOf(object, &is) && is == was && Read(object) == "one", std::string("objects: it is left as it is: ") + op);
    Check(ReadHistoryVersion(place.data, HistoryVersion::Kept(Hash("one"))).status == HistoryText::Status::kFailed, "objects: and a reader says that it could not be read");
  }
  Check(recorder.Record(HistoryMoment::kReload, Now()).changes.size() == 1, "objects: when it can be read the change is recorded");
  // A bad one is replaced in one step: something has its name at every moment.
  place.Put("settings.toml", "two");
  Write(place.store + "/objects/" + Hash("two"), "tvo");
  bool gone = false, before_line = false;
  const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
    gone = gone || !There(place.store + "/objects/" + Hash("two"));
    if (op == "write" && path == place.index) before_line = Read(place.store + "/objects/" + Hash("two")) == "two";
    return Quick(op);
  };
  {
    const fs::ScopedFaults faults(&hook);
    Check(recorder.Record(HistoryMoment::kReload, Now()).recorded, "objects: recorded");
  }
  Check(!gone && before_line, "objects: a bad version is replaced by one rename, before the line that names it");
  CheckWhole(place, "objects");
}

// ---- What may go, and when ----

// `folder` cannot be flushed, by its path below the place's root.
fs::FaultHook NoFlush(const Place& place, const std::string& folder) {
  return [at = place.root + folder](const std::string& op, const std::string& path) { return op == "fsync" && path == at ? EIO : Quick(op); };
}

void TestDurable() {
  HistoryLimits limits;
  limits.kept_changes = 1;
  limits.days = 1;
  for (const char* folder : {"/data/config-history", "/data"}) {
    const std::string what = std::string("durable, no flush of ") + folder;
    // The first index.
    {
      const Place place;
      place.Put("settings.toml", "one");
      HistoryRecorder recorder(place.data, place.config);
      const fs::FaultHook hook = NoFlush(place, folder);
      {
        const fs::ScopedFaults faults(&hook);
        const HistoryRecorded done = recorder.Record(HistoryMoment::kStart, Now());
        Check(!done.recorded && Has(done.why, "the disk could not say"), what + ": a first index is not recorded before the disk has it: " + done.why);
        Check(!recorder.Record(HistoryMoment::kReload, Now()).recorded, what + ": and still is not");
      }
      Check(recorder.Record(HistoryMoment::kReload, Now()).recorded, what + ": the next call asks again");
    }
    // A shorter index, in the run that wrote it, in its next calls, and at the next start.
    const Place place;
    HistoryRecorder recorder(place.data, place.config, limits);
    for (const char* text : {"one", "two", "three"}) {
      place.Put("settings.toml", text);
      recorder.Record(HistoryMoment::kReload, Now());
    }
    const auto all_there = [&] {
      for (const char* text : {"one", "two", "three"}) {
        if (!There(place.store + "/objects/" + Hash(text))) return false;
      }
      return true;
    };
    const fs::FaultHook hook = NoFlush(place, folder);
    {
      const fs::ScopedFaults faults(&hook);
      const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now() + 5 * kDay);
      Check(!done.recorded && Has(done.why, "the disk could not say") && all_there(), what + ": no version goes: " + done.why);
      Check(ReadHistory(place.data).index.lines().size() == 2, what + ": the index is shorter");
      Check(!recorder.Record(HistoryMoment::kReload, Now() + 5 * kDay).recorded && all_there(), what + ": nor at the next call");
      HistoryRecorder next(place.data, place.config, limits);
      Check(!next.Record(HistoryMoment::kStart, Now() + 5 * kDay).recorded && all_there(), what + ": nor at the next start");
    }
    const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now() + 5 * kDay);
    Check(done.recorded && done.not_pruned.empty() && !There(place.store + "/objects/" + Hash("one")), what + ": when the disk says it, they go");
    CheckWhole(place, what);
  }
  // Forget: the renamed store is on the disk before a version goes, and what was begun is ended at the next start.
  const Place place;
  HistoryRecorder recorder(place.data, place.config);
  place.Put("settings.toml", "one");
  recorder.Record(HistoryMoment::kStart, Now());
  const fs::FaultHook hook = NoFlush(place, "/data");
  {
    const fs::ScopedFaults faults(&hook);
    Check(!recorder.Forget(Now()).forgotten && There(place.data + "/config-history.forgotten/objects/" + Hash("one")) && !There(place.store), "durable: Forget removes nothing before the disk has the new name");
  }
  place.Put("settings.toml", "two");
  HistoryRecorder next(place.data, place.config);
  const HistoryRecorded done = next.Record(HistoryMoment::kStart, Now());
  Check(done.recorded && done.new_base && !There(place.data + "/config-history.forgotten") && !There(place.store + "/objects/" + Hash("one")), "durable: the next start ends it");
}

// ---- Bounds ----

void TestBounds() {
  const std::string ten(10, 'a');
  {
    // The bytes of a look are the same whether a file was read now or is known; and one that was held for them is looked at again.
    const Place place;
    HistoryLimits limits;
    limits.look_bytes = 25;
    HistoryRecorder recorder(place.data, place.config, limits);
    place.Put("themes/t0", ten + "0");
    place.Put("themes/t1", ten + "1");
    recorder.Record(HistoryMoment::kStart, Now());
    place.Put("themes/t2", ten + "2");
    recorder.Record(HistoryMoment::kReload, Now());
    const std::string held = std::string("held:") + HistoryHeldText(HistoryHeld::kSize);
    Equal(ShowLine(ReadHistory(place.data).index.Change(2)), "edit themes/t2:-/" + held, "bounds: the files that are known count too");
    Check(recorder.Record(HistoryMoment::kReload, Now()).changes.empty(), "bounds: and it stays so");
    place.Drop("themes/t0");
    recorder.Record(HistoryMoment::kReload, Now());
    Equal(ShowLine(ReadHistory(place.data).index.Change(3)), "edit themes/t0:kept/- themes/t2:" + held + "/kept", "bounds: when there is room, a file that was held is kept, though nobody touched it");
    CheckWhole(place, "bounds");
  }
  {
    // Not even one state fits: it is said, and what is there stays.
    const Place place;
    place.Put("themes/t0", ten + "0");
    HistoryRecorder before(place.data, place.config);
    before.Record(HistoryMoment::kStart, Now());
    place.Put("themes/t1", ten + "1");
    const std::map<std::string, std::string> store = Tree(place.data);
    HistoryLimits limits;
    limits.object_bytes = 15;
    HistoryRecorder recorder(place.data, place.config, limits);
    HistoryRecorded done = recorder.Record(HistoryMoment::kStart, Now());
    Check(!done.recorded && Has(done.why, "larger than the history may be") && Tree(place.data) == store, "bounds: files that are too large together: " + done.why);
    const Place fresh;
    fresh.Put("themes/t0", ten + "0");
    fresh.Put("themes/t1", ten + "1");
    done = HistoryRecorder(fresh.data, fresh.config, limits).Record(HistoryMoment::kStart, Now());
    Check(!done.recorded && !There(fresh.index) && fs::ListEntries(fresh.store + "/objects").names.empty(), "bounds: nor is a first base made of them");
    limits = HistoryLimits();
    limits.index_bytes = 200;
    done = HistoryRecorder(fresh.data, fresh.config, limits).Record(HistoryMoment::kStart, Now());
    Check(!done.recorded && Has(done.why, "more files than the history may name") && !There(fresh.index), "bounds: nor one whose names do not fit: " + done.why);
    // Two different states fit each for itself, and not together: the older one goes.
    limits = HistoryLimits();
    limits.object_bytes = 15;
    const Place one;
    HistoryRecorder small(one.data, one.config, limits);
    for (const char* end : {"0", "1", "2"}) {
      one.Put("themes/t", ten + end);
      done = small.Record(HistoryMoment::kReload, Now());
      Check(done.recorded && done.not_pruned.empty(), "bounds: the present state alone: " + done.why + done.not_pruned);
    }
    Check(ReadHistory(one.data).index.lines().size() == 1, "bounds: is what is left");
    CheckWhole(one, "bounds: one state");
  }
  {
    // Files that cannot be looked at now keep their versions, and these count: the state that would be written has to fit, by its bytes and by its names.
    for (const bool by_names : {false, true}) {
      const Place place;
      HistoryLimits limits;
      if (by_names) limits.index_bytes = 1200;
      if (!by_names) limits.object_bytes = 15;
      const std::string some = by_names ? "/" + std::string(200, 'n') : "/t";
      const auto put = [&](const char* folder, const char* end) {
        for (int i = 0; i < (by_names ? 2 : 1); ++i) place.Put(folder + some + std::to_string(i), ten + end);
      };
      put("hooks", "0");
      HistoryRecorder recorder(place.data, place.config, limits);
      Check(recorder.Record(HistoryMoment::kStart, Now()).recorded, "bounds: it fits");
      const std::map<std::string, std::string> store = Tree(place.data);
      put("themes", "1");
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "opendir" && path == place.config + "/hooks" ? EACCES : Quick(op); };
      {
        const fs::ScopedFaults faults(&hook);
        const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now());
        Check(!done.recorded && Has(done.why, by_names ? "more files than the history may name" : "larger than the history may be") && Tree(place.data) == store, "bounds: with what is kept of the others it does not: " + done.why);
      }
      place.Drop("hooks");
      Check(recorder.Record(HistoryMoment::kReload, Now()).recorded && ReadHistory(place.data).index.last_n() == 2, "bounds: and when they are gone it does");
    }
  }
  {
    // A version in the store that got larger than any version is: it is damaged, and is not counted as the size of the files as they are.
    const Place place;
    place.Put("settings.toml", "one");
    place.Put("rules.toml", "r1");
    HistoryRecorder recorder(place.data, place.config);
    recorder.Record(HistoryMoment::kStart, Now());
    const std::string object = place.store + "/objects/" + Hash("one");
    Check(truncate(object.c_str(), 65ll * 1024 * 1024) == 0, "a large file with nothing in it");
    HistoryRecorder next(place.data, place.config);
    int number = 1;
    for (HistoryRecorder* one : {&recorder, &next}) {
      const bool away = one == &next;  // the first knows the file and does not read it; for the second it cannot be read, so only the store has a size of it
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return away && op == "lstat" && path == place.config + "/settings.toml" ? EACCES : Quick(op); };
      const fs::ScopedFaults faults(&hook);
      place.Put("rules.toml", "r" + std::to_string(++number));
      const HistoryRecorded done = one->Record(HistoryMoment::kReload, Now() + 10);
      Check(done.recorded && done.changes.size() == 1 && done.not_pruned.empty() && ReadHistory(place.data).index.lines().size() == static_cast<size_t>(number), "bounds: a damaged version stops nothing, and no change goes for it: " + done.why + done.not_pruned);
    }
    Check(ReadHistoryVersion(place.data, HistoryVersion::Kept(Hash("one"))).status == HistoryText::Status::kNotKept, "bounds: and it is not given");
  }
  {
    // The index cannot be made shorter for a while, and gets full. Then it can: it goes on by itself.
    const Place place;
    HistoryLimits limits;
    limits.index_bytes = 2500;
    limits.spare_index_bytes = 600;
    HistoryRecorder recorder(place.data, place.config, limits);
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "rename" && path.starts_with(place.store + "/.crescent-tmp-") ? EIO : Quick(op); };
    place.Put("settings.toml", "v");
    recorder.Record(HistoryMoment::kStart, Now());
    bool refused = false;
    {
      const fs::ScopedFaults faults(&hook);
      for (int i = 0; i < 40; ++i) {
        place.Put("settings.toml", "v" + std::to_string(i));
        const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now());
        refused = refused || !done.recorded;
        if (!done.recorded) Check(Has(done.why, "full") && Has(done.why, "Input/output error"), "full: it says why: " + done.why);
        Check(Read(place.index).size() <= limits.index_bytes + limits.spare_index_bytes, "full: never over the hard limit");
      }
    }
    Check(refused, "full: it was refused");
    const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, Now());
    Check(done.recorded && done.changes.size() == 1 && done.not_pruned.empty() && Read(place.index).size() <= limits.index_bytes, "full: it is made shorter before anything is added: " + done.why);
    CheckWhole(place, "full");
  }
  {
    // The numbers have one end, everywhere.
    const auto base = [](uint64_t n) { return "{\"at\":5,\"files\":[],\"folder\":\"/c\",\"n\":" + std::to_string(n) + ",\"source\":\"base\",\"v\":1}\n"; };
    Check(ParseHistoryIndex(base(kMaxHistoryNumber)).index.last_n() == kMaxHistoryNumber && ParseHistoryIndex(base(kMaxHistoryNumber + 1)).status == HistoryParse::Status::kDamaged, "numbers: the last one is read, and none after it");
    const Place place;
    place.Put("settings.toml", "one");
    HistoryRecorder(place.data, place.config).Record(HistoryMoment::kStart, Now());
    std::string text = Read(place.index);
    text.replace(text.find("\"n\":1,"), 6, "\"n\":" + std::to_string(kMaxHistoryNumber - 9) + ",");
    Write(place.index, text);
    HistoryRecorder recorder(place.data, place.config);
    int recorded = 0;
    HistoryRecorded done;
    for (; recorded < 30; ++recorded) {
      place.Put("settings.toml", "n" + std::to_string(recorded));
      const std::map<std::string, std::string> before = Tree(place.data);
      done = recorder.Record(HistoryMoment::kReload, Now());
      if (done.recorded) continue;
      Check(Tree(place.data) == before && Has(done.why, "used up"), "numbers: refused before anything is written: " + done.why);
      break;
    }
    Check(recorded > 0 && recorded <= 9 && ReadHistory(place.data).status == HistoryRead::Status::kOk, "numbers: until they are used up, and what is there reads: " + std::to_string(recorded));
    Check(recorder.Forget(Now()).recorded.recorded && ReadHistory(place.data).index.last_n() == 1, "numbers: Forget starts again");
  }
}

// ---- Another process writes the index ----

void TestTwoWriters() {
  // Another recorder comes in at any call of the first. Whatever the moment, the index reads, and has every change.
  int came = 0;
  for (int at = 1; at < 400; ++at) {
    const Place place;
    place.Put("settings.toml", "s1");
    place.Put("rules.toml", "r1");
    HistoryLimits limits;
    limits.kept_changes = 1;
    limits.days = 10;
    HistoryRecorder recorder(place.data, place.config, limits);
    recorder.Record(HistoryMoment::kStart, Now());
    place.Put("settings.toml", "s2");
    recorder.Record(HistoryMoment::kReload, Now() + 1);
    place.Put("settings.toml", "s3");
    recorder.Record(HistoryMoment::kReload, Now() + 9 * kDay);  // the change before it will have to go
    place.Put("settings.toml", "s4");
    int calls = 0;
    std::string where;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      if (++calls == at) {
        where = op + " " + path;
        // The one moment that is left: the file was looked at through its descriptor, and the next call writes. Of two recorders at one time nothing is promised (config_history.h).
        if (op == "write" && path == place.index) return Quick(op);
        const fs::ScopedFaults quick(&g_quick);
        place.Put("rules.toml", "r2");
        HistoryRecorder other(place.data, place.config);
        other.NoteWrite("rules.toml", "r2", HistorySource::kSync);
        Check(other.Record(HistoryMoment::kReload, Now() + 12 * kDay).recorded, "two: the other one records");
      }
      return Quick(op);
    };
    {
      const fs::ScopedFaults faults(&hook);
      recorder.Record(HistoryMoment::kReload, Now() + 12 * kDay);
    }
    const std::string what = "two writers, at call " + std::to_string(at) + " (" + where + ")";
    HistoryRead read = ReadHistory(place.data);
    Check(read.status == HistoryRead::Status::kOk, what + ": the index reads: " + read.why);
    if (calls < at) break;
    if (where == "write " + place.index) continue;
    ++came;
    // Every version that was written down by either is still there.
    bool both = false;
    for (const HistoryLine& line : read.index.lines()) {
      for (const HistoryFile& file : line.files) both = both || (line.source == HistorySource::kSync && file.path == "rules.toml" && file.after.id == Hash("r2"));
    }
    Check(both, what + ": the line of the other one is in it");
    Check(recorder.Record(HistoryMoment::kReload, Now() + 12 * kDay).recorded, what + ": and the first one goes on");
    read = ReadHistory(place.data);
    Check(*read.index.StateAfter(read.index.last_n()) == LookAtConfigFolder(place.config).files, what + ": with the folder as it is");
  }
  Check(came > 40, "two writers: at many calls: " + std::to_string(came));
  // An index of the same length and another text, written into the same file.
  const Place place;
  place.Put("settings.toml", "s1");
  HistoryRecorder recorder(place.data, place.config);
  recorder.Record(HistoryMoment::kStart, Now());
  std::string text = Read(place.index);
  text.replace(text.find(Hash("s1")), 64, Hash("s0"));
  Write(place.index, text);
  recorder.Record(HistoryMoment::kReload, Now());
  const HistoryRead read = ReadHistory(place.data);
  Check(read.status == HistoryRead::Status::kOk && read.index.lines().size() == 2 && read.index.lines()[1].files[0].before.id == Hash("s0"), "two: a changed index of one length is read again: " + read.why);
}

// ---- Notes ----

void TestNotes() {
  const Place place;
  int64_t clock = 50;
  HistoryRecorder recorder(place.data, place.config, HistoryLimits(), [&clock] { return clock; });
  int64_t now = Now();
  std::string settings = "s0";
  place.Put("settings.toml", settings);
  recorder.Record(HistoryMoment::kStart, now);
  // The source of the next change of settings.toml to `text`.
  const auto source = [&](const std::optional<std::string>& text) {
    if (text) place.Put("settings.toml", *text);
    if (!text) place.Drop("settings.toml");
    recorder.Record(HistoryMoment::kReload, now);
    const HistoryRead read = ReadHistory(place.data);
    return std::string(HistorySourceName(read.index.lines().back().source));
  };
  recorder.NoteWrite("settings.toml", "s1", HistorySource::kSettings);
  Equal(source("s1"), "settings", "notes: the write that was noted");
  Equal(source("s2"), "edit", "notes: used once");
  recorder.NoteWrite("settings.toml", "s3", HistorySource::kSync);
  recorder.Record(HistoryMoment::kReload, now);
  Equal(source("mine"), "edit", "notes: another text at the next look is not its source's");
  Equal(source("s3"), "sync", "notes: and the write that was noted is, when it comes");
  recorder.NoteWrite("settings.toml", "s4", HistorySource::kSync);
  recorder.NoteWrite("settings.toml", "s5", HistorySource::kSharedFile);
  Equal(source("s5"), "shared-file", "notes: of two the one that is there");
  Equal(source("s4"), "edit", "notes: and the one before it is over");
  recorder.NoteWrite("settings.toml", "s6", HistorySource::kSync);
  recorder.DropNote("settings.toml");
  Equal(source("s6"), "edit", "notes: taken back");
  recorder.NoteWrite("settings.toml", std::nullopt, HistorySource::kUndo);
  Equal(source(std::nullopt), "undo", "notes: a removal");
  recorder.NoteWrite("settings.toml", SecretText(), HistorySource::kSettings);
  Equal(source(SecretText()), "settings", "notes: a text that is not kept, by its reason and its size");
  source("s7");
  recorder.NoteWrite("settings.toml", SecretText(), HistorySource::kSettings);
  Equal(source(SecretText() + "x"), "edit", "notes: and one of another size is another");
  // The age goes by a clock that nobody sets.
  recorder.NoteWrite("settings.toml", "s8", HistorySource::kSync);
  now += 400 * kDay;
  clock += kHistoryNoteSeconds;
  Equal(source("s8"), "sync", "notes: the clock of the system was set, and the note counts");
  recorder.NoteWrite("settings.toml", "s9", HistorySource::kSync);
  now -= 200 * kDay;
  clock += kHistoryNoteSeconds + 1;
  Equal(source("s9"), "edit", "notes: over in time, though the clock of the system went back");
  // A mod.
  place.Put("mods/example.tidy/manifest.json", "{}");
  recorder.NoteMod("example.tidy", HistorySource::kApproval);
  recorder.Record(HistoryMoment::kReload, now);
  Equal(ShowLine(&ReadHistory(place.data).index.lines().back()), "approval mods/example.tidy:-/mod", "notes: a mod");
  place.Put("mods/example.tidy/manifest.json", "{ }");
  recorder.Record(HistoryMoment::kReload, now);
  Equal(ShowLine(&ReadHistory(place.data).index.lines().back()), "edit mods/example.tidy:mod/mod", "notes: and an edit of it");
}

// ---- The clock of the system goes back ----

void TestClock() {
  const Place place;
  HistoryLimits limits;
  limits.kept_changes = 3;
  HistoryRecorder recorder(place.data, place.config, limits);
  int number = 0;
  const auto change = [&](int64_t at) {
    place.Put("settings.toml", "v" + std::to_string(number++));
    Check(recorder.Record(HistoryMoment::kReload, at).recorded, "clock: recorded");
  };
  Write(place.data + "/config-history.damaged-" + std::to_string(Now() + 3000 * kDay) + "/" + kHistoryAsideMark, kHistoryMarkText);
  change(Now());
  for (int i = 0; i < 5; ++i) change(Now() + 3000 * kDay);  // it is years ahead for a while
  for (int i = 0; i < 5; ++i) change(Now() + 1);
  Check(ReadHistory(place.data).index.lines().size() == 11, "clock: nothing goes yet");
  Check(There(place.data + "/config-history.damaged-" + std::to_string(Now())), "clock: a store that was put aside in years gets the time of now");
  HistoryRecorder(place.data, place.config, limits).Record(HistoryMoment::kStart, Now() + 92 * kDay);
  const HistoryRead read = ReadHistory(place.data);
  Check(read.index.lines().size() == 4 && read.index.lines().front().n == 8, "clock: the changes of the years ahead go with the ones after them: " + std::to_string(read.index.lines().size()));
  Check(!There(place.data + "/config-history.damaged-" + std::to_string(Now())), "clock: and the store that was put aside");
  CheckWhole(place, "clock");
}

// Nothing in the config folder is ever changed: no call that changes something has a path in it.
void TestReadOnly() {
  const Place place;
  place.Put("settings.toml", "1");
  place.Put("mods/example.tidy/manifest.json", "{}");
  std::set<std::string> calls;
  const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
    if (path.starts_with(place.config)) calls.insert(op);
    return Quick(op);
  };
  const fs::ScopedFaults faults(&hook);
  HistoryRecorder recorder(place.data, place.config);
  recorder.Record(HistoryMoment::kStart, Now());
  place.Put("settings.toml", "2");
  recorder.Record(HistoryMoment::kReload, Now());
  recorder.Forget(Now());
  for (const char* op : {"write", "rename", "exchange", "unlink", "rmdir", "mkdir", "chmod", "symlink", "link", "truncate", "fsync"}) Check(!calls.contains(op), std::string("the config folder is only read: ") + op);
  Check(calls.contains("read"), "and it is read");
}

}  // namespace
int main() {
  return RunTests("history", [] {
    Timed("look", TestLook);
    Timed("record", TestRecord);
    Timed("unknown", TestUnknown);
    Timed("secret", TestSecret);
    Timed("short secrets", TestShortSecret);
    Timed("mod handle", TestModHandle);
    Timed("names", TestNames);
    Timed("index", TestIndex);
    Timed("objects", TestObjects);
    Timed("durable", TestDurable);
    Timed("bounds", TestBounds);
    Timed("two writers", TestTwoWriters);
    Timed("notes", TestNotes);
    Timed("clock", TestClock);
    Timed("damage", TestDamage);
    Timed("stops", TestStops);
    Timed("failures in one run", TestFailuresInOneRun);
    Timed("disk full", TestDiskFull);
    Timed("pruning", TestPruning);
    Timed("readers", TestReaders);
    Timed("replaced while read", TestReplacedWhileRead);
    Timed("flush order", TestFlushOrder);
    Timed("forget", TestForget);
    Timed("left alone", TestLeftAlone);
    Timed("forget marked", TestForgetMarked);
    Timed("read only", TestReadOnly);
  });
}
