// Copyright 2026 Crescent Authors. MIT License.
// Tests for the SuperBoost rules of the browser (chromium/crescent/superboost_plan.h, v0.2 step 6, PR 5), which are pure and so run here, with the portable core they sit on:
// what an entry is made of and why a boost is on, off or kept, which CSS Chromium is given and which the browser puts on each tab, the keys that take a stylesheet off
// again, the theme variables that go only where a boost is, and what a document is known to have when it commits.
#include <algorithm>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "chromium/crescent/superboost_plan.h"
#include "chromium/crescent/superboost_policy.h"
#include "chromium/crescent/superboost_zap_policy.h"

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
  // Round 2, item 10: the same notice for zap.css and for the variables, not style.css alone.
  const SuperBoostEntry zap_loads = Make(Files("zaploads", kSites, "a { b: c }", "@import url(\"https://zap.example.net/z.css\");"));
  Check(zap_loads.applies && Contains(zap_loads.status.message, "zap.example.net"), "CSS that zap.css loads from a host is told too");
  const SuperBoostEntry var_loads = Make(Files("varloads", kSites + "[vars]\nbg = \"url(https://vars.example.net/x.png)\"\n", "a { background: var(--boost-bg) }"));
  Check(var_loads.applies && Contains(var_loads.status.message, "vars.example.net"), "and so is an address in the variables");
  const SuperBoostEntry many = Make(Files("many", kSites + "[vars]\nbg = \"url(https://vars.example.net/x.png)\"\n", "@import url(\"https://a.example.net/s.css\");", "@import url(\"https://z.example.net/z.css\");"));
  Check(Contains(many.status.message, "a.example.net") && Contains(many.status.message, "z.example.net") && Contains(many.status.message, "vars.example.net"), "all three are in one sentence");
  const SuperBoostEntry quiet = Make(Files("quiet", kSites + "[vars]\ndensity = \"compact\"\n", "a { b: c }", "d { display: none }"));
  Check(quiet.status.message.empty(), "CSS that loads nothing says nothing");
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
                   Make(Files("insecure", "sites = [\"old.example.com\"]\nhttp = true\n", "s { t: u }")),
                   // Every site of a host the Web Store is under: host-only, but never registered with Chromium.
                   Make(Files("goog", "sites = [\"*.google.com\"]\n", "v { w: x }")),
                   // Path-scoped and for all frames.
                   Make(Files("deep", "sites = [\"docs.example.net\"]\npaths = [\"/deep/*\"]\nframes = \"all\"\n", "y { z: 1 }"))});
}

void Registrations() {
  g_section = "registrations";
  const SuperBoostSnapshot snapshot = Several();
  const std::vector<SuperBoostRegistration> plan = PlanRegistrations(snapshot);
  std::set<std::string> ids;
  for (const SuperBoostRegistration& r : plan) ids.insert(r.boost_id);
  Check(ids == std::set<std::string>({"plain", "wide", "insecure"}), "only the boosts that apply, have no paths and no exclude and cannot be for the Web Store are registered");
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
  Check(ids_for("https", "mail.google.com", "/") == "goog,", "a boost for *.google.com is for a page of it");
  Check(ids_for("https", "chromewebstore.google.com", "/detail/x") == "" && ids_for("https", "chrome.google.com", "/webstore/category/extensions") == "" &&
            ids_for("https", "chrome.google.com", "/WebStore") == "" && ids_for("https", "chrome.google.com", "/%57ebstore/x") == "",
        "the Web Store is refused whatever the sites say, in any case and with its escapes read");
  Check(ids_for("https", "chrome.google.com", "/other") == "goog,", "and the rest of that host is not");
  Check(ids_for("https", "docs.example.net", "/guide/a") == "scoped,hidden,", "a page in a boost's paths gets it, and one not excluded");
  Check(ids_for("https", "docs.example.net", "/other") == "hidden,", "a page outside paths does not");
  Check(ids_for("https", "docs.example.net", "/guide/print-me") == "scoped,", "an excluded path is not for the boost");
  Check(ids_for("https", "elsewhere.test", "/") == "", "a page of no boost gets nothing");
  Check(ids_for("ftp", "example.com", "/") == "", "another scheme is refused");
  Check(SuperBoostCssForPage(SuperBoostsForPage(snapshot, "https", "docs.example.net", "/guide/a")).size() == 2, "the stylesheets of a page are those of its boosts, in order");
}

// ---- The Web Store ----

void WebStore() {
  g_section = "web store";
  Check(config::BoostPageRefused("chromewebstore.google.com", "/") && config::BoostPageRefused("chromewebstore.google.com", "/detail/x/abc"), "chromewebstore.google.com is refused at every path");
  Check(config::BoostPageRefused("chrome.google.com", "/webstore") && config::BoostPageRefused("chrome.google.com", "/webstore/detail/x") && config::BoostPageRefused("chrome.google.com", "/WebStore/a") &&
            config::BoostPageRefused("chrome.google.com", "/%57ebstore"),
        "so is the legacy store's path, in any case and with an escape");
  Check(!config::BoostPageRefused("chrome.google.com", "/other") && !config::BoostPageRefused("mail.google.com", "/webstore") && !config::BoostPageRefused("example.com", "/"), "and nothing else");
  Check(config::BoostPageRefused("CHROMEWEBSTORE.GOOGLE.COM", "/") && config::BoostPageRefused("chromewebstore.google.com.", "/"), "a host in capitals, or with a dot at its end, is the same host");

  const std::vector<std::string> patterns = config::BoostRefusedMatchPatterns();
  const std::set<std::string> set(patterns.begin(), patterns.end());
  Check(set.contains("https://chromewebstore.google.com/*") && set.contains("http://chromewebstore.google.com/*") && set.contains("https://chrome.google.com/webstore*") &&
            set.contains("http://chrome.google.com/webstore*"),
        "the exclude patterns of a registered script name both stores, on both schemes");

  auto file_for = [](const std::string& sites) { return config::ReadBoostFile("t", std::string_view("sites = [" + sites + "]\n"), config::Os::kMac, TestSuffix); };
  Check(config::BoostSitesMayBeRefused(file_for("\"*.google.com\"")) && config::BoostSitesMayBeRefused(file_for("\"chrome.google.com\"")) &&
            config::BoostSitesMayBeRefused(file_for("\"chromewebstore.google.com\"")) && config::BoostSitesMayBeRefused(file_for("\"example.com\", \"*.google.com\"")),
        "a boost whose sites may be a store host is told");
  Check(!config::BoostSitesMayBeRefused(file_for("\"mail.google.com\"")) && !config::BoostSitesMayBeRefused(file_for("\"google.com\"")) && !config::BoostSitesMayBeRefused(file_for("\"*.example.com\"")),
        "a boost that cannot be for one is not");

  // Registered or not: a boost for *.google.com is looked at page by page.
  const SuperBoostEntry wide = Make(Files("wide-google", "sites = [\"*.google.com\"]\n", "a { b: c }"));
  const SuperBoostEntry mail = Make(Files("mail", "sites = [\"mail.google.com\"]\n", "a { b: c }"));
  Check(wide.applies && !SuperBoostIsRegistered(wide.file) && SuperBoostIsRegistered(mail.file), "a boost for *.google.com is not registered, one for mail.google.com is");
  Check(PlanRegistrations(Snapshot({wide})).empty() && PlanRegistrations(Snapshot({mail})).size() == 1, "so only the second is given to Chromium");
  const SuperBoostSnapshot snapshot = Snapshot({wide, mail});
  Check(SuperBoostsForPage(snapshot, "https", "chromewebstore.google.com", "/").empty() && SuperBoostsForPage(snapshot, "https", "chrome.google.com", "/webstore/x").empty(),
        "and neither is for a store page");
  Check(SuperBoostsForPage(snapshot, "https", "mail.google.com", "/").size() == 2, "both are for the mail page");
}

// ---- Tabs ----

const std::string kThemeA = ":root { --crescent-accent: #111111; }";
const std::string kThemeB = ":root { --crescent-accent: #222222; }";

SuperBoostRegisteredSet Confirmed(const SuperBoostSnapshot& snapshot) {
  SuperBoostRegisteredSet set;
  set.confirmed = PlanRegistrations(snapshot);
  return set;
}

std::set<std::string> RegisteredUrls(const SuperBoostSnapshot& snapshot) {
  std::set<std::string> urls;
  for (const SuperBoostRegistration& r : PlanRegistrations(snapshot)) {
    for (const SuperBoostCss& css : r.css) urls.insert(css.url);
  }
  return urls;
}

int Adds(const SuperBoostTabPlan& plan) {
  int n = 0;
  for (const SuperBoostCssOp& op : plan.ops) n += (op.remove || op.theme) ? 0 : 1;
  return n;
}
int Removals(const SuperBoostTabPlan& plan) {
  int n = 0;
  for (const SuperBoostCssOp& op : plan.ops) n += (op.remove && !op.theme) ? 1 : 0;
  return n;
}
bool ThemeAdd(const SuperBoostTabPlan& plan) {
  return std::ranges::any_of(plan.ops, [](const SuperBoostCssOp& op) { return op.theme && !op.remove; });
}
bool ThemeRemove(const SuperBoostTabPlan& plan) {
  return std::ranges::any_of(plan.ops, [](const SuperBoostCssOp& op) { return op.theme && op.remove; });
}
// Every op of the plan, as the renderer answered it.
void ApplyAll(const SuperBoostTabPlan& plan, SuperBoostTabState* state) {
  for (const SuperBoostCssOp& op : plan.ops) SuperBoostApplyOp(op, SuperBoostOpResult::kDone, state);
}

void Tabs() {
  g_section = "tabs";
  const SuperBoostSnapshot snapshot = Several();
  const SuperBoostRegisteredSet registered = Confirmed(snapshot);

  // A page of a registered boost, loaded after the scripts were registered: Chromium put the CSS on it; the browser adds the theme only.
  SuperBoostTabState state = SuperBoostTabStateAtCommit(registered, registered, "https", "example.com", "/", true);
  auto boosts = SuperBoostsForPage(snapshot, "https", "example.com", "/");
  SuperBoostTabPlan plan = PlanSuperBoostTab(boosts, state, kThemeA);
  Check(plan.ops.size() == 1 && ThemeAdd(plan) && !ThemeRemove(plan) && plan.ops[0].css == kThemeA && plan.ops[0].key == kSuperBoostThemeKey, "a page Chromium has put the CSS on gets only the theme variables");
  Check(plan.ops[0].theme && !state.theme && state.theme_css.empty(), "and planning changes nothing: the state moves only when an op is recorded");
  ApplyAll(plan, &state);
  Check(PlanSuperBoostTab(boosts, state, kThemeA).empty(), "and then there is nothing more to do");

  // The Space's look changed: the sheet is replaced, once.
  plan = PlanSuperBoostTab(boosts, state, kThemeB);
  Check(ThemeRemove(plan) && ThemeAdd(plan) && plan.ops.size() == 2 && plan.ops[1].css == kThemeB && Removals(plan) == 0 && Adds(plan) == 0, "a changed look replaces the theme sheet");
  ApplyAll(plan, &state);
  Check(state.theme && state.theme_css == kThemeB && PlanSuperBoostTab(boosts, state, kThemeB).empty(), "and is done once");

  // A page that no boost is for never has the variables, and loses them when it leaves a boost's scope.
  auto none = SuperBoostsForPage(snapshot, "https", "elsewhere.test", "/");
  SuperBoostTabState bare;
  Check(PlanSuperBoostTab(none, bare, kThemeA).empty(), "a page with no boost is given nothing, not the variables either");
  plan = PlanSuperBoostTab(none, state, kThemeA);
  Check(ThemeRemove(plan) && !ThemeAdd(plan), "a page that leaves a boost's scope loses the theme sheet");
  Check(Removals(plan) == 1 && plan.ops[0].remove && plan.ops[0].key == snapshot.Find("plain")->css[0].url, "and the stylesheet it had");
  ApplyAll(plan, &state);
  Check(!state.theme && state.applied.empty(), "and the state says it has none");

  // Turning a boost off takes its CSS off an open page, with no reload.
  SuperBoostTabState open = SuperBoostTabStateAtCommit(registered, registered, "https", "example.com", "/", true);
  ApplyAll(PlanSuperBoostTab(boosts, open, kThemeA), &open);
  SuperBoostSnapshot switched_off = Snapshot({Make(Files("plain", "enabled = false\n" + kSites, "a { b: c }"))});
  auto after_off = SuperBoostsForPage(switched_off, "https", "example.com", "/");
  plan = PlanSuperBoostTab(after_off, open, kThemeA);
  Check(after_off.empty() && Removals(plan) == 1 && Adds(plan) == 0 && ThemeRemove(plan) && !ThemeAdd(plan), "turning a boost off removes its stylesheet and the variables from an open page");
  // Turning it on again puts them back.
  SuperBoostTabState emptied;
  plan = PlanSuperBoostTab(boosts, emptied, kThemeA);
  Check(Adds(plan) == 1 && ThemeAdd(plan) && !ThemeRemove(plan), "turning it on puts its CSS and the variables on an open page");

  // A changed stylesheet has another address: the old one comes off, the new one goes on.
  SuperBoostSnapshot edited = Snapshot({Make(Files("plain", kSites, "a { b: changed }"))});
  auto after_edit = SuperBoostsForPage(edited, "https", "example.com", "/");
  SuperBoostTabState before_edit = SuperBoostTabStateAtCommit(registered, registered, "https", "example.com", "/", true);
  plan = PlanSuperBoostTab(after_edit, before_edit, kThemeA);
  Check(Removals(plan) == 1 && Adds(plan) == 1 && plan.ops[0].remove && !plan.ops[1].remove, "an edited stylesheet is taken off and the new one put on, the removal first");

  // A restored tab: nothing is known of it, and the boost's CSS goes on.
  SuperBoostTabState restored;
  plan = PlanSuperBoostTab(boosts, restored, kThemeA);
  Check(Adds(plan) == 1 && plan.ops[0].css == "a { b: c }" && plan.ops[0].key == snapshot.Find("plain")->css[0].url, "a tab that loaded before anything was registered gets the CSS");

  // A page of a boost with paths: applied by the browser, by scope.
  auto in_scope = SuperBoostsForPage(snapshot, "https", "docs.example.net", "/guide/a");
  SuperBoostTabState scoped = SuperBoostTabStateAtCommit(registered, registered, "https", "docs.example.net", "/guide/a", true);
  Check(scoped.applied.empty(), "a boost with paths is not on the page when it commits: Chromium registered nothing for it");
  plan = PlanSuperBoostTab(in_scope, scoped, kThemeA);
  Check(Adds(plan) == 2 && ThemeAdd(plan), "the browser puts the CSS of the boosts whose scope the page is in on it");
  ApplyAll(plan, &scoped);
  auto out_of_scope = SuperBoostsForPage(snapshot, "https", "docs.example.net", "/other");
  plan = PlanSuperBoostTab(out_of_scope, scoped, kThemeA);
  Check(Removals(plan) == 1 && Adds(plan) == 0 && !ThemeRemove(plan), "a page that moves to a path outside one boost's scope loses that one's CSS and keeps the other's");
}

// The renderer's answer is what the state follows: an op that was not answered cleanly, or landed on a page that left the scope, is not taken to be done.
void Acknowledged() {
  g_section = "acknowledged";
  // Round 2, item 4: a page that moves from /notes/1 to an excluded /public with the add request on its way.
  const SuperBoostSnapshot snapshot = Snapshot({Make(Files("notes", "sites = [\"example.com\"]\nexclude = [\"/public*\"]\n", "a { b: c }"))});
  const std::string key = snapshot.Find("notes")->css[0].url;
  auto at_notes = SuperBoostsForPage(snapshot, "https", "example.com", "/notes/1");
  auto at_public = SuperBoostsForPage(snapshot, "https", "example.com", "/public");
  SuperBoostTabState state;
  SuperBoostTabPlan plan = PlanSuperBoostTab(at_notes, state, kThemeA);
  Check(Adds(plan) == 1 && ThemeAdd(plan), "a page in the boost's scope gets its CSS");
  const SuperBoostCssOp add = plan.ops[0];
  Check(!add.remove && SuperBoostOpStillWanted(add, at_notes, kThemeA) && !SuperBoostOpStillWanted(add, at_public, ""), "it is still wanted at /notes/1, and no longer at /public");
  Check(SuperBoostOpStillWanted(add, at_notes, kThemeA) && !SuperBoostOpStillWanted(plan.ops[1], at_public, ""), "and the theme sheet is wanted only where a boost is");

  // Nothing recorded until the answer: planning again gives the same.
  Check(PlanSuperBoostTab(at_notes, state, kThemeA) == plan, "an op that is not answered leaves the state as it was, so it is planned again");
  // It landed on /public: not done. The stylesheet is uncertain, and the plan for /public takes it off.
  SuperBoostApplyOp(add, SuperBoostOpResult::kUnknown, &state);
  Check(!state.applied.contains(key) && state.uncertain.contains(key), "an addition that is not known to be right is uncertain, not applied");
  SuperBoostTabPlan fix = PlanSuperBoostTab(at_public, state, kThemeA);
  Check(fix.ops.size() == 1 && fix.ops[0].remove && fix.ops[0].key == key, "and the page that left the scope has it taken off, once");
  SuperBoostApplyOp(fix.ops[0], SuperBoostOpResult::kDone, &state);
  Check(state.applied.empty() && state.uncertain.empty() && PlanSuperBoostTab(at_public, state, kThemeA).empty(), "and then it has nothing");

  // An uncertain stylesheet that is still wanted is taken off and put on again, so that it is there once whatever happened.
  SuperBoostTabState maybe;
  SuperBoostApplyOp(add, SuperBoostOpResult::kUnknown, &maybe);
  plan = PlanSuperBoostTab(at_notes, maybe, kThemeA);
  Check(plan.ops.size() >= 2 && plan.ops[0].remove && plan.ops[0].key == key && !plan.ops[1].remove && plan.ops[1].key == key, "an addition that may have landed is removed before it is added again");
  ApplyAll(plan, &maybe);
  Check(maybe.applied.count(key) == 1 && maybe.uncertain.empty() && PlanSuperBoostTab(at_notes, maybe, kThemeA).empty(), "and is then known, and done");
  // Idempotent: carrying a plan out and planning again asks for nothing more, however many times.
  SuperBoostTabState again;
  for (int i = 0; i < 3; ++i) ApplyAll(PlanSuperBoostTab(at_notes, again, kThemeA), &again);
  Check(PlanSuperBoostTab(at_notes, again, kThemeA).empty() && again.applied.size() == 1, "a plan carried out is not asked for twice");

  // The theme sheet follows the same rule.
  SuperBoostTabState themed;
  plan = PlanSuperBoostTab(at_notes, themed, kThemeA);
  SuperBoostApplyOp(plan.ops.back(), SuperBoostOpResult::kUnknown, &themed);
  Check(themed.theme_uncertain && !themed.theme, "a theme sheet that was not answered is uncertain");
  plan = PlanSuperBoostTab(at_notes, themed, kThemeA);
  Check(ThemeRemove(plan) && ThemeAdd(plan), "and is replaced, not added over");
  plan = PlanSuperBoostTab(at_public, themed, kThemeA);
  Check(ThemeRemove(plan) && !ThemeAdd(plan), "or taken off where no boost is");
}

// What a registered script means for a frame.
void Covers() {
  g_section = "covers";
  const SuperBoostSnapshot snapshot = Several();
  const SuperBoostRegistration* plain = nullptr;
  const SuperBoostRegistration* wide = nullptr;
  const std::vector<SuperBoostRegistration> plan = PlanRegistrations(snapshot);
  for (const SuperBoostRegistration& r : plan) {
    if (r.boost_id == "plain") plain = &r;
    if (r.boost_id == "wide") wide = &r;
  }
  Check(plain && wide, "the registrations are there");
  if (!plain || !wide) return;
  Check(SuperBoostRegistrationCovers(*plain, "https", "example.com", "/a?b=c", true) && !SuperBoostRegistrationCovers(*plain, "https", "www.example.com", "/", true) &&
            !SuperBoostRegistrationCovers(*plain, "http", "example.com", "/", true),
        "a registered script covers its scheme and host");
  Check(SuperBoostRegistrationCovers(*wide, "https", "example.org", "/", true) && SuperBoostRegistrationCovers(*wide, "https", "a.b.example.org", "/", true) &&
            !SuperBoostRegistrationCovers(*wide, "https", "notexample.org", "/", true),
        "*. covers the site and its subdomains, not a host that only ends the same");
  Check(!SuperBoostRegistrationCovers(*plain, "https", "example.com", "/", false) && SuperBoostRegistrationCovers(*wide, "https", "example.org", "/", false),
        "a frame that is not the top one has only the scripts for all frames");
  SuperBoostRegistration google = *plain;
  google.patterns = {"https://*.google.com/*"};
  Check(SuperBoostRegistrationCovers(google, "https", "mail.google.com", "/", true) && !SuperBoostRegistrationCovers(google, "https", "chromewebstore.google.com", "/", true) &&
            !SuperBoostRegistrationCovers(google, "https", "chrome.google.com", "/webstore/x", true),
        "and never the Web Store, as the script's own exclude patterns say");

  // Frames: the boosts of a frame are those for all frames, by its own address.
  auto ids = [&](std::string_view host, std::string_view path, bool main_frame) {
    std::string out;
    for (const SuperBoostEntry* entry : SuperBoostsForFrame(snapshot, "https", host, path, main_frame)) out += entry->file.id + ",";
    return out;
  };
  Check(ids("example.com", "/", true) == "plain," && ids("example.com", "/", false) == "", "a boost for the top frame only is not for a frame inside");
  Check(ids("x.example.org", "/", false) == "wide,", "a boost for all frames is, by the frame's own address");
  Check(ids("docs.example.net", "/deep/a", true) == "hidden,deep," && ids("docs.example.net", "/deep/a", false) == "deep,", "a boost with paths and frames = \"all\" is for a frame by the frame's path");
  Check(ids("docs.example.net", "/other", false) == "", "and not for one outside it");
}

void Commit() {
  g_section = "commit";
  const SuperBoostRegisteredSet nothing;
  const SuperBoostSnapshot one_snapshot = Snapshot({Make(Files("plain", kSites, "a { b: c }"))});
  const SuperBoostRegisteredSet one = Confirmed(one_snapshot);
  const std::set<std::string> urls = RegisteredUrls(one_snapshot);

  // Registered before the navigation began: the document has it.
  SuperBoostTabState state = SuperBoostTabStateAtCommit(one, one, "https", "example.com", "/", true);
  Check(state.applied == urls && state.uncertain.empty(), "CSS registered when the navigation began is on the document");
  // Registered while the navigation was under way: it may be on the document or not.
  state = SuperBoostTabStateAtCommit(nothing, one, "https", "example.com", "/", true);
  Check(state.applied.empty() && state.uncertain == urls, "CSS registered after the navigation began may or may not be on the document");
  const SuperBoostTabPlan plan = PlanSuperBoostTab(SuperBoostsForPage(one_snapshot, "https", "example.com", "/"), state, kThemeA);
  Check(Removals(plan) == 1 && Adds(plan) == 1 && plan.ops[0].remove && plan.ops[0].key == plan.ops[1].key, "an uncertain stylesheet is taken off and put on, so that it is there once");
  // A boost that was registered and is gone: its CSS was on the document, and goes.
  state = SuperBoostTabStateAtCommit(one, nothing, "https", "example.com", "/", true);
  const SuperBoostTabPlan gone = PlanSuperBoostTab({}, state, kThemeA);
  Check(Removals(gone) == 1 && Adds(gone) == 0, "CSS that was on a document and is registered no longer is taken off");
  // Not registered at the start (a boost with paths), whatever happened since.
  state = SuperBoostTabStateAtCommit(nothing, nothing, "https", "example.com", "/", true);
  Check(state.applied.empty() && state.uncertain.empty(), "a stylesheet that is not registered is not on a document");
  // A page that is not the boost's.
  state = SuperBoostTabStateAtCommit(one, one, "https", "elsewhere.test", "/", true);
  Check(state.applied.empty() && state.uncertain.empty(), "a document of another site has nothing");

  // Round 2, item 3: a boost is switched off, and the page begins to load while Chromium is still taking its script away. The snapshot no longer has the boost, but the
  // renderer may still have given the page its CSS: it is looked for among what may be registered, not among what is wanted.
  SuperBoostRegisteredSet leaving;
  leaving.possible = PlanRegistrations(one_snapshot);
  const SuperBoostSnapshot switched_off = Snapshot({Make(Files("plain", "enabled = false\n" + kSites, "a { b: c }"))});
  Check(PlanRegistrations(switched_off).empty(), "a boost that is off has no registration, but Chromium may still have its script");
  state = SuperBoostTabStateAtCommit(leaving, leaving, "https", "example.com", "/", true);
  Check(state.applied.empty() && state.uncertain == urls, "a script that is being removed may have put its CSS on the document");
  const SuperBoostTabPlan cleaned = PlanSuperBoostTab(SuperBoostsForPage(switched_off, "https", "example.com", "/"), state, kThemeA);
  Check(cleaned.ops.size() == 1 && cleaned.ops[0].remove && cleaned.ops[0].key == *urls.begin(), "and it is taken off, though nothing is wanted");
  // A script a pass left in an unknown state (it failed) is the same.
  SuperBoostRegisteredSet unknown;
  unknown.possible = PlanRegistrations(one_snapshot);
  state = SuperBoostTabStateAtCommit(nothing, unknown, "https", "example.com", "/", true);
  Check(state.uncertain == urls, "so is one that a failed pass left in an unknown state");
  // A version of a script that Chromium is replacing: both versions are looked for.
  const SuperBoostSnapshot edited = Snapshot({Make(Files("plain", kSites, "a { b: changed }"))});
  SuperBoostRegisteredSet replacing;
  replacing.possible = PlanRegistrations(one_snapshot);
  for (const SuperBoostRegistration& r : PlanRegistrations(edited)) replacing.possible.push_back(r);
  state = SuperBoostTabStateAtCommit(nothing, replacing, "https", "example.com", "/", true);
  Check(state.uncertain.size() == 2, "a script that is being replaced may have either version on the document");
  const SuperBoostTabPlan settled = PlanSuperBoostTab(SuperBoostsForPage(edited, "https", "example.com", "/"), state, kThemeA);
  Check(Removals(settled) == 2 && Adds(settled) == 1, "the old one comes off, the new one is taken off and put on");

  // Frames inside: only the scripts for all frames put anything on them.
  const SuperBoostSnapshot snapshot = Several();
  const SuperBoostRegisteredSet registered = Confirmed(snapshot);
  state = SuperBoostTabStateAtCommit(registered, registered, "https", "example.org", "/", false);
  Check(state.applied.size() == snapshot.Find("wide")->css.size(), "a frame inside a page has the CSS of a script for all frames");
  state = SuperBoostTabStateAtCommit(registered, registered, "https", "example.com", "/", false);
  Check(state.applied.empty(), "and none from a script for the top frame");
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

// What the switch is drawn from (superboost_policy.h).
void Switches() {
  g_section = "switches";
  const std::string toml = kSites + "paths = [\"/in/*\"]\n";
  SuperBoostSnapshot snapshot = Snapshot({Make(Files("example.com", std::nullopt, "a { b: c }")), Make(Files("narrow", toml, "a { b: c }"))});
  const std::vector<SuperBoostRow> rows = SuperBoostRows(snapshot, "https", "example.com", "/in/a", true);
  Check(rows.size() == 2 && rows[0].block.empty() && rows[1].block.empty(), "a page's boosts have rows");
  Check(rows[0].seen == config::BoostFileSeen(std::nullopt) && rows[1].seen == config::BoostFileSeen(toml), "each carries what its boost.toml was: none, or these bytes");
  const SuperBoostEntry kept = Make(Files("narrow", "sites = [\n", "a { b: c }"), snapshot.Find("narrow"));
  Check(kept.status.state == SuperBoostState::kKept && kept.status.toml_seen == config::BoostFileSeen("sites = [\n"), "a kept version carries the file as it is now, not as it was");

  SuperBoostSnapshot resaved = snapshot;
  resaved.statuses.front().toml_seen = config::BoostFileSeen("# saved again\n");
  Check(SuperBoostSnapshotKey(resaved) != SuperBoostSnapshotKey(snapshot), "a file saved with only its comments changed is told to the switches");

  SuperBoostSnapshot unlisted = snapshot;
  unlisted.folder_error = "superboosts/ cannot be listed, so every boost stays as it was";
  const std::vector<SuperBoostRow> off = SuperBoostRows(unlisted, "https", "example.com", "/in/a", true);
  Check(off.size() == 2 && off[0].block == unlisted.folder_error && off[1].block == unlisted.folder_error, "while superboosts/ cannot be listed every switch is off, and says why");
  Check(DecideSuperBoostCommand({off[0]}) == SuperBoostCommandAction::kOpenPopover, "and the command shows that instead of writing");
  Check(SuperBoostSwitchBlock(unlisted, unlisted.boosts.front(), true) == unlisted.folder_error, "as Settings does");

  Check(SuperBoostDocumentEligible("https", "a.example", "text/html", false, false) && SuperBoostDocumentEligible("http", "a.example", "application/xhtml+xml", false, false),
        "an HTML page at http or https is one the SuperBoost acts on");
  for (const char* mime : {"application/pdf", "image/png", "text/plain", ""}) {
    Check(!SuperBoostDocumentEligible("https", "a.example", mime, false, false), std::string("another kind of document is not: ") + mime);
  }
  Check(!SuperBoostDocumentEligible("https", "a.example", "text/html", true, false), "nor an error page");
  Check(!SuperBoostDocumentEligible("https", "a.example", "text/html", false, true), "nor a page's source");
  Check(!SuperBoostDocumentEligible("file", "a.example", "text/html", false, false) && !SuperBoostDocumentEligible("https", "", "text/html", false, false), "nor another scheme or no host");
}

// Chromium puts a registered stylesheet on a document by address alone: one that is not an HTML page has it too, and is to lose it.
void Documents() {
  g_section = "documents";
  const SuperBoostSnapshot snapshot = Snapshot({Make(Files("notes", kSites, "body { color: red }"))});
  SuperBoostRegisteredSet registered;
  registered.confirmed = PlanRegistrations(snapshot);
  SuperBoostTabState state = SuperBoostTabStateAtCommit(registered, registered, "https", "example.com", "/a.txt", true);
  Check(state.applied.size() == 1, "a document of a registered boost's site has its stylesheet, whatever its type");
  Check(SuperBoostsForDocument(snapshot, "https", "example.com", "/a.txt", true, /*may_add=*/false).empty(), "a document that is not added to is to have no boost");
  const SuperBoostTabPlan off = PlanSuperBoostTab(SuperBoostsForDocument(snapshot, "https", "example.com", "/a.txt", true, false), state, "");
  Check(off.ops.size() == 1 && off.ops[0].remove && off.ops[0].key == snapshot.boosts[0].css[0].url, "so the registered stylesheet is taken off, and nothing put on");
  ApplyAll(off, &state);
  Check(PlanSuperBoostTab(SuperBoostsForDocument(snapshot, "https", "example.com", "/a.txt", true, false), state, "").empty(), "and then there is nothing more to do");
  Check(SuperBoostsForDocument(snapshot, "https", "example.com", "/", true, true).size() == 1, "an HTML page has its boost");
}

SuperBoostZapTarget Target(const SuperBoostSnapshot& snapshot, const std::string& scheme, const std::string& host, const std::string& path = "/", bool may_write = true) {
  return SuperBoostZapTargetFor(snapshot, scheme, host, path, path, may_write, config::Os::kMac, TestSuffix);
}

void Zaps() {
  g_section = "zaps";
  const std::string zap = "#by-hand { color: red }\n/* zapped 2026-12-22 */\ndiv#ad { display: none !important; }\n";
  const SuperBoostEntry entry = Make(Files("example.com", std::nullopt, std::nullopt, zap));
  Check(entry.zaps == std::vector<std::string>({"div#ad"}), "the Zaps of zap.css are listed, other rules are not");
  Check(entry.status.zap_seen == config::BoostFileSeen(zap) && Make(Files("example.com", std::nullopt)).status.zap_seen == "none", "with what zap.css was");
  const std::vector<SuperBoostRow> rows = SuperBoostRows(Snapshot({entry}), "https", "example.com", "/", true);
  Check(rows.size() == 1 && rows[0].zaps == entry.zaps && rows[0].zap_seen == entry.status.zap_seen, "and a row of the popover carries them");

  // No boost: a new folder, with no boost.toml on https, so that it turns on nothing but the rule.
  const SuperBoostSnapshot none;
  SuperBoostZapTarget target = Target(none, "https", "example.com");
  Check(target.block.empty() && target.id == "example.com" && target.create && !target.http_toml && target.toml_seen == "none" && target.zap_seen == "none", "a new boost on https");
  target = Target(none, "http", "127.0.0.1");
  Check(target.block.empty() && target.create && target.http_toml && target.toml_seen == config::BoostFileSeen(config::NewZapBoostToml()), "on http it needs a boost.toml");
  const config::BoostFile made = config::ReadBoostFile("127.0.0.1", config::NewZapBoostToml(), config::Os::kMac, TestSuffix);
  Check(made.ok && made.warnings.empty() && made.enabled && made.http && made.sites.size() == 1 && made.sites[0].host == "127.0.0.1" && !made.sites[0].subdomains &&
            made.paths.empty() && made.exclude.empty() && !made.all_frames && made.permissions.empty() && made.commands.empty() && made.vars.empty(),
        "and that boost.toml turns on nothing but http for the folder's own site");

  Check(!Target(none, "ftp", "example.com").block.empty(), "not another scheme");
  Check(!Target(none, "https", "chromewebstore.google.com").block.empty(), "not the Web Store");
  Check(!Target(none, "https", "chrome.google.com", "/webstore/x").block.empty(), "not the old Web Store");
  Check(!Target(none, "https", "example.com", "/", false).block.empty(), "not where Crescent may not write");
  Check(!Target(none, "https", "[::1]").block.empty(), "a host that is no folder name");
  Check(!Target(none, "https", std::string(65, 'a')).block.empty(), "a name too long for a folder");
  SuperBoostSnapshot unlisted;
  unlisted.folder_error = "superboosts/ cannot be listed";
  Check(Target(unlisted, "https", "example.com").block == unlisted.folder_error, "not while superboosts/ cannot be listed");

  // A boost that is there.
  target = Target(Snapshot({entry}), "https", "example.com");
  Check(target.block.empty() && !target.create && target.toml_seen == "none" && target.zap_seen == entry.status.zap_seen, "into the boost that is there, over what was read");
  Check(!Target(Snapshot({entry}), "http", "example.com").block.empty(), "not on a page it is not for");
  const SuperBoostEntry off = Make(Files("example.com", std::string("enabled = false\n"), std::string("a { b: c }")));
  Check(Contains(Target(Snapshot({off}), "https", "example.com").block, "Turn it on"), "not into a boost that is off");
  const SuperBoostEntry narrowed = Make(Files("example.com", std::string("paths = [\"/mail/*\"]\n")));
  Check(!Target(Snapshot({narrowed}), "https", "example.com", "/other").block.empty() && Target(Snapshot({narrowed}), "https", "example.com", "/mail/1").block.empty(),
        "its paths hold");
  const SuperBoostEntry broken = Make(Files("example.com", std::string("enabled = \"")));
  Check(!Target(Snapshot({broken}), "https", "example.com").block.empty(), "not into a boost that cannot be read");
  SuperBoostSnapshot refused = Snapshot({entry});
  refused.boosts[0].status.write_block = "example.com is a link";
  Check(Target(refused, "https", "example.com").block == "example.com is a link", "not into a folder that cannot be written");

  // Where it hides things, said before the first press.
  target = Target(none, "https", "example.com", "/a/page");
  Check(target.line == "Hidden on all of example.com" && target.more.empty(), "a new boost is for the whole site");
  const SuperBoostEntry wide = Make(Files("example.com", std::string("sites = [\"example.com\", \"other.org\", \"*.example.net\"]\nframes = \"all\"\n")));
  target = Target(Snapshot({wide}), "https", "example.com");
  Check(target.line == "Hidden on all of example.com" && target.more == ", also on other.org, *.example.net, and in frames", "a boost of more sites and frames names them: " + target.more);
  const SuperBoostEntry framed = Make(Files("example.com", std::string("frames = \"all\"\n")));
  Check(Target(Snapshot({framed}), "https", "example.com").more == ", also in frames", "frames alone");
  Check(Target(Snapshot({narrowed}), "https", "example.com", "/mail/1").line == "Hidden on the pages of example.com that its SuperBoost is for", "a narrowed boost is not the whole site");
  const SuperBoostEntry many = Make(Files("example.com", std::string("sites = [\"example.com\", \"a.org\", \"b.org\", \"c.org\", \"d.org\", \"e.org\", \"f.org\", \"g.org\"]\n")));
  Check(Target(Snapshot({many}), "https", "example.com").more == ", also on a.org, b.org, c.org, d.org, e.org and 2 more", "a long list is counted");

  // A press and an undo wait for each other.
  SuperBoostZapTurns turns;
  Check(!turns.Undo() && !turns.writing(), "nothing to undo");
  Check(turns.Add() && !turns.Add() && !turns.Undo(), "while a rule is being written, a second press and an undo are dropped");
  turns.Written("div#a", false, true);
  Check(turns.Add(), "and the next press is taken once it is done");
  turns.Written("div#b", false, true);
  Check(turns.Undo() == "div#b" && !turns.Add() && !turns.Undo(), "while an undo is being written, the same");
  turns.Written("div#b", true, true);
  Check(turns.Add(), "after it too");
  turns.Written("div#a", false, false);
  Check(turns.Undo() == "div#a", "a Zap that was there already is not one to undo twice");
  turns.Written("div#a", true, true);
  Check(!turns.Undo(), "and each is undone once");

  // The popover's rows are kept by what they name, and the focus of one that goes moves on.
  const auto abc = SuperBoostZapKeys({"a", "b", "c"});
  Check(SuperBoostZapKeys({"a", "b", "a"})[2] == std::pair<std::string, size_t>("a", 1), "the second of the same has its own key");
  Check(SuperBoostZapFocusAfter(abc, SuperBoostZapKeys({"z", "a", "b", "c"}), 1) == 2u, "a row that stays keeps the focus");
  Check(SuperBoostZapFocusAfter(abc, SuperBoostZapKeys({"a", "c"}), 1) == 1u, "one that goes passes it to the next");
  Check(SuperBoostZapFocusAfter(abc, SuperBoostZapKeys({"a", "b"}), 2) == 1u, "the last to the one before");
  Check(SuperBoostZapFocusAfter(abc, SuperBoostZapKeys({"c"}), 0) == 0u, "past others that went too");
  Check(!SuperBoostZapFocusAfter(abc, {}, 1), "nowhere when none is left");
}

}  // namespace

int main() {
  Entries();
  LastGoodVersion();
  Registrations();
  UserScripts();
  Pages();
  WebStore();
  Tabs();
  Acknowledged();
  Covers();
  Commit();
  Keys();
  Switches();
  Documents();
  Zaps();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
