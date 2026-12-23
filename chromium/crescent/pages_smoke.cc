// Copyright 2026 Crescent Authors. MIT License.
// The page service over real folders and Chromium's base: the last good version of a page, edits, a bad section beside good ones, the limits, a script whose output
// lies about its shape, what mods may set and what a page is sent. Then what a page fetches: the fetcher's limits and refusals over Chromium's test URL loader
// factory, the OK a page needs before anything is asked, and the states of a fetched section. Then `unwatched` over a stand-in history: the second OK, what of the
// history a page is given, deletion, and answers that come late. And a calendar whose address is a secret: asked for by name, and in nothing the page is sent. The browser's side of it (the runner, the config folder's watch, Local State, the network, the history
// service) is a stand-in: that the network service refuses a name that resolves to a local address is the live check's.
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ref.h"
#include "base/json/json_writer.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/pages_fetch.h"
#include "crescent/pages_service.h"
#include "crescent/pages_urls.h"
#include "crescent/pages_view.h"
#include "crescent/secret_source.h"
#include "native/core/config/history_match.h"
#include "native/core/config/pages_calendar.h"
#include "native/core/config/secrets.h"
#include "mojo/core/embedder/embedder.h"
#include "net/base/ip_address.h"
#include "net/base/ip_endpoint.h"
#include "net/base/load_flags.h"
#include "net/base/net_errors.h"
#include "net/http/http_request_headers.h"
#include "net/http/http_status_code.h"
#include "net/url_request/redirect_info.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/url_loader_completion_status.h"
#include "services/network/public/cpp/weak_wrapper_shared_url_loader_factory.h"
#include "services/network/public/mojom/client_security_state.mojom.h"
#include "services/network/public/mojom/fetch_api.mojom.h"
#include "services/network/public/mojom/url_loader_factory.mojom.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "services/network/test/test_url_loader_factory.h"
#include "services/network/test/test_utils.h"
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

struct Run {
  crescent::ScriptRequest request;
  base::OnceCallback<void(crescent::ScriptResult)> done;
};

// One query of the history that waits for the test to answer it.
struct Asked {
  std::string host;
  base::Time since;
  int max = 0;
  base::CancelableTaskTracker::IsCanceledCallback cancelled;
  crescent::HistorySource::Visits done;
};

// What one Profile keeps: its history agreements and its history.
struct Kept {
  std::map<std::string, std::vector<std::string>> agreed;
  std::vector<Asked> asked;
  base::RepeatingClosureList deleted;
};

class FakeHistory : public crescent::HistorySource {
 public:
  explicit FakeHistory(Kept& kept) : kept_(kept) {}
  void Query(const std::string& host, base::Time since, int max, base::CancelableTaskTracker* tracker, Visits done) override {
    Asked asked;
    asked.host = host;
    asked.since = since;
    asked.max = max;
    Check(tracker != nullptr, "a page's question can be taken back");
    if (tracker) tracker->NewTrackedTaskId(&asked.cancelled);
    asked.done = std::move(done);
    kept_->asked.push_back(std::move(asked));
  }
  base::CallbackListSubscription OnDeleted(base::RepeatingClosure callback) override { return kept_->deleted.Add(std::move(callback)); }

 private:
  const raw_ref<Kept> kept_;
};

struct Browser {
  base::FilePath folder;
  std::string refusal;
  std::vector<Run> runs;
  std::vector<uint64_t> cancelled;
  std::map<std::string, std::set<std::string>> allowed;  // what Local State holds
  std::vector<base::RepeatingClosure> watchers;         // every service that reads it
  Kept kept;
  network::TestURLLoaderFactory network;
  std::map<std::string, std::string> secrets;
  int secret_asks = 0;
  base::RepeatingCallbackList<void(const std::string&)> secret_watchers;

  // The secrets as the browser's service answers: every value, or why there is none.
  void Values(const std::vector<std::string>& names, base::OnceCallback<void(crescent::SecretAnswer)> done) {
    ++secret_asks;
    crescent::SecretAnswer answer;
    for (const std::string& name : names) {
      const auto found = secrets.find(name);
      if (found == secrets.end()) {
        answer.problem = crescent::config::MissingSecretsText({name});
      } else {
        answer.values.emplace_back(name, found->second);
      }
    }
    std::move(done).Run(std::move(answer));
  }
  void SetSecret(const std::string& name, const std::string& value) {
    if (value.empty()) {
      secrets.erase(name);
    } else {
      secrets[name] = value;
    }
    secret_watchers.Notify(name);
  }
};

class Host : public crescent::PagesHost {
 public:
  explicit Host(Browser& browser) : Host(browser, browser.kept) {}
  Host(Browser& browser, Kept& kept) : browser_(browser), kept_(kept), history_(kept) {}
  base::FilePath ConfigFolder() override { return browser_->folder; }
  std::string ProgramsRefusal() override { return browser_->refusal; }
  uint64_t RunScript(crescent::ScriptRequest request, base::OnceCallback<void(crescent::ScriptResult)> done) override {
    browser_->runs.push_back({std::move(request), std::move(done)});
    return browser_->runs.size();
  }
  void CancelScript(uint64_t run) override { browser_->cancelled.push_back(run); }
  std::set<std::string> AllowedHosts(const std::string& page) override {
    const auto found = browser_->allowed.find(page);
    return found == browser_->allowed.end() ? std::set<std::string>() : found->second;
  }
  void SetAllowedHosts(const std::string& page, const std::set<std::string>& hosts) override {
    if (hosts.empty()) {
      browser_->allowed.erase(page);
    } else {
      browser_->allowed[page] = hosts;
    }
    for (const base::RepeatingClosure& watcher : browser_->watchers) watcher.Run();
  }
  void WatchAllowed(base::RepeatingClosure changed) override { browser_->watchers.push_back(std::move(changed)); }
  std::vector<std::string> AllowedHistory(const std::string& page) override {
    const auto found = kept_->agreed.find(page);
    return found == kept_->agreed.end() ? std::vector<std::string>() : found->second;
  }
  void SetAllowedHistory(const std::string& page, const std::vector<std::string>& hosts) override {
    if (hosts.empty()) {
      kept_->agreed.erase(page);
    } else {
      kept_->agreed[page] = hosts;
    }
  }
  std::vector<std::string> AllowedHistoryPages() override {
    std::vector<std::string> pages;
    for (const auto& [page, hosts] : kept_->agreed) pages.push_back(page);
    return pages;
  }
  crescent::HistorySource* History() override { return &history_; }
  std::vector<std::string> AllowedPages() override {
    std::vector<std::string> pages;
    for (const auto& [page, hosts] : browser_->allowed) pages.push_back(page);
    return pages;
  }
  scoped_refptr<network::SharedURLLoaderFactory> LoaderFactory() override { return browser_->network.GetSafeWeakWrapper(); }
  crescent::SecretSource Secrets() override { return base::BindRepeating(&Browser::Values, base::Unretained(&*browser_)); }
  void WatchSecrets(base::RepeatingCallback<void(const std::string&)> changed) override { secrets_ = browser_->secret_watchers.Add(std::move(changed)); }

 private:
  const raw_ref<Browser> browser_;
  base::CallbackListSubscription secrets_;
  const raw_ref<Kept> kept_;
  FakeHistory history_;
};

class World {
 public:
  explicit World(base::test::TaskEnvironment& environment) : environment_(environment) {
    Check(temp_.CreateUniqueTempDir(), "a temporary folder");
    browser.folder = temp_.GetPath();
    service = std::make_unique<crescent::PagesService>(std::make_unique<Host>(browser));
    subscription_ = service->Subscribe(base::BindRepeating([](int* changes) { ++*changes; }, base::Unretained(&changes)));
  }

  base::FilePath Folder(const std::string& page) { return browser.folder.AppendASCII("pages").AppendASCII(page); }
  void Write(const std::string& page, const std::string& name, const std::string& text) {
    Check(base::CreateDirectory(Folder(page)) && base::WriteFile(Folder(page).AppendASCII(name), text), "write " + page + "/" + name);
  }
  void Reread() {
    service->Reload();
    environment_->RunUntilIdle();
  }
  void Wait(base::TimeDelta time) { environment_->FastForwardBy(time); }

  base::DictValue Page(const std::string& name) { return service->PageDict(name); }
  // One section of a page as the page is sent it; an empty dictionary when it is not there.
  base::DictValue Section(const std::string& page, const std::string& id) {
    const base::DictValue dict = service->PageDict(page);
    if (const base::ListValue* sections = dict.FindList("sections")) {
      for (const base::Value& value : *sections) {
        const std::string* found = value.GetDict().FindString("id");
        if (found && *found == id) return value.GetDict().Clone();
      }
    }
    return base::DictValue();
  }
  std::string Text(const std::string& page, const std::string& id, const char* key) {
    const base::DictValue section = Section(page, id);
    const std::string* found = section.FindString(key);
    return found ? *found : std::string();
  }
  std::string State(const std::string& page, const std::string& id) { return Text(page, id, "state"); }

  // Answers run number `index` (from 0) with what the program printed.
  void Answer(size_t index, const std::string& out, int code = 0, bool over_limit = false) {
    Check(index < browser.runs.size() && !browser.runs[index].done.is_null(), "there is a run to answer");
    if (index >= browser.runs.size() || browser.runs[index].done.is_null()) return;
    crescent::ScriptResult result;
    result.started = true;
    result.run.code = code;
    result.out = out;
    result.over_limit = over_limit;
    std::move(browser.runs[index].done).Run(std::move(result));
  }

  Browser browser;
  std::unique_ptr<crescent::PagesService> service;
  int changes = 0;

 private:
  const raw_ref<base::test::TaskEnvironment> environment_;
  base::ScopedTempDir temp_;
  base::CallbackListSubscription subscription_;
};

std::string Problem(const base::DictValue& page) {
  const std::string* found = page.FindString("problem");
  return found ? *found : std::string();
}

std::string Json(const base::DictValue& dict) { return base::WriteJson(dict).value_or(std::string()); }

constexpr char kPage[] =
    "v = 1\ntitle = \"Morning\"\ncolumns = 2\n"
    "[[section]]\nid = \"note\"\nkind = \"html\"\nfile = \"note.html\"\n"
    "[[section]]\nid = \"ci\"\nkind = \"script\"\nrun = \"ci\"\nevery = \"1m\"\n"
    "[[section]]\nid = \"sent\"\nkind = \"mod\"\nmod = \"a.sender\"\n"
    "[[section]]\nid = \"news\"\nkind = \"feed\"\nfeed = \"https://example.com/feed\"\n"
    "[[section]]\nid = \"wrong\"\nkind = \"nonsense\"\n";

constexpr char kList[] = R"json({"v":1,"layout":"list","items":[{"title":"<img src=x onerror=alert(1)>","url":"https://example.com/"},{"title":"two","url":"javascript:alert(1)"}]})json";

void LastGoodAndEdits(base::test::TaskEnvironment& environment) {
  World world(environment);
  world.Write("morning", "page.toml", kPage);
  world.Write("morning", "note.html", "<p>hello</p><script>document.title = 'ran'</script>");
  Check(*world.Page("morning").FindString("state") == "loading", "before the first read a page is loading");
  world.Reread();
  base::DictValue page = world.Page("morning");
  Check(*page.FindString("state") == "ok" && *page.FindString("title") == "Morning" && page.FindInt("columns") == 2, "the page as read");
  Check(page.FindList("sections")->size() == 4 && Json(page).find("nonsense") == std::string::npos, "a section that is wrong is left out and the others stay");
  Check(!page.FindList("notes")->empty(), "and the page says so");
  Check(world.State("morning", "note") == "ok" && world.Text("morning", "note", "frame").starts_with("chrome-untrusted://crescent-page-html/morning/note?v="), "an html section is a frame");
  Check(Json(page).find("hello") == std::string::npos, "its markup is never in what the page is sent");
  const scoped_refptr<base::RefCountedString> html = world.service->HtmlFor("morning", "note");
  Check(html && html->as_string().starts_with("<p>hello</p>"), "the frame is served the file");
  Check(!world.service->HtmlFor("morning", "ci") && !world.service->HtmlFor("morning", "nothing") && !world.service->HtmlFor("other", "note"), "nothing else is served");
  Check(world.State("morning", "news") == "waiting", "a section that fetches waits for the person's OK");

  const std::string frame = world.Text("morning", "note", "frame");
  const int before = world.changes;
  world.Reread();
  Check(world.changes == before, "a read that finds nothing new says nothing");
  Check(world.service->HtmlFor("morning", "note") == html, "and the files held are the ones of before, not copies");
  world.Write("morning", "note.html", "<p>changed</p>");
  world.Reread();
  Check(world.changes > before && world.Text("morning", "note", "frame") != frame, "an edit of the file shows as a new frame");

  world.Write("morning", "page.toml", "v = 1\ntitle = \"Broken");
  world.Reread();
  page = world.Page("morning");
  Check(*page.FindString("state") == "ok" && *page.FindString("title") == "Morning" && page.FindList("sections")->size() == 4, "the last good page stays");
  Check(Problem(page).starts_with("Showing the last version that read; its programs do not run until it reads again. page.toml: "), "and says why: " + Problem(page));
  world.Write("morning", "page.toml", std::string("v = 1\n#") + std::string(70 * 1024, 'x'));
  world.Reread();
  Check(Problem(world.Page("morning")).find("larger than 64 KiB") != std::string::npos && *world.Page("morning").FindString("title") == "Morning", "one that is too large too");
  world.Write("morning", "page.toml", "v = 1\ntitle = \"Evening\"\n");
  world.Reread();
  page = world.Page("morning");
  Check(*page.FindString("title") == "Evening" && Problem(page).empty() && page.FindList("sections")->empty(), "the next version that reads is taken");

  world.Write("fresh", "page.toml", "v = ");
  world.Reread();
  Check(*world.Page("fresh").FindString("state") == "error" && !Problem(world.Page("fresh")).empty(), "a page that never read says why");
  Check(base::DeletePathRecursively(world.Folder("morning")), "delete");
  world.Reread();
  Check(*world.Page("morning").FindString("state") == "missing", "a folder that is gone is a page that is gone");
  Check(world.Page("<b>").FindString("name")->empty() && Json(world.Page("<b>")).find("<b>") == std::string::npos, "a name that is no page's is not said back");
}

void HtmlFiles(base::test::TaskEnvironment& environment) {
  World world(environment);
  world.Write("p", "page.toml", "v = 1\n[[section]]\nid = \"a\"\nkind = \"html\"\nfile = \"a.html\"\n");
  world.Reread();
  Check(world.State("p", "a") == "error", "a file that is not there");
  world.Write("p", "a.html", "<link rel=preconnect href=https://example.com>");
  world.Reread();
  Check(world.State("p", "a") == "error" && !world.service->HtmlFor("p", "a"), "a link element is refused");
  Check(base::DeleteFile(world.Folder("p").AppendASCII("a.html")), "delete");
  Check(base::WriteFile(world.browser.folder.AppendASCII("outside.html"), "<p>outside</p>"), "write");
  Check(base::CreateSymbolicLink(world.browser.folder.AppendASCII("outside.html"), world.Folder("p").AppendASCII("a.html")), "link");
  world.Reread();
  Check(world.State("p", "a") == "error" && !world.service->HtmlFor("p", "a"), "a link is not followed");
}

void Limits(base::test::TaskEnvironment& environment) {
  World world(environment);
  std::string many = "v = 1\n";
  for (int i = 0; i < 30; ++i) many += "[[section]]\nid = \"s" + std::to_string(i) + "\"\nkind = \"mod\"\nmod = \"a.b\"\n";
  for (int i = 10; i < 30; ++i) world.Write("p" + std::to_string(i), "page.toml", many);
  world.Reread();
  Check(world.Page("p10").FindList("sections")->size() == 24, "24 sections");
  Check(*world.Page("p25").FindString("state") == "ok" && *world.Page("p26").FindString("state") == "missing", "16 pages");
}

void Scripts(base::test::TaskEnvironment& environment) {
  World world(environment);
  world.Write("morning", "page.toml", kPage);
  world.browser.refusal = "Turn on Run my programs.";
  world.Reread();
  Check(world.browser.runs.empty(), "nothing runs for a page that is not open");
  world.service->AddViewer("morning");
  Check(world.browser.runs.empty() && world.State("morning", "ci") == "waiting" && world.Text("morning", "ci", "message") == "Turn on Run my programs.",
        "with programs off the section waits for the person");
  world.browser.refusal.clear();
  world.Wait(base::Seconds(5));
  Check(world.browser.runs.size() == 1, "allowed again, it runs at once");
  if (world.browser.runs.empty()) return;
  const crescent::ScriptRequest& request = world.browser.runs[0].request;
  Check(request.kind == crescent::ScriptKind::kPage && request.id == "morning/ci" && request.argv == std::vector<std::string>{"scripts/ci"} &&
            request.declared_in == world.Folder("morning").AppendASCII("page.toml"),
        "the run is the page's script, declared in its page.toml");
  Check(world.State("morning", "ci") == "loading", "loading");
  world.Wait(base::Minutes(3));
  Check(world.browser.runs.size() == 1, "one run at a time");

  const char* const lies[] = {
      "not json", "[1,2]", R"({"v":2,"layout":"list","items":[]})", R"({"v":1,"layout":"html","html":"<b>"})", R"({"v":1,"layout":"list","items":"no"})",
      R"({"v":1,"layout":"quotes"})"};
  size_t next = 0;
  for (const char* lie : lies) {
    world.Answer(next, lie);
    Check(world.State("morning", "ci") == "error" && world.Section("morning", "ci").FindList("items") == nullptr, std::string("not drawn: ") + lie);
    world.Wait(base::Seconds(65));
    ++next;
    Check(world.browser.runs.size() == next + 1, "it runs again after its time");
    if (world.browser.runs.size() != next + 1) return;
  }
  world.Answer(next++, kList, 0, /*over_limit=*/true);
  Check(world.State("morning", "ci") == "error", "output over the limit is not drawn");
  world.Wait(base::Seconds(65));
  world.Answer(next++, kList);
  base::DictValue section = world.Section("morning", "ci");
  Check(world.State("morning", "ci") == "ok" && world.Text("morning", "ci", "layout") == "list", "a good answer");
  const base::ListValue* items = section.FindList("items");
  Check(items && items->size() == 1 && *(*items)[0].GetDict().FindString("title") == "<img src=x onerror=alert(1)>", "markup is text, as written");
  Check(world.Text("morning", "ci", "note").starts_with("1 left out: "), "an item whose address is not http or https is left out, and the section says so");
  world.Wait(base::Seconds(65));
  world.Answer(next++, "", 1);
  Check(world.State("morning", "ci") == "ok" && world.Text("morning", "ci", "note").starts_with("Showing the last answer: scripts/ci "), "a failure keeps the last answer and says so");

  world.Wait(base::Seconds(65));
  Check(world.browser.runs.size() == next + 1, "running again");
  world.Write("morning", "page.toml", "v = 1\n[[section]]\nid = \"ci\"\nkind = \"script\"\nrun = \"other\"\n");
  world.Reread();
  Check(world.browser.cancelled.size() == 1 && world.browser.cancelled[0] == next + 1, "a section that changed stops its run");
  world.Answer(next, kList);
  Check(world.Section("morning", "ci").FindList("items") == nullptr, "and the old script's answer is not taken");
  Check(!world.browser.runs.empty() && world.browser.runs.back().request.argv[0] == "scripts/other", "the new one runs");

  const size_t runs = world.browser.runs.size();
  world.service->HideViewer("morning");
  world.service->StopIfUnshown("morning");
  world.Answer(runs - 1, kList);
  world.Wait(base::Hours(2));
  Check(world.browser.runs.size() == runs, "nothing runs once the page is closed");
}

// Programs run only while a page is shown, never sooner than their interval after their last run, and stop when the page is hidden for good or its last place goes.
void ShownAndHidden(base::test::TaskEnvironment& environment) {
  World world(environment);
  world.Write("morning", "page.toml", kPage);
  world.Reread();
  crescent::PagesService& service = *world.service;
  std::vector<Run>& runs = world.browser.runs;
  std::vector<uint64_t>& cancelled = world.browser.cancelled;
  service.AddViewer("morning");
  Check(runs.size() == 1, "shown, it runs");
  if (runs.size() != 1) return;
  service.HideViewer("morning");
  world.Wait(base::Seconds(4));
  service.AddViewer("morning");
  world.Wait(base::Seconds(10));
  Check(cancelled.empty(), "a page hidden for a moment keeps its run");
  service.HideViewer("morning");
  world.Wait(base::Seconds(6));
  Check(cancelled == std::vector<uint64_t>{1}, "hidden for good, its run is stopped");
  world.Answer(0, kList);
  Check(world.Section("morning", "ci").FindList("items") == nullptr, "and the answer is dropped");
  for (int i = 0; i < 3; ++i) {
    service.AddViewer("morning");
    service.HideViewer("morning");
    service.StopIfUnshown("morning");
  }
  Check(runs.size() == 1, "opening it again does not run it before its time");
  Check(world.Text("morning", "ci", "message").find("a short time ago") != std::string::npos, "and the section says so, not that it is loading");
  service.AddViewer("morning");
  world.Wait(base::Seconds(70));
  Check(runs.size() == 2, "after its time it runs");
  service.AddViewer("morning");
  service.HideViewer("morning");
  service.StopIfUnshown("morning");
  Check(cancelled.size() == 1, "one place of two that goes stops nothing");
  service.HideViewer("morning");
  service.StopIfUnshown("morning");
  Check(cancelled.size() == 2, "the last one that goes stops the run at once");
}

// A page whose files do not read, and a pages/ that cannot be listed.
void UnreadPages(base::test::TaskEnvironment& environment) {
  World world(environment);
  world.Write("morning", "page.toml", kPage);
  world.Reread();
  world.Write("morning", "page.toml", "v = [");
  world.Reread();
  world.service->AddViewer("morning");
  Check(world.browser.runs.empty(), "a page that keeps its last version runs nothing");
  Check(Problem(world.Page("morning")).find("its programs do not run") != std::string::npos, "and says so");
  world.Write("morning", "page.toml", kPage);
  world.Reread();
  Check(world.browser.runs.size() == 1, "it reads again: it runs");
  const base::FilePath pages = world.browser.folder.AppendASCII("pages");
  Check(base::SetPosixFilePermissions(pages, 0), "chmod");
  world.Reread();
  Check(Problem(world.Page("morning")).find("your pages folder can't be read") != std::string::npos, "an open page says that pages/ cannot be listed");
  Check(world.browser.cancelled.size() == 1, "and its run is stopped");
  world.Wait(base::Hours(1));
  Check(world.browser.runs.size() == 1, "and nothing more runs");
  Check(base::SetPosixFilePermissions(pages, 0700), "chmod back");
}

void AllPagesTogether(base::test::TaskEnvironment& environment) {
  World world(environment);
  const std::string big(256 * 1024, 'a');
  for (int page = 0; page < 3; ++page) {
    std::string toml = "v = 1\n";
    for (int i = 0; i < 24; ++i) {
      const std::string name = "f" + std::to_string(i);
      toml += "[[section]]\nid = \"" + name + "\"\nkind = \"html\"\nfile = \"" + name + ".html\"\n";
      world.Write("p" + std::to_string(page), name + ".html", big);
    }
    world.Write("p" + std::to_string(page), "page.toml", toml);
  }
  world.Reread();
  int held = 0;
  for (int page = 0; page < 3; ++page) {
    for (int i = 0; i < 24; ++i) held += world.service->HtmlFor("p" + std::to_string(page), "f" + std::to_string(i)) ? 1 : 0;
  }
  Check(held == 64, "16 MiB of html files for all pages together: " + std::to_string(held));
  Check(world.Text("p2", "f23", "message").find("more than 16 MiB together") != std::string::npos, "what is past it says why");
}

void Mods(base::test::TaskEnvironment& environment) {
  World world(environment);
  world.Write("morning", "page.toml", kPage);
  world.Write("other", "page.toml", "v = 1\n[[section]]\nid = \"theirs\"\nkind = \"mod\"\nmod = \"b.other\"\n");
  Check(world.service->SetModSection("a.sender", "morning", "sent", base::DictValue().Set("v", 1)).starts_with("BUSY: "), "nothing is taken before pages/ is read");
  world.Reread();
  std::vector<std::string> shown;
  const base::CallbackListSubscription heard = world.service->OnPageShown(base::BindRepeating(
      [](std::vector<std::string>* shown, const std::string& page, const std::set<std::string>& mods) {
        for (const std::string& mod : mods) shown->push_back(page + " " + mod);
      },
      base::Unretained(&shown)));
  Check(world.State("morning", "sent") == "off", "a mod that is not on");
  world.service->Shown("morning");
  Check(shown.empty(), "no mod is told while none is on");
  world.service->SetModsOn({"a.sender"});
  Check(world.State("morning", "sent") == "empty", "nothing sent yet");
  world.service->Shown("morning");
  world.service->Shown("other");
  Check(shown == std::vector<std::string>{"morning a.sender"}, "only the mods of the page's own sections hear it was shown");

  const base::ListValue pages = world.service->ModPages("a.sender");
  Check(pages.size() == 1 && *pages[0].GetDict().FindString("name") == "morning" && pages[0].GetDict().FindList("sections")->size() == 1, "a mod is told of its own sections only");
  Check(world.service->ModPages("c.none").empty(), "and nothing of the others");

  base::DictValue data = base::DictValue().Set("v", 1).Set("layout", "text").Set("text", "<b>hi</b>");
  Check(world.service->SetModSection("a.sender", "other", "theirs", data).starts_with("NOT_AVAILABLE: "), "not another mod's section");
  Check(world.service->SetModSection("a.sender", "morning", "note", data).starts_with("NOT_AVAILABLE: "), "not an html section");
  Check(world.service->SetModSection("a.sender", "nothing", "sent", data).starts_with("NOT_AVAILABLE: "), "not a page that is not there");
  Check(world.service->SetModSection("a.sender", "morning", "sent", base::DictValue().Set("v", 1).Set("layout", "frame")).starts_with("BAD_ARGUMENTS: "), "data is checked");
  Check(world.State("morning", "sent") == "empty", "and nothing of a refused call is drawn");
  Check(world.service->SetModSection("a.sender", "morning", "sent", data).empty(), "taken");
  Check(world.State("morning", "sent") == "ok" && world.Text("morning", "sent", "text") == "<b>hi</b>", "drawn, as text");
  world.service->SetModsOn({});
  Check(world.State("morning", "sent") == "off", "off");
  world.service->SetModsOn({"a.sender"});
  Check(world.State("morning", "sent") == "empty", "what a mod sent is dropped when it is turned off");

  const int before = world.changes;
  for (int i = 0; i < 5; ++i) Check(world.service->SetModSection("a.sender", "morning", "sent", data).empty(), "taken again");
  Check(world.changes == before, "a page is not told of each");
  world.Wait(base::Milliseconds(300));
  Check(world.changes == before + 1, "it is told of them together");
  world.service->ForgetMod("a.sender");
  Check(world.State("morning", "sent") == "off" && world.changes == before + 2, "a mod that is gone takes its data in the same call");
  world.service->SetModsOn({"a.sender"});
  Check(world.State("morning", "sent") == "empty", "and it is not there when the mod is back");

  base::ListValue many;
  for (int i = 0; i < 5000; ++i) many.Append("");
  base::Value deep(base::Value::Type::LIST);
  for (int i = 0; i < 8; ++i) deep = base::Value(base::ListValue().Append(std::move(deep)));
  const auto refused = [&](base::Value value) {
    base::DictValue big = data.Clone();
    big.Set("more", std::move(value));
    return world.service->SetModSection("a.sender", "morning", "sent", big) == "BAD_ARGUMENTS: the data is larger than a section takes";
  };
  Check(refused(base::Value(std::move(many))), "too many values");
  Check(refused(std::move(deep)), "too deep");
  Check(refused(base::Value(std::string(70 * 1024, 'x'))), "too much text");
}

// ---- The fetcher ----

std::string Body(const crescent::PageAnswer& answer) { return answer.body ? answer.body->as_string() : std::string(); }

crescent::PagesFetch::Wanted Always() {
  return base::BindRepeating([]() { return true; });
}

struct Answers {
  std::vector<crescent::PageAnswer> got;
  crescent::PagesFetch::Done Take() {
    return base::BindOnce([](std::vector<crescent::PageAnswer>* got, crescent::PageAnswer answer) { got->push_back(std::move(answer)); }, base::Unretained(&got));
  }
};

network::mojom::URLResponseHeadPtr HeadFrom(const std::string& ip) {
  network::mojom::URLResponseHeadPtr head = network::CreateURLResponseHead(net::HTTP_OK);
  net::IPAddress address;
  Check(address.AssignFromIPLiteral(ip), "an address");
  head->remote_endpoint = net::IPEndPoint(address, 443);
  return head;
}

// `hops` redirects from `from`, the last to `to`, then "body" there.
void Redirecting(network::TestURLLoaderFactory& network, const std::string& from, const std::string& to, int hops = 1) {
  network::TestURLLoaderFactory::Redirects redirects;
  for (int i = 1; i <= hops; ++i) {
    net::RedirectInfo info;
    info.status_code = 302;
    info.new_method = "GET";
    info.new_url = GURL(i == hops ? to : "https://example.com/hop" + std::to_string(i));
    redirects.emplace_back(info, network::CreateURLResponseHead(net::HTTP_FOUND));
  }
  network.AddResponse(GURL(from), network::CreateURLResponseHead(net::HTTP_OK), "body", network::URLLoaderCompletionStatus(net::OK), std::move(redirects));
}

void Fetcher(base::test::TaskEnvironment& environment) {
  network::TestURLLoaderFactory network;
  crescent::PagesFetch fetch(network.GetSafeWeakWrapper(), crescent::SecretSource());
  Answers answers;
  const auto one = [&](const std::string& address) {
    const size_t before = answers.got.size();
    fetch.Fetch(address, Always(), answers.Take());
    environment.RunUntilIdle();
    Check(answers.got.size() == before + 1, "one answer for " + address);
    return answers.got.size() > before ? answers.got.back() : crescent::PageAnswer();
  };

  for (const char* refused : {"http://example.com/", "https://127.0.0.1/", "https://[::1]/", "https://localhost/", "https://a:b@example.com/", "file:///etc/passwd"}) {
    Check(!one(refused).ok, std::string("not asked: ") + refused);
  }
  Check(network.total_requests() == 0, "and nothing went to the network for them");

  // What a request carries, and what it does not.
  fetch.Fetch("https://example.com/asked", Always(), answers.Take());
  environment.RunUntilIdle();
  Check(network.NumPending() == 1, "one request");
  if (network.NumPending() == 1) {
    const network::TestURLLoaderFactory::PendingRequest& pending = *network.GetPendingRequest(0);
    const network::ResourceRequest& request = pending.request;
    Check(request.credentials_mode == network::mojom::CredentialsMode::kOmit, "no cookies or credentials");
    Check(request.referrer.is_empty() && request.referrer_policy == net::ReferrerPolicy::NO_REFERRER, "no referrer");
    Check((request.load_flags & net::LOAD_DISABLE_CACHE) && (request.load_flags & net::LOAD_DO_NOT_SAVE_COOKIES), "nothing to or from the cache");
    Check(request.headers.GetHeader(net::HttpRequestHeaders::kUserAgent) == std::optional<std::string>("CrescentPages/1.0"), "the fixed user agent");
    Check(request.headers.GetHeader(net::HttpRequestHeaders::kAcceptLanguage) == std::optional<std::string>("en"), "the same language for everyone");
    Check(request.trusted_params && request.trusted_params->client_security_state &&
              request.trusted_params->client_security_state->ip_address_space == network::mojom::IPAddressSpace::kPublic &&
              request.trusted_params->client_security_state->local_network_access_request_policy == network::mojom::LocalNetworkAccessRequestPolicy::kBlock,
          "asked as a public site: local addresses are refused at the connection");
    Check((pending.options & network::mojom::kURLLoadOptionBlockLocalRequest) != 0, "and by the load's own option");
  }
  environment.FastForwardBy(base::Seconds(19));
  Check(answers.got.size() == 6, "still waiting");
  environment.FastForwardBy(base::Seconds(2));
  Check(answers.got.size() == 7 && !answers.got.back().ok && answers.got.back().problem.find("20 seconds") != std::string::npos, "20 seconds");

  network.AddResponse("https://example.com/404", "x", net::HTTP_NOT_FOUND);
  Check(one("https://example.com/404").problem.find("404") != std::string::npos, "what the site answered");
  network.AddResponse("https://example.com/full", std::string(2 * 1024 * 1024, 'x'));
  Check(one("https://example.com/full").ok, "2 MiB is taken");
  network.AddResponse("https://example.com/big", std::string(2 * 1024 * 1024 + 1, 'x'));
  Check(one("https://example.com/big").problem.find("2 MiB") != std::string::npos, "not a byte more");
  network.AddResponse(GURL("https://example.com/local"), network::mojom::URLResponseHead::New(), "",
                      network::URLLoaderCompletionStatus(net::ERR_BLOCKED_BY_LOCAL_NETWORK_ACCESS_CHECKS));
  Check(one("https://example.com/local").problem.find("local network") != std::string::npos, "the network service's refusal is said");
  for (const char* ip : {"224.0.0.1", "192.0.2.4", "64:ff9b::a00:1"}) {
    const std::string address = std::string("https://example.com/peer-") + ip;
    network.AddResponse(GURL(address), HeadFrom(ip), "body", network::URLLoaderCompletionStatus(net::OK));
    Check(!one(address).ok, std::string("an answer from a special address is not used: ") + ip);
  }
  network.AddResponse(GURL("https://example.com/public"), HeadFrom("93.184.216.34"), "body", network::URLLoaderCompletionStatus(net::OK));
  Check(Body(one("https://example.com/public")) == "body", "a public one is");

  Redirecting(network, "https://example.com/to-http", "http://example.com/x");
  Check(one("https://example.com/to-http").problem.find("not https") != std::string::npos, "a redirect to http");
  Redirecting(network, "https://example.com/to-loopback", "https://127.0.0.1/x");
  Check(!one("https://example.com/to-loopback").ok, "a redirect to a local address");
  Redirecting(network, "https://example.com/three", "https://example.com/end", 3);
  Check(one("https://example.com/three").ok, "three redirects");
  Redirecting(network, "https://example.com/four", "https://example.com/end", 4);
  Check(one("https://example.com/four").problem.find("more than 3") != std::string::npos, "not four");

  // At most four at once; one address once a minute; a cancelled ask is not answered.
  environment.FastForwardBy(base::Minutes(2));
  const size_t requests = network.total_requests();
  const size_t answered = answers.got.size();
  std::vector<uint64_t> asks;
  for (int i = 0; i < 6; ++i) asks.push_back(fetch.Fetch("https://example.com/p" + std::to_string(i), Always(), answers.Take()));
  fetch.Fetch("https://example.com/p0", Always(), answers.Take());
  environment.RunUntilIdle();
  Check(network.total_requests() == requests + 4, "four at once, and two asks for one address are one request");
  network.SimulateResponseForPendingRequest("https://example.com/p0", "zero");
  environment.RunUntilIdle();
  Check(answers.got.size() == answered + 2 && network.total_requests() == requests + 5, "both are answered and the next starts");
  fetch.Cancel(asks[1]);
  environment.RunUntilIdle();
  Check(network.total_requests() == requests + 6, "a cancelled request makes room");
  network.SimulateResponseForPendingRequest("https://example.com/p1", "one");
  environment.RunUntilIdle();
  Check(answers.got.size() == answered + 2, "and is never answered");
  Check(Body(one("https://example.com/p0")) == "zero" && network.total_requests() == requests + 6, "asked again within a minute: the same answer, no request");
  environment.FastForwardBy(base::Minutes(1));
  fetch.Fetch("https://example.com/p0", Always(), answers.Take());
  environment.RunUntilIdle();
  Check(network.total_requests() == requests + 7, "after a minute it is asked again");
}

void Unwanted(base::test::TaskEnvironment& environment) {
  network::TestURLLoaderFactory network;
  crescent::PagesFetch fetch(network.GetSafeWeakWrapper(), crescent::SecretSource());
  Answers answers;
  fetch.Fetch("https://example.com/no", base::BindRepeating([]() { return false; }), answers.Take());
  environment.RunUntilIdle();
  Check(network.total_requests() == 0 && answers.got.size() == 1 && answers.got.back().refused, "an ask that is not wanted asks nothing");

  // One that waits its turn is asked about when the turn comes.
  for (int i = 0; i < 4; ++i) fetch.Fetch("https://example.com/h" + std::to_string(i), Always(), answers.Take());
  bool wanted = true;
  fetch.Fetch("https://example.com/h4", base::BindRepeating([](bool* still) { return *still; }, base::Unretained(&wanted)), answers.Take());
  environment.RunUntilIdle();
  wanted = false;
  network.SimulateResponseForPendingRequest("https://example.com/h0", "zero");
  environment.RunUntilIdle();
  Check(network.total_requests() == 4 && answers.got.size() == 3 && answers.got[1].refused != answers.got[2].refused, "not wanted when its turn came");

  // And a redirect is a request of its own.
  int times = 1;
  Redirecting(network, "https://example.com/moved", "https://example.com/there");
  fetch.Fetch("https://example.com/moved", base::BindRepeating([](int* left) { return (*left)-- > 0; }, base::Unretained(&times)), answers.Take());
  environment.RunUntilIdle();
  Check(answers.got.size() == 4 && answers.got.back().refused && !answers.got.back().ok, "a redirect no longer wanted is not followed");

  Check(fetch.kept_for_testing() != 0, "an answer is kept for its minute");
  // The loads that were never answered end first, and that is an answer kept for a minute too.
  environment.FastForwardBy(crescent::kPagesFetchTimeout + base::Seconds(61));
  Check(fetch.kept_for_testing() == 0, "and let go of on time, with nothing else asked");
}

// ---- A page that fetches ----

constexpr char kFetching[] = R"(v = 1
title = "News"
[[section]]
id = "news"
kind = "feed"
feed = "https://news.example.com/"
show = 2
refresh = "5m"
[[section]]
id = "days"
kind = "calendar"
ics = "https://cal.example.org/c.ics"
[[section]]
id = "mine"
kind = "quotes"
symbols = ["BBB", "AAA", "ZZZ"]
source = "script:q"
[[section]]
id = "theirs"
kind = "quotes"
symbols = ["AAA"]
source = "mod:a.stocks"
)";

constexpr char kWebPage[] = "<!doctype html><html><head><link rel=\"alternate\" type=\"application/rss+xml\" href=\"/rss\"></head></html>";
constexpr char kRss[] = "<rss><channel><item><title>one &lt;b&gt;</title><link>/1</link></item><item><title>two</title></item><item><title>three</title></item></channel></rss>";

size_t Items(World& world, const char* id) {
  const base::DictValue section = world.Section("n", id);
  const base::ListValue* items = section.FindList("items");
  return items ? items->size() : 0;
}

void FetchedSections(base::test::TaskEnvironment& environment) {
  World world(environment);
  network::TestURLLoaderFactory& network = world.browser.network;
  world.Write("n", "page.toml", kFetching);
  world.Reread();
  world.service->AddViewer("n");
  world.Wait(base::Hours(1));
  Check(network.total_requests() == 0, "nothing is asked before the OK");
  Check(world.State("n", "news") == "waiting" && world.State("n", "days") == "waiting", "the sections wait");
  base::DictValue page = world.Page("n");
  const base::DictValue* consent = page.FindDict("consent");
  Check(consent && consent->FindBool("allowed") == false && Json(*consent).find("cal.example.org") != std::string::npos &&
            Json(*consent).find("news.example.com") != std::string::npos,
        "the page names the hosts it fetches from, and only those");

  Check(!world.service->Allow("n", {"news.example.com"}), "an OK for other hosts than the page's is not taken");
  Check(!world.service->Allow("n", {"news.example.com", "cal.example.org", "evil.example"}), "nor for more");
  Check(!world.service->Allow("nothing", {"news.example.com"}), "nor for a page that is not there");
  Check(network.total_requests() == 0 && world.browser.allowed.empty(), "and nothing was recorded or asked");

  network.AddResponse("https://news.example.com/", kWebPage);
  network.AddResponse("https://news.example.com/rss", kRss);
  network.AddResponse("https://cal.example.org/c.ics", "BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n");
  Check(world.service->Allow("n", {"news.example.com", "cal.example.org"}), "allowed");
  world.Wait(base::Seconds(1));
  Check(network.total_requests() == 3, "the page, the feed it names and the calendar");
  Check(world.State("n", "news") == "ok" && Items(world, "news") == 2, "a feed, to its show");
  Check(world.State("n", "days") == "empty" && world.Text("n", "days", "message") == "Nothing on these days.", "a calendar with nothing");
  Check(world.Page("n").FindDict("consent")->FindBool("allowed") == true, "the page says it is allowed");

  // A failure keeps what was there and says so.
  network.AddResponse("https://news.example.com/rss", "gone", net::HTTP_NOT_FOUND);
  world.Wait(base::Minutes(5) + base::Seconds(5));
  Check(world.State("n", "news") == "ok" && Items(world, "news") == 2 && world.Text("n", "news", "note").find("404") != std::string::npos, "stale, and said");
  network.AddResponse("https://news.example.com/rss", "<rss><channel></rss>");
  world.Wait(base::Minutes(5) + base::Seconds(5));
  Check(Items(world, "news") == 2 && world.Text("n", "news", "note").find("Could not load it again") == 0, "what cannot be read too");

  // A new host asks again, and is not asked before the OK; the old ones go on.
  const std::string moved = std::string(kFetching) + "[[section]]\nid = \"more\"\nkind = \"feed\"\nfeed = \"https://new.example.com/feed\"\n";
  world.Write("n", "page.toml", moved);
  network.AddResponse("https://new.example.com/feed", kRss);
  world.Reread();
  world.Wait(base::Seconds(10));
  Check(world.State("n", "more") == "waiting" && world.Page("n").FindDict("consent")->FindBool("allowed") == false, "a new host asks again");
  for (const auto& pending : *network.pending_requests()) Check(pending.request.url.host() != "new.example.com", "the new host was not asked");
  Check(Items(world, "news") == 2, "the allowed ones still show");

  // Taken back.
  world.service->Revoke("n");
  Check(world.browser.allowed.empty() && world.State("n", "news") == "waiting" && Items(world, "news") == 0, "taken back, and what was loaded is dropped");
  const size_t requests = network.total_requests();
  world.Wait(base::Hours(1));
  Check(network.total_requests() == requests, "nothing is asked after it");

  // ---- Quotes ----
  Check(world.State("n", "mine") == "loading", "quotes from a script run like a script");
  Check(!world.browser.runs.empty() && world.browser.runs[0].request.argv[0] == "scripts/q", "its script");
  world.Answer(0, R"({"v":1,"layout":"quotes","quotes":[{"symbol":"AAA","price":"1.00","change":"+1%"},{"symbol":"BBB","price":"2.00"},{"symbol":"CCC","price":"3"}]})");
  Check(world.State("n", "mine") == "ok" && Json(world.Section("n", "mine")).find("CCC") == std::string::npos, "only the section's symbols");
  const base::DictValue mine = world.Section("n", "mine");
  const base::ListValue* rows = mine.FindList("rows");
  Check(rows && rows->size() == 3 && (*rows)[0].GetList()[0].GetString() == "BBB" && (*rows)[1].GetList()[1].GetString() == "1.00", "in the section's order");
  Check(world.State("n", "theirs") == "off", "a mod that is not on");
  world.service->SetModsOn({"a.stocks"});
  Check(world.State("n", "theirs") == "empty", "nothing sent");
  Check(world.service->SetModSection("a.stocks", "n", "theirs", base::DictValue().Set("v", 1).Set("layout", "text").Set("text", "x")).starts_with("BAD_ARGUMENTS"),
        "quotes takes the quotes layout only");
  base::ListValue quote;
  quote.Append(base::DictValue().Set("symbol", "AAA").Set("price", "9.5"));
  Check(world.service->SetModSection("a.stocks", "n", "theirs", base::DictValue().Set("v", 1).Set("layout", "quotes").Set("quotes", std::move(quote))).empty(), "taken");
  Check(world.State("n", "theirs") == "ok", "drawn");
}

std::string Feeds(int count) {
  std::string page = "v = 1\ntitle = \"Many\"\n";
  for (int i = 0; i < count; ++i) {
    const std::string n = std::to_string(i);
    page += "[[section]]\nid = \"f" + n + "\"\nkind = \"feed\"\nfeed = \"https://f" + n + ".example.com/feed\"\n";
  }
  return page;
}

std::set<std::string> Hosts(int count) {
  std::set<std::string> hosts;
  for (int i = 0; i < count; ++i) hosts.insert("f" + std::to_string(i) + ".example.com");
  return hosts;
}

void FetchingStops(base::test::TaskEnvironment& environment) {
  World world(environment);
  network::TestURLLoaderFactory& network = world.browser.network;
  world.Write("n", "page.toml", Feeds(6));
  world.Reread();
  world.service->AddViewer("n");
  Check(world.service->Allow("n", Hosts(6)), "allowed");
  environment.RunUntilIdle();
  Check(network.NumPending() == 4, "four on their way, two waiting");

  // The last place that shows the page goes: nothing runs and nothing that waited starts.
  world.service->HideViewer("n");
  world.service->StopIfUnshown("n");
  environment.RunUntilIdle();
  Check(network.NumPending() == 0 && network.total_requests() == 4, "closed: stopped, and the waiting ones never asked");
  world.service->AddViewer("n");
  environment.RunUntilIdle();
  Check(network.total_requests() == 4, "opened again at once: not asked again yet");
  world.Wait(base::Seconds(65));
  Check(network.total_requests() > 4, "a minute after, they are");

  // The consent is taken back through another Profile's page.
  Check(network.NumPending() != 0, "some on their way");
  {
    crescent::PagesService other(std::make_unique<Host>(world.browser));
    other.Revoke("n");
    environment.RunUntilIdle();
  }
  Check(network.NumPending() == 0 && world.State("n", "f0") == "waiting", "taken back elsewhere: stopped at once");
  const size_t requests = network.total_requests();
  world.Wait(base::Minutes(30));
  Check(network.total_requests() == requests, "and nothing more is asked");

  // An answer that comes when the consent is gone, with no word of it, is not used.
  Check(world.service->Allow("n", Hosts(6)), "allowed again");
  environment.RunUntilIdle();
  world.browser.allowed.clear();
  network.SimulateResponseForPendingRequest("https://f0.example.com/feed", kRss);
  environment.RunUntilIdle();
  Check(world.State("n", "f0") == "waiting" && Items(world, "f0") == 0, "not used");
}

constexpr char kElsewhere[] = R"(<!doctype html><html><head><link rel="alternate" type="application/rss+xml" href="https://other.example.net/rss"></head></html>)";

void DiscoveryAndReading(base::test::TaskEnvironment& environment) {
  World world(environment);
  network::TestURLLoaderFactory& network = world.browser.network;
  world.Write("n", "page.toml", Feeds(2));
  world.Reread();
  network.AddResponse("https://f0.example.com/feed", kElsewhere);
  world.service->AddViewer("n");
  Check(world.service->Allow("n", Hosts(2)), "allowed");
  world.Wait(base::Seconds(1));
  Check(world.State("n", "f0") == "error" && world.Text("n", "f0", "message").find("other.example.net") != std::string::npos, "the host the page would need to name");
  Check(network.total_requests() == 2, "and it is not asked");

  // Too much waiting to be read: not read now, and read a moment later from what was kept.
  world.service->parsing_bytes_for_testing() = crescent::kMaxParsingBytes;
  network.SimulateResponseForPendingRequest("https://f1.example.com/feed", kRss);
  environment.RunUntilIdle();
  Check(world.State("n", "f1") == "loading", "not read while the rest waits");
  world.service->parsing_bytes_for_testing() = 0;
  world.Wait(base::Seconds(6));
  Check(world.State("n", "f1") == "ok" && network.total_requests() == 2, "then read, with no new request");

  Check(world.service->kept_for_testing() != 0, "kept for its minute");
  world.service->HideViewer("n");
  world.service->StopIfUnshown("n");
  world.Wait(base::Seconds(65));
  Check(world.service->kept_for_testing() == 0, "and gone on time after the page closed");
}

// ---- `unwatched` ----

constexpr char kUnwatched[] = R"(v = 1
title = "Videos"
[[section]]
id = "new"
kind = "unwatched"
feed = "https://videos.example.net/feed"
show = 2
)";

constexpr char kVideos[] =
    "<rss><channel>"
    "<item><title>A</title><link>https://videos.example.net/w?v=a</link></item>"
    "<item><title>B</title><link>https://videos.example.net/w?v=b</link></item>"
    "<item><title>C</title><link>https://videos.example.net/w?v=c</link></item>"
    "<item><title>D</title><link>https://videos.example.net/w?v=d</link></item>"
    "</channel></rss>";

// The titles a page is sent, together.
std::string Titles(World& world) {
  std::string titles;
  const base::DictValue section = world.Section("n", "new");
  if (const base::ListValue* items = section.FindList("items")) {
    for (const base::Value& item : *items) titles += *item.GetDict().FindString("title");
  }
  return titles;
}

// Answers the oldest query that waits with the addresses given, and lets the comparison run. One that was taken back is dropped, as the history drops it.
void Visits(base::test::TaskEnvironment& environment, Kept& kept, const std::vector<std::string>& addresses) {
  Check(!kept.asked.empty(), "there is a query to answer");
  if (kept.asked.empty()) return;
  const bool cancelled = kept.asked.front().cancelled.Run();
  crescent::HistorySource::Visits done = std::move(kept.asked.front().done);
  kept.asked.erase(kept.asked.begin());
  std::vector<crescent::HistoryVisit> visits;
  for (const std::string& address : addresses) visits.push_back({address, u"a title of the history", base::Time::Now()});
  if (!cancelled) std::move(done).Run(std::move(visits));
  environment.RunUntilIdle();
}

bool HistoryAllowed(World& world) {
  const base::DictValue page = world.Page("n");
  const base::DictValue* history = page.FindDict("history");
  return history && history->FindBool("allowed") == true;
}

const char kSite[] = "videos.example.net";

void Unwatched(base::test::TaskEnvironment& environment) {
  World world(environment);
  Kept& kept = world.browser.kept;
  network::TestURLLoaderFactory& network = world.browser.network;
  network.AddResponse("https://videos.example.net/feed", kVideos);
  world.Write("n", "page.toml", kUnwatched);
  world.Reread();
  world.service->AddViewer("n");
  Check(Json(world.Page("n")).find("\"history\":{\"allowed\":false,\"hosts\":[\"videos.example.net\"]}") != std::string::npos, "the page names whose history it would read");
  Check(world.service->Allow("n", {kSite}), "the network is allowed");
  world.Wait(base::Minutes(2));
  Check(network.total_requests() == 1, "the feed is loaded, whatever the history holds");
  Check(kept.asked.empty() && kept.agreed.empty(), "and the history is not read before its own OK");
  Check(world.State("n", "new") == "waiting" && world.Text("n", "new", "message").find("history") != std::string::npos, "the section waits for it");

  Check(!world.service->AllowHistory("n", {}), "an OK for no host is none");
  Check(!world.service->AllowHistory("n", {"other.example"}), "nor for another host");
  Check(!world.service->AllowHistory("n", {kSite, "other.example"}), "nor for more");
  Check(!world.service->AllowHistory("nothing", {kSite}), "nor for a page that is not there");
  Check(kept.asked.empty() && kept.agreed.empty(), "and nothing was recorded or read");

  Check(world.service->AllowHistory("n", {kSite}), "allowed");
  Check(kept.asked.size() == 1 && kept.asked[0].host == kSite && kept.asked[0].since.is_null() &&
            kept.asked[0].max == crescent::config::kMaxUnwatchedHistory,
        "one query, for the feed's site");
  Check(world.State("n", "new") == "loading", "comparing");
  Visits(environment, kept, {"http://www.videos.example.net/w?v=a#t=3", "https://videos.example.net/w?v=c"});
  Check(HistoryAllowed(world) && Titles(world) == "BD", "what was not opened, to its show: " + Titles(world));
  Check(Json(world.Page("n")).find("a title of the history") == std::string::npos && Json(world.Page("n")).find("www.videos") == std::string::npos,
        "nothing of the history is in what the page is sent");

  // A deletion drops what was worked out at once, and it is worked out again.
  kept.deleted.Notify();
  Check(world.State("n", "new") == "loading" && Titles(world).empty(), "gone with the deletion");
  Visits(environment, kept, {});
  Check(Titles(world) == "AB", "and worked out again");

  // A deletion while a query is out: its answer is from before and is not used.
  world.service->AddViewer("n");
  Check(kept.asked.size() == 1, "a page that comes into view compares again");
  kept.deleted.Notify();
  Check(kept.asked.size() == 2 && kept.asked[0].cancelled.Run(), "a new query, and the one from before is taken back");
  Visits(environment, kept, {"https://videos.example.net/w?v=a"});
  Check(Titles(world).empty(), "the old answer is not used");
  Visits(environment, kept, {"https://videos.example.net/w?v=b"});
  Check(Titles(world) == "AC", "the new one is");

  // Taken back while a query is out.
  world.service->AddViewer("n");
  Check(kept.asked.size() == 1, "a query is out");
  world.service->RevokeHistory("n");
  Check(kept.agreed.empty() && !HistoryAllowed(world) && world.State("n", "new") == "waiting" && Titles(world).empty(), "taken back");
  Check(kept.asked.size() == 1 && kept.asked[0].cancelled.Run(), "and what is queued in the history is cancelled");
  Visits(environment, kept, {});
  Check(world.State("n", "new") == "waiting" && kept.asked.empty(), "and the answer on its way is not used");
  kept.deleted.Notify();
  world.Wait(base::Minutes(30));
  Check(kept.asked.empty(), "nothing is read after it");

  // Another Profile has the network's OK, and not this one's for its history.
  Kept second;
  {
    crescent::PagesService other(std::make_unique<Host>(world.browser, second));
    other.Reload();
    environment.RunUntilIdle();
    other.AddViewer("n");
    world.Wait(base::Minutes(2));
    Check(world.service->AllowHistory("n", {kSite}), "allowed again here");
    Check(second.asked.empty() && second.agreed.empty(), "the other Profile's history is not read");
    Visits(environment, kept, {});
  }

  // A page whose hosts change loses the agreement, and one that reads them again does not get it back.
  std::string moved = kUnwatched;
  moved.replace(moved.find("videos.example.net"), 18, "videos.example.org");
  world.Write("n", "page.toml", moved);
  world.Reread();
  Check(kept.agreed.empty(), "forgotten with the host");
  world.Write("n", "page.toml", kUnwatched);
  world.Reread();
  Check(!HistoryAllowed(world) && kept.asked.empty(), "and asked for again");

  // An answer after the page went.
  Check(world.service->AllowHistory("n", {kSite}), "allowed");
  world.Wait(base::Minutes(2));
  Check(!kept.asked.empty(), "a query is out");
  Check(base::DeletePathRecursively(world.Folder("n")), "delete");
  world.Reread();
  while (!kept.asked.empty()) Visits(environment, kept, {});
  Check(*world.Page("n").FindString("state") == "missing", "an answer for a page that is gone does nothing");
  Check(kept.agreed.empty() && world.browser.allowed.empty(), "a page that was removed loses both its agreements");

  // And one after the service is gone.
  world.Write("n", "page.toml", kUnwatched);
  world.Reread();
  Check(!HistoryAllowed(world) && world.Section("n", "new").FindBool("allowed") != true, "a new page under an old name starts with nothing");
  Check(world.service->Allow("n", {kSite}) && world.service->AllowHistory("n", {kSite}), "both again");
  world.Wait(base::Minutes(2));
  Check(!kept.asked.empty(), "a query is out again");
  world.service.reset();
  while (!kept.asked.empty()) Visits(environment, kept, {});
  kept.deleted.Notify();
}

constexpr char kTwice[] = R"(v = 1
title = "Twice"
[[section]]
id = "one"
kind = "unwatched"
feed = "https://videos.example.net/feed"
show = 1
[[section]]
id = "two"
kind = "unwatched"
feed = "https://videos.example.net/other"
show = 3
)";

constexpr char kTube[] = R"(v = 1
title = "Tube"
[[section]]
id = "new"
kind = "unwatched"
feed = "https://www.youtube.com/feed"
show = 2
)";

size_t ItemsOf(World& world, const std::string& page, const std::string& section) {
  const base::DictValue dict = world.Section(page, section);
  const base::ListValue* items = dict.FindList("items");
  return items ? items->size() : 0;
}

// One query for the sections that read the same sites, asked only while somebody looks and the OK stands, and the comparison away from the UI thread.
void UnwatchedQueries(base::test::TaskEnvironment& environment) {
  World world(environment);
  Kept& kept = world.browser.kept;
  network::TestURLLoaderFactory& network = world.browser.network;
  network.AddResponse("https://videos.example.net/feed", kVideos);
  network.AddResponse("https://videos.example.net/other", kVideos);
  network.AddResponse("https://www.youtube.com/feed", kVideos);
  world.Write("n", "page.toml", kTwice);
  world.Write("tube", "page.toml", kTube);
  world.Reread();
  world.service->AddViewer("n");
  Check(world.service->Allow("n", {kSite}), "the network is allowed");
  world.Wait(base::Minutes(2));
  Check(world.service->AllowHistory("n", {kSite}), "and history");
  Check(kept.asked.size() == 1, "one query for two sections of one host");

  // The comparison is not made on this thread.
  crescent::HistorySource::Visits done = std::move(kept.asked[0].done);
  kept.asked.clear();
  std::move(done).Run({{"https://videos.example.net/w?v=a", u"", base::Time::Now()}});
  Check(ItemsOf(world, "n", "one") == 0 && ItemsOf(world, "n", "two") == 0, "nothing yet");
  environment.RunUntilIdle();
  Check(ItemsOf(world, "n", "one") == 1 && ItemsOf(world, "n", "two") == 3, "then both, each to its own show");

  // Taken back, or deleted, while the comparison runs.
  world.service->AddViewer("n");
  done = std::move(kept.asked[0].done);
  kept.asked.clear();
  std::move(done).Run({});
  world.service->RevokeHistory("n");
  environment.RunUntilIdle();
  Check(ItemsOf(world, "n", "one") == 0 && ItemsOf(world, "n", "two") == 0, "an answer of the worker after the OK was taken back is dropped");
  Check(world.service->AllowHistory("n", {kSite}), "allowed again");
  done = std::move(kept.asked[0].done);
  kept.asked.clear();
  std::move(done).Run({{"https://videos.example.net/w?v=a", u"", base::Time::Now()}});
  kept.deleted.Notify();
  environment.RunUntilIdle();
  Check(ItemsOf(world, "n", "one") == 0 && kept.asked.size() == 1, "and one from before a deletion");
  Visits(environment, kept, {});

  // Hidden everywhere: what is queued is cancelled.
  world.service->AddViewer("n");
  Check(kept.asked.size() == 1, "a query is out");
  for (int i = 0; i < 8 && !kept.asked[0].cancelled.Run(); ++i) world.service->HideViewer("n");
  Check(kept.asked[0].cancelled.Run(), "and cancelled with the last place that showed the page");
  Visits(environment, kept, {});

  // A feed on YouTube reads two sites, one after the other: each is asked only if it is still wanted.
  world.service->AddViewer("tube");
  Check(world.service->Allow("tube", {"www.youtube.com"}), "network");
  world.Wait(base::Minutes(2));
  Check(world.service->AllowHistory("tube", {"youtu.be", "youtube.com"}) && kept.asked.size() == 1, "the first of two");
  Visits(environment, kept, {});
  Check(kept.asked.size() == 1, "the second");
  Visits(environment, kept, {});
  Check(ItemsOf(world, "tube", "new") == 2 && kept.asked.empty(), "and then the comparison");
  world.service->AddViewer("tube");
  Check(kept.asked.size() == 1, "again");
  // The OK goes without the service being told: it is looked at before the second question.
  kept.agreed.erase("tube");
  Visits(environment, kept, {});
  Check(kept.asked.empty(), "no second question without the OK");
}

// What was allowed to a page goes when a listing of pages/ that succeeded has no such page, and at no other time.
void RemovedPages(base::test::TaskEnvironment& environment) {
  World world(environment);
  Kept& kept = world.browser.kept;
  world.Write("n", "page.toml", kUnwatched);
  world.Write("other", "page.toml", kUnwatched);
  world.Reread();
  Check(world.service->Allow("n", {kSite}) && world.service->AllowHistory("n", {kSite}), "both agreements");
  const base::FilePath folder = world.browser.folder;
  const base::FilePath pages = folder.AppendASCII("pages");
  const base::FilePath aside = folder.AppendASCII("aside");
  Check(base::Move(pages, aside) && base::CreateSymbolicLink(aside, pages), "pages/ becomes a link");
  world.Reread();
  Check(kept.agreed.size() == 1 && world.browser.allowed.size() == 1, "a listing that fails takes nothing");
  world.browser.folder = base::FilePath();
  world.Reread();
  Check(kept.agreed.size() == 1 && world.browser.allowed.size() == 1, "nor does safe mode, which reads no pages");
  world.browser.folder = folder;
  Check(base::DeleteFile(pages) && base::Move(aside, pages), "back");
  world.Reread();
  Check(kept.agreed.size() == 1 && world.browser.allowed.size() == 1, "nor a good listing with the page");
  Check(base::DeletePathRecursively(pages), "the whole folder goes");
  world.Reread();
  Check(kept.agreed.empty() && world.browser.allowed.empty(), "and its pages with it");
}

// ---- An address that is a secret ----

constexpr char kSecretCalendar[] = R"(v = 1
title = "Mine"
[[section]]
id = "days"
kind = "calendar"
ics = "{secret:CAL}"
[[section]]
id = "ci"
kind = "script"
run = "ci"
every = "1h"
secrets = ["TOKEN", "OTHER"]
)";
constexpr char kEmptyCalendar[] = "BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n";

void SecretCalendar(base::test::TaskEnvironment& environment) {
  World world(environment);
  network::TestURLLoaderFactory& network = world.browser.network;
  const std::string address = "https://cal.example.org/hidden-part/c.ics";
  // Whether anything of the address is in what the page is sent.
  const auto told = [&world]() {
    const std::string page = Json(world.Page("n"));
    return page.find("hidden-part") != std::string::npos || page.find("example.org") != std::string::npos;
  };
  world.Write("n", "page.toml", kSecretCalendar);
  world.browser.secrets["CAL"] = address;
  network.AddResponse(address, kEmptyCalendar);
  world.Reread();
  world.service->AddViewer("n");
  world.Wait(base::Minutes(5));
  Check(network.total_requests() == 0 && world.browser.secret_asks == 0, "before the OK nothing is asked, the secret neither");
  Check(world.State("n", "days") == "waiting" && world.Text("n", "days", "message") == "Nothing is loaded from the address in your secret CAL until you allow it.", "and the section says what it waits for");
  const base::DictValue waiting = world.Page("n");
  const base::DictValue* consent = waiting.FindDict("consent");
  const base::ListValue* hosts = consent ? consent->FindList("hosts") : nullptr;
  Check(hosts && hosts->size() == 1 && (*hosts)[0].GetString() == "secret:CAL", "the page asks for the secret by its name");
  Check(!world.service->Allow("n", {"cal.example.org"}), "an OK for the host is not one for the secret");
  Check(world.service->Allow("n", {"secret:CAL"}), "allowed");
  world.Wait(base::Seconds(1));
  Check(network.total_requests() == 1 && world.State("n", "days") == "empty", "loaded from the address that the secret holds");
  Check(!told(), "and the page is sent nothing of it");
  Check(!world.browser.runs.empty() && world.browser.runs[0].request.secrets == std::vector<std::string>({"TOKEN", "OTHER"}), "a script's run is asked for with the names it declares");

  // A failure, a redirect and a value that is no address: said, with nothing of the address in it.
  const std::string second = "https://cal.example.org/hidden-part/2.ics";
  network.AddResponse(second, "gone", net::HTTP_NOT_FOUND);
  world.browser.SetSecret("CAL", second);
  world.Wait(base::Seconds(1));
  Check(world.State("n", "days") == "error" && world.Text("n", "days", "message").find("404") != std::string::npos && !told(), "a replaced secret is used at once, and a failure names no address");
  const std::string fourth = "https://cal.example.org/hidden-part/4.ics";
  Redirecting(network, fourth, "https://elsewhere.example.net/hidden-part");
  world.browser.SetSecret("CAL", fourth);
  world.Wait(base::Seconds(1));
  Check(world.State("n", "days") == "error" && world.Text("n", "days", "message").find("another site") != std::string::npos, "one to another site is not");
  Check(!told() && Json(world.Page("n")).find("elsewhere") == std::string::npos, "and neither place is named");
  size_t requests = network.total_requests();
  for (const char* wrong : {"http://cal.example.org/hidden-part/c.ics", "https://127.0.0.1/hidden-part", "https://localhost/hidden-part", "hidden-part", "{secret:CAL}"}) {
    world.browser.SetSecret("CAL", wrong);
    world.Wait(base::Seconds(1));
    Check(world.State("n", "days") == "error" && world.Text("n", "days", "message").find("no https address") != std::string::npos && !told(), "a value that is not a public https address is not used");
  }
  Check(network.total_requests() == requests, "nor asked for");

  // A calendar that repeats the address it was asked for: as it is written, encoded, in capital letters, a part of it, and the one it was redirected to.
  const std::string fifth = "https://cal.example.org/hidden-part/5.ics?token=made-up%2D5";
  const std::string moved = "https://cal.example.org/moved-to/hidden-part/6.ics";
  std::string echo = "BEGIN:VCALENDAR\r\n";
  // Every day from 1969 on: the test's clock starts in 1970.
  const auto event = [&echo](const std::string& title, const std::string& place) {
    echo += "BEGIN:VEVENT\r\nUID:" + std::to_string(echo.size()) + "\r\nDTSTART;VALUE=DATE:19690101\r\nRRULE:FREQ=DAILY\r\nSUMMARY:" + title + "\r\nLOCATION:" + place +
            "\r\nDESCRIPTION:" + title + "\r\nURL:https://cal.example.org/hidden-part/5.ics\r\nEND:VEVENT\r\n";
  };
  event("You asked for /hidden-part/5.ics?token=made-up%2D5", fifth);
  event("You asked for /hidden-part/5.ics?token=made-up-5", "https%3A%2F%2Fcal.example.org%2Fhidden-part%2F5.ics%3Ftoken%3Dmade-up%252D5");
  event("HTTPS://CAL.EXAMPLE.ORG/HIDDEN-PART/5.ICS?TOKEN=MADE-UP-5", moved);
  event("Moved to /moved-to/hidden-part/6.ics", "Room 5");
  event("Lunch", "Room 6");
  echo += "END:VCALENDAR\r\n";
  {
    network::TestURLLoaderFactory::Redirects redirects;
    net::RedirectInfo info;
    info.status_code = 302;
    info.new_method = "GET";
    info.new_url = GURL(moved);
    redirects.emplace_back(info, network::CreateURLResponseHead(net::HTTP_FOUND));
    network.AddResponse(GURL(fifth), network::CreateURLResponseHead(net::HTTP_OK), echo, network::URLLoaderCompletionStatus(net::OK), std::move(redirects));
  }
  world.browser.SetSecret("CAL", fifth);
  world.Wait(base::Seconds(1));
  const std::string shown = Json(world.Page("n"));
  Check(world.State("n", "days") == "ok" && shown.find("Lunch") != std::string::npos && shown.find("Room 5") != std::string::npos && shown.find("Room 6") != std::string::npos,
        "a calendar that repeats its address is shown");
  Check(shown.find(crescent::config::kRepeatsSecretTitle) != std::string::npos, "with those words in place of such a title");
  Check(!told() && shown.find("made-up") == std::string::npos && shown.find("HIDDEN") == std::string::npos && shown.find("EXAMPLE") == std::string::npos && shown.find("moved-to") == std::string::npos,
        "and no form of the address is sent to the page");

  // Removed: what was loaded with it goes.
  world.browser.SetSecret("CAL", address);
  world.Wait(base::Seconds(1));
  Check(world.State("n", "days") == "empty", "set right again");
  requests = network.total_requests();
  world.browser.SetSecret("CAL", std::string());
  world.Wait(base::Seconds(1));
  Check(world.State("n", "days") == "error" && world.Text("n", "days", "message").find("CAL, which is not set") != std::string::npos, "a secret that is not set is said by its name");
  Check(network.total_requests() == requests, "and nothing is asked");

  // A script runs again when a secret of its own changes, not for another's.
  const size_t runs = world.browser.runs.size();
  world.Answer(runs - 1, kList);
  world.browser.SetSecret("UNUSED", "x");
  Check(world.browser.runs.size() == runs, "a secret it does not use changes nothing");
  world.browser.SetSecret("TOKEN", "x");
  Check(world.browser.runs.size() == runs + 1 && world.State("n", "ci") == "ok", "one it uses runs it again, and what it showed stays until then");
}

void FetcherSecrets(base::test::TaskEnvironment& environment) {
  using Waiting = base::OnceCallback<void(crescent::SecretAnswer)>;
  const auto value = [](const std::string& address) {
    crescent::SecretAnswer answer;
    answer.values.emplace_back("CAL", address);
    return answer;
  };
  network::TestURLLoaderFactory network;
  Answers answers;
  const std::string name = crescent::PagesFetch::SecretAddress("CAL");
  {
    crescent::PagesFetch none(network.GetSafeWeakWrapper(), crescent::SecretSource());
    none.Fetch(name, Always(), answers.Take());
    environment.RunUntilIdle();
    Check(answers.got.size() == 1 && answers.got[0].problem == crescent::config::kSecretsPlatformMessage, "where there are no secrets");
  }
  std::vector<Waiting> source;
  crescent::PagesFetch fetch(network.GetSafeWeakWrapper(), base::BindRepeating([](std::vector<Waiting>* waiting, const std::vector<std::string>& names, Waiting done) {
                               Check(names == std::vector<std::string>{"CAL"}, "asked by name");
                               waiting->push_back(std::move(done));
                             }, base::Unretained(&source)));
  // Cancelled while the value is read, and asked again: the late value starts nothing.
  const uint64_t first = fetch.Fetch(name, Always(), answers.Take());
  environment.RunUntilIdle();
  fetch.Cancel(first);
  fetch.Fetch(name, Always(), answers.Take());
  environment.RunUntilIdle();
  Check(source.size() == 2, "asked twice");
  if (source.size() != 2) return;
  std::move(source[0]).Run(value("https://example.com/old"));
  environment.RunUntilIdle();
  Check(network.total_requests() == 0, "the value of a cancelled ask is not used");
  std::move(source[1]).Run(value("https://example.com/new"));
  environment.RunUntilIdle();
  Check(network.total_requests() == 1 && network.IsPending("https://example.com/new"), "that of the one that waits is");
  network.SimulateResponseForPendingRequest("https://example.com/new", "body");
  environment.RunUntilIdle();
  Check(answers.got.size() == 2 && answers.got[1].ok && Body(answers.got[1]) == "body" && answers.got[1].address.empty(), "and the answer does not say where it came from");

  // The page is closed, or its OK taken back, while the value is read.
  environment.FastForwardBy(base::Minutes(2));
  bool wanted = true;
  fetch.Fetch(name, base::BindRepeating([](bool* still) { return *still; }, base::Unretained(&wanted)), answers.Take());
  environment.RunUntilIdle();
  Check(source.size() == 3, "asked again after its minute");
  if (source.size() != 3) return;
  wanted = false;
  std::move(source[2]).Run(value("https://example.com/new"));
  environment.RunUntilIdle();
  Check(network.total_requests() == 1 && answers.got.size() == 3 && answers.got[2].refused, "nothing is sent for it");

  // A redirect stays on the site: the same scheme, host and port.
  const char* const places[] = {"https://example.com/there", "https://www.example.com/there", "https://example.com:8443/there"};
  for (size_t i = 0; i < std::size(places); ++i) {
    const std::string to = base::span(places)[i];
    environment.FastForwardBy(base::Minutes(2));
    const std::string from = "https://example.com/from" + std::to_string(i);
    Redirecting(network, from, to);
    fetch.Fetch(name, Always(), answers.Take());
    environment.RunUntilIdle();
    Check(source.size() == 4 + i, "asked for " + to);
    if (source.size() != 4 + i) return;
    std::move(source.back()).Run(value(from));
    environment.RunUntilIdle();
    Check(answers.got.size() == 4 + i && answers.got.back().ok == (i == 0) && answers.got.back().address.empty(), "a redirect to " + to);
    if (i == 0) Check(answers.got.back().secret_addresses == std::vector<std::string>({from, from, to}), "the answer says what must not be repeated: the value, as it was asked, and where it led");
  }

  // Replaced after the value was read and before the request: it is read again, and the old address is not asked.
  environment.FastForwardBy(base::Minutes(2));
  const size_t asks = source.size();
  const size_t requests = network.total_requests();
  fetch.Fetch(name, Always(), answers.Take());
  environment.RunUntilIdle();
  Check(source.size() == asks + 1, "the value is asked for");
  if (source.size() != asks + 1) return;
  crescent::SecretAnswer old = value("https://example.com/replaced");
  crescent::NoteSecretsChange();
  std::move(source.back()).Run(std::move(old));
  environment.RunUntilIdle();
  Check(network.total_requests() == requests && source.size() == asks + 2, "the old value is not used, and the new one is asked for");
  if (source.size() != asks + 2) return;
  std::move(source.back()).Run(value("https://example.com/current"));
  environment.RunUntilIdle();
  Check(network.total_requests() == requests + 1 && network.IsPending("https://example.com/current"), "which is the one that is requested");
  network.SimulateResponseForPendingRequest("https://example.com/current", "body");
  environment.FastForwardBy(base::Minutes(2));

  // Replaced at the last moment, while the page is asked whether it still wants it: its turn is the first time it is asked, the value the second.
  int times = 0;
  fetch.Fetch(name, base::BindRepeating([](int* asked) {
                if (++*asked == 2) crescent::NoteSecretsChange();
                return true;
              }, base::Unretained(&times)), answers.Take());
  environment.RunUntilIdle();
  Check(source.size() == asks + 3 && times == 1, "the value is asked for");
  if (source.size() != asks + 3) return;
  std::move(source.back()).Run(value("https://example.com/replaced-late"));
  environment.RunUntilIdle();
  Check(times == 2 && network.total_requests() == requests + 1 && source.size() == asks + 4, "the old value is not used then either");
  if (source.size() != asks + 4) return;
  std::move(source.back()).Run(value("https://example.com/last"));
  environment.RunUntilIdle();
  Check(network.total_requests() == requests + 2 && network.IsPending("https://example.com/last"), "but the new one");
}

#endif  // BUILDFLAG(IS_POSIX)

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  url::ScopedSchemeRegistryForTests schemes;
  url::AddStandardScheme("chrome", url::SCHEME_WITH_HOST);
  TestTimeouts::Initialize();
  mojo::core::Init();
  base::test::TaskEnvironment environment(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  const base::DictValue closed = crescent::PrivatePageView();
  Check(*closed.FindString("state") == "private" && !closed.contains("sections") && !closed.contains("name"), "a Private window is told nothing of a page");
  const auto name = [](const char* address) { return crescent::OwnPageName(GURL(address)).value_or("-"); };
  Check(name("chrome://crescent-page/a") == "a" && name("chrome://crescent-start/?page=a") == "a", "the two addresses of a page");
  for (const char* other : {"chrome://crescent-start/", "https://crescent-page/a", "chrome://crescent-page/", "chrome://crescent-page/a/", "chrome://crescent-page/a/b",
                            "chrome://crescent-page/a?x=1", "chrome://crescent-page/a#x", "chrome://crescent-start/?page=a&x=1", "chrome://crescent-start/x?page=a",
                            "chrome://crescent-page/A_B", "chrome-untrusted://crescent-page/a", "chrome://crescent-page-html/a"}) {
    Check(name(other) == "-", std::string("not a page: ") + other);
  }
#if BUILDFLAG(IS_POSIX)
  LastGoodAndEdits(environment);
  HtmlFiles(environment);
  Limits(environment);
  Scripts(environment);
  ShownAndHidden(environment);
  UnreadPages(environment);
  AllPagesTogether(environment);
  Mods(environment);
  Fetcher(environment);
  Unwanted(environment);
  FetchedSections(environment);
  FetchingStops(environment);
  DiscoveryAndReading(environment);
  Unwatched(environment);
  UnwatchedQueries(environment);
  RemovedPages(environment);
  SecretCalendar(environment);
  FetcherSecrets(environment);
#endif
  if (g_failures) {
    fprintf(stderr, "%d failure(s)\n", g_failures);
    return 1;
  }
  printf("pages smoke: ok\n");
  return 0;
}
