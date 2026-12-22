// Copyright 2026 Crescent Authors. MIT License.
// Tests for the gate of chrome.crescent (mod_api_gate.h): who may call, and who may receive an event. Every kind of caller, every method and event of the table with and
// without its permission, the words of each refusal, and a method that is not in the table.
#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/mod_api_gate.h"
#include "native/core/config/mod_api_refusals.h"
#include "native/core/config/mod_permissions.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 80) std::fprintf(stderr, "FAIL %s\n", what.substr(0, 900).c_str());
  }
}
void Equal(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + "\n  got:  " + got + "\n  want: " + want); }

// Every method and event of version 1, with the permission it needs ("" for none).
struct MethodNeeds {
  std::string method;
  std::string permission;
};
std::vector<MethodNeeds> AllMethods() {
  std::vector<MethodNeeds> methods;
  for (const std::string_view free_method : {"theme.get", "theme.onChanged"}) methods.push_back({std::string(free_method), std::string()});
  for (const CrescentPermission& permission : kCrescentPermissions) {
    for (size_t begin = 0; begin <= permission.unlocks.size();) {
      const size_t comma = permission.unlocks.find(", ", begin);
      methods.push_back({std::string(permission.unlocks.substr(begin, comma == std::string_view::npos ? std::string_view::npos : comma - begin)), std::string(permission.name)});
      if (comma == std::string_view::npos) break;
      begin = comma + 2;
    }
  }
  return methods;
}

ModApiCaller Mod(std::vector<std::string> permissions) {
  ModApiCaller caller;
  caller.kind = ModCallerKind::kMod;
  caller.mod_is_on = true;
  caller.manifest_ok = true;
  caller.permissions = std::move(permissions);
  return caller;
}
ModApiCaller Other() {
  ModApiCaller caller;
  caller.kind = ModCallerKind::kOther;
  return caller;
}
ModApiCaller None() { return ModApiCaller(); }
ModApiCaller Boost(std::vector<std::string> permissions) {
  ModApiCaller caller;
  caller.kind = ModCallerKind::kSuperBoost;
  caller.boost_verified = true;
  caller.permissions = std::move(permissions);
  return caller;
}
std::vector<std::string> EveryPermission() {
  std::vector<std::string> names;
  for (const CrescentPermission& permission : kCrescentPermissions) names.push_back(std::string(permission.name));
  return names;
}

void EachKindOfCaller() {
  // A mod that is on, with everything: every method of the table is allowed, with no message.
  for (const MethodNeeds& each : AllMethods()) {
    const ModApiVerdict verdict = CheckModApiCall(Mod(EveryPermission()), each.method);
    Check(verdict.allowed && verdict.refusal == ModApiRefusal::kNone && verdict.message.empty() && verdict.permission.empty(), each.method + ": a mod that holds everything may call it");
  }

  // Not a mod: every method is refused with the plan's sentence, even one that needs no permission, and even when the extension says it holds them.
  ModApiCaller other;
  other.kind = ModCallerKind::kOther;
  other.permissions = EveryPermission();
  other.mod_is_on = true;
  other.manifest_ok = true;
  for (const MethodNeeds& each : AllMethods()) {
    const ModApiVerdict verdict = CheckModApiCall(other, each.method);
    Check(!verdict.allowed && verdict.refusal == ModApiRefusal::kNotAvailable, each.method + ": an extension that is not a mod is refused");
    Equal(verdict.message, "NOT_AVAILABLE: Add this extension as a mod: put it in mods/", each.method + ": the sentence of an extension loaded by hand");
  }
  Equal(kNotAModSentence, "Add this extension as a mod: put it in mods/", "the plan's sentence");
  // Its refusal does not depend on the method: an unknown one gets it too.
  Equal(CheckModApiCall(other, "tabs.close").message, "NOT_AVAILABLE: Add this extension as a mod: put it in mods/", "an unknown method from an extension that is not a mod");

  // No extension.
  ModApiCaller none;
  Check(!CheckModApiCall(none, "theme.get").allowed && CheckModApiCall(none, "theme.get").message.starts_with("NOT_AVAILABLE: "), "a caller that is no extension is refused");

  // A mod that is off, one in a Private window, one whose manifest was not read: NOT_AVAILABLE, for every method, with the permissions or without.
  for (const MethodNeeds& each : AllMethods()) {
    ModApiCaller off = Mod(EveryPermission());
    off.mod_is_on = false;
    ModApiCaller private_window = Mod(EveryPermission());
    private_window.regular_profile = false;
    ModApiCaller unread = Mod(EveryPermission());
    unread.manifest_ok = false;
    for (const ModApiCaller* refused : {&off, &private_window, &unread}) {
      const ModApiVerdict verdict = CheckModApiCall(*refused, each.method);
      Check(!verdict.allowed && verdict.refusal == ModApiRefusal::kNotAvailable && verdict.message.starts_with("NOT_AVAILABLE: ") && verdict.permission.empty(),
            each.method + ": a mod that is not on here is refused with NOT_AVAILABLE");
    }
  }
  Equal(CheckModApiCall([] { ModApiCaller c = Mod({"spaces.read"}); c.mod_is_on = false; return c; }(), "spaces.list").message,
        "NOT_AVAILABLE: this mod is not turned on in this Profile", "a mod that is off");
  Equal(CheckModApiCall([] { ModApiCaller c = Mod({"spaces.read"}); c.regular_profile = false; return c; }(), "spaces.list").message,
        "NOT_AVAILABLE: mods do not run in Private or Guest windows", "a mod in a Private window");
  Equal(CheckModApiCall([] { ModApiCaller c = Mod({"spaces.read"}); c.manifest_ok = false; return c; }(), "spaces.list").message,
        "NOT_AVAILABLE: this mod's manifest is not one Crescent reads as a mod's", "a mod whose manifest was not read");
}

void WithAndWithoutItsPermission() {
  for (const MethodNeeds& each : AllMethods()) {
    // Holding only the one permission it needs.
    const std::vector<std::string> only = each.permission.empty() ? std::vector<std::string>() : std::vector<std::string>{each.permission};
    Check(CheckModApiCall(Mod(only), each.method).allowed, each.method + ": allowed with " + (each.permission.empty() ? "nothing (it needs none)" : each.permission));
    // Holding every other permission and not that one.
    std::vector<std::string> others = EveryPermission();
    others.erase(std::remove(others.begin(), others.end(), each.permission), others.end());
    const ModApiVerdict verdict = CheckModApiCall(Mod(others), each.method);
    if (each.permission.empty()) {
      Check(verdict.allowed, each.method + ": needs no permission, so holding none of the others changes nothing");
    } else {
      Check(!verdict.allowed && verdict.refusal == ModApiRefusal::kPermission && verdict.permission == each.permission, each.method + ": refused without " + each.permission);
      Check(verdict.message.starts_with("PERMISSION(" + each.permission + "): ") && verdict.message.find("\"" + each.permission + "\"") != std::string::npos, each.method + ": the refusal names " + each.permission + ": " + verdict.message);
    }
    // A mod that holds nothing.
    Check(CheckModApiCall(Mod({}), each.method).allowed == each.permission.empty(), each.method + ": a mod that holds nothing may call it only when it needs nothing");
  }
  Equal(CheckModApiCall(Mod({}), "spaces.list").message, "PERMISSION(spaces.read): this mod does not hold \"spaces.read\" (See the names of your Spaces)", "the words of a missing permission");
  Equal(CheckModApiCall(Mod({}), "spaces.onActiveChanged").permission, "spaces.read", "an event is held to the permission of its namespace");
  // Names are compared exactly: a lookalike is not the permission.
  for (const char* lookalike : {"Spaces.read", "spaces.read ", " spaces.read", "spaces", "spaces.reads", ""}) {
    Check(!CheckModApiCall(Mod({lookalike}), "spaces.list").allowed, std::string("\"") + lookalike + "\" does not hold spaces.read");
  }
  // A history permission's sentence has its sites left unnamed in the refusal.
  const std::string history = CheckModApiCall(Mod({}), "history.visited").message;
  Check(history.find("%s") == std::string::npos && history.find("the sites it names") != std::string::npos, "the refusal of a history method has no %s: " + history);
}

void Boosts() {
  // A boost holds what boost.toml may ask for, and nothing else, whatever list it is handed.
  for (const MethodNeeds& each : AllMethods()) {
    const CrescentPermission* permission = each.permission.empty() ? nullptr : FindCrescentPermission(each.permission);
    const bool may = permission == nullptr || permission->for_boosts;
    const std::vector<std::string> list = each.permission.empty() ? std::vector<std::string>() : std::vector<std::string>{each.permission};
    const ModApiVerdict verdict = CheckModApiCall(Boost(list), each.method);
    Check(verdict.allowed == may, each.method + ": a boost holding " + each.permission + " is allowed exactly when a boost may hold it");
    if (!may) {
      Check(verdict.refusal == ModApiRefusal::kPermission && verdict.permission == each.permission && verdict.message.find("this boost does not hold") != std::string::npos,
            each.method + ": a boost is told it does not hold " + each.permission);
    }
    // A boost that was handed nothing.
    Check(CheckModApiCall(Boost({}), each.method).allowed == each.permission.empty(), each.method + ": a boost that holds nothing may call it only when it needs nothing");
  }
  // The boost's rule needs no Profile fact but a regular one.
  ModApiCaller in_private = Boost({"spaces.read"});
  in_private.regular_profile = false;
  Equal(CheckModApiCall(in_private, "spaces.list").message, "NOT_AVAILABLE: boosts do not run in Private or Guest windows", "a boost in a Private window");
  // A boost is not subject to a mod's flags.
  ModApiCaller boost = Boost({"spaces.read"});
  boost.mod_is_on = false;
  boost.manifest_ok = false;
  Check(CheckModApiCall(boost, "spaces.list").allowed, "a boost does not need what only a mod needs");
  // The component with no boost identified (its id alone is not one) may call nothing: the methods that need no permission included, whatever list it holds.
  for (const MethodNeeds& each : AllMethods()) {
    for (const std::vector<std::string>& list : {std::vector<std::string>(), EveryPermission()}) {
      ModApiCaller unidentified = Boost(list);
      unidentified.boost_verified = false;
      const ModApiVerdict verdict = CheckModApiCall(unidentified, each.method);
      Check(!verdict.allowed && verdict.refusal == ModApiRefusal::kNotAvailable, each.method + ": the component with no boost identified is refused");
      Equal(verdict.message, "NOT_AVAILABLE: no boost is making this call", each.method + ": the sentence for an unidentified boost");
    }
  }
}

void UnknownMethods() {
  for (const char* unknown : {"", "spaces", "spaces.hide", "spaces.switch2", "tabs.close", "pins.delete", "theme", "theme.set", "Spaces.list", "spaces.list ", "crescent.spaces.list",
                              "history", "widgets.get", "spaces.read", "tabs.list;", "theme.get\n"}) {
    for (const ModApiCaller& caller : {Mod(EveryPermission()), Boost(EveryPermission())}) {
      const ModApiVerdict verdict = CheckModApiCall(caller, unknown);
      Check(!verdict.allowed && verdict.refusal == ModApiRefusal::kUnknownMethod && verdict.message.starts_with("NOT_AVAILABLE: crescent."),
            std::string("\"") + unknown + "\" is no method: refused even for a caller that holds everything");
    }
  }
  Equal(CheckModApiCall(Mod(EveryPermission()), "spaces.hide").message, "NOT_AVAILABLE: crescent.spaces.hide is not part of version 1 of chrome.crescent", "the words of an unknown method");
  Equal(std::string(ModApiRefusalCode(ModApiRefusal::kNone)), "", "no code for allowed");
  Equal(std::string(ModApiRefusalCode(ModApiRefusal::kPermission)), "PERMISSION", "the permission code");
  Equal(std::string(ModApiRefusalCode(ModApiRefusal::kNotAvailable)), "NOT_AVAILABLE", "the not-available code");
  Equal(std::string(ModApiRefusalCode(ModApiRefusal::kUnknownMethod)), "NOT_AVAILABLE", "an unknown method is a not-available");
}

}  // namespace

void RefusalLog() {
  ModApiVerdict permission = CheckModApiCall(Mod({}), "spaces.list");
  ModApiVerdict other = CheckModApiCall(Mod({}), "spaces.hide");
  ModApiVerdict allowed = CheckModApiCall(Mod({"spaces.read"}), "spaces.list");
  ModRefusalLog log;
  log.Record("mod", "spaces.list", allowed, 1);
  Check(log.Recent("mod").empty() && log.ModCount() == 0, "an allowed call is not recorded");
  log.Record("", "spaces.list", permission, 1);
  Check(log.ModCount() == 0, "a refusal with no mod id is not recorded");
  log.Record("mod", "spaces.list", permission, 1000);
  log.Record("mod", "spaces.hide", other, 2000);
  const std::vector<ModRefusalRecord> two = log.Recent("mod");
  Check(two.size() == 2, "two refusals are kept");
  if (two.size() == 2) {
    Equal(two[0].method + "|" + two[0].code + "|" + two[0].permission, "spaces.list|PERMISSION|spaces.read", "a permission refusal keeps the method, the code and the permission");
    Equal(two[1].method + "|" + two[1].code + "|" + two[1].permission, "spaces.hide|NOT_AVAILABLE|", "another refusal has no permission");
    Check(two[0].time_ms == 1000 && two[1].time_ms == 2000, "the time is kept");
  }
  // Bounded for a mod: the newest kModRefusalsPerMod stay, oldest first.
  for (int i = 0; i < 25; ++i) log.Record("busy", "spaces.list", permission, 100 + i);
  const std::vector<ModRefusalRecord> busy = log.Recent("busy");
  Check(busy.size() == kModRefusalsPerMod, "at most " + std::to_string(kModRefusalsPerMod) + " records for a mod");
  Check(!busy.empty() && busy.front().time_ms == 100 + 25 - static_cast<int64_t>(kModRefusalsPerMod) && busy.back().time_ms == 124, "the oldest records go first");
  // Bounded in mods.
  ModRefusalLog many;
  for (size_t i = 0; i < kModRefusalMods + 5; ++i) many.Record("m" + std::to_string(i), "spaces.list", permission, 1);
  Check(many.ModCount() == kModRefusalMods, "at most " + std::to_string(kModRefusalMods) + " mods are kept");
  many.Record("m0", "spaces.list", permission, 2);
  Check(many.Recent("m0").size() == 2, "a mod that is kept still gets records when the log is full");
  // A call that was allowed and then failed is kept under the code its text starts with.
  ModRefusalLog later;
  later.RecordFailure("mod", "spaces.getActive", "NOT_AVAILABLE: there is no such window", 5);
  later.RecordFailure("mod", "spaces.getActive", "BAD_ARGUMENTS: crescent.spaces.getActive takes a window's number", 6);
  later.RecordFailure("mod", "spaces.list", "PERMISSION(spaces.read): nope", 7);
  later.RecordFailure("mod", "spaces.list", "not a refusal", 8);
  later.RecordFailure("", "spaces.list", "NOT_AVAILABLE: x", 9);
  const std::vector<ModRefusalRecord> kept = later.Recent("mod");
  Check(kept.size() == 3, "a failure of a permitted method is kept, one with no code is not");
  if (kept.size() == 3) {
    Equal(kept[0].method + "|" + kept[0].code + "|" + kept[0].permission, "spaces.getActive|NOT_AVAILABLE|", "a window that is not there is kept");
    Equal(kept[1].code, "BAD_ARGUMENTS", "the code is the text's own");
    Equal(kept[2].code + "|" + kept[2].permission, "PERMISSION|spaces.read", "the permission is read from the text");
  }
  Equal(ModApiRefusalParts("NOT_AVAILABLE: x").code, "NOT_AVAILABLE", "the code of a text");
  for (const char* bad : {"", ": x", "NOT_AVAILABLE", "NOT_AVAILABLE:x", "lower: x", "PERMISSION(): x", "PERMISSION(Spaces): x", "PERMISSION(spaces.read: x", "PERMISSION(spaces.read)x"}) {
    Check(ModApiRefusalParts(bad).code.empty() && ModApiRefusalParts(bad).permission.empty(), std::string("no code in \"") + bad + "\"");
  }
  many.Forget("m0");
  Check(many.Recent("m0").empty(), "a forgotten mod has none");
  Check(many.Recent("nobody").empty(), "an unknown mod has none");
}

// How often a mod may act: kModActionsPerWindow changes in any kModActionWindowMs, each mod counted alone, only changes counted.
void ActionLimit() {
  Check(kModActionsPerWindow == 20 && kModActionWindowMs == 10000, "20 changes in 10 seconds");
  ModActionLimit limit;
  Check(!limit.Allows("", 0), "no id, no action");
  for (int i = 0; i < 100; ++i) Check(limit.Allows("asks", 0), "asking counts nothing");
  for (size_t i = 0; i < kModActionsPerWindow; ++i) {
    Check(limit.Allows("loops", static_cast<int64_t>(i)), "within the limit: " + std::to_string(i));
    limit.Count("loops", static_cast<int64_t>(i));
  }
  Check(!limit.Allows("loops", 100), "one more is refused");
  Check(limit.Allows("calm", 100), "another mod is counted alone");
  // The first change was at 0: it stops counting when it is kModActionWindowMs old, and no sooner.
  Check(!limit.Allows("loops", kModActionWindowMs - 1), "the oldest still counts");
  Check(limit.Allows("loops", kModActionWindowMs), "and then no longer does: one more");
  limit.Count("loops", kModActionWindowMs);
  Check(!limit.Allows("loops", kModActionWindowMs), "only one: the change of 1 ms still counts");
  Check(limit.Allows("loops", kModActionWindowMs + 1), "which then goes too");
  limit.Count("loops", kModActionWindowMs);
  size_t free_again = 0;
  for (; limit.Allows("loops", 3 * kModActionWindowMs) && free_again < 100; ++free_again) limit.Count("loops", 3 * kModActionWindowMs);
  Check(free_again == kModActionsPerWindow, "all free again: " + std::to_string(free_again));

  ModActionLimit many;
  for (size_t i = 0; i < kModRefusalMods; ++i) many.Count("mod" + std::to_string(i), 0);
  Check(!many.Allows("one-more", 0), "no more mods are counted at once than a Profile can have");
  Check(many.Allows("mod0", 0), "and those counted go on");
  Check(many.Allows("one-more", kModActionWindowMs), "a mod whose changes are all over holds no place: the table never locks a new one out");
  for (size_t i = 0; i < kModRefusalMods; ++i) many.Count("again" + std::to_string(i), 2 * kModActionWindowMs);
  Check(!many.Allows("one-more", 2 * kModActionWindowMs), "full again with those that changed something lately");
}

void MessageContract() {
  // The text is "CODE: sentence" or "CODE(permission): sentence"; the pattern a page reads it by is the one in the header.
  for (const MethodNeeds& each : AllMethods()) {
    for (const ModApiCaller& caller : {Mod({}), Mod(EveryPermission()), Boost({}), Other(), None()}) {
      const ModApiVerdict verdict = CheckModApiCall(caller, each.method);
      if (verdict.allowed) continue;
      const std::string code = std::string(ModApiRefusalCode(verdict.refusal));
      const std::string want = code + (verdict.permission.empty() ? "" : "(" + verdict.permission + ")") + ": ";
      Check(verdict.message.starts_with(want), each.method + ": the text starts with " + want + ": " + verdict.message);
      Check(verdict.permission.empty() == (verdict.refusal != ModApiRefusal::kPermission), each.method + ": a permission is named exactly in a PERMISSION refusal");
    }
  }
  Equal(std::string(kModApiRefusalPattern), "^([A-Z_]+)(?:\\(([a-z.]+)\\))?: ", "the pattern of the contract");
}

int main() {
  RefusalLog();
  ActionLimit();
  MessageContract();
  EachKindOfCaller();
  WithAndWithoutItsPermission();
  Boosts();
  UnknownMethods();
  if (g_failures != 0) {
    std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("mod_api_gate_test: %d checks\n", g_checks);
  return 0;
}
