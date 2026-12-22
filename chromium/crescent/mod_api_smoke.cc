// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent, version 1 (v0.2 step 7, PR 15): what the browser's side of the API answers, run against Chromium's real base, with a stand-in for the browser's own answers.
//   * the facts of an extension make the kind of caller they should (ClassifyCaller), and the SuperBoost component is nobody until row 5 gives it an id;
//   * every method, run as every kind of caller (no extension, an extension loaded by hand, a mod that is off, a mod in a Private window, a mod whose manifest did not read, a
//     mod that is on with and without the permission, a boost with and without it, the SuperBoost component): the gate answers first, a refusal says what the core says, and the
//     browser's answers are never asked when it refuses;
//   * what each method gives: the look as Crescent's pages draw it, the list of Spaces in the registry's order without the draft one, and a window's active Space (none for a
//     window with no Spaces, an error for a window that is not there);
//   * the events: each goes only to the extensions the gate lets call the method of the same name, so a mod without `spaces.read` never gets a Spaces event, and an
//     extension loaded by hand gets none;
//   * the ids `spaces.list` gives are the registry's own, as the sidebar and the control channel read it (HasRealSpaceID, ResolveSpaceID), and every one is a Space a window can
//     be in;
//   * chrome.crescent.history over a stand-in history: each refusal, each bound, the rate, what is left out of an answer, and a mod or an Allow that goes while the
//     history is being asked.
// The page side (a real mod calling it, the events arriving, chrome://extensions showing no warning) is tools/chromium-crescent-api-live-smoke.mjs.
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/values.h"
#include "crescent/history_source.h"
#include "crescent/mod_api_history_run.h"
#include "crescent/mod_api_methods.h"
#include "crescent/mod_api_permissions.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/themes.h"
#include "crescent/workspace_registry.h"
#include <native/core/config/history_match.h>
#include <native/core/config/mod_api_refusals.h>
#include <native/core/config/mod_permissions.h>
#include <native/core/config/mod_widgets.h>

namespace {

namespace config = crescent::config;
using crescent::ModApiBackend;
using crescent::ModApiResult;

int checks = 0;
int failures = 0;
void Require(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAIL: " << what << "\n";
  }
}

// Space ids are lower-case UUIDs.
constexpr char kWork[] = "11111111-1111-4111-8111-111111111111";
constexpr char kHome[] = "22222222-2222-4222-8222-222222222222";
constexpr char kDraft[] = "33333333-3333-4333-8333-333333333333";

base::DictValue Registry() {
  base::ListValue spaces;
  spaces.Append(base::DictValue().Set("id", kWork).Set("name", "Work").Set("icon", "briefcase"));
  spaces.Append(base::DictValue().Set("id", kHome).Set("name", "Home").Set("icon", "house"));
  spaces.Append(base::DictValue().Set("id", kDraft).Set("name", "Being made").Set("icon", "star").Set(crescent::kSpaceDraftKey, true));
  return base::DictValue().Set("version", 1).Set("spaces", std::move(spaces));
}

crescent::ThemeTokens SomeTokens() {
  crescent::ThemeTokens tokens;
  tokens.dark = true;
  return tokens;
}

// The browser's answers, counted: a refused call must not reach any of them.
class FakeBackend : public ModApiBackend {
 public:
  FakeBackend();
  ~FakeBackend() override;

  base::DictValue ThemeGet() override {
    ++asked;
    return crescent::ThemeVariablesDict(SomeTokens());
  }
  base::ListValue SpacesList() override {
    ++asked;
    return crescent::SpacesListValue(Registry(), "Default");
  }
  ActiveSpaceAnswer SpacesGetActive(int window_id) override {
    ++asked;
    last_window = window_id;
    ActiveSpaceAnswer answer;
    const int meant = window_id == crescent::kModApiWindowIdCurrent ? current_window : window_id;
    answer.window_id = meant;
    if (meant == 7) {
      answer.kind = ActiveSpaceAnswer::Kind::kSpace;
      answer.space = kHome;
    } else if (meant == 8) {
      answer.kind = ActiveSpaceAnswer::Kind::kNoSpaces;
    } else if (meant == 5 || meant == 9) {
      answer.kind = ActiveSpaceAnswer::Kind::kSpace;
      answer.space = kWork;
      if (draft) {  // a Create a Space panel is open in the window: `space` is where it came from
        answer.draft = true;
        answer.space = draft_from;
        if (draft_from.empty()) answer.kind = ActiveSpaceAnswer::Kind::kNoSpaces;
      }
    } else {
      answer.window_id = -1;
    }
    return answer;
  }
  bool PagesReady() override { return pages_ready; }
  base::ListValue PagesList() override {
    ++asked;
    return base::ListValue().Append(base::DictValue().Set("name", "morning"));
  }
  std::string PagesSetSection(const std::string& page, const std::string& section, const base::DictValue& data) override {
    ++asked;
    last_set = page + "/" + section + " " + std::to_string(data.size());
    return page == "morning" ? std::string() : "NOT_AVAILABLE: no";
  }

  // Three listed windows, 5 (the most recently used, in Work), 7 (in Home) and 9 (with nothing to list): nothing else is a tab or a window to the pure part, whatever else is open.
  std::vector<crescent::ModTab> Tabs() override {
    ++asked;
    const auto tab = [](int tab_id, int window_id, const char* space, const char* id) {
      crescent::ModTab found;
      found.tab_id = tab_id;
      found.window_id = window_id;
      found.space = space;
      found.id = id;
      found.url = "https://example.test/" + std::string(id);
      found.committed_url = found.url;
      found.saved_url = found.url;
      return found;
    };
    std::vector<crescent::ModTab> tabs = {tab(1, 5, kWork, "a1"), tab(2, 5, "", "f1"), tab(3, 5, kWork, "p1"), tab(4, 7, kHome, "a4"),
                                          tab(5, 7, kDraft, "a5"), tab(6, 5, kWork, "s6"), tab(7, 5, kWork, "g7"), tab(8, 5, "", "n8")};
    tabs[1].pinned = tabs[1].favorite = true;
    tabs[2].pinned = true;
    tabs[2].folder = "fw";
    tabs[5].split = "split";
    tabs[6].grouped = true;
    tabs[0].url = first_url;
    tabs[0].committed_url = first_committed;
    tabs[0].saved_url = first_saved;
    return tabs;
  }
  std::vector<crescent::ModPin> Pins() override {
    ++asked;
    ++pins_read;
    const auto pin = [](const char* id, const char* space, const char* title, const char* name) {
      crescent::ModPin found;
      found.id = id;
      found.space = space;
      found.url = "https://example.test/" + std::string(id);
      found.title = title;
      found.name = name;
      return found;
    };
    std::vector<crescent::ModPin> pins = {pin("p1", kWork, "Page", ""), pin("p2", kHome, "Page two", "Mine"), pin("f1", "", "Favorite", "")};
    pins[0].folder = "fw";
    pins[2].favorite = true;
    return pins;
  }
  std::vector<crescent::ModFolder> Folders() override {
    ++asked;
    const auto folder = [](const char* id, const char* name, const char* space, const char* parent) {
      crescent::ModFolder found;
      found.id = id;
      found.name = name;
      found.space = space;
      found.parent = parent;
      return found;
    };
    std::vector<crescent::ModFolder> folders = {folder("fw", "Reading", kWork, ""), folder("fl", "A feed's title", kWork, "fw"), folder("fh", "Recipes", kHome, ""),
                                                folder("fd", "Unsaved", kDraft, "")};
    folders[1].name_from_page = true;
    return folders;
  }
  bool MayOpen(const std::string& url) override {
    ++asked;
    return url.find("refused-by-the-browser") == std::string::npos;
  }
  bool MayAct() override {
    ++asked;
    return limit.Allows("mod", now_ms);
  }
  void Acted() override {
    ++asked;
    limit.Count("mod", now_ms);
  }
  bool Busy() override {
    ++asked;
    return busy;
  }
  int OpenTab(const std::string& url, const std::string& space, bool active) override {
    ++asked;
    done.push_back("open " + url + " " + space + (active ? " active" : " behind"));
    return open_fails ? -1 : 100;
  }
  std::string PinTab(int tab_id, const std::string& space, const std::string& folder) override {
    ++asked;
    if (pin_fails) return std::string();
    done.push_back("pin " + std::to_string(tab_id) + " " + space + " " + folder);
    return "a" + std::to_string(tab_id);
  }
  bool SwitchSpace(int window_id, const std::string& space) override {
    ++asked;
    done.push_back("switch " + std::to_string(window_id) + " " + space);
    return !switch_fails;
  }

  // The real source over a mod that declares one widget, so that what a refusal keeps out of the sidebar is seen.
  std::string WidgetsSet(const std::string& widget_id, config::ModWidgetContent content) override {
    ++asked;
    config::ModWidgetOwner owner;
    owner.extension_id = "extension";
    owner.mod_id = "alex.pomodoro";
    owner.mod_name = "Pomodoro";
    config::ModWidgetEntry declared;
    declared.id = "main";
    declared.title = "Pomodoro";
    owner.declared = {declared};
    bool changed = false;
    return widgets.Set(owner, widget_id, std::move(content), now_ms, &changed);
  }

  std::string WidgetsRefused() override {
    ++asked;
    return widgets.Count("extension", now_ms);
  }

  config::ModWidgetSource widgets;
  int asked = 0;
  int last_window = 0;
  std::string last_set;
  bool pages_ready = true;
  std::string first_url = "https://example.test/a1";
  std::string first_committed = "https://example.test/a1";
  std::string first_saved = "https://example.test/a1";
  int current_window = 5;
  int pins_read = 0;
  bool draft = false;
  std::string draft_from = kWork;
  bool pin_fails = false;
  config::ModActionLimit limit;
  int64_t now_ms = 0;
  bool busy = false;
  bool open_fails = false;
  bool switch_fails = false;
  std::vector<std::string> done;  // what was changed
};

FakeBackend::FakeBackend() = default;
FakeBackend::~FakeBackend() = default;

struct Case {
  Case(std::string test_name, config::ModApiCaller test_caller, bool free_ok, bool spaces_ok, std::string prefix);
  Case(const Case&);
  Case& operator=(const Case&);
  ~Case();
  std::string name;
  config::ModApiCaller caller;
  bool allowed_free;           // theme.get
  bool allowed_spaces;         // spaces.list, spaces.getActive, spaces.onChanged, spaces.onActiveChanged
  std::string refusal_prefix;  // what a refusal starts with
};

Case::Case(std::string test_name, config::ModApiCaller test_caller, bool free_ok, bool spaces_ok, std::string prefix)
    : name(std::move(test_name)), caller(std::move(test_caller)), allowed_free(free_ok), allowed_spaces(spaces_ok), refusal_prefix(std::move(prefix)) {}
Case::Case(const Case&) = default;
Case& Case::operator=(const Case&) = default;
Case::~Case() = default;

config::ModApiCaller Mod(bool on, bool manifest_ok, bool regular, std::vector<std::string> permissions) {
  crescent::ModCallerFacts facts;
  facts.has_extension = true;
  facts.installed_by_engine = true;
  facts.live_record = on;
  facts.manifest_valid = manifest_ok;
  facts.regular_profile = regular;
  facts.permissions = std::move(permissions);
  return crescent::ClassifyCaller(facts);
}

std::vector<Case> Cases() {
  std::vector<Case> cases;
  {
    crescent::ModCallerFacts facts;  // a page that is not an extension's
    cases.emplace_back("a web page", crescent::ClassifyCaller(facts), false, false, "NOT_AVAILABLE: ");
  }
  {
    crescent::ModCallerFacts facts;  // an unpacked extension loaded by hand: it even has a crescent key that reads as a mod's, and holds the permission
    facts.has_extension = true;
    facts.manifest_valid = true;
    facts.permissions = {"spaces.read"};
    cases.emplace_back("an extension loaded by hand", crescent::ClassifyCaller(facts), false, false, "NOT_AVAILABLE: ");
  }
  cases.emplace_back("a mod that is off", Mod(false, true, true, {"spaces.read"}), false, false, "NOT_AVAILABLE: ");
  cases.emplace_back("a mod in a Private window", Mod(true, true, false, {"spaces.read"}), false, false, "NOT_AVAILABLE: ");
  cases.emplace_back("a mod whose manifest did not read", Mod(true, false, true, {"spaces.read"}), false, false, "NOT_AVAILABLE: ");
  cases.emplace_back("a mod that is on, without the permission", Mod(true, true, true, {"tabs.read"}), true, false, "PERMISSION(spaces.read): ");
  cases.emplace_back("a mod that is on, with no permission at all", Mod(true, true, true, {}), true, false, "PERMISSION(spaces.read): ");
  cases.emplace_back("a mod that is on, with the permission", Mod(true, true, true, {"spaces.read"}), true, true, "");
  {
    crescent::ModCallerFacts facts;  // the SuperBoost component, as the adapter reports it: a boost's permissions, judged as a mod's are
    facts.has_extension = true;
    facts.is_super_boost = true;
    facts.boost_verified = true;
    facts.permissions = {"spaces.read"};
    cases.emplace_back("the SuperBoost component with spaces.read", crescent::ClassifyCaller(facts), true, true, "");
    facts.permissions = {};
    cases.emplace_back("the SuperBoost component with none", crescent::ClassifyCaller(facts), true, false, "PERMISSION(spaces.read): ");
    facts.regular_profile = false;
    facts.permissions = {"spaces.read"};
    cases.emplace_back("the SuperBoost component in a Private window", crescent::ClassifyCaller(facts), false, false, "NOT_AVAILABLE: ");
    facts.regular_profile = true;
    facts.boost_verified = false;  // the component's id and no boost behind the call: nothing is allowed, theme.get included
    facts.permissions = {};
    cases.emplace_back("the SuperBoost component with no boost identified", crescent::ClassifyCaller(facts), false, false, "NOT_AVAILABLE: ");
    facts.permissions = {"spaces.read"};
    cases.emplace_back("the SuperBoost component with no boost identified, holding spaces.read", crescent::ClassifyCaller(facts), false, false, "NOT_AVAILABLE: ");
  }
  return cases;
}

void Classification() {
  {
    crescent::ModCallerFacts facts;
    const config::ModApiCaller caller = crescent::ClassifyCaller(facts);
    Require(caller.kind == config::ModCallerKind::kNoExtension, "no extension: kNoExtension");
  }
  {
    crescent::ModCallerFacts facts;
    facts.has_extension = true;
    Require(crescent::ClassifyCaller(facts).kind == config::ModCallerKind::kOther, "an extension the engine did not install: kOther");
    facts.live_record = true;  // a record with no install is nothing
    facts.manifest_valid = true;
    facts.permissions = {"spaces.read"};
    const config::ModApiCaller caller = crescent::ClassifyCaller(facts);
    Require(caller.kind == config::ModCallerKind::kOther && caller.permissions.empty() && !caller.mod_is_on, "kOther holds no permission however its manifest reads");
  }
  {
    crescent::ModCallerFacts facts;
    facts.has_extension = true;
    facts.installed_by_engine = true;
    config::ModApiCaller caller = crescent::ClassifyCaller(facts);
    Require(caller.kind == config::ModCallerKind::kMod && !caller.mod_is_on && !caller.manifest_ok, "installed by the engine, no record: a mod that is off");
    facts.live_record = true;
    caller = crescent::ClassifyCaller(facts);
    Require(caller.kind == config::ModCallerKind::kMod && caller.mod_is_on && !caller.manifest_ok, "a record: on; the manifest not read: not ok");
    facts.manifest_valid = true;
    facts.permissions = {"spaces.read", "tabs.read"};
    facts.regular_profile = false;
    caller = crescent::ClassifyCaller(facts);
    Require(caller.manifest_ok && !caller.regular_profile && caller.permissions.size() == 2, "the profile kind and the permissions come through");
  }
  {
    crescent::ModCallerFacts facts;
    facts.has_extension = true;
    facts.is_super_boost = true;
    facts.installed_by_engine = true;
    Require(crescent::ClassifyCaller(facts).kind == config::ModCallerKind::kSuperBoost, "the SuperBoost component is that before anything else");
    Require(!crescent::ClassifyCaller(facts).boost_verified, "the component is no boost until a boost is identified");
    facts.boost_verified = true;
    Require(crescent::ClassifyCaller(facts).boost_verified, "an identified boost comes through");
  }
  Require(!crescent::IsSuperBoostExtensionId(""), "no id is not the SuperBoost component's");
  Require(crescent::IsSuperBoostExtensionIdOf("abcdefghijklmnopabcdefghijklmnop", "abcdefghijklmnopabcdefghijklmnop"), "the component's id is the component's");
  Require(!crescent::IsSuperBoostExtensionIdOf("abcdefghijklmnopabcdefghijklmnop", "ponmlkjihgfedcbaponmlkjihgfedcba") && !crescent::IsSuperBoostExtensionIdOf("", "") &&
              !crescent::IsSuperBoostExtensionIdOf("abcdefghijklmnopabcdefghijklmnop", ""),
          "another id, and no id at all, are not the component's");
  Require(!crescent::IsSuperBoostExtensionId("abcdefghijklmnopabcdefghijklmnop"), "another id is not the SuperBoost component's");
  Require(crescent::IsSuperBoostExtensionId("pghoofgodmipoaapiibacekpmjmcicgg"), "the SuperBoost component's id is its own");
  Require(crescent::ModApiMethodOfEvent(crescent::kModApiThemeChangedEvent) == "theme.onChanged", "the theme event's method");
  Require(crescent::ModApiMethodOfEvent(crescent::kModApiSpacesChangedEvent) == "spaces.onChanged", "the Spaces event's method");
  Require(crescent::ModApiMethodOfEvent(crescent::kModApiSpacesActiveChangedEvent) == "spaces.onActiveChanged", "the active-Space event's method");
  Require(crescent::ModApiMethodOfEvent("theme.onChanged").empty() && crescent::ModApiMethodOfEvent("other.onChanged").empty(), "a name that is not under crescent. has no method");
}

void EveryMethodAsEveryCaller() {
  const base::ListValue none;
  for (const Case& test : Cases()) {
    // theme.get: needs no permission.
    {
      FakeBackend backend;
      ModApiResult result = crescent::RunModApi("theme.get", none, test.caller, &backend);
      Require(result.ok == test.allowed_free, "theme.get as " + test.name);
      if (test.allowed_free) {
        Require(backend.asked == 1 && result.values.size() == 1 && result.values[0].is_dict(), "theme.get answers one object, as " + test.name);
        Require(result.values.size() == 1 && result.values[0].GetDict() == crescent::ThemeVariablesDict(SomeTokens()), "theme.get is the look Crescent's pages draw, as " + test.name);
      } else {
        Require(backend.asked == 0, "theme.get is not asked of the browser when refused, as " + test.name);
        Require(result.error.rfind(test.refusal_prefix, 0) == 0 && result.values.empty(), "theme.get's refusal says " + test.refusal_prefix + " as " + test.name);
      }
    }
    // spaces.list and spaces.getActive: spaces.read.
    {
      FakeBackend backend;
      ModApiResult result = crescent::RunModApi("spaces.list", none, test.caller, &backend);
      Require(result.ok == test.allowed_spaces, "spaces.list as " + test.name);
      if (test.allowed_spaces) {
        Require(backend.asked == 1 && result.values.size() == 1 && result.values[0].is_list(), "spaces.list answers one list, as " + test.name);
      } else {
        Require(backend.asked == 0, "spaces.list is not asked of the browser when refused, as " + test.name);
        const std::string expected = test.allowed_free ? "PERMISSION(spaces.read): " : test.refusal_prefix;
        Require(result.error.rfind(expected, 0) == 0, "spaces.list's refusal says " + expected + " as " + test.name);
        if (test.allowed_free) Require(result.error.find("\"spaces.read\"") != std::string::npos, "the refusal names the permission in words too, as " + test.name);
        if (test.refusal_prefix == "NOT_AVAILABLE: " && test.name == "an extension loaded by hand") {
          Require(result.error == std::string("NOT_AVAILABLE: ") + config::kNotAModSentence, "a hand-loaded extension is told to add itself as a mod");
        }
      }
    }
    {
      FakeBackend backend;
      base::ListValue args;
      args.Append(7);
      ModApiResult result = crescent::RunModApi("spaces.getActive", args, test.caller, &backend);
      Require(result.ok == test.allowed_spaces, "spaces.getActive as " + test.name);
      if (test.allowed_spaces) {
        Require(backend.asked == 1 && backend.last_window == 7 && result.values.size() == 1 && result.values[0].is_string() && result.values[0].GetString() == kHome,
                "spaces.getActive gives the window's Space, as " + test.name);
      } else {
        Require(backend.asked == 0, "spaces.getActive is not asked of the browser when refused, as " + test.name);
      }
    }
    // The events' methods are judged by the same rule; they are not methods, so they are never run.
    {
      FakeBackend backend;
      ModApiResult result = crescent::RunModApi("spaces.onChanged", none, test.caller, &backend);
      Require(!result.ok && backend.asked == 0, "an event is not a method, as " + test.name);
    }
  }
}

// pages.list and pages.setSection: the `pages` permission and no other.
void PagesMethods() {
  base::ListValue args;
  args.Append("morning");
  args.Append("sent");
  args.Append(base::DictValue().Set("v", 1));
  {
    FakeBackend backend;
    const ModApiResult listed = crescent::RunModApi("pages.list", base::ListValue(), Mod(true, true, true, {"pages"}), &backend);
    Require(listed.ok && listed.values.size() == 1 && listed.values[0].is_list(), "pages.list answers one list");
    const ModApiResult set = crescent::RunModApi("pages.setSection", args, Mod(true, true, true, {"pages"}), &backend);
    Require(set.ok && set.values.empty() && backend.last_set == "morning/sent 1", "pages.setSection hands over the page, the section and the data");
    base::ListValue other = args.Clone();
    other[0] = base::Value("nothing");
    Require(crescent::RunModApi("pages.setSection", other, Mod(true, true, true, {"pages"}), &backend).error == "NOT_AVAILABLE: no", "a refusal of the service is the call's error");
    other[2] = base::Value("text");
    Require(crescent::RunModApi("pages.setSection", other, Mod(true, true, true, {"pages"}), &backend).error.rfind("BAD_ARGUMENTS: ", 0) == 0, "data is an object");
    backend.pages_ready = false;
    backend.asked = 0;
    Require(crescent::RunModApi("pages.list", base::ListValue(), Mod(true, true, true, {"pages"}), &backend).error.rfind("BUSY: ", 0) == 0 &&
                crescent::RunModApi("pages.setSection", args, Mod(true, true, true, {"pages"}), &backend).error.rfind("BUSY: ", 0) == 0 && backend.asked == 0,
            "before pages/ is read a call is refused and nothing is held");
  }
  for (const config::ModApiCaller& caller : {Mod(true, true, true, {"spaces.read"}), Mod(false, true, true, {"pages"}), Mod(true, true, false, {"pages"})}) {
    FakeBackend backend;
    Require(!crescent::RunModApi("pages.list", base::ListValue(), caller, &backend).ok && !crescent::RunModApi("pages.setSection", args, caller, &backend).ok && backend.asked == 0,
            "without the permission, off or in a Private window nothing of pages is asked");
  }
  Require(crescent::ModApiMethodOfEvent(crescent::kModApiPagesShownEvent) == "pages.onShown", "the pages event's method");
}

void Arguments() {
  const config::ModApiCaller allowed = Mod(true, true, true, {"spaces.read"});
  FakeBackend backend;
  {
    ModApiResult result = crescent::RunModApi("spaces.getActive", base::ListValue(), allowed, &backend);
    Require(result.ok && backend.last_window == crescent::kModApiWindowIdCurrent && result.values.size() == 1 && result.values[0].GetString() == kWork,
            "no windowId is the current window");
  }
  {
    base::ListValue args;
    args.Append(base::Value());
    Require(crescent::RunModApi("spaces.getActive", args, allowed, &backend).ok && backend.last_window == crescent::kModApiWindowIdCurrent, "a null windowId is the current window");
  }
  {
    base::ListValue args;
    args.Append(8);
    ModApiResult result = crescent::RunModApi("spaces.getActive", args, allowed, &backend);
    Require(result.ok && result.values.empty(), "a window with no Spaces gives no value, not an error");
  }
  {
    base::ListValue args;
    args.Append(99);
    ModApiResult result = crescent::RunModApi("spaces.getActive", args, allowed, &backend);
    Require(!result.ok && result.error.rfind("NOT_AVAILABLE: ", 0) == 0, "a window that is not there is an error");
  }
  {
    base::ListValue args;
    args.Append("7");
    ModApiResult result = crescent::RunModApi("spaces.getActive", args, allowed, &backend);
    Require(!result.ok && result.error.rfind("BAD_ARGUMENTS: ", 0) == 0, "a windowId that is not a number is refused");
    base::ListValue two;
    two.Append(1);
    two.Append(2);
    Require(crescent::RunModApi("spaces.getActive", two, allowed, &backend).error.rfind("BAD_ARGUMENTS: ", 0) == 0, "two arguments are refused");
    base::ListValue one;
    one.Append(1);
    Require(crescent::RunModApi("spaces.list", one, allowed, &backend).error.rfind("BAD_ARGUMENTS: ", 0) == 0, "spaces.list takes none");
    Require(crescent::RunModApi("theme.get", one, allowed, &backend).error.rfind("BAD_ARGUMENTS: ", 0) == 0, "theme.get takes none");
  }
  {
    // A name of a later version, or of another API, is refused even for a caller that holds every permission.
    const config::ModApiCaller all = Mod(true, true, true, {"spaces.read", "tabs.read", "pins.read", "folders.read", "tabs.open", "pins.write", "spaces.switch"});
    for (const char* method : {"tabs.close", "pins.remove", "folders.add", "nothing.at.all", ""}) {
      FakeBackend fresh;
      ModApiResult result = crescent::RunModApi(method, base::ListValue(), all, &fresh);
      Require(!result.ok && fresh.asked == 0 && result.error.rfind("NOT_AVAILABLE: ", 0) == 0, std::string("not a method of this version: ") + method);
    }
  }
}

base::ListValue ListOf(const ModApiResult& result) {
  return result.values.size() == 1 && result.values[0].is_list() ? result.values[0].GetList().Clone() : base::ListValue();
}

void SpacesAndIds() {
  const base::DictValue registry = Registry();
  const base::ListValue spaces = crescent::SpacesListValue(registry, "Default");
  Require(spaces.size() == 2, "the draft Space is not listed");
  std::vector<std::string> ids;
  for (const base::Value& value : spaces) {
    const base::DictValue& space = value.GetDict();
    const std::string* id = space.FindString("id");
    Require(id != nullptr, "every Space has an id");
    if (!id) continue;
    ids.push_back(*id);
    Require(crescent::HasRealSpaceID(registry, *id), "the id is a real Space of the registry: " + *id);
    Require(crescent::ResolveSpaceID(registry, *id) == *id, "the id resolves to itself: " + *id);
    Require(space.FindString("name") && space.FindString("icon") && space.FindString("profile") && *space.FindString("profile") == "Default" && space.size() == 4, "a Space is {id, name, icon, profile}");
  }
  Require(ids == std::vector<std::string>({kWork, kHome}), "the order is the registry's");
  Require(*spaces[0].GetDict().FindString("name") == "Work" && *spaces[1].GetDict().FindString("icon") == "house", "names and icons are the registry's");
  Require(!crescent::HasRealSpaceID(registry, kDraft), "the draft Space is not a real one, as the sidebar reads it");
  Require(crescent::SpacesListValue(base::DictValue(), "Default").empty(), "no registry, no Spaces");
  Require(crescent::SpacesListValue(base::DictValue().Set("version", 2), "Default").empty(), "a registry that is not valid, no Spaces");
  Require(crescent::SpacesListValue(base::DictValue().Set("version", 1).Set("spaces", base::ListValue()), "Default").empty(), "a registry with no Space is not valid, no Spaces");
  // The answers through the method are the same list.
  FakeBackend backend;
  const ModApiResult result = crescent::RunModApi("spaces.list", base::ListValue(), Mod(true, true, true, {"spaces.read"}), &backend);
  Require(ListOf(result) == spaces, "spaces.list gives what SpacesListValue says");
  const base::DictValue changed = crescent::SpacesActiveChangedValue(7, kHome);
  Require(changed.FindInt("windowId") == 7 && *changed.FindString("spaceId") == kHome && changed.size() == 2, "onActiveChanged carries {windowId, spaceId}");
}

// ---- tabs, pins, folders and switching Space (PR 16) ----

base::ListValue One(base::Value value) {
  base::ListValue args;
  args.Append(std::move(value));
  return args;
}
base::ListValue Object(base::DictValue value) { return One(base::Value(std::move(value))); }
bool Starts(const ModApiResult& result, std::string_view prefix) { return !result.ok && result.error.rfind(prefix, 0) == 0; }

config::ModApiCaller Holding(std::vector<std::string> permissions) { return Mod(true, true, true, std::move(permissions)); }
config::ModApiCaller Everything() { return Holding({"spaces.read", "tabs.read", "pins.read", "folders.read", "tabs.open", "pins.write", "spaces.switch"}); }

struct Method {
  Method(const char* method_name, const char* needs, base::ListValue valid_args);
  Method(Method&&);
  Method& operator=(Method&&);
  ~Method();
  const char* name;
  const char* permission;
  base::ListValue args;  // good ones
};
Method::Method(const char* method_name, const char* needs, base::ListValue valid_args) : name(method_name), permission(needs), args(std::move(valid_args)) {}
Method::Method(Method&&) = default;
Method& Method::operator=(Method&&) = default;
Method::~Method() = default;

std::vector<Method> NewMethods() {
  std::vector<Method> methods;
  methods.emplace_back("tabs.list", "tabs.read", base::ListValue());
  methods.emplace_back("tabs.getSpace", "tabs.read", One(base::Value(1)));
  methods.emplace_back("pins.list", "pins.read", base::ListValue());
  methods.emplace_back("folders.list", "folders.read", base::ListValue());
  methods.emplace_back("tabs.open", "tabs.open", Object(base::DictValue().Set("url", "https://example.test/new")));
  methods.emplace_back("pins.add", "pins.write", Object(base::DictValue().Set("tabId", 1)));
  methods.emplace_back("spaces.switch", "spaces.switch", One(base::Value(kHome)));
  return methods;
}

void EachNewMethodAndItsPermission() {
  const std::vector<std::string> every = {"spaces.read", "tabs.read", "pins.read", "folders.read", "tabs.open", "pins.write", "spaces.switch"};
  for (const Method& method : NewMethods()) {
    const std::string name = method.name;
    {
      FakeBackend backend;
      Require(crescent::RunModApi(name, method.args, Holding({method.permission}), &backend).ok && backend.asked > 0, name + " with its permission alone");
    }
    {
      std::vector<std::string> others = every;
      std::erase(others, std::string(method.permission));
      FakeBackend backend;
      const ModApiResult result = crescent::RunModApi(name, method.args, Holding(others), &backend);
      Require(Starts(result, "PERMISSION(" + std::string(method.permission) + "): ") && backend.asked == 0 && result.values.empty(), name + " with every permission but its own");
    }
    for (const config::ModApiCaller& caller : {Mod(false, true, true, every), Mod(true, true, false, every), Mod(true, false, true, every), config::ModApiCaller()}) {
      FakeBackend backend;
      const ModApiResult result = crescent::RunModApi(name, method.args, caller, &backend);
      Require(Starts(result, "NOT_AVAILABLE: ") && backend.asked == 0, name + " is nothing to a caller that may not use the API");
    }
  }
}

std::vector<std::string> Each(const ModApiResult& result, const char* key) {
  std::vector<std::string> found;
  for (const base::Value& value : ListOf(result)) {
    const base::Value* field = value.GetDict().Find(key);
    found.push_back(!field ? "?" : field->is_string() ? field->GetString() : field->is_int() ? std::to_string(field->GetInt()) : field->GetBool() ? "yes" : "no");
  }
  return found;
}

void Reading() {
  using Strings = std::vector<std::string>;
  const config::ModApiCaller all = Everything();
  FakeBackend backend;
  const auto run = [&](const char* method, const base::ListValue& args) { return crescent::RunModApi(method, args, all, &backend); };

  ModApiResult tabs = run("tabs.list", base::ListValue());
  Require(Each(tabs, "tabId") == Strings({"1", "2", "3", "4", "5", "6", "7", "8"}), "tabs.list: every listed window's tabs, in the backend's order");
  Require(!ListOf(tabs).empty() && ListOf(tabs)[0].GetDict().size() == 6, "a tab is {tabId, windowId, spaceId, pinned, folderId, split}: no address, no title");
  Require(Each(tabs, "spaceId") == Strings({kWork, "", kWork, kHome, "", kWork, kWork, ""}), "a Favorite and a draft's tab are in no Space a mod is told of");
  Require(Each(tabs, "pinned") == Strings({"no", "yes", "yes", "no", "no", "no", "no", "no"}), "pinned");
  Require(Each(tabs, "folderId")[2] == "fw" && Each(tabs, "split")[5] == "split", "folder and split");
  Require(Each(run("tabs.list", Object(base::DictValue().Set("space", kHome))), "tabId") == Strings({"2", "4"}), "a Space's tabs, and the Favorites");
  Require(Each(run("tabs.list", Object(base::DictValue().Set("windowId", 7))), "tabId") == Strings({"4", "5"}), "a window's tabs");
  Require(Each(run("tabs.list", Object(base::DictValue().Set("windowId", crescent::kModApiWindowIdCurrent))), "tabId") == Strings({"1", "2", "3", "6", "7", "8"}), "the current window is the most recently used");
  Require(run("tabs.list", One(base::Value())).ok, "a null query is none");
  Require(Starts(run("tabs.list", Object(base::DictValue().Set("windowId", 99))), "NOT_AVAILABLE: there is no such window"), "a window that is not listed");
  Require(Each(run("tabs.list", Object(base::DictValue().Set("windowId", 9))), "tabId").empty(), "a window with nothing to list gives an empty list");
  backend.current_window = 9;
  const ModApiResult empty = run("tabs.list", Object(base::DictValue().Set("windowId", crescent::kModApiWindowIdCurrent)));
  Require(empty.ok && ListOf(empty).empty(), "also when it is the current window: never another window's tabs");
  backend.current_window = 5;
  Require(Starts(run("tabs.list", Object(base::DictValue().Set("space", kDraft))), "NOT_AVAILABLE: there is no such Space"), "a draft is no Space");

  ModApiResult space = run("tabs.getSpace", One(base::Value(4)));
  Require(space.ok && space.values.size() == 1 && space.values[0].GetString() == kHome, "tabs.getSpace");
  Require(run("tabs.getSpace", One(base::Value(2))).ok && run("tabs.getSpace", One(base::Value(2))).values.empty(), "a Favorite is in no Space: no value");
  Require(run("tabs.getSpace", One(base::Value(5))).values.empty(), "a draft is not named");
  // A Private window's tab, another Profile's and one that never was are not in the backend's tabs, and are told apart by nothing.
  Require(Starts(run("tabs.getSpace", One(base::Value(4242))), "NOT_AVAILABLE: there is no such tab"), "a tab that is not listed");

  const ModApiResult pins = run("pins.list", base::ListValue());
  Require(Each(pins, "id") == Strings({"f1", "p1", "p2"}), "pins.list: Favorites first");
  Require(Each(pins, "title") == Strings({"Favorite", "Page", "Mine"}), "the person's name for a pin, else the page's title");
  Require(Each(pins, "spaceId") == Strings({"", kWork, kHome}) && Each(pins, "folderId") == Strings({"", "fw", ""}) && Each(pins, "favorite") == Strings({"yes", "no", "no"}), "a pin's place");
  Require(!ListOf(pins).empty() && ListOf(pins)[0].GetDict().size() == 6, "a pin is {id, title, url, spaceId, folderId, favorite}");
  Require(Each(run("pins.list", Object(base::DictValue().Set("space", kHome))), "id") == Strings({"f1", "p2"}), "a Space's pins, and the Favorites");

  const int pins_before = backend.pins_read;
  const ModApiResult folders = run("folders.list", base::ListValue());
  Require(backend.pins_read == pins_before, "folders.list reads no pin");
  Require(Each(folders, "id") == Strings({"fw", "fl", "fh"}), "folders.list leaves out a draft's");
  Require(Each(folders, "name") == Strings({"Reading", "Live Folder", "Recipes"}), "a name that is a page's text is not told");
  Require(Each(folders, "parentId") == Strings({"", "fw", ""}), "parents");
  Require(Each(run("folders.list", Object(base::DictValue().Set("space", kHome))), "id") == Strings({"fh"}), "a Space's folders");
  Require(backend.done.empty(), "reading changes nothing");

  for (const char* method : {"tabs.list", "pins.list", "folders.list"}) {
    Require(Starts(run(method, One(base::Value(5))), "BAD_ARGUMENTS: "), std::string(method) + " takes an object");
    Require(Starts(run(method, Object(base::DictValue().Set("url", "x"))), "BAD_ARGUMENTS: "), std::string(method) + " takes no other key");
    Require(Starts(run(method, Object(base::DictValue().Set("space", 1))), "BAD_ARGUMENTS: "), std::string(method) + " takes a Space's id as text");
  }
  Require(Starts(run("tabs.getSpace", One(base::Value("1"))), "BAD_ARGUMENTS: "), "tabs.getSpace takes a number");
}

void Opening() {
  const config::ModApiCaller opener = Holding({"tabs.open"});
  const auto open = [&](FakeBackend& backend, base::DictValue details, const config::ModApiCaller& caller) {
    return crescent::RunModApi("tabs.open", Object(std::move(details)), caller, &backend);
  };
  for (const char* url : {"javascript:alert(1)", "JavaScript:alert(1)", "file:///etc/hosts", "data:text/html,x", "chrome://settings", "chrome-extension://abcdefghijklmnopabcdefghijklmnop/a.html",
                          "crescent://library", "about:blank", "ftp://example.test/", "//example.test/", "example.test", "", "http://", "https://exa mple.test/", " https://example.test/",
                          "https://example.test/\n", "view-source:https://example.test/", "blob:https://example.test/1", "filesystem:https://example.test/a"}) {
    FakeBackend backend;
    const ModApiResult result = open(backend, base::DictValue().Set("url", url), opener);
    Require(Starts(result, "BAD_ARGUMENTS: ") && backend.asked == 0 && backend.done.empty(), std::string("tabs.open refuses ") + url);
    Require(std::string_view(url).size() < 8 || result.error.find(url) == std::string::npos, "and does not repeat it");
  }
  for (const char* url : {"http://example.test/", "https://example.test:8443/a?b=c#d", "HTTPS://example.test/"}) {
    FakeBackend backend;
    const ModApiResult result = open(backend, base::DictValue().Set("url", url), opener);
    Require(result.ok && result.values.size() == 1 && result.values[0].GetInt() == 100, std::string("tabs.open opens ") + url + " and gives the tab's number");
    Require(backend.done == std::vector<std::string>({std::string("open ") + url + " " + kWork + " active"}), "in the window's Space, selected");
  }
  {
    FakeBackend backend;
    const ModApiResult result = open(backend, base::DictValue().Set("url", "https://example.test/refused-by-the-browser"), opener);
    Require(Starts(result, "BAD_ARGUMENTS: ") && backend.done.empty() && backend.asked == 1, "what the browser reads the address as is asked before anything else");
  }
  const std::string url = "https://example.test/";
  {
    FakeBackend backend;
    backend.draft = true;
    Require(open(backend, base::DictValue().Set("url", url), opener).ok && backend.done == std::vector<std::string>({"open " + url + " " + kWork + " behind"}),
            "with a Create a Space panel open the tab goes behind, to the Space the panel came from");
    Require(open(backend, base::DictValue().Set("url", url).Set("space", kHome), opener).ok && backend.done.back() == "open " + url + " " + kHome + " behind", "or to the one asked for");
    const size_t changed = backend.done.size();
    Require(Starts(open(backend, base::DictValue().Set("url", url).Set("active", true), opener), "BUSY: "), "and nothing is selected");
    Require(Starts(open(backend, base::DictValue().Set("url", url).Set("space", kHome).Set("active", true), Everything()), "BUSY: ") && backend.done.size() == changed, "with spaces.switch too");
    backend.draft_from = "";
    Require(Starts(open(backend, base::DictValue().Set("url", url), opener), "BUSY: ") && backend.done.size() == changed, "nowhere to put it when the Space before is not known");
  }
  {
    FakeBackend backend;
    Require(open(backend, base::DictValue().Set("url", url).Set("space", kHome), opener).ok && backend.done == std::vector<std::string>({"open " + url + " " + kHome + " behind"}),
            "a Space the window does not show: not selected, so the window stays where it is");
  }
  {
    FakeBackend backend;
    const ModApiResult result = open(backend, base::DictValue().Set("url", url).Set("space", kHome).Set("active", true), opener);
    Require(Starts(result, "PERMISSION(spaces.switch): ") && backend.done.empty(), "selecting it there would switch Space, which tabs.open does not allow");
  }
  {
    FakeBackend backend;
    Require(open(backend, base::DictValue().Set("url", url).Set("space", kHome).Set("active", true), Holding({"tabs.open", "spaces.switch"})).ok &&
                backend.done == std::vector<std::string>({"open " + url + " " + kHome + " active"}),
            "with spaces.switch too it is");
  }
  {
    FakeBackend backend;
    Require(open(backend, base::DictValue().Set("url", url).Set("space", kWork).Set("active", false), opener).ok && backend.done == std::vector<std::string>({"open " + url + " " + kWork + " behind"}),
            "active: false in the window's own Space");
  }
  {
    FakeBackend backend;
    Require(Starts(open(backend, base::DictValue().Set("url", url).Set("space", kDraft), opener), "NOT_AVAILABLE: there is no such Space") && backend.done.empty(), "not into a draft");
    backend.open_fails = true;
    Require(Starts(open(backend, base::DictValue().Set("url", url), opener), "NOT_AVAILABLE: "), "a load that did not start is an error");
  }
  {
    FakeBackend backend;
    Require(Starts(open(backend, base::DictValue(), opener), "BAD_ARGUMENTS: ") && Starts(open(backend, base::DictValue().Set("url", 1), opener), "BAD_ARGUMENTS: ") &&
                Starts(open(backend, base::DictValue().Set("url", url).Set("windowId", 7), opener), "BAD_ARGUMENTS: ") &&
                Starts(open(backend, base::DictValue().Set("url", url).Set("active", "yes"), opener), "BAD_ARGUMENTS: ") &&
                Starts(crescent::RunModApi("tabs.open", base::ListValue(), opener, &backend), "BAD_ARGUMENTS: ") && backend.asked == 0,
            "wrong arguments are refused before anything is asked");
  }
}

void Pinning() {
  const config::ModApiCaller writer = Holding({"pins.write"});
  const auto add = [&](FakeBackend& backend, base::DictValue details) { return crescent::RunModApi("pins.add", Object(std::move(details)), writer, &backend); };
  const auto gives = [](const ModApiResult& result, std::string_view id) { return result.ok && result.values.size() == 1 && result.values[0].GetString() == id; };
  const std::string cannot = "NOT_AVAILABLE: there is no tab that can be pinned under that number";
  {
    FakeBackend backend;
    Require(gives(add(backend, base::DictValue().Set("tabId", 1)), "a1") && backend.done == std::vector<std::string>({std::string("pin 1 ") + kWork + " "}), "pins.add pins the tab and gives the pin's id");
    Require(backend.pins_read == 0, "and reads no pin");
  }
  {
    FakeBackend backend;
    Require(gives(add(backend, base::DictValue().Set("tabId", 1).Set("folder", "fl")), "a1") && backend.done == std::vector<std::string>({std::string("pin 1 ") + kWork + " fl"}), "into a folder");
  }
  {
    // One sentence for all of them: not there, a Favorite, a pin, a split pane, a grouped tab, a tab in no Space, a folder that does not fit.
    FakeBackend backend;
    for (const int tab : {4242, 2, 3, 6, 7, 8}) Require(add(backend, base::DictValue().Set("tabId", tab)).error == cannot, "cannot be pinned: " + std::to_string(tab));
    for (const char* folder : {"fh", "nothing"}) Require(add(backend, base::DictValue().Set("tabId", 1).Set("folder", folder)).error == cannot, std::string("not into ") + folder);
    Require(add(backend, base::DictValue().Set("tabId", 3).Set("folder", "fw")).error == cannot, "a pin is not moved");
    Require(backend.done.empty(), "none of which changed anything");
    backend.pin_fails = true;
    Require(add(backend, base::DictValue().Set("tabId", 1)).error == cannot, "a move that did not happen is not answered as done");
  }
  {
    const std::string long_url = "https://example.test/" + std::string(70000, 'a');
    for (const std::string& url : {std::string("chrome://settings/"), std::string("file:///etc/hosts"), std::string("data:text/html,x"), std::string("javascript:1"),
                                   std::string("chrome-extension://abcdefghijklmnopabcdefghijklmnop/a.html"), std::string(), std::string("https://name:word@example.test/"),
                                   std::string("https://name@example.test"), long_url}) {
      FakeBackend shown;
      shown.first_url = url;
      Require(add(shown, base::DictValue().Set("tabId", 1)).error == cannot && shown.done.empty(), "not a tab showing " + url.substr(0, 60));
      FakeBackend saved;
      saved.first_saved = url;
      Require(add(saved, base::DictValue().Set("tabId", 1)).error == cannot && saved.done.empty(), "nor one that would save " + url.substr(0, 60));
    }
    FakeBackend backend;
    backend.first_committed = "file:///etc/hosts";
    Require(add(backend, base::DictValue().Set("tabId", 1)).error == cannot && backend.done.empty(), "nor one whose loaded page is something else than its address");
    backend.first_committed = "";
    Require(add(backend, base::DictValue().Set("tabId", 1)).ok, "a page not loaded yet is judged by its address");
    backend.first_url = backend.first_saved = "https://example.test/a@b?c=@";
    Require(add(backend, base::DictValue().Set("tabId", 1)).ok, "an @ after the host is no user name");
  }
  {
    FakeBackend backend;
    Require(Starts(add(backend, base::DictValue()), "BAD_ARGUMENTS: ") && Starts(add(backend, base::DictValue().Set("tabId", "1")), "BAD_ARGUMENTS: ") &&
                Starts(add(backend, base::DictValue().Set("tabId", 1).Set("url", "https://example.test/")), "BAD_ARGUMENTS: ") && backend.asked == 0,
            "wrong arguments are refused before anything is asked");
  }
}

void Switching() {
  const config::ModApiCaller switcher = Holding({"spaces.switch"});
  const auto run = [&](FakeBackend& backend, const base::ListValue& args) { return crescent::RunModApi("spaces.switch", args, switcher, &backend); };
  {
    FakeBackend backend;
    const ModApiResult result = run(backend, One(base::Value(kHome)));
    Require(result.ok && result.values.empty() && backend.done == std::vector<std::string>({std::string("switch 5 ") + kHome}), "spaces.switch, in the current window");
    base::ListValue args = One(base::Value(kWork));
    args.Append(7);
    Require(run(backend, args).ok && backend.done.back() == std::string("switch 7 ") + kWork, "in the window named");
    const size_t changed = backend.done.size();
    Require(run(backend, One(base::Value(kWork))).ok && backend.done.size() == changed, "a window that shows the Space already is left alone");
    backend.draft = true;
    Require(run(backend, One(base::Value(kWork))).ok && backend.done.size() == changed + 1, "but with a Create a Space panel open it shows another, and is switched");
  }
  {
    FakeBackend backend;
    Require(Starts(run(backend, One(base::Value(kDraft))), "NOT_AVAILABLE: there is no such Space"), "not to a draft");
    base::ListValue args = One(base::Value(kWork));
    args.Append(99);
    Require(Starts(run(backend, args), "NOT_AVAILABLE: there is no such window"), "not in a window that is not listed");
    Require(Starts(run(backend, base::ListValue()), "BAD_ARGUMENTS: ") && Starts(run(backend, One(base::Value(1))), "BAD_ARGUMENTS: ") && backend.done.empty(), "wrong arguments");
    backend.switch_fails = true;
    Require(Starts(run(backend, One(base::Value(kHome))), "NOT_AVAILABLE: "), "a window that cannot switch now is an error");
  }
}

// Each kind of change counts, by itself.
void EveryChangeCounts() {
  for (const Method& method : NewMethods()) {
    const std::string_view name = method.name;
    if (name != "tabs.open" && name != "pins.add" && name != "spaces.switch") continue;
    FakeBackend backend;
    for (size_t i = 0; i < config::kModActionsPerWindow; ++i) Require(crescent::RunModApi(name, method.args, Everything(), &backend).ok, std::string("within the limit: ") + method.name);
    Require(Starts(crescent::RunModApi(name, method.args, Everything(), &backend), "LIMIT: "), std::string("counted: ") + method.name);
  }
}

// The bound, the busy window, and that neither touches reading.
void Bounds() {
  const config::ModApiCaller all = Everything();
  FakeBackend backend;
  const auto switch_space = [&] { return crescent::RunModApi("spaces.switch", One(base::Value(kHome)), all, &backend); };
  // Calls that are refused or change nothing count for nothing.
  for (int i = 0; i < 30; ++i) {
    Require(crescent::RunModApi("spaces.switch", One(base::Value(kWork)), all, &backend).ok, "already there");
    Require(!crescent::RunModApi("spaces.switch", One(base::Value(kDraft)), all, &backend).ok, "no such Space");
    Require(!crescent::RunModApi("pins.add", Object(base::DictValue().Set("tabId", 6)), all, &backend).ok, "cannot be pinned");
    Require(!crescent::RunModApi("tabs.open", Object(base::DictValue().Set("url", "file:///a")), all, &backend).ok, "refused address");
    backend.open_fails = true;
    Require(!crescent::RunModApi("tabs.open", Object(base::DictValue().Set("url", "https://example.test/")), all, &backend).ok, "not loaded");
    backend.open_fails = false;
    backend.done.clear();
  }
  for (size_t i = 0; i < config::kModActionsPerWindow; ++i) Require(switch_space().ok, "a change within the limit");
  for (const Method& method : NewMethods()) {
    const std::string_view name = method.name;
    const bool acts = name == "tabs.open" || name == "pins.add" || name == "spaces.switch";
    const size_t changed = backend.done.size();
    const ModApiResult result = crescent::RunModApi(name, method.args, all, &backend);
    Require(acts ? Starts(result, "LIMIT: ") && backend.done.size() == changed : result.ok, std::string("over the limit: ") + method.name);
  }
  backend.now_ms = config::kModActionWindowMs;
  Require(switch_space().ok, "and again when the window of time has passed");
  backend.busy = true;
  for (const Method& method : NewMethods()) {
    const std::string_view name = method.name;
    const bool acts = name == "tabs.open" || name == "pins.add" || name == "spaces.switch";
    const size_t changed = backend.done.size();
    const ModApiResult result = crescent::RunModApi(name, method.args, all, &backend);
    Require(acts ? Starts(result, "BUSY: ") && backend.done.size() == changed : result.ok, std::string("while a window asks for a split's page: ") + method.name);
  }
}

// widgets.set: the permission, the shape of the two arguments, the core's bounds, and that nothing refused reaches the sidebar.
void Widgets() {
  const config::ModApiCaller holder = Mod(true, true, true, {"widgets"});
  const auto set = [](base::Value id, base::DictValue content) {
    base::ListValue args;
    args.Append(std::move(id));
    args.Append(std::move(content));
    return args;
  };
  const auto text = [](const std::string& value) { return base::DictValue().Set("text", value); };
  const auto lines = [](const FakeBackend& backend) { return backend.widgets.Lines("alex.pomodoro"); };
  const std::vector<std::pair<const char*, config::ModApiCaller>> refused = {
      {"PERMISSION(widgets): ", Mod(true, true, true, {"tabs.read"})}, {"NOT_AVAILABLE: ", Mod(false, true, true, {"widgets"})},
      {"NOT_AVAILABLE: ", Mod(true, true, false, {"widgets"})},        {"NOT_AVAILABLE: ", Mod(true, false, true, {"widgets"})}};
  for (const auto& [prefix, caller] : refused) {
    FakeBackend backend;
    const ModApiResult result = crescent::RunModApi("widgets.set", set(base::Value("main"), text("24:59")), caller, &backend);
    Require(!result.ok && Starts(result, prefix) && backend.asked == 0 && lines(backend).empty(), std::string("widgets.set refused with ") + prefix);
  }
  {
    FakeBackend backend;
    const ModApiResult result = crescent::RunModApi(
        "widgets.set", set(base::Value("main"), text("24:59").Set("badge", "3").Set("tooltip", "Focus").Set("tone", "warn")), holder, &backend);
    const auto shown = lines(backend);
    Require(result.ok && result.values.empty() && shown.size() == 1 && shown[0].first == "main" && shown[0].second.text == "24:59" && shown[0].second.badge == "3" &&
                shown[0].second.tooltip == "Focus" && shown[0].second.tone == config::WidgetTone::kWarn,
            "widgets.set keeps the four fields");
    Require(crescent::RunModApi("widgets.set", set(base::Value("main"), text("")), holder, &backend).ok && lines(backend).empty(), "an empty text takes the line away");
  }
  std::vector<base::ListValue> bad;
  bad.emplace_back();
  bad.push_back(set(base::Value(1), text("a")));
  bad.push_back(set(base::Value("main"), base::DictValue()));
  bad.push_back(set(base::Value("main"), base::DictValue().Set("text", 5)));
  bad.push_back(set(base::Value("main"), text("a").Set("html", "<b>a</b>")));
  bad.push_back(set(base::Value("main"), text("a").Set("tone", "red")));
  bad.push_back(set(base::Value("main"), text(std::string(config::kMaxWidgetTextChars + 1, 'a'))));
  bad.push_back(set(base::Value("main"), text("a\nb")));
  bad.push_back(set(base::Value("other"), text("a")));
  for (size_t i = 0; i < bad.size(); ++i) {
    FakeBackend backend;
    const ModApiResult result = crescent::RunModApi("widgets.set", bad[i], holder, &backend);
    Require(!result.ok && Starts(result, "BAD_ARGUMENTS: ") && lines(backend).empty(), "widgets.set refuses bad arguments, case " + std::to_string(i));
  }
  {
    // Calls that are no widgets.set count too.
    FakeBackend malformed;
    for (size_t i = 0; i < config::kModWidgetSetsPerWindow; ++i) crescent::RunModApi("widgets.set", base::ListValue(), holder, &malformed);
    const ModApiResult after = crescent::RunModApi("widgets.set", set(base::Value("main"), text("a")), holder, &malformed);
    Require(!after.ok && Starts(after, "LIMIT: ") && lines(malformed).empty(), "malformed calls count against the rate");
    Require(Starts(crescent::RunModApi("widgets.set", base::ListValue(), holder, &malformed), "LIMIT: "), "and one over the rate is refused for it");
  }
  FakeBackend backend;
  for (size_t i = 0; i < config::kModWidgetSetsPerWindow; ++i) {
    Require(crescent::RunModApi("widgets.set", set(base::Value("main"), text("a")), holder, &backend).ok, "a set within the rate");
  }
  const ModApiResult over = crescent::RunModApi("widgets.set", set(base::Value("main"), text("b")), holder, &backend);
  Require(!over.ok && Starts(over, "LIMIT: ") && lines(backend)[0].second.text == "a", "over the rate the last line stays");
  // The click's event goes to a mod that holds the permission, and to no other.
  std::vector<std::pair<std::string, config::ModApiCaller>> callers;
  callers.emplace_back("holder", holder);
  callers.emplace_back("off", Mod(false, true, true, {"widgets"}));
  callers.emplace_back("free", Mod(true, true, true, {}));
  Require(crescent::EventRecipients(crescent::kModApiWidgetClickedEvent, callers) == std::vector<std::string>({"holder"}), "widgets.onClicked needs widgets");
}

void Events() {
  std::vector<std::pair<std::string, config::ModApiCaller>> callers;
  callers.emplace_back("hand", crescent::ClassifyCaller([] {
                         crescent::ModCallerFacts facts;
                         facts.has_extension = true;
                         facts.manifest_valid = true;
                         facts.permissions = {"spaces.read"};
                         return facts;
                       }()));
  callers.emplace_back("off", Mod(false, true, true, {"spaces.read"}));
  callers.emplace_back("private", Mod(true, true, false, {"spaces.read"}));
  callers.emplace_back("bad", Mod(true, false, true, {"spaces.read"}));
  callers.emplace_back("free", Mod(true, true, true, {}));
  callers.emplace_back("tabs", Mod(true, true, true, {"tabs.read"}));
  callers.emplace_back("reader", Mod(true, true, true, {"spaces.read"}));
  callers.emplace_back("reader2", Mod(true, true, true, {"tabs.read", "spaces.read"}));
  const std::vector<std::string> theme = crescent::EventRecipients(crescent::kModApiThemeChangedEvent, callers);
  Require(theme == std::vector<std::string>({"free", "tabs", "reader", "reader2"}), "theme.onChanged goes to every mod that is on, needing no permission");
  for (const char* event : {crescent::kModApiSpacesChangedEvent, crescent::kModApiSpacesActiveChangedEvent}) {
    Require(crescent::EventRecipients(event, callers) == std::vector<std::string>({"reader", "reader2"}), std::string(event) + " goes only to the mods that hold spaces.read and are on");
  }
  Require(crescent::EventRecipients("crescent.spaces.switched", callers).empty(), "an event that is not of this version goes to nobody");
  Require(crescent::EventRecipients("spaces.onChanged", callers).empty(), "a name without crescent. goes to nobody");
  Require(crescent::EventRecipients(crescent::kModApiSpacesChangedEvent, {}).empty(), "no extension, no recipient");
  // Each event holds the same permission as its method (the table the core keeps).
  Require(config::ModApiPermissionFor("theme.onChanged") && config::ModApiPermissionFor("theme.onChanged")->empty(), "theme.onChanged needs none");
  Require(config::ModApiPermissionFor("spaces.onChanged") == std::string_view("spaces.read"), "spaces.onChanged needs spaces.read");
  Require(config::ModApiPermissionFor("spaces.onActiveChanged") == std::string_view("spaces.read"), "spaces.onActiveChanged needs spaces.read");
  Require(config::ModApiPermissionFor("spaces.list") == std::string_view("spaces.read") && config::ModApiPermissionFor("spaces.getActive") == std::string_view("spaces.read"),
          "spaces.list and spaces.getActive need spaces.read");
}

base::DictValue Look(const char* variable) { return base::DictValue().Set("version", 1).Set("scheme", "dark").Set("variables", base::DictValue().Set("--crescent-bg", variable)); }

crescent::ThemeContext Page(const char* key, const char* variable) {
  crescent::ThemeContext context;
  context.key = key;
  context.look = Look(variable);
  return context;
}

// A window's active Space while its Create a Space panel is open is a draft, which spaces.list does not have.
void Drafts() {
  const base::DictValue registry = Registry();
  crescent::ActiveSpaceMemory memory;
  Require(memory.Resolve(registry, 7, kWork) == kWork, "a real Space is reported as it is");
  Require(memory.Resolve(registry, 7, kDraft) == kWork, "a draft is reported as the Space the window showed before it");
  Require(memory.Resolve(registry, 7, kDraft) == kWork, "and again, for as long as the draft lasts");
  Require(memory.Resolve(registry, 8, kDraft).empty(), "a window with no Space before the draft is reported in none");
  Require(memory.Resolve(registry, 7, kHome) == kHome && memory.Resolve(registry, 7, kDraft) == kHome, "the Space before is the last real one");
  Require(memory.Resolve(registry, 7, "").empty() && memory.Resolve(registry, 7, kDraft).empty(), "a window with no Spaces is reported in none and forgets the one before");
  memory.Resolve(registry, 9, kWork);
  memory.Forget(9);
  Require(memory.Resolve(registry, 9, kDraft).empty() && memory.size() == 0, "a window that is gone is forgotten");
  // The Space the window showed before the draft was deleted in another window: no value, and not again.
  base::ListValue only_home;
  only_home.Append(base::DictValue().Set("id", kHome).Set("name", "Home").Set("icon", "house"));
  only_home.Append(base::DictValue().Set("id", kDraft).Set("name", "Being made").Set("icon", "star").Set(crescent::kSpaceDraftKey, true));
  const base::DictValue without_work = base::DictValue().Set("version", 1).Set("spaces", std::move(only_home));
  crescent::ActiveSpaceMemory deleted;
  Require(deleted.Resolve(registry, 7, kWork) == kWork && deleted.Resolve(registry, 7, kDraft) == kWork, "a draft opened from Work is reported as Work");
  Require(deleted.Resolve(without_work, 7, kDraft).empty(), "Work deleted while the draft is open: the window is reported in none");
  Require(deleted.Resolve(registry, 7, kDraft).empty() && deleted.size() == 0, "and the deleted Space is not remembered: it is not named again");
  Require(deleted.Resolve(without_work, 7, kHome) == kHome, "a real Space is reported again once the window shows one");
  // Through the id of the list: whatever is reported is a Space the list has, or none.
  const base::ListValue listed = crescent::SpacesListValue(registry, "Default");
  for (const char* active : {kWork, kHome, kDraft, ""}) {
    crescent::ActiveSpaceMemory fresh;
    fresh.Resolve(registry, 1, kHome);
    const std::string reported = fresh.Resolve(registry, 1, active);
    bool found = reported.empty();
    for (const base::Value& value : listed) found = found || *value.GetDict().FindString("id") == reported;
    Require(found, std::string("what is reported is in the list, for the active Space ") + active);
  }
}

// Whether theme.onChanged is told to an extension, judged against what each of its contexts (its pages, and its worker) shows. The event has no argument.
void ThemeEvents() {
  std::map<std::string, base::DictValue> last;
  Require(!crescent::ThemeChangedFor(last, {Page("a", "red")}, /*baseline=*/true) && last.size() == 1, "a baseline tells nothing and takes the look");
  Require(!crescent::ThemeChangedFor(last, {Page("a", "red")}, false), "no change, no event");
  Require(crescent::ThemeChangedFor(last, {Page("a", "blue")}, false), "a changed look is told");
  Require(!crescent::ThemeChangedFor(last, {Page("a", "blue")}, false), "and told once");
  // A context seen for the first time is only taken: opening a page is no change, whatever makes the check that sees it.
  Require(!crescent::ThemeChangedFor(last, {Page("a", "blue"), Page("b", "blue")}, false) && last.size() == 2, "a new page is not told, and its look is taken");
  Require(!crescent::ThemeChangedFor(last, {Page("a", "blue"), Page("b", "blue")}, false), "and nothing changed since");
  // Two windows in differently themed Spaces: one of them changing is one event, for the extension, not one per page.
  Require(crescent::ThemeChangedFor(last, {Page("a", "blue"), Page("b", "green")}, false), "one of two pages changed: told");
  Require(!crescent::ThemeChangedFor(last, {Page("a", "blue"), Page("b", "green")}, false), "and not again");
  Require(crescent::ThemeChangedFor(last, {Page("a", "pink"), Page("b", "teal")}, false), "both changed: told, once (one answer for the two)");
  Require(!crescent::ThemeChangedFor(last, {Page("a", "pink"), Page("b", "teal")}, false), "and not again");
  // The worker is a context of its own, with the look of the Profile.
  Require(!crescent::ThemeChangedFor(last, {Page("a", "pink"), Page("b", "teal"), Page("worker", "pink")}, true), "a baseline takes the worker's look");
  Require(!crescent::ThemeChangedFor(last, {Page("a", "pink"), Page("b", "teal"), Page("worker", "pink")}, false), "the worker unchanged: not told");
  Require(crescent::ThemeChangedFor(last, {Page("a", "pink"), Page("b", "teal"), Page("worker", "gold")}, false), "the worker's look changed while the pages did not: told");
  // A page that goes is forgotten; the ones that are left are not told.
  Require(!crescent::ThemeChangedFor(last, {Page("b", "teal"), Page("worker", "gold")}, false) && last.size() == 2, "a page that is gone is forgotten");
  Require(!crescent::ThemeChangedFor(last, {}, false) && last.empty(), "no context, no event");
  // A baseline over what was there: the changed look is taken, not told.
  Require(!crescent::ThemeChangedFor(last, {Page("c", "x")}, true) && last.size() == 1, "a baseline takes the looks as they are");
  // A context made as a copy keeps its look (base::DictValue is not copyable).
  const crescent::ThemeContext original = Page("a", "red");
  const crescent::ThemeContext copy = original;
  Require(copy.look == original.look && copy.key == "a", "a copy of a context has the look of the original");
}

// Which windows a script may see, and which the look of the Profile is read from.
crescent::ModApiWindowFacts Window(bool in_profile, bool otr, bool normal, bool deleting, bool closing) {
  crescent::ModApiWindowFacts facts;
  facts.in_this_profile = in_profile;
  facts.off_the_record = otr;
  facts.normal_type = normal;
  facts.delete_scheduled = deleting;
  facts.closing_all = closing;
  return facts;
}

void Windows() {
  const crescent::ModApiWindowFacts regular = Window(true, false, true, false, false);
  Require(crescent::ModApiWindowListed(regular), "a regular, normal, open window of the Profile is listed");
  Require(!crescent::ModApiWindowListed(Window(true, true, true, false, false)), "a Private window of the Profile is not listed");
  Require(!crescent::ModApiWindowListed(Window(false, false, true, false, false)), "a window of another Profile is not listed");
  Require(!crescent::ModApiWindowListed(Window(true, false, false, false, false)), "a popup or an app window is not listed");
  Require(!crescent::ModApiWindowListed(Window(true, false, true, true, false)), "a window being deleted is not listed");
  Require(!crescent::ModApiWindowListed(Window(true, false, true, false, true)), "a window whose tabs are all closing is not listed");
  // In the order most recently used first: a Private window in front changes nothing; the regular window used last is the one.
  const crescent::ModApiWindowFacts priv = Window(true, true, true, false, false);
  Require(crescent::FirstListedWindow({priv, regular, regular}) == 1, "a Private window used last is passed over: the first regular window is the one");
  Require(crescent::FirstListedWindow({regular, priv}) == 0, "a Private window used before it changes nothing");
  Require(crescent::FirstListedWindow({priv, Window(true, false, true, true, false), regular}) == 2, "a window being deleted is passed over as well");
  Require(crescent::FirstListedWindow({priv, priv}) == -1 && crescent::FirstListedWindow({}) == -1, "with no regular window there is none");
  // The change of a window's Space that is told.
  const std::string work = kWork;
  const std::string none;
  Require(crescent::ActiveSpaceTold(&none, work) && crescent::ActiveSpaceTold(&work, kHome), "a window that is in another Space now is told");
  Require(!crescent::ActiveSpaceTold(&work, work) && !crescent::ActiveSpaceTold(&none, none), "a window in the same Space is not");
  Require(crescent::ActiveSpaceTold(&work, none), "a window that has none now (its Space was deleted) is told");
  Require(crescent::ActiveSpaceTold(nullptr, work) && !crescent::ActiveSpaceTold(nullptr, none), "a new window is told only when it has a Space");
}

// ---- chrome.crescent.history ----

// A history that answers when the test says so.
class FakeHistory : public crescent::HistorySource {
 public:
  FakeHistory();
  ~FakeHistory() override;
  void Query(const std::string& host, base::Time since, int max, base::CancelableTaskTracker*, Visits done) override {
    queried = host + " " + std::to_string(max);
    queried_since = since;
    looked.push_back(host);
    search = std::move(done);
  }
  base::CallbackListSubscription OnDeleted(base::RepeatingClosure callback) override { return deleted.Add(std::move(callback)); }
  bool waiting() const { return !search.is_null(); }

  std::string queried;
  base::Time queried_since;
  Visits search;
  std::vector<std::string> looked;
  base::RepeatingClosureList deleted;
};
FakeHistory::FakeHistory() = default;
FakeHistory::~FakeHistory() = default;

// A mod as the browser would classify it now, its answer, and the count of its calls.
struct HistoryWorld {
  HistoryWorld();
  ~HistoryWorld();

  void Call(const char* method, const base::ListValue& args, crescent::HistorySource* source) {
    answered = 0;
    ok = false;
    error.clear();
    answer = base::Value();
    crescent::RunModHistory(method, args, base::BindRepeating(&HistoryWorld::Caller, base::Unretained(this)), &limit, "mod", source,
                            base::BindOnce(&HistoryWorld::Done, base::Unretained(this)));
  }
  void Call(const char* method, base::DictValue wanted) { Call(method, base::ListValue().Append(std::move(wanted)), &history); }
  config::ModApiCaller Caller() {
    crescent::ModCallerFacts facts;
    facts.has_extension = true;
    facts.installed_by_engine = true;
    facts.live_record = on;
    facts.manifest_valid = true;
    facts.regular_profile = regular;
    facts.history_hosts = hosts;
    facts.granted = granted;
    return crescent::ClassifyCaller(facts);
  }
  void Done(ModApiResult result) {
    ++answered;
    ok = result.ok;
    error = result.error;
    if (result.ok && !result.values.empty()) answer = result.values[0].Clone();
  }
  bool Refused(const std::string& prefix) const { return answered == 1 && !ok && error.starts_with(prefix) && !history.waiting(); }

  bool on = true;
  bool regular = true;
  std::vector<std::string> hosts = {"site.test", "co.uk", "github.io"};
  std::vector<std::string> granted = {"history.visited", "history.search"};
  config::ModActionLimit limit;
  FakeHistory history;
  int answered = 0;
  bool ok = false;
  std::string error;
  base::Value answer;
};
HistoryWorld::HistoryWorld() = default;
HistoryWorld::~HistoryWorld() = default;

base::DictValue Urls(const std::vector<std::string>& urls) {
  base::ListValue list;
  for (const std::string& url : urls) list.Append(url);
  return base::DictValue().Set("urls", std::move(list));
}

base::DictValue Host(const std::string& host) { return base::DictValue().Set("host", host); }

void HistoryRefusals() {
  HistoryWorld world;
  world.granted = {};
  world.Call("history.visited", Urls({"https://site.test/a"}));
  Require(world.Refused("PERMISSION(history.visited): "), "history: nothing before the person allowed it");
  world.Call("history.search", Host("site.test"));
  Require(world.Refused("PERMISSION(history.search): "), "history: nor a search");
  world.granted = {"history.visited"};
  world.Call("history.search", Host("site.test"));
  Require(world.Refused("PERMISSION(history.search): "), "history: one permission is not the other");
  world.granted = {"history.visited", "history.search"};
  world.on = false;
  world.Call("history.search", Host("site.test"));
  Require(world.Refused("NOT_AVAILABLE: "), "history: a mod that is off");
  world.on = true;
  world.regular = false;
  world.Call("history.search", Host("site.test"));
  Require(world.Refused("NOT_AVAILABLE: "), "history: a Private window");
  world.regular = true;

  for (const char* other : {"other.test", "sub.site.test", "asite.test", "SITE.test", "co.uk", "github.io", "*", ""}) {
    world.Call("history.search", Host(other));
    Require(world.Refused("PERMISSION(history.search): "), std::string("history: a host it did not name, or one many own: ") + other);
  }
  for (const char* other : {"https://other.test/a", "https://asite.test/a", "https://site.test.other.test/a", "https://a.co.uk/", "file:///site.test", "https://u@site.test/", "nonsense"}) {
    world.Call("history.visited", Urls({"https://site.test/a", other}));
    Require(world.Refused("PERMISSION(history.visited): ") && world.history.looked.empty() && world.error.find(other) == std::string::npos,
            std::string("history: one address outside refuses all, and is not said back: ") + other);
  }
  world.hosts = {};
  world.Call("history.search", Host("site.test"));
  Require(world.Refused("PERMISSION(history.search): "), "history: a mod with no history_hosts");
  world.hosts = {"site.test"};

  world.Call("history.visited", base::DictValue());
  Require(world.Refused("BAD_ARGUMENTS: "), "history: no urls");
  world.Call("history.visited", Urls({}));
  Require(world.Refused("BAD_ARGUMENTS: "), "history: an empty list");
  world.Call("history.visited", Urls(std::vector<std::string>(config::kMaxModHistoryUrls + 1, "https://site.test/a")));
  Require(world.Refused("BAD_ARGUMENTS: "), "history: more than 200 addresses");
  world.Call("history.visited", Urls({"https://site.test/" + std::string(config::kMaxModHistoryUrlBytes, 'a')}));
  Require(world.Refused("BAD_ARGUMENTS: "), "history: an address too long");
  for (const int max : {0, -1, config::kMaxModHistoryResults + 1}) {
    world.Call("history.search", Host("site.test").Set("max", max));
    Require(world.Refused("BAD_ARGUMENTS: "), "history: max out of range");
  }
  world.Call("history.search", Host("site.test").Set("text", std::string(config::kMaxModHistoryText + 1, 'a')));
  Require(world.Refused("BAD_ARGUMENTS: "), "history: text too long");
  world.Call("history.search", base::ListValue(), &world.history);
  Require(world.Refused("BAD_ARGUMENTS: "), "history: no query");
  world.Call("history.search", base::ListValue().Append(Host("site.test")), nullptr);
  Require(world.Refused("NOT_AVAILABLE: "), "history: a Profile with none");
}

void HistoryAnswers() {
  HistoryWorld world;
  const base::Time now = base::Time::Now();
  const base::Time oldest = now - base::Days(config::kModHistoryDays);
  const std::string read = std::to_string(config::kMaxModHistoryRead);
  world.Call("history.search", Host("site.test").Set("since", 0).Set("max", 2));
  Require(world.history.queried == "site.test " + read && world.answered == 0, "history.search asks for the site and a bounded number, and no words");
  Require(world.history.queried_since >= oldest && world.history.queried_since < oldest + base::Minutes(1), "history: never further back than 90 days");
  std::vector<crescent::HistoryVisit> visits = {{"https://asite.test/", u"not it", now},
                                                {"https://site.test/old", u"too old", now - base::Days(config::kModHistoryDays + 1)},
                                                {"https://www.site.test/a", u"one", now},
                                                {"http://site.test:8080/b", u"two", now},
                                                {"https://site.test/c", u"three", now}};
  std::move(world.history.search).Run(std::move(visits));
  const base::ListValue* list = world.answer.GetIfList();
  Require(world.ok && list && list->size() == 2 && *(*list)[0].GetDict().FindString("title") == "one" && *(*list)[1].GetDict().FindString("title") == "two" &&
              (*list)[0].GetDict().size() == 3,
          "history.search: only the site and the names under it, within the days, to max, as {url, title, lastVisit}");

  world.Call("history.search", Host("site.test").Set("text", " CATS  video ").Set("max", 1));
  Require(world.history.queried == "site.test " + read, "history.search: the words are not asked of the history");
  std::move(world.history.search).Run({{"https://site.test/dogs", u"A video", now}, {"https://site.test/cats", u"Video one", now}, {"https://site.test/x", u"Cats video", now}});
  list = world.answer.GetIfList();
  Require(world.ok && list && list->size() == 1 && *(*list)[0].GetDict().FindString("url") == "https://site.test/cats",
          "history.search: every word, in the title or the address, whatever its case, and max counts the matches");

  world.Call("history.search", Host("site.test").Set("since", static_cast<double>((now - base::Days(1)).InMillisecondsSinceUnixEpoch())));
  Require(world.history.queried_since > now - base::Days(2), "history.search: since when later");
  std::move(world.history.search).Run({});

  world.hosts = {"site.test", "other.test", "unused.test"};
  world.history.looked.clear();
  world.Call("history.visited", Urls({"https://SITE.test/a", "https://deep.site.test/b", "https://other.test"}));
  Require(world.history.looked.size() == 1 && world.history.queried.ends_with(" " + read), "history.visited: one question at a time, of the site as a search reads it");
  std::vector<crescent::HistoryVisit> first = {{"https://other.test/", u"", now}, {"https://site.test/a", u"", now}};
  std::move(world.history.search).Run(std::move(first));
  Require(world.history.waiting() && world.answered == 0, "history.visited: the next site");
  std::move(world.history.search).Run({{"https://site.test/a", u"", now}, {"https://deep.site.test/b", u"", now - base::Days(config::kModHistoryDays + 1)}});
  list = world.answer.GetIfList();
  Require(world.ok && list && list->size() == 3 && (*list)[0].GetBool() && !(*list)[1].GetBool() && (*list)[2].GetBool() && world.history.looked.size() == 2,
          "history.visited: a yes or a no for each, in order, the address as history writes it, only the sites asked about");

  // Deleted while the call is out: nothing gathered is given.
  world.Call("history.visited", Urls({"https://site.test/a", "https://other.test/"}));
  std::move(world.history.search).Run({{"https://site.test/a", u"", now}});
  world.history.deleted.Notify();
  std::move(world.history.search).Run({});
  Require(world.Refused("BUSY: ") && world.answer.is_none(), "history: deleted during the call");
  world.Call("history.search", Host("site.test"));
  world.history.deleted.Notify();
  std::move(world.history.search).Run({{"https://site.test/a", u"one", now}});
  Require(world.Refused("BUSY: ") && world.answer.is_none(), "history: deleted during a search");
  world.history.deleted.Notify();
  world.Call("history.search", Host("site.test"));
  std::move(world.history.search).Run({});
  Require(world.ok, "history: a deletion before a call is nothing to it");

  // Turned off, or the Allow gone, while the history is asked: nothing is given.
  world.Call("history.search", Host("site.test"));
  world.on = false;
  std::move(world.history.search).Run({{"https://site.test/a", u"one", now}});
  Require(world.Refused("NOT_AVAILABLE: ") && world.answer.is_none(), "history: turned off meanwhile");
  world.on = true;
  world.history.looked.clear();
  world.Call("history.visited", Urls({"https://site.test/a", "https://other.test/"}));
  world.granted = {};
  std::move(world.history.search).Run({});
  Require(world.Refused("PERMISSION(history.visited): ") && world.history.looked.size() == 1, "history: taken back after the first site");
  world.granted = {"history.visited", "history.search"};
  world.Call("history.search", Host("site.test"));
  world.hosts = {"other.test"};
  std::move(world.history.search).Run({{"https://site.test/a", u"one", now}});
  Require(world.Refused("PERMISSION(history.search): "), "history: the hosts changed meanwhile");
}

void HistoryRate() {
  HistoryWorld world;
  for (size_t i = 0; i < config::kModActionsPerWindow; ++i) {
    world.Call("history.search", Host("site.test"));
    Require(world.history.waiting(), "history: within the rate");
    std::move(world.history.search).Run({});
  }
  world.Call("history.search", Host("site.test"));
  Require(world.Refused("LIMIT: "), "history: 20 questions in 10 seconds, no more");
}

}  // namespace

int main() {
  base::AtExitManager at_exit;
  Classification();
  EveryMethodAsEveryCaller();
  Arguments();
  PagesMethods();
  SpacesAndIds();
  Events();
  Widgets();
  EachNewMethodAndItsPermission();
  Reading();
  Opening();
  Pinning();
  Switching();
  Bounds();
  EveryChangeCounts();
  Drafts();
  ThemeEvents();
  Windows();
  HistoryRefusals();
  HistoryAnswers();
  HistoryRate();
  std::cout << "mod_api_smoke: " << checks << " checks, " << failures << " failures\n";
  return failures == 0 ? 0 : 1;
}
