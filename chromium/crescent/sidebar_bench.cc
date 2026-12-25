// Copyright 2026 Crescent Authors. MIT License.
// QA only (see sidebar_bench.h). Nothing here runs without the switch.
//
//   --crescent-sidebar-bench=spaces=4,pins=500,folders=80,today=100,favorites=8,collapsed=50,iterations=10
//   --crescent-sidebar-bench-out=/path/results.json   (default: <user data dir>/sidebar-bench.json)
//
// QA only, and only for a fresh Profile (the harness always makes one): the run writes bench Spaces, folders and pins into the Profile's
// preferences, which a Profile signed in to a Hub or Cloud account would sync to the person's other computers and phones. It refuses to
// run in a Profile that is not known to be signed out (Prepare below).
//
// "noseed" in the list skips seeding (a profile seeded by an earlier run, restored).
// The run waits for <out>.go to exist (so a harness can start tracing first),
// then writes <out> and <out>.done. Each sample: t0 (TimeTicks, µs, the trace
// clock), the synchronous handling time, the first presented frame after it,
// when the main thread went idle, and the first frame presented after idle.
#include "crescent/sidebar_bench.h"

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/logging.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/system/sys_info.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/trace_event/trace_event.h"
#include "base/values.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_strip_model_delegate.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "crescent/sidebar_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_service.h"
#include "components/viz/common/frame_timing_details.h"
#include "crescent/cloud_account.h"
#include "crescent/folder_registry.h"
#include "crescent/other_computers.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/row_rename.h"
#include "crescent/space_menu.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "ui/compositor/compositor.h"
#include "ui/compositor/compositor_observer.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/presentation_feedback.h"
#include "ui/snapshot/snapshot.h"
#include "ui/events/event.h"
#include "ui/events/event_constants.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/view_utils.h"
#include "url/gurl.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

constexpr char kBenchSwitch[] = "crescent-sidebar-bench";
constexpr char kBenchOutSwitch[] = "crescent-sidebar-bench-out";
// A page whose title changes every second (a background title change).
constexpr char kTickerURL[] =
    "data:text/html,<title>tick</title><script>let n=0;setInterval(()=>{document.title='tick '+(++n)},1000)</script>";

struct BenchSpec {
  int spaces = 1, pins = 12, folders = 3, today = 6, favorites = 2, collapsed = 0, iterations = 10, others = 0, other_devices = 3;
  bool seed = true;
};

BenchSpec ParseSpec(const std::string& value) {
  BenchSpec spec;
  for (const auto& part : base::SplitString(value, ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    const auto kv = base::SplitString(part, "=", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    if (kv.size() == 1 && kv[0] == "noseed") spec.seed = false;
    int v = 0;
    if (kv.size() != 2 || !base::StringToInt(kv[1], &v) || v < 0) continue;
    if (kv[0] == "spaces") spec.spaces = std::max(1, v);
    if (kv[0] == "pins") spec.pins = v;
    if (kv[0] == "folders") spec.folders = v;
    if (kv[0] == "today") spec.today = v;
    if (kv[0] == "favorites") spec.favorites = v;
    if (kv[0] == "collapsed") spec.collapsed = std::min(100, v);
    if (kv[0] == "others") spec.others = v;  // rows of "On your other computers", for each of two computers and a phone
    if (kv[0] == "other_devices") spec.other_devices = v;  // only the first of them
    if (kv[0] == "iterations") spec.iterations = std::max(2, v);
  }
  return spec;
}

double Ms(base::TimeDelta d) { return d.InMicrosecondsF() / 1000.0; }
int64_t Us(base::TimeTicks t) { return (t - base::TimeTicks()).InMicroseconds(); }

std::string PinToken(int space, int i) { return base::StringPrintf("p%04ds%d", i, space); }
std::string TodayToken(int space, int i) { return base::StringPrintf("t%04ds%d", i, space); }

std::string NameOf(views::View* view) { return base::UTF16ToUTF8(view->GetViewAccessibility().GetCachedName()); }

// Views of class `cls` whose accessible name holds `needle`, in tree order (only fully visible ones unless `any`).
void CollectRows(views::View* view, std::string_view cls, std::string_view needle, std::vector<views::View*>& out,
                 bool any = false) {
  if (!view->GetVisible()) return;
  if (std::string_view(view->GetClassName()) == cls && view->height() > 0 &&
      (any || view->GetVisibleBounds() == view->GetLocalBounds()) && NameOf(view).find(needle) != std::string::npos)
    out.push_back(view);
  for (views::View* child : view->children()) CollectRows(child, cls, needle, out, any);
}

// "p0012s0" from "Open pin: p0012s0 Bench pin": the `length` characters before the marker.
std::string TokenIn(const std::string& name, std::string_view marker, size_t length = 7) {
  const size_t at = name.find(marker);
  return at == std::string::npos || at < length ? std::string() : name.substr(at - length, length);
}

// The tab rows the sidebar shows now, in tree order: name, place in the window, which container holds it ("P" pinned, "U" Today) and its
// opacity when a layer animates it. Used to see a row glide (or jump) from frame to frame.
void CollectTabs(views::View* view, const std::string& target, base::ListValue& out) {
  if (!view->GetVisible()) return;
  if (std::string_view(view->GetClassName()) == "TabView") {
    // A row the view tree clips away still shows when a layer (not the tree) is what clips it, so the target is kept whatever the tree says ("t": the tree clips it).
    const bool is_target = !target.empty() && NameOf(view).find(target) != std::string::npos;
    const bool tree_clipped = view->GetVisibleBounds().IsEmpty();
    if (view->height() <= 0 || (tree_clipped && !is_target)) return;
    gfx::Point origin;
    views::View::ConvertPointToWidget(view, &origin);
    base::DictValue row;
    row.Set("n", NameOf(view).substr(0, 24));
    row.Set("x", origin.x());
    row.Set("y", origin.y());
    row.Set("w", view->width());
    row.Set("h", view->height());
    const std::string_view parent = view->parent() ? view->parent()->GetClassName() : "";
    row.Set("c", parent == "PinnedTabContainerView" ? "P" : parent == "UnpinnedTabContainerView" ? "U" : "?");
    if (view->layer()) row.Set("o", static_cast<double>(view->layer()->opacity()));
    if (is_target) {
      row.Set("t", tree_clipped);
      // Where the row sits in the tree: class, layer (L) and whether the layer clips (M), place and size in its parent.
      base::ListValue chain;
      for (views::View* up = view; up && chain.size() < 14; up = up->parent())
        chain.Append(base::StringPrintf("%s %s%s %d,%d %dx%d", up->GetClassName(), up->layer() ? "L" : "-",
                                        up->layer() && up->layer()->GetMasksToBounds() ? "M" : "", up->x(), up->y(),
                                        up->width(), up->height()));
      row.Set("anc", std::move(chain));
    }
    out.Append(std::move(row));
    return;
  }
  for (views::View* child : view->children()) CollectTabs(child, target, out);
}

// The sidebar's name fields that show (crescent/row_rename.cc RenameField).
std::vector<views::Textfield*> NameFields(views::View* view) {
  std::vector<views::Textfield*> fields;
  if (!view->GetVisible()) return fields;
  if (std::string_view(view->GetClassName()) == "RenameField") fields.push_back(static_cast<views::Textfield*>(view));
  for (views::View* child : view->children())
    for (views::Textfield* field : NameFields(child)) fields.push_back(field);
  return fields;
}

views::View* FindByClass(views::View* view, std::string_view cls) {
  if (std::string_view(view->GetClassName()) == cls) return view;
  for (views::View* child : view->children())
    if (views::View* found = FindByClass(child, cls)) return found;
  return nullptr;
}

// Whether the strip draws its pinned list above Today's (its layer comes after), and how tall the pinned list is.
base::DictValue StripState(views::View* root) {
  base::DictValue out;
  views::View* strip = root ? FindByClass(root, "TabStripView") : nullptr;
  if (!strip || !strip->layer()) return out;
  views::View* pinned = nullptr;
  views::View* today = nullptr;
  for (views::View* child : strip->children()) {
    if (FindByClass(child, "PinnedTabContainerView")) pinned = child;
    if (FindByClass(child, "UnpinnedTabContainerView")) today = child;
  }
  if (!pinned || !today || !pinned->layer() || !today->layer()) return out;
  int pinned_at = -1, today_at = -1, at = 0;
  for (const auto& layer : strip->layer()->children()) {
    if (layer == pinned->layer()) pinned_at = at;
    if (layer == today->layer()) today_at = at;
    ++at;
  }
  out.Set("raised", pinned_at > today_at);
  out.Set("pinned_h", FindByClass(pinned, "PinnedTabContainerView")->height());
  return out;
}

// Watches a window's compositor from just before a measured action: the tab rows at the end of every main frame, when frames were
// committed and started, and when each was presented (times in ms from the action).
class FrameRecorder : public ui::CompositorObserver {
 public:
  FrameRecorder(ui::Compositor* compositor, base::TimeTicks t0, base::RepeatingCallback<base::ListValue()> snapshot)
      : compositor_(compositor), t0_(t0), snapshot_(std::move(snapshot)) {
    compositor_->AddObserver(this);
    Snap("before");
  }
  ~FrameRecorder() override { Stop(); }
  void Snap(const char* kind) {
    base::DictValue frame;
    frame.Set("kind", kind);
    frame.Set("t", Ms(base::TimeTicks::Now() - t0_));
    frame.Set("tabs", snapshot_.Run());
    if (state_) frame.Set("strip", state_.Run());
    frames_.Append(std::move(frame));
  }
  void OnDidBeginMainFrame(ui::Compositor*) override {
    Snap("main");
    if (grab_) grab_.Run(Ms(base::TimeTicks::Now() - t0_));
  }
  // QA pictures (--crescent-sidebar-bench-frames): asked for at each main frame, with the time from the action.
  void SetGrab(base::RepeatingCallback<void(double)> grab) { grab_ = std::move(grab); }
  void SetState(base::RepeatingCallback<base::DictValue()> state) { state_ = std::move(state); }
  void OnCompositingDidCommit(ui::Compositor*) override { committed_.Append(Ms(base::TimeTicks::Now() - t0_)); }
  void OnCompositingStarted(ui::Compositor*, base::TimeTicks start) override { started_.Append(Ms(start - t0_)); }
  void OnDidPresentCompositorFrame(ui::Compositor*, uint32_t, const gfx::PresentationFeedback& feedback) override {
    presented_.Append(Ms((feedback.timestamp.is_null() ? base::TimeTicks::Now() : feedback.timestamp) - t0_));
  }
  void OnCompositingShuttingDown(ui::Compositor*) override { Stop(); }
  base::DictValue Take() {
    Stop();
    base::DictValue out;
    out.Set("frames", std::move(frames_));
    out.Set("committed", std::move(committed_));
    out.Set("started", std::move(started_));
    out.Set("presented", std::move(presented_));
    return out;
  }

 private:
  void Stop() {
    if (compositor_) compositor_->RemoveObserver(this);
    compositor_ = nullptr;
  }
  raw_ptr<ui::Compositor> compositor_;
  base::TimeTicks t0_;
  base::RepeatingCallback<base::ListValue()> snapshot_;
  base::RepeatingCallback<void(double)> grab_;
  base::RepeatingCallback<base::DictValue()> state_;
  base::ListValue frames_, committed_, started_, presented_;
};

class SidebarBench {
 public:
  SidebarBench(BrowserWindowInterface* browser, BenchSpec spec, base::FilePath out)
      : window_(browser->GetWeakPtr()), spec_(spec), out_(std::move(out)), created_(base::TimeTicks::Now()) {
    marks_.Set("cpus", base::SysInfo::NumberOfProcessors());
  }

  void Start() {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&SidebarBench::Prepare, weak_.GetWeakPtr()), base::Seconds(3));
  }

 private:
  struct Pending {
    std::string scenario;
    base::TimeTicks t0, handled, present, idle, after_idle, last_busy;
    bool presented = false, idled = false, after_idle_done = false, finished = false;
    int iteration = 0;
    std::string target;  // the token of the page the action was about
    int target_pinned = -1;  // whether the page in front when the action began is pinned when the recording ends (-1: gone)
    base::WeakPtr<tabs::TabInterface> tab;
    int name_fields = -1;    // name fields still shown when the recording ends
    std::string name_after;  // the name the page in front goes by then (empty: its own title)
    base::DictValue strip_end;
    int header_y = -1, folder_row_y = -1;  // screen: the lower edge of the header on top, the page's folder row, as the action begins
    std::unique_ptr<FrameRecorder> frames;  // the rows frame by frame, for a step that asks (Step::frames)
    bool frames_open = false;
    base::OnceClosure next;
  };
  struct Step {
    std::string scenario;
    int iterations = 1;
    base::RepeatingCallback<bool(int)> prepare;  // unmeasured, 250 ms before
    base::RepeatingCallback<bool(int)> action;   // measured
    bool frames = false;                         // record the sidebar's rows at every frame for 900 ms (FrameRecorder)
  };

  BrowserView* View() { return window_ ? BrowserView::GetBrowserViewForBrowser(window_.get()) : nullptr; }
  views::Widget* Widget() { auto* view = View(); return view ? view->GetWidget() : nullptr; }

  void Prepare() {
    if (!window_ || !Widget()) return;
    // Seeding and the renames write Spaces and folders that a signed-in Profile would sync: never in one.
    // Only a Profile known to be signed out is used: the stored session is read first (a fresh Profile has none), and the run waits for that.
    if (auto* account = cloud::CloudAccount::ForProfile(window_->GetProfile())) {
      account->Refresh();
      const auto kind = account->View().kind;
      if (kind == cloud::AccountView::Kind::kLoading && ++account_tries_ <= 30) {
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
            FROM_HERE, base::BindOnce(&SidebarBench::Prepare, weak_.GetWeakPtr()), base::Seconds(1));
        return;
      }
      if (kind != cloud::AccountView::Kind::kSignedOut) {
        LOG(ERROR) << "--crescent-sidebar-bench: this Profile is signed in to an account, or its account could not be read; use a fresh Profile. Not running.";
        return;
      }
    }
    marks_.Set("bench_prepare_after_panel_ms", Ms(base::TimeTicks::Now() - created_));
    Widget()->SetBounds(gfx::Rect(40, 40, 1280, 900));
    if (spec_.seed) Seed();
    ReadOutline();
    if (base::CommandLine::ForCurrentProcess()->HasSwitch("crescent-sidebar-bench-report-pins")) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&SidebarBench::WritePinnedTitles, weak_.GetWeakPtr()), base::Seconds(4));
      return;
    }
    // Let icon lookups, layout and the first rebuilds settle.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&SidebarBench::WaitForGo, weak_.GetWeakPtr()), base::Seconds(6));
  }

  void Seed() {
    TRACE_EVENT0("views", "Crescent.Bench.Seed");
    const base::TimeTicks start = base::TimeTicks::Now();
    auto* prefs = window_->GetProfile()->GetPrefs();
    base::DictValue registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    InitializeWorkspaceRegistry(registry);
    std::vector<std::string> spaces;
    for (const auto& value : *registry.FindList("spaces"))
      if (!IsDraftSpaceRecord(value.GetDict())) spaces.push_back(*value.GetDict().FindString("id"));
    while (static_cast<int>(spaces.size()) < spec_.spaces) {
      const auto id = CreateSpace(registry, base::UTF8ToUTF16(base::StringPrintf("Bench %zu", spaces.size())));
      if (!id) break;
      spaces.push_back(*id);
    }
    prefs->SetDict(kWorkspaceRegistryPref, registry.Clone());
    // Folders: every third is inside the one before it; `collapsed` percent of the active Space's are shut, every other
    // Space's are shut.
    base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    const int per_space = spec_.folders / static_cast<int>(spaces.size());
    std::vector<std::vector<std::string>> ids(spaces.size());
    for (size_t s = 0; s < spaces.size(); ++s) {
      for (int i = 0; i < per_space; ++i) {
        const auto id = CreateSidebarFolder(folders, registry, spaces[s],
                                            base::UTF8ToUTF16(base::StringPrintf("f%02ds%zu Bench folder", i, s)));
        if (!id) continue;
        auto draft = folders.Clone();
        for (auto& value : *draft.FindList("folders")) {
          auto& record = value.GetDict();
          if (*record.FindString("id") != *id) continue;
          if (i % 3 == 2 && !ids[s].empty()) record.Set("parent_id", ids[s].back());
          record.Set("collapsed", s != 0 || i * 100 >= per_space * (100 - spec_.collapsed));
        }
        if (IsValidSidebarFolders(draft, registry)) folders = std::move(draft);
        ids[s].push_back(*id);
      }
    }
    prefs->SetDict(kSidebarFoldersPref, folders.Clone());
    marks_.Set("seed_prefs_ms", Ms(base::TimeTicks::Now() - start));
    // Pins (a fifth loose, the rest spread over the Space's folders) and Today tabs, unloaded, as an import makes them.
    const int pins_per_space = spec_.pins / static_cast<int>(spaces.size());
    const int today_per_space = spec_.today / static_cast<int>(spaces.size());
    base::ListValue per_space_ms;
    for (size_t s = 0; s < spaces.size(); ++s) {
      std::vector<SpaceTabSpec> specs;
      const int loose = pins_per_space / 5;
      for (int k = 0; k < pins_per_space; ++k) {
        SpaceTabSpec spec;
        const std::string token = PinToken(static_cast<int>(s), k);
        spec.identity = "bench-" + token;
        spec.title = token + " Bench pin";
        spec.name = base::UTF8ToUTF16(spec.title);
        spec.pinned = true;
        spec.favorite = s == 0 && k < spec_.favorites;
        spec.folder = spec.favorite || k < loose || ids[s].empty() ? std::string() : ids[s][(k - loose) % ids[s].size()];
        // The first pin in a folder of the first Space has a ticking title (opened by the run, then left in the background).
        spec.url = s == 0 && k == loose ? std::string(kTickerURL) : "http://127.0.0.1:9/" + token;
        // QA only, with the rest of the bench: --crescent-qa-pin-urls=a,b,c gives the first pins of the first Space those addresses (tools/qa/site-preview).
        {
          const auto qa_urls = base::SplitString(base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII("crescent-qa-pin-urls"), ",",
                                                 base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
          if (s == 0 && k < static_cast<int>(qa_urls.size())) spec.url = qa_urls[k];
        }
        specs.push_back(std::move(spec));
      }
      for (int k = 0; k < today_per_space; ++k) {
        SpaceTabSpec spec;
        const std::string token = TodayToken(static_cast<int>(s), k);
        spec.identity = "bench-" + token;
        spec.title = token + " Bench today";
        spec.name = base::UTF8ToUTF16(spec.title);
        spec.url = s == 0 && k == 0 ? std::string(kTickerURL) : "http://127.0.0.1:9/" + token;
        specs.push_back(std::move(spec));
      }
      const base::TimeTicks t = base::TimeTicks::Now();
      AddUnloadedSpaceTabs(window_.get(), specs, spaces[s]);
      per_space_ms.Append(Ms(base::TimeTicks::Now() - t));
    }
    marks_.Set("seed_tabs_ms", std::move(per_space_ms));
    if (!spaces.empty()) SwitchSpace(window_.get(), spaces[0]);
    if (spec_.others > 0 && !spaces.empty() && !phone_sync::ProfileSyncIdOf(prefs).empty()) {  // (the Profile's id is settled a moment after it is made)
      other_computers::Section section;
      const auto add = [&](const std::string& device, const std::string& label, bool phone, bool stale) {
        if (static_cast<int>(section.groups.size()) >= spec_.other_devices) return;
        other_computers::Group group{.device = device, .label = label, .phone = phone, .stale = stale, .updated_at = base::Time::Now().InMillisecondsSinceUnixEpoch()};
        for (int i = 0; i < spec_.others; ++i) {
          const std::string n = base::NumberToString(i);
          group.rows.push_back({"bench-" + device + n, "https://example.com/" + device + n, i ? "Page " + n + " on " + label : "A page with a long title that is open on " + label});
        }
        section.groups.push_back(std::move(group));
      };
      add("a", "Study Mac mini", false, false);
      add("b", "Studio", false, true);
      add("c", "iPhone", true, false);
      SetOtherComputerTabs(OtherComputersSource::kJoined, {{{phone_sync::ProfileSyncIdOf(prefs), spaces[0]}, std::move(section)}});
    }
    marks_.Set("seed_total_ms", Ms(base::TimeTicks::Now() - start));
  }

  // The Spaces and their folders as saved (also after a restore).
  void ReadOutline() {
    auto* prefs = window_->GetProfile()->GetPrefs();
    spaces_.clear();
    folders_.clear();
    if (const auto* list = prefs->GetDict(kWorkspaceRegistryPref).FindList("spaces"))
      for (const auto& value : *list)
        if (!IsDraftSpaceRecord(value.GetDict())) spaces_.push_back(*value.GetDict().FindString("id"));
    folders_.resize(spaces_.size());
    if (const auto* list = prefs->GetDict(kSidebarFoldersPref).FindList("folders"))
      for (const auto& value : *list)
        for (size_t s = 0; s < spaces_.size(); ++s)
          if (*value.GetDict().FindString("space_id") == spaces_[s]) folders_[s].push_back(*value.GetDict().FindString("id"));
    marks_.Set("tabs", window_->GetTabStripModel()->count());
    marks_.Set("spaces", static_cast<int>(spaces_.size()));
    marks_.Set("folders", static_cast<int>(prefs->GetDict(kSidebarFoldersPref).FindList("folders")
                                               ? prefs->GetDict(kSidebarFoldersPref).FindList("folders")->size() : 0));
  }

  void WaitForGo() {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock()},
        base::BindOnce([](base::FilePath path) { return base::PathExists(path); }, out_.AddExtensionASCII("go")),
        base::BindOnce(&SidebarBench::OnGo, weak_.GetWeakPtr()));
  }
  void OnGo(bool go) {
    if (!go) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&SidebarBench::WaitForGo, weak_.GetWeakPtr()), base::Milliseconds(500));
      return;
    }
    if (base::CommandLine::ForCurrentProcess()->HasSwitch("crescent-sidebar-bench-pin-quit")) {
      PinThenQuit();
      return;
    }
    BuildSteps();
    RunStep(0, 0);
  }

  // QA: --crescent-sidebar-bench-pin-quit=<ms> puts a Today page in front, pins it, writes <out>.pinned, and quits <ms> after the pin
  // (a negative number does not quit: the harness kills the browser). Whether the pin lasted is read by the next run (WritePinnedTitles).
  void PinThenQuit() {
    target_ = TodayToken(0, 2);
    if (!Hover("TabView", target_) || !Click("TabView", target_)) return;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce([](base::WeakPtr<SidebarBench> bench) {
          if (!bench || !bench->window_) return;
          chrome::ExecuteCommand(bench->window_.get(), IDC_WINDOW_PIN_TAB);
          base::WriteFile(bench->out_.AddExtensionASCII("pinned"), "1");
          int ms = -1;
          base::StringToInt(base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII("crescent-sidebar-bench-pin-quit"), &ms);
          if (ms >= 0)
            base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
                FROM_HERE, base::BindOnce([](base::WeakPtr<SidebarBench> bench) {
                  if (bench && bench->window_) chrome::ExecuteCommand(bench->window_.get(), IDC_EXIT);
                }, bench), base::Milliseconds(ms));
        }, weak_.GetWeakPtr()),
        base::Milliseconds(250));
  }

  // QA: --crescent-sidebar-bench-report-pins writes <out>.pins, the titles of the pinned pages, and does nothing else.
  void WritePinnedTitles() {
    if (!window_) return;
    std::string titles;
    for (tabs::TabInterface* tab : *window_->GetTabStripModel())
      if (tab->IsPinned()) titles += base::UTF16ToUTF8(tab->GetContents()->GetTitle()) + "\n";
    base::WriteFile(out_.AddExtensionASCII("pins"), titles);
  }

  // --- Input -------------------------------------------------------------
  void Send(ui::EventType type, const gfx::Point& point, int flags) {
    auto* widget = Widget();
    if (!widget) return;
    // (the changed flags are buttons only: a double click is not one)
    ui::MouseEvent event(type, point, point, base::TimeTicks::Now(), flags, flags & ui::EF_LEFT_MOUSE_BUTTON);
    widget->OnMouseEvent(&event);
  }
  gfx::Point Center(views::View* view) {
    gfx::Point point = view->GetLocalBounds().CenterPoint();
    views::View::ConvertPointToWidget(view, &point);
    return point;
  }
  // A point over the page, away from the sidebar.
  void MoveAway() {
    if (auto* widget = Widget())
      Send(ui::EventType::kMouseMoved, gfx::Point(widget->GetWindowBoundsInScreen().width() * 3 / 4, 300), 0);
  }
  std::vector<views::View*> Rows(std::string_view cls, std::string_view needle) {
    std::vector<views::View*> rows;
    if (auto* view = View()) CollectRows(view, cls, needle, rows);
    return rows;
  }
  views::View* FindRow(std::string_view cls, const std::string& token) {
    auto rows = Rows(cls, token);
    return rows.empty() ? nullptr : rows.front();
  }
  // Scrolls the sidebar's list so the row shows (unmeasured; before a hover).
  void Reveal(std::string_view cls, const std::string& token) {
    std::vector<views::View*> rows;
    if (auto* view = View()) CollectRows(view, cls, token, rows, /*any=*/true);
    if (!rows.empty() && rows.front()->GetVisibleBounds() != rows.front()->GetLocalBounds()) rows.front()->ScrollViewToVisible();
  }
  bool Hover(std::string_view cls, const std::string& token) {
    Reveal(cls, token);
    auto* row = FindRow(cls, token);
    if (!row) return false;
    Send(ui::EventType::kMouseMoved, Center(row), 0);
    return true;
  }
  bool Click(std::string_view cls, const std::string& token) {
    auto* row = FindRow(cls, token);
    if (!row) return false;
    const gfx::Point point = Center(row);
    Send(ui::EventType::kMousePressed, point, ui::EF_LEFT_MOUSE_BUTTON);
    Send(ui::EventType::kMouseReleased, point, ui::EF_LEFT_MOUSE_BUTTON);
    return true;
  }
  bool RenameFolder(size_t space, bool last, int i) {
    if (!window_ || space >= folders_.size() || folders_[space].empty()) return false;
    auto* prefs = window_->GetProfile()->GetPrefs();
    const std::string& id = last ? folders_[space].back() : folders_[space].front();
    auto data = prefs->GetDict(kSidebarFoldersPref).Clone();
    const auto* record = FindSidebarFolder(data, id);
    if (!record) return false;
    const std::string base_name = record->FindString("name")->substr(0, 18);  // "fNNsS Bench folder"
    if (!RenameSidebarFolder(data, prefs->GetDict(kWorkspaceRegistryPref), id,
                             base::UTF8ToUTF16(base_name + " r" + base::NumberToString(i))))
      return false;
    prefs->SetDict(kSidebarFoldersPref, std::move(data));
    return true;
  }

  // --- Scenarios -----------------------------------------------------------
  void BuildSteps() {
    const int n = spec_.iterations + spec_.iterations % 2;  // even: toggles and switches end where they began
    auto self = base::Unretained(this);
    auto noop = base::BindRepeating([](int) { return true; });
    auto away = base::BindRepeating([](SidebarBench* b, int) { b->MoveAway(); return true; }, self);
    // Hover: from the page onto a pin row in a folder.
    steps_.push_back({"hover_pin_row", n,
        base::BindRepeating([](SidebarBench* b, int i) {
          auto rows = b->Rows("FolderPinButton", " Bench pin");
          if (rows.empty()) return false;
          b->target_ = TokenIn(NameOf(rows[i % rows.size()]), " Bench pin");
          b->MoveAway();
          return true;
        }, self),
        base::BindRepeating([](SidebarBench* b, int) { return b->Hover("FolderPinButton", b->target_); }, self)});
    // A pin never opened (unloaded): its first click loads it.
    steps_.push_back({"click_unloaded_pin", n,
        base::BindRepeating([](SidebarBench* b, int) {
          for (auto* row : b->Rows("FolderPinButton", " Bench pin")) {
            const std::string token = TokenIn(NameOf(row), " Bench pin");
            if (b->opened_.contains(token)) continue;
            b->target_ = token;
            b->Hover("FolderPinButton", token);
            return true;
          }
          return false;
        }, self),
        base::BindRepeating([](SidebarBench* b, int) {
          if (!b->Click("FolderPinButton", b->target_)) return false;
          b->opened_.insert(b->target_);
          b->loaded_.push_back(b->target_);
          return true;
        }, self)});
    // Two loaded pins in turn (the second and third opened: the first has the ticking title).
    steps_.push_back({"click_loaded_pin", n,
        base::BindRepeating([](SidebarBench* b, int i) {
          if (b->loaded_.size() < 3) return false;
          b->target_ = b->loaded_[1 + i % 2];
          return b->Hover("FolderPinButton", b->target_);
        }, self),
        base::BindRepeating([](SidebarBench* b, int) { return b->Click("FolderPinButton", b->target_); }, self)});
    // A folder's disclosure, opened and shut in turn.
    steps_.push_back({"folder_toggle", n,
        base::BindRepeating([](SidebarBench* b, int i) {
          if (i == 0) {
            auto rows = b->Rows("FolderPreviewTitle", " Bench folder");
            if (rows.empty()) return false;
            b->folder_target_ = TokenIn(NameOf(rows.front()), " Bench folder", 5);  // "fNNsS"
          }
          return b->Hover("FolderPreviewTitle", b->folder_target_);
        }, self),
        base::BindRepeating([](SidebarBench* b, int) { return b->Click("FolderPreviewTitle", b->folder_target_); }, self)});
    // Cmd+D (IDC_WINDOW_PIN_TAB) on the page in front: a Today tab becomes a pin on even iterations and goes back to Today on odd ones. The rows are recorded frame by frame.
    steps_.push_back({"pin_toggle_today", n,
        base::BindRepeating([](SidebarBench* b, int i) {
          if (i % 2 == 1) return true;  // the pin of the last iteration is still in front
          const int today = std::max(1, b->spec_.today / static_cast<int>(std::max<size_t>(1, b->spaces_.size())));
          b->target_ = TodayToken(0, std::min(today - 1, 2 + (i / 2) % std::max(1, today - 2)));
          if (!b->Hover("TabView", b->target_)) return false;
          return b->Click("TabView", b->target_);
        }, self),
        base::BindRepeating([](SidebarBench* b, int) {
          return b->window_ && chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB);
        }, self),
        /*frames=*/true});
    // Cmd+D, and again 80 ms later (in the middle of the movement): the row turns round.
    steps_.push_back({"pin_double_press", 4,
        base::BindRepeating([](SidebarBench* b, int i) {
          const int today = std::max(1, b->spec_.today / static_cast<int>(std::max<size_t>(1, b->spaces_.size())));
          b->target_ = TodayToken(0, std::min(today - 1, 2 + i));
          return b->Hover("TabView", b->target_) && b->Click("TabView", b->target_);
        }, self),
        base::BindRepeating([](SidebarBench* b, int) {
          if (!b->window_ || !chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB)) return false;
          base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
              FROM_HERE, base::BindOnce([](base::WeakPtr<SidebarBench> bench) {
                if (bench && bench->window_) chrome::ExecuteCommand(bench->window_.get(), IDC_WINDOW_PIN_TAB);
              }, b->weak_.GetWeakPtr()), base::Milliseconds(80));
          return true;
        }, self),
        /*frames=*/true});
    // A Today page the list is scrolled away from (the sidebar shows the top; the row is far below), pinned and then unpinned.
    steps_.push_back({"pin_offscreen", 4,
        base::BindRepeating([](SidebarBench* b, int i) {
          if (i % 2 == 1) return true;
          const int today = std::max(1, b->spec_.today / static_cast<int>(std::max<size_t>(1, b->spaces_.size())));
          b->target_ = TodayToken(0, today - 1 - i / 2);
          if (!b->Hover("TabView", b->target_) || !b->Click("TabView", b->target_)) return false;
          b->Reveal("TabView", PinToken(0, 0));  // the first Favorite: the top of the list
          return true;
        }, self),
        base::BindRepeating([](SidebarBench* b, int) {
          return b->window_ && chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB);
        }, self),
        /*frames=*/true});
    // The same on a pin that lives in a folder (it goes to Today, without its folder).
    steps_.push_back({"unpin_folder_pin", 2,
        base::BindRepeating([](SidebarBench* b, int i) {
          if (b->loaded_.size() < 3) return false;
          b->target_ = b->loaded_[1 + i % 2];
          if (!b->Hover("FolderPinButton", b->target_)) return false;
          return b->Click("FolderPinButton", b->target_);
        }, self),
        base::BindRepeating([](SidebarBench* b, int) {
          return b->window_ && chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB);
        }, self),
        /*frames=*/true});
    // Today tabs: the first two opened (the first has the ticking title), then in turn.
    steps_.push_back({"click_unloaded_today", 2,
        base::BindRepeating([](SidebarBench* b, int i) {
          b->target_ = TodayToken(0, i);
          return b->Hover("TabView", b->target_);
        }, self),
        base::BindRepeating([](SidebarBench* b, int) { return b->Click("TabView", b->target_); }, self)});
    steps_.push_back({"click_loaded_today", n,
        base::BindRepeating([](SidebarBench* b, int i) {
          b->target_ = TodayToken(0, i % 2);
          return b->Hover("TabView", b->target_);
        }, self),
        base::BindRepeating([](SidebarBench* b, int) { return b->Click("TabView", b->target_); }, self)});
    if (spaces_.size() > 1) {
      steps_.push_back({"switch_space", n, away,
          base::BindRepeating([](SidebarBench* b, int i) {
            return b->window_ && SwitchSpace(b->window_.get(), b->spaces_[i % 2 == 0 ? 1 : 0]);
          }, self)});
      // What a phone or Hub change does while idle: another Space's folder renamed.
      steps_.push_back({"sync_rename_other_space", n, away,
          base::BindRepeating([](SidebarBench* b, int i) { return b->RenameFolder(1, false, i); }, self)});
    }
    steps_.push_back({"sync_rename_far_folder", n, away,
        base::BindRepeating([](SidebarBench* b, int i) { return b->RenameFolder(0, true, i); }, self)});
    // Ten quiet seconds with two pages ticking their titles in the background: the harness reads the trace.
    steps_.push_back({"idle_title_ticks", 1, away,
        base::BindRepeating([](SidebarBench* b, int) {
          b->marks_.Set("idle_begin_us", static_cast<double>(Us(base::TimeTicks::Now())));
          return true;
        }, self)});
    steps_.push_back({"idle_wait", 1, base::BindRepeating([](int) { return true; }),
        base::BindRepeating([](SidebarBench* b, int) {
          b->marks_.Set("idle_end_us", static_cast<double>(Us(base::TimeTicks::Now())));
          return true;
        }, self)});
    // The Library's Spaces page, then the same background rename while it shows.
    steps_.push_back({"library_spaces_open", 1, away,
        base::BindRepeating([](SidebarBench* b, int) {
          if (!b->window_) return false;
          ShowLibraryPage(b->window_.get(), LibraryPage::kSpaces);
          return true;
        }, self)});
    steps_.push_back({"library_sync_rename", n, noop,
        base::BindRepeating([](SidebarBench* b, int i) { return b->RenameFolder(b->spaces_.size() > 1 ? 1 : 0, false, 100 + i); }, self)});
    // --- Extra cases, run one group at a time with --crescent-sidebar-bench-only=<group> (steps named "<group>:...") ---
    const auto pin = base::BindRepeating([](SidebarBench* b, int) {
      return b->window_ && chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB);
    }, self);
    const auto command = [self](std::string name, int id) {
      return Step{name, 1, base::BindRepeating([](int) { return true; }),
                  base::BindRepeating([](SidebarBench* b, int id, int) {
                    return b->window_ && chrome::ExecuteCommand(b->window_.get(), id);
                  }, self, id)};
    };
    // A Today page in front by a click (or without one when `by_model`), pinned on even iterations and unpinned on odd ones.
    const auto toggle = [self, pin](std::string name, int first_today, bool by_model) {
      return Step{name, 4,
          base::BindRepeating([](SidebarBench* b, int first, bool by_model, int i) {
            if (i % 2 == 1) return true;
            b->target_ = TodayToken(0, first + i / 2);
            if (by_model) return b->ActivateToken(b->target_);
            return b->Hover("TabView", b->target_) && b->Click("TabView", b->target_);
          }, self, first_today, by_model),
          pin, true};
    };
    steps_.push_back(command("collapsed:collapse", IDC_TOGGLE_VERTICAL_TABS_COLLAPSE));
    steps_.push_back(toggle("collapsed:pin_toggle", 2, false));
    steps_.push_back(command("collapsed:expand", IDC_TOGGLE_VERTICAL_TABS_COLLAPSE));
    steps_.push_back(command("hidden:hide", kToggleSidebarCommand));
    steps_.push_back(toggle("hidden:pin_toggle", 2, true));
    steps_.push_back(command("hidden:show", kToggleSidebarCommand));
    steps_.push_back(command("second:new_window", IDC_NEW_WINDOW));
    steps_.push_back(toggle("second:pin_toggle", 2, true));
    // A page that is not the one in front (what the menu's Pin / Unpin does to any row): an unloaded Today page, pinned and unpinned.
    steps_.push_back({"inactive:pin_toggle", 4,
        base::BindRepeating([](SidebarBench* b, int i) {
          if (i % 2 == 1) return true;
          b->target_ = TodayToken(0, 4 + i / 2);
          return b->ActivateToken(TodayToken(0, 2)) || (b->Hover("TabView", TodayToken(0, 2)) && b->Click("TabView", TodayToken(0, 2)));
        }, self),
        base::BindRepeating([](SidebarBench* b, int i) {
          if (!b->window_) return false;
          auto* model = b->window_->GetTabStripModel();
          // The page is found by its title when it has one, else by the order Today was made in (token index among the unpinned tabs).
          const std::string token = b->target_;
          for (int index = 0; index < model->count(); ++index)
            if (base::UTF16ToUTF8(model->GetWebContentsAt(index)->GetTitle()).find(token) != std::string::npos) {
              b->target_tab_ = model->GetTabAtIndex(index)->GetWeakPtr();
              model->SetTabPinned(index, !model->IsTabPinned(index));
              return true;
            }
          return false;
        }, self),
        true});
    // Three Today pages selected, pinned together.
    steps_.push_back({"selected:pin_toggle", 4,
        base::BindRepeating([](SidebarBench* b, int i) {
          if (i % 2 == 1) return true;
          b->target_ = TodayToken(0, 2);
          if (!b->Hover("TabView", b->target_) || !b->Click("TabView", b->target_) || !b->window_) return false;
          auto* model = b->window_->GetTabStripModel();
          model->ExtendSelectionTo(std::min(model->count() - 1, model->active_index() + 2));
          return true;
        }, self), pin, true});
    // A split view (the page and a new one beside it).
    steps_.push_back({"split:pin_toggle", 2,
        base::BindRepeating([](SidebarBench* b, int i) {
          if (i % 2 == 1) return true;
          b->target_ = TodayToken(0, 2);
          if (!b->Hover("TabView", b->target_) || !b->Click("TabView", b->target_) || !b->window_) return false;
          chrome::NewSplitTab(b->window_.get(), split_tabs::SplitTabLayout::kSideBySide, split_tabs::SplitTabCreatedSource::kToolbarButton);
          return true;
        }, self), pin, true});
    // A Favorite (Cmd+D moves it back to the pinned rows) and then again.
    steps_.push_back({"favorite:cmd_d", 2,
        base::BindRepeating([](SidebarBench* b, int) {
          b->target_ = PinToken(0, 0);
          return b->Hover("TabView", b->target_) && b->Click("TabView", b->target_);
        }, self), pin, true});
    // A page that keeps its renderer busy for 3 s (from half a second after it loads): Cmd+D must not wait for it.
    steps_.push_back({"heavy:open", 1, base::BindRepeating([](int) { return true; }),
        base::BindRepeating([](SidebarBench* b, int) {
          if (!b->window_) return false;
          auto* model = b->window_->GetTabStripModel();
          model->delegate()->AddTabAt(
              GURL("data:text/html,<title>t9999s0 heavy</title><script>setTimeout(function(){var e=Date.now()+3000;while(Date.now()<e);},500)</script>"),
              model->count(), true);
          return true;
        }, self)});
    steps_.push_back({"heavy:pin_toggle", 2,
        base::BindRepeating([](SidebarBench* b, int i) {
          b->target_ = "t9999s0";
          return i % 2 == 1 || b->ActivateToken(b->target_);
        }, self), pin, true});
    // Cmd+D while a name is being typed on the row: the name is saved, the field goes, and the row glides. The field is opened by a real double
    // click on a row in view; a case whose row or field is missing fails (tools/pin-frames-report.mjs).
    // Two steps a case: the first scrolls a row of the kind into view and clicks it (opening it may scroll the list), then double clicks it;
    // the second finds the field, types and presses Cmd+D.
    const auto rename = [self, this](std::string name, std::string_view cls, std::string_view kind, std::string reveal) {
      steps_.push_back({name + ":open", 1,
          base::BindRepeating([](SidebarBench* b, std::string_view cls, std::string_view kind, std::string reveal, int) {
            b->Reveal(cls, reveal);
            b->target_ = b->VisibleToken(cls, kind, 100);
            return !b->target_.empty() && b->Click(cls, b->target_);
          }, self, cls, kind, reveal),
          base::BindRepeating([](SidebarBench* b, std::string_view cls, int) {
            b->Reveal(cls, b->target_);
            return b->DoubleClick(cls, b->target_);
          }, self, cls)});
      steps_.push_back({name, 1,
          base::BindRepeating([](SidebarBench* b, int) {
            if (!b->View()) return false;
            auto fields = NameFields(b->View());
            if (fields.size() != 1) return false;
            fields.front()->SetText(base::UTF8ToUTF16(b->target_ + " typed name"));
            return true;
          }, self),
          base::BindRepeating([](SidebarBench* b, int) {
            return b->window_ && chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB);
          }, self),
          true});
    };
    rename("rename:today", "TabView", " Bench today", TodayToken(0, 0));
    rename("rename:pin", "TabView", " Bench pin", PinToken(0, 2));
    rename("rename:folder", "FolderPinButton", " Bench pin", PinToken(0, 6));
    // --- Faults an outside review found (crescent/row_glide.h, the layout manager, drops): each shows on a build without its fix.
    const auto front = [self](std::string token) {
      return base::BindRepeating([](SidebarBench* b, std::string token, int) {
        b->target_ = token;
        return b->ActivateToken(token);
      }, self, token);
    };
    const auto drop = [self](std::string name, std::string token, bool today, int activate) {
      return Step{name, 1,
          base::BindRepeating([](SidebarBench* b, std::string token, int activate, int) {
            b->target_ = token;
            b->ActivateToken(TodayToken(0, activate));
            return b->TabByToken(token) != nullptr;
          }, self, token, activate),
          base::BindRepeating([](SidebarBench* b, bool today, int) {
            auto* tab = b->TabByToken(b->target_);
            if (!tab) return false;
            b->target_tab_ = tab->GetWeakPtr();
            PostBenchDrop(tab, today);
            return true;
          }, self, today),
          true};
    };
    steps_.push_back(drop("fault:drop_today", TodayToken(0, 2), false, 0));
    steps_.push_back(drop("fault:drop_folder", PinToken(0, 6), true, 0));
    steps_.push_back({"fault:reverse", 1, front(TodayToken(0, 3)),
        base::BindRepeating([](SidebarBench* b, int) {
          if (!b->window_ || !chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB)) return false;
          base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
              FROM_HERE, base::BindOnce([](base::WeakPtr<SidebarBench> bench) {
                if (bench && bench->window_) chrome::ExecuteCommand(bench->window_.get(), IDC_WINDOW_PIN_TAB);
              }, b->weak_.GetWeakPtr()), base::Milliseconds(80));
          return true;
        }, self), true});
    steps_.push_back({"fault:second", 1, front(TodayToken(0, std::max(0, spec_.today - 1))),
        base::BindRepeating([](SidebarBench* b, int) {
          if (!b->window_ || !chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB)) return false;
          base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
              FROM_HERE, base::BindOnce([](base::WeakPtr<SidebarBench> bench) {
                if (!bench || !bench->window_) return;
                const int today = std::max(3, bench->spec_.today);
                if (auto* tab = bench->TabByToken(TodayToken(0, today - 2))) {
                  auto* model = bench->window_->GetTabStripModel();
                  model->SetTabPinned(model->GetIndexOfTab(tab), true);
                }
              }, b->weak_.GetWeakPtr()), base::Milliseconds(60));
          return true;
        }, self), true});
    steps_.push_back(command("fault:new_window", IDC_NEW_WINDOW));
    steps_.push_back({"fault:windows", 1,
        base::BindRepeating([](SidebarBench* b, int) {
          if (!b->window_) return false;
          b->target_ = TodayToken(0, 4);
          ForEachCurrentBrowserWindowInterfaceOrderedByActivation([b](BrowserWindowInterface* other) {
            if (other == b->window_.get() || other->GetType() != BrowserWindowInterface::TYPE_NORMAL) return true;
            b->other_window_ = other->GetWeakPtr();
            return false;
          });
          if (!b->other_window_ || !b->ActivateToken(b->target_)) return false;
          auto* model = b->other_window_->GetTabStripModel();
          model->delegate()->AddTabAt(GURL("data:text/html,<title>t8888s0 other</title>"), model->count(), true);
          return true;
        }, self),
        base::BindRepeating([](SidebarBench* b, int) {
          if (!b->window_ || !chrome::ExecuteCommand(b->window_.get(), IDC_WINDOW_PIN_TAB)) return false;
          base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
              FROM_HERE, base::BindOnce([](base::WeakPtr<SidebarBench> bench) {
                if (bench && bench->other_window_) chrome::ExecuteCommand(bench->other_window_.get(), IDC_WINDOW_PIN_TAB);
              }, b->weak_.GetWeakPtr()), base::Milliseconds(80));
          return true;
        }, self), true});
    // A real key press (Cmd+D from outside) while the rows are recorded: the recording is long (--crescent-sidebar-bench-frames-ms).
    steps_.push_back({"key:wait", 1,
        base::BindRepeating([](SidebarBench* b, int) {
          b->target_ = TodayToken(0, 2);
          return b->Hover("TabView", b->target_) && b->Click("TabView", b->target_);
        }, self),
        base::BindRepeating([](int) { return true; }), true});
    FilterSteps();
  }

  // The steps named "<group>:..." run only with --crescent-sidebar-bench-only=<group>, and then nothing else does.
  void FilterSteps() {
    const std::string only = base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII("crescent-sidebar-bench-only");
    std::erase_if(steps_, [&](const Step& step) {
      const size_t colon = step.scenario.find(':');
      if (only.empty()) return colon != std::string::npos;
      return colon == std::string::npos || step.scenario.substr(0, colon) != only;
    });
  }

  void RunStep(size_t step, int iteration) {
    if (step >= steps_.size()) { Finish(); return; }
    if (iteration >= steps_[step].iterations) { RunStep(step + 1, 0); return; }
    auto next = base::BindOnce(&SidebarBench::RunStep, weak_.GetWeakPtr(), step, iteration + 1);
    const Step& s = steps_[step];
    if (!s.prepare.Run(iteration)) {
      Skip(s.scenario, "prepare");
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(next));
      return;
    }
    // The idle step waits ten seconds before its (empty) action.
    const base::TimeDelta wait = s.scenario == "idle_wait" ? base::Seconds(10) : base::Milliseconds(250);
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&SidebarBench::Measure, weak_.GetWeakPtr(), s.scenario, s.action, iteration, s.frames, std::move(next)),
        wait);
  }

  // How long a recording runs (default 900 ms; --crescent-sidebar-bench-frames-ms for a real key press that comes later).
  static int FramesMs() {
    int ms = 0;
    base::StringToInt(base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII("crescent-sidebar-bench-frames-ms"), &ms);
    return ms > 0 ? ms : 900;
  }
  base::DictValue CurrentStripState() {
    base::DictValue out = StripState(View());
    if (other_window_)
      out.Set("other", StripState(BrowserView::GetBrowserViewForBrowser(other_window_.get())));
    return out;
  }
  // The page whose title holds `token`, in this window.
  tabs::TabInterface* TabByToken(const std::string& token) {
    if (!window_) return nullptr;
    for (tabs::TabInterface* tab : *window_->GetTabStripModel())
      if (base::UTF16ToUTF8(tab->GetContents()->GetTitle()).find(token) != std::string::npos) return tab;
    return nullptr;
  }
  // The first row of class `cls` wholly in view below the header kept on top, whose name holds `kind` and is at least `min_width`
  // wide (a Favorites tile is narrow): its token; empty when there is none.
  std::string VisibleToken(std::string_view cls, std::string_view kind, int min_width) {
    const auto header = window_ ? SidebarHeaderBottomInScreen(window_.get()) : std::nullopt;
    for (views::View* row : Rows(cls, kind)) {
      if (row->width() < min_width || (header && row->GetBoundsInScreen().y() < *header)) continue;
      return TokenIn(NameOf(row), kind);
    }
    return std::string();
  }
  // Two clicks, the second one the double click of the system (a rename in place).
  bool DoubleClick(std::string_view cls, const std::string& token) {
    if (!Click(cls, token)) return false;
    auto* row = FindRow(cls, token);
    if (!row) return false;
    const gfx::Point point = Center(row);
    Send(ui::EventType::kMousePressed, point, ui::EF_LEFT_MOUSE_BUTTON | ui::EF_IS_DOUBLE_CLICK);
    Send(ui::EventType::kMouseReleased, point, ui::EF_LEFT_MOUSE_BUTTON | ui::EF_IS_DOUBLE_CLICK);
    return true;
  }

  // Puts the page whose title holds `token` in front without a click (a hidden sidebar has no row to click).
  bool ActivateToken(const std::string& token) {
    if (!window_) return false;
    auto* model = window_->GetTabStripModel();
    for (int i = 0; i < model->count(); ++i)
      if (base::UTF16ToUTF8(model->GetWebContentsAt(i)->GetTitle()).find(token) != std::string::npos) {
        model->ActivateTabAt(i);
        return true;
      }
    return false;
  }

  void Skip(const std::string& scenario, const char* why) {
    base::DictValue sample;
    sample.Set("skipped", why);
    Samples(scenario).Append(std::move(sample));
  }
  base::ListValue& Samples(const std::string& scenario) {
    if (!scenarios_.FindList(scenario)) scenarios_.Set(scenario, base::ListValue());
    return *scenarios_.FindList(scenario);
  }

  void Measure(std::string scenario, base::RepeatingCallback<bool(int)> action, int iteration, bool frames, base::OnceClosure next) {
    auto* widget = Widget();
    if (!widget) { Finish(); return; }
    auto p = std::make_shared<Pending>();
    p->scenario = scenario;
    p->next = std::move(next);
    TRACE_EVENT_INSTANT1("views", "Crescent.Bench.Sample", TRACE_EVENT_SCOPE_THREAD, "scenario", scenario);
    p->iteration = iteration;
    target_tab_.reset();
    if (window_) {
      if (const auto y = SidebarHeaderBottomInScreen(window_.get())) p->header_y = *y;
      if (auto* active = window_->GetTabStripModel()->GetActiveTab())
        if (const auto row = FolderRowBoundsInScreen(window_.get(), active)) p->folder_row_y = row->y();
    }
    p->t0 = base::TimeTicks::Now();
    if (frames && widget->GetCompositor()) {
      p->frames = std::make_unique<FrameRecorder>(
          widget->GetCompositor(), p->t0,
          base::BindRepeating([](base::WeakPtr<SidebarBench> bench) {
            base::ListValue rows;
            if (bench && bench->View()) CollectTabs(bench->View(), bench->target_, rows);
            return rows;
          }, weak_.GetWeakPtr()));
      p->frames_open = true;
      p->frames->SetState(base::BindRepeating([](base::WeakPtr<SidebarBench> bench) {
        return bench ? bench->CurrentStripState() : base::DictValue();
      }, weak_.GetWeakPtr()));
      const auto frames_dir = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("crescent-sidebar-bench-frames");
      if (!frames_dir.empty())
        p->frames->SetGrab(base::BindRepeating(&SidebarBench::GrabFrame, weak_.GetWeakPtr(), frames_dir,
                                               scenario + "-" + base::NumberToString(iteration)));
    }
    bool ok;
    {
      TRACE_EVENT1("views", "Crescent.Bench.Action", "scenario", scenario);
      ok = action.Run(iteration);
    }
    p->handled = p->last_busy = base::TimeTicks::Now();
    p->target = target_;
    if (target_tab_) p->tab = target_tab_;
    else if (window_)
      if (auto* active = window_->GetTabStripModel()->GetActiveTab()) p->tab = active->GetWeakPtr();
    if (p->frames) p->frames->Snap("sync");
    if (!ok) {
      p->frames.reset();
      Skip(scenario, "action");
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(p->next));
      return;
    }
    if (auto* compositor = widget->GetCompositor()) {
      compositor->RequestSuccessfulPresentationTimeForNextFrame(base::BindOnce(
          [](base::WeakPtr<SidebarBench> bench, std::shared_ptr<Pending> p, const viz::FrameTimingDetails& details) {
            if (p->presented) return;
            p->presented = true;
            p->present = details.presentation_feedback.timestamp.is_null() ? base::TimeTicks::Now()
                                                                           : details.presentation_feedback.timestamp;
            if (bench) bench->MaybeFinish(p, false);
          },
          weak_.GetWeakPtr(), p));
    } else {
      p->presented = true;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&SidebarBench::Probe, weak_.GetWeakPtr(), p, base::TimeTicks::Now(), 0));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&SidebarBench::MaybeFinish, weak_.GetWeakPtr(), p, true), base::Milliseconds(std::max(3000, FramesMs() + 2000)));
    if (p->frames) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE,
          base::BindOnce([](base::WeakPtr<SidebarBench> bench, std::shared_ptr<Pending> p) {
            p->frames_open = false;
            if (p->tab) {
              p->target_pinned = p->tab->IsPinned() ? 1 : 0;
              p->name_after = base::UTF16ToUTF8(PinName(p->tab->GetContents()));
            }
            if (bench && bench->View()) p->name_fields = static_cast<int>(NameFields(bench->View()).size());
            if (bench) p->strip_end = bench->CurrentStripState();
            if (bench) bench->MaybeFinish(p, false);
          }, weak_.GetWeakPtr(), p),
          base::Milliseconds(FramesMs()));
    }
  }

  // A picture of the sidebar (this window only) as of this frame, written under `dir` with the time from the action in its name.
  void GrabFrame(base::FilePath dir, std::string name, double t_ms) {
    auto* widget = Widget();
    if (!widget) return;
    const base::FilePath path = dir.AppendASCII(base::StringPrintf("%s-%04d.png", name.c_str(), static_cast<int>(t_ms)));
    ui::GrabWindowSnapshotAsPNG(
        widget->GetNativeWindow(), gfx::Rect(0, 0, 300, 900),
        base::BindOnce(
            [](base::FilePath path, scoped_refptr<base::RefCountedMemory> data) {
              if (!data) return;
              base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock()},
                                         base::BindOnce([](base::FilePath path, scoped_refptr<base::RefCountedMemory> data) {
                                           base::WriteFile(path, std::vector<uint8_t>(data->begin(), data->end()));
                                         }, std::move(path), std::move(data)));
            },
            path));
  }

  // The main thread is idle once six posted hops in a row ran within 1.5 ms of being posted;
  // it was last busy when a hop last waited behind other work.
  void Probe(std::shared_ptr<Pending> p, base::TimeTicks posted, int quiet) {
    if (p->finished) return;
    const base::TimeTicks now = base::TimeTicks::Now();
    if (now - posted < base::Microseconds(1500)) {
      ++quiet;
    } else {
      quiet = 0;
      p->last_busy = now;
    }
    if (quiet >= 6) {
      p->idled = true;
      p->idle = p->last_busy;
      // What the person finally sees: the first frame after the follow-up work (none if nothing changed again).
      if (auto* widget = Widget(); widget && widget->GetCompositor()) {
        widget->GetCompositor()->RequestSuccessfulPresentationTimeForNextFrame(base::BindOnce(
            [](base::WeakPtr<SidebarBench> bench, std::shared_ptr<Pending> p, const viz::FrameTimingDetails& details) {
              if (p->after_idle_done) return;
              p->after_idle_done = true;
              p->after_idle = details.presentation_feedback.timestamp.is_null() ? base::TimeTicks::Now()
                                                                                : details.presentation_feedback.timestamp;
              if (bench) bench->MaybeFinish(p, false);
            },
            weak_.GetWeakPtr(), p));
      }
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE,
          base::BindOnce([](base::WeakPtr<SidebarBench> bench, std::shared_ptr<Pending> p) {
            if (p->after_idle_done) return;
            p->after_idle_done = true;  // no frame: nothing changed after idle
            if (bench) bench->MaybeFinish(p, false);
          }, weak_.GetWeakPtr(), p),
          base::Milliseconds(400));
      MaybeFinish(p, false);
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&SidebarBench::Probe, weak_.GetWeakPtr(), p, base::TimeTicks::Now(), quiet));
  }

  void MaybeFinish(std::shared_ptr<Pending> p, bool timeout) {
    if (p->finished) return;
    if (!timeout && !(p->presented && p->idled && p->after_idle_done && !p->frames_open)) return;
    p->finished = true;
    base::DictValue sample;
    sample.Set("iteration", p->iteration);
    sample.Set("target", p->target);
    sample.Set("target_pinned", p->target_pinned);
    sample.Set("name_fields", p->name_fields);
    sample.Set("header_y", p->header_y);
    sample.Set("strip_end", std::move(p->strip_end));
    sample.Set("folder_row_y", p->folder_row_y);
    sample.Set("name_after", p->name_after);
    if (p->frames) sample.Set("recording", p->frames->Take());
    sample.Set("t0_us", static_cast<double>(Us(p->t0)));
    sample.Set("handled_ms", Ms(p->handled - p->t0));
    sample.Set("present_ms", p->presented && !p->present.is_null() ? Ms(p->present - p->t0) : -1.0);
    sample.Set("idle_ms", p->idled ? Ms(p->idle - p->t0) : -1.0);
    sample.Set("after_idle_present_ms", !p->after_idle.is_null() ? Ms(p->after_idle - p->t0) : -1.0);
    sample.Set("end_us", static_cast<double>(Us(base::TimeTicks::Now())));
    if (timeout) sample.Set("timeout", true);
    Samples(p->scenario).Append(std::move(sample));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, std::move(p->next), base::Milliseconds(300));
  }

  void Finish() {
    base::DictValue result;
    base::DictValue spec;
    spec.Set("spaces", spec_.spaces);
    spec.Set("pins", spec_.pins);
    spec.Set("folders", spec_.folders);
    spec.Set("today", spec_.today);
    spec.Set("favorites", spec_.favorites);
    spec.Set("collapsed", spec_.collapsed);
    spec.Set("iterations", spec_.iterations);
    spec.Set("seed", spec_.seed);
    result.Set("spec", std::move(spec));
    result.Set("marks", marks_.Clone());
    result.Set("scenarios", scenarios_.Clone());
    std::string json;
    base::JSONWriter::WriteWithOptions(result, base::JSONWriter::OPTIONS_PRETTY_PRINT, &json);
    base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock()},
        base::BindOnce([](base::FilePath path, std::string json) {
          base::WriteFile(path, json);
          base::WriteFile(path.AddExtensionASCII("done"), "1");
        }, out_, std::move(json)));
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  BenchSpec spec_;
  base::FilePath out_;
  base::TimeTicks created_;
  std::vector<std::string> spaces_;
  std::vector<std::vector<std::string>> folders_;
  std::set<std::string> opened_;
  std::vector<std::string> loaded_;
  std::string target_, folder_target_;
  base::WeakPtr<tabs::TabInterface> target_tab_;  // the page an action is about, when it is not the one in front
  base::WeakPtr<BrowserWindowInterface> other_window_;
  std::vector<Step> steps_;
  base::DictValue marks_, scenarios_;
  int account_tries_ = 0;
  base::WeakPtrFactory<SidebarBench> weak_{this};
};

}  // namespace

void MaybeStartSidebarBench(BrowserWindowInterface* browser) {
  static bool started = false;
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  if (started || !browser || !command_line->HasSwitch(kBenchSwitch) ||
      browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || browser->GetProfile()->IsOffTheRecord())
    return;
  started = true;
  base::FilePath out = command_line->GetSwitchValuePath(kBenchOutSwitch);
  if (out.empty()) out = browser->GetProfile()->GetPath().DirName().AppendASCII("sidebar-bench.json");
  // Never freed: it runs once per process, for QA.
  auto* bench = new SidebarBench(browser, ParseSpec(command_line->GetSwitchValueASCII(kBenchSwitch)), out);
  bench->Start();
}

}  // namespace crescent
