// Copyright 2026 Crescent Authors. MIT License.
// The theme templates' engine and service on Chromium's real base, a real file system and the real thread pool (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A2).
// Everything lives in temporary folders (home, config, data, app, defaults); nothing of the person's is read or written. What it checks:
//   * a template of the person's themed/ takes the place of the shipped one of the same file name; outputs go to themed/out/ (0600) and nowhere else in the config folder;
//   * no write when nothing changed: the second pass leaves the file's modification time as it was; a check writes nothing and makes nothing;
//   * a target: written where it is bound, atomically; the record in the data folder; the hash rule (a hand edit is left alone and said so; put back, it is written again;
//     a file that equals the new output but is not on the record is not adopted: the person is asked); the person's answers: Replace keeps the old file once (with its mode)
//     and never over another copy, and is not done if the file changed since the question was shown; Leave stops the question until the file changes;
//   * the file rules: the target is looked at again after the new bytes are on disk and before the rename, and a change in that moment is kept (a new file is never
//     clobbered either); a FIFO, a folder or a setuid file is refused, outputs too, without opening it; two targets that lead to one file, a target that is a generated output,
//     a case alias of the app, and a config folder inside the data folder or behind a link into the app are found by file identity and refused;
//   * a check makes and changes nothing, even with an answer in the request; a record that cannot be saved and a local/themed.toml that does not read are said in the status;
//   * each refusal: a path that is not absolute, inside the app, the data folder or the config folder (outside themed/out), a link in the way that leads there, a folder that is
//     not there (and none is made), a file that is a link, a template that is not there, a path another target already writes, a {path:name} this computer does not have;
//   * a template that does not render says where, and the output it last made stays;
//   * atomicity: a failure injected after the new bytes are on disk and before the rename leaves the old file as it was and no temporary file behind (the injected step sees one);
//   * follow = "space" follows the Space in front, and "profile" does not;
//   * the service: the system folders are looked up on the pass's sequence, not the UI thread, and a folder that is not there is not made; a hook that edits its own input is
//     stopped after kThemedHookEchoLimit passes and the status says so; a queued pass does not run after the service is gone, and one in flight finishes only the file
//     it is writing; the person's answers reach the pass; a pass is asked for at startup; asks are collected into one pass that runs no sooner than the delay; a look that changes nothing asks for nothing; a template
//     file or local/themed.toml changed on disk (the config service's stamp) asks for a pass, and the pass's own writes do not; `themed-written` is told only after every file
//     is in place and only when a file was written; a run that may not write (the config service's may_change_files) only checks; the status reaches config-status.json.
// What a real Profile, window, theme editor, hook script and control channel do is in the live checks (docs/implementation-status.md).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/no_destructor.h"
#include "base/run_loop.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/thread_restrictions.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/themed_engine.h"
#include "crescent/themed_service.h"
#include <native/core/config/places.h>
#include <native/core/config/theme_template.h>
#include <native/core/config/themed.h>
#include <native/core/config/themed_status.h>

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include <native/core/fs/fs.h>
#endif

namespace {

namespace config = crescent::config;
using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::ThemedAnswer;
using crescent::ThemedEngine;
using crescent::ThemedHost;
using crescent::ThemedLook;
using crescent::ThemedRunRequest;
using crescent::ThemedService;
using crescent::ThemedServiceOptions;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(10));
    loop.Run();
  }
  return true;
}

// Lets the loop run for `span` and then returns.
void Pause(base::TimeDelta span) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), span);
  loop.Run();
}

bool Write(const base::FilePath& path, const std::string& text) { return base::CreateDirectory(path.DirName()) && base::WriteFile(path, text); }
std::string ReadText(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}

constexpr config::Os ThisOs() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

// The names in a folder, files and folders, not looking inside.
std::vector<std::string> Names(const base::FilePath& folder) {
  std::vector<std::string> names;
  int types = base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES;
#if BUILDFLAG(IS_POSIX)
  types |= base::FileEnumerator::SHOW_SYM_LINKS;
#endif
  base::FileEnumerator all(folder, false, types);
  for (base::FilePath item = all.Next(); !item.empty(); item = all.Next()) names.push_back(item.BaseName().AsUTF8Unsafe());
  return names;
}
bool Has(const std::vector<std::string>& names, const std::string& name) {
  for (const std::string& one : names) {
    if (one == name) return true;
  }
  return false;
}
// Files that are not what was made on purpose: a temporary file left behind.
bool OnlyThese(const base::FilePath& folder, const std::vector<std::string>& allowed) {
  for (const std::string& name : Names(folder)) {
    if (!Has(allowed, name)) return false;
  }
  return true;
}

base::Time ModifiedAt(const base::FilePath& path) {
  base::File::Info info;
  return base::GetFileInfo(path, &info) ? info.last_modified : base::Time();
}

#if BUILDFLAG(IS_POSIX)
int ModeOf(const base::FilePath& path) {
  int mode = 0;
  return base::GetPosixFilePermissions(path, &mode) ? (mode & 0777) : -1;
}
// What lstat says of a file (it is not followed); false when it is not there.
bool StatOf(const base::FilePath& path, struct stat* info) { return lstat(path.value().c_str(), info) == 0; }
#endif

// A look: the colour of the frame and the mode are all the smoke's templates read. Two looks that differ in the frame render differently.
ThemedLook MakeLook(const std::string& name, uint32_t frame, bool light = false) {
  ThemedLook look;
  look.look.light = light;
  look.look.name = name;
  config::TokenValue value;
  value.name = "frame";
  value.color = frame;
  look.look.colors.push_back(value);
  return look;
}
const ThemedLook& Dark() {
  static const base::NoDestructor<ThemedLook> look(MakeLook("Dusk", 0xFF112233));
  return *look;
}
const ThemedLook& Bright() {
  static const base::NoDestructor<ThemedLook> look(MakeLook("Dawn", 0xFFEEDDCC, true));
  return *look;
}
const ThemedLook& Third() {
  static const base::NoDestructor<ThemedLook> look(MakeLook("Mist", 0xFF334455));
  return *look;
}

constexpr char kFrameTemplate[] = "frame {{ crescent_frame }} {{ mode }} {{ name }}\n";

// What the core renders for `text` and `look`: the bytes a pass must write.
std::string Expected(const std::string& text, const ThemedLook& look) {
  const config::RenderedTemplate rendered = config::RenderTemplate(text, config::MakeTemplateColours(look.look, look.palette));
  CHECK(rendered.ok);
  return rendered.output;
}

const config::ThemedTemplateStatus* TemplateOf(const config::ThemedStatus& status, const std::string& output) {
  for (const config::ThemedTemplateStatus& item : status.templates) {
    if (item.output == output) return &item;
  }
  return nullptr;
}
const config::ThemedTargetStatus* TargetOf(const config::ThemedStatus& status, const std::string& name) {
  for (const config::ThemedTargetStatus& item : status.targets) {
    if (item.name == name) return &item;
  }
  return nullptr;
}
// What the person is shown with a question, and so what an answer carries: the target's name, its resolved path, the file's identity and its bytes' hash.
ThemedAnswer AnswerOf(const config::ThemedTargetStatus* target) {
  if (!target) return ThemedAnswer();
  return ThemedAnswer(target->name, target->resolved, target->seen_device, target->seen_inode, target->seen);
}
std::string StateOf(const config::ThemedTargetStatus* target) { return target ? config::ThemedStateName(target->state) : "missing"; }
std::string ReasonOf(const config::ThemedTargetStatus* target) { return target ? config::ThemedReasonCode(target->reason) : "missing"; }

// The folders of one test, all in one temporary folder whose path has no link in it.
struct World {
  World() {
    CHECK(temp.CreateUniqueTempDir());
    root = base::MakeAbsoluteFilePath(temp.GetPath());
    CHECK(!root.empty());
    home = root.AppendASCII("home");
    config_folder = root.AppendASCII("config");
    defaults = root.AppendASCII("defaults");
    app = root.AppendASCII("app");
    data = root.AppendASCII("data");
    record = data.AppendASCII(crescent::kThemedRecordFileName);
    for (const base::FilePath* folder : {&home, &config_folder, &defaults, &app, &data}) CHECK(base::CreateDirectory(*folder));
    CHECK(base::CreateDirectory(home.AppendASCII("Notes")));
#if BUILDFLAG(IS_POSIX)
    base::SetPosixFilePermissions(config_folder, 0700);
#endif
  }

  base::FilePath Shipped(const std::string& file) const { return defaults.AppendASCII("themed").AppendASCII(file); }
  base::FilePath User(const std::string& file) const { return config_folder.AppendASCII("themed").AppendASCII(file); }
  base::FilePath Out(const std::string& file) const { return config_folder.AppendASCII("themed").AppendASCII("out").AppendASCII(file); }
  base::FilePath Targets() const { return config_folder.AppendASCII("local").AppendASCII("themed.toml"); }
  base::FilePath InHome(const std::string& relative) const { return home.Append(base::FilePath::FromUTF8Unsafe(relative)); }
  std::string HomeText(const std::string& relative) const { return "~/" + relative; }

  // local/themed.toml with one [target.<name>] per entry: name, template and path as written.
  void WriteTargets(const std::vector<std::vector<std::string>>& targets, const std::string& follow = std::string()) const {
    std::string text;
    if (!follow.empty()) text += "[themed]\nfollow = \"" + follow + "\"\n\n";
    for (const std::vector<std::string>& target : targets) {
      text += "[target." + target.at(0) + "]\ntemplate = \"" + target.at(1) + "\"\npath = \"" + target.at(2) + "\"\n\n";
    }
    CHECK(Write(Targets(), text));
  }

  ThemedRunRequest Request(const ThemedLook& profile, bool write = true) const {
    ThemedRunRequest request;
    request.config_folder = config_folder;
    request.defaults_folder = defaults;
    request.record_file = record;
    request.data_folder = data;
    request.app_bundle = app;
    request.places.os = ThisOs();
    request.places.home = home.AsUTF8Unsafe();
    request.places.config_folder = config_folder.AsUTF8Unsafe();
    request.profile_look = profile;
    request.write = write;
    return request;
  }

  base::ScopedTempDir temp;
  base::FilePath root, home, config_folder, defaults, app, data, record;
};

// ---- The engine ----

void Overrides() {
  World w;
  CHECK(Write(w.Shipped("colors.css.tpl"), "shipped {{ crescent_frame }}\n"));
  CHECK(Write(w.Shipped("only-shipped.txt.tpl"), "shipped only {{ mode }}\n"));
  CHECK(Write(w.User("colors.css.tpl"), std::string("user ") + kFrameTemplate));
  CHECK(Write(w.User("mine.txt.tpl"), "mine {{ name }}\n"));
  ThemedEngine engine;
  const config::ThemedStatus status = engine.Run(w.Request(Dark()));
  Check(Expected(std::string("user ") + kFrameTemplate, Dark()) == ReadText(w.Out("colors.css")), "a template of themed/ takes the place of the shipped one of the same name");
  Check(TemplateOf(status, "colors.css") && TemplateOf(status, "colors.css")->source == "user", "and the status says it is the person's");
  Check(Expected("shipped only {{ mode }}\n", Dark()) == ReadText(w.Out("only-shipped.txt")), "a shipped template with no copy of the person's is rendered");
  Check(TemplateOf(status, "only-shipped.txt") && TemplateOf(status, "only-shipped.txt")->source == "shipped", "and the status says it is shipped");
  Check(ReadText(w.Out("mine.txt")) == "mine Dusk\n", "a template of the person's own is rendered with the theme's name");
  Check(status.templates.size() == 3, "one entry for each template, the override counted once");
  Check(status.files_written == 3, "three files written");
  Check(!config::ThemedHasProblem(status), "no problem to report");

  // Outputs and nothing else: themed/ holds the person's templates and out/.
  Check(OnlyThese(w.config_folder, {"themed"}), "the only thing made in the config folder is themed/");
  Check(OnlyThese(w.config_folder.AppendASCII("themed"), {"colors.css.tpl", "mine.txt.tpl", "out"}), "and in themed/ only out/");
  Check(OnlyThese(w.config_folder.AppendASCII("themed").AppendASCII("out"), {"colors.css", "only-shipped.txt", "mine.txt"}), "and in out/ only the outputs, no temporary file");
  Check(!base::PathExists(w.defaults.AppendASCII("themed").AppendASCII("out")), "nothing is written in the defaults folder");
#if BUILDFLAG(IS_POSIX)
  Check(ModeOf(w.Out("colors.css")) == 0600, "an output is private to the person (0600)");
  Check(ModeOf(w.config_folder.AppendASCII("themed").AppendASCII("out")) == 0700, "so is out/ (0700)");
#endif
  // The look changes: all three are written again with the new look.
  const config::ThemedStatus second = engine.Run(w.Request(Bright()));
  Check(ReadText(w.Out("mine.txt")) == "mine Dawn\n", "another look writes the output again");
  Check(second.files_written == 3, "all three written again");
}

void NothingToWrite() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  ThemedEngine engine;
  const config::ThemedStatus checked = engine.Run(w.Request(Dark(), /*write=*/false));
  Check(checked.checked && checked.files_written == 0, "a check writes nothing");
  Check(TemplateOf(checked, "a.txt") && TemplateOf(checked, "a.txt")->state == config::ThemedState::kWouldWrite, "and says what it would write");
  Check(!base::PathExists(w.config_folder.AppendASCII("themed").AppendASCII("out")), "a check makes no folder");
  Check(!base::PathExists(w.record), "and no record");
  const config::ThemedStatus first = engine.Run(w.Request(Dark()));
  Check(first.files_written == 1, "the first pass writes");
  const base::Time before = ModifiedAt(w.Out("a.txt"));
  Pause(base::Milliseconds(1100));  // longer than a volume's time stamp
  const config::ThemedStatus again = engine.Run(w.Request(Dark()));
  Check(again.files_written == 0, "a pass that finds the file as it should be writes nothing");
  Check(TemplateOf(again, "a.txt") && TemplateOf(again, "a.txt")->state == config::ThemedState::kUnchanged, "and says unchanged");
  Check(ModifiedAt(w.Out("a.txt")) == before, "the file was not touched");
  Check(checked.checked && !again.checked, "a pass is not a check");
}

#if !BUILDFLAG(IS_WIN)
// On Windows no target is written (WindowsRefusesTargets); the tests of targets are for macOS and Linux.
void Targets() {
  World w;
  CHECK(Write(w.User("note.css.tpl"), kFrameTemplate));
  w.WriteTargets({{"notes", "note.css", w.HomeText("Notes/crescent.css")}});
  ThemedEngine engine;
  const config::ThemedStatus would = engine.Run(w.Request(Dark(), /*write=*/false));
  const config::ThemedTargetStatus* would_notes = TargetOf(would, "notes");
  Check(would_notes && would_notes->state == config::ThemedState::kWouldWrite, "a check says a target would be written");
  Check(!base::PathExists(w.InHome("Notes/crescent.css")) && would.files_written == 0, "and writes neither it nor anything");
  const config::ThemedStatus first = engine.Run(w.Request(Dark()));
  const config::ThemedTargetStatus* notes = TargetOf(first, "notes");
  Check(StateOf(notes) == "written", "a target is written");
  Check(notes && notes->resolved == w.InHome("Notes/crescent.css").AsUTF8Unsafe(), "where ~ says");
  const std::string dark = Expected(kFrameTemplate, Dark());
  Check(ReadText(w.InHome("Notes/crescent.css")) == dark, "with the rendered bytes");
  Check(first.files_written == 2, "the output and the target");
  Check(config::ThemedHookPaths(first).size() == 2 && config::ThemedHookPaths(first).front() == w.Out("note.css").AsUTF8Unsafe(), "the hook is told of the output first, then the target");
  Check(base::PathExists(w.record), "the record is in the data folder");
  Check(OnlyThese(w.InHome("Notes"), {"crescent.css"}), "no temporary file next to the target");
#if BUILDFLAG(IS_POSIX)
  Check(ModeOf(w.InHome("Notes/crescent.css")) == 0644, "a new target is readable by the app that reads it (0644)");
#endif

  // The same look again: nothing is written.
  const config::ThemedStatus same = engine.Run(w.Request(Dark()));
  Check(StateOf(TargetOf(same, "notes")) == "unchanged" && same.files_written == 0, "a target that is as it should be is not written");

  // The look changes: the target follows.
  const config::ThemedStatus bright = engine.Run(w.Request(Bright()));
  Check(StateOf(TargetOf(bright, "notes")) == "written" && ReadText(w.InHome("Notes/crescent.css")) == Expected(kFrameTemplate, Bright()), "a new look rewrites it");

  // A hand edit is left alone, and said so.
  CHECK(Write(w.InHome("Notes/crescent.css"), "my own edit\n"));
  const config::ThemedStatus left = engine.Run(w.Request(Dark()));
  Check(StateOf(TargetOf(left, "notes")) == "left" && ReasonOf(TargetOf(left, "notes")) == "TARGET_CHANGED", "a hand-edited target is left alone and reported");
  Check(ReadText(w.InHome("Notes/crescent.css")) == "my own edit\n", "and keeps the edit");
  Check(!config::ThemedHasProblem(left), "a left file is not a failure");
  Check(left.files_written == 1, "only the output was written");
  const config::ThemedStatus left_again = engine.Run(w.Request(Third()));
  Check(StateOf(TargetOf(left_again, "notes")) == "left", "it stays left through the next looks");

  // Put back as Crescent last wrote it: it is Crescent's again.
  CHECK(Write(w.InHome("Notes/crescent.css"), Expected(kFrameTemplate, Bright())));
  const config::ThemedStatus back = engine.Run(w.Request(Dark()));
  Check(StateOf(TargetOf(back, "notes")) == "written" && ReadText(w.InHome("Notes/crescent.css")) == dark, "a file put back as Crescent wrote it is written again");

  // A file that is exactly what would be written, but is not what Crescent last wrote, is not taken over silently: the person is asked.
  CHECK(Write(w.InHome("Notes/crescent.css"), "other\n"));
  const config::ThemedStatus other = engine.Run(w.Request(Bright()));
  Check(StateOf(TargetOf(other, "notes")) == "left", "(edited again, left)");
  CHECK(Write(w.InHome("Notes/crescent.css"), Expected(kFrameTemplate, Bright())));
  const config::ThemedStatus equal = engine.Run(w.Request(Bright()));
  const config::ThemedTargetStatus* equal_notes = TargetOf(equal, "notes");
  Check(StateOf(equal_notes) == "left" && ReasonOf(equal_notes) == "TARGET_CHANGED", "an edit that equals the new output is still not adopted by itself");
  Check(equal_notes && equal_notes->asking && !equal_notes->seen.empty(), "it is asked about, with the hash of what was seen");
  // Replace over it: nothing to write, so nothing is kept; it is Crescent's from then on.
  ThemedRunRequest adopt = w.Request(Bright());
  adopt.replace = {AnswerOf(equal_notes)};
  const config::ThemedStatus adopted = engine.Run(adopt);
  Check(StateOf(TargetOf(adopted, "notes")) == "unchanged", "when the person says Replace, a file that already holds the output is taken over");
  Check(!base::PathExists(w.InHome("Notes/crescent.css.crescent-bak")), "with no backup of a file that is the same");
  const config::ThemedStatus after_adopt = engine.Run(w.Request(Dark()));
  Check(StateOf(TargetOf(after_adopt, "notes")) == "written", "and is Crescent's from then on");

  // Replace keeps the old file once, with its mode, and never over another copy.
  CHECK(Write(w.InHome("Notes/crescent.css"), "hand made\n"));
#if BUILDFLAG(IS_POSIX)
  CHECK(base::SetPosixFilePermissions(w.InHome("Notes/crescent.css"), 0640));
#endif
  const config::ThemedStatus asked = engine.Run(w.Request(Bright()));
  const config::ThemedTargetStatus* asked_notes = TargetOf(asked, "notes");
#if BUILDFLAG(IS_POSIX)
  struct stat hand_made_info;
  CHECK(StatOf(w.InHome("Notes/crescent.css"), &hand_made_info));
  const ino_t hand_made_inode = hand_made_info.st_ino;
  base::File held(w.InHome("Notes/crescent.css"), base::File::FLAG_OPEN | base::File::FLAG_WRITE);
  CHECK(held.IsValid());
#endif
  const std::string first_seen = asked_notes ? asked_notes->seen : std::string();
  Check(StateOf(asked_notes) == "left" && !first_seen.empty(), "(a hand made file is asked about)");
  ThemedRunRequest replace = w.Request(Bright());
  replace.replace = {AnswerOf(asked_notes)};
  const config::ThemedStatus replaced = engine.Run(replace);
  Check(StateOf(TargetOf(replaced, "notes")) == "written", "Replace writes over a changed file");
  Check(ReadText(w.InHome("Notes/crescent.css.crescent-bak")) == "hand made\n", "and keeps the old file beside it");
#if BUILDFLAG(IS_POSIX)
  // The backup is the old file itself, renamed: the same file (inode) as before, with one name, and not a second name for the new file.
  struct stat backup_info, target_info;
  Check(StatOf(w.InHome("Notes/crescent.css.crescent-bak"), &backup_info) && StatOf(w.InHome("Notes/crescent.css"), &target_info), "(both files are there)");
  Check(backup_info.st_ino == hand_made_inode && backup_info.st_nlink == 1, "the backup is the old file itself, with one name");
  Check(target_info.st_ino != backup_info.st_ino && target_info.st_nlink == 1, "and the new file is another file, not a second name for it");
  // An editor that still holds the old file open can still change it: it is the person's own file. This is said in the manual.
  CHECK(held.WriteAndCheck(0, base::byte_span_from_cstring("HELD!")));
  Check(ReadText(w.InHome("Notes/crescent.css.crescent-bak")) == "HELD!made\n" && ReadText(w.InHome("Notes/crescent.css")) == Expected(kFrameTemplate, Bright()),
        "an editor holding the old file open changes the backup, and not the new file");
  CHECK(held.WriteAndCheck(0, base::byte_span_from_cstring("hand ")));
  held.Close();
#endif
  Check(ReadText(w.InHome("Notes/crescent.css")) == Expected(kFrameTemplate, Bright()), "with the new bytes in place");
#if BUILDFLAG(IS_POSIX)
  Check(ModeOf(w.InHome("Notes/crescent.css.crescent-bak")) == 0640, "the backup has the original's mode");
  Check(ModeOf(w.InHome("Notes/crescent.css")) == 0640, "and the target keeps its mode");
#endif
  CHECK(Write(w.InHome("Notes/crescent.css"), "hand made again\n"));
  const config::ThemedStatus asked_again = engine.Run(w.Request(Dark()));
  ThemedRunRequest replace_again = w.Request(Dark());
  replace_again.replace = {AnswerOf(TargetOf(asked_again, "notes"))};
  const config::ThemedStatus refused = engine.Run(replace_again);
  Check(StateOf(TargetOf(refused, "notes")) == "refused" && ReasonOf(TargetOf(refused, "notes")) == "BACKUP_EXISTS", "Replace over an existing backup is refused");
  Check(ReadText(w.InHome("Notes/crescent.css")) == "hand made again\n" && ReadText(w.InHome("Notes/crescent.css.crescent-bak")) == "hand made\n" &&
            OnlyThese(w.InHome("Notes"), {"crescent.css", "crescent.css.crescent-bak"}),
        "and nothing is touched or made, before anything was written");

  // A target that is no longer in local/themed.toml is forgotten, and a check writes nothing.
  CHECK(base::DeleteFile(w.Targets()));
  const config::ThemedStatus gone = engine.Run(w.Request(Dark()));
  Check(gone.targets.empty(), "a target taken out of the file is no longer listed");
  Check(ReadText(w.InHome("Notes/crescent.css")) == "hand made again\n", "and its file is left as it is");
}

void Refusals() {
  World w;
  CHECK(Write(w.User("note.css.tpl"), kFrameTemplate));
  CHECK(Write(w.Out("keep.txt"), "x"));  // makes themed/out/ so that a target there can be tried
  CHECK(base::CreateDirectory(w.app.AppendASCII("Contents")));
  CHECK(base::CreateDirectory(w.root.AppendASCII("elsewhere")));
  w.WriteTargets({
      {"relative", "note.css", "Notes/x.css"},
      {"dots", "note.css", w.HomeText("Notes/../../x.css")},
      {"inapp", "note.css", w.app.AppendASCII("Contents").AppendASCII("x.css").AsUTF8Unsafe()},
      {"indata", "note.css", w.data.AppendASCII("x.css").AsUTF8Unsafe()},
      {"inconfig", "note.css", w.config_folder.AppendASCII("settings.toml").AsUTF8Unsafe()},
      {"intemplates", "note.css", w.User("evil.tpl").AsUTF8Unsafe()},
      {"inlocal", "note.css", w.Targets().AsUTF8Unsafe()},
      {"noparent", "note.css", w.HomeText("Missing/Folder/x.css")},
      {"notemplate", "nothing.css", w.HomeText("Notes/n.css")},
      {"noplace", "note.css", "{path:nowhere}/x.css"},
      {"first", "note.css", w.HomeText("Notes/same.css")},
      {"second", "note.css", w.InHome("Notes/same.css").AsUTF8Unsafe()},
  });
  ThemedEngine engine;
  const config::ThemedStatus status = engine.Run(w.Request(Dark()));
  Check(ReasonOf(TargetOf(status, "relative")) == "REFUSED_PATH", "a path that is not absolute is refused");
  Check(ReasonOf(TargetOf(status, "dots")) == "REFUSED_PATH", "so is one with .. in it");
  Check(ReasonOf(TargetOf(status, "inapp")) == "REFUSED_PATH" && !base::PathExists(w.app.AppendASCII("Contents").AppendASCII("x.css")), "a file inside the app is refused, and not written");
  Check(ReasonOf(TargetOf(status, "indata")) == "REFUSED_PATH" && !base::PathExists(w.data.AppendASCII("x.css")), "inside the browser's data folder");
  Check(ReasonOf(TargetOf(status, "inconfig")) == "REFUSED_PATH" && !base::PathExists(w.config_folder.AppendASCII("settings.toml")), "inside the config folder");
  Check(ReasonOf(TargetOf(status, "intemplates")) == "REFUSED_PATH" && !base::PathExists(w.User("evil.tpl")), "inside themed/ but not out/ (a template could be planted)");
  Check(ReasonOf(TargetOf(status, "inlocal")) == "REFUSED_PATH", "local/themed.toml itself");
  Check(ReasonOf(TargetOf(status, "noparent")) == "NO_PARENT" && !base::PathExists(w.InHome("Missing")), "a folder that is not there is not made");
  Check(ReasonOf(TargetOf(status, "notemplate")) == "NO_TEMPLATE", "a template that is not there");
  Check(ReasonOf(TargetOf(status, "noplace")) == "NO_PLACE", "a {path:name} this computer does not have");
  Check(StateOf(TargetOf(status, "first")) == "written", "the first of two targets with one path is written");
  Check(ReasonOf(TargetOf(status, "second")) == "DUPLICATE_PATH", "the second is refused");
  Check(config::ThemedHasProblem(status), "refusals are problems in the status");
  for (const config::ThemedTargetStatus& target : status.targets) {
    if (target.name != "first") Check(target.state != config::ThemedState::kWritten, "no refused target was written: " + target.name);
  }
  Check(OnlyThese(w.InHome("Notes"), {"same.css"}), "nothing else was made in the folder");
  Check(OnlyThese(w.app, {"Contents"}) && OnlyThese(w.data, {crescent::kThemedRecordFileName}), "or in the app or the data folder");
  Check(OnlyThese(w.config_folder.AppendASCII("themed"), {"note.css.tpl", "out"}), "themed/ holds the template, the folder of outputs and nothing planted");
}

#if BUILDFLAG(IS_POSIX)
void Links() {
  World w;
  CHECK(Write(w.User("note.css.tpl"), kFrameTemplate));
  const base::FilePath elsewhere = w.root.AppendASCII("elsewhere");
  CHECK(base::CreateDirectory(elsewhere));
  CHECK(Write(elsewhere.AppendASCII("real.css"), "the real file\n"));
  CHECK(symlink(elsewhere.AppendASCII("real.css").value().c_str(), w.InHome("Notes/link.css").value().c_str()) == 0);
  CHECK(symlink(w.app.value().c_str(), w.InHome("toapp").value().c_str()) == 0);
  CHECK(symlink(w.config_folder.value().c_str(), w.InHome("toconfig").value().c_str()) == 0);
  CHECK(symlink(elsewhere.value().c_str(), w.InHome("toelsewhere").value().c_str()) == 0);
  CHECK(Write(elsewhere.AppendASCII("two.css"), "two names\n"));
  CHECK(link(elsewhere.AppendASCII("two.css").value().c_str(), w.InHome("Notes/hard.css").value().c_str()) == 0);
  w.WriteTargets({
      {"link", "note.css", w.HomeText("Notes/link.css")},
      {"hard", "note.css", w.HomeText("Notes/hard.css")},
      {"toapp", "note.css", w.HomeText("toapp/x.css")},
      {"toconfig", "note.css", w.HomeText("toconfig/settings.toml")},
      {"through", "note.css", w.HomeText("toelsewhere/ok.css")},
  });
  ThemedEngine engine;
  const config::ThemedStatus status = engine.Run(w.Request(Dark()));
  Check(ReasonOf(TargetOf(status, "link")) == "TARGET_LINK", "a target that is a symbolic link is refused");
  Check(ReadText(elsewhere.AppendASCII("real.css")) == "the real file\n", "and what it points to is untouched");
  Check(ReasonOf(TargetOf(status, "hard")) == "TARGET_LINK", "a target with another name is refused");
  Check(ReadText(elsewhere.AppendASCII("two.css")) == "two names\n", "and its other name is untouched");
  Check(ReasonOf(TargetOf(status, "toapp")) == "REFUSED_PATH" && Names(w.app).empty(), "a folder that is a link into the app is refused, and the app is untouched");
  Check(ReasonOf(TargetOf(status, "toconfig")) == "REFUSED_PATH" && !base::PathExists(w.config_folder.AppendASCII("settings.toml")), "and one into the config folder");
  Check(StateOf(TargetOf(status, "through")) == "written" && ReadText(elsewhere.AppendASCII("ok.css")) == Expected(kFrameTemplate, Dark()),
        "a folder that is a link to somewhere that is allowed is written through");

  // themed/out is a link: nothing is written through it.
  World v;
  CHECK(Write(v.User("note.css.tpl"), kFrameTemplate));
  const base::FilePath away = v.root.AppendASCII("away");
  CHECK(base::CreateDirectory(away));
  CHECK(symlink(away.value().c_str(), v.config_folder.AppendASCII("themed").AppendASCII("out").value().c_str()) == 0);
  const config::ThemedStatus linked = ThemedEngine().Run(v.Request(Dark()));
  Check(Names(away).empty(), "an out/ that is a link is not written through");
  Check(TemplateOf(linked, "note.css") && TemplateOf(linked, "note.css")->state == config::ThemedState::kRefused, "and its output is refused");
  Check(!linked.warnings.empty(), "with a warning");

  // An output that is a link is refused, and what it points to is untouched.
  World u;
  CHECK(Write(u.User("note.css.tpl"), kFrameTemplate));
  CHECK(base::CreateDirectory(u.config_folder.AppendASCII("themed").AppendASCII("out")));
  CHECK(Write(u.root.AppendASCII("victim.css"), "victim\n"));
  CHECK(symlink(u.root.AppendASCII("victim.css").value().c_str(), u.Out("note.css").value().c_str()) == 0);
  const config::ThemedStatus output_link = ThemedEngine().Run(u.Request(Dark()));
  Check(ReadText(u.root.AppendASCII("victim.css")) == "victim\n", "an output that is a link is not written through");
  Check(TemplateOf(output_link, "note.css") && TemplateOf(output_link, "note.css")->state == config::ThemedState::kRefused, "and is refused");
}
#endif

void TemplateErrors() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), "good {{ mode }}\n"));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  ThemedEngine engine;
  const config::ThemedStatus first = engine.Run(w.Request(Dark()));
  Check(StateOf(TargetOf(first, "t")) == "written", "the template and its target are written");
  CHECK(Write(w.User("a.txt.tpl"), "good\nbad {{ nothing_like_this }}\n"));
  const config::ThemedStatus bad = engine.Run(w.Request(Bright()));
  const config::ThemedTemplateStatus* item = TemplateOf(bad, "a.txt");
  Check(item && !item->ok && item->line == 2 && item->column > 0 && !item->error.empty(), "a template that does not render says where");
  Check(ReadText(w.Out("a.txt")) == "good dark\n", "its last good output stays");
  Check(ReadText(w.InHome("Notes/a.txt")) == "good dark\n", "and so does its target");
  Check(StateOf(TargetOf(bad, "t")) == "left" && ReasonOf(TargetOf(bad, "t")) == "TEMPLATE_ERROR", "the target says why it was left");
  Check(config::ThemedHasProblem(bad), "a template error is a problem");
  Check(bad.files_written == 0, "nothing written");
  CHECK(Write(w.User("big.txt.tpl"), std::string(config::kMaxThemeTemplateBytes + 10, 'x')));
  const config::ThemedStatus big = engine.Run(w.Request(Bright()));
  Check(TemplateOf(big, "big.txt") && !TemplateOf(big, "big.txt")->ok && !base::PathExists(w.Out("big.txt")), "a template over the size limit is not rendered");
  CHECK(Write(w.User("a.txt.tpl"), "good {{ mode }}\n"));
  const config::ThemedStatus fixed = engine.Run(w.Request(Bright()));
  Check(ReadText(w.Out("a.txt")) == "good light\n" && StateOf(TargetOf(fixed, "t")) == "written", "mended, it is written again");

  // A template that is gone leaves its output, and a target of it says so.
  CHECK(base::DeleteFile(w.User("a.txt.tpl")));
  const config::ThemedStatus gone = engine.Run(w.Request(Bright()));
  Check(ReasonOf(TargetOf(gone, "t")) == "NO_TEMPLATE", "a target of a template that is gone is refused");

  // local/themed.toml that does not parse: a warning, and no target is written.
  World v;
  CHECK(Write(v.User("a.txt.tpl"), "x {{ mode }}\n"));
  CHECK(Write(v.Targets(), "[target.t\ntemplate = \"a.txt\"\n"));
  const config::ThemedStatus unreadable = ThemedEngine().Run(v.Request(Dark()));
  Check(unreadable.targets.empty() && !unreadable.targets_error.empty(), "a local/themed.toml that does not read writes no target and says so");
  Check(config::ThemedHasProblem(unreadable), "as an error of its own, which is a problem");
  Check(ReadText(v.Out("a.txt")) == "x dark\n", "the outputs are still written");
}

void Atomic() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  ThemedEngine engine;
  engine.Run(w.Request(Dark()));
  const std::string old_text = Expected(kFrameTemplate, Dark());
  Check(ReadText(w.Out("a.txt")) == old_text && ReadText(w.InHome("Notes/a.txt")) == old_text, "(the old files are in place)");

  // The output's write fails after its bytes are written and flushed, before the rename.
  int calls = 0;
  std::vector<std::string> seen;
  engine.SetBeforeRenameForTesting(base::BindLambdaForTesting([&](const base::FilePath& destination) {
    ++calls;
    seen = Names(destination.DirName());
    return false;
  }));
  const config::ThemedStatus failed = engine.Run(w.Request(Bright()));
  Check(calls >= 1, "the hook between the write and the rename ran");
  Check(seen.size() == 2, "and saw the old file and a temporary one beside it");
  Check(ReadText(w.Out("a.txt")) == old_text, "a failure there leaves the old output as it was");
  Check(OnlyThese(w.config_folder.AppendASCII("themed").AppendASCII("out"), {"a.txt"}), "with no temporary file left");
  Check(TemplateOf(failed, "a.txt") && TemplateOf(failed, "a.txt")->state == config::ThemedState::kFailed && TemplateOf(failed, "a.txt")->reason == config::ThemedReason::kWriteFailed,
        "the status says it failed");
  Check(config::ThemedHasProblem(failed) && failed.files_written == 0, "a problem, and nothing written");
  Check(StateOf(TargetOf(failed, "t")) != "written" && ReadText(w.InHome("Notes/a.txt")) == old_text, "the target's write failed too, and the old target is as it was");

  // The target's write fails, the output's does not.
  const base::FilePath target = w.InHome("Notes/a.txt");
  engine.SetBeforeRenameForTesting(base::BindLambdaForTesting([&](const base::FilePath& destination) { return destination != target; }));
  const config::ThemedStatus target_failed = engine.Run(w.Request(Bright()));
  Check(ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Bright()), "the output is written");
  Check(StateOf(TargetOf(target_failed, "t")) == "failed" && ReasonOf(TargetOf(target_failed, "t")) == "WRITE_FAILED", "the target's failure is reported");
  Check(ReadText(target) == old_text && OnlyThese(w.InHome("Notes"), {"a.txt"}), "the old target is as it was, with no temporary file");
  // Cleared, the next pass writes it.
  engine.SetBeforeRenameForTesting(base::RepeatingCallback<bool(const base::FilePath&)>());
  const config::ThemedStatus mended = engine.Run(w.Request(Bright()));
  Check(StateOf(TargetOf(mended, "t")) == "written" && ReadText(target) == Expected(kFrameTemplate, Bright()), "and when it works the target is written");

  // Replace: the backup is written first; if the target's write fails the old file is still there too.
  CHECK(Write(target, "hand\n"));
  engine.SetBeforeRenameForTesting(base::RepeatingCallback<bool(const base::FilePath&)>());
  const config::ThemedStatus hand_asked = engine.Run(w.Request(Dark()));
  engine.SetBeforeRenameForTesting(base::BindLambdaForTesting([&](const base::FilePath& destination) { return destination != target; }));
  ThemedRunRequest replace = w.Request(Dark());
  replace.replace = {AnswerOf(TargetOf(hand_asked, "t"))};
  const config::ThemedStatus replaced = engine.Run(replace);
  Check(StateOf(TargetOf(replaced, "t")) == "failed" && ReadText(target) == "hand\n", "a Replace that fails leaves the old file in place");
  Check(!base::PathExists(w.InHome("Notes/a.txt.crescent-bak")) && OnlyThese(w.InHome("Notes"), {"a.txt"}), "and takes no backup with it, and no temporary file");
}

#endif  // !IS_WIN

#if BUILDFLAG(IS_WIN)
// Crescent writes no file outside its own folder on Windows yet: every target is refused, with a reason of its own. The outputs are written.
void WindowsRefusesTargets() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  const config::ThemedStatus status = ThemedEngine().Run(w.Request(Dark()));
  Check(StateOf(TargetOf(status, "t")) == "refused" && ReasonOf(TargetOf(status, "t")) == "NOT_ON_THIS_SYSTEM", "a target is refused, with a reason of its own");
  Check(!base::PathExists(w.InHome("Notes/a.txt")) && Names(w.InHome("Notes")).empty(), "and nothing is written there");
  Check(ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "the output is written");
}
#endif

void Follow() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  ThemedEngine engine;
  ThemedRunRequest request = w.Request(Dark());
  request.space_look = Bright();
  const config::ThemedStatus by_default = engine.Run(request);
  Check(by_default.follow == "profile" && ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "by default the Profile's theme is followed, not the Space's");
  w.WriteTargets({}, "space");
  const config::ThemedStatus space = engine.Run(request);
  Check(space.follow == "space" && ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Bright()), "follow = \"space\" follows the Space in front");
  request.space_look.reset();
  engine.Run(request);
  Check(ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "with no Space shown the Profile's is used");
  w.WriteTargets({}, "profile");
  request.space_look = Third();
  engine.Run(request);
  Check(ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "follow = \"profile\" ignores the Space");
}

#if !BUILDFLAG(IS_WIN)
void OnlyOne() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  CHECK(Write(w.User("b.txt.tpl"), "b {{ mode }}\n"));
  w.WriteTargets({{"ta", "a.txt", w.HomeText("Notes/a.txt")}, {"tb", "b.txt", w.HomeText("Notes/b.txt")}});
  ThemedEngine engine;
  ThemedRunRequest request = w.Request(Dark());
  request.only = "a.txt.tpl";
  const config::ThemedStatus status = engine.Run(request);
  Check(status.templates.size() == 1 && status.targets.size() == 1 && status.targets.front().name == "ta", "a run of one template lists it and the targets that use it");
  Check(base::PathExists(w.Out("a.txt")) && !base::PathExists(w.Out("b.txt")) && !base::PathExists(w.InHome("Notes/b.txt")), "and writes only those");
  request.only = "nothing.txt";
  const config::ThemedStatus none = engine.Run(request);
  Check(none.templates.size() == 1 && none.templates.front().source == "none" && config::ThemedHasProblem(none), "a template that is not there is a problem, not a silent no-op");
}

// A target is looked at again after the new bytes are on disk and before the rename: what an editor or a sync tool did in that moment is kept.
void StaleChecks() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  ThemedEngine engine;
  engine.Run(w.Request(Dark()));
  const base::FilePath target = w.InHome("Notes/a.txt");
  engine.SetBeforeRenameForTesting(base::BindLambdaForTesting([&](const base::FilePath& destination) {
    if (destination == target) CHECK(Write(target, "edited at the wrong moment\n"));
    return true;
  }));
  const config::ThemedStatus status = engine.Run(w.Request(Bright()));
  Check(StateOf(TargetOf(status, "t")) == "left" && ReasonOf(TargetOf(status, "t")) == "TARGET_CHANGED", "a target edited between the judgement and the rename is given up");
  Check(ReadText(target) == "edited at the wrong moment\n", "and the edit is kept");
  Check(OnlyThese(w.InHome("Notes"), {"a.txt"}), "with no temporary file or backup");
  Check(ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Bright()), "the output, which was not touched, is written");

  // The same with an editor that saves by renaming a new file over the target.
  CHECK(Write(target, Expected(kFrameTemplate, Dark())));  // what Crescent last wrote: it is Crescent's again
  engine.SetBeforeRenameForTesting(base::BindLambdaForTesting([&](const base::FilePath& destination) {
    if (destination == target) {
      const base::FilePath editor_temp = w.InHome("Notes/.editor-swap");
      CHECK(Write(editor_temp, "saved by renaming\n"));
      CHECK(base::ReplaceFile(editor_temp, target, nullptr));
    }
    return true;
  }));
  const config::ThemedStatus renamed = engine.Run(w.Request(Bright()));
  Check(StateOf(TargetOf(renamed, "t")) == "left" && ReasonOf(TargetOf(renamed, "t")) == "TARGET_CHANGED", "a file renamed over it in that moment is given up too");
  Check(ReadText(target) == "saved by renaming\n", "and kept");

  // A target that was not there is published without clobbering a file that appears in that moment.
  World v;
  CHECK(Write(v.User("a.txt.tpl"), kFrameTemplate));
  v.WriteTargets({{"t", "a.txt", v.HomeText("Notes/new.txt")}});
  const base::FilePath fresh = v.InHome("Notes/new.txt");
  ThemedEngine other;
  other.SetBeforeRenameForTesting(base::BindLambdaForTesting([&](const base::FilePath& destination) {
    if (destination == fresh) CHECK(Write(fresh, "made by someone else\n"));
    return true;
  }));
  const config::ThemedStatus appeared = other.Run(v.Request(Dark()));
  Check(StateOf(TargetOf(appeared, "t")) == "left" && ReasonOf(TargetOf(appeared, "t")) == "TARGET_CHANGED", "a file that appears where the target was not is not clobbered");
  Check(ReadText(fresh) == "made by someone else\n" && OnlyThese(v.InHome("Notes"), {"new.txt"}), "it is kept, and no temporary file is left");
}

#if BUILDFLAG(IS_POSIX)
// What kind of file it is is decided without opening it: a FIFO would block the open.
void FileKinds() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  CHECK(Write(w.Out("keep.txt"), "x"));
  CHECK(mkfifo(w.InHome("Notes/fifo.txt").value().c_str(), 0644) == 0);
  CHECK(base::CreateDirectory(w.InHome("Notes/folder.txt")));
  CHECK(Write(w.InHome("Notes/setuid.txt"), "set-user-id\n"));
  CHECK(chmod(w.InHome("Notes/setuid.txt").value().c_str(), 04644) == 0);
  w.WriteTargets({
      {"fifo", "a.txt", w.HomeText("Notes/fifo.txt")},
      {"folder", "a.txt", w.HomeText("Notes/folder.txt")},
      {"setuid", "a.txt", w.HomeText("Notes/setuid.txt")},
  });
  CHECK(mkfifo(w.Out("a.txt").value().c_str(), 0600) == 0);  // the output itself is a FIFO
  ThemedEngine engine;
  const config::ThemedStatus status = engine.Run(w.Request(Dark()));
  Check(StateOf(TargetOf(status, "fifo")) == "refused" && ReasonOf(TargetOf(status, "fifo")) == "TARGET_LINK", "a FIFO is refused as a target, and was not opened");
  Check(StateOf(TargetOf(status, "folder")) == "refused" && ReasonOf(TargetOf(status, "folder")) == "TARGET_LINK", "so is a folder");
  Check(StateOf(TargetOf(status, "setuid")) == "refused" && ReasonOf(TargetOf(status, "setuid")) == "TARGET_UNSAFE", "so is a file with the set-user-id bit");
  Check(ReadText(w.InHome("Notes/setuid.txt")) == "set-user-id\n", "and it is untouched");
  Check(TemplateOf(status, "a.txt") && TemplateOf(status, "a.txt")->state == config::ThemedState::kRefused, "an output that is a FIFO is refused too");
  struct stat info;
  Check(lstat(w.Out("a.txt").value().c_str(), &info) == 0 && S_ISFIFO(info.st_mode), "and is still a FIFO");
}

// "Inside" and "the same file" are judged by file identity, not by the text of the path.
void Aliases() {
  World w;
  CHECK(Write(w.User("note.css.tpl"), kFrameTemplate));
  CHECK(base::CreateDirectory(w.app.AppendASCII("Contents")));
  CHECK(base::CreateDirectory(w.root.AppendASCII("elsewhere")));
  CHECK(symlink(w.root.AppendASCII("elsewhere").value().c_str(), w.InHome("toelsewhere").value().c_str()) == 0);
  CHECK(Write(w.Out("note.css"), "an old output\n"));
  CHECK(symlink(w.config_folder.AppendASCII("themed").AppendASCII("out").value().c_str(), w.InHome("toout").value().c_str()) == 0);
  w.WriteTargets({
      {"one", "note.css", w.HomeText("toelsewhere/same.css")},
      {"two", "note.css", w.root.AppendASCII("elsewhere").AppendASCII("same.css").AsUTF8Unsafe()},
      {"output", "note.css", w.HomeText("toout/note.css")},
  });
  // On a volume that does not tell the case of a name (macOS by default) the app has another spelling too.
  const base::FilePath shouted = w.root.AppendASCII("APP").AppendASCII("Contents");
  const bool case_blind = base::PathExists(shouted);
  ThemedEngine engine;
  const config::ThemedStatus status = engine.Run(w.Request(Dark()));
  Check(StateOf(TargetOf(status, "one")) == "written", "(the first of two names for one file is written)");
  Check(ReasonOf(TargetOf(status, "two")) == "DUPLICATE_PATH" && Names(w.root.AppendASCII("elsewhere")) == std::vector<std::string>{"same.css"},
        "the second name, which leads to the same file by another path, is refused before anything is written for it");
  Check(ReasonOf(TargetOf(status, "output")) == "DUPLICATE_PATH" && ReadText(w.Out("note.css")) == Expected(kFrameTemplate, Dark()),
        "a target that is a file Crescent writes in themed/out/, by a link, is refused with a reason");
  if (case_blind) {
    World v;
    CHECK(Write(v.User("note.css.tpl"), kFrameTemplate));
    CHECK(base::CreateDirectory(v.app.AppendASCII("Contents")));
    v.WriteTargets({{"inapp", "note.css", v.root.AppendASCII("APP").AppendASCII("Contents").AppendASCII("x.css").AsUTF8Unsafe()}});
    const config::ThemedStatus shouted_status = ThemedEngine().Run(v.Request(Dark()));
    Check(ReasonOf(TargetOf(shouted_status, "inapp")) == "REFUSED_PATH" && Names(v.app.AppendASCII("Contents")).empty(), "the app under another spelling of its name is still the app");
  }

  // A target spelled with other capitals is the same file: its record is kept (compared by identity, not by the text of the path).
  World z;
  CHECK(Write(z.User("note.css.tpl"), kFrameTemplate));
  z.WriteTargets({{"t", "note.css", z.HomeText("Notes/crescent.css")}});
  ThemedEngine respell;
  respell.Run(z.Request(Dark()));
  if (base::PathExists(z.home.AppendASCII("NOTES"))) {
    z.WriteTargets({{"t", "note.css", z.HomeText("NOTES/crescent.css")}});
    const config::ThemedStatus respelled = respell.Run(z.Request(Bright()));
    Check(StateOf(TargetOf(respelled, "t")) == "written" && ReadText(z.InHome("Notes/crescent.css")) == Expected(kFrameTemplate, Bright()),
          "a target spelled with other capitals is the same file: it is written, not asked about");
  }

  // A config folder that is inside the data folder, or behind a link into the app, is not written to.
  World x;
  CHECK(Write(x.data.AppendASCII("cfg").AppendASCII("themed").AppendASCII("a.txt.tpl"), kFrameTemplate));
  ThemedRunRequest inside = x.Request(Dark());
  inside.config_folder = x.data.AppendASCII("cfg");
  const config::ThemedStatus in_data = ThemedEngine().Run(inside);
  Check(!base::PathExists(x.data.AppendASCII("cfg").AppendASCII("themed").AppendASCII("out")) && !in_data.warnings.empty(), "a config folder inside the browser's data folder gets no outputs, and a warning");
  // The folder is judged before anything is made in it: with no themed/ there, none is made, and no out/ either.
  World y;
  CHECK(Write(y.Shipped("s.txt.tpl"), "s {{ mode }}\n"));
  ThemedRunRequest bare = y.Request(Dark());
  bare.config_folder = y.data.AppendASCII("cfg2");
  CHECK(base::CreateDirectory(bare.config_folder));
  const config::ThemedStatus bare_status = ThemedEngine().Run(bare);
  Check(Names(bare.config_folder).empty() && !bare_status.warnings.empty(), "a config folder inside the data folder, with no themed/, gets no themed/ and no out/, and a warning");
  CHECK(base::CreateDirectory(x.app.AppendASCII("Contents").AppendASCII("cfg").AppendASCII("themed")));
  CHECK(Write(x.app.AppendASCII("Contents").AppendASCII("cfg").AppendASCII("themed").AppendASCII("a.txt.tpl"), kFrameTemplate));
  CHECK(symlink(x.app.AppendASCII("Contents").AppendASCII("cfg").value().c_str(), x.root.AppendASCII("cfglink").value().c_str()) == 0);
  ThemedRunRequest behind = x.Request(Dark());
  behind.config_folder = x.root.AppendASCII("cfglink");
  const config::ThemedStatus in_app = ThemedEngine().Run(behind);
  Check(Names(x.app.AppendASCII("Contents").AppendASCII("cfg").AppendASCII("themed")) == std::vector<std::string>{"a.txt.tpl"} && !in_app.warnings.empty(),
        "a config folder behind a link into the app gets no outputs, and a warning");
}
#endif

// The person's answers.
void Answers() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  const base::FilePath target = w.InHome("Notes/a.txt");
  CHECK(Write(target, "hand\n"));
  ThemedEngine engine;
  const config::ThemedStatus first = engine.Run(w.Request(Dark()));
  const config::ThemedTargetStatus* asked = TargetOf(first, "t");
  Check(StateOf(asked) == "left" && asked->asking && !asked->seen.empty(), "an existing file with no record is asked about, not adopted");
  const std::string seen = asked ? asked->seen : std::string();
  const ThemedAnswer first_answer = AnswerOf(asked);

  // Leave: kept, and not asked again.
  ThemedRunRequest leave = w.Request(Dark());
  leave.leave = {AnswerOf(asked)};
  const config::ThemedStatus left = engine.Run(leave);
  Check(StateOf(TargetOf(left, "t")) == "left" && !TargetOf(left, "t")->asking, "Leave keeps the file and the question stops");
  const config::ThemedStatus later = engine.Run(w.Request(Bright()));
  Check(StateOf(TargetOf(later, "t")) == "left" && !TargetOf(later, "t")->asking, "through the next looks too");
  Check(ReadText(target) == "hand\n", "the file is as it was");
  CHECK(Write(target, "hand again\n"));
  const config::ThemedStatus changed = engine.Run(w.Request(Bright()));
  Check(StateOf(TargetOf(changed, "t")) == "left" && TargetOf(changed, "t")->asking && TargetOf(changed, "t")->seen != seen, "when the file changes again, it is asked about again");

  // A Replace for what was seen before is not used.
  ThemedRunRequest stale = w.Request(Dark());
  stale.replace = {first_answer};
  const config::ThemedStatus refused = engine.Run(stale);
  Check(StateOf(TargetOf(refused, "t")) == "left" && ReadText(target) == "hand again\n" && !base::PathExists(w.InHome("Notes/a.txt.crescent-bak")),
        "a Replace is not done if the file changed since the question was shown: nothing is written, and no backup");
  ThemedRunRequest fresh = w.Request(Dark());
  fresh.replace = {AnswerOf(TargetOf(changed, "t"))};
  const config::ThemedStatus replaced = engine.Run(fresh);
  Check(StateOf(TargetOf(replaced, "t")) == "written" && ReadText(w.InHome("Notes/a.txt.crescent-bak")) == "hand again\n", "one for what is there now is done, and keeps the old file");
}

// A check, an answer in it or not, makes and changes nothing.
void CheckTouchesNothing() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}, {"fresh", "a.txt", w.HomeText("Notes/fresh.txt")}});
  const base::FilePath target = w.InHome("Notes/a.txt");
  CHECK(Write(target, "hand\n"));
  ThemedEngine engine;
  const config::ThemedStatus first = engine.Run(w.Request(Dark(), /*write=*/false));
  Check(base::PathExists(w.config_folder.AppendASCII("themed")) && !base::PathExists(w.config_folder.AppendASCII("themed").AppendASCII("out")), "(a check made no folder)");
  const ThemedAnswer answer = AnswerOf(TargetOf(first, "t"));
  const auto snapshot = [&] {
    std::string text;
    for (const base::FilePath& folder : {w.config_folder, w.config_folder.AppendASCII("themed"), w.data, w.InHome("Notes"), w.home}) {
      for (const std::string& name : Names(folder)) text += folder.AsUTF8Unsafe() + "/" + name + "\n";
    }
    return text + ReadText(target);
  };
  const std::string before = snapshot();
  ThemedRunRequest check = w.Request(Dark(), /*write=*/false);
  check.replace = {answer};
  check.leave = {answer};
  const config::ThemedStatus status = engine.Run(check);
  const config::ThemedStatus after = engine.Run(w.Request(Dark(), /*write=*/false));
  Check(snapshot() == before, "a check, with a Replace and a Leave in it, makes no output, target, record, backup or folder, and changes no file");
  Check(StateOf(TargetOf(status, "t")) == "would-write", "with a Replace it says that it would write");
  Check(StateOf(TargetOf(after, "t")) == "left" && TargetOf(after, "t")->asking, "neither answer was recorded: it still asks");
  Check(StateOf(TargetOf(status, "fresh")) == "would-write", "a target that is not there would be written");
}

// A record that cannot be saved is said, and a pass still writes.
void RecordFailure() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  CHECK(Write(w.data.AppendASCII("not-a-folder"), "file\n"));
  ThemedRunRequest request = w.Request(Dark());
  request.record_file = w.data.AppendASCII("not-a-folder").AppendASCII("record.json");
  const config::ThemedStatus status = ThemedEngine().Run(request);
  Check(StateOf(TargetOf(status, "t")) == "written", "the target is written");
  Check(status.record_failed && config::ThemedHasProblem(status), "and the status says it could not be recorded");
}

// A volume without a rename that does not replace: a new file is linked into place, and its first name could not be removed. It is written, and the next pass takes the
// name away before it looks at the files, so neither the output nor the target is refused as a file with two names.
void SecondNames() {
  if (!crescent::fs::FaultsAvailable()) return;
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  const base::FilePath out = w.config_folder.AppendASCII("themed").AppendASCII("out");
  bool faulty = true;
  const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
    if (!faulty || path.find("/.crescent-tmp-") == std::string::npos) return 0;
    return op == "rename" ? ENOTSUP : op == "unlink" ? EIO : 0;
  };
  const crescent::fs::ScopedFaults faults(&hook);
  const config::ThemedStatus first = ThemedEngine().Run(w.Request(Dark()));
  Check(StateOf(TargetOf(first, "t")) == "written" && first.files_written == 2, "both new files are written by a link");
  Check(Names(out).size() == 2 && Names(w.InHome("Notes")).size() == 2, "and each still has the temporary name too");
  Check(first.warnings.size() == 2, "which the status says for each");
  const config::ThemedStatus again = ThemedEngine().Run(w.Request(Bright()));
  Check(StateOf(TargetOf(again, "t")) == "refused" && ReasonOf(TargetOf(again, "t")) == "TARGET_LINK", "while the name cannot be removed the target is refused");
  faulty = false;
  Check(ThemedEngine().Run(w.Request(Bright(), false)).checked && Names(w.InHome("Notes")).size() == 2, "a check takes no name away");
  const config::ThemedStatus mended = ThemedEngine().Run(w.Request(Bright()));
  Check(OnlyThese(out, {"a.txt"}) && OnlyThese(w.InHome("Notes"), {"a.txt"}), "the next pass takes the second names away");
  Check(StateOf(TargetOf(mended, "t")) == "written" && ReadText(w.InHome("Notes/a.txt")) == Expected(kFrameTemplate, Bright()), "and then writes the target");
  Check(ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Bright()), "and the output");
  Check(ReadText(w.record).find("second_names") == std::string::npos, "and forgets the names");
}

// Between the last look at a target and the exchange, the person edits it, changes its mode, or swaps it for a link: each is kept, and the pass says it was changed.
void LastMoment() {
  enum class Change { kEdit, kMode, kLink };
  for (const Change change : {Change::kEdit, Change::kMode, Change::kLink}) {
    World w;
    CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
    w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
    const base::FilePath target = w.InHome("Notes/a.txt");
    const base::FilePath real = w.root.AppendASCII("real.css");
    const std::string old_text = Expected(kFrameTemplate, Dark());
    CHECK(Write(real, old_text));
    ThemedEngine engine;
    engine.Run(w.Request(Dark()));
    Check(ReadText(target) == old_text && ModeOf(target) == 0644, "(the target is Crescent's, mode 0644)");
    int calls = 0;
    engine.SetBeforePublishForTesting(base::BindLambdaForTesting([&](const base::FilePath& destination) {
      if (destination != target) return true;
      ++calls;
      if (change == Change::kEdit) CHECK(Write(target, "edited at the last moment\n"));
      if (change == Change::kMode) CHECK(base::SetPosixFilePermissions(target, 0600));
      if (change == Change::kLink) {
        CHECK(base::DeleteFile(target));
        CHECK(symlink(real.value().c_str(), target.value().c_str()) == 0);
      }
      return true;
    }));
    const config::ThemedStatus status = engine.Run(w.Request(Bright()));
    const std::string what = change == Change::kEdit ? "an edit" : change == Change::kMode ? "a change of mode" : "a swap for a link";
    Check(calls == 1, "(the hook before the exchange ran once) " + what);
    Check(StateOf(TargetOf(status, "t")) == "left" && ReasonOf(TargetOf(status, "t")) == "TARGET_CHANGED", what + " between the last look and the exchange is given up");
    Check(OnlyThese(w.InHome("Notes"), {"a.txt"}), "with no temporary file or backup left: " + what);
    if (change == Change::kEdit) Check(ReadText(target) == "edited at the last moment\n", "the person's bytes are kept");
    if (change == Change::kMode) Check(ReadText(target) == old_text && ModeOf(target) == 0600, "the person's mode is kept");
    if (change == Change::kLink) {
      Check(base::IsLink(target) && ReadText(real) == old_text, "the link is kept, and what it points to is untouched");
    }
    Check(ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Bright()), "the output, which was not in question, is written: " + what);
  }
}

// An answer is about one file: the name, the resolved path, the file itself (device and inode) and its bytes. If any of them is not what the question showed, the answer is
// not used and the question comes back.
void AnswersAreAboutOneFile() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  const base::FilePath first = w.InHome("Notes/a.txt");
  const base::FilePath second = w.InHome("Notes/b.txt");
  CHECK(Write(first, "hand\n"));
  CHECK(Write(second, "hand\n"));
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  ThemedEngine engine;
  const config::ThemedStatus asked = engine.Run(w.Request(Dark()));
  const ThemedAnswer answer = AnswerOf(TargetOf(asked, "t"));
  Check(!answer.path.empty() && answer.device != 0 && answer.inode != 0 && !answer.seen.empty(), "(the question carries the name, the path, the file's identity and its hash)");

  // The config binds the name to another file with the same bytes.
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/b.txt")}});
  ThemedRunRequest replace = w.Request(Dark());
  replace.replace = {answer};
  const config::ThemedStatus rebound = engine.Run(replace);
  Check(StateOf(TargetOf(rebound, "t")) == "left" && TargetOf(rebound, "t")->asking, "a Replace for another file with the same bytes is refused, and the question comes back");
  Check(ReadText(second) == "hand\n" && ReadText(first) == "hand\n" && OnlyThese(w.InHome("Notes"), {"a.txt", "b.txt"}), "nothing is written, and no backup is made");
  ThemedRunRequest leave = w.Request(Dark());
  leave.leave = {answer};
  const config::ThemedStatus left_other = engine.Run(leave);
  Check(StateOf(TargetOf(left_other, "t")) == "left" && TargetOf(left_other, "t")->asking, "a Leave for another file is not recorded: it still asks");

  // The same path, and another file (an editor saved by renaming) with the same bytes.
  w.WriteTargets({{"t", "a.txt", w.HomeText("Notes/a.txt")}});
  const base::FilePath swap = w.InHome("Notes/.swap");
  CHECK(Write(swap, "hand\n"));
  CHECK(base::ReplaceFile(swap, first, nullptr));
  const config::ThemedStatus swapped = engine.Run(replace);
  Check(StateOf(TargetOf(swapped, "t")) == "left" && ReadText(first) == "hand\n" && OnlyThese(w.InHome("Notes"), {"a.txt", "b.txt"}),
        "a Replace for the file before it was renamed over is refused too");

  // An answer about what is there now is used.
  const config::ThemedStatus now = engine.Run(w.Request(Dark()));
  ThemedRunRequest fresh = w.Request(Dark());
  fresh.replace = {AnswerOf(TargetOf(now, "t"))};
  const config::ThemedStatus done = engine.Run(fresh);
  Check(StateOf(TargetOf(done, "t")) == "written" && ReadText(w.InHome("Notes/a.txt.crescent-bak")) == "hand\n", "an answer about the file that is there now is used");
}

// A local/themed.toml with a wrong shape is an error, whatever the mistake: nothing is written for a target, and what was recorded stays as it was.
void WrongShapes() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  const base::FilePath target = w.InHome("Notes/a.txt");
  const std::string good = "[target.t]\ntemplate = \"a.txt\"\npath = \"" + w.HomeText("Notes/a.txt") + "\"\n";
  CHECK(Write(w.Targets(), good));
  ThemedEngine engine;
  engine.Run(w.Request(Dark()));
  const std::string record = ReadText(w.record);
  const std::string old_text = Expected(kFrameTemplate, Dark());
  Check(!record.empty() && ReadText(target) == old_text, "(a target is written and recorded)");
  const std::vector<std::string> wrong = {
      "target = 1\n",
      "[target.t]\npath = \"" + w.HomeText("Notes/a.txt") + "\"\n",
      "[target.t]\ntemplate = \"a.txt\"\n",
      "[target.t]\ntemplate = 1\npath = \"" + w.HomeText("Notes/a.txt") + "\"\n",
      "[target.t]\ntemplate = \"a.txt\"\npath = 5\n",
  };
  for (const std::string& text : wrong) {
    CHECK(Write(w.Targets(), text));
    const config::ThemedStatus status = engine.Run(w.Request(Bright()));
    Check(!status.targets_error.empty() && config::ThemedHasProblem(status), "a wrong shape is an error and a problem: " + text);
    Check(status.targets.empty() && ReadText(target) == old_text, "no target is written, and the file is as it was: " + text);
    Check(ReadText(w.record) == record, "the record is untouched while the file is wrong: " + text);
    Check(ReadText(w.Out("a.txt")) == Expected(kFrameTemplate, Bright()), "the outputs are still written: " + text);
  }
  // Mended, the target is Crescent's still: written, not asked about.
  CHECK(Write(w.Targets(), good));
  const config::ThemedStatus mended = engine.Run(w.Request(Bright()));
  Check(mended.targets_error.empty() && StateOf(TargetOf(mended, "t")) == "written" && ReadText(target) == Expected(kFrameTemplate, Bright()), "mended, the target is written again, with no question");
  // A key that is not known is only a warning.
  CHECK(Write(w.Targets(), good + "colour = 1\n"));
  const config::ThemedStatus unknown = engine.Run(w.Request(Dark()));
  Check(unknown.targets_error.empty() && !unknown.warnings.empty() && StateOf(TargetOf(unknown, "t")) == "written", "an unknown key is a warning, and the target is written");
}

// Two templates name one target path that is not there yet. Every claim is planned first, so rendering only the second is refused, not written.
void OnlyTheSecondClaims() {
  World w;
  CHECK(Write(w.User("a.txt.tpl"), kFrameTemplate));
  CHECK(Write(w.User("b.txt.tpl"), "b {{ mode }}\n"));
  w.WriteTargets({{"ta", "a.txt", w.HomeText("Notes/x.txt")}, {"tb", "b.txt", w.HomeText("Notes/x.txt")}});
  ThemedEngine engine;
  ThemedRunRequest request = w.Request(Dark());
  request.only = "b.txt.tpl";
  const config::ThemedStatus status = engine.Run(request);
  Check(status.targets.size() == 1 && status.targets.front().name == "tb" && ReasonOf(&status.targets.front()) == "DUPLICATE_PATH", "rendering only the second of two templates that name one path refuses it");
  Check(!base::PathExists(w.InHome("Notes/x.txt")) && base::PathExists(w.Out("b.txt")) && !base::PathExists(w.Out("a.txt")), "and writes no target, and only its own output");
  const config::ThemedStatus all = engine.Run(w.Request(Dark()));
  Check(StateOf(TargetOf(all, "ta")) == "written" && ReasonOf(TargetOf(all, "tb")) == "DUPLICATE_PATH", "a run of both writes the first and refuses the second");
}

#endif  // !IS_WIN

// ---- The service ----

// What the fake host was told and what it saw.
struct HostState {
  ThemedLook profile = Dark();
  std::optional<ThemedLook> space;
  bool have_look = true;
  config::PlaceInputs places;
  int written_calls = 0;
  std::vector<std::vector<std::string>> written;
  // For each call of Written: the text of each path it was given, read at that moment.
  std::vector<std::vector<std::string>> texts_at_the_time;
  // What the host does when told (a hook that edits a file).
  base::RepeatingCallback<void(int)> on_written;
  // The system folders: how often they were asked for, whether it was on the thread that made the host, and a folder that the lookup must not make.
  std::atomic<int> system_calls{0};
  std::atomic<bool> system_on_ui{false};
  std::string documents;
};

class FakeHost : public ThemedHost {
 public:
  explicit FakeHost(std::shared_ptr<HostState> state) : state_(std::move(state)) {}
  ~FakeHost() override = default;
  bool Looks(ThemedLook* profile, std::optional<ThemedLook>* space) override {
    if (!state_->have_look) return false;
    *profile = state_->profile;
    *space = state_->space;
    return true;
  }
  config::PlaceInputs Places() override { return state_->places; }
  base::RepeatingCallback<void(config::PlaceInputs*)> SystemFolders() override {
    const std::shared_ptr<HostState> state = state_;
    return base::BindLambdaForTesting([state](config::PlaceInputs* places) {
      ++state->system_calls;
      if (base::SingleThreadTaskRunner::HasCurrentDefault()) state->system_on_ui = true;
      places->documents = state->documents;
    });
  }
  void Written(const std::vector<std::string>& paths, base::OnceClosure done) override {
    ++state_->written_calls;
    state_->written.push_back(paths);
    std::vector<std::string> texts;
    for (const std::string& path : paths) texts.push_back(ReadText(base::FilePath::FromUTF8Unsafe(path)));
    state_->texts_at_the_time.push_back(std::move(texts));
    if (state_->on_written) state_->on_written.Run(state_->written_calls);
    std::move(done).Run();  // the hook has ended
  }

 private:
  std::shared_ptr<HostState> state_;
};

// A real config service on the temporary folder, and the theme service on it. The test puts its files in place first and then calls Begin, so that the config service's
// first look at themed/ takes them as they are and signals nothing.
struct Live {
  Live() : state(std::make_shared<HostState>()) {
    state->places.os = ThisOs();
    state->places.home = w.home.AsUTF8Unsafe();
    state->places.config_folder = w.config_folder.AsUTF8Unsafe();
  }
  ~Live() {
    service.reset();
    settings.reset();
    // The service's last writes finish before the temporary folder goes.
    base::ThreadPoolInstance::Get()->FlushForTesting();
  }
  void Begin(base::TimeDelta collect, bool may_write = true) {
    ConfigServiceOptions options;
    options.config_folder = w.config_folder;
    options.defaults_folder = w.defaults;
    options.status_file = w.data.AppendASCII("config-status.json");
    options.debounce = base::Milliseconds(100);
    options.may_save_themes = may_write;
    settings = std::make_unique<ConfigService>(options);
    settings->Start();
    Check(WaitUntil([&] { return settings->loaded(); }), "the config service loads");
    ThemedServiceOptions themed_options;
    themed_options.data_folder = w.data;
    themed_options.app_bundle = w.app;
    themed_options.collect = collect;
    started = base::TimeTicks::Now();
    service = std::make_unique<ThemedService>(settings.get(), std::make_unique<FakeHost>(state), themed_options);
  }
  bool Passes(int count, base::TimeDelta timeout = base::Seconds(20)) { return WaitUntil([&] { return service->passes_for_testing() >= count; }, timeout); }
  // Waits until no pass has run or is waiting for most of a second, and says how many have run.
  int Settle() {
    int last = -1;
    for (int round = 0; round < 30; ++round) {
      const int now = service->passes_for_testing();
      if (now == last && !service->PassWaitingForTesting()) return now;
      last = now;
      Pause(base::Milliseconds(800));
    }
    return service->passes_for_testing();
  }

  World w;
  std::shared_ptr<HostState> state;
  std::unique_ptr<ConfigService> settings;
  std::unique_ptr<ThemedService> service;
  base::TimeTicks started;
};

void ServiceStartupAndCollection() {
  Check(ThemedServiceOptions().collect == base::Seconds(2), "runs are collected for two seconds");
  Check(config::kThemedCollectMs == 2000, "the core says the same");

  Live live;
  CHECK(Write(live.w.User("a.txt.tpl"), kFrameTemplate));
  live.Begin(base::Milliseconds(400));
  Check(live.service->PassWaitingForTesting(), "a pass is asked for at startup");
  for (int i = 0; i < 4; ++i) {
    live.service->Request();
    Pause(base::Milliseconds(50));
  }
  Check(live.service->passes_for_testing() == 0, "more asks while it waits start nothing");
  Check(live.Passes(1), "one pass runs");
  const base::TimeDelta waited = base::TimeTicks::Now() - live.started;
  Check(waited >= base::Milliseconds(390), "no sooner than the delay after the first ask");
  Pause(base::Milliseconds(900));
  Check(live.service->passes_for_testing() == 1, "the asks of the burst made one pass, not five");
  Check(ReadText(live.w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "the pass wrote the output");
  Check(live.state->written_calls == 1, "and told the hook once");
  Check(live.service->status() && live.service->status()->files_written == 1, "the service keeps what the pass did");
}

#if !BUILDFLAG(IS_WIN)
void ServiceLookChanges() {
  Live live;
  CHECK(Write(live.w.User("a.txt.tpl"), kFrameTemplate));
  live.w.WriteTargets({{"t", "a.txt", live.w.HomeText("Notes/a.txt")}});
  live.Begin(base::Milliseconds(200));
  Check(live.Passes(1), "the first pass runs");
  Check(live.state->written_calls == 1, "the hook is told of the first pass");
  Check(live.state->written.size() == 1 && live.state->written.front().size() == 2, "with the output and the target it wrote");
  live.Settle();

  // A change that is no change asks for nothing.
  live.service->NoteLookMayHaveChanged();
  Check(!live.service->PassWaitingForTesting(), "a look that is the same asks for no pass");
  // A new look does.
  live.state->profile = Bright();
  live.service->NoteLookMayHaveChanged();
  Check(live.service->PassWaitingForTesting(), "a new look asks for one");
  Check(WaitUntil([&] { return live.state->written_calls == 2; }), "which runs, and the hook is told again");
  Check(ReadText(live.w.Out("a.txt")) == Expected(kFrameTemplate, Bright()), "the output has the new look");
  // The hook order: when it is told, every file is in place.
  bool in_place = live.state->texts_at_the_time.size() == 2 && live.state->written.back().size() == live.state->texts_at_the_time.back().size();
  if (in_place) {
    for (const std::string& text : live.state->texts_at_the_time.back()) in_place = in_place && text == Expected(kFrameTemplate, Bright());
  }
  Check(in_place, "the hook is told only when every file it names holds the new bytes");
  Check(live.state->written.back().size() == 2, "it names the output and the target");
  const int after_look = live.Settle();

  // A pass that writes nothing tells nobody.
  live.service->Request();
  Check(live.Passes(after_look + 1), "a pass that is asked for runs");
  Check(live.state->written_calls == 2, "it finds everything as it should be, writes nothing and tells nobody");
  const int after_empty = live.Settle();

  // follow = "profile" (the default): another Space is shown and nothing is written.
  live.state->space = Third();
  live.service->NoteLookMayHaveChanged();
  Check(live.Passes(after_empty + 1), "the Space's look changed: a pass runs");
  Check(live.state->written_calls == 2, "but follow = \"profile\" writes nothing");
  live.Settle();

  // follow = "space": the file is read again, and the Space's look is written.
  live.w.WriteTargets({{"t", "a.txt", live.w.HomeText("Notes/a.txt")}}, "space");
  Check(WaitUntil([&] { return live.state->written_calls == 3; }), "local/themed.toml changed to follow the Space: a pass writes");
  Check(ReadText(live.w.Out("a.txt")) == Expected(kFrameTemplate, Third()) && ReadText(live.w.InHome("Notes/a.txt")) == Expected(kFrameTemplate, Third()), "with the Space's look");
  live.Settle();
  live.state->space = Dark();
  live.service->NoteLookMayHaveChanged();
  Check(WaitUntil([&] { return live.state->written_calls == 4; }), "another Space is shown: a pass writes");
  Check(ReadText(live.w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "with its look");
  Check(live.service->status() && live.service->status()->follow == "space", "the status says what is followed");
}

#endif

void ServiceFileSignals() {
  Live live;
  live.Begin(base::Milliseconds(200));
  Check(live.Passes(1), "the first pass runs, with no template");
  const int settled = live.Settle();
  // The pass's own writes ask for nothing: the watcher sees them and the stamp does not change.
  CHECK(Write(live.w.User("b.txt.tpl"), "b {{ mode }}\n"));
  Check(WaitUntil([&] { return ReadText(live.w.Out("b.txt")) == "b dark\n"; }), "a template added on disk is rendered, with the look");
  const int after_template = live.Settle();
  Check(after_template > settled, "by a pass the config service asked for");
  Pause(base::Milliseconds(1500));
  Check(live.service->passes_for_testing() == after_template, "and it settles: the pass's own output asks for nothing more");

  CHECK(Write(live.w.User("b.txt.tpl"), "b changed {{ mode }}\n"));
  Check(WaitUntil([&] { return ReadText(live.w.Out("b.txt")) == "b changed dark\n"; }), "a template edited on disk is rendered again");
  live.Settle();

  live.w.WriteTargets({{"t", "b.txt", live.w.HomeText("Notes/b.txt")}});
#if !BUILDFLAG(IS_WIN)
  Check(WaitUntil([&] { return ReadText(live.w.InHome("Notes/b.txt")) == "b changed dark\n"; }), "a target added to local/themed.toml is written");
#endif
  Check(WaitUntil([&] { return live.settings->themed_status() && live.settings->themed_status()->targets.size() == 1; }), "and the config service has the status");

  // config-status.json carries the status.
  const base::FilePath status_file = live.w.data.AppendASCII("config-status.json");
  const bool in_file = WaitUntil([&] {
    const std::optional<base::DictValue> root = base::JSONReader::ReadDict(ReadText(status_file), base::JSON_PARSE_RFC);
    const base::DictValue* themed = root ? root->FindDict("themed") : nullptr;
    const base::ListValue* targets = themed ? themed->FindList("targets") : nullptr;
    return targets && targets->size() == 1;
  });
  Check(in_file, "config-status.json has a themed section with the target");
  const std::optional<base::DictValue> root = base::JSONReader::ReadDict(ReadText(status_file), base::JSON_PARSE_RFC);
  const base::DictValue* themed = root ? root->FindDict("themed") : nullptr;
  const base::ListValue* templates = themed ? themed->FindList("templates") : nullptr;
  Check(templates && templates->size() == 1, "and each template");
  const base::DictValue* first = templates && !templates->empty() ? (*templates)[0].GetIfDict() : nullptr;
  const std::string* state = first ? first->FindString("state") : nullptr;
  Check(state && !state->empty(), "with its state");
}

void ServiceMayNotWrite() {
  Live live;
  CHECK(Write(live.w.User("a.txt.tpl"), kFrameTemplate));
  live.Begin(base::Milliseconds(200), /*may_write=*/false);
  Check(!live.service->may_write(), "a run that may not change the person's files says so");
  Check(live.Passes(1), "a pass runs");
  Check(!base::PathExists(live.w.config_folder.AppendASCII("themed").AppendASCII("out")), "and writes nothing, makes nothing");
  Check(live.state->written_calls == 0, "and tells no hook");
  Check(live.service->status() && live.service->status()->checked && !live.service->status()->warnings.empty(), "it checked, and says why in a warning");
}

void ServiceNoLook() {
  Live live;
  live.state->have_look = false;
  CHECK(Write(live.w.User("a.txt.tpl"), kFrameTemplate));
  live.Begin(base::Milliseconds(100));
  Pause(base::Milliseconds(600));
  Check(!base::PathExists(live.w.Out("a.txt")), "with no look yet (no window) nothing is written");
  live.state->have_look = true;
  live.service->NoteLookMayHaveChanged();
  Check(live.Passes(1), "the first look asks for the pass that was waiting");
  Check(ReadText(live.w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "and it writes");
}

void ServiceRunNow() {
  Live live;
  CHECK(Write(live.w.User("a.txt.tpl"), kFrameTemplate));
  live.Begin(base::Milliseconds(100));
  Check(live.Passes(1), "the first pass");
  live.Settle();
  live.state->profile = Bright();  // not told: only an asked run sees it
  std::optional<config::ThemedStatus> checked;
  crescent::ThemedRunOptions check;
  check.check = true;
  live.service->RunNow(check, base::BindLambdaForTesting([&](config::ThemedStatus status) { checked = std::move(status); }));
  Check(WaitUntil([&] { return checked.has_value(); }), "an asked check answers");
  Check(checked && checked->checked && TemplateOf(*checked, "a.txt") && TemplateOf(*checked, "a.txt")->state == config::ThemedState::kWouldWrite, "with what it would write");
  Check(ReadText(live.w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "and writes nothing");
  Check(live.state->written_calls == 1, "and tells no hook");
  Check(live.service->status() && !live.service->status()->checked, "a check is not the service's last pass");

  std::optional<config::ThemedStatus> rendered;
  live.service->RunNow(crescent::ThemedRunOptions(), base::BindLambdaForTesting([&](config::ThemedStatus status) { rendered = std::move(status); }));
  Check(WaitUntil([&] { return rendered.has_value(); }), "an asked render answers");
  Check(rendered && rendered->files_written == 1 && ReadText(live.w.Out("a.txt")) == Expected(kFrameTemplate, Bright()), "and writes");
  Check(live.state->written_calls == 2, "and tells the hook");

  std::optional<config::ThemedStatus> none;
  live.state->have_look = false;
  live.service->RunNow(crescent::ThemedRunOptions(), base::BindLambdaForTesting([&](config::ThemedStatus status) { none = std::move(status); }));
  Check(WaitUntil([&] { return none.has_value(); }), "with no look it still answers");
  Check(none && !none->warnings.empty() && none->files_written == 0, "with a warning and no write");
}

#if !BUILDFLAG(IS_WIN)
void ServiceSystemFolders() {
  Live live;
  CHECK(Write(live.w.User("a.txt.tpl"), kFrameTemplate));
  live.state->documents = live.w.home.AppendASCII("Documents").AsUTF8Unsafe();  // not there: a pass must not make it
  live.w.WriteTargets({{"t", "a.txt", "{path:documents}/a.txt"}});
  live.Begin(base::Milliseconds(100));
  Check(live.Passes(1), "a pass runs");
  Check(live.state->system_calls >= 1, "the system folders were asked for");
  Check(!live.state->system_on_ui, "and not on the UI thread");
  Check(!base::PathExists(live.w.home.AppendASCII("Documents")), "a folder that is not there is not made by the lookup or the pass");
  Check(live.service->status() && TargetOf(*live.service->status(), "t") && ReasonOf(TargetOf(*live.service->status(), "t")) == "NO_PLACE", "the target says that the folder is not known on this computer");
}

#endif

// A hook that edits the template it was told about makes a pass of its own, which tells the hook again: it is stopped.
void ServiceHookLoop() {
  Live live;
  CHECK(Write(live.w.User("a.txt.tpl"), "loop 0 {{ mode }}\n"));
  const base::FilePath tpl = live.w.User("a.txt.tpl");
  live.state->on_written = base::BindLambdaForTesting([&](int call) { CHECK(Write(tpl, "loop " + std::string(static_cast<size_t>(call), 'x') + " {{ mode }}\n")); });
  live.Begin(base::Milliseconds(100));
  Check(WaitUntil([&] { return live.service->status() && live.service->status()->hook_paused; }, base::Seconds(40)), "a hook that edits its own input is paused");
  live.Settle();
  Check(live.state->written_calls == 1 + config::kThemedHookEchoLimit, "after the passes the limit allows, and not more");
  Check(live.service->status() && live.service->status()->hook_paused && config::ThemedHasProblem(*live.service->status()), "the status says so, as a problem");
  Check(live.service->passes_for_testing() <= 3 + config::kThemedHookEchoLimit, "and the browser does not keep rendering");
}

#if !BUILDFLAG(IS_WIN)
// The service goes while a pass is writing and another waits behind it.
void ServiceTeardown() {
  Live live;
  CHECK(Write(live.w.User("a.txt.tpl"), kFrameTemplate));
  live.w.WriteTargets({{"t", "a.txt", live.w.HomeText("Notes/a.txt")}});
  const auto entered = std::make_shared<base::WaitableEvent>();
  const auto release = std::make_shared<base::WaitableEvent>();
  const auto hooked = std::make_shared<std::atomic<int>>(0);
  live.Begin(base::Milliseconds(50));
  live.service->SetBeforeRenameForTesting(base::BindLambdaForTesting([=](const base::FilePath&) {
    if (++*hooked == 1) {
      entered->Signal();
      base::ScopedAllowBaseSyncPrimitivesForTesting allow;  // on a pool thread, blocking on purpose
      release->Wait();
    }
    return true;
  }));
  // The startup pass, with the first look, is held in the middle of its first file.
  Check(WaitUntil([&] { return entered->IsSignaled(); }), "a pass is in the middle of writing its first file");
  live.state->profile = Bright();
  live.service->NoteLookMayHaveChanged();
  Pause(base::Milliseconds(400));  // the second pass is queued behind it
  live.service.reset();
  release->Signal();
  base::ThreadPoolInstance::Get()->FlushForTesting();
  Check(ReadText(live.w.Out("a.txt")) == Expected(kFrameTemplate, Dark()), "the file it was writing is finished, and the queued pass did not run");
  Check(!base::PathExists(live.w.InHome("Notes/a.txt")), "no other file was started: the target is not written");
  Check(*hooked == 1, "nothing was written after the service was gone");
}

void ServiceAnswers() {
  Live live;
  CHECK(Write(live.w.User("a.txt.tpl"), kFrameTemplate));
  live.w.WriteTargets({{"t", "a.txt", live.w.HomeText("Notes/a.txt")}});
  CHECK(Write(live.w.InHome("Notes/a.txt"), "hand\n"));
  live.Begin(base::Milliseconds(100));
  Check(live.Passes(1), "the first pass runs");
  const config::ThemedTargetStatus* asked = live.service->status() ? TargetOf(*live.service->status(), "t") : nullptr;
  Check(asked && asked->state == config::ThemedState::kLeft && asked->asking, "the file the person made is asked about");
  const ThemedAnswer answer = AnswerOf(asked);
  live.Settle();
  live.service->Answer(answer, crescent::ThemedChoice::kLeave);
  Check(WaitUntil([&] { return live.service->status() && TargetOf(*live.service->status(), "t") && !TargetOf(*live.service->status(), "t")->asking; }), "Leave stops the question");
  Check(ReadText(live.w.InHome("Notes/a.txt")) == "hand\n", "and keeps the file");
  live.Settle();
  live.service->Answer(answer, crescent::ThemedChoice::kReplace);
  Check(WaitUntil([&] { return ReadText(live.w.InHome("Notes/a.txt")) == Expected(kFrameTemplate, Dark()); }), "Replace writes the theme file");
  Check(ReadText(live.w.InHome("Notes/a.txt.crescent-bak")) == "hand\n", "and keeps the old one");
}

#endif

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  Overrides();
  NothingToWrite();
#if BUILDFLAG(IS_WIN)
  WindowsRefusesTargets();
#else
  Targets();
  Refusals();
  Links();
  TemplateErrors();
  Atomic();
  SecondNames();
  StaleChecks();
  LastMoment();
  FileKinds();
  Aliases();
  Answers();
  AnswersAreAboutOneFile();
  CheckTouchesNothing();
  RecordFailure();
  WrongShapes();
  OnlyTheSecondClaims();
  OnlyOne();
#endif
  Follow();
  ServiceStartupAndCollection();
#if !BUILDFLAG(IS_WIN)
  ServiceLookChanges();
#endif
  ServiceFileSignals();
  ServiceMayNotWrite();
  ServiceNoLook();
  ServiceRunNow();
#if !BUILDFLAG(IS_WIN)
  ServiceSystemFolders();
#endif
  ServiceHookLoop();
#if !BUILDFLAG(IS_WIN)
  ServiceTeardown();
  ServiceAnswers();
#endif
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
