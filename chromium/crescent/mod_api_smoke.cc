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
//     be in.
// The page side (a real mod calling it, the events arriving, chrome://extensions showing no warning) is tools/chromium-crescent-api-live-smoke.mjs.
#include <algorithm>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/values.h"
#include "crescent/mod_api_methods.h"
#include "crescent/mod_api_permissions.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/themes.h"
#include "crescent/workspace_registry.h"
#include <native/core/config/mod_permissions.h>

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
    if (window_id == 7) {
      answer.kind = ActiveSpaceAnswer::Kind::kSpace;
      answer.space = kHome;
    } else if (window_id == 8) {
      answer.kind = ActiveSpaceAnswer::Kind::kNoSpaces;
    } else if (window_id == crescent::kModApiWindowIdCurrent) {
      answer.kind = ActiveSpaceAnswer::Kind::kSpace;
      answer.space = kWork;
    }
    return answer;
  }
  int asked = 0;
  int last_window = 0;
};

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
    crescent::ModCallerFacts facts;  // the SuperBoost component, as the adapter reports it (no component has an id yet, IsSuperBoostExtensionId): a boost's permissions, judged as a mod's are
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
  Require(!crescent::IsSuperBoostExtensionId(""), "no id is the SuperBoost component's while there is no component");
  Require(crescent::IsSuperBoostExtensionIdOf("abcdefghijklmnopabcdefghijklmnop", "abcdefghijklmnopabcdefghijklmnop"), "the component's id is the component's");
  Require(!crescent::IsSuperBoostExtensionIdOf("abcdefghijklmnopabcdefghijklmnop", "ponmlkjihgfedcbaponmlkjihgfedcba") && !crescent::IsSuperBoostExtensionIdOf("", "") &&
              !crescent::IsSuperBoostExtensionIdOf("abcdefghijklmnopabcdefghijklmnop", ""),
          "another id, and no id at all, are not the component's");
  Require(!crescent::IsSuperBoostExtensionId("abcdefghijklmnopabcdefghijklmnop"), "an id is not the SuperBoost component's while there is none");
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
    for (const char* method : {"spaces.switch", "tabs.list", "pins.add", "nothing.at.all", ""}) {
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

}  // namespace

int main() {
  base::AtExitManager at_exit;
  Classification();
  EveryMethodAsEveryCaller();
  Arguments();
  SpacesAndIds();
  Events();
  Drafts();
  ThemeEvents();
  Windows();
  std::cout << "mod_api_smoke: " << checks << " checks, " << failures << " failures\n";
  return failures == 0 ? 0 : 1;
}
