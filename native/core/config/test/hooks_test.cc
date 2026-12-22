// Copyright 2026 Crescent Authors. MIT License.
// Tests for the rules of hooks (hooks.h): events and arguments, post-update, what the front window shows and what of it changed, who may fire, which files run
// and why one does not, the folders above them, the order, the environment, the debounce and queue rules, the output tail, and what config-status.json and
// Settings say.
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/hooks.h"
#include "native/core/config/loader.h"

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

std::string Joined(const std::vector<std::string>& parts) {
  std::string out;
  for (const std::string& part : parts) out += "[" + part + "]";
  return out;
}

void Events() {
  g_section = "events";
  std::string names;
  for (HookEvent event : kHookEvents) names += std::string(HookEventName(event)) + " ";
  CheckEq(names, "space-switched theme-changed download-finished profile-switched post-update themed-written ", "the six events");
  CheckEq(HookEventFolderName(HookEvent::kDownloadFinished), "download-finished.d", "the folder of an event");
  CheckEq(Joined(SpaceSwitchedHook("Work", "s1").arguments), "[Work][s1]", "space-switched");
  CheckEq(Joined(ThemeChangedHook("lumen", "mono").arguments), "[lumen][mono]", "theme-changed");
  CheckEq(Joined(DownloadFinishedHook("/d/a b.zip").arguments), "[/d/a b.zip]", "download-finished");
  CheckEq(Joined(ProfileSwitchedHook("Home; rm -rf /").arguments), "[Home; rm -rf /]", "an argument is one argument, whatever it holds");
  CheckEq(Joined(PostUpdateHook("0.1.0", "0.2.0").arguments), "[0.1.0][0.2.0]", "post-update");
  CheckEq(Joined(ThemedWrittenHook({"/c/themed/out/a.css", "/h/b.css"}).arguments), "[/c/themed/out/a.css][/h/b.css]", "themed-written: each file is one argument");
  CheckEq(HookEventFolderName(HookEvent::kThemedWritten), "themed-written.d", "the folder of themed-written");
  Check(ThemedWrittenHook(std::vector<std::string>(200, "/f")).arguments.size() == 128, "themed-written: at most 128 files are named");
  Check(ThemedWrittenHook(std::vector<std::string>(128, "/f")).arguments.size() == 128, "(and 128 are all named)");
  CheckEq(Joined(ProfileSwitchedHook(std::string_view("a\0b", 3)).arguments), "[a]", "an argument ends at a NUL");

  Check(!PostUpdateAtStart(std::nullopt, "2", true).has_value(), "a first install fires nothing");
  Check(!PostUpdateAtStart(std::string(), "2", true).has_value(), "an empty record fires nothing");
  Check(!PostUpdateAtStart(std::string("2"), "2", false).has_value(), "the same version fires nothing");
  Check(!PostUpdateAtStart(std::string("2"), "", false).has_value(), "an unknown version fires nothing");
  const auto update = PostUpdateAtStart(std::string("1"), "2", true);
  Check(update.has_value() && *update == PostUpdateHook("1", "2"), "a greater version fires, with both");
  Check(!PostUpdateAtStart(std::string("3"), "2", false).has_value(), "a downgrade fires nothing");

  Check(HookMayFire(HookProfile::kRegular) && HookMayFire(HookProfile::kBrowser), "a regular Profile and the browser itself fire");
  Check(!HookMayFire(HookProfile::kPrivate) && !HookMayFire(HookProfile::kGuest), "private and guest windows never fire");
  std::string state;
  for (HookEvent event : kHookEvents) state += IsStateHookEvent(event) ? std::string(HookEventName(event)) + " " : std::string();
  CheckEq(state, "space-switched theme-changed profile-switched ", "the state events");
}

std::string Told(const std::vector<HookInvocation>& fired) {
  std::string out;
  for (const HookInvocation& invocation : fired) out += std::string(HookEventName(invocation.event)) + Joined(invocation.arguments) + " ";
  return out;
}

void Front() {
  g_section = "front";
  const HookFrontState home{"/d/Default", "Ada", "s1", "Home", "prism", "spectrum"};
  HookFrontTracker tracker;
  CheckEq(Told(tracker.Note(home, false)), "", "the first value is only remembered");
  CheckEq(Told(tracker.Note(home, false)), "", "the same window again (a focus, a theme applied again) changes nothing");
  HookFrontState other_space = home;
  other_space.space_id = "s2";
  other_space.space_name = "Work";
  CheckEq(Told(tracker.Note(other_space, false)), "space-switched[Work][s2] ", "another Space");
  HookFrontState renamed = other_space;
  renamed.space_name = "Job";
  renamed.profile_name = "Ada L";
  CheckEq(Told(tracker.Note(renamed, false)), "", "a new name is no switch");
  HookFrontState look = other_space;
  look.colour_mode = "mono";
  CheckEq(Told(tracker.Note(look, false)), "theme-changed[prism][mono] ", "the colour mode alone");
  look.theme = "lumen";
  CheckEq(Told(tracker.Note(look, false)), "theme-changed[lumen][mono] ", "the theme alone");
  // Another Profile's window: the same Space id there is another Space.
  const HookFrontState work{"/d/Profile 1", "Work", "s2", "Other", "lumen", "mono"};
  CheckEq(Told(tracker.Note(work, false)), "profile-switched[Work] space-switched[Other][s2] ", "another Profile; the look is the same");
  CheckEq(Told(tracker.Note(home, false)), "profile-switched[Ada] space-switched[Home][s1] theme-changed[prism][spectrum] ", "and back");
  CheckEq(Told(tracker.Note(work, true)), "", "nothing fires while quiet");
  CheckEq(Told(tracker.Note(work, false)), "", "and what was seen then is where it starts from");
  HookFrontState unknown;
  CheckEq(Told(tracker.Note(unknown, false)), "", "what is not known is not compared");
  CheckEq(Told(tracker.Note(work, false)), "", "nor forgotten");
}

HookFolderFacts Folder(uint32_t owner, uint32_t mode, bool acl = false, std::string path = "/f") { return {std::move(path), owner, mode, acl}; }

HookFileFacts Good() {
  HookFileFacts facts;
  facts.owner = 501;
  facts.mode = 0755;
  facts.folders = {Folder(501, 0755), Folder(0, 0755, false, "/")};
  facts.head = "#!/b";
  return facts;
}

void Folders() {
  g_section = "folders";
  CheckEq(HookFolderSkipReason({Folder(501, 0700), Folder(501, 0755), Folder(0, 01777, false, "/tmp"), Folder(0, 0755, false, "/")}, 501), "",
          "yours or root's, and nobody else may write");
  CheckEq(HookFolderSkipReason({Folder(502, 0755, false, "/x")}, 501), "the folder /x belongs to another user", "another user's");
  CheckEq(HookFolderSkipReason({Folder(501, 0775, false, "/x")}, 501), "others can write to the folder /x (chmod go-w)", "group writable");
  CheckEq(HookFolderSkipReason({Folder(501, 0757, false, "/x")}, 501), "others can write to the folder /x (chmod go-w)", "world writable");
  CheckEq(HookFolderSkipReason({Folder(0, 0775, false, "/x")}, 501), "others can write to the folder /x (chmod go-w)", "root's, but its group may write");
  CheckEq(HookFolderSkipReason({Folder(0, 01777)}, 501), "", "root's with the sticky bit (/tmp)");
  CheckEq(HookFolderSkipReason({Folder(501, 01777, false, "/x")}, 501), "others can write to the folder /x (chmod go-w)", "your own sticky folder is not /tmp");
  CheckEq(HookFolderSkipReason({Folder(502, 01777, false, "/x")}, 501), "the folder /x belongs to another user", "another user's sticky folder");
  CheckEq(HookFolderSkipReason({Folder(501, 0700, true, "/x")}, 501), "an access list lets others write to the folder /x (ls -lde)", "an access list");
  CheckEq(HookFolderSkipReason({Folder(0, 01777, true, "/x")}, 501), "an access list lets others write to the folder /x (ls -lde)", "also with the sticky bit");
  // Each level of the chain counts.
  for (size_t level = 0; level < 4; ++level) {
    for (const HookFolderFacts& bad : {Folder(502, 0755, false, "/bad"), Folder(501, 0775, false, "/bad"), Folder(0, 0757, false, "/bad"),
                                       Folder(501, 0755, true, "/bad")}) {
      HookFileFacts facts = Good();
      facts.folders = {Folder(501, 0755), Folder(501, 0755), Folder(0, 0755), Folder(0, 0755)};
      facts.folders[level] = bad;
      Check(HookSkipReason("a", facts, 501).find("/bad") != std::string::npos, "a bad folder at level " + std::to_string(level));
    }
  }
}

void Files() {
  g_section = "files";
  CheckEq(HookSkipReason("notify.sh", Good(), 501), "", "an ordinary script runs");
  CheckEq(HookNameSkipReason(".hidden"), "its name starts with a dot", "dot file");
  CheckEq(HookNameSkipReason("a~"), "its name ends in ~ (an editor's backup)", "tilde");
  CheckEq(HookNameSkipReason("a.bak"), "its name ends in .bak", "bak");
  CheckEq(HookNameSkipReason("a.swp"), "its name ends in .swp", "swp");
  CheckEq(HookNameSkipReason("a.disabled"), "its name ends in .disabled", "disabled");
  CheckEq(HookNameSkipReason("a.baker"), "", "only the end counts");
  Check(IsIgnoredHookName(".DS_Store") && !IsIgnoredHookName(".hidden"), "only the file manager's own file is passed over without a word");
  CheckEq(HookSkipReason("a.bak", Good(), 501), "its name ends in .bak", "the name is checked first");

  HookFileFacts facts = Good();
  facts.mode = 0644;
  CheckEq(HookSkipReason("a", facts, 501), "it is not executable (chmod +x)", "not executable");
  facts = Good();
  facts.mode = 0655;
  CheckEq(HookSkipReason("a", facts, 501), "it is not executable (chmod +x)", "executable by others but not by the owner");
  for (uint32_t mode : {0775u, 0757u}) {
    facts = Good();
    facts.mode = mode;
    CheckEq(HookSkipReason("a", facts, 501), "others can write to it (chmod go-w)", "group or world writable");
  }
  facts = Good();
  facts.acl_writable = true;
  CheckEq(HookSkipReason("a", facts, 501), "an access list lets others write to it (ls -le)", "an access list on the file");
  facts = Good();
  facts.owner = 0;
  CheckEq(HookSkipReason("a", facts, 501), "it is not owned by you", "a file in hooks/ must be yours, root's too");

  g_section = "link target";
  facts = Good();
  facts.link = true;
  CheckEq(HookSkipReason("a", facts, 501), "", "a link to your own file (a dotfiles repository) runs");
  facts.owner = 0;
  CheckEq(HookSkipReason("a", facts, 501), "", "a link to one of the system's runs");
  facts.mode = 0744;
  CheckEq(HookSkipReason("a", facts, 501), "it is not executable (chmod +x)", "when you may run it");
  facts.mode = 0775;
  CheckEq(HookSkipReason("a", facts, 501), "others can write to it (chmod go-w)", "and nobody else may change it");
  facts = Good();
  facts.link = true;
  facts.owner = 502;
  CheckEq(HookSkipReason("a", facts, 501), "it is a link to a file that belongs to another user", "another user's file");
  facts = Good();
  facts.link = true;
  facts.folders.push_back(Folder(501, 0777, false, "/shared"));  // above the target
  CheckEq(HookSkipReason("a", facts, 501), "others can write to the folder /shared (chmod go-w)", "the folders above the target count");

  g_section = "files";
  facts = Good();
  facts.mode = 0111;
  facts.readable = false;
  facts.head.clear();
  CheckEq(HookSkipReason("a", facts, 501), "it can't be read", "a file that cannot be read says so, not that it has no #!");
  for (auto [type, reason] : {std::pair{HookFileType::kFolder, "it is a folder"}, std::pair{HookFileType::kOther, "it is not a regular file"},
                              std::pair{HookFileType::kBrokenLink, "it is a link to nothing"}, std::pair{HookFileType::kUnreadable, "it cannot be looked at"}}) {
    facts = Good();
    facts.type = type;
    CheckEq(HookSkipReason("a", facts, 501), reason, "a kind that never runs");
  }
  facts = Good();
  facts.head = "echo";
  CheckEq(HookSkipReason("a", facts, 501), "it does not start with #! and is not a program", "no shell is ever used for it");
  Check(LooksLikeProgram("#!") && LooksLikeProgram("\xcf\xfa\xed\xfe") && LooksLikeProgram("\x7f" "ELF") && LooksLikeProgram("\xca\xfe\xba\xbe"), "programs");
  Check(!LooksLikeProgram("") && !LooksLikeProgram("#") && !LooksLikeProgram("abcd"), "not programs");
  Check(StartsLikeLinuxProgram("#!/b", 4) && StartsLikeLinuxProgram("#!", 2) && StartsLikeLinuxProgram("\x7f" "ELF", 4), "what Linux runs itself");
  Check(!StartsLikeLinuxProgram("echo", 4) && !StartsLikeLinuxProgram("#", 1) && !StartsLikeLinuxProgram("", 0) && !StartsLikeLinuxProgram("\x7f" "EL", 3) &&
            !StartsLikeLinuxProgram("\xcf\xfa\xed\xfe", 4),
        "and what it would hand to a shell");

  std::vector<std::string> names = {"b", "10-a", "9-a", "A", "a", "\xc3\xa9"};
  SortHookNames(&names);
  CheckEq(Joined(names), "[10-a][9-a][A][a][b][\xc3\xa9]", "byte order");

  g_section = "environment";
  const std::map<std::string, std::string> browser = {{"HOME", "h"},    {"PATH", "p"},  {"LANG", "l"},        {"LC_ALL", "a"},  {"LC_CTYPE", "c"},
                                                      {"USER", "u"},    {"LOGNAME", "n"}, {"SHELL", "s"},     {"TMPDIR", "t"},  {"SECRET", "x"},
                                                      {"DISPLAY", "d"}, {"XDG_RUNTIME_DIR", "r"}, {"DBUS_SESSION_BUS_ADDRESS", "b"}, {"WAYLAND_DISPLAY", "w"},
                                                      {"XDG_SESSION_TYPE", "y"}, {"XDG_CURRENT_DESKTOP", "k"}, {"HYPRLAND_INSTANCE_SIGNATURE", "i"}};
  auto listed = [](const std::map<std::string, std::string>& environment) {
    std::string out;
    for (const auto& [name, value] : environment) out += name + " ";
    return out;
  };
  CheckEq(listed(HookEnvironment(browser, "/c", HookEvent::kThemeChanged, false)),
          "CRESCENT_CONFIG_DIR CRESCENT_EVENT HOME LANG LC_ALL LC_CTYPE LOGNAME PATH SHELL TMPDIR USER ", "the whole environment");
  CheckEq(listed(HookEnvironment(browser, "/c", HookEvent::kThemeChanged, true)),
          "CRESCENT_CONFIG_DIR CRESCENT_EVENT DBUS_SESSION_BUS_ADDRESS DISPLAY HOME HYPRLAND_INSTANCE_SIGNATURE LANG LC_ALL LC_CTYPE LOGNAME PATH SHELL TMPDIR "
          "USER WAYLAND_DISPLAY XDG_CURRENT_DESKTOP XDG_RUNTIME_DIR XDG_SESSION_TYPE ",
          "on Linux also the desktop session's");
  const auto environment = HookEnvironment(browser, "/h/.config/crescent", HookEvent::kThemeChanged, false);
  Check(environment.at("CRESCENT_CONFIG_DIR") == "/h/.config/crescent" && environment.at("CRESCENT_EVENT") == "theme-changed" && environment.at("PATH") == "p",
        "the values, PATH as it is");
  Check(HookEnvironment({}, "/c", HookEvent::kPostUpdate, true).size() == 2, "a name the browser does not have is not made up");
}

void Debounce() {
  g_section = "debounce";
  HookDebouncer debouncer;
  debouncer.Fire(SpaceSwitchedHook("a", "1"), 0);
  debouncer.Fire(ThemeChangedHook("prism", "mono"), 100);
  debouncer.Fire(SpaceSwitchedHook("b", "2"), 400);
  Check(debouncer.NextDue() == 600, "the window of the other event ends first");
  Check(debouncer.TakeDue(599).empty(), "nothing is due before 500 ms of quiet");
  std::vector<HookInvocation> due = debouncer.TakeDue(600);
  Check(due.size() == 1 && due[0].event == HookEvent::kThemeChanged, "each event has its own window");
  Check(debouncer.TakeDue(899).empty(), "the second firing started the window again");
  due = debouncer.TakeDue(900);
  Check(due.size() == 1 && due[0] == SpaceSwitchedHook("b", "2"), "only the last one runs");
  Check(!debouncer.NextDue().has_value(), "nothing waits");
  debouncer.Fire(SpaceSwitchedHook("c", "3"), 2000);
  Check(debouncer.TakeDue(2500).size() == 1, "a later firing is its own");

  debouncer.Fire(DownloadFinishedHook("/a"), 3000);
  debouncer.Fire(DownloadFinishedHook("/b"), 3050);
  debouncer.Fire(DownloadFinishedHook("/a"), 3050);
  Check(debouncer.NextDue() == 3000, "a download is due at once");
  due = debouncer.TakeDue(3050);
  Check(due.size() == 3 && due[0] == DownloadFinishedHook("/a") && due[1] == DownloadFinishedHook("/b"), "every download runs, in order, none replaced");
  debouncer.Fire(PostUpdateHook("1", "2"), 3100);
  Check(debouncer.TakeDue(3100).size() == 1, "post-update at once");

  // A stream that never pauses still runs: 2 s after the first of the burst.
  HookDebouncer stream;
  for (int64_t now = 10000; now <= 11900; now += 300) stream.Fire(SpaceSwitchedHook("s", std::to_string(now)), now);
  Check(stream.NextDue() == 12000, "no later than 2 s after the first");
  Check(stream.TakeDue(11999).empty(), "not before");
  due = stream.TakeDue(12000);
  Check(due.size() == 1 && due[0] == SpaceSwitchedHook("s", "11800"), "the latest of them");
  stream.Fire(SpaceSwitchedHook("t", "1"), 12100);
  Check(stream.NextDue() == 12600, "the next burst counts from its own first");
}

std::vector<uint64_t> StartAll(HookQueue& queue) {
  std::vector<uint64_t> started;
  while (auto run = queue.Start()) started.push_back(*run);
  return started;
}

void Queue() {
  g_section = "queue";
  HookQueue queue;
  // Five firings of one hook each: four run, the fifth waits.
  for (uint64_t run = 1; run <= 5; ++run) Check(queue.Add(run, run), "added");
  Check(StartAll(queue) == std::vector<uint64_t>{1, 2, 3, 4}, "at most four at once, oldest first");
  queue.Done(2);
  Check(queue.Start() == 5, "the next starts when one ends");

  HookQueue ordered;
  ordered.Add(1, 7);
  ordered.Add(2, 7);
  ordered.Add(3, 8);
  Check(ordered.Start() == 1, "first of the firing");
  Check(ordered.Start() == 3, "its second waits for the first; another firing does not");
  Check(!ordered.Start().has_value(), "nothing else may start");
  ordered.Done(1);
  Check(ordered.Start() == 2, "then the second");

  HookQueue full;
  full.Add(0, 1);
  Check(full.Start() == 0, "one runs");
  size_t accepted = 0;
  for (uint64_t run = 1; run <= 40; ++run) accepted += full.Add(run, 1) ? 1 : 0;
  Check(accepted == kMaxWaitingHooks && full.waiting() == 32 && full.running() == 1, "32 wait; the newest are dropped");

  g_section = "state order";
  HookQueue state;
  const HookEvent space = HookEvent::kSpaceSwitched;
  Check(state.AddState(space, 1, {1, 2}).empty(), "the first firing");
  Check(StartAll(state) == std::vector<uint64_t>{1}, "one after another");
  Check(state.AddState(space, 2, {3}).empty(), "a second waits");
  Check(StartAll(state).empty(), "one firing of a state event under way at a time");
  Check(state.AddState(space, 3, {4, 5}) == std::vector<uint64_t>{3}, "the latest takes the place of the one that waited");
  Check(state.AddState(HookEvent::kThemeChanged, 4, {6}).empty() && state.Start() == 6, "another state event does not wait for it");
  state.Done(1);
  Check(StartAll(state) == std::vector<uint64_t>{2}, "the firing under way goes on to its end first");
  Check(state.AddState(space, 5, {7}) == std::vector<uint64_t>{4, 5}, "what is under way is never replaced");
  Check(StartAll(state).empty(), "still waiting");
  state.Done(2);
  Check(StartAll(state) == std::vector<uint64_t>{7}, "then the latest");
  state.Done(7);
  state.Done(6);
  Check(state.running() == 0 && state.waiting() == 0, "all done");
  Check(state.AddState(space, 6, {8}).empty() && state.Start() == 8, "and the next starts at once");
  // Between two files of one firing, the next firing does not cut in.
  HookQueue between;
  for (uint64_t run = 100; run < 104; ++run) between.Add(run, run);
  StartAll(between);
  between.AddState(space, 1, {1, 2});
  between.Done(100);
  Check(between.Start() == 1, "the first file");
  between.Done(1);
  between.Done(101);
  between.AddState(space, 2, {3});
  Check(StartAll(between) == std::vector<uint64_t>{2}, "its second file, not the newer firing");

  g_section = "queue full";
  HookQueue busy;
  for (uint64_t run = 1; run <= 4; ++run) busy.Add(run, run);
  StartAll(busy);
  for (uint64_t run = 5; run <= 36; ++run) Check(busy.Add(run, run), "waiting");
  Check(!busy.Add(37, 37), "a download more is dropped");
  Check(busy.AddState(space, 50, {50}).empty() && busy.waiting() == 33, "a state event is not dropped");
  Check(busy.AddState(space, 51, {51}) == std::vector<uint64_t>{50} && busy.waiting() == 33, "the newest replaces the one that waited");
  Check(!busy.Add(38, 38), "the downloads' places are still full");
  // Its turn stays where the older one waited: more downloads behind it do not push it back.
  busy.Done(1);
  Check(busy.Start() == 5, "one place, the oldest download");
  Check(busy.Add(39, 39), "room for one download again");
  Check(busy.AddState(space, 52, {52}) == std::vector<uint64_t>{51}, "replaced again");
  std::vector<uint64_t> order;
  for (uint64_t ending = 2; busy.waiting() > 0; ) {
    busy.Done(order.empty() ? ending : order.back());
    const auto next = busy.Start();
    Check(next.has_value(), "something starts");
    if (!next) break;
    order.push_back(*next);
  }
  Check(order.size() >= 2 && order[order.size() - 2] == 52 && order.back() == 39, "the state event runs before the download that came after it");
}

void Output() {
  g_section = "output";
  CheckEq(LastOutputLine("a\nb\nlast\n\n"), "last", "the last line that says something");
  CheckEq(LastOutputLine("only"), "only", "one line");
  CheckEq(LastOutputLine(""), "", "none");
  CheckEq(LastOutputLine(std::string(600, 'x') + "end").substr(497), "end", "a long line keeps its end");
  Check(LastOutputLine(std::string(600, 'x')).size() == 500, "cut");
  CheckEq(LastOutputLine("\xc3\xa9\xc3\xa9", 3), "\xc3\xa9", "never half a character");
  CheckEq(LastOutputLines("1\n2\n3\n4\n", 2), "3\n4", "the last lines");
  CheckEq(LastOutputLines("1\n2\n", 5), "1\n2", "fewer than asked");
  CheckEq(LastOutputLines("1\n2\n3", 1), "3", "one");
}

void Status() {
  g_section = "status";
  HooksStatus status;
  status.folder_exists = true;
  status.events = {{HookEvent::kDownloadFinished, {{"download-finished", "", std::nullopt}, {"download-finished.d/notify.sh", "", std::nullopt}}, 0},
                   {HookEvent::kPostUpdate, {}, 0}};
  CheckEq(HooksStatusLine(status), "", "nothing wrong, nothing said");
  HookRun fine;
  fine.time = "T";
  status.events[0].hooks[0].last_run = fine;
  CheckEq(HooksStatusLine(status), "", "a run that worked says nothing");
  status.events[0].hooks[0].skipped = "it is not executable (chmod +x)";
  CheckEq(HooksStatusLine(status), "hooks: download-finished skipped: it is not executable (chmod +x)", "a skipped one");
  HookRun failed;
  failed.code = 1;
  failed.time = "T";
  failed.last_error_line = "no \"notifier\"";
  status.events[0].hooks[1].last_run = failed;
  CheckEq(HooksStatusLine(status), "hooks: download-finished/notify.sh exited with 1 (and 1 more)", "a failure is shown before a skipped one");
  HookRun timed = failed;
  timed.outcome = HookRun::Outcome::kTimedOut;
  CheckEq(HookRunText(timed), "timed out", "timed out");

  const std::string json = BuildHooksJson(status);
  Check(json.find("\"event\": \"download-finished\"") != std::string::npos && json.find("\"event\": \"post-update\", \"hooks\": []") != std::string::npos, "every event is listed");
  Check(json.find("\"path\": \"download-finished\", \"skipped\": \"it is not executable (chmod +x)\"") != std::string::npos, "the skipped one with its reason");
  Check(json.find("\"lastRun\": {\"time\": \"T\", \"exit\": 1, \"stderr\": \"no \\\"notifier\\\"\"}") != std::string::npos, "the last run, escaped: " + json);
  status.events[0].hooks[1].last_run = timed;
  Check(BuildHooksJson(status).find("\"exit\": \"timed out\"") != std::string::npos, "timed out in words");

  StatusDocument document;
  CheckEq(BuildStatusJson(document), "{\n  \"version\": 1,\n  \"folder\": null,\n  \"folderExists\": false,\n  \"files\": []\n}\n", "no hooks, no section");
  document.hooks = status;
  Check(BuildStatusJson(document).find(",\n  \"hooks\": {\n    \"folderExists\": true,") != std::string::npos, "the section sits in the document");

  HooksStatus unsupported;
  unsupported.supported = false;
  CheckEq(HooksStatusLine(unsupported), "", "nothing to say without a hooks folder");
  unsupported.folder_exists = true;
  CheckEq(HooksStatusLine(unsupported), "hooks run on macOS and Linux for now", "Windows");
  CheckEq(BuildHooksJson(unsupported), "{\"note\": \"hooks run on macOS and Linux for now\"}", "Windows status");
}

}  // namespace

int main() {
  Events();
  Front();
  Folders();
  Files();
  Debounce();
  Queue();
  Output();
  Status();
  std::printf("config hooks: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
