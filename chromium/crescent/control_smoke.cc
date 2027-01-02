// Copyright 2026 Crescent Authors. MIT License.
// The browser's side of the control channel (crescent/control_service.h), end to end without a window: a real listener on an IO thread, the real files in
// temporary folders, the `crescent` tool's own client (native/core/cli/control_client.h) as the well-behaved caller, and raw sockets as the others. The rules
// themselves are tested by ctest (crescent_control).
//
// Everything is under one folder made in /tmp (a Unix socket's path has to be short); nothing of the person's is looked at.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/functional/function_ref.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/message_loop/message_pump_type.h"
#include "base/posix/eintr_wrapper.h"
#include "base/run_loop.h"
#include "base/strings/string_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/test/bind.h"
#include "base/test/simple_test_tick_clock.h"
#include "base/test/test_simple_task_runner.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/thread.h"
#include "base/threading/thread_restrictions.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/change_origin.h"
#include "crescent/config_service.h"
#include "crescent/control_grants.h"
#include "crescent/control_service.h"
#include "crescent/control_socket.h"
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include "crescent/workspace_prefs.h"
#include "native/core/cli/control_client.h"
#include "native/core/config/command_registry.h"
#include "native/core/control/actions.h"
#include "native/core/control/capabilities.h"
#include "native/core/control/grants.h"
#include "native/core/control/grants_file.h"
#include "native/core/control/grants_item.h"
#include "native/core/control/listing.h"
#include "native/core/control/page_act.h"
#include "native/core/control/page_reader.h"
#include "native/core/control/page_rules.h"
#include "native/core/control/page_verbs.h"
#include "native/core/control/record.h"
#include "native/core/control/run_dir.h"
#include "native/core/control/script_log.h"
#include "native/core/control/server_files.h"
#include <native/core/sync/providers/openssl_crypto.h>

#if BUILDFLAG(IS_MAC)
#include "crescent/control_grants_keychain.h"
#endif

namespace {

namespace cli = crescent::cli;
namespace config = crescent::config;
namespace command = crescent::command;
namespace control = crescent::control;
using control::Json;

int g_checks = 0;
int g_failures = 0;
base::Thread* g_io = nullptr;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

void Settle(base::TimeDelta how_long = base::Milliseconds(200)) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}

// Runs this thread's tasks, which the browser's side needs to answer, until `condition` holds.
bool Until(base::FunctionRef<bool()> condition, base::TimeDelta limit = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + limit;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    Settle(base::Milliseconds(5));
  }
  return true;
}

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}

// The permission bits of what is there, links not followed; 0 when nothing is.
unsigned ModeOf(const base::FilePath& path) {
  struct stat info = {};
  return lstat(path.value().c_str(), &info) == 0 ? info.st_mode & 07777 : 0;
}
bool Exists(const base::FilePath& path) {
  struct stat info = {};
  return lstat(path.value().c_str(), &info) == 0;
}
bool IsSocket(const base::FilePath& path) {
  struct stat info = {};
  return lstat(path.value().c_str(), &info) == 0 && S_ISSOCK(info.st_mode);
}

const Json* Member(const Json& object, const char* key) { return object.is_object() ? object.Get(key) : nullptr; }
std::string Text(const Json& object, const char* key) {
  const Json* value = Member(object, key);
  return value && value->is_string() ? value->as_string() : std::string();
}
bool Truth(const Json& object, const char* key) {
  const Json* value = Member(object, key);
  return value && value->is_bool() && value->as_bool();
}
std::string Written(const Json& value) {
  std::string out;
  control::WriteJson(value, &out);
  return out;
}

// What the browser around the service does, answered by the test: its windows, its prompt and its commands. It outlives the service.
struct HostState {
  struct Prompt {
    std::string profile_dir;
    std::string window;
    control::PromptText text;
    std::vector<control::PromptChoice> choices;
    base::OnceCallback<void(control::PromptChoice, control::SiteAccess)> answered;
  };
  // Presses a button of the prompt on screen, with what a site's prompt has picked above it.
  void Press(control::PromptChoice choice, control::SiteAccess access = control::SiteAccess::kAsAsked) {
    Check(prompt.has_value(), "there is a prompt to answer");
    if (!prompt) return;
    base::OnceCallback<void(control::PromptChoice, control::SiteAccess)> answered = std::move(prompt->answered);
    prompt.reset();
    std::move(answered).Run(choice, access);
  }

  // A private window in front of two normal ones.
  std::vector<control::WindowFacts> windows = {{"Default", true, true, "3"}, {"Default", true, false, "7"}, {"Default", true, false, "9"}};
  bool can_ask = true;  // false: there is no window to show a prompt in
  bool busy = false;    // the window it would be shown in has a dialog of its own
  int busy_asks = 0;    // how often it was not shown for that
  std::optional<Prompt> prompt;
  int shown = 0;
  int withdrawn = 0;             // taken away unanswered
  std::vector<std::string> ran;  // "<window> <command>"
  control::RunOutcome outcome = control::RunOutcome::kRan;
  bool other_open = false;  // the second Profile is loaded too
  std::map<std::string, control::BrowsingFacts> browsing;  // by Profile directory
  std::vector<bool> settled;                               // for each read of them, whether pin changes were to be carried first
  std::vector<std::string> read_as;                        // for each read, the script the change origin named (none should be)
  std::vector<std::string> acted;                          // each thing an action asked of the browser
  std::vector<std::string> actors;                         // for each of those, the script the change origin named
  // For the page verbs: a tab that is opened is listed from then on, and one that is closed no longer is, as in the browser.
  bool real_tabs = false;
  int pages_made = 0;
  int keys_made = 0;
  std::vector<std::string> navigations;  // "<kind> <live tab>[ <address>]"
  control::NavigationOutcome navigation = control::NavigationOutcome::kLoaded;
  bool hold_loads = false;  // a load does not end until the test says so, or ever
  base::RepeatingClosure on_navigate;  // run as the host is asked to go to a page, for what takes time or changes things meanwhile
  base::RepeatingClosure on_looked;    // run as the host is asked what the windows show, before it says
  std::vector<base::OnceCallback<void(control::NavigationResult)>> loads;
  std::vector<std::string> shown_tabs;  // live ids
  std::vector<std::string> held;        // the live tabs the page sessions hold, as last told
  size_t sessions = 0;
  std::vector<std::string> places;      // the places of the throwaway sessions, as last told
  // What the browser says of every close, when the test wants one that the tabs' facts would not give.
  std::optional<control::CloseOutcome> close_outcome;
  bool split_picker = false;  // a window shows the picker of a new split pane
  std::string refused_id;  // a command RunRefusal refuses
  // For the read verbs: what a page is asked through the protocol, answered by the test. Each is "<live tab> <method>".
  std::vector<std::string> cdp_sent;
  base::RepeatingCallback<control::CdpReply(const std::string& live, const std::string& method, const Json& params)> cdp_answer;
  bool hold_cdp = false;  // the answers wait until the test lets them go
  std::vector<base::OnceClosure> held_cdp;
  // The page's documents, by tab: a read is bound to the one there is when it opens, and nothing is sent to another. A test that loads another document in a
  // tab raises its number.
  std::map<std::string, uint64_t> documents;
  bool navigating = false;                             // a navigation to another document is under way in every tab
  std::map<uint64_t, std::pair<std::string, uint64_t>> reads;  // the open reads: the tab, and the document each is bound to
  uint64_t last_read = 0;
  size_t opens = 0;                                    // how many times a read was opened
  size_t moved_sends = 0;                              // sends that were not made, because the page had another document
  std::vector<uint64_t> closed_reads;                  // in the order they were closed
  // For the theme verbs: each time the host was asked to render the theme templates ("check" or "render", then the template, or "*"), and what it answers.
  std::vector<std::string> themes;
  bool themes_running = true;
  // `theme look`: what was asked for and when, what is answered, and the answers held back.
  std::vector<std::string> looks;
  std::vector<base::TimeTicks> looks_at;
  std::optional<control::Error> look_error;
  control::ThemeLook look;
  bool hold_looks = false;
  std::vector<base::OnceClosure> held_looks;
  std::vector<scoped_refptr<crescent::ControlHost::LookStop>> look_stops;  // of each look, in order

  // For the record verbs: what was asked of the recorder, what it answers, and whether a script's film runs.
  std::vector<control::RecordAsk> records;
  std::optional<control::Error> record_error;
  bool filming = false;
  int film_stops = 0;
  bool hold_records = false;
  std::vector<base::OnceClosure> held_records;

  // The listed tab with this id in the window with this number, in any Profile's facts.
  control::TabFacts* Listed(const std::string& window, const std::string& id) {
    for (auto& [dir, facts] : browsing) {
      for (control::WindowTabs& listed : facts.windows) {
        for (control::TabFacts& tab : listed.tabs) {
          if (listed.id == window && tab.id == id) return &tab;
        }
      }
    }
    return nullptr;
  }
  // The tab with this live id, and the window it is in.
  control::TabFacts* Live(const std::string& live, std::string* window = nullptr) {
    for (auto& [dir, facts] : browsing) {
      for (control::WindowTabs& listed : facts.windows) {
        for (control::TabFacts& tab : listed.tabs) {
          if (tab.live != live) continue;
          if (window) *window = listed.id;
          return &tab;
        }
      }
    }
    return nullptr;
  }
};

// What a closed read waited for is not answered.
void RunCdpReply(HostState* state, uint64_t read, std::function<void(control::CdpReply)> done, control::CdpReply reply) {
  if (state->reads.contains(read)) done(std::move(reply));
}
void RunCdpTask(std::function<void()> task) {
  task();
}

// Two Profiles: one that is open and in front, and one that is loaded only when the test says so.
class FakeHost : public crescent::ControlHost {
 public:
  explicit FakeHost(HostState* state) : state_(state) {}
  std::vector<control::ProfileFacts> Profiles() override {
    return {{"Default", "Personal", true, true}, {"Profile 1", "Work", state_->other_open, false}};
  }
  std::vector<control::WindowFacts> Windows() override { return state_->windows; }
  crescent::PromptShown ShowPrompt(const std::string& profile_dir,
                                   const std::string& window,
                                   control::PromptText text,
                                   std::vector<control::PromptChoice> choices,
                                   base::OnceCallback<void(control::PromptChoice, control::SiteAccess)> answered) override {
    if (!state_->can_ask) return crescent::PromptShown::kNoWindow;
    if (state_->busy) {
      ++state_->busy_asks;
      return crescent::PromptShown::kBusy;
    }
    ++state_->shown;
    state_->prompt = HostState::Prompt{profile_dir, window, std::move(text), std::move(choices), std::move(answered)};
    return crescent::PromptShown::kShown;
  }
  void ClosePrompt() override {
    ++state_->withdrawn;
    state_->prompt.reset();
  }
  bool SplitPickerShowing() override { return state_->split_picker; }
  std::optional<control::Error> RunRefusal(const std::string&, const std::string& id) override {
    if (id != state_->refused_id) return std::nullopt;
    return control::RunBlocked(id, "the fake says no");
  }
  control::RunOutcome RunCommand(const std::string& window, const std::string& id) override {
    state_->ran.push_back(window + " " + id);
    return state_->outcome;
  }
  control::BrowsingFacts Browsing(const std::string& profile_dir, bool settle_pins) override {
    if (state_->on_looked) state_->on_looked.Run();
    state_->settled.push_back(settle_pins);
    state_->read_as.push_back(crescent::CurrentScriptActor());
    const auto found = state_->browsing.find(profile_dir);
    return found == state_->browsing.end() ? control::BrowsingFacts() : found->second;
  }
  control::OpenedTab OpenTab(const std::string& profile_dir,
                             const std::string& window,
                             const std::string& space,
                             const std::string& url,
                             bool background) override {
    Acted("open " + profile_dir + " " + (window.empty() ? "new" : window) + " [" + space + "] " + url + (background ? " background" : " front"));
    if (state_->real_tabs) {
      control::TabFacts tab;
      tab.id = "page-" + base::NumberToString(++state_->pages_made);
      tab.live = "live-" + tab.id;
      tab.url = url;
      tab.title = "Title of " + tab.id;
      if (window.empty()) {
        // The window of a throwaway session that starts.
        const std::string number = base::NumberToString(100 + state_->pages_made);
        control::WindowTabs made;
        made.id = number;
        made.profile_dir = profile_dir;
        made.normal = true;
        made.tabs = {tab};
        state_->browsing[profile_dir].windows.push_back(std::move(made));
        return control::OpenedTab{control::OpenResult::kOpened, tab.id, number, url, tab.live};
      }
      for (control::WindowTabs& listed : state_->browsing[profile_dir].windows) {
        if (listed.id == window) listed.tabs.push_back(tab);
      }
      return control::OpenedTab{control::OpenResult::kOpened, tab.id, window, url, tab.live};
    }
    return control::OpenedTab{control::OpenResult::kOpened, "0f000000-0000-4000-8000-000000000001", window.empty() ? "15" : window, url, "live-opened"};
  }
  // A pin stays and every other tab goes, as ⌘W does them.
  control::CloseOutcome CloseTab(const std::string& window, const control::TabRef& ref) override {
    const std::string& id = ref.id;
    Acted("close " + window + " " + id);
    if (state_->close_outcome) return *state_->close_outcome;
    if (state_->real_tabs) {
      for (auto& [dir, facts] : state_->browsing) {
        for (control::WindowTabs& listed : facts.windows) {
          if (listed.id == window) std::erase_if(listed.tabs, [&id](const control::TabFacts& tab) { return tab.id == id; });
        }
      }
      return control::CloseOutcome::kClosed;
    }
    for (const auto& [dir, facts] : state_->browsing) {
      for (const control::WindowTabs& held : facts.windows) {
        for (const control::TabFacts& tab : held.tabs) {
          if (held.id == window && tab.id == id && tab.pinned) return control::CloseOutcome::kPinned;
        }
      }
    }
    return control::CloseOutcome::kClosed;
  }
  bool MuteTab(const std::string& window, const control::TabRef& ref, bool muted) override {
    Acted((muted ? "mute " : "unmute ") + window + " " + ref.id);
    return true;
  }
  control::SpaceMade CreateSpace(const std::string& profile_dir, const std::string& name) override {
    Acted("space " + profile_dir + " " + name);
    const std::string id = "s-made-" + base::NumberToString(state_->acted.size());
    state_->browsing[profile_dir].spaces.push_back({id, name, "", "", ""});
    return {control::SpaceResult::kMade, id};
  }
  bool SwitchSpace(const std::string& window, const std::string& space) override {
    Acted("switch " + window + " " + space);
    return true;
  }
  std::vector<std::string> MoveTabs(const std::string& window,
                                    const std::vector<control::TabRef>& refs,
                                    const std::string& space,
                                    const std::string& folder,
                                    bool pin) override {
    std::string what = "move " + window;
    std::vector<std::string> ids;
    for (const control::TabRef& ref : refs) {
      what += " " + ref.id;
      ids.push_back(ref.id);
    }
    Acted(what + " [" + space + "] [" + folder + "] " + (pin ? "pin" : "as-is"));
    return ids;
  }
  control::PinMade AddPin(const std::string& profile_dir, const control::NewPin& pin) override {
    Acted("add " + profile_dir + " [" + pin.space + "] [" + pin.folder + "] [" + pin.name + "] " + pin.url + (pin.favorite ? " favorite" : ""));
    return control::PinMade{control::PinResult::kMade, "0f000000-0000-4000-8000-000000000002", pin.url};
  }
  control::FolderMade CreateFolder(const std::string& profile_dir, const std::string& space, const std::string& parent, const std::string& name) override {
    Acted("folder " + profile_dir + " [" + space + "] [" + parent + "] " + name);
    const std::string id = "f-made-" + base::NumberToString(state_->acted.size());
    state_->browsing[profile_dir].folders.push_back({id, name, space, parent, false});
    return control::FolderMade{control::FolderResult::kMade, id};
  }
  bool MoveFolder(const std::string& profile_dir, const std::string& folder, const std::string& parent) override {
    Acted("into " + profile_dir + " " + folder + " [" + parent + "]");
    return true;
  }
  std::optional<control::PageTabFacts> PageTab(const std::string& profile_dir, const std::string& live) override {
    const control::PageRefusals none;
    for (const control::WindowTabs& listed : state_->browsing[profile_dir].windows) {
      for (const control::TabFacts& tab : listed.tabs) {
        if (tab.live != live) continue;
        return control::PageTabFacts{tab.url,
                                     tab.title,
                                     control::NormalizeSite(tab.url).value_or(std::string()),
                                     control::MayAttachToPage(tab.url, false, none),
                                     true,
                                     "MAIN"};
      }
    }
    return std::nullopt;
  }
  bool TabAway(const std::string& profile_dir, const std::string& live) override { return false; }
  std::string NewSessionKey() override { return "secret-" + base::NumberToString(++state_->keys_made); }
  void ShowTab(const std::string& live) override { state_->shown_tabs.push_back(live); }
  control::CloseOutcome ClosePageTab(const std::string& live) override {
    std::string window;
    const control::TabFacts* const tab = state_->Live(live, &window);
    if (!tab) return control::CloseOutcome::kGone;
    return CloseTab(window, control::TabRef{tab->id, live});
  }
  void Navigate(control::PageNavigation navigation, base::OnceCallback<void(control::NavigationResult)> done) override {
    constexpr std::array<std::string_view, 5> kKinds = {"load", "back", "forward", "reload", "wait"};
    std::string what = std::string(kKinds.at(static_cast<size_t>(navigation.kind))) + " " + navigation.live;
    if (!navigation.url.empty()) what += " " + navigation.url;
    state_->navigations.push_back(std::move(what));
    if (state_->on_navigate) state_->on_navigate.Run();
    if (control::TabFacts* const tab = state_->Live(navigation.live); tab && !navigation.url.empty()) tab->url = navigation.url;
    if (state_->hold_loads) {
      state_->loads.push_back(std::move(done));
      return;
    }
    control::NavigationResult result;
    result.outcome = state_->navigation;
    result.page = PageTab(navigation.profile_dir, navigation.live);  // as it is when the load ends
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), std::move(result)));
  }
  // control::CdpPort: a read is bound to a tab's document, and a message for another document is not sent. A tab that is no longer there is gone, and the rest is
  // answered by the test, never during the call. What a closed read waits for is dropped.
  uint64_t Open(const std::string& profile_dir, const std::string& live) override {
    ++state_->opens;
    if (!state_->Live(live) || state_->navigating) return 0;
    state_->reads.emplace(++state_->last_read, std::make_pair(live, state_->documents[live]));
    return state_->last_read;
  }
  void Send(uint64_t read, const std::string& method, control::Json params, std::function<void(control::CdpReply)> done) override {
    control::CdpReply reply;
    const auto bound = state_->reads.find(read);
    if (bound == state_->reads.end() || !state_->Live(bound->second.first)) {
      reply.gone = true;
    } else if (bound->second.second != state_->documents[bound->second.first] || state_->navigating) {
      reply.moved = true;
      ++state_->moved_sends;
    } else {
      const std::string& live = bound->second.first;
      state_->cdp_sent.push_back(live + " " + method);
      if (!control::IsAllowedPageCdpMethod(method)) {
        reply.error = "Not allowed.";
      } else if (state_->cdp_answer) {
        reply = state_->cdp_answer.Run(live, method, params);
      }
    }
    base::OnceClosure answer = base::BindOnce(&RunCdpReply, state_.get(), read, std::move(done), std::move(reply));
    if (state_->hold_cdp) {
      state_->held_cdp.push_back(std::move(answer));
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(answer));
  }
  void Close(uint64_t read) override {
    state_->closed_reads.push_back(read);
    state_->reads.erase(read);
  }
  void After(int64_t ms, std::function<void()> task) override {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&RunCdpTask, std::move(task)), base::Milliseconds(ms));
  }
  int64_t NowMs() override { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }
  void RenderThemes(bool check, const std::string& only, base::OnceCallback<void(std::optional<config::ThemedStatus>)> done) override {
    state_->themes.push_back(std::string(check ? "check " : "render ") + (only.empty() ? "*" : only));
    if (!state_->themes_running) {
      std::move(done).Run(std::nullopt);
      return;
    }
    config::ThemedStatus status;
    status.checked = check;
    std::move(done).Run(std::move(status));
  }
  void LookAtTheme(const std::string& id, scoped_refptr<LookStop> stop,
                   base::OnceCallback<void(std::optional<control::Error>, control::ThemeLook)> done) override {
    state_->looks.push_back(id);
    state_->look_stops.push_back(std::move(stop));
    state_->looks_at.push_back(base::TimeTicks::Now());
    base::OnceClosure answer = base::BindOnce(std::move(done), state_->look_error, state_->look);
    if (state_->hold_looks) {
      state_->held_looks.push_back(std::move(answer));
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(answer));
  }
  void Record(control::RecordAsk ask, base::OnceCallback<void(std::optional<control::Error>, Json)> done) override {
    if (!state_->record_error && ask.what == control::RecordAsk::What::kStart) state_->filming = true;
    if (!state_->record_error && ask.what == control::RecordAsk::What::kStop) state_->filming = false;
    state_->records.push_back(std::move(ask));
    Json data = Json::MakeObject();
    data.Set("state", state_->filming ? "recording" : "idle");
    base::OnceClosure answer = base::BindOnce(std::move(done), state_->record_error, std::move(data));
    if (state_->hold_records) {
      state_->held_records.push_back(std::move(answer));
      return;
    }
    std::move(answer).Run();
  }
  bool StopScriptFilm() override {
    if (!state_->filming) return false;
    state_->filming = false;
    ++state_->film_stops;
    return true;
  }
  bool ScriptFilms() override { return state_->filming; }
  void ShowSessions(const std::vector<control::HeldTab>& tabs, size_t sessions, const std::vector<std::string>& places) override {
    state_->held.clear();
    for (const control::HeldTab& tab : tabs) state_->held.push_back(tab.live);
    state_->sessions = sessions;
    state_->places = places;
    // A throwaway context that no session is in goes with its windows, as in the browser.
    std::erase_if(state_->browsing, [&places](const auto& one) { return control::IsIsolatedPlace(one.first) && std::ranges::count(places, one.first) == 0; });
  }

 private:
  void Acted(std::string what) {
    state_->acted.push_back(std::move(what));
    state_->actors.push_back(crescent::CurrentScriptActor());
  }

  const raw_ptr<HostState> state_;
};

// The system's item for the key of one data folder, in memory: the login keychain is not touched. Its calls arrive on a sequence of the grants' own.
class FakeKeys : public base::RefCountedThreadSafe<FakeKeys> {
 public:
  crescent::GrantsKeyStore::Found Read() {
    {
      // As while macOS asks for the keychain's password.
      base::ScopedAllowBaseSyncPrimitivesForTesting allow;
      answers_.Wait();
    }
    base::AutoLock held(lock_);
    ++reads_;
    crescent::GrantsKeyStore::Found found;
    if (locked_ || denies_) return found;
    found.state = kept_ ? crescent::GrantsKeyStore::Found::State::kFound : crescent::GrantsKeyStore::Found::State::kAbsent;
    if (kept_) found.key = *kept_;
    return found;
  }
  control::GrantsKeyWrite Write(const control::GrantsKey& key) {
    base::AutoLock held(lock_);
    if (stops_write_) {
      locked_ = locked_ || *stops_write_;
      stops_write_.reset();
      return control::GrantsKeyWrite::kNoAnswer;
    }
    if (locked_ || denies_) return control::GrantsKeyWrite::kNoAnswer;
    if (refuses_writes_) return control::GrantsKeyWrite::kFailed;
    kept_ = key;
    return control::GrantsKeyWrite::kKept;
  }
  void Forget() {
    base::AutoLock held(lock_);
    ++forgets_;
    if (!locked_) kept_.reset();
  }
  bool Unlocked() {
    base::AutoLock held(lock_);
    ++looks_;
    return !locked_;
  }
  base::ScopedClosureRunner Watch(base::RepeatingClosure unlocked) {
    base::AutoLock held(lock_);
    notice_ = std::move(unlocked);
    return base::ScopedClosureRunner(base::BindOnce(&FakeKeys::Unwatch, base::WrapRefCounted(this)));
  }
  // The person unlocks the keychain, and the system says so.
  void Unlock() {
    base::RepeatingClosure notice;
    {
      base::AutoLock held(lock_);
      locked_ = false;
      notice = notice_;
    }
    if (notice) notice.Run();
  }
  // The keychain is unlocked, and the person says no to what the system asks.
  void Deny(bool denies) {
    base::AutoLock held(lock_);
    denies_ = denies;
  }
  // The next write gets no answer, after the key was given: the keychain was locked meanwhile, or the person said no.
  void StopWrite(bool by_locking) {
    base::AutoLock held(lock_);
    stops_write_ = by_locking;
  }
  bool watching() {
    base::AutoLock held(lock_);
    return !notice_.is_null();
  }
  int forgets() {
    base::AutoLock held(lock_);
    return forgets_;
  }
  int looks() {
    base::AutoLock held(lock_);
    return looks_;
  }
  // The system gives nothing until Answer().
  void HoldUp() { answers_.Reset(); }
  void Answer() { answers_.Signal(); }
  void Keep(std::optional<control::GrantsKey> key) {
    base::AutoLock held(lock_);
    kept_ = key;
  }
  std::optional<control::GrantsKey> kept() {
    base::AutoLock held(lock_);
    return kept_;
  }
  uint64_t generation() {
    const std::optional<control::GrantsKey> key = kept();
    return key ? key->generation : 0;
  }
  void SetLocked(bool locked) {
    base::AutoLock held(lock_);
    locked_ = locked;
  }
  void RefuseWrites(bool refuses = true) {
    base::AutoLock held(lock_);
    refuses_writes_ = refuses;
  }
  int reads() {
    base::AutoLock held(lock_);
    return reads_;
  }

 private:
  friend class base::RefCountedThreadSafe<FakeKeys>;
  ~FakeKeys() = default;
  void Unwatch() {
    base::AutoLock held(lock_);
    notice_.Reset();
  }

  base::WaitableEvent answers_{base::WaitableEvent::ResetPolicy::MANUAL, base::WaitableEvent::InitialState::SIGNALED};
  base::Lock lock_;
  std::optional<control::GrantsKey> kept_;
  bool locked_ = false;
  bool refuses_writes_ = false;
  bool denies_ = false;
  std::optional<bool> stops_write_;
  base::RepeatingClosure notice_;
  int reads_ = 0;
  int forgets_ = 0;
  int looks_ = 0;
};

// This copy of Crescent, as the fake system names it.
control::ItemOwner Us() { return {"cdhash:aa11", "cdhash H\"aa11\""}; }

// What the system reports of an item that this copy made.
control::ItemAccess OurAccess() {
  control::ItemAccess access;
  access.partitions = std::vector<std::string>{Us().partition};
  access.entries = {{{"ACLAuthorizationEncrypt"}, std::nullopt},
                    {{"ACLAuthorizationDecrypt", "ACLAuthorizationExportClear"}, std::vector<std::string>{Us().requirement}},
                    {{"ACLAuthorizationIntegrity"}, std::nullopt},
                    {{"ACLAuthorizationChangeACL"}, std::vector<std::string>()}};
  return access;
}

// The system's item of one data folder, in memory, under the browser's own rules (ReadGrantsKey, WriteGrantsKey). What it was asked for is counted.
class SystemItem : public base::RefCountedThreadSafe<SystemItem> {
 public:
  struct State {
    std::optional<std::string> value;
    control::ItemAccess access;
    int values = 0;  // how often the value was asked for
    int adds = 0;
    int deletes = 0;
  };
  State Now() {
    base::AutoLock held(lock_);
    return state_;
  }
  // What another program left there.
  void Plant(const std::string& value, control::ItemAccess access) {
    base::AutoLock held(lock_);
    state_ = State();
    state_.value = value;
    state_.access = std::move(access);
  }

  class Item : public control::GrantsItem {
   public:
    explicit Item(scoped_refptr<SystemItem> of) : of_(std::move(of)) {}
    Look LookAt() override {
      base::AutoLock held(of_->lock_);
      Look look;
      look.seen = of_->state_.value ? Seen::kItem : Seen::kNothing;
      if (of_->state_.value) look.access = of_->state_.access;
      return look;
    }
    std::optional<std::string> Value() override {
      base::AutoLock held(of_->lock_);
      ++of_->state_.values;
      return of_->state_.value;
    }
    bool Unlocked() override { return true; }
    Done Add(std::string_view value) override {
      base::AutoLock held(of_->lock_);
      if (of_->state_.value) return Done::kFailed;
      ++of_->state_.adds;
      of_->state_.value = std::string(value);
      of_->state_.access = OurAccess();
      return Done::kDone;
    }
    Done Change(std::string_view value) override {
      base::AutoLock held(of_->lock_);
      if (!of_->state_.value) return Done::kFailed;
      of_->state_.value = std::string(value);
      return Done::kDone;
    }
    Done Delete() override {
      base::AutoLock held(of_->lock_);
      if (!of_->state_.value) return Done::kFailed;
      ++of_->state_.deletes;
      of_->state_.value.reset();
      return Done::kDone;
    }

   private:
    const scoped_refptr<SystemItem> of_;
  };

  crescent::GrantsKeyStore Store() {
    return crescent::ItemGrantsKeys(
        base::BindRepeating([](scoped_refptr<SystemItem> of) -> std::unique_ptr<control::GrantsItem> { return std::make_unique<Item>(std::move(of)); },
                            base::WrapRefCounted(this)),
        base::BindRepeating(&Us));
  }

 private:
  friend class base::RefCountedThreadSafe<SystemItem>;
  ~SystemItem() = default;

  base::Lock lock_;
  State state_;
};

// One data folder, run folder, config folder and switch, as one browser would have them.
struct World {
  World() {
    Check(base::CreateTemporaryDirInDir(base::FilePath("/tmp"), "cc", &root), "a temporary folder");
    data = root.Append("data");
    base::CreateDirectory(data);
#if BUILDFLAG(IS_MAC)
    env.os = config::Os::kMac;
#else
    env.os = config::Os::kLinux;
#endif
    env.darwin_temp_dir = root.value();
    env.vars["XDG_RUNTIME_DIR"] = root.value();
    env.vars["HOME"] = root.value();
    run_dir = base::FilePath(cli::RunDirFor(env));
    crescent::RegisterSetupAndMovePrefs(prefs.registry());  // the browser's own registration, the switch with it

    base::CreateDirectory(root.Append("config"));
    base::CreateDirectory(root.Append("defaults"));
    base::WriteFile(root.Append("defaults").Append("settings.toml"), "# defaults\n");
    crescent::ConfigServiceOptions options;
    options.config_folder = root.Append("config");
    options.defaults_folder = root.Append("defaults");
    config_service = std::make_unique<crescent::ConfigService>(options);
    config_service->Start();
    Check(Until([this] { return config_service->loaded(); }), "the config service loads");
  }
  ~World() {
    service.reset();
    config_service.reset();
    Settle();
    base::DeletePathRecursively(root);
  }

  void Start() {
    crescent::ControlOptions options;
    options.user_data_dir = data;
    options.run_dir = run_dir;
    options.bundle_id = "com.crescentbrowser.macos.dev";
    options.io_runner = g_io->task_runner();
    options.local_state = &prefs;
    options.host = std::make_unique<FakeHost>(&host);
    // With no store the file is plain, as on Linux.
    if (item) {
      options.grants_keys = item->Store();
    } else if (memory_only) {
      options.grants_keys.memory_only = true;
    } else if (!plain_grants) {
      options.grants_keys = Store();
    }
    options.prompt_hold = hold;
    options.reply_limit = reply_limit;
    options.look_limit = look_limit;
    options.config = config_service->AsWeakPtr();
    options.read_version = base::BindRepeating([] { return std::string("9.9.9-smoke"); });
    options.clock = &clock;
    options.own_user_for_testing = listener_user;
    service = std::make_unique<crescent::ControlService>(std::move(options));
    service->Start();
  }
  // The key kept by `keys`, as the browser's store would be.
  crescent::GrantsKeyStore Store() {
    crescent::GrantsKeyStore store;
    store.read = base::BindRepeating(&FakeKeys::Read, keys);
    store.write = base::BindRepeating(&FakeKeys::Write, keys);
    store.forget = base::BindRepeating(&FakeKeys::Forget, keys);
    store.unlocked = base::BindRepeating(&FakeKeys::Unlocked, keys);
    store.watch_unlock = base::BindRepeating(&FakeKeys::Watch, keys);
    store.retry_every = retry_every;
    return store;
  }
  // The browser quits and starts again on the same data folder, and has read its grants.
  void Restart() {
    service.reset();
    Settle();
    Check(Listen(), "listening again");
    Check(Until([this] { return service->grants().loaded(); }), "the grants are read");
  }
  void Switch(bool on) { prefs.SetBoolean(crescent::kControlEnabledPref, on); }
  bool Listen() {
    if (!service) Start();
    Switch(true);
    return Until([this] { return service->listening(); });
  }

  base::FilePath Folder() const { return data.Append("Crescent Control"); }
  base::FilePath EndpointFile() const { return Folder().Append("endpoint.json"); }
  base::FilePath LogFile() const { return Folder().Append("script-log.jsonl"); }
  base::FilePath GrantsFile() const { return Folder().Append(crescent::kGrantsFileName); }
  base::FilePath SocketFile() const { return run_dir.Append(base::NumberToString(getpid()) + ".sock"); }
  base::FilePath InstanceFile() const { return run_dir.Append(base::NumberToString(getpid()) + ".json"); }
  control::EndpointResult Endpoint() const { return control::ReadEndpoint(EndpointFile().value(), geteuid()); }
  std::string Token() const { return Endpoint().endpoint.token; }
  size_t LogLines() const {
    const std::string text = Read(LogFile());
    size_t lines = 0;
    for (const char c : text) lines += c == '\n';
    return lines;
  }
  // Every file the running browser publishes is gone.
  bool Removed() const { return !Exists(SocketFile()) && !Exists(InstanceFile()) && !Exists(EndpointFile()); }

  base::FilePath root;
  base::FilePath data;
  base::FilePath run_dir;
  cli::Environment env;
  TestingPrefServiceSimple prefs;
  base::SimpleTestTickClock clock;
  std::optional<uid_t> listener_user;  // who the listener lets in, when not this process's own user
  HostState host;
  const scoped_refptr<FakeKeys> keys = base::MakeRefCounted<FakeKeys>();
  base::TimeDelta hold = base::Seconds(30);
  size_t reply_limit = control::kMaxReplyLine;
  base::TimeDelta look_limit = base::Seconds(10);
  base::TimeDelta retry_every = base::Hours(1);  // so that only what a check does makes a save try again
  bool plain_grants = false;
  bool memory_only = false;
  scoped_refptr<SystemItem> item;  // the grants' store is then the browser's rules over this item
  std::unique_ptr<crescent::ConfigService> config_service;
  std::unique_ptr<crescent::ControlService> service;
};

// ---- The tool's own client ----

cli::CallResult CallOnThread(std::string data, cli::Environment env, control::Request request) {
  const cli::Browser browser = cli::FindBrowser(data, env);
  if (!browser.endpoint) {
    cli::CallResult result;
    result.error = browser.error;
    return result;
  }
  return cli::CallBrowser(*browser.endpoint, std::move(request), cli::ControlTimeouts(), {});
}

// The call of the tool that names the data folder `data`, made on the thread pool while this thread answers it.
cli::CallResult CallFrom(const base::FilePath& data, const cli::Environment& env, control::Request request) {
  cli::CallResult result;
  base::RunLoop loop;
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock()}, base::BindOnce(&CallOnThread, data.value(), env, std::move(request)),
                                               base::OnceCallback<void(cli::CallResult)>(base::BindLambdaForTesting([&](cli::CallResult answered) {
                                                 result = std::move(answered);
                                                 loop.Quit();
                                               })));
  loop.Run();
  return result;
}

cli::CallResult Call(World& world, const std::string& verb, const Json& args = Json::MakeObject(), std::optional<std::string> profile = std::nullopt) {
  control::Request request;
  request.id = "1";
  request.verb = verb;
  request.args = args;
  request.profile = std::move(profile);
  return CallFrom(world.data, world.env, std::move(request));
}
std::string Code(const cli::CallResult& result) { return result.error ? result.error->code : std::string(); }

// ---- A caller that does as it likes ----

class Raw {
 public:
  explicit Raw(const base::FilePath& socket) {
    int error = 0;
    fd_.reset(control::ConnectUnix(socket.value(), &error));
  }
  bool connected() const { return fd_.is_valid(); }

  // False when the other end no longer takes it.
  bool Write(std::string_view text) {
    while (!text.empty()) {
      const ssize_t length = HANDLE_EINTR(send(fd_.get(), text.data(), text.size(), 0));
      if (length > 0) {
        text.remove_prefix(static_cast<size_t>(length));
      } else if (length < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        Drain();
        Settle(base::Milliseconds(2));
      } else {
        return false;
      }
    }
    return true;
  }
  void EndWriting() { shutdown(fd_.get(), SHUT_WR); }

  // The next line; nothing when the connection closed, or nothing came in time.
  std::optional<std::string> Line(base::TimeDelta limit = base::Seconds(10)) {
    Until(
        [this] {
          Drain();
          return closed_ || buffer_.find('\n') != std::string::npos;
        },
        limit);
    const size_t end = buffer_.find('\n');
    if (end == std::string::npos) return std::nullopt;
    std::string line = buffer_.substr(0, end);
    buffer_.erase(0, end + 1);
    return line;
  }
  std::optional<control::Reply> Reply() {
    const std::optional<std::string> line = Line();
    if (!line) return std::nullopt;
    control::Parsed<control::ServerLine> parsed = control::ParseServerLine(*line);
    if (!parsed) return std::nullopt;
    return std::move(parsed.value->reply);
  }
  // Whether the browser closed it, having sent nothing more.
  bool Closed(base::TimeDelta limit = base::Seconds(10)) {
    return Until(
               [this] {
                 Drain();
                 return closed_;
               },
               limit) &&
           buffer_.empty();
  }
  bool Open() {
    Drain();
    return !closed_;
  }
  // How much has come so far, without waiting.
  size_t Arrived() {
    Drain();
    return buffer_.size();
  }
  // Reads until the other end closes, and says how much had come; nothing when it does not close in time.
  std::optional<size_t> ReadToEnd(base::TimeDelta limit = base::Seconds(10)) {
    const bool ended = Until(
        [this] {
          Drain();
          return closed_;
        },
        limit);
    return ended ? std::optional<size_t>(buffer_.size()) : std::nullopt;
  }

  bool Hello(const std::string& token) {
    control::Hello hello;
    hello.token = token;
    hello.client_name = "smoke";
    hello.client_version = "1";
    std::string line;
    control::Serialize(hello, &line);
    return Write(line + "\n");
  }
  // Says hello and takes the answer: the connection's id, or "".
  std::string Greet(const std::string& token) {
    if (!Hello(token)) return std::string();
    const std::optional<control::Reply> reply = Reply();
    return reply && reply->ok ? Text(reply->data, "connection") : std::string();
  }

 private:
  void Drain() {
    std::array<char, 4096> chunk{};
    while (!closed_ && fd_.is_valid()) {
      const ssize_t length = HANDLE_EINTR(read(fd_.get(), chunk.data(), chunk.size()));
      if (length > 0) {
        buffer_.append(base::as_string_view(base::span(chunk).first(static_cast<size_t>(length))));
      } else {
        if (length == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) closed_ = true;
        return;
      }
    }
  }

  base::ScopedFD fd_;
  std::string buffer_;
  bool closed_ = false;
};

std::string RequestLine(const std::string& id, const std::string& verb) { return "{\"v\":1,\"id\":\"" + id + "\",\"verb\":\"" + verb + "\"}\n"; }

// The descriptors of this process that are a Unix socket bound to `path`: how many, and how many of them a child would not get.
void Listeners(const std::string& path, int* found, int* closed_on_exec) {
  *found = 0;
  *closed_on_exec = 0;
  DIR* const directory = opendir("/dev/fd");
  if (!directory) return;
  while (const dirent* entry = readdir(directory)) {
    const std::string name(entry->d_name);
    int fd = -1;
    if (!base::StringToInt(name, &fd) || fd == dirfd(directory)) continue;
    sockaddr_un address = {};
    socklen_t length = sizeof(address);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) != 0 || address.sun_family != AF_UNIX) continue;
    const std::string_view whole = base::as_string_view(base::span(address.sun_path));
    if (whole.substr(0, whole.find('\0')) != path) continue;
    ++*found;
    if (fcntl(fd, F_GETFD) & FD_CLOEXEC) ++*closed_on_exec;
  }
  closedir(directory);
}

// ---- A listener by itself ----

constexpr char kBareToken[] = "the-token-of-a-listener-by-itself";
constexpr size_t kLongReply = size_t{4} << 20;  // more than any socket holds

void AnswerHello(base::OnceCallback<void(control::HelloData)> reply) { std::move(reply).Run(control::HelloData()); }
// Every request gets one long line.
void AnswerAtLength(crescent::ControlCall call, base::OnceCallback<void(std::string)> reply) { std::move(reply).Run(std::string(kLongReply, 'r')); }

// A ControlListener on the IO thread, without the service, with answers and waits of the test's own.
struct Bare {
  Bare() {
    Check(base::CreateTemporaryDirInDir(base::FilePath("/tmp"), "cb", &root), "a temporary folder");
    path = root.Append("s.sock");
  }
  ~Bare() {
    Stop();
    base::DeletePathRecursively(root);
  }
  void Make(crescent::ControlWaits waits, scoped_refptr<crescent::ControlStops> stops = nullptr) {
    crescent::ControlListener::Options options;
    if (stops) options.stops = std::move(stops);
    options.socket_path = path.value();
    options.token = kBareToken;
    options.waits = waits;
    options.callbacks.hello = base::BindRepeating(&AnswerHello);
    options.callbacks.request = base::BindRepeating(&AnswerAtLength);
    listener = base::SequenceBound<crescent::ControlListener>(g_io->task_runner(), std::move(options));
  }
  std::string Listen() {
    std::string why = "no answer";
    base::RunLoop loop;
    listener.AsyncCall(&crescent::ControlListener::Listen).Then(base::OnceCallback<void(std::string)>(base::BindLambdaForTesting([&](std::string said) {
      why = std::move(said);
      loop.Quit();
    })));
    loop.Run();
    return why;
  }
  void Stop() {
    listener.Reset();
    Settle();
  }

  base::FilePath root;
  base::FilePath path;  // of the socket
  base::SequenceBound<crescent::ControlListener> listener;
};

// ---- The tests ----

void TheSwitchAndTheFiles() {
  World world;
  Check(!world.prefs.GetBoolean(crescent::kControlEnabledPref), "the switch is off by default");
  world.Start();
  Settle();
  Check(!world.service->listening() && !Exists(world.run_dir) && !Exists(world.Folder()), "the switch is off: no socket and no files");

  Check(world.Listen(), "turned on while running, it listens");
  Check(ModeOf(world.run_dir) == 0700 && ModeOf(world.Folder()) == 0700, "both folders are 0700");
  Check(IsSocket(world.SocketFile()) && ModeOf(world.SocketFile()) == 0600, "the socket is 0600");
  Check(ModeOf(world.InstanceFile()) == 0600 && ModeOf(world.EndpointFile()) == 0600, "the files are 0600");
  const control::EndpointResult found = world.Endpoint();
  Check(found.outcome == control::EndpointOutcome::kFound, "the tool accepts the endpoint: " + found.why);
  Check(found.endpoint.pid == getpid() && found.endpoint.socket == world.SocketFile().value() && found.endpoint.browser == "9.9.9-smoke", "what it says");
  Check(found.endpoint.token.size() == 43 && found.endpoint.token.find_first_of("+/=") == std::string::npos, "32 bytes of token, base64url");
  Check(found.endpoint.started_at.size() == 20 && found.endpoint.started_at.back() == 'Z', "when it started");
  const control::Instances running = control::ListInstances(world.run_dir.value(), geteuid());
  Check(running.alive.size() == 1 && running.alive[0].user_data_dir == world.data.value() && running.alive[0].channel == "dev" &&
            running.alive[0].bundle_id == "com.crescentbrowser.macos.dev",
        "`crescent instances` finds it");
  Check(Read(world.InstanceFile()).find(found.endpoint.token) == std::string::npos, "the run folder's file has no token");
  Settle();
  int listeners = 0, closed_on_exec = 0;
  Listeners(world.SocketFile().value(), &listeners, &closed_on_exec);
  Check(listeners >= 1 && closed_on_exec == listeners, "the listening socket is closed in child processes");

  world.Switch(false);
  Check(Until([&] { return world.Removed(); }), "turned off, its files are removed");
  Check(!world.service->listening(), "and it does not listen");
  Check(!Raw(world.SocketFile()).connected(), "nothing accepts");

  Check(world.Listen(), "on again");
  Check(world.Token() != found.endpoint.token && !world.Token().empty(), "with a new token");
  world.Switch(false);
  world.Switch(true);
  world.Switch(false);
  world.Switch(true);
  Check(Until([&] { return world.service->listening() && world.Endpoint().outcome == control::EndpointOutcome::kFound; }), "after quick changes it listens");
  Check(Call(world, "status").error == std::nullopt, "and answers");

  world.service.reset();  // the browser quits
  Check(Until([&] { return world.Removed(); }), "quitting removes its files");
  Check(Exists(world.LogFile()), "the script log stays");
}

void HappyPath() {
  World world;
  Check(world.Listen(), "listening");

  const cli::CallResult status = Call(world, "status");
  Check(!status.error, "status: " + Code(status));
  Check(status.hello.browser == "9.9.9-smoke" && status.hello.protocol.min == 1 && status.hello.protocol.max == 1, "the hello's answer");
  Check(!status.hello.connection.empty() && status.hello.connection.size() <= 128, "a connection id");
  Check(status.hello.profiles.size() == 2 && status.hello.profiles[0].dir == "Default" && status.hello.profiles[0].active, "the Profiles");
  Check(Text(status.data, "browser") == "9.9.9-smoke" && Member(status.data, "protocol") && Member(status.data, "profiles"), "status's data: " + Written(status.data));

  const cli::CallResult commands = Call(world, "commands.list");
  const Json* list = Member(commands.data, "commands");
  Check(!commands.error && list && list->is_array() && list->items().size() == config::Commands().size(), "commands list has every command");
  if (list && list->is_array() && !list->items().empty()) {
    const Json& first = list->items()[0];
    Check(!Text(first, "id").empty() && !Text(first, "name").empty() && !Text(first, "class").empty(), "with its id, name and class");
  }

  base::WriteFile(world.root.Append("config").Append("settings.toml"), "[appearance]\ntab_size = \"compact\"\n");
  const cli::CallResult good = Call(world, "config.reload");
  Check(!good.error && Truth(good.data, "ok"), "config reload: " + Written(good.data));
  Check(Written(good.data).find("\"name\":\"settings.toml\",\"state\":\"ok\"") != std::string::npos, "it says what it read");
  base::WriteFile(world.root.Append("config").Append("settings.toml"), "[appearance\n");
  const cli::CallResult bad = Call(world, "config.reload");
  Check(!bad.error && !Truth(bad.data, "ok") && Written(bad.data).find("line 1") != std::string::npos, "and what is wrong: " + Written(bad.data));

  const base::FilePath config_folder = world.root.Append("config"), aside = world.root.Append("config-aside");
  Check(base::Move(config_folder, aside), "the config folder goes");
  const cli::CallResult none = Call(world, "config.reload");
  Check(!none.error && !Truth(none.data, "ok") && Written(none.data).find("There is no config folder") != std::string::npos, "it is not an empty one: " + Written(none.data));
  Check(base::Move(aside, config_folder), "and comes back");

  // Modes: listed, on, off, and one that is not there or does not read.
  const auto mode = [](const char* id) {
    Json args = Json::MakeObject();
    args.Set("mode", Json(std::string(id)));
    return args;
  };
  base::CreateDirectory(world.root.Append("config").Append("modes"));
  base::WriteFile(world.root.Append("config").Append("modes").Append("focus.toml"), "title = \"Focus\"\n");
  base::WriteFile(world.root.Append("config").Append("modes").Append("broken.toml"), "title = \n");
  Call(world, "config.reload");
  const cli::CallResult modes = Call(world, "mode.list");
  Check(Written(modes.data) == R"({"modes":[{"id":"focus","title":"Focus","on":false}],"safeMode":false})", "mode list: " + Code(modes) + Written(modes.data));
  const cli::CallResult focus = Call(world, "mode.set", mode("focus"));
  Check(Text(focus.data, "active") == "focus" && Truth(focus.data, "changed") && world.config_service->active_mode_id() == "focus", "mode set turns it on: " + Written(focus.data));
  Check(!Truth(Call(world, "mode.set", mode("focus")).data, "changed"), "a second time changes nothing");
  Check(Code(Call(world, "mode.set", mode("gone"))) == "not_found" && Code(Call(world, "mode.set", mode("broken"))) == "malformed_value", "one that cannot go on");
  Check(world.config_service->active_mode_id() == "focus", "leaves the one that is on");
  Check(!Call(world, "mode.set", mode("off")).error && world.config_service->active_mode_id().empty(), "off");
  Check(world.host.shown == 0, "nobody is asked");

  // A connection id is the connection's own.
  Raw one(world.SocketFile()), two(world.SocketFile());
  const std::string first = one.Greet(world.Token());
  const std::string second = two.Greet(world.Token());
  Check(!first.empty() && !second.empty() && first != second, "each connection has its own id");
  // The listener and the two it has accepted all have the socket's name.
  int bound = 0, closed_on_exec = 0;
  Listeners(world.SocketFile().value(), &bound, &closed_on_exec);
  Check(bound >= 3 && closed_on_exec == bound, "accepted connections are closed in child processes too");

  // Two requests in one write: one at a time, in order.
  Check(one.Write(RequestLine("a", "status") + RequestLine("b", "commands.list")), "two requests");
  const std::optional<control::Reply> a = one.Reply();
  const std::optional<control::Reply> b = one.Reply();
  Check(a && a->ok && a->id == "a" && b && b->ok && b->id == "b", "two replies, in order");
}

// `theme check` and `theme render`: the capability is config.reload's (granted, so no prompt), the host is asked for a check or a pass of every template or one, and
// nothing a script can send makes it a Replace: the verb has one argument (template), and any other is refused before the host hears of it.
void ThemeVerbs() {
  World world;
  Check(world.Listen(), "listening");
  const cli::CallResult checked = Call(world, "theme.check");
  Check(!checked.error && Truth(checked.data, "ok") && Truth(checked.data, "checked"), "theme check answers: " + Written(checked.data));
  const cli::CallResult rendered = Call(world, "theme.render");
  Check(!rendered.error && Truth(rendered.data, "ok") && !Truth(rendered.data, "checked"), "theme render answers: " + Written(rendered.data));
  Json one = Json::MakeObject();
  one.Set("template", Json(std::string("obsidian.css")));
  Check(!Call(world, "theme.render", one).error, "theme render of one template");
  Check(world.host.themes == std::vector<std::string>({"check *", "render *", "render obsidian.css"}), "the host was asked for a check, a pass and a pass of one template, and nothing else");
  Check(world.host.shown == 0 && !world.host.prompt, "with nobody asked: config.reload's capability is granted");
  // The same grant as `config reload`: a script that may not reload may not render, and one that may does both. (The capability map is tested by ctest crescent_control.)
  Json replace = Json::MakeObject();
  replace.Set("replace", Json(std::string("notes")));
  const cli::CallResult asked_to_replace = Call(world, "theme.render", replace);
  Check(Code(asked_to_replace) == "bad_args", "an argument that asks for a Replace is refused: " + Code(asked_to_replace));
  Json leave = Json::MakeObject();
  leave.Set("leave", Json(std::string("notes")));
  Check(Code(Call(world, "theme.render", leave)) == "bad_args", "so is a Leave");
  Json forced = Json::MakeObject();
  forced.Set("force", true);
  Check(Code(Call(world, "theme.check", forced)) == "bad_args", "and any other");
  Check(world.host.themes.size() == 3, "the host did not hear of them");
  world.host.themes_running = false;
  const cli::CallResult none = Call(world, "theme.render");
  Check(Code(none) == "internal" && none.error->message.find("no theme templates running") != std::string::npos, "with no theme templates running it says so: " + Code(none));
}

control::ThemeLook GoodLook() {
  control::ThemeLook look;
  look.id = "harbor";
  look.name = "Harbor";
  look.pictures = {{"light", 960, 600, 3, "AAAA"}, {"dark", 960, 600, 3, "BBBB"}};
  look.checks = {{"dark", "dim text on sidebar", 2.6, 3.0}};
  return look;
}

std::string LookLine(const std::string& id) { return "{\"v\":1,\"id\":\"" + id + "\",\"verb\":\"theme.look\",\"args\":{\"theme\":\"harbor\"}}\n"; }

// `theme look`: nobody is asked, the host hears the name alone, one look is drawn at a time with a rest between two, and none holds the channel up: one that nobody
// waits for any more is told to stop and makes room for the next.
void ThemeLooks() {
  const auto stopped = [](const World& world, size_t at) { return at < world.host.look_stops.size() && world.host.look_stops[at]->data.IsSet(); };
  Json harbor = Json::MakeObject();
  harbor.Set("theme", Json(std::string("harbor")));
  {
    World world;
    world.host.look = GoodLook();
    Check(world.Listen(), "listening");
    const cli::CallResult drawn = Call(world, "theme.look", harbor);
    Check(!drawn.error && Text(drawn.data, "id") == "harbor" && Member(drawn.data, "passed") && !Truth(drawn.data, "passed"), "theme look answers: " + Written(drawn.data));
    const Json* const pictures = Member(drawn.data, "pictures");
    Check(pictures && pictures->is_array() && pictures->items().size() == 2 && Text(pictures->items()[1], "png") == "BBBB", "with both pictures");
    Check(world.host.looks == std::vector<std::string>({"harbor"}) && world.host.shown == 0 && !world.host.prompt, "the host heard the name, and nobody was asked");
    for (const char* odd : {"", "..", "../harbor", "Harbor", "har bor"}) {
      Json named = Json::MakeObject();
      named.Set("theme", Json(std::string(odd)));
      Check(Code(Call(world, "theme.look", named)) == "bad_args", std::string("no theme's name: ") + odd);
    }
    Json with_path = Json::MakeObject();
    with_path.Set("theme", Json(std::string("harbor")));
    with_path.Set("out", Json(std::string("/tmp")));
    Check(Code(Call(world, "theme.look", with_path)) == "bad_args", "a path is not taken");
    Check(Code(Call(world, "theme.look")) == "bad_args", "nor a look at nothing");
    Check(world.host.looks.size() == 1, "the host did not hear of them");

    // The second waits its rest, however fast it is asked for.
    Check(!Call(world, "theme.look", harbor).error && !Call(world, "theme.look", harbor).error, "one after the other");
    Check(world.host.looks_at.size() == 3 && world.host.looks_at[2] - world.host.looks_at[1] >= base::Milliseconds(250), "with a rest between them");

    world.host.look_error = control::MakeError(control::ErrorCode::kNotFound, "There is no theme of that name.");
    Check(Code(Call(world, "theme.look", harbor)) == "not_found", "the host's reason is the answer");
    world.host.look_error.reset();
    // By the picture's own size: its text is as long as that of one of just 2 MiB.
    world.host.look.pictures[1].bytes = control::kMaxThemeLookPictureBytes + 1;
    world.host.look.pictures[1].png.assign((control::kMaxThemeLookPictureBytes + 2) / 3 * 4, 'A');
    Check(Code(Call(world, "theme.look", harbor)) == "too_large", "a picture over 2 MiB is not sent");
    world.host.look.pictures.clear();
    Check(Code(Call(world, "theme.look", harbor)) == "internal", "nor a look without one");
    Check(world.host.look_stops.size() == world.host.looks.size() && !stopped(world, 0) && !stopped(world, 1), "none that was waited for is told to stop");
  }
  {
    // One at a time, whoever asks. The rest of the channel goes on.
    World world;
    world.host.look = GoodLook();
    world.host.hold_looks = true;
    Check(world.Listen(), "listening");
    Raw first(world.SocketFile());
    Check(!first.Greet(world.Token()).empty() && first.Write(LookLine("1")) && Until([&world] { return world.host.held_looks.size() == 1; }), "a look is being drawn");
    Check(Code(Call(world, "theme.look", harbor)) == "busy" && world.host.looks.size() == 1, "another caller is told, and the host is not asked again");
    Check(!Call(world, "status").error, "other verbs are answered");
    std::move(world.host.held_looks[0]).Run();
    const std::optional<control::Reply> reply = first.Reply();
    Check(reply && reply->ok && reply->id == "1", "the first has its answer");

    // Who asked goes away: the look is told to stop, and the next caller has theirs drawn while the host is still at the first.
    world.host.held_looks.clear();
    auto gone = std::make_unique<Raw>(world.SocketFile());
    Check(!gone->Greet(world.Token()).empty() && gone->Write(LookLine("2")) && Until([&world] { return world.host.held_looks.size() == 1; }), "another look");
    gone.reset();
    Check(Until([&world] { return Read(world.LogFile()).find("connection_lost") != std::string::npos; }), "its caller went away, and the log says so");
    Check(!stopped(world, 0) && stopped(world, 1), "the look nobody waits for is told to stop");
    world.host.look.name = "The next";
    Raw next(world.SocketFile());
    Check(!next.Greet(world.Token()).empty() && next.Write(LookLine("4")) && Until([&world] { return world.host.held_looks.size() == 2; }), "the place is free");
    std::move(world.host.held_looks[0]).Run();
    Settle();
    Check(!stopped(world, 2), "the late answer ends nothing of the next look");
    std::move(world.host.held_looks[1]).Run();
    const std::optional<control::Reply> named = next.Reply();
    Check(named && named->ok && named->id == "4" && Text(named->data, "name") == "The next", "whose caller gets their own look, not the late one");
  }
  {
    // Stop all scripts.
    World world;
    world.host.look = GoodLook();
    world.host.hold_looks = true;
    Check(world.Listen(), "listening");
    Raw caller(world.SocketFile());
    Check(!caller.Greet(world.Token()).empty() && caller.Write(LookLine("5")) && Until([&world] { return world.host.held_looks.size() == 1; }), "a look is being drawn");
    world.service->StopAllScripts();
    Check(stopped(world, 0), "Stop all tells it to stop, at once");
    world.host.hold_looks = false;
    Check(!Call(world, "theme.look", harbor).error, "and the place is free");
  }
  {
    // One that takes too long.
    World world;
    world.host.look = GoodLook();
    world.host.hold_looks = true;
    world.look_limit = base::Milliseconds(100);
    Check(world.Listen(), "listening");
    Check(Code(Call(world, "theme.look", harbor)) == "timeout", "a look that is not done in time");
    Check(stopped(world, 0), "is told to stop");
    // The place is free again, though the host is stuck in the first (a theme on a volume that does not answer).
    world.host.hold_looks = false;
    Check(!Call(world, "theme.look", harbor).error && world.host.looks.size() == 2, "and the next is drawn");
    // Two that are stuck are the most there are.
    world.host.hold_looks = true;
    Check(Code(Call(world, "theme.look", harbor)) == "timeout" && stopped(world, 2), "a second that is stuck");
    const cli::CallResult full = Call(world, "theme.look", harbor);
    Check(Code(full) == "busy" && full.error->message.find("still waits") != std::string::npos && world.host.looks.size() == 3, "and there is no third: " + Code(full));
    Check(!Call(world, "status").error, "other verbs are answered");
    std::move(world.host.held_looks[0]).Run();
    world.host.hold_looks = false;
    Check(!Call(world, "theme.look", harbor).error && world.host.looks.size() == 4, "one of them ends, however late, and there is room");
  }
  {
    // A browser that quits while a theme is drawn.
    World world;
    world.host.look = GoodLook();
    world.host.hold_looks = true;
    Check(world.Listen(), "listening");
    Raw caller(world.SocketFile());
    Check(!caller.Greet(world.Token()).empty() && caller.Write(LookLine("3")) && Until([&world] { return world.host.held_looks.size() == 1; }), "a look is being drawn");
    world.service.reset();
    Check(stopped(world, 0), "which is told to stop");
    std::move(world.host.held_looks[0]).Run();
    Settle();
    Check(caller.ReadToEnd().has_value(), "the connection ends, and the drawing that comes late is dropped");
  }
}

void Refusals() {
  World world;
  Check(world.Listen(), "listening");

  const cli::CallResult moves = Call(world, "instances");
  Check(Code(moves) == "unsupported" && world.host.shown == 0, "nobody is asked to allow what has no handler: " + Code(moves));
  const cli::CallResult later = Call(world, "get.html");
  Check(Code(later) == "unsupported" && later.error->message.find("not in this version") != std::string::npos, "a verb that is not in this version: " + Code(later));
  Check(Code(Call(world, "no.such")) == "unknown_verb", "an unknown verb");
  Json extra = Json::MakeObject();
  extra.Set("extra", true);
  Check(Code(Call(world, "status", extra)) == "bad_args", "bad args");
  Check(Code(Call(world, "status", Json::MakeObject(), "Work")) == "profile_not_open", "a Profile that is not loaded");
  Check(Code(Call(world, "status", Json::MakeObject(), "Nobody")) == "not_found", "a Profile that is not there");
  Check(!Call(world, "status", Json::MakeObject(), "Personal").error, "a Profile by name");

  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  Check(caller.Write("not json\n"), "a line that is not JSON");
  std::optional<control::Reply> reply = caller.Reply();
  Check(reply && !reply->ok && reply->error.code == "bad_request", "is refused");
  Check(caller.Write("{\"v\":1,\"id\":\"9\",\"verb\":5}\n"), "a request of the wrong shape");
  reply = caller.Reply();
  Check(reply && !reply->ok && reply->id == "9" && reply->error.code == "bad_request", "the refusal carries its id");
  Check(caller.Write(RequestLine("10", "status")), "and the connection goes on");
  reply = caller.Reply();
  Check(reply && reply->ok && reply->id == "10", "answered");

  Raw long_line(world.SocketFile());
  Check(!long_line.Greet(world.Token()).empty(), "hello");
  long_line.Write(std::string(control::kMaxRequestLine + 1, 'a'));
  reply = long_line.Reply();
  Check(reply && !reply->ok && reply->error.code == "too_large", "a line over 1 MiB");
  Check(long_line.Closed(), "and the connection closes");

  const size_t before = world.LogLines();
  Raw cut(world.SocketFile());
  Check(!cut.Greet(world.Token()).empty(), "hello");
  cut.Write("{\"v\":1,\"id\":\"1\",\"verb\":\"config.reload\"}");
  cut.EndWriting();
  Check(cut.Closed(), "a line without its newline gets no reply");
  Settle();
  Check(world.LogLines() == before, "and is never acted on");
  Raw cut_hello(world.SocketFile());
  cut_hello.Write("{\"v\":1,\"hello\":{\"token\":\"" + world.Token() + "\"}}");
  cut_hello.EndWriting();
  Check(cut_hello.Closed(), "nor is a hello without one");

  Raw newer(world.SocketFile());
  newer.Write("{\"v\":2,\"hello\":{\"token\":\"x\"}}\n");
  reply = newer.Reply();
  Check(reply && !reply->ok && reply->error.code == "version_mismatch", "another version");
  Check(newer.Closed(), "then closed");
  Raw no_hello(world.SocketFile());
  no_hello.Write(RequestLine("1", "status"));
  reply = no_hello.Reply();
  Check(reply && !reply->ok, "a request before the hello is refused");
  Check(no_hello.Closed(), "and nothing runs");
}

void WrongTokens() {
  World world;
  Check(world.Listen(), "listening");
  const std::string token = world.Token();

  Raw waiting(world.SocketFile());  // has said nothing yet
  Raw greeted(world.SocketFile());
  Check(!greeted.Greet(token).empty(), "hello");

  const auto wrong = [&world] {
    Raw caller(world.SocketFile());
    caller.Hello("wrong");
    Check(caller.Closed(), "a wrong token is closed without a word");
  };
  wrong();
  Check(!Call(world, "status").error, "one wrong token closes nothing else");
  // The right token just now started the count again.
  for (int i = 0; i < 4; ++i) wrong();
  // Connections that close without a hello, as `crescent instances` makes, do not count.
  for (int i = 0; i < 10; ++i) Check(Raw(world.SocketFile()).connected(), "a connection that says nothing");
  Settle();
  Check(Raw(world.SocketFile()).connected(), "four wrong tokens: still listening");
  Check(waiting.Open(), "the connection that waits is still there");
  wrong();
  base::RunLoop closed;
  world.service->CheckLockoutForTesting(closed.QuitClosure());
  closed.Run();
  Check(!Raw(world.SocketFile()).connected(), "the fifth closes the listener");
  Check(waiting.Closed(), "and what had not said hello");
  Check(greeted.Write(RequestLine("1", "status")), "a connection that had");
  const std::optional<control::Reply> reply = greeted.Reply();
  Check(reply && reply->ok, "goes on");

  const auto look = [&world] {
    base::RunLoop loop;
    world.service->CheckLockoutForTesting(loop.QuitClosure());
    loop.Run();
  };
  world.clock.Advance(base::Milliseconds(control::kWrongTokenClosedMs - 1));
  look();
  Check(!Raw(world.SocketFile()).connected(), "closed until 30 seconds are over");
  world.clock.Advance(base::Milliseconds(1));
  look();
  Check(Raw(world.SocketFile()).connected(), "then it listens again");
  Settle();
  Check(!Call(world, "status").error, "and answers, with the same token");
  Check(world.Token() == token, "the files did not change");
  int listeners = 0, closed_on_exec = 0;
  Listeners(world.SocketFile().value(), &listeners, &closed_on_exec);
  Check(listeners >= 1 && closed_on_exec == listeners, "the new listening socket is closed in child processes too");
}

void EightConnections() {
  World world;
  Check(world.Listen(), "listening");
  std::vector<std::unique_ptr<Raw>> open;
  for (int i = 0; i < 8; ++i) open.push_back(std::make_unique<Raw>(world.SocketFile()));
  Raw ninth(world.SocketFile());
  Check(ninth.Closed(base::Seconds(5)), "the ninth is closed at once");
  for (const std::unique_ptr<Raw>& one : open) Check(one->Open(), "the eight stay");
  open.pop_back();
  Settle();
  Raw again(world.SocketFile());
  Check(!again.Greet(world.Token()).empty(), "a place that is free is used again");
}

// Stop all closes what was taken before it, and nothing taken since, though the call to close arrives after that.
void StopAllAtTheListener() {
  Bare bare;
  const auto stops = base::MakeRefCounted<crescent::ControlStops>();
  bare.Make({.hello = base::Seconds(30), .reply_stall = base::Seconds(30)}, stops);
  Check(bare.Listen().empty(), "listening");
  Raw before(bare.path);
  Check(before.Hello(kBareToken) && before.Line().has_value(), "a connection");
  stops->Stop();
  Raw after(bare.path);
  Check(after.Hello(kBareToken) && after.Line().has_value(), "and one taken since Stop all");
  bare.listener.AsyncCall(&crescent::ControlListener::CloseConnections);
  Check(before.Closed(), "Stop all closes the connection from before it");
  Settle();
  Check(after.Open(), "a connection taken since Stop all stays open");
}

// Stop all pressed while the listener's thread is between looking at the count and sending: Stop all waits for that send, and nothing follows it.
void StopAllDuringASend() {
  Bare bare;
  const auto stops = base::MakeRefCounted<crescent::ControlStops>();
  bare.Make({.hello = base::Seconds(30), .reply_stall = base::Seconds(30)}, stops);
  Check(bare.Listen().empty(), "listening");
  Raw caller(bare.path);
  Check(caller.Hello(kBareToken) && caller.Line().has_value(), "a connection to stop during a send");
  base::WaitableEvent reached;
  std::atomic<bool> first{true};
  stops->set_before_send_for_testing(base::BindLambdaForTesting([&] {
    if (!first.exchange(false)) return;
    reached.Signal();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }));
  Check(caller.Write(RequestLine("1", "status")), "a request with a long reply");
  Check(reached.TimedWait(base::Seconds(10)), "the reply is about to be sent");
  stops->Stop();
  Check(caller.Arrived() > 0, "Stop all returns only after the send that was under way");
  bare.listener.AsyncCall(&crescent::ControlListener::CloseConnections);
  const std::optional<size_t> had = caller.ReadToEnd();
  Check(had && *had < kLongReply, "and nothing is sent after Stop all has returned");
  stops->set_before_send_for_testing(base::RepeatingClosure());
}

void WhoMayConnect() {
  net::UnixDomainServerSocket::Credentials peer = {};
  peer.user_id = geteuid();
  Check(crescent::ControlPeerAllowed(geteuid(), peer), "the browser's own user");
  peer.user_id = geteuid() + 1;
  Check(!crescent::ControlPeerAllowed(geteuid(), peer), "another user");
  peer.user_id = 0;
  Check(geteuid() == 0 || !crescent::ControlPeerAllowed(geteuid(), peer), "not the administrator either");

  // A listener that lets in another user than this one: the real check, at the real place.
  World world;
  world.listener_user = geteuid() + 1;
  Check(world.Listen(), "listening, for another user");
  const std::string token = world.Token();
  Raw silent(world.SocketFile());
  Check(silent.connected() && silent.Closed(base::Seconds(5)), "another user's connection is closed before it says anything");
  Raw asking(world.SocketFile());
  asking.Hello(token);  // the write may find the connection already closed
  asking.Write(RequestLine("1", "status"));
  Check(asking.Closed(base::Seconds(5)), "and the right token gets no answer");
  Settle();
  Check(world.LogLines() == 0, "and no line in the script log");
}

// The two waits, shortened: neither a silent program nor one that does not read keeps one of the eight places.
void TheWaits() {
  {
    Bare bare;
    bare.Make({.hello = base::Seconds(2), .reply_stall = base::Seconds(30)});
    Check(bare.Listen().empty(), "listening");
    std::vector<std::unique_ptr<Raw>> silent;
    for (int i = 0; i < 8; ++i) silent.push_back(std::make_unique<Raw>(bare.path));
    Raw ninth(bare.path);
    Check(ninth.Closed(base::Seconds(1)), "eight silent connections hold every place");
    for (const std::unique_ptr<Raw>& one : silent) Check(one->Open(), "and are still there");
    for (const std::unique_ptr<Raw>& one : silent) Check(one->Closed(base::Seconds(6)), "after the hello timeout they are closed");
    Raw again(bare.path);
    Check(!again.Greet(kBareToken).empty(), "and their places are free");
    Settle(base::Seconds(3));
    Check(again.Open(), "one that said hello and then waits is kept");
  }
  {
    Bare bare;
    bare.Make({.hello = base::Seconds(30), .reply_stall = base::Seconds(1)});
    Check(bare.Listen().empty(), "listening");
    Raw reader(bare.path);
    Check(!reader.Greet(kBareToken).empty() && reader.Write(RequestLine("1", "status")), "a request with a long reply");
    const std::optional<std::string> line = reader.Line(base::Seconds(60));
    Check(line && line->size() == kLongReply, "a caller that reads gets all of it");
    Settle(base::Seconds(3));
    Check(reader.Open(), "and is kept after it");

    Raw stopped(bare.path);
    Check(!stopped.Greet(kBareToken).empty() && stopped.Write(RequestLine("1", "status")), "the same request");
    Settle(base::Seconds(3));  // it reads nothing
    const std::optional<size_t> got = stopped.ReadToEnd();
    Check(got && *got < kLongReply, "a caller that stops reading is closed after the stall timeout");
  }
}

// The socket's file goes with the listener that made it.
void TheSocketFile() {
  {
    Bare bare;
    bare.Make({});
    Check(bare.Listen().empty() && IsSocket(bare.path), "listening");
    bare.Stop();
    Check(!Exists(bare.path), "a listener that ends takes its socket's file");
  }
  {
    Bare bare;
    base::WriteFile(bare.path, "not this listener's");
    bare.Make({});
    bare.Stop();
    Check(Exists(bare.path), "one that never bound removes nothing");
  }
  // Turned off, or quit, before the socket was made: the IO thread is held until the service has removed its files, so that it binds afterwards.
  for (const bool quit : {false, true}) {
    World world;
    world.Start();
    base::WaitableEvent held;
    g_io->task_runner()->PostTask(FROM_HERE, base::BindOnce([](base::WaitableEvent* event) { event->Wait(); }, base::Unretained(&held)));
    world.Switch(true);
    Check(Until([&] { return Exists(world.Folder()); }), "the files are prepared");
    Settle(base::Milliseconds(500));  // the listener is made and told to listen, on the thread that is held
    if (quit) {
      world.service.reset();
    } else {
      world.Switch(false);
    }
    Settle(base::Milliseconds(500));  // the files are removed
    held.Signal();
    Settle(base::Seconds(1));
    Check(!Exists(world.SocketFile()), quit ? "quit before the socket was made: none is left" : "turned off before it was made: none is left");
    Check(world.Removed(), "nor any other file");
  }
}

void UnsafeFolders() {
  {
    World world;
    const base::FilePath elsewhere = world.root.Append("elsewhere");
    base::CreateDirectory(elsewhere);
    chmod(elsewhere.value().c_str(), 0700);
    Check(symlink(elsewhere.value().c_str(), world.run_dir.value().c_str()) == 0, "a link for the run folder");
    world.Start();
    world.Switch(true);
    Settle(base::Seconds(1));
    Check(!world.service->listening(), "a run folder that is a link is refused");
    Check(base::IsDirectoryEmpty(elsewhere) && !Exists(world.EndpointFile()), "and nothing is written through it");
    unlink(world.run_dir.value().c_str());
    world.Switch(false);
    Check(world.Listen(), "with the link gone, off and on again listens");
  }
  {
    World world;
    const base::FilePath elsewhere = world.root.Append("elsewhere");
    base::CreateDirectory(elsewhere);
    chmod(elsewhere.value().c_str(), 0700);
    Check(symlink(elsewhere.value().c_str(), world.Folder().value().c_str()) == 0, "a link for the control folder");
    world.Start();
    world.Switch(true);
    Settle(base::Seconds(1));
    Check(!world.service->listening() && base::IsDirectoryEmpty(elsewhere), "a control folder that is a link is refused");
    Check(!Exists(world.SocketFile()), "and no socket is made");
  }
  {
    World world;
    world.data = world.root.Append(std::string(150, 'd'));
    base::CreateDirectory(world.data);
    Check(world.Listen(), "a data folder longer than a socket's path can be: the socket is not in it");
    Check(!Call(world, "status").error, "and the tool reaches it");
  }
}

// A bound socket that nothing listens on, as a browser that did not quit cleanly leaves it.
void StaleSocket(const base::FilePath& path) {
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  base::span(address.sun_path).copy_prefix_from(base::span(path.value()));
  base::ScopedFD fd(socket(AF_UNIX, SOCK_STREAM, 0));
  Check(fd.is_valid() && bind(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0, "a socket that nothing listens on");
}

void PrivateFolderAt(const base::FilePath& path) {
  base::CreateDirectory(path);
  chmod(path.value().c_str(), 0700);
}

void PrivateFileAt(const base::FilePath& path, const std::string& text) {
  base::WriteFile(path, text);
  chmod(path.value().c_str(), 0600);
}

void LeftBehind() {
  const auto dead = [] {
    const pid_t child = fork();
    if (child == 0) _exit(0);
    int status = 0;
    waitpid(child, &status, 0);
    return child;
  };
  // endpoint.json of `pid`, and its socket and <pid>.json naming the data folder `owner`.
  const auto left = [](World& world, long pid, const base::FilePath& owner) {
    PrivateFolderAt(world.Folder());
    PrivateFolderAt(world.run_dir);
    const base::FilePath stale = world.run_dir.Append(base::NumberToString(pid) + ".sock");
    StaleSocket(stale);
    PrivateFileAt(world.run_dir.Append(base::NumberToString(pid) + ".json"), control::SerializeInstance({pid, owner.value(), "", "dev"}));
    PrivateFileAt(world.EndpointFile(), control::SerializeEndpoint({1, pid, stale.value(), "old", {1, 1}, "0.1.0", "2026-01-01T00:00:00Z"}));
  };
  const auto socket_of = [](World& world, long pid) { return world.run_dir.Append(base::NumberToString(pid) + ".sock"); };
  const auto json_of = [](World& world, long pid) { return world.run_dir.Append(base::NumberToString(pid) + ".json"); };

  // Cleared at the next start, with the switch off.
  {
    World world;
    const pid_t gone = dead();
    left(world, gone, world.data);
    world.Start();
    Check(Until([&] { return !Exists(world.EndpointFile()) && !Exists(socket_of(world, gone)) && !Exists(json_of(world, gone)); }),
          "with the switch off, a crashed browser's files are removed at the next start");
    Check(!world.service->listening() && !Exists(world.SocketFile()), "and nothing listens");
  }
  {
    World world;
    const pid_t gone = dead();
    left(world, gone, world.root.Append("another-data"));
    world.Start();
    Check(Until([&] { return !Exists(world.EndpointFile()); }), "this data folder's endpoint.json goes");
    Settle();
    Check(Exists(socket_of(world, gone)) && Exists(json_of(world, gone)), "another data folder's files stay");
  }
  // A process id that is in use again, by a program that listens nowhere: the channel listens all the same. The files appear after the start, so that the
  // switch being turned on meets them.
  {
    World world;
    const pid_t child = fork();
    if (child == 0) {
      alarm(300);  // should the smoke end without killing it
      for (;;) pause();
    }
    world.Start();
    Settle();
    left(world, child, world.data);
    Check(world.Listen(), "an endpoint.json that names a live process which listens nowhere is no obstacle");
    Check(world.Endpoint().endpoint.pid == getpid(), "and is replaced");
    kill(child, SIGKILL);
    int status = 0;
    waitpid(child, &status, 0);
  }
}

// The process id of a crashed browser of one data folder is now that of another's: the tool sends the old token to neither.
void AReusedProcessId() {
  World world;
  Check(world.Listen(), "listening");
  const base::FilePath other = world.root.Append("other-data");
  PrivateFolderAt(other);
  PrivateFolderAt(other.Append("Crescent Control"));
  PrivateFileAt(other.Append("Crescent Control").Append("endpoint.json"),
                control::SerializeEndpoint({1, getpid(), world.SocketFile().value(), "old", {1, 1}, "0.1.0", "2026-01-01T00:00:00Z"}));
  // More calls than the wrong tokens that would close the listener.
  for (int i = 0; i < control::kWrongTokenLimit + 1; ++i) {
    control::Request request;
    request.id = "1";
    request.verb = "status";
    const cli::CallResult result = CallFrom(other, world.env, std::move(request));
    Check(Code(result) == "not_running", "the other data folder's endpoint is not followed: " + Code(result));
  }
  Check(!Call(world, "status").error, "and the running browser was told nothing, so it still listens");
}

void TheLog() {
  World world;
  Check(world.Listen(), "listening");
  Check(world.LogLines() == 0, "a hello alone, or none, writes nothing");
  Check(!Call(world, "status").error, "one");
  Check(world.LogLines() == 1, "one line, written before the reply");
  Call(world, "get.html");
  Call(world, "no.such");
  Check(world.LogLines() == 3, "a line for each request, a refused one too");
  Raw caller(world.SocketFile());
  const std::string connection = caller.Greet(world.Token());
  caller.Write("not json\n");
  Check(caller.Reply().has_value() && world.LogLines() == 4, "and for a line that is no request");
  const std::string log = Read(world.LogFile());
  Check(!connection.empty() && log.find(connection) == std::string::npos, "no connection id in the log");
  Check(log.find(world.Token()) == std::string::npos, "no token in the log");
  Check(log.find("\"actor\":\"script:cli\"") != std::string::npos && log.find("\"client\":\"crescent 0.2.0\"") != std::string::npos &&
            log.find("\"pid\":" + base::NumberToString(getpid())) != std::string::npos,
        "who asked: " + log);
  Check(log.find("\"verb\":\"status\",\"profile\":\"Default\"") != std::string::npos && log.find("\"verdict\":\"ok\"") != std::string::npos, "what was asked");
  Check(log.find("\"code\":\"unsupported\"") != std::string::npos && log.find("\"verb\":\"unknown\"") != std::string::npos, "and what was refused");
  Check(ModeOf(world.LogFile()) == 0600, "the log is 0600");

  // Three files of 1 MiB.
  std::string full = "{\"seq\":100,\"pad\":\"";
  full += std::string(control::kMaxLogFile - 30 - full.size(), 'x') + "\"}\n";
  base::WriteFile(world.LogFile(), full);
  Check(!Call(world, "status").error, "a request with a full log");
  Check(Read(world.Folder().Append("script-log.1.jsonl")) == full, "the full file is kept aside");
  Check(world.LogLines() == 1, "and a new one begun");

  // A log that cannot be written stops no reply.
  base::DeleteFile(world.LogFile());
  Check(symlink("/dev/null", world.LogFile().value().c_str()) == 0, "a link for the log");
  Check(!Call(world, "status").error && !Call(world, "status").error, "the requests are still answered");
}

// ---- Grants, the prompt and commands run ----

Json RunArgs(const std::string& id, const std::string& window = std::string()) {
  Json args = Json::MakeObject();
  args.Set("id", id);
  if (!window.empty()) args.Set("window", window);
  return args;
}

cli::CallResult AskOnThread(std::string data, cli::Environment env, control::Request request, std::shared_ptr<std::atomic<bool>> held) {
  const cli::Browser browser = cli::FindBrowser(data, env);
  if (!browser.endpoint) {
    cli::CallResult result;
    result.error = browser.error;
    return result;
  }
  return cli::CallBrowser(*browser.endpoint, std::move(request), cli::ControlTimeouts(), [held](const control::Event& event) {
    if (event.event == "prompt_shown") held->store(true);
  });
}

// A `commands run` of the tool that is under way while the test answers its prompt.
struct Asking {
  std::optional<cli::CallResult> result;
  std::shared_ptr<std::atomic<bool>> held = std::make_shared<std::atomic<bool>>(false);
  // Waits for the reply and gives its error code, "" for none.
  std::string Outcome() {
    Check(Until([this] { return result.has_value(); }), "the call ends");
    return result ? Code(*result) : std::string("none");
  }
  std::string Prompt() const { return result && result->error ? result->error->prompt : std::string(); }
};

// A call of the tool that may be held for the person.
std::shared_ptr<Asking> AskFor(World& world, control::Request request) {
  auto asking = std::make_shared<Asking>();
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock()}, base::BindOnce(&AskOnThread, world.data.value(), world.env, std::move(request), asking->held),
      base::OnceCallback<void(cli::CallResult)>(base::BindLambdaForTesting([asking](cli::CallResult answered) { asking->result = std::move(answered); })));
  return asking;
}

std::shared_ptr<Asking> Ask(World& world, const std::string& command) {
  control::Request request;
  request.id = "1";
  request.verb = "commands.run";
  request.args = RunArgs(command);
  request.cause = "r-cause-of-the-client";
  return AskFor(world, std::move(request));
}

// The same, up to the prompt.
std::shared_ptr<Asking> AskAndWait(World& world, const std::string& command = "url.copy_clean") {
  std::shared_ptr<Asking> asking = Ask(world, command);
  Check(Until([&] { return world.host.prompt.has_value(); }), "the prompt is shown");
  return asking;
}

std::string RunLine(const std::string& id, const std::string& command, bool wait = true) {
  control::Request request;
  request.id = id;
  request.verb = "commands.run";
  request.args = RunArgs(command);
  request.wait = wait;
  std::string line;
  control::Serialize(request, &line);
  return line + "\n";
}

// Whether the next line says that the request is held.
bool Held(Raw& caller) {
  const std::optional<std::string> line = caller.Line();
  if (!line) return false;
  const control::Parsed<control::ServerLine> parsed = control::ParseServerLine(*line);
  return parsed && parsed.value->is_event && parsed.value->event.event == "prompt_shown" && Text(parsed.value->event.data, "grant") == "commands.all";
}
std::string ReplyCode(const std::optional<control::Reply>& reply) { return !reply ? "none" : reply->ok ? "" : reply->error.code; }
std::string ReplyPrompt(const std::optional<control::Reply>& reply) { return reply && !reply->ok ? reply->error.prompt : std::string(); }

bool Has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

command::Actor Person() { return {command::ActorType::kUser, "settings"}; }

void CommandsRun() {
  World world;
  Check(world.Listen(), "listening");

  // A safe command runs at once, in the front normal window.
  const cli::CallResult safe = Call(world, "commands.run", RunArgs("tab.new"));
  Check(!safe.error && Text(safe.data, "id") == "tab.new" && Text(safe.data, "window") == "7" && Text(safe.data, "profile") == "Default",
        "a safe command: " + Code(safe) + Written(safe.data));
  Check(!Call(world, "commands.run", RunArgs("tab.new", "9")).error, "in the window that is named");
  Check(world.host.ran == std::vector<std::string>({"7 tab.new", "9 tab.new"}) && world.host.shown == 0, "both ran, and nobody was asked");
  Check(Code(Call(world, "commands.run", RunArgs("tab.new", "3"))) == "private_window", "never a private window");
  Check(Code(Call(world, "commands.run", RunArgs("tab.new", "99"))) == "no_window", "no such window");
  Check(Code(Call(world, "commands.run", RunArgs("app.quit"))) == "never_allowed", "a never command");
  Check(Code(Call(world, "commands.run", RunArgs("no.such.command"))) == "unknown_command", "no such command");
  // A command that closes tabs, unpins one (a pane's copy in another window goes with it) or works on split views is refused, whatever its class, before
  // anyone is asked.
  for (const char* closing : {"split.close_pane", "today.clear", "tab.archive", "tab_group.close", "window.close", "tab.toggle_pin"}) {
    Check(Code(Call(world, "commands.run", RunArgs(closing))) == "not_for_scripts", std::string(closing) + " is not for scripts");
  }
  for (const char* splitting : {"split.create", "split.add_right", "split.add_left", "split.separate", "split.next_pane", "split.focus_pane_1"}) {
    Check(Code(Call(world, "commands.run", RunArgs(splitting))) == "not_for_scripts", std::string(splitting) + " is not for scripts");
  }
  Check(world.host.ran.size() == 2 && world.host.shown == 0, "none of those ran or asked");
  world.host.outcome = control::RunOutcome::kDisabled;
  Check(Code(Call(world, "commands.run", RunArgs("tab.new"))) == "command_disabled", "a command that is not available now");
  world.host.outcome = control::RunOutcome::kNotRunnable;
  Check(Code(Call(world, "commands.run", RunArgs("tab.new"))) == "command_not_runnable", "a command this Crescent cannot run");
  world.host.outcome = control::RunOutcome::kBusy;
  Check(Code(Call(world, "commands.run", RunArgs("tab.new"))) == "busy", "a command run while a split picker shows is busy");
  world.host.outcome = control::RunOutcome::kRan;
  // A command the browser says it cannot do for what the window shows is answered with that, and does not run.
  const size_t ran_so_far = world.host.ran.size();
  world.host.refused_id = "tab.new";
  const cli::CallResult refused = Call(world, "commands.run", RunArgs("tab.new"));
  Check(Code(refused) == "command_disabled" && world.host.ran.size() == ran_so_far, "a refusal asked for before the run: " + Code(refused));
  world.host.refused_id.clear();
  // While any window shows a split pane's picker, a command is refused before anyone is asked, and before it runs: a command for one window can take another
  // window's focus.
  world.host.split_picker = true;
  Check(Code(Call(world, "commands.run", RunArgs("url.copy_clean"))) == "busy" && world.host.shown == 0 && !world.host.prompt,
        "a command that needs the person's allow is busy first, with nobody asked");
  const size_t ran_before = world.host.ran.size();
  Check(Code(Call(world, "commands.run", RunArgs("tab.new", "9"))) == "busy" && world.host.ran.size() == ran_before, "a command for another window is busy too, and does not run");
  world.host.split_picker = false;
  world.host.ran.clear();

  // An ask command waits for the person.
  const std::shared_ptr<Asking> asked = AskAndWait(world);
  if (!world.host.prompt) return;
  Check(world.host.prompt->profile_dir == "Default" && world.host.prompt->choices.size() == 4 &&
            world.host.prompt->choices.front() == control::PromptChoice::kAlways && world.host.prompt->choices.back() == control::PromptChoice::kNotNow,
        "the prompt's window and buttons");
  std::string words = world.host.prompt->text.title;
  for (const std::string& line : world.host.prompt->text.lines) words += "\n" + line;
  Check(Has(words, "commands that ask first") && Has(words, "url.copy_clean") && Has(words, "crescent ") &&
            Has(words, base::NumberToString(getpid())) && !Has(words, "r-cause-of-the-client"),
        "what it says, and never the client's cause: " + words);
  // The whole path of its file, or a name marked as the program's own.
  Check(Has(words, "Started from: /") || Has(words, "Started from: a program known only by the name"), "what started the caller: " + words);
  Check(Has(words, "Profile: Personal") && Has(words, "(window 7)") && world.host.prompt->window == "7",
        "which Profile and window, and it is asked there: " + words);
  Check(Until([&] { return asked->held->load(); }) && !asked->result && world.host.ran.empty(), "the tool is told, and nothing ran yet");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asked->Outcome() == "grant_required" && asked->result->error->grant == "commands.all" && asked->Prompt() == "denied", "Not now");
  Check(world.host.ran.empty(), "and nothing ran");
  Check(Has(Read(world.LogFile()), "\"command\":\"url.copy_clean\"") && Has(Read(world.LogFile()), "\"verdict\":\"asked\",\"code\":\"denied\""),
        "the log says what was asked and how it ended");
  Check(Has(Read(world.LogFile()), "\"from\":\"/") || Has(Read(world.LogFile()), "\"from\":\"a program known only"),
        "and what started the caller: " + Read(world.LogFile()));

  // For ten minutes the same grant is not asked for again.
  const cli::CallResult again = Call(world, "commands.run", RunArgs("url.copy_clean"));
  Check(Code(again) == "grant_required" && again.error->prompt == "denied" && world.host.shown == 1, "not asked again");
  world.clock.Advance(base::Milliseconds(control::kRefusalRestMs - 1));
  Check(Code(Call(world, "commands.run", RunArgs("url.copy_clean"))) == "grant_required" && world.host.shown == 1, "not before ten minutes");
  world.clock.Advance(base::Milliseconds(1));
  const std::shared_ptr<Asking> later = AskAndWait(world);
  Check(world.host.shown == 2, "asked again after ten minutes");

  // Settings allows what was refused: the request that waits goes on, and its prompt goes.
  Check(world.service->grants().AllowRefused(Person(), "script:cli", "commands.all", ""), "Settings allows it");
  Check(later->Outcome().empty() && !world.host.prompt && world.host.withdrawn == 1, "the held request runs and the prompt goes");
  Check(world.host.ran == std::vector<std::string>({"7 url.copy_clean"}), "it ran");

  std::vector<std::string> lines;
  bool read = false;
  world.service->ReadRecentLog(base::OnceCallback<void(std::vector<std::string>)>(base::BindLambdaForTesting([&](std::vector<std::string> given) {
    lines = std::move(given);
    read = true;
  })));
  Check(Until([&] { return read; }) && !lines.empty() && !control::GroupLog(lines).empty(), "Settings reads the recent lines of the log");
}

void Lifetimes() {
  World world;
  Check(world.Listen(), "listening");

  // "Allow once" is one connection.
  {
    Raw one(world.SocketFile());
    Check(!one.Greet(world.Token()).empty() && one.Write(RunLine("a", "url.copy_clean")) && Held(one), "held");
    Check(Until([&] { return world.host.prompt.has_value(); }), "asked");
    world.host.Press(control::PromptChoice::kOnce);
    Check(ReplyCode(one.Reply()).empty(), "allowed once");
    Check(one.Write(RunLine("b", "url.copy_clean")) && ReplyCode(one.Reply()).empty() && world.host.shown == 1, "the same connection is not asked again");
    const std::shared_ptr<Asking> other = AskAndWait(world);
    Check(world.host.shown == 2, "the next connection is asked");
    world.host.Press(control::PromptChoice::kNotNow);
    Check(other->Outcome() == "grant_required", "refused");
  }
  world.clock.Advance(base::Milliseconds(control::kRefusalRestMs));

  // "Until I quit" covers later connections while the channel stays on, and is not written.
  std::shared_ptr<Asking> asked = AskAndWait(world);
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asked->Outcome().empty(), "allowed until quit");
  Check(!Call(world, "commands.run", RunArgs("url.copy_clean")).error && world.host.shown == 3, "a second connection");
  world.Switch(false);
  Check(Until([&] { return world.Removed(); }) && world.Listen(), "the channel off and on");
  asked = AskAndWait(world);
  Check(world.host.shown == 4, "switching the channel off drops what lasted until quit");
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asked->Outcome().empty(), "allowed until quit again");
  Check(!Exists(world.GrantsFile()), "nothing is written");
  world.Restart();
  asked = AskAndWait(world);
  Check(world.host.shown == 5, "a new launch asks again");
  Check(world.keys->reads() == 0, "with no file, the system was asked for nothing");

  // "Always allow" is written, sealed, and a new launch reads it.
  world.host.Press(control::PromptChoice::kAlways);
  Check(asked->Outcome().empty(), "allowed always");
  Check(Until([&] { return Exists(world.GrantsFile()); }), "written");
  Settle();
  Check(ModeOf(world.GrantsFile()) == 0600, "0600");
  const std::string stored = Read(world.GrantsFile());
  Check(stored.starts_with("CRESGRN1") && !Has(stored, "commands.all") && !Has(stored, "script:cli"), "sealed: the grant cannot be read in the file");
  Check(Until([&] { return world.keys->generation() == 1; }), "the system keeps the key and the file's number");
  if (const std::optional<control::GrantsKey> kept = world.keys->kept()) {
    Check(!Has(stored, base::as_string_view(base::span<const uint8_t>(kept->key))), "and the file holds no key");
  }
  Check(Has(Read(world.LogFile()), "\"code\":\"allowed_always\""), "the log says so");
  world.Restart();
  Check(!Call(world, "commands.run", RunArgs("url.copy_clean")).error && world.host.shown == 5, "it survives a restart");
  const auto granted = world.service->grants().gate().Granted();
  Check(granted.size() == 1 && granted[0].capability == "commands.all" && granted[0].scope == control::GrantScope::kAlways, "Settings lists it");
  Check(world.service->grants().FileNote().empty(), "and has nothing to say about the file: " + world.service->grants().FileNote());

  // Only the person writes the table.
  for (const command::Actor& other : {command::Actor{command::ActorType::kScript, "cli"}, command::Actor{command::ActorType::kAgent, ""}}) {
    Check(!world.service->grants().Remove(other, "script:cli", "commands.all", ""), "a script cannot remove");
    Check(!world.service->grants().AllowRefused(other, "script:cli", "tabs.close", ""), "nor allow");
  }
  Settle();
  Check(Read(world.GrantsFile()) == stored && world.service->grants().gate().Granted().size() == 1, "the file and the table are as they were");
  Check(world.service->grants().Remove(Person(), "script:cli", "commands.all", ""), "the person removes it");
  asked = AskAndWait(world);
  const control::GrantGate::Waiting* front = world.service->grants().gate().Front();
  if (front) {
    const command::Actor script{command::ActorType::kScript, "cli"};
    Check(world.service->grants().Answer(script, front->ticket, control::PromptChoice::kAlways, 0).empty() &&
              world.service->grants().gate().stored().grants().empty(),
          "a script cannot answer the prompt");
  }
  Check(front != nullptr, "an ask waits");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asked->Outcome() == "grant_required", "refused");
  world.Restart();
  Check(world.service->grants().gate().Granted().empty(), "the removal was written");
}

void TheQueue() {
  World world;
  Check(world.Listen(), "listening");

  // One prompt, three waiting, and the next is refused at once.
  std::vector<std::unique_ptr<Raw>> callers;
  for (int i = 0; i < 4; ++i) {
    callers.push_back(std::make_unique<Raw>(world.SocketFile()));
    Check(!callers.back()->Greet(world.Token()).empty() && callers.back()->Write(RunLine("q", "url.copy_clean")) && Held(*callers.back()), "held");
  }
  Raw fifth(world.SocketFile());
  Check(!fifth.Greet(world.Token()).empty() && fifth.Write(RunLine("q", "url.copy_clean")), "a fifth asks");
  const std::optional<control::Reply> full = fifth.Reply();
  Check(ReplyCode(full) == "grant_required" && ReplyPrompt(full) == "blocked", "the fourth that would wait is blocked");
  Check(Until([&] { return world.host.prompt.has_value(); }) && world.host.shown == 1, "one prompt at a time");

  world.host.Press(control::PromptChoice::kOnce);
  Check(ReplyCode(callers[0]->Reply()).empty(), "the first runs");
  Check(Until([&] { return world.host.prompt.has_value(); }) && world.host.shown == 2, "then the next is asked about");
  // A connection that goes takes its prompt with it, and the next comes.
  callers[1].reset();
  Check(Until([&] { return world.host.withdrawn == 1 && world.host.shown == 3 && world.host.prompt.has_value(); }), "a closed connection's prompt goes");
  Check(Has(Read(world.LogFile()), "\"code\":\"closed\""), "and the log says so");
  world.host.Press(control::PromptChoice::kNotNow);
  for (size_t i = 2; i < callers.size(); ++i) {
    const std::optional<control::Reply> reply = callers[i]->Reply();
    Check(ReplyCode(reply) == "grant_required" && ReplyPrompt(reply) == "denied", "Not now answers all that asked for the same");
  }
  Check(!world.host.prompt && world.host.ran.size() == 1, "and nothing else ran");
  world.clock.Advance(base::Milliseconds(control::kRefusalRestMs));

  // A client that ends its side while it is held has given up.
  Raw leaving(world.SocketFile());
  Check(!leaving.Greet(world.Token()).empty() && leaving.Write(RunLine("l", "url.copy_clean")) && Held(leaving), "held");
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked");
  leaving.EndWriting();
  Check(leaving.Closed() && Until([&] { return !world.host.prompt; }), "the connection closes and the prompt goes");

  // A client that will not wait is told the prompt is shown; the prompt stays with the connection.
  Raw quick(world.SocketFile());
  Check(!quick.Greet(world.Token()).empty() && quick.Write(RunLine("w", "url.copy_clean", /*wait=*/false)), "asks without waiting");
  const std::optional<control::Reply> shown = quick.Reply();
  Check(ReplyCode(shown) == "grant_required" && ReplyPrompt(shown) == "shown", "told at once");
  Check(Until([&] { return world.host.prompt.has_value(); }), "the prompt is up");
  world.host.Press(control::PromptChoice::kOnce);
  Settle();
  Check(quick.Write(RunLine("w2", "url.copy_clean")) && ReplyCode(quick.Reply()).empty(), "once allowed, the connection's next request runs");

  // Behind another, it is told that its question waits, which then comes in its turn.
  {
    Raw ahead(world.SocketFile());
    Raw behind(world.SocketFile());
    Check(!ahead.Greet(world.Token()).empty() && ahead.Write(RunLine("a", "url.copy_clean")) && Held(ahead), "one ahead");
    Check(Until([&] { return world.host.prompt.has_value(); }), "its prompt is up");
    Check(!behind.Greet(world.Token()).empty() && behind.Write(RunLine("b", "url.copy_clean", /*wait=*/false)), "one behind that will not wait");
    const std::optional<control::Reply> queued = behind.Reply();
    Check(ReplyCode(queued) == "grant_required" && ReplyPrompt(queued) == "queued", "told that it is queued: " + ReplyPrompt(queued));
    const int shown_before = world.host.shown;
    world.host.Press(control::PromptChoice::kOnce);
    Check(ReplyCode(ahead.Reply()).empty() && Until([&] { return world.host.shown == shown_before + 1 && world.host.prompt.has_value(); }), "then its turn");
    world.host.Press(control::PromptChoice::kOnce);
    Settle();
    Check(behind.Write(RunLine("b2", "url.copy_clean")) && ReplyCode(behind.Reply()).empty(), "and once allowed its next request runs");
  }

  // A picker that opens while one question is on screen: an allow given after that does not run the command, and the question behind it is not shown over the
  // picker. Both are answered busy, neither runs, and no second prompt appears.
  {
    Raw ahead(world.SocketFile());
    Raw behind(world.SocketFile());
    Check(!ahead.Greet(world.Token()).empty() && ahead.Write(RunLine("a", "url.copy_clean")) && Held(ahead), "one ahead");
    Check(Until([&] { return world.host.prompt.has_value(); }), "its prompt is up");
    Check(!behind.Greet(world.Token()).empty() && behind.Write(RunLine("b", "url.copy_clean")) && Held(behind), "one behind that waits");
    const size_t ran_before_picker = world.host.ran.size();
    world.host.split_picker = true;
    const int shown_before = world.host.shown;
    world.host.Press(control::PromptChoice::kOnce);
    Check(ReplyCode(ahead.Reply()) == "busy", "an allow given after a picker opened is busy");
    Check(ReplyCode(behind.Reply()) == "busy", "the one behind is busy too, and is not asked");
    Check(world.host.ran.size() == ran_before_picker && world.host.shown == shown_before && !world.host.prompt, "neither ran, and no second prompt is shown over the picker");
    world.host.split_picker = false;
  }

  // A window with a dialog or a sheet of its own: the prompt waits for it to close.
  {
    world.host.busy = true;
    const int shown_before = world.host.shown;
    const std::shared_ptr<Asking> behind_a_dialog = Ask(world, "url.copy_clean");
    Check(Until([&] { return behind_a_dialog->held->load() && world.host.busy_asks >= 3; }), "the window is looked at again and again");
    Check(!world.host.prompt && world.host.shown == shown_before && !behind_a_dialog->result, "not behind another dialog, and the request waits");
    world.host.busy = false;
    Check(Until([&] { return world.host.prompt.has_value(); }) && world.host.shown == shown_before + 1, "shown once the dialog has closed");
    world.host.Press(control::PromptChoice::kNotNow);
    Check(behind_a_dialog->Outcome() == "grant_required", "answered");
    world.clock.Advance(base::Milliseconds(control::kRefusalRestMs));
  }

  // No window to ask in: none is opened, and nobody waits.
  world.host.can_ask = false;
  const int before = world.host.shown;
  const cli::CallResult nowhere = Call(world, "commands.run", RunArgs("url.copy_clean"));
  Check(Code(nowhere) == "grant_required" && nowhere.error->prompt == "blocked" && Has(nowhere.error->message, "no normal window") &&
            world.host.shown == before,
        "no window: " + Code(nowhere));
  world.host.can_ask = true;

  // Stop all takes away a question that is about no session too, a command's: what waits for an answer is emptied, and the prompt on screen goes.
  {
    const std::shared_ptr<Asking> stopped = AskAndWait(world);
    world.service->StopAllScripts();
    Check(!world.host.prompt && !world.service->grants().gate().Front(), "Stop all takes away a command's question at once");
    stopped->Outcome();
  }

  // The channel closing takes the prompt with it.
  const std::shared_ptr<Asking> cut = AskAndWait(world);
  world.Switch(false);
  Check(cut->Outcome() == "connection_lost" && !world.host.prompt && world.service->grants().gate().Granted().empty(), "the channel off: no prompt, no grant");

  // Nobody answers.
  World slow;
  slow.hold = base::Milliseconds(300);
  Check(slow.Listen(), "listening");
  const std::shared_ptr<Asking> waited = AskAndWait(slow);
  Check(waited->Outcome() == "grant_required" && waited->Prompt() == "timed_out", "timed out: " + waited->Prompt());
  Check(Until([&] { return !slow.host.prompt; }) && slow.host.ran.empty(), "the prompt goes and nothing ran");
  Check(Has(Read(slow.LogFile()), "\"code\":\"timed_out\""), "the log says so");
  const std::shared_ptr<Asking> once_more = AskAndWait(slow);
  Check(slow.host.shown == 2, "a time out is no refusal");
  Check(once_more->Outcome() == "grant_required", "it times out too");

  // A client that will not wait keeps the prompt no longer than one that does, though its connection stays.
  Raw staying(slow.SocketFile());
  Check(!staying.Greet(slow.Token()).empty() && staying.Write(RunLine("s", "url.copy_clean", /*wait=*/false)), "asks without waiting");
  Check(ReplyPrompt(staying.Reply()) == "shown", "shown");
  Check(Until([&] { return slow.host.shown == 3 && !slow.host.prompt; }), "the prompt goes with its time, the connection still open");

  // Nor is one that never gets to be shown kept longer.
  World covered;
  covered.hold = base::Milliseconds(300);
  covered.host.busy = true;
  Check(covered.Listen(), "listening");
  const std::shared_ptr<Asking> never_shown = Ask(covered, "url.copy_clean");
  Check(never_shown->Outcome() == "grant_required" && never_shown->Prompt() == "timed_out" && covered.host.shown == 0, "timed out behind a dialog");
}

// A database in the shape a sealed store has, which brings its own data key, sealed by the system: a file is never taken as the holder of its key.
void SealedDatabase(const base::FilePath& file, const scoped_refptr<os_crypt_async::Encryptor>& encryptor, const std::string& text) {
  base::DeleteFile(file);
  {
    crescent::SyncSqliteStore store;
    Check(store.Open(file), "a store");
    crescent::sync::providers::OpenSslCrypto crypto;
    crescent::SyncSealedStore sealed(store.table(), crypto.table(), encryptor, {"grants"});
    const crescent_store* table = sealed.table();
    const base::span<const uint8_t> key = base::byte_span_from_cstring("table");
    const base::span<const uint8_t> value = base::as_byte_span(text);
    Check(table->begin(table->user) == 0 && table->put(table->user, "grants", key.data(), key.size(), value.data(), value.size()) == 0 &&
              table->commit(table->user) == 0,
          "sealed");
    Check(store.TruncateLog(), "written through");
  }
  Check(chmod(file.value().c_str(), 0600) == 0, "0600");
}

control::GrantsKey KeyOf(uint8_t byte, uint64_t generation) {
  control::GrantsKey key;
  key.key.fill(byte);
  key.generation = generation;
  return key;
}

// The file a browser that keeps `key` writes for the data folder `data`.
std::string SealedFile(const control::GrantsKey& key, const base::FilePath& data, const std::string& table) {
  crescent::sync::providers::OpenSslCrypto crypto;
  const std::optional<std::string> file = control::SealGrantsFile(*crypto.table(), key, data.value(), table);
  Check(file.has_value(), "sealed");
  return file.value_or(std::string());
}

// What a program of the person's could put there.
void Plant(const base::FilePath& file, const std::string& bytes) {
  base::DeleteFile(file);
  Check(base::WriteFile(file, bytes) && chmod(file.value().c_str(), 0600) == 0, "written");
}

void TheGrantsFile() {
  const std::string table = R"({"v":1,"grants":[{"actor":"script:cli","cap":"commands.all","since":"2026-12-19T10:00:00Z"}]})";
  const std::string with_a_site =
      R"({"v":1,"grants":[{"actor":"script:cli","cap":"commands.all","since":""},{"actor":"script:cli","cap":"page.act:https://github.com","profile":"Default","since":""}]})";
  World world;
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }) && world.service->grants().FileNote().empty(), "no file: nothing to say");
  const auto nothing_held = [&world](const std::string& what, std::string_view why = "could not be read") {
    const std::string note = world.service->grants().FileNote();
    Check(world.service->grants().gate().Granted().empty(), what + ": nothing is granted");
    Check(Has(note, why), what + ": Settings is told: " + note);
  };
  const auto granted = [&world](const std::string& what) {
    Check(world.service->grants().gate().Granted().size() == 1 && world.service->grants().FileNote().empty(),
          what + ": read: " + world.service->grants().FileNote());
  };

  const control::GrantsKey ours = KeyOf('k', 3);
  world.keys->Keep(ours);
  const std::string good = SealedFile(ours, world.data, table);
  Plant(world.GrantsFile(), good);
  world.Restart();
  granted("a file of this key");

  // Forged, changed or moved.
  for (const size_t at : {size_t{0}, size_t{15}, size_t{20}, good.size() - 1}) {
    std::string altered = good;
    altered[at] ^= 0x01;
    Plant(world.GrantsFile(), altered);
    world.Restart();
    nothing_held("one changed byte at " + base::NumberToString(at));
  }
  Plant(world.GrantsFile(), table);
  world.Restart();
  nothing_held("a plain table that a program wrote");
  SealedDatabase(world.GrantsFile(), os_crypt_async::GetTestEncryptorForTesting(), table);
  world.Restart();
  nothing_held("a database whose key the system sealed");
  Plant(world.GrantsFile(), SealedFile(KeyOf('p', 3), world.data, table));
  world.Restart();
  nothing_held("a key of the program's own choosing");
  Plant(world.GrantsFile(), SealedFile(ours, world.root.Append("other-data"), table));
  world.Restart();
  nothing_held("another data folder's file");
  Plant(world.GrantsFile(), SealedFile(ours, world.data, with_a_site));
  world.Restart();
  nothing_held("a table that holds a site");
  Plant(world.GrantsFile(), SealedFile(KeyOf('k', 2), world.data, table));
  world.Restart();
  nothing_held("an older copy", "earlier copy");
  world.keys->Keep(std::nullopt);
  Plant(world.GrantsFile(), SealedFile(KeyOf('p', 0), world.data, table));
  world.Restart();
  nothing_held("a file where the system keeps no key");

  // What is no file of the person's own is not opened, and nothing waits on it.
  world.keys->Keep(ours);
  const base::FilePath elsewhere = world.root.Append("elsewhere");
  Plant(elsewhere, good);
  base::DeleteFile(world.GrantsFile());
  Check(symlink(elsewhere.value().c_str(), world.GrantsFile().value().c_str()) == 0, "a link");
  world.Restart();
  nothing_held("a link to a good file");
  base::DeleteFile(world.GrantsFile());
  Check(link(elsewhere.value().c_str(), world.GrantsFile().value().c_str()) == 0, "a second name");
  world.Restart();
  nothing_held("a file with two names");
  base::DeleteFile(world.GrantsFile());
  Check(mkfifo(world.GrantsFile().value().c_str(), 0600) == 0, "a pipe");
  world.Restart();
  nothing_held("a pipe");
  base::DeleteFile(world.GrantsFile());

  // The system has each number before the file does, so a file numbered beyond it is none of Crescent's.
  Plant(world.GrantsFile(), SealedFile(KeyOf('k', 7), world.data, table));
  world.Restart();
  nothing_held("a file numbered beyond the system's");

  // A copy taken before the person removed a grant does not bring it back.
  Plant(world.GrantsFile(), good);
  world.Restart();
  granted("the file of this key again");
  const std::string before_removal = Read(world.GrantsFile());
  Check(world.service->grants().Remove(Person(), "script:cli", "commands.all", ""), "removed");
  Check(Until([&] { return world.keys->generation() == 4 && Exists(world.GrantsFile()) && Read(world.GrantsFile()) != before_removal; }),
        "the removal is numbered and written");
  Plant(world.GrantsFile(), before_removal);
  world.Restart();
  nothing_held("the copy from before the removal", "earlier copy");

  // Asked again, and "Always allow" writes a new file that reads.
  const std::shared_ptr<Asking> asked = AskAndWait(world);
  world.host.Press(control::PromptChoice::kAlways);
  Check(asked->Outcome().empty(), "allowed");
  Check(Until([&] { return world.service->grants().FileNote().empty() && world.keys->generation() == 5; }), "the new file is written");
  world.Restart();
  granted("the new file");

  // Without the key nothing is used, and nothing is written over.
  const std::string kept = Read(world.GrantsFile());
  world.keys->SetLocked(true);
  world.Restart();
  nothing_held("locked", "locked");
  const std::shared_ptr<Asking> locked = AskAndWait(world);
  world.host.Press(control::PromptChoice::kAlways);
  Check(locked->Outcome().empty(), "allowed for this launch");
  Settle();
  Check(Read(world.GrantsFile()) == kept, "the file is left as it was");
  world.keys->SetLocked(false);
  world.Restart();
  granted("with the key again");

  // A key that comes back before the next change: what the file holds is kept beside the change.
  world.keys->SetLocked(true);
  world.Restart();
  world.keys->SetLocked(false);
  Check(Until([&] { return world.service->grants().loaded(); }), "loaded");
  Check(world.service->grants().AllowRefused(Person(), "script:cli", "tabs.close", ""), "the person allows another");
  Check(Until([&] { return world.service->grants().FileNote().empty() && world.service->grants().gate().stored().grants().size() == 2; }),
        "both are held: " + world.service->grants().FileNote());
  Check(Until([&] { return world.keys->generation() == 6; }), "and written");

  // A system that will not keep a new key: nothing is sealed with one it does not have.
  World refusing;
  refusing.keys->RefuseWrites();
  Check(refusing.Listen(), "listening");
  const std::shared_ptr<Asking> unsaved = AskAndWait(refusing);
  refusing.host.Press(control::PromptChoice::kAlways);
  Check(unsaved->Outcome().empty(), "allowed for this launch");
  Check(Until([&] { return Has(refusing.service->grants().FileNote(), "could not be saved"); }) && !Exists(refusing.GrantsFile()), "said, and no file");

  // The number cannot be kept: the file that the system's number still fits goes, so that what was removed cannot come back.
  for (const bool keychain_locked : {false, true}) {
    const std::string what = keychain_locked ? "locked at a write" : "a number that is not kept";
    World failing;
    Check(failing.Listen(), "listening");
    failing.keys->Keep(ours);
    Plant(failing.GrantsFile(), SealedFile(ours, failing.data, table));
    failing.Restart();
    const std::string before = Read(failing.GrantsFile());
    Check(failing.service->grants().gate().Granted().size() == 1, what + ": read");
    if (keychain_locked) {
      failing.keys->SetLocked(true);
    } else {
      failing.keys->RefuseWrites();
    }
    Check(failing.service->grants().Remove(Person(), "script:cli", "commands.all", ""), what + ": removed");
    if (keychain_locked) {
      Check(Until([&] { return !Exists(failing.GrantsFile()) && failing.keys->watching(); }), what + ": the file is gone, and an unlock is waited for");
      Check(Has(failing.service->grants().FileNote(), "not saved yet"), what + ": Settings says so: " + failing.service->grants().FileNote());
      Settle();
      Check(failing.keys->forgets() == 0 && failing.keys->kept().has_value(), what + ": nothing more is asked of the keychain");
      failing.keys->Unlock();
      Check(Until([&] { return Exists(failing.GrantsFile()) && failing.service->grants().FileNote().empty() && failing.keys->generation() == 4; }),
            what + ": saved once it is unlocked: " + failing.service->grants().FileNote());
      Check(!failing.keys->watching(), what + ": and nothing more is waited for");
      Plant(failing.GrantsFile(), before);
      failing.Restart();
      Check(failing.service->grants().gate().Granted().empty() && Has(failing.service->grants().FileNote(), "earlier copy"),
            what + ": the copy a program kept is refused: " + failing.service->grants().FileNote());
    } else {
      Check(Until([&] { return !Exists(failing.GrantsFile()) && Has(failing.service->grants().FileNote(), "could not be saved"); }),
            what + ": the file is gone and Settings says so: " + failing.service->grants().FileNote());
      failing.keys->RefuseWrites(false);
      Plant(failing.GrantsFile(), before);
      failing.Restart();
      Check(!failing.keys->kept() && failing.service->grants().gate().Granted().empty(), what + ": the key is gone, and an old copy opens nowhere");
    }
  }

  // Linux, where the system keeps no key: plain, 0600, and Settings says that a program could edit it.
  World plain;
  plain.plain_grants = true;
  Check(plain.Listen(), "listening");
  const std::shared_ptr<Asking> once = AskAndWait(plain);
  plain.host.Press(control::PromptChoice::kAlways);
  Check(once->Outcome().empty(), "allowed");
  Check(Until([&] { return Has(Read(plain.GrantsFile()), "commands.all"); }) && ModeOf(plain.GrantsFile()) == 0600, "a plain file, 0600");
  plain.Restart();
  Check(plain.service->grants().gate().Granted().size() == 1 && Has(plain.service->grants().FileNote(), "any program you run could edit it"), "read, and said");
}

// A save that the system does not answer is finished later, and until then what was removed is not in the saved file.
void TheSaveThatWaits() {
  const std::string table = R"({"v":1,"grants":[{"actor":"script:cli","cap":"commands.all","since":""}]})";
  const control::GrantsKey ours = KeyOf('k', 3);
  const auto with_the_grant = [&](World& world) {
    Check(world.Listen(), "listening");
    world.keys->Keep(ours);
    Plant(world.GrantsFile(), SealedFile(ours, world.data, table));
    world.Restart();
    Check(world.service->grants().gate().Granted().size() == 1, "read");
  };
  const auto take_away = [](World& world, const std::string& capability = "commands.all") {
    Check(world.service->grants().Remove(Person(), "script:cli", capability, ""), "removed");
  };
  const auto allow = [](World& world, const std::string& capability) {
    Check(world.service->grants().AllowRefused(Person(), "script:cli", capability, ""), "one more allowed");
  };
  const auto note = [](World& world) { return world.service->grants().FileNote(); };
  // The file has been written anew, and nothing is left to say.
  const auto saved = [&note](World& world, const std::string& before) {
    return Exists(world.GrantsFile()) && Read(world.GrantsFile()) != before && note(world).empty();
  };

  {
    // No notice of the unlock: found by looking.
    World world;
    world.retry_every = base::Milliseconds(50);
    with_the_grant(world);
    world.keys->SetLocked(true);
    take_away(world);
    Check(Until([&] { return world.keys->watching() && world.keys->looks() > 2; }), "it looks again and again whether the keychain is unlocked");
    Check(Has(note(world), "Unlock your login keychain and Crescent saves it") && Has(note(world), "What you removed stays removed") &&
              Has(note(world), "has to be allowed again"),
          "a removal that waits for the keychain: " + note(world));
    world.keys->SetLocked(false);
    Check(Until([&] { return saved(world, "") && world.keys->generation() == 4; }), "found unlocked, it saves: " + note(world));
  }
  {
    // Locked when it failed, and unlocked before the first look.
    World world;
    world.retry_every = base::Seconds(2);
    with_the_grant(world);
    world.keys->SetLocked(true);
    take_away(world);
    Check(Until([&] { return world.keys->watching(); }), "waits");
    world.keys->SetLocked(false);
    Check(Until([&] { return saved(world, "") && world.keys->generation() == 4; }), "the first look that finds it unlocked saves: " + note(world));
  }
  {
    // A change that only adds leaves the saved file, which the number still fits.
    World world;
    with_the_grant(world);
    const std::string before = Read(world.GrantsFile());
    world.keys->SetLocked(true);
    allow(world, "tabs.close");
    Check(Until([&] { return world.keys->watching(); }), "waits");
    Check(Read(world.GrantsFile()) == before && Has(note(world), "not saved yet") && Has(note(world), "you are asked for it again") &&
              !Has(note(world), "stays removed"),
          "the saved file stays: " + note(world));
    world.keys->Unlock();
    Check(Until([&] { return saved(world, before) && world.keys->generation() == 4; }), "then both are saved: " + note(world));
    world.Restart();
    Check(world.service->grants().gate().Granted().size() == 2, "and read");
  }
  {
    // Said no while the keychain is unlocked: not asked again each time it looks.
    World world;
    world.retry_every = base::Milliseconds(50);
    with_the_grant(world);
    world.keys->Deny(true);
    const int reads = world.keys->reads();
    take_away(world);
    Check(Until([&] { return world.keys->looks() > 3; }), "it has looked a few times");
    Check(world.keys->reads() == reads + 1 && !Exists(world.GrantsFile()), "and asked once: " + base::NumberToString(world.keys->reads() - reads));
    Check(Has(note(world), "saved with your next change") && !Has(note(world), "Unlock your login keychain"), "said as a refusal: " + note(world));
    world.keys->SetLocked(true);
    Check(Until([&] { return Has(note(world), "Unlock your login keychain"); }), "locked since, it says to unlock: " + note(world));
  }
  for (const bool locks : {false, true}) {
    // No answer at the write, after the key was given: which kind of wait it is comes from how the keychain was left.
    World world;
    with_the_grant(world);
    world.keys->StopWrite(locks);
    allow(world, "tabs.close");
    Check(Until([&] { return world.keys->watching(); }), "waits");
    Check(Has(note(world), locks ? "Unlock your login keychain" : "saved with your next change"),
          std::string(locks ? "locked at the write, it says to unlock: " : "refused at the write, it says so: ") + note(world));
  }
  {
    // An unlock during a save that fails all the same earns no second question.
    World world;
    world.retry_every = base::Milliseconds(50);
    with_the_grant(world);
    world.keys->SetLocked(true);
    allow(world, "tabs.close");
    Check(Until([&] { return world.keys->watching(); }), "waits");
    world.keys->HoldUp();
    world.keys->Deny(true);
    allow(world, "organize");
    Settle();
    Check(note(world).empty(), "a save under way says nothing: " + note(world));
    const int reads = world.keys->reads();
    world.keys->Unlock();
    Settle();
    world.keys->Answer();
    Check(Until([&] { return Has(note(world), "saved with your next change"); }), "refused: " + note(world));
    Settle();
    Check(world.keys->reads() == reads + 1, "and not asked again: " + base::NumberToString(world.keys->reads() - reads));
  }
  {
    // The system never answers, and the browser quits: what was removed does not come back.
    World world;
    with_the_grant(world);
    world.keys->HoldUp();
    take_away(world);
    Check(Until([&] { return !Exists(world.GrantsFile()); }), "the saved file goes before the key is asked for");
    world.Restart();
    Check(world.service->grants().gate().Granted().empty(), "nothing at the next start");
    world.keys->Answer();
  }
  {
    // Removed while another save waits for the person.
    World world;
    with_the_grant(world);
    const std::string before = Read(world.GrantsFile());
    world.keys->HoldUp();
    allow(world, "tabs.close");
    Settle();
    Check(Exists(world.GrantsFile()), "an addition waits with the file in place");
    take_away(world);
    Check(Until([&] { return !Exists(world.GrantsFile()); }), "a removal does not wait for it");
    world.keys->Answer();
    Check(Until([&] { return saved(world, before); }), "then saved");
    world.Restart();
    const std::vector<control::GrantGate::Held> held = world.service->grants().gate().Granted();
    Check(held.size() == 1 && held[0].capability == "tabs.close", "as the person left it");
  }
  {
    // The saved list was never read, since the keychain was locked at the start: a removal takes all of it.
    World world;
    with_the_grant(world);
    world.keys->SetLocked(true);
    world.Restart();
    allow(world, "tabs.close");
    Check(Until([&] { return world.keys->watching(); }), "waits");
    take_away(world, "tabs.close");
    Check(Until([&] { return !Exists(world.GrantsFile()) && Has(note(world), "was never read"); }), "Settings says the unread list went: " + note(world));
    world.keys->Unlock();
    Check(Until([&] { return Exists(world.GrantsFile()) && !Has(note(world), "not saved yet") && Has(note(world), "was never read"); }),
          "and still says so once saved: " + note(world));
    world.Restart();
    Check(world.service->grants().gate().Granted().empty(), "none of it is left");
  }
  {
    // A removal while the unread file is being read: what the read gives is not taken. The reads are held by a runner this test runs.
    World world;
    Check(world.Listen(), "listening");
    world.service.reset();
    Settle();
    base::CreateDirectory(world.Folder());
    world.keys->Keep(ours);
    Plant(world.GrantsFile(), SealedFile(ours, world.data, table));
    world.keys->SetLocked(true);
    const auto files = base::MakeRefCounted<base::TestSimpleTaskRunner>();
    crescent::ControlGrants grants(world.Folder(), world.Store(), files);
    grants.Load();
    files->RunUntilIdle();
    Check(Until([&] { return grants.loaded(); }) && grants.gate().Granted().empty(), "not read: the keychain is locked");
    Check(grants.AllowRefused(Person(), "script:cli", "commands.all", ""), "allowed again");
    Check(Until([&] { return world.keys->watching(); }), "waits");
    world.keys->SetLocked(false);
    Check(grants.AllowRefused(Person(), "script:cli", "tabs.close", ""), "one more");
    Check(Until([&] { return files->HasPendingTask(); }), "the file is to be read before it is written over");
    Check(grants.Remove(Person(), "script:cli", "commands.all", ""), "removed meanwhile");
    Check(Until([&] {
            files->RunUntilIdle();
            return Exists(world.GrantsFile()) && grants.FileNote().find("not saved") == std::string::npos && world.keys->generation() == 4;
          }),
          "saved");
    Settle();
    files->RunUntilIdle();
    const std::vector<control::GrantGate::Held> held = grants.gate().Granted();
    Check(held.size() == 1 && held[0].capability == "tabs.close", "what was removed stays removed: " + base::NumberToString(held.size()));
  }
}

// The system's item is looked at before its value is asked for, and only this copy's own is read.
void TheSystemItem() {
  const std::string table = R"({"v":1,"grants":[{"actor":"script:cli","cap":"commands.all","since":""}]})";
  const control::GrantsKey theirs = KeyOf('p', 3);
  // What another program can leave under the name Crescent looks for.
  control::ItemAccess replaced = OurAccess();  // its value replaced: Crescent's access list, the other program's partition
  replaced.partitions = std::vector<std::string>{"cdhash:bb22"};
  control::ItemAccess planted = OurAccess();  // its own item, readable by every program
  planted.partitions = std::vector<std::string>{"apple-tool:"};
  planted.entries[1].programs.reset();
  control::ItemAccess open_to_all = OurAccess();
  open_to_all.entries[1].programs.reset();
  control::ItemAccess two_programs = OurAccess();
  two_programs.entries[1].programs->push_back("identifier \"com.apple.security\" and anchor apple");
  control::ItemAccess two_partitions = OurAccess();
  two_partitions.partitions->push_back("apple:");
  control::ItemAccess no_partition = OurAccess();
  no_partition.partitions.reset();

  World world;
  world.item = base::MakeRefCounted<SystemItem>();
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "loaded");
  for (const auto& [what, access] : std::initializer_list<std::pair<const char*, control::ItemAccess>>{{"a replaced value", replaced},
                                                                                                     {"a planted item", planted},
                                                                                                     {"an item every program reads", open_to_all},
                                                                                                     {"a second trusted program", two_programs},
                                                                                                     {"a second partition", two_partitions},
                                                                                                     {"no partition list", no_partition}}) {
    world.item->Plant(control::SerializeGrantsKey(theirs), access);
    Plant(world.GrantsFile(), SealedFile(theirs, world.data, table));
    world.Restart();
    Check(world.service->grants().gate().Granted().empty(), std::string(what) + ": nothing is granted");
    Check(Has(world.service->grants().FileNote(), "not one this Crescent made"), std::string(what) + ": Settings is told: " + world.service->grants().FileNote());
    Check(world.item->Now().values == 0 && world.item->Now().deletes == 0, std::string(what) + ": its value was not asked for, and it stays for now");
  }

  // The next change the person makes drops it and keeps a new key in an item of this copy's.
  const std::shared_ptr<Asking> asked = AskAndWait(world);
  world.host.Press(control::PromptChoice::kAlways);
  Check(asked->Outcome().empty(), "allowed");
  Check(Until([&] { return world.service->grants().FileNote().empty() && Exists(world.GrantsFile()) && world.item->Now().adds == 1; }), "written anew");
  const SystemItem::State made = world.item->Now();
  const std::optional<control::GrantsKey> key = control::ParseGrantsKey(made.value.value_or(std::string()));
  Check(made.deletes == 1 && key && key->key != theirs.key, "their item is gone, and the key is a new one");
  world.Restart();
  Check(world.service->grants().gate().Granted().size() == 1 && world.service->grants().FileNote().empty(), "and it reads: " + world.service->grants().FileNote());

  // Replaced while the browser runs: the next write finds it, and takes another new key.
  const std::optional<std::string> ours_before = world.item->Now().value;
  world.item->Plant(control::SerializeGrantsKey(theirs), replaced);
  Check(world.service->grants().Remove(Person(), "script:cli", "commands.all", ""), "removed");
  Check(Until([&] { return world.item->Now().adds == 1; }), "their item is replaced again");
  const SystemItem::State again = world.item->Now();
  const std::optional<control::GrantsKey> next = control::ParseGrantsKey(again.value.value_or(std::string()));
  Check(again.deletes == 1 && again.values == 0 && next && next->key != theirs.key && again.value != ours_before, "with a new key, and theirs was never read");
}

// With --use-mock-keychain there is no key that a program could not know, so nothing is kept on disk.
void MemoryOnly() {
  const std::string table = R"({"v":1,"grants":[{"actor":"script:cli","cap":"commands.all","since":""}]})";
  World world;
  world.memory_only = true;
  Check(world.Listen(), "listening");
  Check(!world.service->grants().saves(), "Settings is told that nothing is saved");
  Plant(world.GrantsFile(), table);
  world.Restart();
  Check(world.service->grants().gate().Granted().empty() && Has(world.service->grants().FileNote(), "--use-mock-keychain"),
        "no file is read, and Settings says why: " + world.service->grants().FileNote());
  const std::shared_ptr<Asking> asked = AskAndWait(world);
  world.host.Press(control::PromptChoice::kAlways);
  Check(asked->Outcome().empty(), "allowed");
  Check(!Call(world, "commands.run", RunArgs("url.copy_clean")).error && world.host.shown == 1, "for this launch");
  Settle();
  Check(Read(world.GrantsFile()) == table, "and no file is written");
  world.Restart();
  Check(world.service->grants().gate().Granted().empty(), "gone at quit");

#if BUILDFLAG(IS_MAC)
  // The browser's own choice of store under the switch: no call reaches the Keychain.
  base::CommandLine::ForCurrentProcess()->AppendSwitch("use-mock-keychain");
  const crescent::GrantsKeyStore store = crescent::KeychainGrantsKeys(world.data.value());
  Check(store.memory_only && !store, "nothing of the Keychain under the mock keychain");
  base::CommandLine::ForCurrentProcess()->RemoveSwitch("use-mock-keychain");
#endif
}

// A request that waits for the key is kept no longer than one that waits for the person.
void KeyHeldUp() {
  const std::string table = R"({"v":1,"grants":[{"actor":"script:cli","cap":"commands.all","since":""}]})";
  World world;
  world.hold = base::Milliseconds(300);
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "loaded");
  const control::GrantsKey ours = KeyOf('k', 1);
  world.keys->Keep(ours);
  Plant(world.GrantsFile(), SealedFile(ours, world.data, table));
  world.keys->HoldUp();
  world.service.reset();
  Settle();
  Check(world.Listen() && !world.service->grants().loaded(), "started, and the system has not answered");

  Check(!Call(world, "commands.run", RunArgs("tab.new")).error, "what needs no grant runs");
  const std::shared_ptr<Asking> waits = Ask(world, "url.copy_clean");
  Check(waits->Outcome() == "grant_required" && waits->Prompt() == "timed_out" && Has(waits->result->error->message, "could not read in time"),
        "timed out: " + waits->Prompt());
  Check(Has(Read(world.LogFile()), "\"verdict\":\"not_loaded\",\"code\":\"grant_required\"") && !Has(Read(world.LogFile()), "\"verdict\":\"asked\""),
        "logged as not read, not as asked: " + Read(world.LogFile()));
  Raw quick(world.SocketFile());
  Check(!quick.Greet(world.Token()).empty() && quick.Write(RunLine("w", "url.copy_clean", /*wait=*/false)), "one that will not wait");
  const std::optional<control::Reply> answered = quick.Reply();
  Check(ReplyCode(answered) == "grant_required" && ReplyPrompt(answered) == "timed_out", "is kept no longer: " + ReplyPrompt(answered));
  Check(world.host.shown == 0 && !world.service->grants().loaded(), "nobody was asked");

  world.keys->Answer();
  Check(Until([&] { return world.service->grants().loaded(); }), "the system answers");
  Check(!Call(world, "commands.run", RunArgs("url.copy_clean")).error && world.host.shown == 0, "and what is stored is used");
}

// ---- The read verbs ----

// What the test's pages and pins would give away: none of it may be anywhere in a reply to a caller without tabs.read.
constexpr auto kPageText = std::to_array<std::string_view>({
    "https://", "alpha.example", "Alpha title", "Alpha name", "beta.example", "Beta title", "second.example", "Second title", "pin.example", "Saved title",
    "Saved pin name", "fav.example", "Fav title", "private.example", "Private title", "popup.example", "Popup title", "other.example", "Other title",
    "otherpin.example", "\"url\":", "\"title\":",
});

void NothingOfAPage(const std::string& line, const std::string& what) {
  for (const std::string_view text : kPageText) Check(!Has(line, text), what + " holds \"" + std::string(text) + "\": " + line);
}

control::TabFacts ListedTab(const std::string& id, const std::string& space, const std::string& host, const std::string& word) {
  control::TabFacts tab;
  tab.id = id;
  tab.live = "live-" + id;
  tab.space = space;
  tab.url = "https://" + host + "/inbox";
  tab.title = word + " title";
  tab.viewed_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  return tab;
}

control::PinFacts ListedPin(const std::string& id, const std::string& space, const std::string& folder, const std::string& host, const std::string& name) {
  control::PinFacts pin;
  pin.id = id;
  pin.space = space;
  pin.folder = folder;
  pin.favorite = space.empty();
  pin.url = "https://" + host + "/saved";
  pin.title = name;
  pin.name = name;
  return pin;
}

control::WindowTabs ListedWindow(const std::string& number, const std::string& dir, bool private_or_guest, bool normal, std::vector<control::TabFacts> held) {
  control::WindowTabs window;
  window.id = number;
  window.profile_dir = dir;
  window.normal = normal;
  window.private_or_guest = private_or_guest;
  window.active_space = "s-work";
  window.tabs = std::move(held);
  return window;
}

// Every window of the test, whatever Profile is asked about: what is listed is the service's to choose.
std::vector<control::WindowTabs> ListedWindows() {
  control::TabFacts alpha = ListedTab("t-alpha", "s-work", "alpha.example", "Alpha");
  alpha.name = "Alpha name";
  alpha.viewed_ms = base::Time::Now().InMillisecondsSinceUnixEpoch() - int64_t{9} * 24 * 60 * 60 * 1000;
  control::TabFacts beta = ListedTab("t-beta", "s-home", "beta.example", "Beta");
  beta.pinned = true;
  beta.folder = "f-reviews";
  return {ListedWindow("3", "Default", true, true, {ListedTab("t-private", "s-work", "private.example", "Private")}),
          ListedWindow("7", "Default", false, true, {alpha, beta}),
          ListedWindow("9", "Default", false, true, {ListedTab("t-second", "s-work", "second.example", "Second")}),
          ListedWindow("11", "Default", false, false, {ListedTab("t-popup", "s-work", "popup.example", "Popup")}),
          ListedWindow("13", "Profile 1", false, true, {ListedTab("t-other", "s-work", "other.example", "Other")})};
}

control::BrowsingFacts DefaultBrowsing() {
  control::BrowsingFacts facts;
  facts.spaces = {{"s-work", "Work", "💼", "#112233", ""}, {"s-home", "Twin", "", "", ""}, {"s-home2", "Twin", "", "", ""}};
  facts.folders = {{"f-code", "Code", "s-work", "", false}, {"f-reviews", "Reviews", "s-work", "f-code", false}};
  facts.windows = ListedWindows();
  facts.pins = {ListedPin("p-code", "s-work", "f-code", "pin.example", "Saved pin name"), ListedPin("p-fav", "", "", "fav.example", "Fav title"),
                ListedPin("p-reviews", "s-work", "f-reviews", "pin.example", "Saved title")};
  return facts;
}

control::BrowsingFacts OtherBrowsing() {
  control::BrowsingFacts facts;
  facts.spaces = {{"s-work", "Elsewhere", "", "", ""}};
  facts.windows = ListedWindows();
  facts.pins = {ListedPin("p-other", "s-work", "", "otherpin.example", "Other title")};
  return facts;
}

control::Request ListRequest(const std::string& verb, const Json& args = Json::MakeObject(), std::optional<std::string> profile = std::nullopt) {
  control::Request request;
  request.id = "1";
  request.verb = verb;
  request.args = args;
  request.profile = std::move(profile);
  return request;
}

Json Args(const std::string& key, const Json& value) {
  Json args = Json::MakeObject();
  args.Set(key, value);
  return args;
}

// The bytes of the reply to one request on a connection, or "". Each request has an id of its own, and what is read is the reply with that id: a line of
// another call (a reply that came after its check gave up) is dropped, so a check that reads the wrong thing fails by itself and does not shift every read
// after it. An event of this request (a question put to the person, which the check did not expect) fails at once, and the reply is still waited for.
std::string ReplyBytes(Raw& caller, control::Request request) {
  static int sent = 0;
  request.id = "r" + base::NumberToString(++sent);
  std::string line;
  control::Serialize(request, &line);
  if (!caller.Write(line + "\n")) return std::string();
  const base::TimeTicks until = base::TimeTicks::Now() + base::Seconds(10);
  while (base::TimeTicks::Now() < until) {
    const std::optional<std::string> next = caller.Line(until - base::TimeTicks::Now());
    if (!next) return std::string();
    control::Parsed<control::ServerLine> parsed = control::ParseServerLine(*next);
    if (!parsed) continue;
    if (parsed.value->is_event) {
      if (parsed.value->event.id == request.id) Check(false, "an event came where the reply was expected: " + *next);
    } else if (parsed.value->reply.id == request.id) {
      return *next;
    }
  }
  return std::string();
}

void TheLists() {
  World world;
  world.host.other_open = true;
  world.host.browsing = {{"Default", DefaultBrowsing()}, {"Profile 1", OtherBrowsing()}};
  Check(world.Listen(), "listening");
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  // An address a script itself opens is logged as its site.
  Json opened = Args("url", Json("https://alpha.example/inbox"));
  ReplyBytes(caller, ListRequest("tabs.open", opened));

  // Without tabs.read.
  const std::string all = ReplyBytes(caller, ListRequest("tabs.list"));
  Check(Has(all, "\"id\":\"t-alpha\",\"window\":\"7\"") && Has(all, "\"id\":\"t-beta\",\"window\":\"7\"") && Has(all, "\"id\":\"t-second\",\"window\":\"9\""),
        "two normal windows of the Profile, each with its number: " + all);
  Check(!Has(all, "t-other") && !Has(all, "\"window\":\"13\""), "nothing of the other Profile: " + all);
  Check(!Has(all, "t-private") && !Has(all, "\"window\":\"3\""), "nothing of a private window: " + all);
  Check(!Has(all, "t-popup"), "nothing of a pop-up: " + all);
  Check(Has(all, "\"redacted\":[\"url\",\"title\"]") && Has(all, "\"folderPath\":\"Code/Reviews\""), "the structure, and what is left out: " + all);
  NothingOfAPage(all, "tabs list");

  const std::string pins = ReplyBytes(caller, ListRequest("pins.list"));
  const size_t favorite = pins.find("p-fav"), code = pins.find("p-code"), reviews = pins.find("p-reviews");
  Check(favorite != std::string::npos && code != std::string::npos && reviews != std::string::npos && favorite < code && code < reviews,
        "Favorites first, then the pins in order: " + pins);
  Check(Has(pins, "\"folderPath\":\"Code\"") && Has(pins, "\"redacted\":[\"url\",\"title\"]") && !Has(pins, "p-other"), "with their folders: " + pins);
  NothingOfAPage(pins, "pins list");
  const std::string folders = ReplyBytes(caller, ListRequest("folders.list"));
  Check(Has(folders, "\"parent\":\"f-code\",\"depth\":1,\"path\":\"Code/Reviews\"") && folders.find("f-code") < folders.find("f-reviews"), "the tree: " + folders);
  NothingOfAPage(folders, "folders list");
  const std::string spaces = ReplyBytes(caller, ListRequest("spaces.list"));
  Check(Has(spaces, "\"id\":\"s-work\",\"name\":\"Work\"") && Has(spaces, "\"activeIn\":[\"7\",\"9\"]"), "the Space each window shows: " + spaces);
  NothingOfAPage(spaces, "spaces list");
  Check(world.host.settled == std::vector<bool>({true, true, true, false, false}),
        "pin changes are carried before pins and tabs are read and before an action, and for nothing else");

  const auto listed = [&caller](const std::string& verb, const Json& args) {
    const std::string line = ReplyBytes(caller, ListRequest(verb, args));
    NothingOfAPage(line, verb + " with a filter");
    return line;
  };
  std::string line = listed("tabs.list", Args("space", Json("work")));
  Check(Has(line, "t-alpha") && Has(line, "t-second") && !Has(line, "t-beta"), "--space: " + line);
  line = listed("tabs.list", Args("today", Json(true)));
  Check(Has(line, "t-alpha") && !Has(line, "t-beta"), "--today: " + line);
  line = listed("tabs.list", Args("pinned", Json(true)));
  Check(Has(line, "t-beta") && !Has(line, "t-alpha"), "--pinned: " + line);
  line = listed("tabs.list", Args("older-than", Json("7d")));
  Check(Has(line, "t-alpha") && !Has(line, "t-second") && !Has(line, "t-beta"), "--older-than: " + line);
  line = listed("tabs.list", Args("older-than", Json("a week")));
  Check(Has(line, "\"code\":\"bad_args\""), "a bad age is refused: " + line);
  line = listed("tabs.list", Args("space", Json("Twin")));
  Check(Has(line, "\"code\":\"ambiguous\"") && Has(line, "\"id\":\"s-home\"") && Has(line, "\"id\":\"s-home2\""), "two Spaces of one name: " + line);
  line = listed("pins.list", Args("folder", Json("Code/Reviews")));
  Check(Has(line, "p-reviews") && !Has(line, "p-code") && !Has(line, "p-fav"), "--folder: " + line);

  const std::string other = ReplyBytes(caller, ListRequest("tabs.list", Json::MakeObject(), "Work"));
  Check(Has(other, "t-other") && !Has(other, "t-alpha") && !Has(other, "t-second"), "--profile: the other Profile's, and none of this one's: " + other);
  NothingOfAPage(other, "tabs list of another Profile");
  line = ReplyBytes(caller, ListRequest("pins.list", Json::MakeObject(), "Work"));
  Check(Has(line, "p-other") && !Has(line, "p-code"), "its pins too: " + line);
  NothingOfAPage(line, "pins list of another Profile");
  line = ReplyBytes(caller, ListRequest("log"));
  Check(Has(line, "\"verb\":\"tabs.list\"") && Has(line, "\"verb\":\"pins.list\"") && Has(line, "\"redacted\":[\"site\"]"), "the log: " + line);
  NothingOfAPage(line, "the log");
  Check(world.host.shown == 0, "no list asks by itself");

  // Asked for with the addresses: the prompt. "Allow once" is this connection.
  std::string request;
  control::Serialize(ListRequest("tabs.list", Args("urls", Json(true))), &request);
  Check(caller.Write(request + "\n"), "tabs list with addresses");
  const std::string held = caller.Line().value_or(std::string());
  Check(Has(held, "\"event\":\"prompt_shown\"") && Has(held, "\"grant\":\"tabs.read\""), "it is held for tabs.read: " + held);
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked");
  world.host.Press(control::PromptChoice::kOnce);
  line = caller.Line().value_or(std::string());
  Check(Has(line, "https://alpha.example/inbox") && Has(line, "Alpha title") && Has(line, "\"name\":\"Alpha name\"") && !Has(line, "redacted"),
        "allowed: the addresses and titles: " + line);
  Check(!Has(line, "private.example") && !Has(line, "other.example") && !Has(line, "popup.example"), "and still only these windows: " + line);
  line = ReplyBytes(caller, ListRequest("pins.list"));
  Check(Has(line, "https://pin.example/saved") && Has(line, "Saved pin name") && world.host.shown == 1, "the same connection holds it: " + line);
  line = ReplyBytes(caller, ListRequest("log"));
  Check(Has(line, "\"site\":\"https://alpha.example\""), "and reads the log's sites: " + line);
  {
    Raw second(world.SocketFile());
    Check(!second.Greet(world.Token()).empty(), "another connection");
    NothingOfAPage(ReplyBytes(second, ListRequest("tabs.list")), "\"once\" seen from another connection");
  }

  // "Not now" refuses, and the plain list still answers.
  std::shared_ptr<Asking> asked = AskFor(world, ListRequest("pins.list", Args("urls", Json(true))));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked again for another run of the tool");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asked->Outcome() == "grant_required" && asked->result->error->grant == "tabs.read", "refused");
  cli::CallResult plain = Call(world, "tabs.list");
  Check(!plain.error && !Has(Written(plain.data), "alpha.example"), "without the addresses it is still listed");

  // Until quit: every connection, and nobody is asked again.
  world.clock.Advance(base::Milliseconds(control::kRefusalRestMs));
  asked = AskFor(world, ListRequest("tabs.list", Args("urls", Json(true))));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked");
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asked->Outcome().empty(), "allowed until quit");
  plain = Call(world, "tabs.list");
  Check(Has(Written(plain.data), "https://beta.example/inbox") && !Has(Written(plain.data), "redacted"), "a later plain list has them: " + Written(plain.data));
  plain = Call(world, "pins.list");
  Check(Has(Written(plain.data), "https://fav.example/saved") && world.host.shown == 3, "and the pins, unasked: " + Written(plain.data));
}

// A list longer than a reply may be is cut, and says so.
void ALongList() {
  World world;
  world.reply_limit = 4096;
  control::BrowsingFacts many = DefaultBrowsing();
  many.windows = {ListedWindow("7", "Default", false, true, {})};
  for (int i = 0; i < 500; ++i) many.windows[0].tabs.push_back(ListedTab("t-" + base::NumberToString(i), "s-work", "alpha.example", "Alpha"));
  world.host.browsing = {{"Default", many}};
  Check(world.Listen(), "listening");
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  const std::string line = ReplyBytes(caller, ListRequest("tabs.list"));
  const control::Parsed<control::ServerLine> parsed = control::ParseServerLine(line);
  Check(parsed.value && parsed.value->reply.ok && line.size() <= 4096, "a reply under the limit that can be read: " + base::NumberToString(line.size()));
  if (!parsed.value || !parsed.value->reply.ok) return;
  const Json* kept = Member(parsed.value->reply.data, "tabs");
  const Json* omitted = Member(parsed.value->reply.data, "omitted");
  Check(Truth(parsed.value->reply.data, "truncated") && kept && omitted && !kept->items().empty() && kept->items().size() + static_cast<size_t>(omitted->as_int()) == 500,
        "it says how many are left out: " + line.substr(0, 200));
}

// A Live Folder still called what its feed's title was: that is a page's text. The browser says which folder it is; a renamed one is not said to be.
void ANameFromAFeed() {
  World world;
  control::BrowsingFacts facts = DefaultBrowsing();
  facts.folders[0].name = "Gazette of Alpha";
  facts.folders[0].name_from_page = true;
  facts.folders.push_back({"f-renamed", "Mine", "s-work", "", false});
  world.host.browsing = {{"Default", facts}};
  Check(world.Listen(), "listening");
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  for (const char* verb : {"folders.list", "pins.list", "tabs.list"}) {
    const std::string line = ReplyBytes(caller, ListRequest(verb));
    Check(!Has(line, "Gazette") && Has(line, "Live Folder/Reviews") && Has(line, "\"folderName\"]"), std::string(verb) + " without the feed's title: " + line);
  }
  std::string line = ReplyBytes(caller, ListRequest("folders.list"));
  Check(Has(line, "\"name\":\"Mine\""), "a renamed one shows the person's name: " + line);
  line = ReplyBytes(caller, ListRequest("pins.list", Args("folder", Json("Gazette of Alpha"))));
  Check(Has(line, "\"code\":\"not_found\""), "it is not found by the hidden title: " + line);

  std::shared_ptr<Asking> asked = AskFor(world, ListRequest("pins.list", Args("urls", Json(true))));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked");
  world.host.Press(control::PromptChoice::kAlways);
  Check(asked->Outcome().empty(), "allowed always");
  line = ReplyBytes(caller, ListRequest("folders.list"));
  Check(Has(line, "\"path\":\"Gazette of Alpha/Reviews\"") && Has(line, "\"name\":\"Mine\"") && !Has(line, "redacted"), "with the grant it is told: " + line);
  line = ReplyBytes(caller, ListRequest("pins.list", Args("folder", Json("Gazette of Alpha"))));
  Check(Has(line, "p-code") && Has(line, "p-reviews"), "and found: " + line);

  // After a restart, a list of folders too waits to learn what is allowed.
  Check(Until([&] { return world.keys->kept().has_value() && Exists(world.GrantsFile()); }), "saved");
  Settle();
  world.keys->HoldUp();
  world.service.reset();
  Settle();
  Check(world.Listen() && !world.service->grants().loaded(), "started, and the system has not answered");
  {
    Raw again(world.SocketFile());
    std::string request;
    control::Serialize(ListRequest("folders.list"), &request);
    Check(!again.Greet(world.Token()).empty() && again.Write(request + "\n"), "folders list");
    Check(!again.Line(base::Milliseconds(500)).has_value(), "folders list waits to learn what is allowed");
    world.keys->Answer();
    line = again.Line().value_or(std::string());
    Check(Has(line, "Gazette of Alpha"), "and then has the name: " + line);
  }
}

// What the person allowed "always" is read before a list answers, and a list still answers when the system never gives the key.
void ListsAndTheStoredGrant() {
  World world;
  world.host.browsing = {{"Default", DefaultBrowsing()}};
  Check(world.Listen(), "listening");
  std::shared_ptr<Asking> asked = AskFor(world, ListRequest("tabs.list", Args("urls", Json(true))));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked");
  world.host.Press(control::PromptChoice::kAlways);
  Check(asked->Outcome().empty(), "allowed always");
  Check(Until([&] { return world.keys->kept().has_value() && Exists(world.GrantsFile()); }), "saved");
  Settle();

  world.keys->HoldUp();
  world.service.reset();
  Settle();
  Check(world.Listen() && !world.service->grants().loaded(), "started, and the system has not answered");
  {
    Raw caller(world.SocketFile());
    std::string request;
    control::Serialize(ListRequest("tabs.list"), &request);
    Check(!caller.Greet(world.Token()).empty() && caller.Write(request + "\n"), "a plain list");
    Check(!caller.Line(base::Milliseconds(500)).has_value(), "waits to learn what is allowed");
    world.keys->Answer();
    const std::string line = caller.Line().value_or(std::string());
    Check(Has(line, "https://alpha.example/inbox"), "and then has the addresses: " + line);
  }

  // So does a new pin, whose reply holds its address for a caller with tabs.read.
  world.keys->HoldUp();
  world.service.reset();
  Settle();
  Check(world.Listen() && !world.service->grants().loaded(), "started with no answer from the system yet");
  {
    Raw caller(world.SocketFile());
    std::string request;
    control::Serialize(ListRequest("pins.add", Args("url", Json("https://alpha.example/inbox"))), &request);
    Check(!caller.Greet(world.Token()).empty() && caller.Write(request + "\n"), "a pin added at once");
    Check(!caller.Line(base::Milliseconds(500)).has_value(), "waits too");
    world.keys->Answer();
    const std::string line = caller.Line().value_or(std::string());
    Check(Has(line, "\"url\":\"https://alpha.example/inbox\""), "and then holds the address: " + line);
  }

  world.hold = base::Milliseconds(300);
  world.keys->HoldUp();
  world.service.reset();
  Settle();
  Check(world.Listen(), "started again");
  const cli::CallResult plain = Call(world, "tabs.list");
  Check(!plain.error && Has(Written(plain.data), "t-alpha") && !Has(Written(plain.data), "alpha.example") && world.host.shown == 1,
        "with no key the list still answers, without the addresses: " + Code(plain) + " " + Written(plain.data));
  world.keys->Answer();

  // However long a caller is held for a person, a list waits five seconds for the key and no longer.
  world.hold = base::Seconds(30);
  world.keys->HoldUp();
  world.service.reset();
  Settle();
  Check(world.Listen() && !world.service->grants().loaded(), "started once more");
  {
    Raw caller(world.SocketFile());
    std::string request;
    control::Serialize(ListRequest("tabs.list"), &request);
    Check(!caller.Greet(world.Token()).empty() && caller.Write(request + "\n"), "a list the system never answers for");
    const base::TimeTicks asked_at = base::TimeTicks::Now();
    const std::string line = caller.Line(base::Seconds(12)).value_or(std::string());
    const base::TimeDelta waited = base::TimeTicks::Now() - asked_at;
    Check(Has(line, "t-alpha") && !Has(line, "alpha.example") && waited >= base::Seconds(4) && waited < base::Seconds(10),
          "answered in about five seconds, without the addresses: " + base::NumberToString(waited.InMilliseconds()) + " ms " + line);
  }
  world.keys->Answer();
}

}  // namespace

// ---- The verbs that act on tabs and Spaces ----

constexpr char kToday[] = "a11a0000-0000-4000-8000-000000000001";
constexpr char kPin[] = "b22b0000-0000-4000-8000-000000000002";
constexpr char kFavoriteTab[] = "c33c0000-0000-4000-8000-000000000003";
constexpr char kPane[] = "d44d0000-0000-4000-8000-000000000004";
constexpr char kSecondToday[] = "e55e0000-0000-4000-8000-000000000005";
constexpr char kPrivateTab[] = "5ec5ec00-0000-4000-8000-000000000006";
constexpr char kOtherTab[] = "f66f0000-0000-4000-8000-000000000007";

// Two normal windows of the first Profile, each holding the one pin, a private one and one of the other Profile.
control::BrowsingFacts ActionBrowsing() {
  control::BrowsingFacts facts;
  facts.spaces = {{"s-work", "Work", "", "", ""}, {"s-home", "Home", "", "", ""}};
  control::TabFacts today = ListedTab(kToday, "s-work", "alpha.example", "Alpha");
  today.active = true;
  control::TabFacts pin = ListedTab(kPin, "s-work", "beta.example", "Beta");
  pin.pinned = true;
  control::TabFacts favorite = ListedTab(kFavoriteTab, "", "fav.example", "Fav");
  favorite.pinned = true;
  favorite.favorite = true;
  control::TabFacts pane = ListedTab(kPane, "s-work", "second.example", "Pane");
  pane.split = "sp";
  facts.windows = {ListedWindow("3", "Default", true, true, {ListedTab(kPrivateTab, "s-work", "private.example", "Private")}),
                   ListedWindow("7", "Default", false, true, {pin, favorite, today, pane}),
                   ListedWindow("9", "Default", false, true, {pin, ListedTab(kSecondToday, "s-work", "second.example", "Second")}),
                   ListedWindow("13", "Profile 1", false, true, {ListedTab(kOtherTab, "s-work", "other.example", "Other")})};
  return facts;
}

Json Ids(const std::vector<std::string>& ids) {
  Json list = Json::MakeArray();
  for (const std::string& id : ids) list.Push(Json(id));
  return Args("ids", list);
}

void Actions() {
  World world;
  world.host.other_open = true;
  world.host.windows.push_back({"Profile 1", true, false, "13"});
  world.host.browsing = {{"Default", ActionBrowsing()}, {"Profile 1", ActionBrowsing()}};
  Check(world.Listen(), "listening");
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  const auto reply = [&caller](const std::string& verb, const Json& args, std::optional<std::string> profile = std::nullopt) {
    return ReplyBytes(caller, ListRequest(verb, args, std::move(profile)));
  };
  const auto last = [&world] { return world.host.acted.empty() ? std::string() : world.host.acted.back(); };
  const std::string address = "https://alpha.example/inbox";

  // tabs open: allowed from the start.
  Json opening = Args("url", Json(address));
  opening.Set("space", "Home");
  std::string line = reply("tabs.open", opening);
  Check(last() == "open Default 7 [s-home] " + address + " front", "in the Space asked for, in the front window: " + last());
  Check(Has(line, "\"window\":\"7\"") && Has(line, "\"redacted\":[\"url\"]") && !Has(line, "alpha.example"), "without tabs.read the address is left out: " + line);
  opening = Args("url", Json(address));
  opening.Set("background", true);
  reply("tabs.open", opening);
  Check(last() == "open Default 7 [] " + address + " background", "--background: " + last());
  // While any window shows a split pane's picker, nothing that changes anything is done, and the host is not asked: opening a window or a tab, closing, moving.
  // What only reads still answers.
  world.host.split_picker = true;
  {
    const size_t acted_before = world.host.acted.size();
    Json elsewhere_window = Args("url", Json(address));
    elsewhere_window.Set("window", "new");
    line = reply("tabs.open", elsewhere_window);
    Check(Has(line, "\"code\":\"busy\"") && world.host.acted.size() == acted_before, "tabs open --window new is busy while a picker shows: " + line);
    line = reply("tabs.open", Args("url", Json(address)));
    Check(Has(line, "\"code\":\"busy\"") && world.host.acted.size() == acted_before, "and so is a tab in a window that is there: " + line);
    line = reply("tabs.close", Ids({"active"}));
    Check(Has(line, "\"code\":\"busy\"") && world.host.acted.size() == acted_before, "tabs close active too: " + line);
    line = reply("tabs.list", Json::MakeObject());
    Check(!Has(line, "\"code\":\"busy\"") && Has(line, "\"tabs\""), "a list still answers: " + line);
    // A list asked for with its addresses needs a grant that is not held: it would ask, and the question takes the focus from the picker. Busy, with nobody asked.
    const int shown_before_urls = world.host.shown;
    for (const char* verb : {"tabs.list", "pins.list"}) {
      Json with_urls = Json::MakeObject();
      with_urls.Set("urls", true);
      line = reply(verb, with_urls);
      Check(Has(line, "\"code\":\"busy\"") && world.host.shown == shown_before_urls && !world.host.prompt, std::string(verb) + " --urls is busy, and nobody is asked: " + line);
    }
  }
  world.host.split_picker = false;
  opening = Args("url", Json(address));
  opening.Set("window", "9");
  reply("tabs.open", opening);
  Check(last() == "open Default 9 [] " + address + " front", "--window: " + last());
  opening = Args("url", Json(address));
  opening.Set("window", "new");
  line = reply("tabs.open", opening);
  Check(last() == "open Default new [s-work] " + address + " front" && Has(line, "\"window\":\"15\""), "--window new shows the front window's Space: " + last());
  const size_t opened = world.host.acted.size();
  for (const char* refused : {"javascript:alert(1)", "file:///etc/hosts", "data:text/html,x", "chrome://settings", "about:blank", "https:alpha.example"}) {
    line = reply("tabs.open", Args("url", Json(refused)));
    Check(Has(line, "\"code\":\"bad_args\""), std::string("not opened: ") + refused + " " + line);
  }
  opening = Args("url", Json(address));
  opening.Set("window", "3");
  line = reply("tabs.open", opening);
  Check(Has(line, "\"code\":\"private_window\""), "not in a private window: " + line);
  opening.Set("window", "13");
  line = reply("tabs.open", opening, "Personal");
  Check(Has(line, "\"code\":\"not_found\""), "nor in a window of another Profile than the one named: " + line);
  // What Chromium cannot hold as an address (a port out of range; more than an address may have once written out) is the caller's mistake, said before a window
  // is looked for.
  for (const std::string& bad : {std::string("https://example.com:99999/"), "https://example.com/" + std::string(720000, '{')}) {
    opening = Args("url", Json(bad));
    opening.Set("window", "404");
    line = reply("tabs.open", opening);
    Check(Has(line, "\"code\":\"bad_args\""), "not an address: " + bad.substr(0, 40) + " " + line.substr(0, 200));
  }
  Check(world.host.acted.size() == opened, "and none of them reached the browser");

  // Spaces.
  line = reply("spaces.new", Args("name", Json("Reading")));
  Check(last() == "space Default Reading" && Has(line, "\"switched\":false"), "a Space, and the window keeps its own: " + last());
  Json both = Args("name", Json("Later"));
  both.Set("switch", true);
  line = reply("spaces.new", both);
  Check(world.host.acted.size() == opened + 3 && last().starts_with("switch 7 s-made-") && Has(line, "\"switched\":true"), "--switch: " + last());
  reply("spaces.switch", Args("space", Json("home")));
  Check(last() == "switch 7 s-home", "by name: " + last());
  reply("spaces.switch", Args("space", Json("s-work")));
  Check(last() == "switch 7 s-work", "by id: " + last());
  Json second = Args("space", Json("active"));
  second.Set("window", "9");
  reply("spaces.switch", second);
  Check(last() == "switch 9 s-work", "active, in the window asked for: " + last());
  Check(world.host.shown == 0, "none of this asks");

  // tabs close asks first, and nothing is done meanwhile or after "Not now".
  size_t before = world.host.acted.size();
  std::shared_ptr<Asking> asked = AskFor(world, ListRequest("tabs.close", Ids({"a11a0000", kPin})));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked for tabs.close");
  Check(world.host.acted.size() == before, "nothing is done while the person is asked");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asked->Outcome() == "grant_required" && world.host.acted.size() == before, "Not now");
  world.clock.Advance(base::Milliseconds(control::kRefusalRestMs));
  asked = AskFor(world, ListRequest("tabs.close", Ids({"a11a0000", kPin})));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked again");
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asked->Outcome().empty(), "allowed");
  const std::vector<std::string> closes = {std::string("close 7 ") + kToday, std::string("close 7 ") + kPin, std::string("close 9 ") + kPin};
  Check(std::vector<std::string>(world.host.acted.begin() + static_cast<std::ptrdiff_t>(before), world.host.acted.end()) == closes,
        "a short id, and every copy of the pin: " + last());
  const std::string closed = asked->result ? Written(asked->result->data) : std::string();
  Check(Has(closed, "\"result\":\"closed\"") && !Has(closed, "unloaded") && Has(closed, "\"reason\":\"pinned\""), "the Today tab goes, the pin is left open and named: " + closed);

  // tabs archive takes no pin or Favorite, and says a pane of a split view is one (a script never closes it), and then does nothing at all.
  before = world.host.acted.size();
  for (const char* kept : {kPin, kFavoriteTab}) {
    line = reply("tabs.archive", Ids({kSecondToday, kept}));
    Check(Has(line, "\"code\":\"not_archivable\""), std::string("not archived: ") + kept + " " + line);
  }
  line = reply("tabs.archive", Ids({kSecondToday, kPane}));
  Check(Has(line, "\"code\":\"tab_in_split\""), std::string("a pane is in a split view, not just not archivable: ") + line);
  for (const char* unknown : {"99999999", kPrivateTab, kOtherTab, "a11a"}) {
    line = reply("tabs.close", Ids({kSecondToday, unknown}));
    Check(Has(line, "\"code\":\"not_found\""), std::string("not found: ") + unknown + " " + line);
  }
  Check(world.host.acted.size() == before, "nothing is done when one of several is refused");
  line = reply("tabs.archive", Ids({kSecondToday}));
  Check(last() == std::string("close 9 ") + kSecondToday && Has(line, "\"result\":\"archived\""), "a Today tab: " + line);
  line = reply("tabs.close", Ids({kOtherTab}), "Work");
  Check(last() == std::string("close 13 ") + kOtherTab, "--profile acts in that Profile alone: " + last());

  // tabs mute has its own grant.
  before = world.host.acted.size();
  asked = AskFor(world, ListRequest("tabs.mute", Ids({"active"})));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked for organize");
  Check(world.host.acted.size() == before, "nothing is muted while the person is asked");
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asked->Outcome().empty() && last() == std::string("mute 7 ") + kToday, "the front window's active tab: " + last());
  Json off = Ids({kPin});
  off.Set("off", true);
  line = reply("tabs.mute", off);
  Check(world.host.acted.size() == before + 3 && last() == std::string("unmute 9 ") + kPin && Has(line, "\"result\":\"unmuted\""), "--off, every copy: " + last());

  // With no Profile named, the window says whose the request is, though another Profile's window is in front.
  Json elsewhere = Args("url", Json(address));
  elsewhere.Set("window", "13");
  line = reply("tabs.open", elsewhere);
  Check(last() == "open Profile 1 13 [] " + address + " front" && Has(line, "\"profile\":\"Profile 1\""), "tabs open in the window's Profile: " + last());
  Json there = Args("space", Json("s-work"));
  there.Set("window", "13");
  line = reply("spaces.switch", there);
  Check(last() == "switch 13 s-work" && Has(line, "\"profile\":\"Profile 1\""), "spaces switch too: " + last());
  Check(Until([&] { return Has(Read(world.LogFile()), "\"verb\":\"spaces.switch\",\"profile\":\"Profile 1\""); }), "and it is logged under that Profile");
  const size_t ran = world.host.ran.size();
  const std::shared_ptr<Asking> closing_window = AskFor(world, ListRequest("commands.run", RunArgs("url.copy_clean", "13")));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked for url.copy_clean");
  if (world.host.prompt) {
    std::string words = world.host.prompt->text.title;
    for (const std::string& part : world.host.prompt->text.lines) words += "\n" + part;
    Check(world.host.prompt->profile_dir == "Profile 1" && world.host.prompt->window == "13" && Has(words, "Profile: Work"),
          "asked in that Profile's window, about that Profile: " + words);
    world.host.Press(control::PromptChoice::kNotNow);
    Check(closing_window->Outcome() == "grant_required" && world.host.ran.size() == ran, "Not now");
  }

  // A group's last tab is left alone, since closing it would delete the group. An id given again is one tab.
  control::BrowsingFacts grouped = ActionBrowsing();
  grouped.windows[2].tabs[1].group = "group";  // the second Today tab, in window 9
  grouped.windows[2].tabs[1].group_tabs = 1;
  world.host.browsing["Default"] = grouped;
  before = world.host.acted.size();
  for (const char* verb : {"tabs.close", "tabs.archive"}) {
    line = reply(verb, Ids({kToday, kSecondToday}));
    Check(Has(line, "\"code\":\"not_archivable\"") && Has(line, "tab group"), std::string(verb) + " refuses the last tab of a group: " + line);
  }
  Check(world.host.acted.size() == before, "and does nothing to the other tab either");
  line = reply("tabs.close", Ids({kToday, "a11a0000", kToday}));
  Check(world.host.acted.size() == before + 1 && last() == std::string("close 7 ") + kToday, "one tab, one close: " + last());

  Check(world.host.actors == std::vector<std::string>(world.host.acted.size(), "script:cli"), "every change is tagged as the script's");
  Check(world.host.read_as == std::vector<std::string>(world.host.read_as.size()), "and what is carried between windows before it is read is not");
  Check(crescent::CurrentScriptActor().empty(), "nor anything afterwards");
  const std::string log = Read(world.LogFile());
  Check(Has(log, "\"verb\":\"tabs.close\"") && Has(log, std::string("\"ids\":[\"") + kToday + "\",\"" + kPin + "\"]"), "the log names the tabs: " + log);
  Check(!Has(log, "/inbox") && !Has(log, "title"), "and holds no address beyond a site, and no title");
}

// ---- Pins, folders and moves ----

constexpr char kUnopenedPin[] = "12345678-0000-4000-8000-00000000000a";

// ActionBrowsing(), with folders: two of one path, and a Live Folder still named after its feed. The Profile also keeps a pin that no window holds.
control::BrowsingFacts OrganiseBrowsing() {
  control::BrowsingFacts facts = ActionBrowsing();
  facts.folders = {{"f-code", "Code", "s-work", "", false},   {"f-reviews", "Reviews", "s-work", "f-code", false},
                   {"f-twin-1", "Twin", "s-work", "", false}, {"f-twin-2", "Twin", "s-work", "", false},
                   {"f-feed", "Alpha title", "s-work", "", true}};
  facts.pins = {{kUnopenedPin, "s-home", "", "", "https://later.example/", "Later", "", false, false}};
  return facts;
}

void Organising() {
  World world;
  world.host.other_open = true;
  world.host.windows.push_back({"Profile 1", true, false, "13"});
  world.host.browsing = {{"Default", OrganiseBrowsing()}, {"Profile 1", OrganiseBrowsing()}};
  Check(world.Listen(), "listening");
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  const auto reply = [&caller](const std::string& verb, const Json& args) { return ReplyBytes(caller, ListRequest(verb, args)); };
  const auto last = [&world] { return world.host.acted.empty() ? std::string() : world.host.acted.back(); };
  const auto with = [](std::initializer_list<std::pair<const char*, const char*>> members) {
    Json args = Json::MakeObject();
    for (const auto& [key, value] : members) args.Set(key, value);
    return args;
  };
  const std::string address = "https://alpha.example/inbox";

  // pins add and folders new: allowed from the start.
  std::string line = reply("pins.add", with({{"url", address.c_str()}}));
  Check(last() == "add Default [s-work] [] [] " + address, "a pin in the Space the front window shows: " + last());
  Check(Has(line, "\"id\":\"0f000000-0000-4000-8000-000000000002\"") && Has(line, "\"redacted\":[\"url\"]") && !Has(line, "alpha.example"),
        "the new id, and without tabs.read no address: " + line);
  reply("pins.add", with({{"url", address.c_str()}, {"folder", "Code/Reviews"}, {"name", "Reviews"}}));
  Check(last() == "add Default [s-work] [f-reviews] [Reviews] " + address, "in a folder, with a name: " + last());
  size_t before = world.host.acted.size();
  for (const char* refused : {"javascript:alert(1)", "file:///etc/hosts", "chrome://settings", "https://example.com:99999/"}) {
    line = reply("pins.add", with({{"url", refused}}));
    Check(Has(line, "\"code\":\"bad_args\"") && Has(line, "pins add"), std::string("not pinned: ") + refused + " " + line);
  }
  line = reply("pins.add", with({{"url", address.c_str()}, {"folder", "Twin"}}));
  Check(Has(line, "\"code\":\"ambiguous\"") && Has(line, "f-twin-1") && Has(line, "f-twin-2"), "two folders of one path: " + line);
  line = reply("pins.add", with({{"url", address.c_str()}, {"folder", "Alpha title"}}));
  Check(Has(line, "\"code\":\"not_found\"") && !Has(line, "Alpha"), "a Live Folder is not found by its feed's title: " + line);
  Check(world.host.acted.size() == before, "and none of them reached the browser");
  reply("pins.add", with({{"url", address.c_str()}, {"folder", "Live Folder"}}));
  Check(last() == "add Default [s-work] [f-feed] [] " + address, "it is named Live Folder: " + last());
  // The longest address a restart keeps, and one byte more. A user name and password are not part of what is kept.
  const std::string head = "https://example.com/?q=";
  const std::string longest = head + std::string(control::kMaxPinAddressBytes - head.size(), 'a');
  line = reply("pins.add", with({{"url", longest.c_str()}}));
  Check(last() == "add Default [s-work] [] [] " + longest, "the longest address is kept: " + line.substr(0, 200));
  const std::string signed_in = "https://name:word@example.com/?q=" + std::string(control::kMaxPinAddressBytes - head.size(), 'a');
  line = reply("pins.add", with({{"url", signed_in.c_str()}}));
  Check(Has(line, "\"ok\":true"), "a user name does not count against it: " + line.substr(0, 200));
  before = world.host.acted.size();
  const std::string longer = longest + "a";
  line = reply("pins.add", with({{"url", longer.c_str()}}));
  Check(Has(line, "\"code\":\"bad_args\"") && Has(line, "lost when Crescent restarts") && world.host.acted.size() == before,
        "one byte more is refused: " + line.substr(0, 200));
  line = reply("folders.new", with({{"name", "Reading"}, {"parent", "Code"}}));
  Check(last() == "folder Default [s-work] [f-code] Reading" && Has(line, "\"id\":\"f-made-"), "a folder, and its id: " + line);
  Check(world.host.shown == 0, "none of this asks");

  // The moves ask for organize, and nothing is done meanwhile or after "Not now".
  before = world.host.acted.size();
  Json moving = Ids({kToday});
  moving.Set("space", "Home");
  std::shared_ptr<Asking> asked = AskFor(world, ListRequest("tabs.move", moving));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked for organize");
  Check(world.host.acted.size() == before, "nothing moves while the person is asked");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asked->Outcome() == "grant_required" && world.host.acted.size() == before, "Not now");
  Check(Until([&] { return Has(Read(world.LogFile()), std::string("\"verb\":\"tabs.move\",\"profile\":\"Default\",\"tab\":\"\",\"ids\":[\"") + kToday); }),
        "the refusal is logged with what was named: " + Read(world.LogFile()));
  world.clock.Advance(base::Milliseconds(control::kRefusalRestMs));
  asked = AskFor(world, ListRequest("tabs.move", moving));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked again");
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asked->Outcome().empty() && last() == std::string("move 7 ") + kToday + " [s-home] [] as-is", "allowed: " + last());

  before = world.host.acted.size();
  for (const char* unknown : {"99999999", kPrivateTab, kOtherTab, kFavoriteTab, kPane}) {
    Json both = Ids({kToday, unknown});
    both.Set("space", "Home");
    line = reply("tabs.move", both);
    const bool known = unknown == std::string_view(kFavoriteTab) || unknown == std::string_view(kPane);
    Check(Has(line, known ? "\"code\":\"bad_args\"" : "\"code\":\"not_found\""), std::string("not moved: ") + unknown + " " + line);
  }
  Check(world.host.acted.size() == before, "nothing moves when one of several is refused, and never a private window's or another Profile's tab");
  Json both = Ids({kToday, kPin});
  both.Set("space", "Work");
  both.Set("folder", "Code");
  line = reply("tabs.move", both);
  Check(world.host.acted.size() == before + 1 && last() == std::string("move 7 ") + kPin + " " + kToday + " [s-work] [f-code] pin" &&
            Has(line, "\"result\":\"pinned\"") && Has(line, "\"result\":\"moved\""),
        "into a folder, as pins, in the window used last: " + last());
  for (const bool pin_first : {true, false}) {
    Json either = Ids(pin_first ? std::vector<std::string>{kPin, kToday} : std::vector<std::string>{kToday, kPin});
    either.Set("space", "Home");
    reply("tabs.move", either);
    Check(last() == std::string("move 7 ") + kPin + " " + kToday + " [s-home] [] as-is", "one move in the strip's order, whichever is named first: " + last());
  }
  before = world.host.acted.size();
  line = reply("pins.move", with({{"id", kUnopenedPin}, {"space", "Work"}}));
  Check(Has(line, "\"result\":\"refused\"") && Has(line, "not open in any window") && world.host.acted.size() == before,
        "a pin no window holds is answered for, not moved: " + line);

  line = reply("pin", with({{"tab", kToday}, {"folder", "Code/Reviews"}}));
  Check(last() == std::string("move 7 ") + kToday + " [s-work] [f-reviews] pin" && Has(line, "\"result\":\"pinned\""), "pin: " + last());
  line = reply("pins.move", with({{"id", kPin}, {"space", "Home"}}));
  Check(last() == std::string("move 7 ") + kPin + " [s-home] [] pin" && Has(line, "\"result\":\"moved\""), "pins move: " + last());
  before = world.host.acted.size();
  line = reply("folders.move", with({{"folder", "Code"}, {"parent", "Code/Reviews"}}));
  Check(Has(line, "\"code\":\"bad_args\"") && world.host.acted.size() == before, "a folder is not put into what it holds: " + line);
  line = reply("folders.move", with({{"folder", "Code/Reviews"}, {"parent", ""}}));
  Check(last() == "into Default f-reviews []" && Has(line, "\"result\":\"moved\""), "folders move: " + last());

  // With --profile, only that Profile.
  Json there = Ids({kOtherTab});
  there.Set("space", "Home");
  line = ReplyBytes(caller, ListRequest("tabs.move", there, "Work"));
  Check(last() == std::string("move 13 ") + kOtherTab + " [s-home] [] as-is", "--profile moves in that Profile: " + last());
  line = ReplyBytes(caller, ListRequest("folders.new", with({{"name", "Elsewhere"}}), "Work"));
  Check(last() == "folder Profile 1 [s-work] [] Elsewhere", "--profile acts in that Profile alone: " + last());

  Check(world.host.actors == std::vector<std::string>(world.host.acted.size(), "script:cli"), "every change is tagged as the script's");
  Check(world.host.read_as == std::vector<std::string>(world.host.read_as.size()), "and what is carried between windows before it is read is not");
  Check(std::ranges::count(world.host.settled, false) == 0, "what each verb acts on is read after pin changes are carried");
  Check(crescent::CurrentScriptActor().empty(), "nor anything afterwards");
  const std::string log = Read(world.LogFile());
  for (const char* verb : {"pins.add", "folders.new", "tabs.move", "pin", "pins.move", "folders.move"}) {
    Check(Has(log, std::string("\"verb\":\"") + verb + "\""), std::string("logged: ") + verb);
  }
  Check(Has(log, "\"ids\":[\"0f000000-0000-4000-8000-000000000002\"]") && Has(log, "\"ids\":[\"f-reviews\"]"), "with the ids: " + log);
  Check(!Has(log, "/inbox") && !Has(log, "title") && !Has(log, "Reading"), "and no address beyond a site, no title and no name");
}

// ---- The page sessions ----

control::BrowsingFacts PageBrowsing() {
  control::BrowsingFacts facts;
  facts.spaces = {{"s-work", "Work", "", "", ""}};
  control::TabFacts today = ListedTab(kToday, "s-work", "github.example", "Alpha");
  today.active = true;
  facts.windows = {ListedWindow("3", "Default", true, true, {ListedTab(kPrivateTab, "s-work", "private.example", "Private")}),
                   ListedWindow("7", "Default", false, true, {today}),
                   ListedWindow("13", "Profile 1", false, true, {ListedTab(kOtherTab, "s-work", "other.example", "Other")})};
  return facts;
}

control::Request PageRequest(const std::string& verb, const Json& args = Json::MakeObject(), const std::string& key = std::string(),
                             const std::string& session = "default") {
  control::Request request = ListRequest(verb, args);
  request.session = session;
  request.session_key = key;
  return request;
}

void PageSessionVerbs() {
  World world;
  world.host.real_tabs = true;
  world.host.other_open = true;
  world.host.browsing = {{"Default", PageBrowsing()}, {"Profile 1", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}, {"Default", true, false, "9"}};  // a normal window in front
  Check(world.Listen(), "listening");
  auto caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "hello");
  const auto reply = [&caller](const control::Request& request) { return ReplyBytes(*caller, request); };
  const auto held = [&world](const std::string& tab) { return std::ranges::count(world.host.held, "live-" + tab) == 1; };
  const auto last_move = [&world] { return world.host.navigations.empty() ? std::string() : world.host.navigations.back(); };
  // A call that is held for the person, up to its prompt.
  const auto ask = [&world](control::Request request) {
    std::shared_ptr<Asking> asking = AskFor(world, std::move(request));
    Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked");
    return asking;
  };
  const auto rest = [&world] { world.clock.Advance(base::Milliseconds(control::kRefusalRestMs)); };

  std::string line = reply(PageRequest("tab.list"));
  Check(Has(line, "\"tabs\":[]") && world.host.sessions == 0, "listing starts no session: " + line);

  line = reply(PageRequest("open", Args("url", Json("https://a.example/one?q=word"))));
  Check(Has(line, "\"tab\":\"t1\"") && Has(line, "\"sessionKey\":\"secret-1\"") && Has(line, "\"loaded\":true") && !Has(line, "q=word"),
        "open starts a session and waits for the load: " + line);
  Check(world.host.acted.back() == "open Default 7 [] https://a.example/one?q=word background" && last_move() == "wait live-page-1",
        "in a new tab behind, in the front normal window: " + world.host.acted.back() + " / " + last_move());
  Check(held("page-1") && world.host.sessions == 1, "the browser is told which tab is held");
  const std::string key = "secret-1";

  line = reply(PageRequest("open", Args("url", Json("https://a.example/two")), key));
  Check(Has(line, "\"tab\":\"t1\"") && !Has(line, "sessionKey") && last_move() == "load live-page-1 https://a.example/two", "open again loads there: " + line);
  world.host.navigation = control::NavigationOutcome::kFailed;
  line = reply(PageRequest("open", Args("url", Json("https://a.example/three")), key));
  Check(Has(line, "\"code\":\"navigation_failed\""), "a page that does not load: " + line);
  world.host.navigation = control::NavigationOutcome::kLoaded;
  const std::string log = Read(world.LogFile());
  Check(Has(log, "\"verb\":\"open\"") && Has(log, "\"tab\":\"t1\"") && !Has(log, key) && !Has(log, "q=word"),
        "the log names the verb and the tab, and no secret or query: " + log);
  Check(Has(log, "\"session\":\"default\""), "the log names the session: " + log);

  // Moving in the page needs its site, asked for in the browser.
  size_t moves = world.host.navigations.size();
  std::shared_ptr<Asking> asking = ask(PageRequest("reload", Json::MakeObject(), key));
  if (!world.host.prompt) return;
  const control::PromptText& text = world.host.prompt->text;
  Check(Has(text.title, "https://a.example") && text.access.size() == 2 &&
            std::ranges::count(text.buttons, std::string("Allow for this script session")) == 1 && std::ranges::count(text.buttons, std::string("Allow until I quit")) == 1 &&
            std::ranges::count(text.buttons, std::string("Not now")) == 1 && text.buttons.size() == 3,
        "the site's prompt, with no \"always\": " + text.title);
  Check(world.host.navigations.size() == moves, "nothing moves before the answer");
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kRead);
  Check(asking->Outcome() == "site_not_allowed" && world.host.navigations.size() == moves, "read only does not let a script reload: " + asking->Outcome());
  line = reply(PageRequest("reload", Json::MakeObject(), key));
  Check(Has(line, "\"code\":\"site_not_allowed\"") && !world.host.prompt, "and it rests: " + line);
  rest();
  asking = ask(PageRequest("reload", Json::MakeObject(), key));
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(asking->Outcome().empty() && last_move() == "reload live-page-1", "read and control does: " + asking->Outcome());
  Check(Has(Read(world.LogFile()), "\"code\":\"allowed_session\""), "the log says for how long");
  const int shown = world.host.shown;
  line = reply(PageRequest("reload", Json::MakeObject(), key));
  Check(Has(line, "\"loaded\":true") && world.host.shown == shown, "the session is not asked again: " + line);
  // Without the session's secret the grant is another caller's.
  asking = ask(PageRequest("reload"));
  Check(world.host.prompt && std::ranges::count(world.host.prompt->text.buttons, std::string("Allow once")) == 1, "without the secret, once is once");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asking->Outcome() == "site_not_allowed", "Not now: " + asking->Outcome());
  Check(Has(reply(PageRequest("reload", Json::MakeObject(), key)), "\"loaded\":true"), "which takes nothing from the session");

  // A page that goes to another site is not covered.
  world.host.Listed("7", "page-1")->url = "https://b.example/";
  moves = world.host.navigations.size();
  asking = ask(PageRequest("reload", Json::MakeObject(), key));
  Check(world.host.prompt && Has(world.host.prompt->text.title, "https://b.example"), "the new site is asked for");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asking->Outcome() == "site_not_allowed" && world.host.navigations.size() == moves, "and refused: " + asking->Outcome());
  // Nor is one that goes there while the person is being asked about the site it was on.
  world.host.Listed("7", "page-1")->url = "https://c.example/";
  asking = ask(PageRequest("reload", Json::MakeObject(), key));
  world.host.Listed("7", "page-1")->url = "https://d.example/";
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(asking->Outcome() == "tab_gone" && !world.host.prompt && world.host.navigations.size() == moves,
        "the site it shows now is not what was allowed: " + asking->Outcome());
  // Nor one that has left the web altogether while the person was asked.
  world.host.Listed("7", "page-1")->url = "https://n.example/";
  asking = ask(PageRequest("reload"));
  world.host.Listed("7", "page-1")->url = "about:blank";
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(asking->Outcome() == "tab_gone", "the tab it was asked about is gone: " + asking->Outcome());
  // An allow that comes too late is recorded nowhere.
  world.host.Listed("7", "page-1")->url = "https://g.example/";
  asking = ask(PageRequest("reload"));
  world.host.Listed("7", "page-1")->url = "https://h.example/";
  world.host.Press(control::PromptChoice::kUntilQuit, control::SiteAccess::kAct);
  Check(asking->Outcome() == "tab_gone", "the tab shows another site: " + asking->Outcome());
  world.host.Listed("7", "page-1")->url = "https://g.example/";
  asking = AskFor(world, PageRequest("reload"));
  Check(Until([&] { return world.host.prompt.has_value(); }, base::Seconds(3)), "an allow about a page that has since changed is not recorded");
  if (world.host.prompt) world.host.Press(control::PromptChoice::kNotNow);
  asking->Outcome();
  world.host.Listed("7", "page-1")->url = "https://a.example/two";

  // Nor is another tab, though it shows the same site.
  world.host.Listed("7", "page-1")->url = "https://e.example/";
  asking = ask(PageRequest("reload", Json::MakeObject(), key));
  line = reply(PageRequest("tab.new", Args("url", Json("https://e.example/other")), key));
  Check(Has(line, "\"tab\":\"t2\""), "another tab becomes the active one meanwhile: " + line);
  moves = world.host.navigations.size();
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(asking->Outcome() == "tab_gone" && world.host.navigations.size() == moves, "another tab is not what was asked about: " + asking->Outcome());
  line = reply(PageRequest("tab.close", Args("tab", Json("t2")), key));
  Check(Has(line, "\"closed\":\"t2\""), "closed again: " + line);
  line = reply(PageRequest("tab.select", Args("tab", Json("t2")), key));
  Check(Has(line, "\"code\":\"tab_gone\"") && Has(line, "t2 was closed."), "a tab that closed is said to be: " + line);
  world.host.Listed("7", "page-1")->url = "https://a.example/two";

  // Stop while the person is asked: the question goes, and the call ends.
  world.host.Listed("7", "page-1")->url = "https://f.example/";
  asking = ask(PageRequest("reload", Json::MakeObject(), key));
  world.service->StopTab("live-page-1", "https://f.example");
  Check(!world.host.prompt, "Stop takes the prompt away");
  Check(asking->Outcome() == "site_not_allowed", "and ends the call: " + asking->Outcome());
  line = reply(PageRequest("open", Args("url", Json("https://a.example/two")), key));
  Check(Has(line, "\"tab\":\"t3\""), "the session goes on in another tab: " + line);
  // Stop while a page loads: the call ends at once, and says nothing of the page.
  world.host.hold_loads = true;
  std::shared_ptr<Asking> loading = AskFor(world, PageRequest("open", Args("url", Json("https://a.example/slow")), key));
  Check(Until([&] { return !world.host.loads.empty(); }), "the page is loading");
  world.service->StopTab("live-page-3", "https://a.example");
  Check(loading->Outcome() == "tab_gone", "Stop ends a call that waits for its page: " + loading->Outcome());
  world.host.hold_loads = false;
  world.host.loads.clear();
  line = reply(PageRequest("open", Args("url", Json("https://a.example/two")), key));
  Check(Has(line, "\"tab\":\"t4\""), "and on again: " + line);

  // Stop on the tab: the session lets it go, and what it was allowed on the site ends.
  rest();
  world.service->StopTab("live-page-4", "https://a.example");
  Check(!held("page-4") && world.host.sessions == 1, "Stop lets the tab go");
  line = reply(PageRequest("tab.select", Args("tab", Json("t4")), key));
  Check(Has(line, "\"code\":\"tab_gone\"") && Has(line, "You took t4 back from this session."), "a tab taken back is said to be: " + line);
  line = reply(PageRequest("reload", Json::MakeObject(), key));
  Check(Has(line, "\"code\":\"not_found\""), "and the session has no tab to reload: " + line);
  line = reply(PageRequest("tab.new", Args("url", Json("https://a.example/four")), key));
  Check(Has(line, "\"tab\":\"t5\""), "a tab's id is not given again: " + line);
  asking = ask(PageRequest("reload", Json::MakeObject(), key));
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asking->Outcome() == "site_not_allowed", "the site is asked for again after Stop");

  // Only a tab the person hands over.
  const std::string today = kToday;
  // While a private or Guest window of any Profile is on screen, here another Profile's, nothing is adopted: in front of the others or behind them (a Guest window can
  // be raised without being activated), and whichever way the tab is named. Nothing is asked.
  const control::WindowFacts hidden{"Profile 1", true, true, "20"};
  const int prompts = world.host.shown;
  for (const bool in_front : {true, false}) {
    world.host.windows.insert(in_front ? world.host.windows.begin() : world.host.windows.end(), control::WindowFacts{hidden});
    line = reply(PageRequest("tab.adopt", Args("tab", Json("active")), key));
    Check(Has(line, "\"code\":\"private_window\"") && world.host.shown == prompts && !world.host.prompt,
          std::string("a private window ") + (in_front ? "in front" : "behind") + ": nothing is asked for active: " + line);
    line = reply(PageRequest("tab.adopt", Args("tab", Json(today)), key));
    Check(Has(line, "\"code\":\"private_window\"") && world.host.shown == prompts && !world.host.prompt,
          std::string("a private window ") + (in_front ? "in front" : "behind") + ": no hand-over dialog for a tab named by its id: " + line);
    if (in_front) {
      world.host.windows.erase(world.host.windows.begin());
    } else {
      world.host.windows.pop_back();
    }
  }
  // A private window that is minimized is not on screen.
  control::WindowFacts away = hidden;
  away.minimized = true;
  world.host.windows.push_back(std::move(away));
  asking = ask(PageRequest("tab.adopt", Args("tab", Json("active")), key));
  if (!world.host.prompt) return;
  Check(std::ranges::count(world.host.prompt->text.buttons, std::string("Let it use this tab")) == 1 && world.host.prompt->text.buttons.size() == 2 && !held(today),
        "the tab is not the session's while the person is asked");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asking->Outcome() == "grant_required" && !held(today), "Not now keeps it: " + asking->Outcome());
  Check(Has(reply(PageRequest("tab.select", Args("tab", Json("t9")), key)), "\"code\":\"not_found\""), "a tab not handed over has no number");
  // Refused as it is looked at, before anything about asking: the Not now just given would otherwise answer. The window is no longer minimized.
  world.host.windows.back() = hidden;
  line = reply(PageRequest("tab.adopt", Args("tab", Json("active")), key));
  Check(Has(line, "\"code\":\"private_window\""), "a private window is said before a Not now: " + line);
  rest();
  // One that is raised while the call waits for a window with a dialog of its own: it is looked at again just before the dialog, and none is shown.
  world.host.busy = true;
  world.host.windows.pop_back();
  const int busy_before = world.host.busy_asks;
  const std::shared_ptr<Asking> raised = AskFor(world, PageRequest("tab.adopt", Args("tab", Json("active")), key));
  Check(Until([&] { return world.host.busy_asks > busy_before; }), "the dialog waits for the window");
  world.host.windows.push_back(hidden);
  world.host.busy = false;
  Check(raised->Outcome() == "private_window" && world.host.shown == prompts + 1 && !world.host.prompt, "no dialog once a private window is raised: " + raised->Outcome());
  world.host.windows.pop_back();
  rest();
  // A private or Guest browser added while the question is on screen takes it away, and one queued behind it goes too: both are answered `private_window`.
  {
    asking = ask(PageRequest("tab.adopt", Args("tab", Json("active")), key));
    const std::shared_ptr<Asking> queued = AskFor(world, PageRequest("tab.adopt", Args("tab", Json(today)), std::string(), "queued-adopt"));
    Settle(base::Milliseconds(300));
    const int taken_away = world.host.withdrawn;
    world.service->PrivateWindowAdded();
    Check(asking->Outcome() == "private_window" && queued->Outcome() == "private_window" && !world.host.prompt && world.host.withdrawn > taken_away,
          "a private window added takes the question away: " + asking->Outcome() + " " + queued->Outcome());
    Check(!held(today), "and nothing was handed over");
    rest();
  }
  // A question that waits behind the hand-over is put once that goes: the person is asked about it, and can answer.
  {
    reply(PageRequest("tab.new", Args("url", Json("https://pw.example/")), std::string(), "behind-adopt"));
    asking = ask(PageRequest("tab.adopt", Args("tab", Json("active")), key));
    const std::shared_ptr<Asking> behind = AskFor(world, PageRequest("reload", Json::MakeObject(), std::string(), "behind-adopt"));
    Check(Until([&] { return behind->held->load(); }), "the call behind the hand-over waits");
    const size_t reloads_before = world.host.navigations.size();
    world.service->PrivateWindowAdded();
    // At once, as the call returns, with no loop run since: a timer that puts the next question later must not be what shows it.
    Check(world.host.prompt && Has(world.host.prompt->text.title, "https://pw.example"), "the question behind it is shown once the hand-over goes");
    Check(asking->Outcome() == "private_window", "the hand-over is refused: " + asking->Outcome());
    if (world.host.prompt) world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
    Check(behind->Outcome().empty() && world.host.navigations.size() == reloads_before + 1, "and can be answered: " + behind->Outcome());
    reply(PageRequest("close", Json::MakeObject(), std::string(), "behind-adopt"));
    rest();
  }
  asking = ask(PageRequest("tab.adopt", Args("tab", Json("active")), key));
  world.host.Press(control::PromptChoice::kOnce);
  Check(asking->Outcome().empty() && held(today), "handed over: " + asking->Outcome());
  // Also a tab the session holds already: the window is looked at before the tab.
  world.host.windows.push_back(hidden);
  line = reply(PageRequest("tab.adopt", Args("tab", Json(today)), key));
  Check(Has(line, "\"code\":\"private_window\""), "a tab the session holds is refused too: " + line);
  world.host.windows.pop_back();
  line = reply(PageRequest("tab.adopt", Args("tab", Json(today)), std::string(), "two"));
  Check(Has(line, "\"code\":\"tab_locked\""), "one session holds a tab: " + line);
  for (const char* never : {kPrivateTab, kOtherTab}) {
    line = reply(PageRequest("tab.adopt", Args("tab", Json(std::string(never))), key));
    Check(Has(line, "\"code\":\"not_found\"") && !held(never), "a private window's tab and another Profile's are not there: " + line);
  }

  // close --tabs closes what the session opened, never what was handed to it.
  Json closing = Args("tabs", Json(true));
  line = reply(PageRequest("close", closing, key));
  Check(Has(line, "\"tabsClosed\":1") && world.host.acted.back() == "close 7 page-5" && world.host.sessions == 0 && world.host.held.empty(),
        "close: " + line + " " + world.host.acted.back());
  Check(world.host.Listed("7", today) != nullptr, "the person's tab stays");

  // A tab is handed over once for each time the person allows it, on the same connection too.
  const auto adopt_here = [&](const std::string& id) {
    std::string sent;
    control::Serialize(PageRequest("tab.adopt", Args("tab", Json(id))), &sent);
    Check(caller->Write(sent + "\n"), "sent");
    line = caller->Line().value_or(std::string());
    Check(Has(line, "prompt_shown") && Until([&] { return world.host.prompt.has_value(); }), "the person is asked to hand it over: " + line);
  };
  adopt_here(today);
  if (!world.host.prompt) return;
  world.host.Press(control::PromptChoice::kOnce);
  line = caller->Line().value_or(std::string());
  Check(Has(line, "\"ok\":true") && held(today), "handed over again: " + line);
  // A tab that closed and came back has the same id in the archive and is another tab: the session does not hold it.
  world.host.Listed("7", today)->live = "live-restored";
  line = reply(PageRequest("tab.list"));
  Check(Has(line, "\"tabs\":[]") && world.host.held.empty(), "a restored tab has no number: " + line);
  reply(PageRequest("close"));
  world.host.Listed("7", today)->live = "live-" + today;
  // Nor is its successor taken when the tab is closed and restored while the person is asked, and the unused answer is not kept.
  adopt_here(today);
  if (!world.host.prompt) return;
  world.host.Listed("7", today)->live = "live-restored";
  world.host.Press(control::PromptChoice::kOnce);
  line = caller->Line().value_or(std::string());
  Check(Has(line, "\"code\":\"tab_gone\"") && world.host.sessions == 0, "the tab asked about is gone: " + line);
  world.host.Listed("7", today)->live = "live-" + today;
  adopt_here(today);
  if (!world.host.prompt) return;
  world.host.Press(control::PromptChoice::kNotNow);
  line = caller->Line().value_or(std::string());
  Check(Has(line, "\"code\":\"grant_required\"") && world.host.sessions == 0, "and not without being allowed again: " + line);
  rest();  // A refusal rests the question for ten minutes: the blocks below ask again.

  // A tab of the session opened to the front, or any page verb that changes anything, is busy while a window shows a split pane's picker; a list still answers.
  {
    world.host.split_picker = true;
    const size_t sessions_before = world.host.sessions;
    Json focused = Args("url", Json("https://f.example/"));
    focused.Set("focus", true);
    line = reply(PageRequest("tab.new", focused));
    Check(Has(line, "\"code\":\"busy\"") && world.host.sessions == sessions_before, "tab new --focus is busy while a picker shows, and no session starts: " + line);
    line = reply(PageRequest("tab.list"));
    Check(!Has(line, "\"code\":\"busy\""), "tab list still answers: " + line);
    world.host.split_picker = false;
  }

  // Stop all scripts: every session ends and every connection closes.
  line = reply(PageRequest("tab.new", Args("url", Json("https://c.example/"))));
  Check(Has(line, "\"sessionKey\"") && world.host.sessions == 1, "a new session: " + line);
  world.service->StopAllScripts();
  Check(Until([&] { return world.host.sessions == 0 && world.host.held.empty(); }), "Stop all ends the sessions");
  Check(caller->Closed(), "and closes the connection");
  caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "a new one is let in");
  Check(Has(reply(PageRequest("tab.list")), "\"tabs\":[]"), "with no session");

  // A request that is on its way when Stop all is pressed: the connection's thread has posted it here, and it has not run.
  std::string posted;
  control::Serialize(PageRequest("tab.new", Args("url", Json("https://h.example/"))), &posted);
  const size_t done = world.host.acted.size();
  Check(caller->Write(posted + "\n"), "sent");
  std::this_thread::sleep_for(std::chrono::milliseconds(500));  // this thread runs nothing meanwhile
  world.service->StopAllScripts();
  Settle(base::Seconds(1));
  Check(world.host.acted.size() == done && world.host.sessions == 0, "a request posted before Stop all acts on nothing");
  Check(caller->Closed(), "and its connection closes");
  caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "and another is let in");

  // Stop all while the person is asked, and while a page loads.
  line = reply(PageRequest("tab.new", Args("url", Json("https://i.example/"))));
  asking = ask(PageRequest("reload"));
  world.service->StopAllScripts();
  Check(!world.host.prompt && world.host.sessions == 0, "Stop all takes the prompt away at once");
  asking->Outcome();

  // Stop all while a page loads: the call ends, and the load that ends later does nothing.
  world.host.hold_loads = true;
  std::shared_ptr<Asking> stopped = AskFor(world, PageRequest("open", Args("url", Json("https://c.example/stop")), std::string(), "stop"));
  Check(Until([&] { return !world.host.loads.empty(); }), "the page is loading under Stop all");
  const size_t navigated = world.host.navigations.size();
  world.service->StopAllScripts();
  Check(world.host.sessions == 0 && world.host.held.empty(), "Stop all ends the session while its page loads");
  Check(!stopped->Outcome().empty(), "and the call ends");
  if (!world.host.loads.empty()) std::move(world.host.loads.front()).Run(control::NavigationResult());
  Settle();
  Check(world.host.navigations.size() == navigated && world.host.sessions == 0, "a load that ends after Stop all does nothing");
  world.host.loads.clear();

  // A reply that is on its way to the socket when Stop all is pressed is not sent.
  caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "a connection for the reply");
  std::string slow;
  control::Serialize(PageRequest("tab.new", Args("url", Json("https://j.example/")), std::string(), "send"), &slow);
  Check(caller->Write(slow + "\n"), "sent");
  Check(Until([&] { return !world.host.loads.empty(); }), "its page is loading");
  {
    base::WaitableEvent io_held;
    g_io->task_runner()->PostTask(FROM_HERE, base::BindOnce([](base::WaitableEvent* event) { event->Wait(); }, base::Unretained(&io_held)));
    if (!world.host.loads.empty()) std::move(world.host.loads.front()).Run(control::NavigationResult());
    Settle(base::Seconds(1));  // the reply is made, logged and posted to the thread that is held
    world.service->StopAllScripts();
    io_held.Signal();
    Check(caller->Closed(), "a reply that was on its way when Stop all was pressed is not sent");
  }
  world.host.hold_loads = false;
  world.host.loads.clear();
  caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "and another connection is let in");

  // A reply describes the page the browser saw when the call ended, not what the tab shows by the time the reply is made.
  line = reply(PageRequest("tab.new", Args("url", Json("https://m.example/asked")), std::string(), "captured"));
  world.host.hold_loads = true;
  asking = ask(PageRequest("reload", Json::MakeObject(), std::string(), "captured"));
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(Until([&] { return !world.host.loads.empty(); }), "the page is reloading");
  {
    control::NavigationResult loaded;
    loaded.page = control::PageTabFacts{"https://m.example/asked", "Asked", "https://m.example", true, true};
    control::TabFacts* const tab = world.host.Live("live-page-" + base::NumberToString(world.host.pages_made));
    if (tab) tab->url = "https://m.example/replaced";
    if (!world.host.loads.empty()) std::move(world.host.loads.front()).Run(std::move(loaded));
    asking->Outcome();
    const std::string told = asking->result ? Written(asking->result->data) : std::string();
    Check(Has(told, "\"url\":\"https://m.example/asked\"") && !Has(told, "replaced"), "the reply is of the page that was asked for: " + told);
  }
  world.host.hold_loads = false;
  world.host.loads.clear();
  reply(PageRequest("close", Json::MakeObject(), std::string(), "captured"));

  // A load that ends after its session has is not told to it.
  world.host.hold_loads = true;
  std::shared_ptr<Asking> loading_late = AskFor(world, PageRequest("open", Args("url", Json("https://c.example/late")), std::string(), "late"));
  Check(Until([&] { return !world.host.loads.empty(); }), "the page of a session is loading");
  Check(Has(reply(PageRequest("close", Json::MakeObject(), std::string(), "late")), "\"closed\":true"), "and the session is closed meanwhile");
  if (!world.host.loads.empty()) std::move(world.host.loads.front()).Run(control::NavigationResult());
  Check(loading_late->Outcome() == "tab_gone", "a load that ends after its session has is not told to it: " + loading_late->Outcome());
  world.host.hold_loads = false;
  world.host.loads.clear();

  // A new tab of a session, by its live id.
  const auto new_tab = [&](const std::string& session) {
    line = reply(PageRequest("tab.new", Args("url", Json("https://c.example/" + session)), std::string(), session));
    Check(Has(line, "\"tab\":\"t1\""), "a new session's tab: " + line);
    return "live-page-" + base::NumberToString(world.host.pages_made);
  };
  const auto end = [&](const std::string& session) { reply(PageRequest("close", Json::MakeObject(), std::string(), session)); };

  // A script's close never waits: a page that asks before it is left is the browser's outcome `kWouldAsk`, nothing is done to the tab, and the session keeps it
  // for `tab close` and `tabs close`, and lets it go with `close --tabs`, which names it.
  {
    const std::string live = new_tab("asks");
    world.host.close_outcome = control::CloseOutcome::kWouldAsk;
    line = reply(PageRequest("tab.close", Json::MakeObject(), std::string(), "asks"));
    Check(Has(line, "\"code\":\"tab_would_ask\"") && std::ranges::count(world.host.held, live) == 1, "tab close of a tab whose page would ask is refused, and held: " + line);
    // Closing tabs needs the person's allow, given once for the launch here: the blocks below use it too.
    const std::shared_ptr<Asking> closer = AskFor(world, PageRequest("tabs.close", Ids({"t1"}), std::string(), "asks"));
    Check(Until([&] { return world.host.prompt.has_value(); }), "asked to allow tabs close");
    world.host.Press(control::PromptChoice::kUntilQuit);
    const std::string closer_outcome = closer->Outcome();
    line = closer->result && !closer->result->error ? Written(closer->result->data) : closer_outcome;
    Check(Has(line, "\"tabsLeft\":[{\"id\":") && Has(line, "\"reason\":\"would_ask\"") && !Has(line, "\"result\"") && std::ranges::count(world.host.held, live) == 1,
          "tabs close names it under tabsLeft, and the session holds it still: " + line);
    line = reply(PageRequest("close", Args("tabs", Json(true)), std::string(), "asks"));
    Check(Has(line, "\"tabsLeft\":[{\"tab\":\"t1\",\"reason\":\"would_ask\"}]") && std::ranges::count(world.host.held, live) == 0 && world.host.sessions == 0,
          "close --tabs leaves it with the reason would_ask, and ends: " + line);
    world.host.close_outcome.reset();
  }

  // A script never closes a tab in a split view: `tab close` of one is refused before anyone is asked, `tabs close` and `tabs archive` as they run.
  {
    asking = ask(PageRequest("tab.adopt", Args("tab", Json(today)), std::string(), "in-split"));
    world.host.Press(control::PromptChoice::kOnce);
    Check(asking->Outcome().empty() && held(today), "a tab handed over: " + asking->Outcome());
    control::BrowsingFacts paned = PageBrowsing();
    for (control::TabFacts& tab : paned.windows.at(1).tabs) tab.split = "split-in";
    world.host.browsing = {{"Default", paned}, {"Profile 1", PageBrowsing()}};
    const int shown_before = world.host.shown;
    const size_t acted_before = world.host.acted.size();
    std::shared_ptr<Asking> refused = AskFor(world, PageRequest("tab.close", Json::MakeObject(), std::string(), "in-split"));
    std::string outcome = refused->Outcome();
    Check(outcome == "tab_in_split" && world.host.shown == shown_before && !world.host.prompt && held(today) && world.host.acted.size() == acted_before,
          "tab close of a tab in a split view is refused without asking: " + outcome);
    if (world.host.prompt) world.host.Press(control::PromptChoice::kNotNow);
    end("in-split");
    // The two share the allow given above, for the launch.
    for (const char* verb : {"tabs.close", "tabs.archive"}) {
      refused = AskFor(world, ListRequest(verb, Ids({kToday})));
      outcome = refused->Outcome();
      Check(outcome == "tab_in_split" && world.host.acted.size() == acted_before,
            std::string(verb) + " of a tab in a split view is refused, and nothing is closed: " + outcome);
    }
    world.host.browsing = {{"Default", PageBrowsing()}, {"Profile 1", PageBrowsing()}};
  }
  // `close --tabs` closes the session's other tabs and leaves one in a split view open, and says so.
  {
    const std::string kept = new_tab("leaves");
    line = reply(PageRequest("tab.new", Args("url", Json("https://c.example/leaves-two")), std::string(), "leaves"));
    const std::string closed = "live-page-" + base::NumberToString(world.host.pages_made);
    if (control::TabFacts* const pane = world.host.Live(kept)) pane->split = "split-leaves";
    const size_t before = world.host.acted.size();
    line = reply(PageRequest("close", Args("tabs", Json(true)), std::string(), "leaves"));
    Check(Has(line, "\"closed\":true") && Has(line, "\"tabsClosed\":1") && Has(line, "\"tabsLeft\":[{\"tab\":\"t1\",\"reason\":\"split_view\"}]"),
          "close --tabs says which tab it left: " + line);
    Check(world.host.acted.size() == before + 1 && Has(world.host.acted.back(), "close ") && world.host.Live(kept) && !world.host.Live(closed),
          "only the other tab was closed");
    Check(std::ranges::count(world.host.held, kept) == 0 && world.host.sessions == 0, "the session lets the tab in the split view go, and ends");
  }
  // A tab that joins a split view as the close runs is not closed (the browser says so: CloseOutcome::kInSplit), and the session keeps it unless `close --tabs`
  // lets it go as it does the other panes.
  {
    const std::string joined = new_tab("joins");
    world.host.close_outcome = control::CloseOutcome::kInSplit;
    line = reply(PageRequest("tab.close", Json::MakeObject(), std::string(), "joins"));
    Check(Has(line, "\"code\":\"tab_in_split\"") && std::ranges::count(world.host.held, joined) == 1, "tab close of a tab that joined a split view: refused, and held: " + line);
    line = reply(PageRequest("tabs.close", Ids({"t1"}), std::string(), "joins"));
    Check(Has(line, "\"tabsLeft\":[{\"id\":") && Has(line, "\"reason\":\"split_view\"") && !Has(line, "\"result\"") && std::ranges::count(world.host.held, joined) == 1,
          "tabs close names it under tabsLeft, and the session holds it still: " + line);
    line = reply(PageRequest("close", Args("tabs", Json(true)), std::string(), "joins"));
    Check(Has(line, "\"tabsLeft\":[{\"tab\":\"t1\",\"reason\":\"split_view\"}]") && std::ranges::count(world.host.held, joined) == 0 && world.host.sessions == 0,
          "close --tabs names it and lets it go: " + line);
    world.host.close_outcome.reset();
  }
  // A script does not close a pin its session holds: `tab close` says so before anyone is asked, and `close --tabs` leaves it and names it. One pinned as the
  // close runs is the browser's own outcome (CloseOutcome::kPinned), and is the same.
  {
    const std::string pin = new_tab("pins");
    if (control::TabFacts* const pinned = world.host.Live(pin)) pinned->pinned = true;
    const size_t before = world.host.acted.size();
    line = reply(PageRequest("tab.close", Json::MakeObject(), std::string(), "pins"));
    Check(Has(line, "\"code\":\"tab_pinned\"") && std::ranges::count(world.host.held, pin) == 1 && world.host.acted.size() == before,
          "tab close of a pin is refused, and the session holds it still: " + line);
    line = reply(PageRequest("tabs.close", Ids({"t1"}), std::string(), "pins"));
    Check(Has(line, "\"code\":\"tab_pinned\"") && world.host.acted.size() == before, "tabs close t1 of a pin is refused too: " + line);
    line = reply(PageRequest("close", Args("tabs", Json(true)), std::string(), "pins"));
    Check(Has(line, "\"tabsLeft\":[{\"tab\":\"t1\",\"reason\":\"pinned\"}]") && std::ranges::count(world.host.held, pin) == 0 && world.host.acted.size() == before,
          "close --tabs names the pin and lets it go: " + line);
    const std::string late = new_tab("pinned-late");
    world.host.close_outcome = control::CloseOutcome::kPinned;
    line = reply(PageRequest("tab.close", Json::MakeObject(), std::string(), "pinned-late"));
    Check(Has(line, "\"code\":\"tab_pinned\"") && std::ranges::count(world.host.held, late) == 1, "a tab pinned as the close runs is refused, and held: " + line);
    line = reply(PageRequest("close", Args("tabs", Json(true)), std::string(), "pinned-late"));
    Check(Has(line, "\"reason\":\"pinned\"") && std::ranges::count(world.host.held, late) == 0, "close --tabs names it with the reason: " + line);
    world.host.close_outcome.reset();
  }

  // A session's "t1" is its own tab, for as long as the person takes to answer.
  new_tab("words");
  const std::string word_tab = "page-" + base::NumberToString(world.host.pages_made);
  asking = ask(PageRequest("tabs.mute", Ids({"t1"}), std::string(), "words"));
  world.host.Press(control::PromptChoice::kOnce);
  Check(asking->Outcome().empty() && world.host.acted.back() == "mute 7 " + word_tab, "tabs mute t1 mutes the tab the session holds: " + asking->Outcome());
  asking = ask(PageRequest("tabs.mute", Ids({"t1"}), std::string(), "words"));
  end("words");
  size_t acted = world.host.acted.size();
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asking->Outcome() == "tab_gone" && world.host.acted.size() == acted, "a tab the session has let go of is not muted: " + asking->Outcome());
  asking = AskFor(world, ListRequest("tabs.mute", Ids({kToday})));
  Check(Until([&] { return world.host.prompt.has_value(); }, base::Seconds(3)), "an allow for a tab the session has let go of is not recorded");
  if (world.host.prompt) world.host.Press(control::PromptChoice::kNotNow);
  asking->Outcome();
  rest();

  // Two calls wait on one prompt: the one about a session's tab is looked at again when it runs.
  new_tab("queued");
  asking = ask(ListRequest("tabs.mute", Ids({kToday})));
  std::shared_ptr<Asking> second = AskFor(world, PageRequest("tabs.mute", Ids({"t1"}), std::string(), "queued"));
  Check(Until([&] { return second->held->load(); }), "the second call waits too");
  end("queued");
  acted = world.host.acted.size();
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asking->Outcome().empty() && second->Outcome() == "tab_gone" && world.host.acted.size() == acted + 1,
        "a session's tab that has gone is not muted for another call's allow: " + second->Outcome());

  // A page verb that waited behind another is looked at again when it runs.
  reply(PageRequest("tab.new", Args("url", Json("https://k.example/1")), std::string(), "ahead"));
  reply(PageRequest("tab.new", Args("url", Json("https://k.example/2")), std::string(), "behind"));
  reply(PageRequest("tab.new", Args("url", Json("https://k.example/3")), std::string(), "behind"));
  asking = ask(PageRequest("reload", Json::MakeObject(), std::string(), "ahead"));
  second = AskFor(world, PageRequest("reload", Json::MakeObject(), std::string(), "behind"));
  Check(Until([&] { return second->held->load(); }), "the call behind it waits too");
  reply(PageRequest("tab.select", Args("tab", Json("t1")), std::string(), "behind"));
  const size_t reloads = world.host.navigations.size();
  world.host.Press(control::PromptChoice::kUntilQuit, control::SiteAccess::kAct);
  Check(asking->Outcome().empty() && second->Outcome() == "tab_gone" && world.host.navigations.size() == reloads + 1,
        "a call that waited behind another acts on no other tab than it was asked about: " + second->Outcome());

  // A question about a session's site goes when the session ends, also from a caller who did not show its secret.
  {
    reply(PageRequest("tab.new", Args("url", Json("https://q.example/")), std::string(), "asked"));
    const std::shared_ptr<Asking> waiting = ask(PageRequest("reload", Json::MakeObject(), std::string(), "asked"));
    end("asked");
    Check(Until([&] { return !world.host.prompt.has_value(); }, base::Seconds(3)), "the question goes with the session it was about");
    Check(waiting->Outcome() == "tab_gone", "and the call says the session ended: " + waiting->Outcome());
  }
  // The same for a question no call waits on.
  {
    reply(PageRequest("tab.new", Args("url", Json("https://r.example/")), std::string(), "unwaited"));
    control::Request quick = PageRequest("reload", Json::MakeObject(), std::string(), "unwaited");
    quick.wait = false;
    line = reply(quick);
    Check(Until([&] { return world.host.prompt.has_value(); }, base::Seconds(3)), "a question nobody waits on is on screen: " + line);
    end("unwaited");
    Check(Until([&] { return !world.host.prompt.has_value(); }, base::Seconds(3)), "a question nobody waits on goes with its session");
  }

  Check(std::ranges::none_of(world.host.acted, [](const std::string& what) { return Has(what, " 3 ") || Has(what, " 13 "); }) &&
            std::ranges::none_of(world.host.navigations, [](const std::string& what) { return Has(what, kPrivateTab) || Has(what, kOtherTab); }),
        "no private window and no other Profile was touched");
}

// ---- Reading a page ----

control::CdpReply Answered(const std::string& result) {
  control::CdpReply reply;
  reply.ok = true;
  reply.result = crescent::sync::ParseJson(result);
  return reply;
}

// What the page of these tests says to the protocol: a heading, a link, a field with a name in it, and a password field.
struct ReadPage {
  bool has_text = false;
  std::string state = "complete";
  bool huge = false;       // more elements than a page may have to be read
  bool many = false;       // a selector that finds more than the count may say
};

// Each name says where it comes from, as the page's own tree does: the names that are shown are of a known safe kind (the text itself, or an attribute that
// is plain text), and a field's name is from its aria-label.
constexpr char kReadTree[] = R"({"nodes":[
  {"nodeId":"1","ignored":false,"role":{"type":"role","value":"RootWebArea"},"name":{"type":"computedString","value":"Example","sources":[{"type":"contents","value":{"type":"computedString","value":"Example"}}]},"childIds":["2","3","4","5"],"backendDOMNodeId":1,"frameId":"MAIN"},
  {"nodeId":"2","ignored":false,"role":{"type":"role","value":"heading"},"name":{"type":"computedString","value":"Example Domain","sources":[{"type":"contents","value":{"type":"computedString","value":"Example Domain"}}]},"childIds":[],"backendDOMNodeId":10,"frameId":"MAIN"},
  {"nodeId":"3","ignored":false,"role":{"type":"role","value":"link"},"name":{"type":"computedString","value":"More information","sources":[{"type":"contents","value":{"type":"computedString","value":"More information"}}]},"childIds":[],"backendDOMNodeId":11,"frameId":"MAIN"},
  {"nodeId":"4","ignored":false,"role":{"type":"role","value":"textbox"},"name":{"type":"computedString","value":"Name","sources":[{"type":"attribute","attribute":"aria-label","value":{"type":"computedString","value":"Name"}}]},"value":{"type":"string","value":"alice"},"childIds":[],"backendDOMNodeId":12,"frameId":"MAIN"},
  {"nodeId":"5","ignored":false,"role":{"type":"role","value":"textbox"},"name":{"type":"computedString","value":"Password","sources":[{"type":"labelfor","value":{"type":"computedString","value":"Password"},"nativeSource":"labelfor"}]},"value":{"type":"string","value":"hunter2-secret"},"childIds":[],"backendDOMNodeId":13,"frameId":"MAIN"}]})";

control::CdpReply AnswerRead(const ReadPage& page, const std::string& method, const Json& params) {
  if (method == "Page.createIsolatedWorld") return Answered(R"({"executionContextId":7})");
  if (method == "Accessibility.getFullAXTree") return Answered(kReadTree);
  if (method == "DOM.resolveNode") {
    const Json* backend = params.Get("backendNodeId");
    return Answered(R"({"object":{"type":"object","subtype":"node","objectId":"obj-)" + base::NumberToString(backend ? backend->as_int() : 0) + R"("}})");
  }
  if (method != "Runtime.callFunctionOn") return Answered("{}");
  const Json* declaration = params.Get("functionDeclaration");
  std::string name;
  if (declaration && declaration->is_string()) {
    for (const control::ReadFunction& function : control::ReadFunctions()) {
      if (declaration->as_string() == function.source) name = std::string(function.name);
    }
  }
  const auto value = [](const std::string& type, const std::string& json) {
    return Answered(R"({"result":{"type":")" + type + R"(","value":)" + json + "}}");
  };
  if (name == "find_one") {
    const Json* arguments = params.Get("arguments");
    const Json* first = arguments && !arguments->items().empty() ? arguments->items().front().Get("value") : nullptr;
    if (first && first->is_string() && first->as_string() == "#gone") return Answered(R"({"result":{"type":"object","subtype":"null","value":null}})");
    if (first && first->is_string() && first->as_string() == "#password") return Answered(R"({"result":{"type":"object","subtype":"node","objectId":"obj-password"}})");
    return Answered(R"({"result":{"type":"object","subtype":"node","objectId":"obj-found"}})");
  }
  if (name == "count_nodes") return value("object", page.huge ? R"({"n":20001,"over":true})" : R"({"n":5,"over":false})");
  if (name == "count") return value("object", page.many ? R"({"n":10000,"more":true})" : R"({"n":3,"more":false})");
  if (name == "text") return value("object", R"({"text":"Example Domain","cut":false})");
  // The function that reads a value checks the field and reads it in one call: a secret field answers that it is one, and no value.
  if (name == "value") {
    const Json* object = params.Get("objectId");
    if (object && object->is_string() && object->as_string() == "obj-password") return value("object", R"({"secret":true})");
    return value("object", R"({"value":"alice"})");
  }
  // An attribute that can hold what a person typed is refused by the function itself.
  if (name == "attr") {
    const Json* arguments = params.Get("arguments");
    const Json* asked = arguments && !arguments->items().empty() ? arguments->items().front().Get("value") : nullptr;
    if (asked && asked->is_string() && asked->as_string() == "value") return value("object", R"({"refused":true})");
    return value("object", R"({"value":"/more"})");
  }
  if (name == "box") return value("object", R"({"x":1,"y":2,"width":30,"height":40})");
  if (name == "visible" || name == "checked") return value("object", R"({"v":true})");
  if (name == "enabled") return value("object", R"({"v":false})");
  if (name == "ready_state") return value("string", "\"" + page.state + "\"");
  if (name == "body_has_text") return value("boolean", page.has_text ? "true" : "false");
  control::CdpReply failed;
  failed.error = "No such function.";
  return failed;
}

Json DataOfLine(const std::string& line) {
  const control::Parsed<control::ServerLine> parsed = control::ParseServerLine(line);
  return parsed && !parsed.value->is_event ? parsed.value->reply.data : Json();
}

// The number of the first reference of a snapshot that names this role, as "e3".
std::string RefOfRole(const Json& snapshot, const std::string& role) {
  const Json* refs = Member(snapshot, "refs");
  if (!refs || !refs->is_object()) return std::string();
  for (const Json::Member& ref : refs->members()) {
    if (Text(ref.second, "role") == role) return ref.first;
  }
  return std::string();
}

// What the page of the acting tests says: a field and a button, what is over the point when `covered`, and a secret field for "#password".
control::CdpReply AnswerAct(bool covered, const std::string& method, const Json& params) {
  if (method == "Page.createIsolatedWorld") return Answered(R"({"executionContextId":7})");
  if (method == "DOM.getNodeForLocation") return Answered(R"({"backendNodeId":5,"frameId":"MAIN"})");
  if (method == "DOM.resolveNode") return Answered(R"({"object":{"objectId":"obj-under"}})");
  if (method != "Runtime.callFunctionOn") return Answered("{}");
  const Json* declaration = params.Get("functionDeclaration");
  const Json* object = params.Get("objectId");
  const std::string source = declaration && declaration->is_string() ? declaration->as_string() : std::string();
  const bool secret = object && object->is_string() && object->as_string() == "obj-password";
  if (source == control::ReadFunctionSource("find_one")) return AnswerRead(ReadPage(), method, params);
  const auto value = [](const std::string& json) { return Answered(R"({"result":{"value":)" + json + "}}"); };
  if (source == control::ActFunctionSource("probe")) return value(secret ? R"({"text":true,"secret":true})" : R"({"text":true})");
  if (source == control::ActFunctionSource("point") || source == control::ActFunctionSource("recheck")) return value(covered ? R"({"covered":true})" : R"({"x":5,"y":6})");
  if (source == control::ActFunctionSource("under")) return value("{}");
  if (source == control::ActFunctionSource("focus_check")) return value(R"({"same":true,"secret":false})");
  if (source == control::ActFunctionSource("select_all")) return value(R"({"empty":false})");
  control::CdpReply failed;
  failed.error = "No such function.";
  return failed;
}

void PageActVerbs() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  bool covered = false;
  world.host.cdp_answer = base::BindLambdaForTesting(
      [&covered](const std::string& live, const std::string& method, const Json& params) { return AnswerAct(covered, method, params); });
  Check(world.Listen(), "listening");
  auto caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "hello");
  const auto reply = [&caller](const control::Request& request) { return ReplyBytes(*caller, request); };
  const auto sent = [&world](std::string_view method) {
    return std::ranges::count_if(world.host.cdp_sent, [method](const std::string& what) { return what.ends_with(" " + std::string(method)); });
  };
  std::string line = reply(PageRequest("open", Args("url", Json("https://a.example/one"))));
  Check(Has(line, "\"sessionKey\":\"secret-1\""), "a session with a tab: " + line);
  const std::string key = "secret-1";

  // Acting needs the site, and nothing is asked of the page before the answer.
  std::shared_ptr<Asking> asking = AskFor(world, PageRequest("click", Args("selector", Json("#go")), key));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked");
  if (!world.host.prompt) return;
  Check(Has(world.host.prompt->text.title, "https://a.example") && world.host.cdp_sent.empty(), "for the site, and the page is not asked anything yet");
  world.host.Press(control::PromptChoice::kUntilQuit, control::SiteAccess::kAct);
  Check(asking->Outcome().empty(), "click: " + asking->Outcome());
  Check(sent("Input.dispatchMouseEvent") == 3 && sent("DOM.scrollIntoViewIfNeeded") == 1, "moved, pressed, released, once each");
  for (const std::string& what : world.host.cdp_sent) {
    Check(control::IsAllowedPageCdpMethod(what.substr(what.find(' ') + 1)), "sent only what is allowed: " + what);
  }

  Json fill = Args("selector", Json("#name"));
  fill.Set("text", "typed-by-the-script");
  line = reply(PageRequest("fill", fill, key));
  Check(Has(line, "\"ok\":true") && sent("Input.insertText") == 1, "fill: " + line);
  Check(!Has(Read(world.LogFile()), "typed-by-the-script") && Has(Read(world.LogFile()), "\"fill\""), "the log has the verb and never the text");

  Json secret = Args("selector", Json("#password"));
  secret.Set("text", "x");
  line = reply(PageRequest("fill", secret, key));
  Check(Has(line, "\"code\":\"secret_field\"") && sent("Input.insertText") == 1, "a password field is not written: " + line);

  // A call that is refused names no site in the log.
  line = reply(PageRequest("click", Args("selector", Json("@e9")), key));
  std::string log = Read(world.LogFile());
  log.erase(log.find_last_not_of('\n') + 1);
  Check(Has(line, "\"code\":\"unknown_ref\"") && Has(log.substr(log.rfind('\n') + 1), "\"site\":\"\""), "a refused act logs no site: " + log.substr(log.rfind('\n') + 1));

  covered = true;
  line = reply(PageRequest("click", Args("selector", Json("#go")), key));
  Check(Has(line, "\"code\":\"element_covered\"") && sent("Input.dispatchMouseEvent") == 4, "covered: the pointer moved for fill, and nothing is pressed: " + line);
  covered = false;

  // Stop while the page has not answered: the call ends, and nothing more is sent.
  world.host.hold_cdp = true;
  std::shared_ptr<Asking> stopped = AskFor(world, PageRequest("click", Args("selector", Json("#go")), key));
  Check(Until([&] { return !world.host.held_cdp.empty(); }), "a click is under way");
  const size_t before = world.host.cdp_sent.size();
  world.service->StopAllScripts();
  world.host.hold_cdp = false;
  std::vector<base::OnceClosure> held = std::move(world.host.held_cdp);
  world.host.held_cdp.clear();
  for (base::OnceClosure& answer : held) std::move(answer).Run();
  Check(!stopped->Outcome().empty(), "Stop ends the act with an error");
  Check(world.host.cdp_sent.size() <= before + 1 && sent("Input.dispatchMouseEvent") == 4, "and nothing more is pressed");
}

void PageReadVerbs() {
  World world;
  world.host.real_tabs = true;
  world.host.other_open = true;
  world.host.browsing = {{"Default", PageBrowsing()}, {"Profile 1", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}, {"Default", true, false, "9"}};
  ReadPage page;
  world.host.cdp_answer = base::BindLambdaForTesting(
      [&page](const std::string& live, const std::string& method, const Json& params) { return AnswerRead(page, method, params); });
  Check(world.Listen(), "listening");
  auto caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "hello");
  const auto reply = [&caller](const control::Request& request) { return ReplyBytes(*caller, request); };
  const auto ask = [&world](control::Request request) {
    std::shared_ptr<Asking> asking = AskFor(world, std::move(request));
    Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked");
    return asking;
  };
  const auto rest = [&world] { world.clock.Advance(base::Milliseconds(control::kRefusalRestMs)); };
  const auto sent_to = [&world](const std::string& live) {
    return std::ranges::count_if(world.host.cdp_sent, [&live](const std::string& what) { return what.starts_with(live + " "); });
  };
  const auto get = [&](const std::string& verb, const std::string& selector, const std::string& key) {
    return reply(PageRequest(verb, Args("selector", Json(selector)), key));
  };

  std::string line = reply(PageRequest("open", Args("url", Json("https://a.example/one"))));
  Check(Has(line, "\"tab\":\"t1\"") && Has(line, "\"sessionKey\":\"secret-1\""), "a session with a tab: " + line);
  const std::string key = "secret-1";
  const std::string live = "live-page-1";

  // Reading a page needs its site, and Read only is enough. Nothing is asked of the page before the answer.
  std::shared_ptr<Asking> asking = ask(PageRequest("get.text", Args("selector", Json("h1")), key));
  if (!world.host.prompt) return;
  Check(Has(world.host.prompt->text.title, "https://a.example") && world.host.cdp_sent.empty(), "the site is asked for, and the page is not asked anything yet: " + world.host.prompt->text.title);
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asking->Outcome() == "site_not_allowed" && world.host.cdp_sent.empty(), "Not now: nothing is read: " + asking->Outcome());
  rest();
  asking = ask(PageRequest("get.text", Args("selector", Json("h1")), key));
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kRead);
  Check(asking->Outcome().empty() && asking->result && Text(asking->result->data, "text") == "Example Domain", "Read only reads: " + asking->Outcome());
  const int shown = world.host.shown;

  // Every verb, through the page.
  // get html is not in this version: it says so, and nothing is asked of anyone or of the page.
  {
    const size_t before = world.host.cdp_sent.size();
    line = get("get.html", "h1", key);
    Check(Has(line, "\"code\":\"unsupported\"") && Has(line, "not in this version") && !Has(line, "Example Domain") && world.host.cdp_sent.size() == before && world.host.shown == shown,
          "get html: " + line);
  }
  line = get("get.value", "#name", key);
  Check(Has(line, "\"value\":\"alice\""), "get value: " + line);
  line = get("get.value", "#password", key);
  Check(Has(line, "\"code\":\"secret_field\"") && !Has(line, "alice"), "get value of a secret field: " + line);
  Json refused_attribute = Args("selector", Json("a"));
  refused_attribute.Set("name", "value");
  line = reply(PageRequest("get.attr", refused_attribute, key));
  Check(Has(line, "\"code\":\"unsupported\"") && !Has(line, "/more"), "get attr of value: " + line);
  Json attribute = Args("selector", Json("a"));
  attribute.Set("name", "href");
  line = reply(PageRequest("get.attr", attribute, key));
  Check(Has(line, "\"value\":\"/more\""), "get attr: " + line);
  line = reply(PageRequest("get.title", Json::MakeObject(), key));
  Check(Has(line, "\"title\":\"Title of page-1\""), "get title: " + line);
  line = reply(PageRequest("get.url", Json::MakeObject(), key));
  Check(Has(line, "\"url\":\"https://a.example/one\""), "get url: " + line);
  line = get("get.count", "li", key);
  Check(Has(line, "\"count\":3"), "get count: " + line);
  line = get("get.box", "h1", key);
  Check(Has(line, "\"width\":30") && Has(line, "\"height\":40"), "get box: " + line);
  line = get("is.visible", "h1", key);
  Check(Has(line, "\"visible\":true"), "is visible: " + line);
  line = get("is.enabled", "h1", key);
  Check(Has(line, "\"enabled\":false"), "is enabled: " + line);
  line = get("is.checked", "h1", key);
  Check(Has(line, "\"checked\":true"), "is checked: " + line);
  line = get("get.text", "#gone", key);
  Check(Has(line, "\"code\":\"not_found\""), "an element that is not there: " + line);
  Check(world.host.shown == shown, "none of them asked again");

  // Only what the allow-list names is ever sent, and Runtime.enable never.
  for (const std::string& what : world.host.cdp_sent) {
    const std::string method = what.substr(what.find(' ') + 1);
    Check(control::IsAllowedPageCdpMethod(method) && method != "Runtime.enable", "sent only what is allowed: " + what);
  }

  // A selector is parsed against a short grammar, and what is not in it is refused before anyone or the page is asked.
  {
    const size_t before = world.host.cdp_sent.size();
    for (const char* refused : {"[value=x]", "input[VALUE^=a]", "[data-x]", "a[href=/x]", "input:placeholder-shown", "input:valid", ":autofill", "input:-webkit-autofill", "div:has(input)",
                                "a:not(b)", ":is(a,b)", ":where(a)", "li:nth-child(2 of a)", "a\\62", "a/**/b", "svg|a", "a::before", "a:hover"}) {
      line = get("get.text", refused, key);
      Check(Has(line, "\"code\":\"bad_selector\""), std::string("a selector outside the grammar: ") + refused + ": " + line);
    }
    line = get("get.text", "a" + std::string(600, 'b'), key);
    Check(Has(line, "\"code\":\"bad_selector\""), "one that is too long: " + line);
    line = get("get.count", "input:user-valid", key);
    Check(Has(line, "\"code\":\"bad_selector\""), "a count of one: " + line);
    line = get("is.visible", "input:in-range", key);
    Check(Has(line, "\"code\":\"bad_selector\""), "is: " + line);
    line = reply(PageRequest("wait", Args("selector", Json("input:out-of-range")), key));
    Check(Has(line, "\"code\":\"bad_selector\""), "wait: " + line);
    Check(world.host.cdp_sent.size() == before && world.host.shown == shown, "and nothing was sent to the page, or asked");
    for (const char* allowed : {"input:checked", "a[href^=\"http\" i]", "ul > li:nth-child(2n+1)", "h1 + p, #a .b ~ *", "li:last-of-type"}) {
      line = get("get.count", allowed, key);
      Check(!Has(line, "bad_selector"), std::string("a selector in the grammar: ") + allowed + ": " + line);
    }
  }
  // An attribute that is not on the list is refused, whatever the element.
  {
    const size_t before = world.host.cdp_sent.size();
    for (const char* name : {"value", "data-token", "aria-valuenow", "aria-describedby", "onclick", "style"}) {
      Json asked = Args("selector", Json("a"));
      asked.Set("name", name);
      line = reply(PageRequest("get.attr", asked, key));
      Check(Has(line, "\"code\":\"unsupported\""), std::string("an attribute off the list: ") + name + ": " + line);
    }
    Check(world.host.cdp_sent.size() == before, "and the page was not asked");
  }
  // get html, with or without a selector: not in this version.
  {
    const size_t before = world.host.cdp_sent.size();
    line = reply(PageRequest("get.html", Json::MakeObject(), key));
    Check(Has(line, "\"code\":\"unsupported\"") && world.host.cdp_sent.size() == before, "a bare get html: " + line);
  }
  // A page with more elements than may be read is not read: the tree is not asked for.
  {
    page.huge = true;
    const size_t before = world.host.cdp_sent.size();
    line = reply(PageRequest("snapshot", Json::MakeObject(), key));
    Check(Has(line, "\"code\":\"too_large\"") && !Has(line, "Example Domain"), "a page that is too large: " + line);
    Check(std::ranges::none_of(world.host.cdp_sent.begin() + static_cast<std::ptrdiff_t>(before), world.host.cdp_sent.end(),
                               [](const std::string& what) { return Has(what, "Accessibility.getFullAXTree"); }),
          "and the tree was not asked for");
    page.huge = false;
  }
  // A count is cut where it would be slow, and says so.
  {
    page.many = true;
    line = get("get.count", "li", key);
    Check(Has(line, "\"count\":\"10000+\""), "a count that is cut: " + line);
    page.many = false;
  }

  // A snapshot: no field's value is in it, only that it was filled.
  line = reply(PageRequest("snapshot", Json::MakeObject(), key));
  Json snapshot = DataOfLine(line);
  const std::string tree = Text(snapshot, "snapshot");
  Check(Has(tree, "Example Domain") && Has(tree, "More information") && Has(tree, "[filled]") && !Has(line, "alice") && !Has(line, "hunter2"), "a snapshot, with no value in it: " + line);
  Check(Truth(snapshot, "refsValid") && !RefOfRole(snapshot, "link").empty(), "with references: " + line);
  const std::string link = RefOfRole(snapshot, "link");
  line = get("get.text", "@" + link, key);
  Check(Has(line, "\"text\":\"Example Domain\""), "a reference reads: " + line);

  // The snapshot is of this tab: another tab of the session, and another session, have no such reference.
  line = reply(PageRequest("tab.new", Args("url", Json("https://a.example/two")), key));
  Check(Has(line, "\"tab\":\"t2\""), "another tab: " + line);
  size_t asked_of_the_page = world.host.cdp_sent.size();
  line = get("get.text", "@" + link, key);
  Check(Has(line, "\"code\":\"unknown_ref\"") && world.host.cdp_sent.size() == asked_of_the_page, "the other tab does not know it: " + line);
  // The first snapshot of the other tab is numbered on from the first tab's: no number is given to two tabs.
  line = reply(PageRequest("snapshot", Json::MakeObject(), key));
  const std::string second_link = RefOfRole(DataOfLine(line), "link");
  Check(!second_link.empty() && second_link != link, "the other tab's first snapshot has other numbers: " + line);
  line = reply(PageRequest("tab.select", Args("tab", Json("t1")), key));
  line = get("get.text", "@" + link, key);
  Check(Has(line, "\"text\":"), "and the first one still does: " + line);
  line = reply(PageRequest("open", Args("url", Json("https://a.example/other")), std::string(), "another"));
  const std::string other_key = Text(DataOfLine(line), "sessionKey");
  Check(!other_key.empty(), "another session: " + line);
  asked_of_the_page = world.host.cdp_sent.size();
  line = reply(PageRequest("get.text", Args("selector", Json("@" + link)), other_key, "another"));
  Check(Has(line, "\"code\":\"unknown_ref\"") && !world.host.prompt && world.host.cdp_sent.size() == asked_of_the_page,
        "another session's reference is none, before anyone is asked: " + line);
  reply(PageRequest("close", Args("tabs", Json(true)), other_key, "another"));

  // A reference does not outlive its page, and a number is not used for another element.
  world.service->NewDocument(live);
  asked_of_the_page = world.host.cdp_sent.size();
  line = get("get.text", "@" + link, key);
  Check(Has(line, "\"code\":\"unknown_ref\"") && world.host.cdp_sent.size() == asked_of_the_page, "a new document ends it: " + line);
  line = reply(PageRequest("snapshot", Json::MakeObject(), key));
  snapshot = DataOfLine(line);
  Check(RefOfRole(snapshot, "link") != link && !RefOfRole(snapshot, "link").empty(), "the next snapshot numbers on: " + line);
  line = get("get.text", "@" + link, key);
  Check(Has(line, "\"code\":\"unknown_ref\""), "the old number stays unknown: " + line);
  // Going to another page does the same, whatever the browser says.
  const std::string newer = RefOfRole(snapshot, "link");
  reply(PageRequest("open", Args("url", Json("https://a.example/three")), key));
  line = get("get.text", "@" + newer, key);
  Check(Has(line, "\"code\":\"unknown_ref\""), "moving the tab ends it: " + line);

  // A wait that does not end in time is a timeout, and one that does says what it waited for.
  Json waiting = Args("text", Json("Never shown"));
  waiting.Set("timeout", 300);
  line = reply(PageRequest("wait", waiting, key));
  Check(Has(line, "\"code\":\"timeout\""), "wait for text that never comes: " + line);
  page.has_text = true;
  line = reply(PageRequest("wait", waiting, key));
  Check(Has(line, "\"waited\":\"text\""), "wait for text that is there: " + line);
  Json loading = Args("load", Json("load"));
  loading.Set("timeout", 300);
  line = reply(PageRequest("wait", loading, key));
  Check(Has(line, "\"waited\":\"load\""), "wait for the load: " + line);
  // A wait for the network to be idle is not in this version: it says so, and nothing is sent.
  {
    const size_t before = world.host.cdp_sent.size();
    line = reply(PageRequest("wait", Args("load", Json("networkidle")), key));
    Check(Has(line, "\"code\":\"unsupported\"") && world.host.cdp_sent.size() == before, "wait for idle is not in this version: " + line);
  }

  // The log names the verbs and no page text, selector or address.
  const std::string log = Read(world.LogFile());
  Check(Has(log, "\"verb\":\"snapshot\"") && Has(log, "\"verb\":\"get.text\"") && Has(log, "\"verb\":\"wait\""), "the log names the read verbs: " + log);
  Check(Has(log, "\"site\":\"https://a.example\""), "the log names the site: " + log);
  for (const char* secret : {"Example Domain", "More information", "alice", "hunter2", "#gone", "Never shown", "/more", key.c_str()}) {
    Check(!Has(log, secret), std::string("and not ") + secret);
  }

  // A tab in a private window is never touched.
  Check(sent_to("live-" + std::string(kPrivateTab)) == 0, "nothing is asked of a private window's page");
  line = reply(PageRequest("tab.adopt", Args("tab", Json(std::string(kPrivateTab))), key));
  Check(Has(line, "\"code\":\"not_found\"") && sent_to("live-" + std::string(kPrivateTab)) == 0, "and it cannot be handed over to read: " + line);

  // The connection closes while the page is being read: the read ends, and what the page says later does nothing.
  {
    world.host.hold_cdp = true;
    auto other = std::make_unique<Raw>(world.SocketFile());
    Check(!other->Greet(world.Token()).empty(), "a second connection");
    std::string sent;
    control::Serialize(PageRequest("get.text", Args("selector", Json("h1")), key), &sent);
    Check(other->Write(sent + "\n"), "sent");
    Check(Until([&] { return !world.host.held_cdp.empty(); }), "the page is being read");
    other.reset();
    Settle();
    const size_t sent_when_closed = world.host.cdp_sent.size();
    world.host.hold_cdp = false;
    std::vector<base::OnceClosure> late = std::move(world.host.held_cdp);
    world.host.held_cdp.clear();
    for (base::OnceClosure& answer : late) std::move(answer).Run();
    Settle();
    Check(world.host.cdp_sent.size() == sent_when_closed && world.host.reads.empty(), "a read whose connection closed asks the page nothing more, and is closed");
    Check(Has(reply(PageRequest("get.title", Json::MakeObject(), key)), "\"title\""), "the first connection goes on");
  }

  // A wait that polls, whose caller leaves: nothing more is asked of the page, though no answer was held back and the person is not asked about anything.
  {
    page.has_text = false;
    auto other = std::make_unique<Raw>(world.SocketFile());
    Check(!other->Greet(world.Token()).empty(), "a connection that waits");
    Json patient = Args("text", Json("Never shown"));
    patient.Set("timeout", 20000);
    std::string sent;
    control::Serialize(PageRequest("wait", patient, key), &sent);
    Check(other->Write(sent + "\n"), "sent");
    const size_t at_start = world.host.cdp_sent.size();
    Check(Until([&] { return world.host.cdp_sent.size() > at_start + 3; }), "the page is polled");
    other.reset();
    Settle(base::Milliseconds(600));
    const size_t at_close = world.host.cdp_sent.size();
    Settle(base::Milliseconds(1200));
    Check(world.host.cdp_sent.size() == at_close && world.host.reads.empty(), "a wait whose caller left stops asking the page, and is closed");
  }

  // The tab goes to another site while a wait is under way: it ends there, and the log says the site that was allowed.
  {
    const auto waits_logged = [&world] {
      const std::string text = Read(world.LogFile());
      size_t count = 0;
      for (size_t at = text.find("\"verb\":\"wait\""); at != std::string::npos; at = text.find("\"verb\":\"wait\"", at + 1)) ++count;
      return count;
    };
    const size_t logged = waits_logged();
    control::TabFacts* const tab = world.host.Live(live);
    Check(tab != nullptr, "the tab is listed");
    if (tab) {
      const std::string was = tab->url;
      world.host.hold_cdp = true;
      Json patient = Args("text", Json("Never shown"));
      patient.Set("timeout", 20000);
      const std::shared_ptr<Asking> watching = AskFor(world, PageRequest("wait", patient, key));
      Check(Until([&] { return !world.host.held_cdp.empty(); }), "the wait is asking the page");
      tab->url = "https://b.example/elsewhere";
      world.host.hold_cdp = false;
      std::vector<base::OnceClosure> late = std::move(world.host.held_cdp);
      world.host.held_cdp.clear();
      for (base::OnceClosure& answer : late) std::move(answer).Run();
      Check(watching->Outcome() == "site_not_allowed", "the wait ends at the other site: " + watching->Outcome());
      const size_t sent_at_end = world.host.cdp_sent.size();
      Settle(base::Milliseconds(600));
      Check(world.host.cdp_sent.size() == sent_at_end && world.host.reads.empty(), "and the page of the other site is not asked");
      Check(Until([&] { return waits_logged() > logged; }), "the call is logged");
      const std::string after = Read(world.LogFile());
      Check(Has(after, "\"site\":\"https://a.example\"") && !Has(after, "b.example"), "with the site that was allowed, not where the tab went: " + after);
      tab->url = was;
    }
  }

  // The page has another document while it is read: what was read is not given, and the page is not asked more.
  {
    world.host.hold_cdp = true;
    const std::shared_ptr<Asking> replaced = AskFor(world, PageRequest("get.text", Args("selector", Json("h1")), key));
    Check(Until([&] { return !world.host.held_cdp.empty(); }), "the page is being read, and is replaced");
    world.service->NewDocument(live);
    const size_t sent_at_replace = world.host.cdp_sent.size();
    world.host.hold_cdp = false;
    std::vector<base::OnceClosure> late = std::move(world.host.held_cdp);
    world.host.held_cdp.clear();
    for (base::OnceClosure& answer : late) std::move(answer).Run();
    Check(replaced->Outcome() == "navigation_failed", "a read of a page that was replaced is not given: " + replaced->Outcome());
    Settle();
    const auto asked_since = [&world](size_t from) {
      return std::ranges::count_if(world.host.cdp_sent.begin() + static_cast<std::ptrdiff_t>(from), world.host.cdp_sent.end(),
                                   [](const std::string& what) { return !what.ends_with("Runtime.releaseObjectGroup"); });
    };
    Check(asked_since(sent_at_replace) == 0, "and the new page is not asked for it");
  }

  // A wait is for the document it began on: the same site, loaded again, ends it at once.
  {
    page.has_text = false;
    world.host.hold_cdp = true;
    Json slow_wait = Args("text", Json("Never shown"));
    slow_wait.Set("timeout", 20000);
    const std::shared_ptr<Asking> reloading = AskFor(world, PageRequest("wait", slow_wait, key));
    Check(Until([&] { return !world.host.held_cdp.empty(); }), "the wait is asking the page");
    world.service->NewDocument(live);
    ++world.host.documents[live];
    world.host.hold_cdp = false;
    std::vector<base::OnceClosure> late = std::move(world.host.held_cdp);
    world.host.held_cdp.clear();
    for (base::OnceClosure& answer : late) std::move(answer).Run();
    Check(reloading->Outcome() == "navigation_failed", "a reload of the same site ends the wait: " + reloading->Outcome());
    const size_t sent_at_end = world.host.cdp_sent.size();
    Settle(base::Milliseconds(600));
    Check(world.host.cdp_sent.size() == sent_at_end && world.host.reads.empty(), "and the new document is not asked, and the read is closed");
  }

  // The client sends for a read only while the tab has the document the read began on: the page changes between two steps, and the browser is not told yet.
  {
    world.host.hold_cdp = true;
    const std::shared_ptr<Asking> between = AskFor(world, PageRequest("get.text", Args("selector", Json("h1")), key));
    Check(Until([&] { return !world.host.held_cdp.empty(); }), "the page is being read");
    ++world.host.documents[live];
    const size_t sent_at_change = world.host.cdp_sent.size();
    const size_t moved_before = world.host.moved_sends;
    world.host.hold_cdp = false;
    std::vector<base::OnceClosure> late = std::move(world.host.held_cdp);
    world.host.held_cdp.clear();
    for (base::OnceClosure& answer : late) std::move(answer).Run();
    Check(between->Outcome() == "navigation_failed", "the next step finds another document: " + between->Outcome());
    Check(world.host.cdp_sent.size() == sent_at_change && world.host.moved_sends > moved_before, "and was not sent");
    Check(std::ranges::find(world.host.closed_reads, world.host.last_read) != world.host.closed_reads.end() && world.host.reads.empty(), "the read was closed");
  }

  // A navigation to another document under way: nothing is read, nothing is sent.
  {
    world.host.navigating = true;
    const size_t before = world.host.cdp_sent.size();
    line = get("get.text", "h1", key);
    Check(Has(line, "\"code\":\"navigation_failed\"") && world.host.cdp_sent.size() == before, "a page that is going elsewhere is not read: " + line);
    world.host.navigating = false;
  }

  // The tab goes to another address of the same site while a read is under way: it goes on. (To another site, it ends: above.)
  {
    control::TabFacts* const tab = world.host.Live(live);
    Check(tab != nullptr, "the tab is listed");
    if (tab) {
      const std::string was = tab->url;
      world.host.hold_cdp = true;
      const std::shared_ptr<Asking> going = AskFor(world, PageRequest("get.text", Args("selector", Json("h1")), key));
      Check(Until([&] { return !world.host.held_cdp.empty(); }), "the page is being read");
      tab->url = "https://a.example/another/path";
      world.host.hold_cdp = false;
      std::vector<base::OnceClosure> late = std::move(world.host.held_cdp);
      world.host.held_cdp.clear();
      for (base::OnceClosure& answer : late) std::move(answer).Run();
      Check(going->Outcome().empty(), "the same site, the same document: the read goes on: " + going->Outcome());
      tab->url = was;
    }
  }

  // Stop on the tab while it is read: the call ends, and what the page says later does nothing.
  {
    world.host.hold_cdp = true;
    const std::shared_ptr<Asking> reading = AskFor(world, PageRequest("snapshot", Json::MakeObject(), key));
    Check(Until([&] { return !world.host.held_cdp.empty(); }), "the page is being read");
    world.service->StopTab(live, "https://a.example");
    Check(reading->Outcome() == "tab_gone", "Stop ends the read: " + reading->Outcome());
    const size_t sent_when_stopped = world.host.cdp_sent.size();
    world.host.hold_cdp = false;
    std::vector<base::OnceClosure> late = std::move(world.host.held_cdp);
    world.host.held_cdp.clear();
    for (base::OnceClosure& answer : late) std::move(answer).Run();
    Settle();
    Check(world.host.cdp_sent.size() == sent_when_stopped && world.host.reads.empty(), "a read that was stopped asks the page nothing more, and is closed");
  }
  // And Stop takes what was allowed with it.
  rest();
  line = reply(PageRequest("open", Args("url", Json("https://a.example/four")), key));
  asking = ask(PageRequest("get.title", Json::MakeObject(), key));
  world.host.Press(control::PromptChoice::kNotNow);
  Check(asking->Outcome() == "site_not_allowed", "the site is asked for again after Stop: " + asking->Outcome());
}

// A call that waits for the stored grants is of the session and the tab it was sent for: it makes no session anew, and goes to no other tab.
void CallsThatWaitForGrants() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  Check(world.Listen(), "listening");
  const std::shared_ptr<Asking> asked = AskFor(world, ListRequest("tabs.list", Args("urls", Json(true))));
  Check(Until([&] { return world.host.prompt.has_value(); }), "asked");
  world.host.Press(control::PromptChoice::kAlways);
  Check(asked->Outcome().empty(), "allowed always");
  Check(Until([&] { return world.keys->kept().has_value() && Exists(world.GrantsFile()); }), "saved");
  Settle();
  world.keys->HoldUp();
  world.service.reset();
  Settle();
  world.hold = base::Seconds(3);
  Check(world.Listen() && !world.service->grants().loaded(), "started, and the system has not answered");

  const auto call = [&world](const std::string& verb, const Json& args) {
    const std::shared_ptr<Asking> answer = AskFor(world, PageRequest(verb, args));
    Check(answer->Outcome().empty(), verb + ": " + answer->Outcome());
  };
  call("tab.new", Args("url", Json("https://r.example/1")));
  call("tab.new", Args("url", Json("https://r.example/2")));
  const auto went = [&world](const std::string& url) {
    return std::ranges::any_of(world.host.navigations, [&url](const std::string& what) { return Has(what, url); }) ||
           std::ranges::any_of(world.host.acted, [&url](const std::string& what) { return Has(what, url); });
  };
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  const auto send = [&caller](const std::string& url) {
    std::string sent;
    control::Serialize(PageRequest("open", Args("url", Json(url))), &sent);
    Check(caller.Write(sent + "\n"), "open");
    Settle(base::Milliseconds(300));
  };
  send("https://r.example/3");
  call("tab.close", Args("tab", Json("t2")));
  std::string line = caller.Line().value_or(std::string());
  Check(Has(line, "The session's tab changed while the call waited.") && !went("r.example/3"), "a call that waited acts on no other tab: " + line);

  send("https://r.example/4");
  call("close", Json::MakeObject());
  line = caller.Line(base::Milliseconds(1500)).value_or(std::string());
  Check(Has(line, "The session this was asked for has ended."), "a waiting call is answered when its session ends: " + line);
  Settle(base::Seconds(3));
  Check(!went("r.example/4") && world.host.sessions == 0, "and makes no session anew");
  // A throwaway session needs nothing of what is stored.
  Json isolated = Args("url", Json("https://t.example/"));
  isolated.Set("isolated", true);
  const std::shared_ptr<Asking> at_once = AskFor(world, PageRequest("open", isolated, std::string(), "check"));
  Check(at_once->Outcome().empty() && !at_once->held->load() && !world.service->grants().loaded(), "a throwaway session does not wait: " + at_once->Outcome());
  Check(AskFor(world, PageRequest("get.title", Json::MakeObject(), std::string(), "check"))->Outcome().empty(), "nor does what it shows");
  // A call for a session of the person's Profile waits, and a throwaway one takes the name meanwhile: the call is not done in it.
  std::string named;
  control::Serialize(PageRequest("open", Args("url", Json("https://r.example/5")), std::string(), "named"), &named);
  Check(caller.Write(named + "\n"), "open");
  Settle(base::Milliseconds(300));
  Check(AskFor(world, PageRequest("open", isolated, std::string(), "named"))->Outcome().empty(), "a throwaway session of the same name");
  world.keys->Answer();
  line = caller.Line().value_or(std::string());
  Check(Has(line, "another one now") && !went("r.example/5"), "what waited for the other is not done in it: " + line);
}

// A call the person allowed, whose grant ends before it runs, is refused. Two calls of one script session wait on one question; the first of them takes long.
void AnAllowThatEndsBeforeTheCallRuns() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "the grants are read");
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  const std::string line = ReplyBytes(caller, PageRequest("tab.new", Args("url", Json("https://w.example/")), std::string(), "pair"));
  Check(Has(line, "\"sessionKey\":\"secret-1\""), "a session: " + line);
  const std::string key = "secret-1";

  const std::shared_ptr<Asking> first = AskFor(world, PageRequest("reload", Json::MakeObject(), key, "pair"));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked");
  const std::shared_ptr<Asking> second = AskFor(world, PageRequest("reload", Json::MakeObject(), key, "pair"));
  Check(Until([&] { return second->held->load(); }), "the second call waits on the same question");
  // The first call is let through, and the time it takes goes past what a session's allow lasts.
  bool slow = false;
  world.host.on_navigate = base::BindLambdaForTesting([&] {
    if (std::exchange(slow, true)) return;
    world.clock.Advance(base::Milliseconds(control::kSessionGrantIdleMs));
  });
  const size_t moves = world.host.navigations.size();
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(first->Outcome().empty() && world.host.navigations.size() == moves + 1, "the first goes: " + first->Outcome());
  const std::string said = second->Outcome();
  Check(second->result && second->result->error && Has(second->result->error->message, "changed after it was asked for") && world.host.navigations.size() == moves + 1,
        "the second is refused as changed, and is not asked again: " + said);
  Check(!world.host.prompt, "with no question left on screen");
  if (world.host.prompt) world.host.Press(control::PromptChoice::kNotNow);
  world.host.on_navigate.Reset();
}

// A call that the grants let through is looked at once more as it runs: when its tab shows another site by then, what it was let through by does not cover
// it. It goes back to waiting and the person is asked about the site it shows now, and what they allow is for that one.
void ACallWhoseTabMovedBeforeItRan() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "the grants are read");
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  const std::string line = ReplyBytes(caller, PageRequest("tab.new", Args("url", Json("https://x.example/")), std::string(), "moving"));
  Check(Has(line, "\"sessionKey\":\"secret-1\""), "a session: " + line);
  const std::string key = "secret-1";
  const std::string live = "live-page-" + base::NumberToString(world.host.pages_made);

  // The site is allowed for the session.
  const std::shared_ptr<Asking> allowing = AskFor(world, PageRequest("reload", Json::MakeObject(), key, "moving"));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked about the site");
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(allowing->Outcome().empty(), "allowed for the session: " + allowing->Outcome());

  // The next call is let through by that, and the tab is on another site when the call is looked at to run.
  const size_t moves = world.host.navigations.size();
  const int shown = world.host.shown;
  int looks = 0;
  world.host.on_looked = base::BindLambdaForTesting([&] {
    if (++looks != 2) return;  // the first look is the call's own, as it arrives
    if (control::TabFacts* const tab = world.host.Live(live)) tab->url = "https://y.example/";
  });
  const std::shared_ptr<Asking> moved = AskFor(world, PageRequest("reload", Json::MakeObject(), key, "moving"));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked about the site it shows now");
  Check(world.host.prompt && Has(world.host.prompt->text.title, "https://y.example") && world.host.shown == shown + 1 && world.host.navigations.size() == moves,
        "and nothing is done on what was allowed for the other");
  world.host.on_looked.Reset();
  if (world.host.prompt) world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(moved->Outcome().empty() && world.host.navigations.size() == moves + 1 && Has(world.host.navigations.back(), "reload " + live),
        "what they allow is for that site and that tab: " + moved->Outcome());
}

// ---- A page that a script's click opened ----

// What the browser does with one (BrowserControlHost::TakePage), from the first look on: the tab is there, and the service is told.
void OpenedByAScript() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  world.host.cdp_answer = base::BindLambdaForTesting([](const std::string& live, const std::string& method, const Json& params) { return AnswerAct(false, method, params); });
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "the grants are read");
  auto caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "hello");
  const auto reply = [&caller](const control::Request& request) { return ReplyBytes(*caller, request); };
  // The page makes a tab, as Chromium does before it says so.
  const auto page_opens = [&world](const std::string& id, const std::string& url) {
    control::TabFacts tab;
    tab.id = id;
    tab.live = "live-" + id;
    tab.url = url;
    tab.title = "Secret title";
    for (control::WindowTabs& window : world.host.browsing["Default"].windows) {
      if (window.id == "7") window.tabs.push_back(tab);
    }
    return tab.live;
  };
  const auto holds = [&world](const std::string& live) { return std::ranges::count(world.host.held, live) == 1; };

  Check(!world.service->MayTakeOpened("live-page-1"), "with no session, nothing is taken");
  std::string line = reply(PageRequest("open", Args("url", Json("https://a.example/one"))));
  Check(Has(line, "\"sessionKey\":\"secret-1\""), "a session with a tab: " + line);
  const std::string key = "secret-1";
  const std::string from = "live-page-" + base::NumberToString(world.host.pages_made);
  std::shared_ptr<Asking> asking = AskFor(world, PageRequest("click", Args("selector", Json("#go")), key));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked for the site");
  if (!world.host.prompt) return;
  world.host.Press(control::PromptChoice::kUntilQuit, control::SiteAccess::kAct);
  Check(asking->Outcome().empty(), "click: " + asking->Outcome());

  Check(world.service->MayTakeOpened(from) && !world.service->MayTakeOpened("live-elsewhere"), "from the session's tab, and from no other");
  const std::string opened = page_opens("opened", "https://b.example/private?q=1");
  Check(!world.service->TakeOpened("live-elsewhere", opened, "opened") && !holds(opened), "not from a tab no session holds");
  Check(world.service->TakeOpened(from, opened, "opened") && holds(opened) && holds(from), "it is held at once, with the tab it came from");
  Check(!world.service->TakeOpened(from, opened, "opened"), "and once");
  line = reply(PageRequest("tab.list", Json::MakeObject(), key));
  Check(Has(line, "\"t2\"") && Has(line, "a.example"), "it has a number, beside a tab whose site was allowed: " + line);
  Check(!Has(line, "b.example") && !Has(line, "Secret title"), "and shows neither address nor title of a site that was not: " + line);
  Check(Has(reply(PageRequest("get.url", Json::MakeObject(), key)), "a.example"), "the active tab is the same");

  // Its own site is asked about.
  Check(Has(reply(PageRequest("tab.select", Args("tab", Json("t2")), key)), "\"ok\":true"), "it can be made the active one");
  const size_t sent = world.host.cdp_sent.size();
  asking = AskFor(world, PageRequest("click", Args("selector", Json("#go")), key));
  Check(Until([&] { return world.host.prompt.has_value(); }), "an act there is asked for");
  Check(world.host.prompt && Has(world.host.prompt->text.title, "https://b.example") && world.host.cdp_sent.size() == sent, "for its own site, and nothing is sent before");
  if (world.host.prompt) world.host.Press(control::PromptChoice::kNotNow);
  Check(!asking->Outcome().empty() && world.host.cdp_sent.size() == sent, "refused: nothing is sent: " + asking->Outcome());

  // Stop on it takes it back alone, and nothing is taken from it any more.
  const std::string second = page_opens("second", "https://c.example/");
  Check(world.service->TakeOpened(opened, second, "second") && holds(second), "it may open one too");
  world.service->StopTab(second, "https://c.example");
  Check(!holds(second) && holds(opened) && holds(from) && !world.service->MayTakeOpened(second), "Stop takes that tab back");

  // Up to the bound, and past it the page is the person's.
  size_t made = 0;
  while (made < 2 * control::kMaxTabsToJoin && world.service->MayTakeOpened(from)) {
    const std::string id = "more-" + base::NumberToString(++made);
    const std::string live = page_opens(id, "https://b.example/" + id);
    Check(world.service->TakeOpened(from, live, id), "one more");
  }
  Check(world.host.held.size() == control::kMaxTabsToJoin, "as many as may join");
  const std::string past = page_opens("past", "https://b.example/past");
  Check(!world.service->TakeOpened(from, past, "past") && !holds(past), "and not one more");

  // `close --tabs` closes them with the ones the session opened, and leaves what it does not hold.
  line = reply(PageRequest("close", Args("tabs", Json(true)), key));
  Check(Has(line, "\"ok\":true") && world.host.held.empty() && !world.host.Live(from) && !world.host.Live(opened), "close: " + line);
  Check(world.host.Live(second) && world.host.Live(past), "a tab that was taken back, and one that never was the session's, stay");
  Check(!world.service->MayTakeOpened(from), "with the session over, nothing is taken");

  // A throwaway session's are found by their place, not told of here.
  Json isolated = Args("url", Json("https://t.example/"));
  isolated.Set("isolated", true);
  reply(PageRequest("open", isolated, std::string(), "check"));
  const std::string throwaway = "live-page-" + base::NumberToString(world.host.pages_made);
  Check(holds(throwaway) && !world.service->MayTakeOpened(throwaway), "not in a throwaway session");
  world.service->StopAllScripts();
}

// ---- Throwaway sessions ----

// What a page of the throwaway sessions says to a script of the caller's.
control::CdpReply AnswerEval(const std::string& method, const Json& params) {
  if (method == "Page.captureScreenshot") return Answered(R"({"data":"cGljdHVyZQ=="})");
  if (method != "Runtime.evaluate") return AnswerRead(ReadPage(), method, params);
  const Json* const expression = params.Get("expression");
  if (expression && expression->is_string() && expression->as_string() == "throw") {
    return Answered(R"({"result":{"type":"object"},"exceptionDetails":{"text":"Uncaught","exception":{"type":"object","description":"Error: no"}}})");
  }
  return Answered(R"({"result":{"type":"number"},"resultJson":"42"})");
}

void ThrowawaySessions() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  world.host.cdp_answer =
      base::BindLambdaForTesting([](const std::string& live, const std::string& method, const Json& params) { return AnswerEval(method, params); });
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "the grants are read");
  auto caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "hello");
  const auto reply = [&caller](const control::Request& request) { return ReplyBytes(*caller, request); };
  const auto evaluated = [&world] {
    return std::ranges::count_if(world.host.cdp_sent, [](const std::string& what) { return what.ends_with(" Runtime.evaluate"); });
  };
  const auto isolated = [](const std::string& url) {
    Json args = Args("url", Json(url));
    args.Set("isolated", true);
    return args;
  };
  const Json script = Args("script", Json("document.cookie /*what-a-script-says*/"));
  using Places = std::vector<std::string>;

  // In the person's Profile, eval is refused whatever is granted, and nobody is asked for it.
  std::string line = reply(PageRequest("eval", script));
  Check(Has(line, "\"code\":\"eval_not_allowed\"") && !world.host.prompt, "with no session: " + line);
  line = reply(PageRequest("open", Args("url", Json("https://a.example/"))));
  Check(Has(line, "\"sessionKey\":\"secret-1\""), "a session in the Profile: " + line);
  std::shared_ptr<Asking> asking = AskFor(world, PageRequest("click", Args("selector", Json("#go")), "secret-1"));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked for the site");
  if (world.host.prompt) world.host.Press(control::PromptChoice::kUntilQuit, control::SiteAccess::kAct);
  asking->Outcome();
  line = reply(PageRequest("eval", script, "secret-1"));
  Check(Has(line, "\"code\":\"eval_not_allowed\"") && !world.host.prompt && evaluated() == 0, "with the site allowed until the browser quits: " + line);
  // A picture of a page needs the site as a read does.
  line = reply(PageRequest("screenshot", Json::MakeObject(), "secret-1"));
  Check(Has(line, "\"png\":\"cGljdHVyZQ==\"") && !world.host.prompt && world.host.cdp_sent.back().ends_with(" Page.captureScreenshot"), "a picture of a site that was allowed: " + line);
  line = reply(PageRequest("open", isolated("https://t.example/"), "secret-1"));
  Check(Has(line, "\"code\":\"bad_args\"") && world.host.places.empty(), "a session of the Profile does not become a throwaway one: " + line);

  // A throwaway session: a place, a window and a tab of its own. No site is asked about.
  const int shown = world.host.shown;
  line = reply(PageRequest("open", isolated("https://t.example/one?q=word"), std::string(), "check"));
  Check(Has(line, "\"tab\":\"t1\"") && Has(line, "\"isolated\":true") && world.host.places == Places{"Default/isolated-1"} && world.host.sessions == 2,
        "--isolated starts one: " + line);
  Check(world.host.acted.back() == "open Default/isolated-1 new [] https://t.example/one?q=word background", "in a window of its own: " + world.host.acted.back());
  const std::string first = "live-page-" + base::NumberToString(world.host.pages_made);
  line = reply(PageRequest("eval", script, std::string(), "check"));
  Check(Has(line, "\"resultJson\":\"42\"") && evaluated() == 1 && world.host.cdp_sent.back() == first + " Runtime.evaluate", "eval runs there: " + line);
  line = reply(PageRequest("eval", Args("script", Json("throw")), std::string(), "check"));
  Check(Has(line, "\"code\":\"eval_failed\"") && Has(line, "Error: no"), "what it throws is said: " + line);
  line = reply(PageRequest("reload", Json::MakeObject(), std::string(), "check"));
  Check(Has(line, "\"loaded\":true"), "a page verb goes to it by its name alone: " + line);
  line = reply(PageRequest("get.url", Json::MakeObject(), std::string(), "check"));
  Check(Has(line, "https://t.example/one?q=word"), "and shows it whole: " + line);
  line = reply(PageRequest("screenshot", Json::MakeObject(), std::string(), "check"));
  Check(Has(line, "\"png\":\"cGljdHVyZQ==\""), "and a picture of it is given: " + line);
  Check(world.host.shown == shown && !world.host.prompt, "nobody is asked for any of it");
  line = reply(PageRequest("tab.adopt", Args("tab", Json(kToday)), std::string(), "check"));
  Check(Has(line, "\"code\":\"bad_args\"") && !world.host.prompt, "it takes no tab of the person's: " + line);
  line = reply(PageRequest("eval", script, "secret-1"));
  Check(Has(line, "\"code\":\"eval_not_allowed\""), "and lets no other session run a script: " + line);

  // The log says what it was, and neither where nor what ran.
  std::string log = Read(world.LogFile());
  Check(Has(log, "\"throwaway\":true") && Has(log, "\"verb\":\"eval\""), "the log says a throwaway session ran one: " + log);
  Check(!Has(log, "t.example") && !Has(log, "what-a-script-says") && !Has(log, "cGljdHVyZQ"), "with no address of it and nothing of the script or of a picture: " + log);

  // Nothing of it is in what a script is told of the person's windows.
  const Json lists = DataOfLine(reply(PageRequest("tab.list")));
  Check(!Has(Written(lists), "t.example"), "another session's list does not show it");

  // A page of it opens another tab: it is the session's. The last tab closed ends the session.
  const std::string place = "Default/isolated-1";
  control::TabFacts popup;
  popup.id = "popup";
  popup.live = "live-popup";
  popup.url = "https://t.example/popup";
  world.host.browsing[place].windows.front().tabs.push_back(popup);
  world.service->ThrowawayChanged(place, /*open=*/true);
  Check(std::ranges::count(world.host.held, std::string("live-popup")) == 1, "a tab its page opened is held");
  line = reply(PageRequest("tab.list", Json::MakeObject(), std::string(), "check"));
  Check(Has(line, "\"t2\""), "and has a number: " + line);
  // Refused before its place is looked for: by the picker of a split view, and by a wrong word, which comes before the Profile is known.
  world.host.split_picker = true;
  line = reply(PageRequest("open", Args("url", Json("https://t.example/picker")), std::string(), "check"));
  world.host.split_picker = false;
  Check(Has(line, "\"code\":\"busy\""), "refused while a picker shows: " + line);
  Json wrong = Args("url", Json("https://t.example/wrong"));
  wrong.Set("nothing", true);
  line = reply(PageRequest("open", wrong, std::string(), "check"));
  Check(Has(line, "\"code\":\"bad_args\""), "refused for what it says: " + line);
  world.host.browsing[place].windows.front().tabs.clear();
  world.service->ThrowawayChanged(place, /*open=*/true);
  Check(world.host.places.empty() && world.host.sessions == 1, "with its last tab the session ends, and its context with it");
  line = reply(PageRequest("eval", script, std::string(), "check"));
  Check(Has(line, "\"code\":\"tab_gone\"") && Has(line, "has ended"), "its script is told: " + line);
  const size_t acted = world.host.acted.size();
  line = reply(PageRequest("open", Args("url", Json("https://t.example/two")), std::string(), "check"));
  Check(Has(line, "\"code\":\"tab_gone\"") && world.host.acted.size() == acted, "and does not go on in the person's Profile: " + line);
  Check(Has(reply(PageRequest("close", Json::MakeObject(), std::string(), "check")), "\"ok\":true"), "close takes note");
  line = reply(PageRequest("open", Args("url", Json("https://a.example/two")), std::string(), "check"));
  Check(Has(line, "\"tab\":\"t1\"") && world.host.places.empty(), "then the name is free: " + line);
  // No call that names it has said where it wanted to go, not even one that did not say --isolated and was refused. One in the Profile does.
  log = Read(world.LogFile());
  Check(!Has(log, "t.example"), "no address of any call that named it: " + log);
  const std::string in_profile = log.substr(log.rfind('\n', log.size() - 2) + 1);
  Check(Has(in_profile, "\"session\":\"check\"") && Has(in_profile, "https://a.example") && !Has(in_profile, "throwaway"), "and with the name free the log says the site: " + in_profile);
  reply(PageRequest("close", Json::MakeObject(), std::string(), "check"));

  // A place is never used twice, and its window's end is the session's.
  line = reply(PageRequest("tab.new", isolated("https://t.example/three"), std::string(), "again"));
  Check(world.host.places == Places{"Default/isolated-2"}, "the next is another place: " + line);
  world.service->ThrowawayChanged(place, /*open=*/false);
  Check(world.host.places == Places{"Default/isolated-2"}, "what is said of a place that has ended ends no other");
  world.service->ThrowawayChanged("Default/isolated-2", /*open=*/false);
  Check(world.host.places.empty(), "its window closed: it ends");

  // Stop on one tab ends all of it, with a script that is running in it.
  reply(PageRequest("tab.new", isolated("https://t.example/four"), std::string(), "stopped"));
  reply(PageRequest("tab.new", Args("url", Json("https://t.example/five")), std::string(), "stopped"));
  const std::string last = "live-page-" + base::NumberToString(world.host.pages_made);
  Check(world.host.places.size() == 1 && std::ranges::count(world.host.held, last) == 1, "two tabs of one throwaway session");
  world.host.hold_cdp = true;
  asking = AskFor(world, PageRequest("eval", script, std::string(), "stopped"));
  Check(Until([&] { return !world.host.held_cdp.empty(); }), "a script is running");
  world.service->StopTab(last, "https://t.example");
  Check(world.host.places.empty() && !std::ranges::count(world.host.held, last), "Stop ends the whole session");
  Check(!asking->Outcome().empty() && world.host.reads.empty(), "and the script's call: " + asking->Outcome());
  world.host.hold_cdp = false;
  world.host.held_cdp.clear();

  // Stop all, and the channel turned off.
  reply(PageRequest("tab.new", isolated("https://t.example/six"), std::string(), "all"));
  Check(world.host.places.size() == 1, "one more");
  world.service->StopAllScripts();
  Check(world.host.places.empty() && world.host.sessions == 0, "Stop all ends it");
  Check(world.Listen(), "listening");
  caller = std::make_unique<Raw>(world.SocketFile());
  Check(!caller->Greet(world.Token()).empty(), "hello again");
  reply(PageRequest("tab.new", isolated("https://t.example/seven"), std::string(), "off"));
  Check(world.host.places.size() == 1, "and one more");
  world.Switch(false);
  Check(Until([&] { return world.host.places.empty() && world.host.sessions == 0; }), "the channel turned off ends it");

  Check(std::ranges::none_of(world.host.cdp_sent, [&](const std::string& what) { return Has(what, "live-page-1 Runtime.evaluate"); }),
        "no script of a caller's was sent to the page in the Profile");
}

// "Stop this script" in Settings: the connections, the page sessions and the grants of one run of the log, and nothing of another run's.
void StopOneScript() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  Check(world.Listen(), "listening");
  const auto of = [](const char* cause, control::Request request) {
    request.cause = cause;
    return request;
  };
  const control::ScriptRun one{"r-one", 0}, two{"r-two", 0};
  Raw first(world.SocketFile()), second(world.SocketFile());
  Check(!first.Greet(world.Token()).empty() && !second.Greet(world.Token()).empty(), "two scripts");
  Check(!world.service->HasScript(one), "nothing is known of a script that has asked for nothing");
  std::string line = ReplyBytes(first, of("r-one", PageRequest("open", Args("url", Json("https://a.example/one")), std::string(), "one")));
  Check(Has(line, "\"sessionKey\":\"secret-1\"") && world.host.sessions == 1, "the first has a session: " + line);
  line = ReplyBytes(second, of("r-two", PageRequest("open", Args("url", Json("https://b.example/two")), std::string(), "two")));
  Check(Has(line, "\"sessionKey\"") && world.host.sessions == 2, "and the second: " + line);
  Check(world.service->HasScript(one) && world.service->HasScript(two), "both can be stopped");

  // Allowed for its session, by another connection of the same run, as each call of the tool is one.
  std::shared_ptr<Asking> asking = AskFor(world, of("r-one", PageRequest("reload", Json::MakeObject(), "secret-1", "one")));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked");
  if (!world.host.prompt) return;
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kAct);
  Check(asking->Outcome().empty() && world.service->grants().gate().Granted().size() == 1, "and allows it for the session: " + asking->Outcome());
  // And a question that is on screen.
  world.host.Listed("7", "page-1")->url = "https://c.example/";
  asking = AskFor(world, of("r-one", PageRequest("reload", Json::MakeObject(), "secret-1", "one")));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked about another site");

  const std::string said = world.service->StopScript(one);
  Check(said == control::ScriptStoppedText(2, 1), "what it says: " + said);
  Check(!world.host.prompt && world.service->grants().gate().Granted().empty(), "its question and its grant are gone at once");
  Check(world.host.sessions == 1 && world.host.held == std::vector<std::string>{"live-page-2"}, "its session has ended, and the other's goes on");
  Check(world.host.Listed("7", "page-1") != nullptr, "its tab stays open");
  Check(first.Closed(), "its connection is closed");
  Check(!asking->Outcome().empty(), "and its call ends");
  Check(second.Open() && Has(ReplyBytes(second, of("r-two", PageRequest("tab.list", Json::MakeObject(), std::string(), "two"))), "\"ok\":true"), "the other script goes on");
  Check(!world.service->HasScript(one) && world.service->HasScript(two), "there is nothing left of the first");
  Check(world.service->StopScript(one) == control::ScriptStoppedText(0, 0), "a second press says so");

  // A request that is on its way when Stop is pressed acts on nothing.
  Raw third(world.SocketFile());
  Check(!third.Greet(world.Token()).empty() && Has(ReplyBytes(third, of("r-three", PageRequest("tab.list"))), "\"ok\":true"), "a third script");
  // On another connection of it too, which has asked for nothing yet.
  Raw fourth(world.SocketFile());
  Check(!fourth.Greet(world.Token()).empty(), "the third script's second connection");
  // The first posts under another cause, which its connection does not save.
  std::string posted, other;
  control::Serialize(of("r-other", PageRequest("tab.new", Args("url", Json("https://i.example/")), std::string(), "three")), &other);
  control::Serialize(of("r-three", PageRequest("tab.new", Args("url", Json("https://h.example/")), std::string(), "three")), &posted);
  const size_t done = world.host.acted.size();
  Check(third.Write(other + "\n") && fourth.Write(posted + "\n"), "sent");
  std::this_thread::sleep_for(std::chrono::milliseconds(500));  // this thread runs nothing meanwhile
  world.service->StopScript({"r-three", 0});
  Settle(base::Seconds(1));
  Check(world.host.acted.size() == done && world.host.sessions == 1, "a request posted before the stop acts on nothing");
  Check(third.Closed() && fourth.Closed(), "and both its connections close");
  // The stop is over: the same script may connect again.
  Raw again(world.SocketFile());
  Check(!again.Greet(world.Token()).empty() && Has(ReplyBytes(again, of("r-three", PageRequest("tab.list"))), "\"ok\":true"), "which may connect again");

  // Reading only, answered to an ask to control: nothing of the call runs, and what was allowed is still this script's to stop.
  const control::ScriptRun reader{"r-reader", 0};
  asking = AskFor(world, of("r-reader", PageRequest("reload", Json::MakeObject(), "secret-2", "two")));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked about the other session");
  if (!world.host.prompt) return;
  world.host.Press(control::PromptChoice::kOnce, control::SiteAccess::kRead);
  Check(asking->Outcome() == "site_not_allowed" && world.service->grants().gate().Granted().size() == 1, "reading alone is allowed: " + asking->Outcome());
  Settle(base::Seconds(1));  // the call's connection closes
  Check(world.service->HasScript(reader), "and there is a Stop for it");
  world.service->StopScript(reader);
  Check(world.service->grants().gate().Granted().empty() && world.host.sessions == 0, "which ends the session and what it was allowed");
  // The channel turned off leaves nothing to stop.
  world.Switch(false);
  Check(Until([&] { return !world.service->HasScript(two); }), "the channel is off");
}

// The `record` verbs: starting one is asked for, in a throwaway session it is not, what follows never is, and every Stop of the person's ends a script's film.
void Recordings() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "the grants are read");
  const auto of = [](const char* cause, control::Request request) {
    request.cause = cause;
    return request;
  };
  const auto start = [&](const char* session, const char* cause = "r-film", bool window = false) {
    Json args = Json::MakeObject();
    if (window) args.Set("window", true);
    return of(cause, PageRequest("record.start", args, std::string(), session));
  };

  // What makes no sense is refused before anybody is asked.
  const std::vector<std::pair<std::string, Json>> wrong = {{"record.start", Args("longest", Json(0))}, {"record.start", Args("longest", Json(3601))}, {"record.mark", Args("name", Json("  "))},
                                                           {"record.stop", Args("background", Json("beach"))}, {"record.stop", Args("title", Json("No frame"))}, {"record.finish", Args("id", Json("../x"))}};
  for (const auto& [verb, args] : wrong) Check(Code(Call(world, verb, args)) == "bad_args", verb + " " + Written(args));
  Check(world.host.records.empty() && world.host.shown == 0, "and neither the person nor the recorder hears of it");

  // With no session: what the person sees. They are asked, and "always" is not offered.
  std::shared_ptr<Asking> asking = AskFor(world, start("default"));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked");
  if (!world.host.prompt) return;
  Check(world.host.prompt->text.title == "Allow a script to film your pages?" && std::ranges::count(world.host.prompt->choices, control::PromptChoice::kAlways) == 0, "about filming, and never for always");
  Check(world.host.records.empty(), "nothing is filmed before the answer");
  world.host.Press(control::PromptChoice::kNotNow);
  Check(!asking->Outcome().empty() && world.host.records.empty(), "nor after a no: " + asking->Outcome());
  Settle(base::Milliseconds(100));
  asking = AskFor(world, start("default"));
  if (!Until([&] { return world.host.prompt.has_value(); }, base::Seconds(3))) {
    // The rest after a no.
    Check(asking->Outcome() == "grant_required", "asked again at once, the script is told to wait: " + asking->Outcome());
  } else {
    world.host.Press(control::PromptChoice::kNotNow);
  }
  asking->Outcome();
}

// The same, in a browser where nobody has said no.
void RecordingsAllowed() {
  using What = control::RecordAsk::What;
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "the grants are read");
  const auto of = [](const char* cause, control::Request request) {
    request.cause = cause;
    return request;
  };
  const auto record = [&](const char* verb, const char* session, const char* cause = "r-film") { return of(cause, PageRequest(verb, Json::MakeObject(), std::string(), session)); };
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  std::string line = ReplyBytes(caller, of("r-film", PageRequest("open", Args("url", Json("https://a.example/")), std::string(), "demo")));
  Check(Has(line, "\"sessionKey\":\"secret-1\""), "a session: " + line);

  std::shared_ptr<Asking> asking = AskFor(world, record("record.start", "demo"));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the person is asked");
  if (!world.host.prompt) return;
  world.host.Press(control::PromptChoice::kOnce);
  Check(asking->Outcome().empty() && world.host.records.size() == 1, "and allows it: " + asking->Outcome());
  Check(world.host.records.back().what == What::kStart && world.host.records.back().live == "live-page-1" && world.host.records.back().profile_dir == "Default" && !world.host.records.back().window,
        "the film begins at the session's tab");
  const int shown = world.host.shown;
  for (const char* verb : {"record.pause", "record.resume", "record.restart", "record.status", "record.list", "record.stop", "record.cancel"}) {
    line = ReplyBytes(caller, record(verb, "demo"));
    Check(Has(line, "\"ok\":true"), std::string(verb) + ": " + line);
  }
  Check(world.host.shown == shown && world.host.records.size() == 8, "what follows asks nobody");

  // Once is once: the next film is asked for again.
  asking = AskFor(world, record("record.start", "demo"));
  Check(Until([&] { return world.host.prompt.has_value(); }), "the next film is asked for");
  Check(world.host.prompt && !world.host.prompt->text.lines.empty() && Has(base::JoinString(world.host.prompt->text.lines, " "), "with the sound they play") && Has(base::JoinString(world.host.prompt->text.lines, " "), "microphone is not used"), "the question says what may be heard");
  if (!world.host.prompt) return;
  world.host.Press(control::PromptChoice::kUntilQuit);
  Check(asking->Outcome().empty() && world.host.filming, "allowed until the browser quits");

  // Each Stop of the person's.
  Check(world.service->HasScript({"r-film", 0}), "the script can be stopped");
  const std::string said = world.service->StopScript({"r-film", 0});
  Check(!world.host.filming && world.host.film_stops == 1 && Has(said, "ended its recording"), "Stop this script ends its film: " + said);
  Raw next(world.SocketFile());
  Check(!next.Greet(world.Token()).empty(), "hello again");
  Check(Has(ReplyBytes(next, record("record.start", "default", "r-next")), "\"ok\":true") && world.host.records.back().live.empty() && !world.host.records.back().sound, "with no session, what the person sees, and no sound unasked");
  Settle(base::Milliseconds(300));
  world.service->StopScript({"r-other", 0});
  Check(world.host.filming, "another script's Stop leaves it");
  world.service->StopAllScripts();
  Check(!world.host.filming && world.host.film_stops == 2, "Stop all scripts ends it");

  // A session that is started, filmed and taken back.
  Raw third(world.SocketFile());
  Check(!third.Greet(world.Token()).empty(), "hello once more");
  line = ReplyBytes(third, of("r-third", PageRequest("open", Args("url", Json("https://b.example/")), std::string(), "third")));
  const std::string live = world.host.held.empty() ? std::string() : world.host.held.back();
  Check(Has(ReplyBytes(third, of("r-third", PageRequest("record.start", Args("sound", Json(true)), std::string(), "third"))), "\"ok\":true") && world.host.records.back().live == live && !live.empty() &&
            world.host.records.back().sound,
        "filmed, with sound when it asks");
  world.service->StopTab("live-none", std::string());
  Check(world.host.filming, "Stop on another tab leaves it");
  world.service->StopTab(live, std::string());
  Check(!world.host.filming && world.host.film_stops == 3, "Stop on its tab ends it");

  // The recorder's own reason is the answer.
  world.host.record_error = control::RecordError("already_recording", {});
  Check(Has(ReplyBytes(third, record("record.start", "default", "r-third")), "\"code\":\"busy\""), "one that runs already");
  world.host.record_error.reset();

  // An answer that comes after the channel closed is nobody's.
  world.host.hold_records = true;
  asking = AskFor(world, record("record.stop", "default"));
  Check(Until([&] { return world.host.held_records.size() == 1; }), "a video is being made");
  world.Switch(false);
  Settle(base::Milliseconds(300));
  std::move(world.host.held_records.front()).Run();
  Settle(base::Milliseconds(100));
  Check(!asking->Outcome().empty(), "its caller was told that the channel closed");
}

// A throwaway session is filmed without a question, never with the person's pages in its place.
void RecordingsOfAThrowawaySession() {
  World world;
  world.host.real_tabs = true;
  world.host.browsing = {{"Default", PageBrowsing()}};
  world.host.windows = {{"Default", true, false, "7"}};
  Check(world.Listen(), "listening");
  Check(Until([&] { return world.service->grants().loaded(); }), "the grants are read");
  Raw caller(world.SocketFile());
  Check(!caller.Greet(world.Token()).empty(), "hello");
  Json args = Args("url", Json("https://t.example/"));
  args.Set("isolated", true);
  std::string line = ReplyBytes(caller, PageRequest("open", args, std::string(), "own"));
  Check(Has(line, "\"ok\":true") && world.host.places.size() == 1, "a throwaway session: " + line);
  line = ReplyBytes(caller, PageRequest("record.start", Json::MakeObject(), std::string(), "own"));
  Check(Has(line, "\"ok\":true") && world.host.shown == 0, "nobody is asked: " + line);
  Check(world.host.records.size() == 1 && world.host.records[0].profile_dir == world.host.places[0] && !world.host.records[0].live.empty(), "its own page, in its own place");
  ReplyBytes(caller, PageRequest("record.stop", Json::MakeObject(), std::string(), "own"));
  // Closing the session ends its film: what shows next is the person's.
  line = ReplyBytes(caller, PageRequest("open", args, std::string(), "brief"));
  line = ReplyBytes(caller, PageRequest("record.start", Json::MakeObject(), std::string(), "brief"));
  const int ended = world.host.film_stops;
  Check(Has(line, "\"ok\":true") && world.host.filming, "another one films: " + line);
  line = ReplyBytes(caller, PageRequest("close", Json::MakeObject(), std::string(), "brief"));
  Check(!world.host.filming && world.host.film_stops == ended + 1, "its film ends with it: " + line);
  world.host.records.pop_back();
  // It ends with its window. The script does not hear of it, and asks once more.
  const std::string place = world.host.places[0];
  world.host.browsing[place].windows.clear();
  world.service->ThrowawayChanged(place, false);
  line = ReplyBytes(caller, PageRequest("record.start", Json::MakeObject(), std::string(), "own"));
  Check(Has(line, "\"code\":\"tab_gone\"") && world.host.records.size() == 2 && !world.host.prompt, "after its end, nothing of the person's is filmed or asked for: " + line);
}

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(240));
    fprintf(stderr, "FAIL the smoke did not finish in 240 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  signal(SIGPIPE, SIG_IGN);  // a caller of this smoke writes to connections the browser closed
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  base::Thread io("control_smoke_io");
  Check(io.StartWithOptions(base::Thread::Options(base::MessagePumpType::IO, 0)), "the IO thread");
  g_io = &io;

  WhoMayConnect();
  TheWaits();
  TheSocketFile();
  TheSwitchAndTheFiles();
  HappyPath();
  ThemeVerbs();
  ThemeLooks();
  Refusals();
  WrongTokens();
  EightConnections();
  StopAllAtTheListener();
  StopAllDuringASend();
  UnsafeFolders();
  LeftBehind();
  AReusedProcessId();
  TheLog();
  CommandsRun();
  Lifetimes();
  TheQueue();
  TheGrantsFile();
  TheSaveThatWaits();
  TheSystemItem();
  MemoryOnly();
  KeyHeldUp();
  TheLists();
  ALongList();
  ANameFromAFeed();
  ListsAndTheStoredGrant();
  Actions();
  Organising();
  PageSessionVerbs();
  PageReadVerbs();
  PageActVerbs();
  OpenedByAScript();
  ThrowawaySessions();
  CallsThatWaitForGrants();
  AnAllowThatEndsBeforeTheCallRuns();
  ACallWhoseTabMovedBeforeItRan();
  StopOneScript();
  Recordings();
  RecordingsAllowed();
  RecordingsOfAThrowawaySession();

  io.Stop();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
