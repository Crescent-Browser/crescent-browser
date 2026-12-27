// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/tab_use.h"

#include <algorithm>
#include <optional>

#include "base/command_line.h"
#include "base/strings/string_number_conversions.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/tab_use_policy.h"
#include "crescent/workspace_prefs.h"
#include "ui/base/base_window.h"
#include "ui/base/idle/idle.h"

#include <native/core/sync/archive_request.h>

#if BUILDFLAG(IS_MAC)
#include <CoreGraphics/CoreGraphics.h>
#endif

namespace crescent {
namespace {

constexpr base::TimeDelta kSaveEvery = base::Minutes(1);
constexpr int64_t kSleptMs = 60 * 1000;  // no look for this long: the computer slept

int64_t NowSinceEpoch() { return base::Time::Now().InMillisecondsSinceUnixEpoch(); }

// Test builds on a throwaway keychain only: how long "a moment ago" is (--crescent-archive-elsewhere-qa-used-seconds=2, -front-seconds=20), how long nobody has touched the computer
// (-idle-seconds=0), how much two clocks may differ (-clock-seconds=0), and what the screen is (-screen=on, -screen=locked).
std::string QaValue([[maybe_unused]] const std::string& name) {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch("use-mock-keychain")) return command_line->GetSwitchValueASCII("crescent-archive-elsewhere-qa-" + name);
#endif
  return std::string();
}
int64_t QaSeconds(const std::string& name, int64_t otherwise_ms) {
  int seconds = 0;
  return base::StringToInt(QaValue(name), &seconds) && seconds >= 0 ? seconds * 1000LL : otherwise_ms;
}

bool ScreenUsable() {
  if (const std::string qa = QaValue("screen"); !qa.empty()) return qa == "on";
  if (ui::CheckIdleStateIsLocked()) return false;
#if BUILDFLAG(IS_MAC)
  if (CGDisplayIsAsleep(CGMainDisplayID())) return false;
#endif
  return true;
}

// The page a window on the screen shows, if it does.
tabs::TabInterface* PageInFront(BrowserWindowInterface* window) {
  const ui::BaseWindow* shown = window->GetWindow();
  if (!window->GetProfile()->IsRegularProfile() || !shown || !shown->IsVisible() || shown->IsMinimized()) return nullptr;
  return window->GetActiveTabInterface();
}

}  // namespace

// A press or a key in a page in front of a window is a use of it, whatever the computer did just before.
class TabUse::FrontPage : public content::WebContentsObserver {
 public:
  explicit FrontPage(content::WebContents* contents) : content::WebContentsObserver(contents) {}
  void DidGetUserInteraction(const blink::WebInputEvent&) override { TabUse::Get().NoteNow(web_contents()); }
};

TabUse& TabUse::Get() {
  static base::NoDestructor<TabUse> use;
  return *use;
}
TabUse::TabUse() = default;
TabUse::~TabUse() = default;

bool TabUse::Following() const { return following_ || !g_browser_process->local_state()->GetDict(kTabUsePref).empty(); }

void TabUse::Follow(bool on) {
  PrefService* local_state = g_browser_process->local_state();
  if (!on) {
    following_ = false;
    last_.clear();
    front_.clear();
    if (!local_state->GetDict(kTabUsePref).empty()) local_state->ClearPref(kTabUsePref);
    return;
  }
  if (following_) return;
  following_ = true;
  // (the last minute of use is not on the disk yet)
  on_quit_ = browser_shutdown::AddAppTerminatingCallback(base::BindOnce([] {
    if (TabUse::Get().following_ && TabUse::Get().changed_) TabUse::Get().Save();
  }));
  last_.clear();
  noted_ = usable_since_ = 0;
  const base::DictValue& kept = local_state->GetDict(kTabUsePref);
  const auto time = [](const base::Value* value) {
    int64_t out = 0;
    return value && value->is_string() && base::StringToInt64(value->GetString(), &out) ? out : 0;
  };
  since_ = time(kept.Find("since"));
  if (const base::DictValue* last = kept.FindDict("last")) {
    for (const auto [id, value] : *last) last_[id] = time(&value);
  }
  if (since_ <= 0 || since_ > NowSinceEpoch()) {
    since_ = NowSinceEpoch();
    last_.clear();
    Save();
  }
}

void TabUse::Save() {
  base::DictValue last;
  for (const auto& [id, at] : last_) last.Set(id, base::NumberToString(at));
  g_browser_process->local_state()->SetDict(kTabUsePref, base::DictValue().Set("since", base::NumberToString(since_)).Set("last", std::move(last)));
  changed_ = false;
  saved_ = base::TimeTicks::Now();
}

void TabUse::NoteNow(content::WebContents* contents) {
  if (!following_ || !contents) return;
  int64_t& last = last_[TabArchiveIdentity(contents)];
  const int64_t now = NowSinceEpoch();
  changed_ = changed_ || now - last > 1000;
  last = now;
}

void TabUse::Note() {
  if (!following_) return;
  const int64_t now = NowSinceEpoch();
  const bool usable = ScreenUsable();
  if (usable && (!usable_ || (noted_ != 0 && now - noted_ > kSleptMs))) usable_since_ = now;
  usable_ = usable;
  noted_ = now;
  const int64_t use = UseOfTouch(now - QaSeconds("idle-seconds", ui::CalculateIdleTime() * 1000LL), usable, usable_since_);
  std::vector<std::unique_ptr<FrontPage>> front;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    tabs::TabInterface* tab = PageInFront(window);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (!contents) return true;
    const auto known = std::ranges::find_if(front_, [&](const auto& page) { return page && page->web_contents() == contents; });
    front.push_back(known == front_.end() ? std::make_unique<FrontPage>(contents) : std::move(*known));
    if (use > 0) {
      int64_t& last = last_[TabArchiveIdentity(contents)];
      if (use > last) {
        last = use;
        changed_ = true;
      }
    }
    return true;
  });
  front_ = std::move(front);
  // A request lives 7 days: nothing older is asked for.
  if (std::erase_if(last_, [&](const auto& entry) { return entry.second < now - sync::kArchiveForgetMs || entry.second > now + sync::kArchiveSkewMs; }) > 0) changed_ = true;
  if (changed_ && base::TimeTicks::Now() - saved_ >= kSaveEvery) Save();
}

int64_t TabUse::LastUse(tabs::TabInterface* tab) const {
  const auto last = last_.find(TabArchiveIdentity(tab->GetContents()));
  // (a test may take the clocks for equal: ArchiveHolderStep counts what may be after the request by a clock that differs)
  return QaSeconds("clock-seconds", sync::kArchiveClockMs) - sync::kArchiveClockMs + std::max({since_, TabViewedMs(tab->GetContents()).value_or(0), last == last_.end() ? int64_t{0} : last->second});
}

bool TabUse::InUse(tabs::TabInterface* tab) {
  Note();
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  // (`since_` says nothing of a use, only that an earlier one is not known)
  const auto last = last_.find(TabArchiveIdentity(tab->GetContents()));
  const TabUseFacts facts{.front = PageInFront(window) == tab, .usable = usable_, .full_screen = window->GetWindow() && window->GetWindow()->IsFullscreen(),
                          .last_use = std::max(TabViewedMs(tab->GetContents()).value_or(0), last == last_.end() ? int64_t{0} : last->second)};
  const int64_t used = QaSeconds("used-seconds", sync::kArchiveUsedMs);
  return TabInUse(facts, NowSinceEpoch(), used, QaSeconds("front-seconds", QaValue("used-seconds").empty() ? sync::kArchiveFrontMs : used));
}

void NoteTabTakenBack(content::WebContents* contents) { TabUse::Get().NoteNow(contents); }

}  // namespace crescent
