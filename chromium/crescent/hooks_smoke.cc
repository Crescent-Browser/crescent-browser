// Copyright 2026 Crescent Authors. MIT License.
// Hooks on a real file system with real processes and the real config service (issue #279, PR 6): every event with its arguments, what the front window shows,
// the order of an <event>.d folder and of a state event's firings, what is skipped and why (the folders above too, and access lists on macOS), what a new process
// is given (arguments, folder, environment, input, descriptors, signals, process group, on macOS its own responsibility and no exception ports), no shell ever,
// the timeout, the four-at-once and 32-waiting limits, how much output is kept, a failing hook, private and guest windows, post-update, the debounce,
// config-status.json, hooks added and removed while it runs, and a quit. Every hook is a script this program writes into its own temporary config folder; the
// person's folder is never looked at.
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/hook_events.h"
#include "crescent/hook_files.h"
#include "crescent/hook_process.h"

#if BUILDFLAG(IS_POSIX)
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if BUILDFLAG(IS_MAC)
#include <mach/mach.h>
#endif

namespace {

using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::HookEvents;
using crescent::HookReport;
using crescent::HookRunnerOptions;
namespace config = crescent::config;
using Profile = config::HookProfile;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

#if BUILDFLAG(IS_POSIX)

void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

void Settle(base::TimeDelta how_long) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}
template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(30)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    Settle(base::Milliseconds(20));
  }
  return true;
}

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
std::vector<std::string> Lines(const base::FilePath& path) {
  return base::SplitString(Read(path), "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
}
std::string Joined(const std::vector<std::string>& parts) { return base::JoinString(parts, ","); }

// One config folder, its service and its hooks.
struct World {
  base::ScopedTempDir dir;
  std::unique_ptr<ConfigService> service;
  std::unique_ptr<HookEvents> events;
  std::vector<HookReport> reports;

  World() {
    Check(dir.CreateUniqueTempDir(), "a temporary folder");
    for (const base::FilePath& folder : {Config(), Hooks(), Out()}) {
      base::CreateDirectory(folder);
      base::SetPosixFilePermissions(folder, 0755);
    }
  }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("config"); }
  base::FilePath Hooks() const { return Config().AppendASCII("hooks"); }
  base::FilePath Out() const { return dir.GetPath().AppendASCII("out"); }
  base::FilePath Data() const { return dir.GetPath().AppendASCII("data"); }
  base::FilePath StatusFile() const { return Data().AppendASCII("config-status.json"); }
  std::string out(const char* name) const { return Out().AppendASCII(name).value(); }

  // A file under hooks/, executable unless another mode is given. Its folder is made and set to 0755.
  base::FilePath Put(const std::string& relative, const std::string& text, int mode = 0755) {
    const base::FilePath path = Hooks().Append(relative);
    if (path.DirName() != Hooks() && !base::PathExists(path.DirName())) {
      base::CreateDirectory(path.DirName());
      base::SetPosixFilePermissions(path.DirName(), 0755);
    }
    Check(base::WriteFile(path, text) && base::SetPosixFilePermissions(path, mode), "writing " + relative);
    return path;
  }
  base::FilePath Script(const std::string& relative, const std::string& body, int mode = 0755) { return Put(relative, "#!/bin/sh\n" + body + "\n", mode); }
  // A script that appends its event and arguments to out/<name>, one line for each run.
  void Recorder(const std::string& relative, const std::string& name) {
    Script(relative, "line=\"$CRESCENT_EVENT\"\nfor a in \"$@\"; do line=\"$line [$a]\"; done\nprintf '%s\\n' \"$line\" >> '" + out(name.c_str()) + "'");
  }

  void Start(HookRunnerOptions options = Quick()) {
    ConfigServiceOptions service_options;
    service_options.config_folder = Config();
    service_options.status_file = StatusFile();
    service_options.debounce = base::Milliseconds(100);
    service = std::make_unique<ConfigService>(service_options);
    events = std::make_unique<HookEvents>();
    events->Attach(service.get(), options);
    events->SetReportCallbackForTesting(base::BindLambdaForTesting([this](const HookReport& report) {
      if (!report.path.empty()) reports.push_back(report);
    }));
    service->Start();
    Check(WaitUntil([&] { return service->loaded(); }), "the service loads");
  }
  void Stop() {
    if (events) events->Detach(service.get());
    events.reset();
    service.reset();
  }
  ~World() {
    Stop();
    // The service's last writes finish before the temporary folder goes.
    base::ThreadPoolInstance::Get()->FlushForTesting();
  }

  static HookRunnerOptions Quick() {
    HookRunnerOptions options;
    options.debounce = base::Milliseconds(100);
    return options;
  }

  bool Reports(size_t count, base::TimeDelta timeout = base::Seconds(30)) {
    return WaitUntil([&] { return reports.size() >= count; }, timeout);
  }
  const HookReport* Report(const std::string& path) const {
    for (auto it = reports.rbegin(); it != reports.rend(); ++it) {
      if (it->path == path) return &*it;
    }
    return nullptr;
  }
  const config::HookEntry* Entry(const std::string& path) const {
    for (const config::HookEventStatus& event : service->hooks_status().events) {
      for (const config::HookEntry& hook : event.hooks) {
        if (hook.path == path) return &hook;
      }
    }
    return nullptr;
  }
  // What the front normal window shows. The first look only remembers it.
  config::HookFrontState front{"/data/Default", "Ada", "s0", "Zero", "prism", "spectrum"};
  void Look(bool quiet = false) { events->Front(Profile::kRegular, front, quiet); }
  void Space(const std::string& id, const std::string& name) {
    front.space_id = id;
    front.space_name = name;
    Look();
  }
  void Theme(const std::string& theme, const std::string& mode) {
    front.theme = theme;
    front.colour_mode = mode;
    Look();
  }
  void Person(const std::string& key, const std::string& name) {
    front.profile_key = key;
    front.profile_name = name;
    Look();
  }
  void Download(const std::string& path = "/tmp/x") { events->DownloadFinished(Profile::kRegular, base::FilePath(path)); }
  size_t Count(const char* name) const { return Lines(Out().AppendASCII(name)).size(); }
};

void EveryEventAndItsArguments() {
  World w;
  for (config::HookEvent event : config::kHookEvents) w.Recorder(config::HookEventName(event), config::HookEventName(event));
  w.Start();

  w.Look();
  w.events->BrowserStarted("1.9", w.Data());
  Settle(base::Milliseconds(600));
  Check(w.reports.empty(), "a first look, and a first install, run nothing");
  CheckEq(Read(w.Data().AppendASCII(crescent::kHookVersionFileName)), "1.9", "the version is recorded");

  const std::string pwned = w.out("pwned");
  w.front = {"/data/Profile 1", "Work Profile", "s2", "Work; $(touch " + pwned + ") `x` \"q\"", "harbor-two", "mono"};  // a theme of the person's own: the hook gets its folder name
  w.Look();
  w.Download("/tmp/a file (1).zip");
  w.events->BrowserStarted("1.10", w.Data());
  bool themed_done = false;
  w.events->ThemedWritten({"/tmp/themed/out/colors.css", "/tmp/a file (2).css"}, base::BindLambdaForTesting([&] { themed_done = true; }));
  bool nothing_done = false;
  w.events->ThemedWritten({}, base::BindLambdaForTesting([&] { nothing_done = true; }));  // nothing written: nothing runs, and the wait is over at once
  Check(nothing_done, "a pass that wrote nothing is not waited for");
  Check(w.Reports(6), "all six ran");
  Check(themed_done, "the end of the themed-written hook is told");
  CheckEq(Joined(Lines(w.Out().AppendASCII("space-switched"))), "space-switched [Work; $(touch " + pwned + ") `x` \"q\"] [s2]", "space-switched");
  Check(!base::PathExists(base::FilePath(pwned)), "arguments are never read by a shell");
  CheckEq(Joined(Lines(w.Out().AppendASCII("theme-changed"))), "theme-changed [harbor-two] [mono]", "theme-changed");
  CheckEq(Joined(Lines(w.Out().AppendASCII("profile-switched"))), "profile-switched [Work Profile]", "profile-switched");
  CheckEq(Joined(Lines(w.Out().AppendASCII("download-finished"))), "download-finished [/tmp/a file (1).zip]", "download-finished");
  CheckEq(Joined(Lines(w.Out().AppendASCII("post-update"))), "post-update [1.9] [1.10]", "post-update (1.10 is greater than 1.9)");
  CheckEq(Joined(Lines(w.Out().AppendASCII("themed-written"))), "themed-written [/tmp/themed/out/colors.css] [/tmp/a file (2).css]", "themed-written: each file is one argument, and an empty list runs nothing");

  // The next starts of the same version: nothing.
  w.events->BrowserStarted("1.10", w.Data());
  w.Stop();
  w.Start();
  w.events->BrowserStarted("1.10", w.Data());
  // What a startup restore does is remembered and runs nothing.
  w.Space("s1", "Home");
  w.front.space_id = "s3";
  w.Look(/*quiet=*/true);
  w.Look();
  // A downgrade, and a version that cannot be compared, are recorded and run nothing.
  w.events->BrowserStarted("1.9", w.Data());
  Settle(base::Milliseconds(600));
  CheckEq(Joined(Lines(w.Out().AppendASCII("post-update"))), "post-update [1.9] [1.10]", "post-update runs once, and not for a downgrade");
  Check(w.Count("space-switched") == 1, "a restore switches nothing");
  CheckEq(Read(w.Data().AppendASCII(crescent::kHookVersionFileName)), "1.9", "the downgrade is recorded");
  w.events->BrowserStarted("not a version", w.Data());
  Settle(base::Milliseconds(400));
  Check(w.Count("post-update") == 1, "what cannot be compared runs nothing");
  w.events->BrowserStarted("1.9", w.Data());
  w.events->BrowserStarted("2.0", w.Data());
  Check(WaitUntil([&] { return w.Count("post-update") == 2; }), "the next greater version runs it again");
}

// What hooks_browser tells HookEvents, one look for each thing that can bring another state to the front.
void TheFrontWindow() {
  World w;
  for (config::HookEvent event : config::kHookEvents) w.Recorder(config::HookEventName(event), config::HookEventName(event));
  w.Start();
  const config::HookFrontState ada = w.front;
  const config::HookFrontState ada_work{"/data/Default", "Ada", "s9", "Work", "prism", "spectrum"};
  const config::HookFrontState bo{"/data/Profile 1", "Bo", "s0", "Zero", "lumen", "mono"};
  auto focus = [&](const config::HookFrontState& state) {
    w.front = state;
    w.Look();
  };
  // How often each hook has run, waited for: a loaded computer takes longer than any fixed time.
  auto ran = [&](size_t spaces, size_t profiles, size_t themes) {
    return WaitUntil(
        [&] {
          return w.Count("space-switched") == spaces && w.Count("profile-switched") == profiles && w.Count("theme-changed") == themes &&
                 w.reports.size() == spaces + profiles + themes;
        },
        base::Seconds(10));
  };
  focus(ada);
  focus(ada);  // focused again: the theme is applied again and nothing changed
  Settle(base::Milliseconds(400));
  Check(w.reports.empty(), "a focus that changes nothing runs nothing");
  focus(ada_work);  // a window of the same Profile that shows another Space
  Check(ran(1, 0, 0), "another Space");
  focus(bo);  // a window of another Profile, with another look
  Check(ran(2, 1, 1), "another Profile");
  // A private window, then the same normal window again.
  config::HookFrontState hidden{"/data/Profile 1/Private", "Private", "p", "Private", "eclipse", "mono"};
  w.events->Front(Profile::kPrivate, hidden, false);
  w.events->Front(Profile::kGuest, hidden, false);
  focus(bo);
  Settle(base::Milliseconds(400));
  Check(w.reports.size() == 4, "private and guest windows are neither told nor remembered");
}

void PrivateAndGuestRunNothing() {
  World w;
  for (config::HookEvent event : config::kHookEvents) w.Recorder(config::HookEventName(event), "ran");
  w.Start();
  w.Look();
  for (Profile profile : {Profile::kPrivate, Profile::kGuest}) {
    w.events->Front(profile, {"a", "A", "1", "One", "prism", "spectrum"}, false);
    w.events->Front(profile, {"b", "B", "2", "Two", "lumen", "mono"}, false);
    w.events->DownloadFinished(profile, base::FilePath("/tmp/private.zip"));
  }
  w.Look();
  Settle(base::Milliseconds(700));
  Check(!base::PathExists(w.Out().AppendASCII("ran")) && w.reports.empty(), "private and guest windows run no hook");
}

void FolderOrder() {
  World w;
  const std::string order = w.out("order");
  auto step = [&](const std::string& relative, const std::string& name) {
    w.Script(relative, "echo 'start " + name + "' >> '" + order + "'\nsleep 0.15\necho 'end " + name + "' >> '" + order + "'");
  };
  step("space-switched.d/A-third", "A");
  step("space-switched.d/2-second", "2");
  step("space-switched.d/10-first", "10");
  step("space-switched", "single");
  step("space-switched.d/b-fourth", "b");
  w.Put("space-switched.d/.DS_Store", "x", 0644);
  w.Start();
  w.Space("1", "one");
  w.Space("2", "two");
  Check(w.Reports(5), "all five files ran");
  CheckEq(Joined(Lines(base::FilePath(order))),
          "start single,end single,start 10,end 10,start 2,end 2,start A,end A,start b,end b", "the single file, then byte order, one after another");
  Check(w.Entry("space-switched.d/.DS_Store") == nullptr, "the file manager's own file is not listed");
}

bool Chmod(const std::vector<std::string>& arguments) {
  std::vector<std::string> argv = {"/bin/chmod"};
  argv.insert(argv.end(), arguments.begin(), arguments.end());
  int code = -1;
  return base::LaunchProcess(argv, base::LaunchOptions()).WaitForExit(&code) && code == 0;
}

std::string Reason(const base::FilePath& config_folder, const std::string& path) {
  for (const config::HookEventStatus& event : crescent::ScanHooks(config_folder).events) {
    for (const config::HookEntry& hook : event.hooks) {
      if (hook.path == path) return hook.skipped;
    }
  }
  return "not listed";
}

base::FilePath Folder(const base::FilePath& path, int mode = 0755) {
  Check(base::CreateDirectory(path) && base::SetPosixFilePermissions(path, mode), "a folder " + path.value());
  return path;
}

void WhatIsSkipped() {
  World w;
  const std::string ran = w.out("ran");
  auto records = [&](const std::string& name) { return "echo '" + name + "' >> '" + ran + "'"; };
  const std::string d = "download-finished.d/";
  w.Script(d + "01-good", records("good"));
  w.Script(d + "02-not-executable", records("not-executable"), 0644);
  w.Script(d + "03-group-writable", records("group-writable"), 0775);
  w.Script(d + "04-world-writable", records("world-writable"), 0757);
  Check(base::CreateSymbolicLink(base::FilePath("/bin/echo"), w.Hooks().Append(d + "05-link-system")), "a link to a system program");
  // A link to the person's own file elsewhere (a dotfiles repository) and one inside the config folder both run.
  const base::FilePath elsewhere = Folder(w.dir.GetPath().AppendASCII("dotfiles"));
  base::WriteFile(elsewhere.AppendASCII("own"), "#!/bin/sh\n" + records("linked-own") + "\n");
  base::SetPosixFilePermissions(elsewhere.AppendASCII("own"), 0755);
  base::CreateSymbolicLink(elsewhere.AppendASCII("own"), w.Hooks().Append(d + "06-link-own"));
  const base::FilePath inside = Folder(w.Config().AppendASCII("scripts"));
  base::WriteFile(inside.AppendASCII("in"), "#!/bin/sh\n" + records("linked-inside") + "\n");
  base::SetPosixFilePermissions(inside.AppendASCII("in"), 0755);
  base::CreateSymbolicLink(inside.AppendASCII("in"), w.Hooks().Append(d + "07-link-inside"));
  base::CreateSymbolicLink(base::FilePath("/no/such/file"), w.Hooks().Append(d + "08-broken-link"));
  w.Script(d + "09-backup~", records("tilde"));
  w.Script(d + "10-old.bak", records("bak"));
  w.Script(d + "11-editing.swp", records("swp"));
  w.Script(d + "12-off.disabled", records("disabled"));
  w.Script(d + ".hidden", records("hidden"));
  w.Put(d + "13-no-shebang", records("no-shebang") + "\n");
  base::CreateDirectory(w.Hooks().Append(d + "14-folder"));
  Check(mkfifo(w.Hooks().Append(d + "15-pipe").value().c_str(), 0755) == 0, "a pipe");
  w.Script(d + "16-unreadable", records("unreadable"), 0111);
  // A link to a file in a folder others can write to.
  const base::FilePath open_target = Folder(w.dir.GetPath().AppendASCII("shared"), 0777);
  base::WriteFile(open_target.AppendASCII("in-the-open"), "#!/bin/sh\n" + records("in-the-open") + "\n");
  base::SetPosixFilePermissions(open_target.AppendASCII("in-the-open"), 0755);
  base::CreateSymbolicLink(open_target.AppendASCII("in-the-open"), w.Hooks().Append(d + "17-link-open-folder"));
  // A folder others can write to: nothing in it runs.
  w.Script("theme-changed.d/hook", records("open-folder"));
  base::SetPosixFilePermissions(w.Hooks().AppendASCII("theme-changed.d"), 0777);
  w.Start();

  const std::string open_real = base::MakeAbsoluteFilePath(open_target).value();
  const std::pair<const char*, std::string> expected[] = {
      {"01-good", ""},
      {"02-not-executable", "it is not executable (chmod +x)"},
      {"03-group-writable", "others can write to it (chmod go-w)"},
      {"04-world-writable", "others can write to it (chmod go-w)"},
      {"05-link-system", ""},
      {"06-link-own", ""},
      {"07-link-inside", ""},
      {"08-broken-link", "it is a link to nothing"},
      {"09-backup~", "its name ends in ~ (an editor's backup)"},
      {"10-old.bak", "its name ends in .bak"},
      {"11-editing.swp", "its name ends in .swp"},
      {"12-off.disabled", "its name ends in .disabled"},
      {".hidden", "its name starts with a dot"},
      {"13-no-shebang", "it does not start with #! and is not a program"},
      {"14-folder", "it is a folder"},
      {"15-pipe", "it is not a regular file"},
      {"16-unreadable", "it can't be read"},
      {"17-link-open-folder", "others can write to the folder " + open_real + " (chmod go-w)"},
  };
  for (const auto& [name, reason] : expected) {
    const config::HookEntry* entry = w.Entry(d + name);
    Check(entry != nullptr, std::string("listed: ") + name);
    if (entry) CheckEq(entry->skipped, reason, name);
  }
  const config::HookEntry* open = w.Entry("theme-changed.d/hook");
  Check(open && open->skipped == "others can write to the folder " + w.Hooks().AppendASCII("theme-changed.d").value() + " (chmod go-w)", "a writable folder");
  Check(config::HooksStatusLine(w.service->hooks_status()).starts_with("hooks: "), "Settings has a line for the skipped ones");

  w.Look();
  w.Download();
  w.Theme("lumen", "mono");
  Check(w.Reports(4), "the four allowed ones ran");
  Settle(base::Milliseconds(500));
  CheckEq(Joined(Lines(base::FilePath(ran))), "good,linked-own,linked-inside", "and only the scripts among them wrote");
  CheckEq(w.Report(d + "05-link-system") ? w.Report(d + "05-link-system")->output : std::string(), "/tmp/x\n", "the system program ran with the argument");
}

void TheFoldersAbove() {
  World w;
  w.Recorder("download-finished", "ran");
  const std::string path = "download-finished";
  CheckEq(Reason(w.Config(), path), "", "an ordinary chain (through /var/folders on macOS)");
  // Any folder up to /, not only the ones in the config folder.
  base::SetPosixFilePermissions(w.dir.GetPath(), 0777);
  CheckEq(Reason(w.Config(), path), "others can write to the folder " + w.dir.GetPath().value() + " (chmod go-w)", "a writable folder above the config folder");
  base::SetPosixFilePermissions(w.dir.GetPath(), 0775);
  CheckEq(Reason(w.Config(), path), "others can write to the folder " + w.dir.GetPath().value() + " (chmod go-w)", "group writable");
  base::SetPosixFilePermissions(w.dir.GetPath(), 0700);
  CheckEq(Reason(w.Config(), path), "", "and closed again");

  // A hooks folder that is a link: the folders where it goes count too.
  const base::FilePath shared = Folder(w.dir.GetPath().AppendASCII("shared"), 0777);
  const base::FilePath real = Folder(shared.AppendASCII("hooks"));
  const base::FilePath config = Folder(w.dir.GetPath().AppendASCII("linked-config"));
  base::WriteFile(real.AppendASCII("download-finished"), "#!/bin/sh\n");
  base::SetPosixFilePermissions(real.AppendASCII("download-finished"), 0755);
  Check(base::CreateSymbolicLink(real, config.AppendASCII("hooks")), "a linked hooks folder");
  CheckEq(Reason(config, path), "others can write to the folder " + base::MakeAbsoluteFilePath(shared).value() + " (chmod go-w)", "above where the link goes");
  base::SetPosixFilePermissions(shared, 0755);
  CheckEq(Reason(config, path), "", "closed");

#if BUILDFLAG(IS_MAC)
  const std::string hooks = w.Hooks().value();
  const std::string file = w.Hooks().AppendASCII("download-finished").value();
  const std::string folder_reason = "an access list lets others write to the folder " + hooks + " (ls -lde)";
  for (const char* entry : {"everyone allow add_file", "everyone allow add_subdirectory", "everyone allow delete", "everyone allow delete_child"}) {
    Check(Chmod({"+a", entry, hooks}), entry);
    CheckEq(Reason(w.Config(), path), folder_reason, entry);
    Check(Chmod({"-N", hooks}), "removed");
  }
  for (const char* entry : {"everyone deny delete", "everyone allow list,search,readattr", "everyone allow add_file,directory_inherit,only_inherit"}) {
    Check(Chmod({"+a", entry, hooks}), entry);
    CheckEq(Reason(w.Config(), path), "", std::string("lets nobody write there: ") + entry);
    Check(Chmod({"-N", hooks}), "removed");
  }
  Check(Chmod({"+a", std::string(getenv("USER") ? getenv("USER") : "") + " allow add_file", hooks}), "an entry for the owner");
  CheckEq(Reason(w.Config(), path), "", "the owner's own entry");
  Check(Chmod({"-N", hooks}), "removed");
  Check(Chmod({"+a", "everyone allow write", file}), "an entry on the hook");
  CheckEq(Reason(w.Config(), path), "an access list lets others write to it (ls -le)", "on the hook itself");
  Check(Chmod({"-N", file}), "removed");

  // Skipped means not run.
  Check(Chmod({"+a", "everyone allow add_file", hooks}), "again");
  w.Start();
  w.Download();
  Settle(base::Milliseconds(600));
  Check(w.reports.empty() && !base::PathExists(w.Out().AppendASCII("ran")), "a hook in a folder with such an entry does not run");
  Check(Chmod({"-N", hooks}), "removed");
#endif
}

#if BUILDFLAG(IS_MAC)
// A hook that says whether it is responsible for itself and how many exception ports it has for a crash. It is written into the temporary folder: a process that
// is responsible for itself has none of this one's file permissions, so a program under a protected folder (Downloads) would wait for the person's answer.
constexpr char kReportProcess[] = R"(#!/usr/bin/python3 -I
import ctypes, os
system = ctypes.CDLL(None)
own = system.responsibility_get_pid_responsible_for_pid(os.getpid()) == os.getpid()
task = ctypes.c_uint.in_dll(system, "mach_task_self_")
masks, ports, behaviors, flavors = [(ctypes.c_uint * 32)() for _ in range(4)]
count = ctypes.c_uint(32)
failed = system.task_get_exception_ports(task, 1 << 10, masks, ctypes.byref(count), ports, behaviors, flavors)
crash = -1 if failed else sum(1 for port in ports[:count.value] if port not in (0, 0xffffffff))
print("own-responsibility=%d crash-ports=%d" % (own, crash))
)";
#endif

// Runs `argv` through the launcher alone, past every check of the scan.
std::optional<config::HookRun> Launch(const std::vector<std::string>& argv, const base::FilePath& folder, std::string* output) {
  std::unique_ptr<crescent::HookProcess> process =
      crescent::HookProcess::Start(base::MakeRefCounted<crescent::HookProcessGroups>(), argv, {{"PATH", "/usr/bin:/bin"}}, folder);
  if (!process) return std::nullopt;
  std::optional<config::HookRun> run;
  WaitUntil([&] { return (run = process->Poll()).has_value(); });
  if (output) *output = process->Output();
  return run;
}

void TheLauncher() {
  World w;
  // No shell fallback: a file with no "#!" that got past the scan.
  const base::FilePath plain = w.Put("plain", "echo ran > '" + w.out("ran") + "'\n", 0700);
  const std::optional<config::HookRun> run = Launch({plain.value()}, w.Config(), nullptr);
  Settle(base::Milliseconds(300));
  Check(!base::PathExists(w.Out().AppendASCII("ran")), "a file with no #! is never handed to a shell");
#if BUILDFLAG(IS_MAC)
  Check(!run.has_value(), "and is not started at all");
#else
  Check(run.has_value() && run->failed(), "and ends without running");
#endif
  Check(!Launch({"echo", "x"}, w.Config(), nullptr).has_value() || BUILDFLAG(IS_LINUX), "nothing is looked up on PATH");

#if BUILDFLAG(IS_MAC)
  // The new process is responsible for itself and has none of this one's exception ports for a crash.
  mach_port_t port = MACH_PORT_NULL;
  Check(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS &&
            mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) == KERN_SUCCESS &&
            task_set_exception_ports(mach_task_self(), EXC_MASK_CRASH, port, EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES, THREAD_STATE_NONE) == KERN_SUCCESS,
        "an exception port of this process");
  const base::FilePath probe = w.Put("report-process", kReportProcess);
  std::string report;
  Check(Launch({probe.value()}, w.Config(), &report).has_value(), "the probe as a hook");
  CheckEq(report, "own-responsibility=1 crash-ports=0\n", "its own responsibility, no exception ports");
  // The same started the ordinary way inherits both, so the check above says something.
  std::string inherited;
  base::GetAppOutput({probe.value()}, &inherited);
  Check(inherited == "own-responsibility=0 crash-ports=1\n", "an ordinary child inherits both: " + inherited);
  task_set_exception_ports(mach_task_self(), EXC_MASK_CRASH, MACH_PORT_NULL, EXCEPTION_DEFAULT, THREAD_STATE_NONE);
#endif
}

// What a hook starts with, through the real launcher: this program ignores SIGPIPE, as the browser does, and holds a descriptor that an exec would pass on.
void NothingOfTheBrowsersIsInherited() {
  World w;
  const base::ScopedFD null(open("/dev/null", O_RDONLY));
  Check(null.is_valid() && dup2(null.get(), 200) == 200 && fcntl(200, F_GETFD) == 0, "a descriptor an ordinary exec would keep");
  // Asked of the shell itself, which opens nothing to answer (it keeps its own script at 255).
  w.Script("download-finished.d/1-descriptors", "l=\ni=3\nwhile [ $i -le 254 ]; do [ -e /dev/fd/$i ] && l=\"$l $i\"; i=$((i+1)); done\n"
                                                "[ -e /dev/fd/0 ] && [ -e /dev/fd/1 ] && [ -e /dev/fd/2 ] && echo \"standard, and:$l\"");
  w.Put("download-finished.d/2-signals",
        "#!/bin/bash\nyes | head -1\necho \"yes ${PIPESTATUS[0]}\" >> '" + w.out("signals") + "'\n");
  w.Start();
  const base::TimeTicks start = base::TimeTicks::Now();
  w.Download();
  Check(w.Reports(2), "both ran");
  const HookReport* fds = w.Report("download-finished.d/1-descriptors");
  CheckEq(fds ? fds->output : std::string(), "standard, and:\n", "only the input and the two outputs");
  const HookReport* signals = w.Report("download-finished.d/2-signals");
  Check(signals && !signals->run.failed() && signals->output == "y\n" && base::TimeTicks::Now() - start < base::Seconds(10), "yes | head -1 ends at once");
  CheckEq(Joined(Lines(w.Out().AppendASCII("signals"))), "yes 141", "stopped by SIGPIPE, which is back at its default");
  close(200);
}

void WhatAHookIsGiven() {
  World w;
  const std::string env = w.out("env");
  // /bin/sh adds PWD, SHLVL and _ to what it was given.
  w.Script("download-finished",
           "/usr/bin/env > '" + env + "'\npwd -P > '" + w.out("pwd") + "'\nif read x; then echo input; else echo no-input; fi > '" + w.out("stdin") +
               "'\nps -o pgid= $$ > '" + w.out("pgid") + "'\necho $$ > '" + w.out("pid") + "'\necho out-line\necho err-line >&2");
  setenv("LANG", "en_US.UTF-8", 1);
  setenv("LC_CTYPE", "en_US.UTF-8", 1);
  setenv("CRESCENT_SMOKE_SECRET", "not-for-hooks", 1);
  w.Start();
  w.Download();
  Check(w.Reports(1), "ran");
  std::set<std::string> names;
  std::string config_dir, event;
  for (const std::string& line : Lines(base::FilePath(env))) {
    const size_t equals = line.find('=');
    const std::string name = line.substr(0, equals);
    if (name == "PWD" || name == "SHLVL" || name == "_" || name == "OLDPWD") continue;
    names.insert(name);
    if (name == "CRESCENT_CONFIG_DIR") config_dir = line.substr(equals + 1);
    if (name == "CRESCENT_EVENT") event = line.substr(equals + 1);
  }
  std::set<std::string> want = {"CRESCENT_CONFIG_DIR", "CRESCENT_EVENT"};
  for (const char* name : config::kInheritedHookEnvironment) {
    if (getenv(name)) want.insert(name);
  }
#if BUILDFLAG(IS_LINUX)
  for (const char* name : config::kInheritedLinuxHookEnvironment) {
    if (getenv(name)) want.insert(name);
  }
#endif
  CheckEq(Joined({names.begin(), names.end()}), Joined({want.begin(), want.end()}), "the environment holds only these");
  CheckEq(config_dir, w.Config().value(), "CRESCENT_CONFIG_DIR");
  CheckEq(event, "download-finished", "CRESCENT_EVENT");
  CheckEq(Joined(Lines(w.Out().AppendASCII("pwd"))), base::MakeAbsoluteFilePath(w.Config()).value(), "the working folder is the config folder");
  CheckEq(Joined(Lines(w.Out().AppendASCII("stdin"))), "no-input", "nothing on the input");
  std::string pgid = Read(w.Out().AppendASCII("pgid")), pid = Read(w.Out().AppendASCII("pid"));
  pgid = std::string(base::TrimWhitespaceASCII(pgid, base::TRIM_ALL));
  pid = std::string(base::TrimWhitespaceASCII(pid, base::TRIM_ALL));
  Check(!pid.empty() && pgid == pid && pgid != base::NumberToString(getpgrp()), "a process group of its own");
  Check(w.reports[0].output == "out-line\n" && w.reports[0].errors == "err-line\n" && !w.reports[0].run.failed(), "both streams are captured");
  unsetenv("CRESCENT_SMOKE_SECRET");
  // A file's path is handed over as its own bytes, whatever they are.
  w.Script("download-finished", "printf '%s' \"$1\"");
  w.Download("/tmp/not utf-8 \xff\xfe");
  Check(w.Reports(2) && w.reports[1].output == "/tmp/not utf-8 \xff\xfe", "the bytes of the path");
}

bool Alive(const base::FilePath& pid_file);

void OutputIsBounded() {
  World w;
  w.Script("download-finished",
           "head -c 200000 /dev/zero | tr '\\0' o\necho\necho last-out\nhead -c 200000 /dev/zero | tr '\\0' e >&2\necho >&2\necho last-err >&2\nexit 2");
  // Far more than is ever kept, with pauses.
  w.Script("profile-switched", "i=0\nwhile [ $i -lt 8 ]; do head -c 700000 /dev/zero | tr '\\0' x; sleep 0.15; i=$((i+1)); done\necho; echo the-end");
  // One that leaves a process behind which never stops writing.
  w.Script("post-update", "yes noise &\necho $! > '" + w.out("writer") + "'\nsleep 0.3");
  w.Start();
  w.Look();
  w.Download();
  w.Person("b", "B");
  w.events->BrowserStarted("1", w.Data());
  w.events->BrowserStarted("2", w.Data());
  Check(w.Reports(3), "all three ran");
  const HookReport* loud = w.Report("download-finished");
  Check(loud && loud->output.size() == crescent::kHookCaptureBytes && loud->errors.size() == crescent::kHookCaptureBytes, "64 KiB of each stream is kept");
  Check(loud && loud->output.ends_with("\nlast-out\n") && loud->errors.ends_with("\nlast-err\n"), "and it is the end");
  if (loud) CheckEq(loud->run.last_error_line, "last-err", "the last line of stderr");
  const HookReport* endless = w.Report("profile-switched");
  Check(endless && endless->output.size() == crescent::kHookCaptureBytes && endless->output.ends_with("\nthe-end\n"), "a very long output keeps its end");
  const HookReport* writer = w.Report("post-update");
  Check(writer && !writer->run.failed() && writer->output.size() <= crescent::kHookCaptureBytes, "a writer left behind does not hold the hook up");
  Check(WaitUntil([&] { return !Alive(w.Out().AppendASCII("writer")); }, base::Seconds(10)), "and is stopped by the closed pipe: nothing grows");
}

bool Alive(const base::FilePath& pid_file) {
  int pid = 0;
  return base::StringToInt(base::TrimWhitespaceASCII(Read(pid_file), base::TRIM_ALL), &pid) && pid > 0 && kill(pid, 0) == 0;
}

void TooSlowIsStopped() {
  World w;
  // One that ends at TERM (with the process it started), and one that ignores it and is killed.
  w.Script("download-finished", "sleep 60 &\necho $! > '" + w.out("child") + "'\necho $$ > '" + w.out("self") + "'\necho working >&2\nwait");
  w.Script("profile-switched", "trap '' TERM\necho $$ > '" + w.out("stubborn") + "'\nwhile :; do sleep 0.2; done");
  HookRunnerOptions options = World::Quick();
  options.timeout = base::Seconds(1);
  options.kill_grace = base::Seconds(1);
  w.Start(options);
  const base::TimeTicks start = base::TimeTicks::Now();
  w.Look();
  w.Download();
  w.Person("b", "B");
  Check(w.Reports(1), "the first is stopped");
  Check(w.reports[0].path == "download-finished" && w.reports[0].run.outcome == config::HookRun::Outcome::kTimedOut, "timed out");
  Check(base::TimeTicks::Now() - start < base::Seconds(10), "at its time, not when it would have ended");
  Check(WaitUntil([&] { return !Alive(w.Out().AppendASCII("child")); }, base::Seconds(5)) && !Alive(w.Out().AppendASCII("self")), "with what it started");
  Check(w.Reports(2), "the stubborn one too");
  Check(w.reports[1].run.outcome == config::HookRun::Outcome::kTimedOut && base::TimeTicks::Now() - start >= base::Seconds(2), "killed after the grace time");
  Check(!Alive(w.Out().AppendASCII("stubborn")), "and gone");
  Check(WaitUntil([&] {
          return w.Entry("download-finished") && w.Entry("download-finished")->last_run.has_value() && w.Entry("profile-switched") &&
                 w.Entry("profile-switched")->last_run.has_value();
        }),
        "the status has both");
  CheckEq(config::HooksStatusLine(w.service->hooks_status()), "hooks: download-finished timed out (and 1 more)", "Settings says so");
}

void FourAtOnce() {
  World w;
  const std::string running = w.out("running");
  base::CreateDirectory(base::FilePath(running));
  for (config::HookEvent event : config::kHookEvents) {
    w.Script(config::HookEventName(event), "mkdir '" + running + "'/$$\nls '" + running + "' | wc -l >> '" + w.out("counts") + "'\nsleep 1\nrmdir '" + running + "'/$$");
  }
  w.Start();
  w.events->BrowserStarted("1", w.Data());
  w.events->BrowserStarted("2", w.Data());
  w.Look();
  w.front = {"b", "B", "2", "two", "lumen", "mono"};
  w.Look();
  w.Download();
  Check(w.Reports(5), "all five ran");
  int most = 0;
  for (const std::string& line : Lines(w.Out().AppendASCII("counts"))) {
    int count = 0;
    base::StringToInt(base::TrimWhitespaceASCII(line, base::TRIM_ALL), &count);
    most = std::max(most, count);
  }
  Check(most == 4, "four at once, no more: " + base::NumberToString(most));
}

void QueueCap() {
  World w;
  const std::string ran = w.out("ran");
  auto many = [&](const std::string& folder, const std::string& file) {
    for (int i = 0; i < 40; ++i) {
      w.Script(folder + std::string(i < 10 ? "0" : "") + base::NumberToString(i), "basename \"$0\" >> '" + w.out(file.c_str()) + "'");
    }
  };
  many("download-finished.d/", "ran");
  many("space-switched.d/", "spaces");
  w.Start();
  w.Download();
  Check(w.Reports(33, base::Seconds(60)), "one runs and 32 wait");
  Settle(base::Milliseconds(500));
  const std::vector<std::string> lines = Lines(base::FilePath(ran));
  Check(lines.size() == 33 && lines.front() == "00" && lines.back() == "32", "the newest are dropped: " + base::NumberToString(lines.size()));
  // A state event's firing is never cut.
  w.Space("1", "one");
  w.Space("2", "two");
  Check(WaitUntil([&] { return w.Count("spaces") == 40; }, base::Seconds(60)), "all forty files of a state event run");
}

void FailingHooksOnlyWarn() {
  World w;
  w.Script("space-switched", "echo first-error >&2\necho boom >&2\nexit 3");
  w.Put("space-switched.d/1-no-interpreter", "#!/no/such/interpreter\n");
  w.Script("space-switched.d/2-after", "echo after >> '" + w.out("after") + "'");
  w.Script("space-switched.d/3-signal", "kill -KILL $$");
  w.Start();
  w.Space("1", "one");
  w.Space("2", "two");
  Check(w.Reports(4), "every one is tried");
  CheckEq(Joined(Lines(w.Out().AppendASCII("after"))), "after", "a failing hook stops nothing after it");
  const HookReport* failed = w.Report("space-switched");
  Check(failed && failed->run.outcome == config::HookRun::Outcome::kExited && failed->run.code == 3 && failed->run.last_error_line == "boom", "exit code and last line");
  Check(w.Report("space-switched.d/1-no-interpreter") && w.Report("space-switched.d/1-no-interpreter")->run.failed(), "one that cannot start");
  Check(w.Report("space-switched.d/3-signal") && w.Report("space-switched.d/3-signal")->run.outcome == config::HookRun::Outcome::kSignalled, "one stopped by a signal");
  // Status: the entry, and the file the person or their agent reads.
  Check(WaitUntil([&] { const auto* entry = w.Entry("space-switched.d/3-signal"); return entry && entry->last_run.has_value(); }), "the status has the runs");
  CheckEq(config::HooksStatusLine(w.service->hooks_status()), "hooks: space-switched exited with 3 (and 2 more)", "Settings line");
  auto wrote = [&] { return Read(w.StatusFile()).find("was stopped by signal 9") != std::string::npos; };
  Check(WaitUntil(wrote), "written");
  const auto json = base::JSONReader::ReadDict(Read(w.StatusFile()), base::JSON_PARSE_RFC);
  const base::DictValue* hooks = json ? json->FindDict("hooks") : nullptr;
  const base::ListValue* events = hooks ? hooks->FindList("events") : nullptr;
  Check(events && events->size() == 6 && json->FindList("files"), "config-status.json lists the files and the six events");
  bool found = false;
  if (events) {
    for (const base::Value& event : *events) {
      if (*event.GetDict().FindString("event") != "space-switched") continue;
      for (const base::Value& hook : *event.GetDict().FindList("hooks")) {
        const base::DictValue& entry = hook.GetDict();
        if (*entry.FindString("path") != "space-switched") continue;
        const base::DictValue* run = entry.FindDict("lastRun");
        found = run && run->FindInt("exit") == 3 && *run->FindString("stderr") == "boom" && run->FindString("time")->size() > 10;
      }
    }
  }
  Check(found, "the last run: time, exit code and the last line of stderr");
}

void OnlyTheLastOfABurst() {
  World w;
  w.Recorder("space-switched", "spaces");
  w.Start(HookRunnerOptions());  // the real 500 ms
  w.Space("0", "zero");
  w.Space("1", "one");
  Settle(base::Milliseconds(200));
  w.Space("2", "two");
  Settle(base::Milliseconds(200));
  w.Space("3", "three");
  Check(w.Reports(1), "one runs");
  Settle(base::Milliseconds(900));
  CheckEq(Joined(Lines(w.Out().AppendASCII("spaces"))), "space-switched [three] [3]", "only the last of a burst");
  w.Space("4", "four");
  Check(w.Reports(2), "a later one runs again");

  // A stream that never pauses long enough still runs, 2 s after it began.
  const base::TimeTicks start = base::TimeTicks::Now();
  for (int i = 5; i < 18; ++i) {
    w.Space(base::NumberToString(i), "stream");
    Settle(base::Milliseconds(200));
  }
  Check(w.reports.size() == 3, "one run while the stream went on for " + base::NumberToString((base::TimeTicks::Now() - start).InMilliseconds()) + " ms");
  Check(w.Reports(4), "and the last of it after");
  CheckEq(Lines(w.Out().AppendASCII("spaces")).back(), "space-switched [stream] [17]", "the latest state");
}

void EveryDownloadRuns() {
  World w;
  w.Recorder("download-finished", "downloads");
  w.Start(HookRunnerOptions());  // the real 500 ms, which downloads do not use
  w.Download("/tmp/first.zip");
  Settle(base::Milliseconds(50));
  w.Download("/tmp/second.zip");
  Check(w.Reports(2), "two downloads within 100 ms");
  std::vector<std::string> lines = Lines(w.Out().AppendASCII("downloads"));
  std::ranges::sort(lines);
  CheckEq(Joined(lines), "download-finished [/tmp/first.zip],download-finished [/tmp/second.zip]", "both are told");
}

void AStateEventRunsInOrder() {
  World w;
  const std::string order = w.out("order");
  w.Script("space-switched", "echo \"start $2\" >> '" + order + "'\nsleep 1\necho \"end $2\" >> '" + order + "'");
  w.Start();
  w.Space("1", "one");
  w.Space("2", "two");
  Check(WaitUntil([&] { return base::PathExists(base::FilePath(order)); }), "the first is running");
  w.Space("3", "three");
  Settle(base::Milliseconds(250));
  w.Space("4", "four");
  Check(w.Reports(2), "two runs");
  Settle(base::Milliseconds(1300));
  CheckEq(Joined(Lines(base::FilePath(order))), "start 2,end 2,start 4,end 4", "never two at once, and only the latest waits");
}

void AddedAndRemovedWhileRunning() {
  World w;
  base::DeletePathRecursively(w.Hooks());
  w.Start();
  Check(w.service->hooks_status().supported && !w.service->hooks_status().folder_exists, "no hooks folder yet");
  w.events->DownloadFinished(Profile::kRegular, base::FilePath("/tmp/none"));
  Settle(base::Milliseconds(400));
  Check(w.reports.empty(), "nothing runs until the person makes a hook");

  base::CreateDirectory(w.Hooks());
  base::SetPosixFilePermissions(w.Hooks(), 0755);
  w.Recorder("download-finished", "downloads");
  Check(WaitUntil([&] { return w.Entry("download-finished") && w.Entry("download-finished")->skipped.empty(); }), "an added hook is listed without a restart");
  w.events->DownloadFinished(Profile::kRegular, base::FilePath("/tmp/one"));
  Check(w.Reports(1), "and runs");
  base::SetPosixFilePermissions(w.Hooks().AppendASCII("download-finished"), 0644);
  Check(WaitUntil([&] { return w.Entry("download-finished") && !w.Entry("download-finished")->skipped.empty(); }), "a mode change is seen");
  base::DeleteFile(w.Hooks().AppendASCII("download-finished"));
  Check(WaitUntil([&] { return !w.Entry("download-finished"); }), "a removed hook is dropped");
  w.events->DownloadFinished(Profile::kRegular, base::FilePath("/tmp/two"));
  Settle(base::Milliseconds(400));
  Check(w.reports.size() == 1, "and does not run");

  // A hooks folder that is a link (a dotfile manager's) is watched where it goes.
  const base::FilePath real = w.dir.GetPath().AppendASCII("dotfiles-hooks");
  base::DeletePathRecursively(w.Hooks());
  base::CreateDirectory(real);
  base::SetPosixFilePermissions(real, 0755);
  Check(base::CreateSymbolicLink(real, w.Hooks()), "a linked hooks folder");
  Check(WaitUntil([&] { return w.service->hooks_status().folder_exists; }), "seen");
  Settle(base::Seconds(1));
  w.Recorder("post-update", "updates");
  Check(WaitUntil([&] { return w.Entry("post-update") != nullptr; }), "a hook added through the link is listed");
}

void AQuitStopsHooks() {
  World w;
  w.Script("download-finished", "trap 'echo termed > \"" + w.out("termed") + "\"; exit 0' TERM\nsleep 60 &\necho $! > '" + w.out("child") +
                                    "'\necho started > '" + w.out("started") + "'\nwait");
  w.Script("download-finished.d/after", "echo ran > '" + w.out("after") + "'");
  w.Start();
  w.Download();
  Check(WaitUntil([&] { return base::PathExists(w.Out().AppendASCII("started")); }), "running");
  const base::TimeTicks stop = base::TimeTicks::Now();
  w.Stop();
  Check(base::TimeTicks::Now() - stop < base::Milliseconds(500), "the quit waits for no hook");
  Check(WaitUntil([&] { return base::PathExists(w.Out().AppendASCII("termed")); }, base::Seconds(10)), "the hook got TERM");
  Check(WaitUntil([&] { return !Alive(w.Out().AppendASCII("child")); }, base::Seconds(10)), "and so did what it had started");
  Settle(base::Milliseconds(600));
  Check(!base::PathExists(w.Out().AppendASCII("after")), "what waited is dropped");
}

#endif  // BUILDFLAG(IS_POSIX)

}  // namespace

int main(int argc, char** argv) {
#if BUILDFLAG(IS_POSIX)
  signal(SIGPIPE, SIG_IGN);  // as the browser does
#endif
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
#if BUILDFLAG(IS_POSIX)
  EveryEventAndItsArguments();
  TheFrontWindow();
  PrivateAndGuestRunNothing();
  FolderOrder();
  WhatIsSkipped();
  TheFoldersAbove();
  TheLauncher();
  NothingOfTheBrowsersIsInherited();
  WhatAHookIsGiven();
  OutputIsBounded();
  TooSlowIsStopped();
  FourAtOnce();
  QueueCap();
  FailingHooksOnlyWarn();
  OnlyTheLastOfABurst();
  EveryDownloadRuns();
  AStateEventRunsInOrder();
  AddedAndRemovedWhileRunning();
  AQuitStopsHooks();
#else
  Check(!crescent::HooksSupported(), "hooks are not run on this platform");
#endif
  printf("hooks: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
