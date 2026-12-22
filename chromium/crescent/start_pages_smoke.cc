// Copyright 2026 Crescent Authors. MIT License.
// The start page slot over real files and Chromium's base and ICU (v0.2 step 7, row 21): pages.toml read, kept and dropped; every kind of answer and fallback; the mark;
// the navigations that waited for the files, each filled once; the bounded wait; a mod coming and going; the empty-page checks for each address; the zones at a daylight
// saving edge; and what Settings shows. The browser is a stand-in.
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/i18n/icu_util.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "build/build_config.h"
#include "crescent/page_bar_policy.h"
#include "crescent/pages_urls.h"
#include "crescent/start_page_policy.h"
#include "crescent/start_pages.h"
#include "url/gurl.h"
#include "url/url_util.h"

namespace {

int g_failures = 0;

void Check(bool ok, const std::string& what) {
  if (ok) return;
  ++g_failures;
  fprintf(stderr, "FAIL %s\n", what.c_str());
}

#if BUILDFLAG(IS_POSIX)

using crescent::config::ScheduleEvent;

constexpr char kMorning[] = "chrome://crescent-start/?page=morning";
constexpr char kModPage[] = "chrome-extension://abcd/start.html";

// 2026-03-02 is a Monday.
int64_t At(int day, int hour, int minute) { return (crescent::config::DaysFromCivil(2026, 3, 2) + day) * 86400 + hour * 3600 + minute * 60; }

struct Browser {
  base::FilePath folder;
  bool safe_mode = false;
  bool pages_loaded = false;
  bool mods_settled = true;
  int64_t now = At(0, 8, 0);
  std::vector<crescent::SlotPage> pages = {{"morning", "Morning", "", true}};
  crescent::ModStartAddresses mods;
  std::vector<base::OnceClosure> waiting_for_pages;
  std::vector<crescent::config::PagesScheduleStatus> published;
  int fills = 0;  // FillWaitingTabs
};

class Host : public crescent::StartPagesHost {
 public:
  explicit Host(Browser& browser) : browser_(browser) {}
  base::FilePath ConfigFolder() override { return browser_->folder; }
  bool SafeMode() override { return browser_->safe_mode; }
  void WhenPagesLoaded(base::OnceClosure done) override {
    if (browser_->pages_loaded) std::move(done).Run();
    else browser_->waiting_for_pages.push_back(std::move(done));
  }
  bool PagesLoaded() override { return browser_->pages_loaded; }
  std::vector<crescent::SlotPage> Pages() override { return browser_->pages; }
  crescent::ModStartAddresses Mods() override { return browser_->mods; }
  std::map<std::string, std::string> ModReasons() override { return {}; }
  bool ModsSettled() override { return browser_->mods_settled; }
  int64_t Now() override { return browser_->now; }
  void FillWaitingTabs() override { ++browser_->fills; }
  void Publish(crescent::config::PagesScheduleStatus status) override { browser_->published.push_back(std::move(status)); }

 private:
  const raw_ref<Browser> browser_;
};

constexpr char kSecret[] = "s1";
std::string Marked(const char* address) { return std::string(address) + "#crescent-new-tab=" + kSecret; }

struct Slot {
  Slot(base::test::TaskEnvironment& environment, Browser& browser) : environment(environment), service(std::make_unique<Host>(browser), kSecret) {}
  void Read() {
    service.Reload();
    environment->RunUntilIdle();
  }
  // Without the mark, which every page's and mod's address carries.
  std::string Url(bool launching = false) {
    const std::string url = service.UrlFor(launching).spec();
    if (!url.empty()) Check(url.ends_with(std::string("#crescent-new-tab=") + kSecret), "marked: " + url);
    return crescent::UnmarkedAddress(url);
  }
  const raw_ref<base::test::TaskEnvironment> environment;
  crescent::StartPages service;
};

void Write(const base::FilePath& folder, const std::string& text) { Check(base::WriteFile(folder.AppendASCII("pages.toml"), text), "pages.toml written"); }

void Answers(base::test::TaskEnvironment& environment, const base::FilePath& root) {
  Browser browser;
  browser.folder = root;
  browser.pages_loaded = true;
  Slot slot(environment, browser);
  slot.Read();
  Check(slot.Url().empty(), "no pages.toml is the empty page");
  Write(root, "[[open]]\npage = \"morning\"\n");
  slot.Read();
  Check(slot.Url() == kMorning, "a page of yours");
  Write(root, "[[open]]\npage = \"mod:alex.dashboard\"\n[[open]]\npage = \"morning\"\n");
  slot.Read();
  Check(slot.Url() == kMorning, "a mod that is off is passed over");
  // The browser says when a mod or a page came or went (start_page_ui.cc).
  browser.mods["alex.dashboard"] = kModPage;
  slot.service.Poke();
  Check(slot.Url() == kModPage, "a mod's start page, from the next new tab on");
  browser.mods.clear();
  slot.service.Poke();
  Check(slot.Url() == kMorning, "and falls back when the mod goes");
  browser.pages.clear();
  slot.service.Poke();
  Check(slot.Url().empty(), "a missing page ends at the empty page");
  browser.pages = {{"morning", "Morning", "line 1", false}};
  slot.service.Poke();
  Check(slot.Url().empty(), "a page that does not read");
  browser.pages = {{"morning", "Morning", "", true}};
  slot.service.Poke();

  Write(root, "[[open]]\npage = \"morning\"\n[open.x]\npage = \"a\"\n");
  slot.Read();
  Check(slot.Url() == kMorning, "a file that does not read keeps the last good schedule");
  Check(!browser.published.back().error.empty(), "and the status says why");
  Check(base::DeleteFile(root.AppendASCII("pages.toml")), "deleted");
  slot.Read();
  Check(slot.Url().empty() && browser.published.back().error.empty(), "a file that is gone is no schedule");
  Write(root, "[[open]]\npage = \"morning\"\n");
  slot.Read();
  base::FilePath nowhere = root.AppendASCII("nowhere.toml");
  Check(base::DeleteFile(root.AppendASCII("pages.toml")) && base::CreateSymbolicLink(nowhere, root.AppendASCII("pages.toml")), "a dangling link");
  slot.Read();
  Check(slot.Url() == kMorning && !browser.published.back().error.empty(), "a link that leads nowhere is not an absent file");
  Check(base::DeleteFile(root.AppendASCII("pages.toml")), "removed");
  Check(base::WriteFile(root.AppendASCII("other.toml"), "[[open]]\npage = \"\"\n") && base::CreateSymbolicLink(root.AppendASCII("other.toml"), root.AppendASCII("pages.toml")), "a link to a file");
  slot.Read();
  Check(slot.Url() == kMorning && !browser.published.back().error.empty(), "a link is not followed");
  Check(base::DeleteFile(root.AppendASCII("pages.toml")), "removed");
  browser.safe_mode = true;
  Write(root, "[[open]]\npage = \"morning\"\n");
  slot.Read();
  Check(slot.Url().empty(), "safe mode");
  browser.safe_mode = false;

  Write(root, "tz = \"Nowhere/Nothing\"\n[[open]]\npage = \"morning\"\n");
  slot.Read();
  Check(slot.Url() == kMorning && browser.published.back().warnings.size() == 1, "an unknown zone is a warning, and the computer's own is used");

  const crescent::PagesSettings view = slot.service.Settings();
  Check(view.now == "A new tab opens \"Morning\"." && view.rows.size() == 1 && view.rows[0].open, "Settings: " + view.now);
  Check(base::DeleteFile(root.AppendASCII("pages.toml")), "removed");
}

void Waiting(base::test::TaskEnvironment& environment, const base::FilePath& root) {
  Write(root, "[[open]]\npage = \"morning\"\non = [\"launch\"]\n[[open]]\npage = \"weekend\"\n");
  Browser browser;
  browser.folder = root;
  browser.pages.push_back({"weekend", "", "", true});
  Slot slot(environment, browser);
  const GURL startup = slot.service.UrlFor(true);
  const GURL later = slot.service.UrlFor(false);
  Check(crescent::IsBlankStartPageURL(startup) && startup != later, "the empty page before anything is read, and each navigation told apart");
  Check(!slot.service.TakeFill(startup), "nothing to fill yet");
  slot.Read();
  Check(!slot.service.ready() && browser.fills == 0, "not before pages/ is read");
  browser.pages_loaded = true;
  slot.service.Poke();
  environment.RunUntilIdle();
  Check(browser.fills == 1, "asked to fill");
  const std::optional<GURL> first = slot.service.TakeFill(startup);
  Check(first && first->spec() == Marked(kMorning), "the tab startup opened takes the answer for launch");
  Check(!slot.service.TakeFill(startup), "once");
  const std::optional<GURL> second = slot.service.TakeFill(later);
  Check(second && second->spec() == Marked("chrome://crescent-start/?page=weekend"), "a tab the person opened does not");
  Check(!slot.service.TakeFill(GURL("chrome://crescent-start/?blank#crescent-wait=other.1")) && !slot.service.TakeFill(GURL("chrome://crescent-start/?blank")), "only its own");
  Check(slot.Url() == "chrome://crescent-start/?page=weekend", "a launch entry is not for the next new tab");
  Check(slot.Url(true) == kMorning, "and is for a tab startup opens once all is read");
  slot.service.FillWith(GURL("chrome://crescent-start/?page=x"), [&] { Check(slot.service.UrlFor(false).spec() == "chrome://crescent-start/?page=x", "the filled load"); });

  Write(root, "[[open]]\npage = \"mod:alex.dashboard\"\n[[open]]\npage = \"morning\"\n");
  Browser mods;
  mods.folder = root;
  mods.pages_loaded = true;
  mods.mods_settled = false;
  Slot waiting(environment, mods);
  const GURL waited = waiting.service.UrlFor(false);
  waiting.Read();
  Check(!waiting.service.ready(), "a mod's page waits for the mods");
  environment.FastForwardBy(crescent::kReadyDeadline);
  Check(waiting.service.ready() && mods.fills == 1, "but not for ever");
  const std::optional<GURL> fallback = waiting.service.TakeFill(waited);
  Check(fallback && fallback->spec() == Marked(kMorning), "the answer is then given without the mod");
  mods.mods["alex.dashboard"] = kModPage;
  waiting.service.Poke();
  Check(waiting.Url() == kModPage, "which counts from the next new tab once it is there");
  Check(base::DeleteFile(root.AppendASCII("pages.toml")), "removed");
}

void EmptyPages() {
  const GURL morning(kMorning);
  Check(!crescent::IsNewTabPageURL(morning) && crescent::IsStartPageURL(morning), "a page's address alone does not make a tab an empty one");
  Check(crescent::IsNewTabPageURL(GURL("chrome://crescent-start/?blank#crescent-wait=s1.1")), "the empty page that waits is the empty page");
  Check(!crescent::IsNewTabPageURL(GURL(kModPage)), "a mod's page is not by its address");
  Check(crescent::PageBarAddress(GURL("chrome://newtab/"), u"", false).label == crescent::kPageAddressPlaceholder, "the page bar of a marked tab asks for an address");
  Check(crescent::OwnPageName(GURL(Marked(kMorning))) == "morning", "the page is drawn at its marked address");
  Check(!crescent::OwnPageName(GURL("chrome://crescent-page/morning#crescent-new-tab=s1")) && !crescent::OwnPageName(GURL(std::string(kMorning) + "#x")), "and at no other fragment");
}

void Zones() {
  Check(crescent::IcuKnowsZone("Europe/London") && !crescent::IcuKnowsZone("Europe/Nowhere"), "zones");
  // Britain goes forward at 01:00 UTC on 2026-03-29.
  const int64_t change = (crescent::config::DaysFromCivil(2026, 3, 29)) * 86400 + 3600;
  const crescent::config::ZoneRules before = crescent::IcuZoneRules("Europe/London", change - 3600);
  Check(before.offset == 0 && !before.changes.empty() && before.changes[0].at == change && before.changes[0].offset == 3600, "the change ahead");
  const crescent::config::ZoneRules after = crescent::IcuZoneRules("Europe/London", change);
  Check(after.offset == 3600, "and behind");
  Check(crescent::config::CheckZoneRules(before, change - 3600).empty() && crescent::config::CheckZoneRules(after, change).empty(), "usable rules");
}

#endif  // BUILDFLAG(IS_POSIX)

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
#if BUILDFLAG(IS_POSIX)
  TestTimeouts::Initialize();
  Check(base::i18n::InitializeICU(), "ICU");
  url::AddStandardScheme("chrome", url::SCHEME_WITH_HOST);
  url::AddStandardScheme("chrome-extension", url::SCHEME_WITH_HOST);
  base::test::TaskEnvironment environment(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp");
  const base::FilePath root = temp.GetPath();
  Answers(environment, root);
  Waiting(environment, root);
  EmptyPages();
  Zones();
#endif
  if (g_failures) fprintf(stderr, "%d failures\n", g_failures);
  return g_failures == 0 ? 0 : 1;
}
