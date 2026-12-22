// Copyright 2026 Crescent Authors. MIT License.
// Tests for the SuperBoost rules of the browser (chromium/crescent/superboost_plan.h, v0.2 step 6, PR 5), which are pure and so run here, with the portable core they sit on:
// what an entry is made of and why a boost is on, off or kept, which CSS Chromium is given and which the browser puts on each tab, the keys that take a stylesheet off
// again, the theme variables that go only where a boost is, and what a document is known to have when it commits.
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "chromium/crescent/superboost_plan.h"

using namespace crescent;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.substr(0, 600).c_str());
  }
}

bool TestSuffix(std::string_view host) { return host == "co.uk" || host == "github.io"; }

SuperBoostFiles Files(const std::string& id, std::optional<std::string> toml, std::optional<std::string> style = std::nullopt, std::optional<std::string> zap = std::nullopt) {
  SuperBoostFiles files;
  files.id = id;
  files.toml = std::move(toml);
  files.style = std::move(style);
  files.zap = std::move(zap);
  return files;
}

SuperBoostEntry Make(const SuperBoostFiles& files, const SuperBoostEntry* before = nullptr) {
  return MakeSuperBoostEntry(files, config::Os::kMac, TestSuffix, before);
}

SuperBoostSnapshot Snapshot(std::vector<SuperBoostEntry> entries) {
  SuperBoostSnapshot snapshot;
  snapshot.boosts = std::move(entries);
  for (const SuperBoostEntry& entry : snapshot.boosts) snapshot.statuses.push_back(entry.status);
  return snapshot;
}

bool Contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

const std::string kSites = "sites = [\"example.com\"]\n";

void Entries() {
  g_section = "entries";
  const SuperBoostEntry on = Make(Files("notes", kSites, "body { color: red }"));
  Check(on.applies && on.status.state == SuperBoostState::kOn, "a boost with a site and CSS applies");
  Check(on.css.size() == 1 && on.css[0].part == "style", "its CSS is its style.css");
  Check(on.css[0].url.rfind(kSuperBoostCssUrlBase, 0) == 0 && Contains(on.css[0].url, "/notes/style-") && on.css[0].url.ends_with(".css"), "its address is the base, the boost and the part");
  Check(on.status.message.empty(), "a boost that is on says nothing");

  const SuperBoostEntry same = Make(Files("notes", kSites, "body { color: red }"));
  const SuperBoostEntry other = Make(Files("notes", kSites, "body { color: blue }"));
  Check(same.css[0].url == on.css[0].url, "the same text has the same address");
  Check(other.css[0].url != on.css[0].url, "a changed text has another address");
  Check(SuperBoostContentHash("a") != SuperBoostContentHash("b") && SuperBoostContentHash("a").size() == 16, "the hash is 16 digits and tells two texts apart");

  const SuperBoostEntry all = Make(Files("all", kSites + "[vars]\ndensity = \"compact\"\n", "a { b: c }", "d { display: none }"));
  Check(all.css.size() == 3 && all.css[0].part == "vars" && all.css[1].part == "style" && all.css[2].part == "zap", "the variables come first, then the CSS, then Zap's rules");

  const SuperBoostEntry off = Make(Files("off", "enabled = false\n" + kSites, "a { b: c }"));
  Check(!off.applies && off.status.state == SuperBoostState::kOff && Contains(off.status.message, "Switched off"), "a boost that is off applies nowhere and says so");
  Check(!off.css.empty(), "and keeps its CSS, so that turning it on needs no read");

  const SuperBoostEntry no_site = Make(Files("none", "sites = []\n", "a { b: c }"));
  Check(!no_site.applies && no_site.status.state == SuperBoostState::kNoPage, "a boost with `sites` written and empty is for no page");
  const SuperBoostEntry no_toml = Make(Files("wiki.example", std::nullopt, "a { b: c }"));
  Check(no_toml.applies && no_toml.file.sites.size() == 1 && no_toml.file.sites[0].host == "wiki.example", "a folder with no boost.toml is for the site its name is");
  const SuperBoostEntry no_css = Make(Files("empty", kSites));
  Check(!no_css.applies && no_css.status.state == SuperBoostState::kNoPage && Contains(no_css.status.message, "no CSS"), "a boost with no CSS has none to apply");
  const SuperBoostEntry blank = Make(Files("blank", kSites, "  \n\t\n"));
  Check(!blank.applies && blank.css.empty(), "a stylesheet of white space is no CSS");
  const SuperBoostEntry vars_only = Make(Files("vars", kSites + "[vars]\ndensity = \"compact\"\n"));
  Check(!vars_only.applies, "variables alone are not CSS to apply");

  const SuperBoostEntry loading = Make(Files("loads", kSites, "@import url(\"https://cdn.example.net/x.css\");\na { b: c }"));
  Check(loading.applies && Contains(loading.status.message, "cdn.example.net"), "CSS that loads from a host is applied and the person is told where from");
}

void LastGoodVersion() {
  g_section = "last good";
  const SuperBoostEntry good = Make(Files("notes", kSites, "body { color: red }"));
  const SuperBoostEntry broken = Make(Files("notes", "sites = [\n", "body { color: red }"), &good);
  Check(broken.status.state == SuperBoostState::kKept && broken.applies && broken.css == good.css, "a boost.toml that stops parsing keeps the last good version");
  Check(Contains(broken.status.message, "last version that read cleanly") && Contains(broken.status.message, "boost.toml"), "and the status says why");

  const SuperBoostEntry never = Make(Files("notes", "sites = [\n", "body { color: red }"));
  Check(never.status.state == SuperBoostState::kNotLoaded && !never.applies && never.css.empty() && Contains(never.status.message, "Not loaded"), "with no good version before it, it is not loaded");

  const SuperBoostEntry bad_css = Make(Files("notes", kSites, std::string("body { color: \xff\xfe }")), &good);
  Check(bad_css.status.state == SuperBoostState::kKept && Contains(bad_css.status.message, "style.css"), "a style.css that is not UTF-8 keeps the last good version");
  const SuperBoostEntry bad_zap = Make(Files("notes", kSites, "a { b: c }", std::string("\xc3\x28")), &good);
  Check(bad_zap.status.state == SuperBoostState::kKept && Contains(bad_zap.status.message, "zap.css"), "and so does a zap.css");
  const SuperBoostEntry too_big = Make(Files("notes", kSites, std::string(config::kMaxBoostCssBytes + 1, 'a')), &good);
  Check(too_big.status.state == SuperBoostState::kKept, "a stylesheet that is too large keeps the last good version");

  SuperBoostFiles unreadable = Files("notes", std::nullopt);
  unreadable.problem = "style.css is not a regular file";
  const SuperBoostEntry piped = Make(unreadable, &good);
  Check(piped.status.state == SuperBoostState::kKept && Contains(piped.status.message, "not a regular file"), "a file that cannot be read keeps the last good version and names the file");
  const SuperBoostEntry piped_first = Make(unreadable);
  Check(piped_first.status.state == SuperBoostState::kNotLoaded && !piped_first.applies, "or loads nothing when there was none");

  // The last good version is of a boost that was off: it is kept as it was, off and not applying, and it is not read as if it were on.
  const SuperBoostEntry was_off = Make(Files("notes", "enabled = false\n" + kSites, "a { b: c }"));
  const SuperBoostEntry kept_off = Make(Files("notes", "sites = [\n"), &was_off);
  Check(kept_off.status.state == SuperBoostState::kKept && !kept_off.applies, "a kept boost that was off is not on");
}

SuperBoostSnapshot Several() {
  return Snapshot({Make(Files("plain", "sites = [\"example.com\"]\n", "a { b: c }")),
                   Make(Files("wide", "sites = [\"*.example.org\"]\nframes = \"all\"\n", "d { e: f }")),
                   Make(Files("scoped", "sites = [\"docs.example.net\"]\npaths = [\"/guide/*\"]\n", "g { h: i }")),
                   Make(Files("hidden", "sites = [\"docs.example.net\"]\nexclude = [\"/guide/print*\"]\n", "j { k: l }")),
                   Make(Files("off", "enabled = false\nsites = [\"example.com\"]\n", "m { n: o }")),
                   Make(Files("nothing", "sites = []\n", "p { q: r }")),
                   Make(Files("nocss.example", "sites = [\"nocss.example\"]\n")),
                   Make(Files("insecure", "sites = [\"old.example.com\"]\nhttp = true\n", "s { t: u }"))});
}

void Registrations() {
  g_section = "registrations";
  const SuperBoostSnapshot snapshot = Several();
  const std::vector<SuperBoostRegistration> plan = PlanRegistrations(snapshot);
  std::set<std::string> ids;
  for (const SuperBoostRegistration& r : plan) ids.insert(r.boost_id);
  Check(ids == std::set<std::string>({"plain", "wide", "insecure"}), "only the boosts that apply and have no paths and no exclude are registered");
  for (const SuperBoostRegistration& r : plan) {
    Check(!r.patterns.empty(), r.boost_id + ": every registration has a pattern (Chromium takes none for every page)");
    Check(r.script_id == std::string(kSuperBoostCssScriptIdBase) + r.boost_id, r.boost_id + ": its script id");
    Check(!r.css.empty(), r.boost_id + ": it has CSS");
    for (const std::string& pattern : r.patterns) Check(pattern.find("/*") != std::string::npos && (pattern.rfind("https://", 0) == 0 || pattern.rfind("http://", 0) == 0), r.boost_id + ": host-only pattern " + pattern);
  }
  for (const SuperBoostRegistration& r : plan) {
    if (r.boost_id == "wide") Check(r.all_frames, "frames = \"all\" is registered for all frames");
    if (r.boost_id == "plain") Check(!r.all_frames, "and the default is the top frame");
    if (r.boost_id == "insecure") {
      bool http = false;
      for (const std::string& pattern : r.patterns) http = http || pattern.rfind("http://", 0) == 0;
      Check(http, "http = true gives an http pattern");
    }
    if (r.boost_id == "plain") {
      bool http = false;
      for (const std::string& pattern : r.patterns) http = http || pattern.rfind("http://", 0) == 0;
      Check(!http, "and without it none");
    }
  }
  Check(SuperBoostIsRegistered(snapshot.Find("plain")->file) && !SuperBoostIsRegistered(snapshot.Find("scoped")->file) && !SuperBoostIsRegistered(snapshot.Find("hidden")->file),
        "a boost with paths or exclude is applied by the browser to each tab, not registered");

  SuperBoostSnapshot none;
  Check(PlanRegistrations(none).empty(), "an empty snapshot registers nothing");
  Check(!snapshot.Find("nocss.example")->applies && !ids.count("nocss.example"), "a boost with no CSS is not registered (a script with no stylesheet would only be noise)");
  Check(PlanRegistrations(Snapshot({Make(Files("off", "enabled = false\n" + kSites, "a { b: c }"))})).empty(), "a boost that is off is never registered");
}

void UserScripts() {
  g_section = "user script";
  config::BoostFile isolated = config::ReadBoostFile("notes", std::string_view("sites = [\"example.com\"]\nrun_at = \"start\"\nframes = \"all\"\n"), config::Os::kMac, TestSuffix);
  std::optional<SuperBoostUserScript> script = PlanUserScript(isolated);
  Check(script && !script->main_world && script->world_id == "notes" && script->run_at == config::BoostRunAt::kStart && script->all_frames, "an isolated script has a user-script world named for the boost");
  Check(script && script->script_id == std::string(kSuperBoostUserScriptIdBase) + "notes" && !script->patterns.empty(), "with its own id and the boost's patterns");
  config::BoostFile main_world = config::ReadBoostFile("notes", std::string_view("sites = [\"example.com\"]\nworld = \"main\"\n"), config::Os::kMac, TestSuffix);
  script = PlanUserScript(main_world);
  Check(script && script->main_world && script->world_id.empty() && script->run_at == config::BoostRunAt::kIdle, "a script of the main world has no world id");
  config::BoostFile off = config::ReadBoostFile("notes", std::string_view("enabled = false\nsites = [\"example.com\"]\n"), config::Os::kMac, TestSuffix);
  Check(!PlanUserScript(off), "a boost that is off has no script to register");
  config::BoostFile none = config::ReadBoostFile("notes", std::string_view("sites = []\n"), config::Os::kMac, TestSuffix);
  Check(!PlanUserScript(none), "nor one that is for no page");
}

void Pages() {
  g_section = "pages";
  const SuperBoostSnapshot snapshot = Several();
  auto ids_for = [&](std::string_view scheme, std::string_view host, std::string_view path) {
    std::string out;
    for (const SuperBoostEntry* entry : SuperBoostsForPage(snapshot, scheme, host, path)) out += entry->file.id + ",";
    return out;
  };
  Check(ids_for("https", "example.com", "/") == "plain,", "a page of a site gets its boost");
  Check(ids_for("https", "example.com", "/a/b?c=d") == "plain,", "at any path");
  Check(ids_for("https", "www.example.com", "/") == "", "a subdomain is not the site unless the boost says so");
  Check(ids_for("https", "x.example.org", "/") == "wide," && ids_for("https", "example.org", "/") == "wide,", "*. covers the site and its subdomains");
  Check(ids_for("http", "example.com", "/") == "", "an http page gets nothing unless the boost says http = true");
  Check(ids_for("http", "old.example.com", "/") == "insecure,", "http = true takes http pages");
  Check(ids_for("https", "docs.example.net", "/guide/a") == "scoped,hidden,", "a page in a boost's paths gets it, and one not excluded");
  Check(ids_for("https", "docs.example.net", "/other") == "hidden,", "a page outside paths does not");
  Check(ids_for("https", "docs.example.net", "/guide/print-me") == "scoped,", "an excluded path is not for the boost");
  Check(ids_for("https", "elsewhere.test", "/") == "", "a page of no boost gets nothing");
  Check(ids_for("https", "chromewebstore.google.com", "/") == "", "the Chrome Web Store is refused");
  Check(ids_for("ftp", "example.com", "/") == "", "another scheme is refused");
  Check(SuperBoostCssForPage(SuperBoostsForPage(snapshot, "https", "docs.example.net", "/guide/a")).size() == 2, "the stylesheets of a page are those of its boosts, in order");
}

// ---- Tabs ----

const std::string kThemeA = ":root { --crescent-accent: #111111; }";
const std::string kThemeB = ":root { --crescent-accent: #222222; }";

std::set<std::string> RegisteredUrls(const SuperBoostSnapshot& snapshot) {
  std::set<std::string> urls;
  for (const SuperBoostRegistration& r : PlanRegistrations(snapshot)) {
    for (const SuperBoostCss& css : r.css) urls.insert(css.url);
  }
  return urls;
}

int Adds(const SuperBoostTabPlan& plan) {
  int n = 0;
  for (const SuperBoostCssOp& op : plan.ops) n += op.remove ? 0 : 1;
  return n;
}
int Removals(const SuperBoostTabPlan& plan) {
  int n = 0;
  for (const SuperBoostCssOp& op : plan.ops) n += op.remove ? 1 : 0;
  return n;
}

void Tabs() {
  g_section = "tabs";
  const SuperBoostSnapshot snapshot = Several();
  const std::set<std::string> registered = RegisteredUrls(snapshot);

  // A page of a registered boost, loaded after the scripts were registered: Chromium put the CSS on it; the browser adds the theme only.
  SuperBoostTabState state = SuperBoostTabStateAtCommit(snapshot, registered, snapshot, registered, "https", "example.com", "/");
  auto boosts = SuperBoostsForPage(snapshot, "https", "example.com", "/");
  SuperBoostTabPlan plan = PlanSuperBoostTab(boosts, state, kThemeA);
  Check(plan.ops.empty() && plan.theme_add && !plan.theme_remove && plan.theme_css == kThemeA, "a page Chromium has put the CSS on gets only the theme variables");
  ApplySuperBoostTabPlan(boosts, plan, &state);
  Check(PlanSuperBoostTab(boosts, state, kThemeA).empty(), "and then there is nothing more to do");

  // The Space's look changed: the sheet is replaced, once.
  plan = PlanSuperBoostTab(boosts, state, kThemeB);
  Check(plan.theme_remove && plan.theme_add && plan.theme_css == kThemeB && plan.ops.empty(), "a changed look replaces the theme sheet");
  ApplySuperBoostTabPlan(boosts, plan, &state);
  Check(state.theme && state.theme_css == kThemeB && PlanSuperBoostTab(boosts, state, kThemeB).empty(), "and is done once");

  // A page that no boost is for never has the variables, and loses them when it leaves a boost's scope.
  auto none = SuperBoostsForPage(snapshot, "https", "elsewhere.test", "/");
  SuperBoostTabState bare;
  Check(PlanSuperBoostTab(none, bare, kThemeA).empty(), "a page with no boost is given nothing, not the variables either");
  plan = PlanSuperBoostTab(none, state, kThemeA);
  Check(plan.theme_remove && !plan.theme_add, "a page that leaves a boost's scope loses the theme sheet");
  Check(Removals(plan) == 1 && plan.ops[0].remove && plan.ops[0].key == snapshot.Find("plain")->css[0].url, "and the stylesheet it had");
  ApplySuperBoostTabPlan(none, plan, &state);
  Check(!state.theme && state.applied.empty(), "and the state says it has none");

  // Turning a boost off takes its CSS off an open page, with no reload.
  SuperBoostTabState open = SuperBoostTabStateAtCommit(snapshot, registered, snapshot, registered, "https", "example.com", "/");
  ApplySuperBoostTabPlan(boosts, PlanSuperBoostTab(boosts, open, kThemeA), &open);
  SuperBoostSnapshot switched_off = Snapshot({Make(Files("plain", "enabled = false\n" + kSites, "a { b: c }"))});
  auto after_off = SuperBoostsForPage(switched_off, "https", "example.com", "/");
  plan = PlanSuperBoostTab(after_off, open, kThemeA);
  Check(after_off.empty() && Removals(plan) == 1 && Adds(plan) == 0 && plan.theme_remove && !plan.theme_add, "turning a boost off removes its stylesheet and the variables from an open page");
  // Turning it on again puts them back.
  SuperBoostTabState emptied;
  plan = PlanSuperBoostTab(boosts, emptied, kThemeA);
  Check(Adds(plan) == 1 && plan.theme_add && !plan.theme_remove, "turning it on puts its CSS and the variables on an open page");

  // A changed stylesheet has another address: the old one comes off, the new one goes on.
  SuperBoostSnapshot edited = Snapshot({Make(Files("plain", kSites, "a { b: changed }"))});
  auto after_edit = SuperBoostsForPage(edited, "https", "example.com", "/");
  SuperBoostTabState before_edit = SuperBoostTabStateAtCommit(snapshot, registered, snapshot, registered, "https", "example.com", "/");
  plan = PlanSuperBoostTab(after_edit, before_edit, kThemeA);
  Check(Removals(plan) == 1 && Adds(plan) == 1 && plan.ops[0].remove && !plan.ops[1].remove, "an edited stylesheet is taken off and the new one put on, the removal first");

  // A restored tab: nothing is known of it, and the boost's CSS goes on.
  SuperBoostTabState restored;
  plan = PlanSuperBoostTab(boosts, restored, kThemeA);
  Check(Adds(plan) == 1 && plan.ops[0].css == "a { b: c }" && plan.ops[0].key == snapshot.Find("plain")->css[0].url, "a tab that loaded before anything was registered gets the CSS");

  // A page of a boost with paths: applied by the browser, by scope.
  auto in_scope = SuperBoostsForPage(snapshot, "https", "docs.example.net", "/guide/a");
  SuperBoostTabState scoped = SuperBoostTabStateAtCommit(snapshot, registered, snapshot, registered, "https", "docs.example.net", "/guide/a");
  Check(scoped.applied.empty(), "a boost with paths is not on the page when it commits: Chromium registered nothing for it");
  plan = PlanSuperBoostTab(in_scope, scoped, kThemeA);
  Check(Adds(plan) == 2 && plan.theme_add, "the browser puts the CSS of the boosts whose scope the page is in on it");
  ApplySuperBoostTabPlan(in_scope, plan, &scoped);
  auto out_of_scope = SuperBoostsForPage(snapshot, "https", "docs.example.net", "/other");
  plan = PlanSuperBoostTab(out_of_scope, scoped, kThemeA);
  Check(Removals(plan) == 1 && Adds(plan) == 0 && !plan.theme_remove, "a page that moves to a path outside one boost's scope loses that one's CSS and keeps the other's");
}

void Commit() {
  g_section = "commit";
  SuperBoostSnapshot empty;
  const SuperBoostSnapshot one = Snapshot({Make(Files("plain", kSites, "a { b: c }"))});
  const std::set<std::string> urls = RegisteredUrls(one);

  // Registered before the navigation began: the document has it.
  SuperBoostTabState state = SuperBoostTabStateAtCommit(one, urls, one, urls, "https", "example.com", "/");
  Check(state.applied == urls && state.uncertain.empty(), "CSS registered when the navigation began is on the document");
  // Registered while the navigation was under way: it may be on the document or not.
  state = SuperBoostTabStateAtCommit(empty, {}, one, urls, "https", "example.com", "/");
  Check(state.applied.empty() && state.uncertain == urls, "CSS registered after the navigation began may or may not be on the document");
  const SuperBoostTabPlan plan = PlanSuperBoostTab(SuperBoostsForPage(one, "https", "example.com", "/"), state, kThemeA);
  Check(Removals(plan) == 1 && Adds(plan) == 1 && plan.ops[0].remove && plan.ops[0].key == plan.ops[1].key, "an uncertain stylesheet is taken off and put on, so that it is there once");
  // A boost that was registered and is gone: its CSS was on the document, and goes.
  state = SuperBoostTabStateAtCommit(one, urls, empty, {}, "https", "example.com", "/");
  const SuperBoostTabPlan gone = PlanSuperBoostTab({}, state, kThemeA);
  Check(Removals(gone) == 1 && Adds(gone) == 0, "CSS that was on a document and is registered no longer is taken off");
  // Not registered at the start (a boost with paths), whatever happened since.
  state = SuperBoostTabStateAtCommit(one, {}, one, {}, "https", "example.com", "/");
  Check(state.applied.empty() && state.uncertain.empty(), "a stylesheet that is not registered is not on a document");
  // A page that is not the boost's.
  state = SuperBoostTabStateAtCommit(one, urls, one, urls, "https", "elsewhere.test", "/");
  Check(state.applied.empty() && state.uncertain.empty(), "a document of another site has nothing");
}

void Keys() {
  g_section = "keys";
  const SuperBoostSnapshot a = Several();
  const SuperBoostSnapshot b = Several();
  Check(SuperBoostSnapshotKey(a) == SuperBoostSnapshotKey(b), "two reads of the same folders have the same key");
  SuperBoostSnapshot changed = Several();
  changed.boosts[0].status.message = "something else";
  Check(SuperBoostSnapshotKey(a) != SuperBoostSnapshotKey(changed), "a changed status is a changed key");
  changed = Several();
  changed.boosts[0].css[0].url += "x";
  Check(SuperBoostSnapshotKey(a) != SuperBoostSnapshotKey(changed), "a changed stylesheet is a changed key");
  changed = Several();
  changed.boosts[0].applies = false;
  Check(SuperBoostSnapshotKey(a) != SuperBoostSnapshotKey(changed), "a boost that stops applying is a changed key");
  changed = Several();
  changed.folder_error = "cannot be listed";
  Check(SuperBoostSnapshotKey(a) != SuperBoostSnapshotKey(changed), "a folder error is a changed key");
  changed = Several();
  changed.boosts[2].file.paths.push_back("/more/*");
  Check(SuperBoostSnapshotKey(a) != SuperBoostSnapshotKey(changed), "a changed scope is a changed key");

  Check(std::string(kSuperBoostCssUrlBase) == std::string("chrome-extension://") + kSuperBoostExtensionId + "/crescent-superboost/", "the stylesheets' address is under the extension's own id");
  Check(std::string(kSuperBoostThemeKey) == "crescent-theme", "the theme sheet's key");
}

}  // namespace

int main() {
  Entries();
  LastGoodVersion();
  Registrations();
  UserScripts();
  Pages();
  Tabs();
  Commit();
  Keys();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
