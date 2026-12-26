// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's "On your other computers" (crescent/other_computers_policy.h): the rules that choose what is shown, from the open tabs the Hub's tree gives (native/core/sync/publisher.h:
// OtherDevicesTabs, read here from the text of a tree answer as the browser reads it). Grouping by Space and device, the order, the labels and their fallbacks, who is hidden (not a
// member, silent for 90 days), who is marked (silent for 14 days), the Space mapping through NodeIds, and the words. Synthetic values, every address example.*. No browser, no network.
#include <stdio.h>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Built with -DCRESCENT_RULES_ONLY (a host compiler, no Chromium), only the rules that need nothing but the standard library are checked: the host's gate on the first claim scan, when it
// projects again, and the open-menu tally (other_computers_rules.h). The GN target runs all of it.
#ifdef CRESCENT_RULES_ONLY
#include "crescent/other_computers_rules.h"
#else
#include "base/check.h"
#include "base/i18n/icu_util.h"
#include "crescent/archive_elsewhere_text.h"
#include "crescent/other_computers_policy.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/tab_use_policy.h"
#include <native/core/sync/apply.h>
#endif

namespace {

using namespace crescent::other_computers;
#ifndef CRESCENT_RULES_ONLY
using crescent::phone_sync::NodeIds;
#endif

int g_checks = 0;
int g_failures = 0;
const char* g_scenario = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL [%s] %s\n", std::string(g_scenario).c_str(), what.c_str());
  }
}

#ifdef CRESCENT_RULES_ONLY
}  // namespace
#else
constexpr int64_t kNow = 1'800'000'000'000;
constexpr const char* kProfile = "p1";

std::string Node(const std::string& id, const std::string& type, const std::string& parent, const std::string& pos, const std::string& rest = "") {
  return "{\"id\":\"" + id + "\",\"type\":\"" + type + "\",\"parent\":\"" + parent + "\",\"pos\":\"" + pos + "\"" + (rest.empty() ? "" : "," + rest) + "}";
}
std::string Tab(const std::string& id, const std::string& space, const std::string& pos, const std::string& device, int64_t at, const std::string& url, const std::string& title) {
  return Node(id, "tab", "today:" + space, pos, "\"content\":{\"url\":\"" + url + "\",\"title\":\"" + title + "\"},\"held\":{\"device\":\"" + device + "\",\"at\":" + std::to_string(at) + "}");
}
std::string Tree(const std::string& nodes, const std::string& devices) {
  const std::string skeleton = Node(kProfile, "profile", "root", "i") + "," + Node("p1_home", "space", kProfile, "i") + "," + Node("p1_work", "space", kProfile, "j") + "," +
                               Node("p1_unknown", "space", kProfile, "k");
  return "{\"ok\":true,\"state\":{\"v\":2,\"nodes\":[" + skeleton + (nodes.empty() ? "" : "," + nodes) + "],\"collections\":{" + (devices.empty() ? "" : "\"devices\":{" + devices + "}") +
         "},\"tombstones\":[]}}";
}
std::string Label(const std::string& device, const std::string& name, const std::string& platform) {
  return "\"" + device + "\":{\"value\":{\"name\":\"" + name + "\",\"platform\":\"" + platform + "\"}}";
}

// Reads the text as the browser's apply round does (one parse, with the Hub's nodes), then applies the rules.
Sections ShownFrom(const std::string& tree, const std::set<std::string>& members, int64_t now = kNow) {
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  NodeIds ids;  // no id bound: the Hub's "p1_home" is the Profile's Space "home"
  return Build(other, ids, members, now);
}
const Group* GroupOf(const Sections& sections, const std::string& space, const std::string& label) {
  const auto found = sections.find({kProfile, space});
  if (found == sections.end()) return nullptr;
  for (const Group& group : found->second.groups) {
    if (group.label == label) return &group;
  }
  return nullptr;
}

void GroupingAndOrder() {
  g_scenario = "grouping and order";
  const std::string tree =
      Tree(Tab("b2", "p1_home", "b", "mac", kNow - 1000, "https://example.com/two", "Two") + "," + Tab("b1", "p1_home", "a", "mac", kNow - 2000, "https://example.com/one", "One") + "," +
               Tab("f1", "p1_home", "a", "phone", kNow - 500, "https://example.org/phone", "On the phone") + "," + Tab("w1", "p1_work", "a", "mac", kNow - 100, "https://example.com/work", "Work") + "," +
               Tab("mine", "p1_home", "a", "me", kNow, "https://example.com/mine", "Mine"),
           Label("mac", "Studio", "macos") + "," + Label("phone", "Pocket", "ios") + "," + Label("me", "This", "macos"));
  const Sections sections = ShownFrom(tree, {"mac", "phone"});
  Check(sections.size() == 2, "a section for each Space that has tabs of another device, none for the rest: " + std::to_string(sections.size()));
  const auto home = sections.find({kProfile, "home"});
  Check(home != sections.end() && home->second.groups.size() == 2 && home->second.count() == 3, "Home: two groups, three rows (this computer's own row is not one)");
  if (home != sections.end() && home->second.groups.size() == 2) {
    Check(home->second.groups[0].label == "Studio" && home->second.groups[1].label == "Pocket", "computers first, then phones");
    const Group& studio = home->second.groups[0];
    Check(studio.rows.size() == 2 && studio.rows[0].id == "b1" && studio.rows[1].id == "b2", "rows in the device's own order, not the tree's");
    Check(!studio.phone && home->second.groups[1].phone, "the phone is told from the computer");
    Check(!studio.stale && studio.updated_at == kNow - 100, "a device that was heard from today is not marked: its newest change is read across all its tabs, in every Space (Work's is the newest)");
  }
  Check(GroupOf(sections, "work", "Studio") && GroupOf(sections, "work", "Studio")->rows.size() == 1 && !GroupOf(sections, "work", "Pocket"), "Work has the computer's tab, and no group for the phone that has none there");
  Check(sections.find({kProfile, "unknown"}) == sections.end(), "a Space with no tabs of others has no section");
}

void LabelsAndFallbacks() {
  g_scenario = "labels";
  Check(LabelFor("Studio", "macos") == "Studio", "the label the device wrote");
  Check(LabelFor("", "macos") == "Computer" && LabelFor("", "windows") == "Computer" && LabelFor("", "linux") == "Computer", "no label on a desktop platform the protocol knows: Computer");
  Check(LabelFor("", "plan9") == "Another computer" && LabelFor("  ", "Macos") == "Another computer", "no label and a platform that is not known: Another computer");
  Check(LabelFor("", "ios") == "iPhone or iPad" && LabelFor("", "android") == "Android phone", "no label on a phone: the phone's word");
  Check(LabelFor("", "") == "Another computer", "no label and no platform: Another computer");
  Check(LabelFor("  \t\n ", "ios") == "iPhone or iPad", "a label of white space is none");
  Check(LabelFor("Line\none\ttwo   three", "macos") == "Line one two three", "control characters and runs of spaces become one space");
  const std::string long_name(100, 'x');
  Check(LabelFor(long_name, "macos").size() == kMaxLabelBytes, "cut at 64 bytes");
  std::string euros;  // 30 three-byte characters: 90 bytes
  for (int i = 0; i < 30; ++i) euros += "\xE2\x82\xAC";
  Check(LabelFor(euros, "macos").size() == 63, "a cut label ends at a whole character (21 of the 3-byte ones, not 64 bytes)");
  Check(RowTitle("A page", "https://example.com/a") == "A page" && RowTitle("", "https://example.com/a?x=1") == "example.com" && RowTitle("  ", "https://user:pw@example.org/") == "example.org" &&
            RowTitle("", "https://user:pw@example.org:8443/x") == "example.org:8443" && RowTitle("", "https://") == "" && RowTitle("", "not a url") == "",
        "a row with no title shows its site, never a user name or password");
  Check(RowAccessibleName("A page", "Studio") == "A page, on Studio", "a row reads as <title>, on <computer name>");
  Check(RowAccessibleName("A page", "Studio", "Nov 20") == "A page, on Studio, last updated Nov 20", "a row of a silent device says when it was heard of");
  Check(DeviceTooltip("Studio") == "Open on Studio" && DeviceTooltip("Studio", "Nov 20") == "Open on Studio, last updated Nov 20", "the device icon's words");
  Group mini, windows, unnamed, phone;
  mini.label = "Study Mac mini";
  windows.label = "Study Windows";
  unnamed.label = LabelFor("", "windows");
  phone.label = LabelFor("", "ios");
  Check(WhereText({mini}) == "On Study Mac mini", "one computer is named in the header");
  Check(WhereText({mini, windows}) == "On your other computers" && NamesText({mini, windows}) == "Study Mac mini, Study Windows", "several are named when the pointer rests on the header");
  Check(WhereText({unnamed}) == "On your other computers" && WhereText({phone}) == "On your other computers", "a device that wrote no name is not called \"Computer\" there");
  Check(CountText(1) == "1 tab" && CountText(2) == "2 tabs", "the count says what it counts");
  Check(SectionAccessibleName(false, WhereText({mini}), 3) == "On Study Mac mini, 3 tabs, collapsed" && SectionAccessibleName(true, "On your other computers", 1) == "On your other computers, 1 tab, expanded", "the section's name");
  Check(HeaderText(false, "On Study Mac mini") == "▸ On Study Mac mini" && HeaderText(true, "On your other computers") == "▾ On your other computers", "the header: ▸ closed, ▾ open");
  Check(StaleNote("Nov 20") == "last updated Nov 20", "the note on a silent device");
}

void TwoDevicesOneLabel() {
  g_scenario = "one label twice";
  // Two computers that kept the default label are told apart, by device id, in every Space.
  const std::string tree =
      Tree(Tab("a", "p1_home", "a", "m-b", kNow, "https://example.com/a", "A") + "," + Tab("b", "p1_home", "a", "m-a", kNow, "https://example.com/b", "B") + "," +
               Tab("c", "p1_work", "a", "m-b", kNow, "https://example.com/c", "C") + "," + Tab("d", "p1_work", "a", "p-1", kNow, "https://example.com/d", "D"),
           Label("m-a", "Computer", "macos") + "," + Label("m-b", "Computer", "windows") + "," + Label("p-1", "Computer", "ios"));
  const Sections sections = ShownFrom(tree, {"m-a", "m-b", "p-1"});
  Check(GroupOf(sections, "home", "Computer (1)") && GroupOf(sections, "home", "Computer (1)")->device == "m-a" && GroupOf(sections, "home", "Computer (2)") &&
            GroupOf(sections, "home", "Computer (2)")->device == "m-b",
        "the same label on two computers is numbered by device id");
  Check(GroupOf(sections, "work", "Computer (2)") && GroupOf(sections, "work", "Computer (2)")->device == "m-b", "the same number in another Space, though m-a has no tab there");
  Check(GroupOf(sections, "work", "Computer (3)") && GroupOf(sections, "work", "Computer (3)")->phone, "a phone with the same label is numbered too");
  // A label that is alone is not numbered, and one that is hidden does not count.
  const Sections alone = ShownFrom(tree, {"m-a", "p-1"});
  Check(GroupOf(alone, "home", "Computer (1)") && !GroupOf(alone, "home", "Computer"), "two labels shown: both numbered");
  const Sections one = ShownFrom(tree, {"m-a"});
  Check(GroupOf(one, "home", "Computer") && GroupOf(one, "home", "Computer")->device == "m-a" && one.size() == 1, "one label shown: not numbered");
}

void WhoIsHidden() {
  g_scenario = "hidden devices";
  const std::string tab = Tab("a", "p1_home", "a", "mac", kNow - 1000, "https://example.com/a", "A");
  const std::string tree = Tree(tab, Label("mac", "Studio", "macos"));
  Check(ShownFrom(tree, {"mac"}).size() == 1, "an active member's tabs are shown");
  Check(ShownFrom(tree, {}).empty() && ShownFrom(tree, {"other"}).empty(), "a device that is not an active member is hidden (revoked, or never a member)");
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  NodeIds ids;
  Check(Build(other, ids, std::nullopt, kNow).empty(), "membership that could not be read hides everything: nothing is shown for a device not known to belong");
  Check(ShownFrom(Tree("", ""), {"mac"}).empty(), "no tabs at all: no section");
}

void SilentDevices() {
  g_scenario = "silent devices";
  const auto at_age = [&](int64_t days, int64_t extra_ms = 0) {
    return ShownFrom(Tree(Tab("a", "p1_home", "a", "mac", kNow - days * kDayMs - extra_ms, "https://example.com/a", "A"), Label("mac", "Studio", "macos")), {"mac"});
  };
  Check(!at_age(0).empty() && !GroupOf(at_age(0), "home", "Studio")->stale, "heard from just now");
  Check(!GroupOf(at_age(13, 23 * 3600 * 1000), "home", "Studio")->stale, "13 days and 23 hours: not yet marked");
  Check(GroupOf(at_age(14), "home", "Studio") && GroupOf(at_age(14), "home", "Studio")->stale, "14 days: marked \"last updated\"");
  Check(GroupOf(at_age(89), "home", "Studio") && GroupOf(at_age(89), "home", "Studio")->stale && GroupOf(at_age(89), "home", "Studio")->updated_at == kNow - 89 * kDayMs, "89 days: marked, with its date");
  Check(at_age(90).empty(), "90 days: hidden");
  Check(at_age(400).empty(), "a year: hidden");
  Check(SilenceOf(0, kNow) == Silence::kActive, "no time known: shown as it is, never hidden");
  Check(SilenceOf(kNow + 5 * kDayMs, kNow) == Silence::kActive, "a time in the future (a clock that is off) is not silence");
  // The silence is the device's, not the Space's: a tab changed recently in another Space keeps the old tab of this one alive.
  const std::string tree = Tree(Tab("old", "p1_home", "a", "mac", kNow - 60 * kDayMs, "https://example.com/old", "Old") + "," + Tab("new", "p1_work", "a", "mac", kNow - 1000, "https://example.com/new", "New"),
                                Label("mac", "Studio", "macos"));
  const Sections sections = ShownFrom(tree, {"mac"});
  Check(GroupOf(sections, "home", "Studio") && !GroupOf(sections, "home", "Studio")->stale, "the device's newest change in any Space is its silence");
  // A phone that has been away 20 days sits beside a computer that has not.
  const std::string both = Tree(Tab("a", "p1_home", "a", "mac", kNow - 1000, "https://example.com/a", "A") + "," + Tab("b", "p1_home", "a", "phone", kNow - 20 * kDayMs, "https://example.com/b", "B"),
                                Label("mac", "Studio", "macos") + "," + Label("phone", "Pocket", "ios"));
  const Sections two = ShownFrom(both, {"mac", "phone"});
  Check(GroupOf(two, "home", "Studio") && !GroupOf(two, "home", "Studio")->stale && GroupOf(two, "home", "Pocket") && GroupOf(two, "home", "Pocket")->stale, "each device on its own time");
}

void WhatCanBeOpened() {
  g_scenario = "openable rows";
  Check(IsOpenable("https://example.com/a") && IsOpenable("http://example.com/") && !IsOpenable("file:///etc/hosts") && !IsOpenable("chrome://settings") && !IsOpenable("javascript:alert(1)") &&
            !IsOpenable("data:text/html,x") && !IsOpenable("https://") && !IsOpenable("") && !IsOpenable("HTTPS-not://x"),
        "only http and https pages are offered");
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A") + "," + Tab("b", "p1_home", "b", "mac", kNow, "file:///private/x", "File") + "," +
                                    Tab("c", "p1_home", "c", "mac", kNow, "javascript:alert(1)", "Script"),
                                Label("mac", "Studio", "macos"));
  const Sections sections = ShownFrom(tree, {"mac"});
  Check(sections.size() == 1 && GroupOf(sections, "home", "Studio")->rows.size() == 1 && GroupOf(sections, "home", "Studio")->rows[0].id == "a", "a row that is not a web page is never listed");
  const Sections none = ShownFrom(Tree(Tab("b", "p1_home", "b", "mac", kNow, "file:///private/x", "File"), Label("mac", "Studio", "macos")), {"mac"});
  Check(none.empty(), "a device with nothing openable makes no section (nor a group)");
}

void SpaceMapping() {
  g_scenario = "Space mapping";
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A") + "," + Tab("b", "p1_work", "a", "mac", kNow, "https://example.com/b", "B"), Label("mac", "Studio", "macos"));
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  // A Space the browser published under a phone's id: the Hub's "p1_work" is this computer's Space "w-local" (NodeIds::Keep).
  NodeIds ids;
  ids.Keep(kProfile, "w-local", "p1_work");
  const Sections sections = Build(other, ids, std::set<std::string>{"mac"}, kNow);
  Check(sections.count({kProfile, "w-local"}) == 1 && sections.count({kProfile, "work"}) == 0 && sections.count({kProfile, "home"}) == 1 && sections.size() == 2,
        "the Hub's Space goes to the Space this computer has for it (a bound one by its binding, the rest by the id the browser made), and never to the Hub's id as it is when that is bound");
  // A Space of another Profile's name (the Hub's id has another Profile's prefix) is no Space of this one.
  const std::string stray = "{\"ok\":true,\"state\":{\"nodes\":[" + Node("p2", "profile", "root", "i") + "," + Node("other_home", "space", "p2", "i") + "," +
                            Tab("x", "other_home", "a", "mac", kNow, "https://example.com/x", "X") + "],\"collections\":{}}}";
  std::vector<crescent::sync::OtherSpaceTabs> strays;
  crescent::sync::HubNodesOfAnswer(stray, "me", &strays);
  const Sections elsewhere = Build(strays, NodeIds(), std::set<std::string>{"mac"}, kNow);
  Check(elsewhere.empty(), "a Space whose Hub id does not read as one of its Profile's shows nothing here");
}

void UrlsAreCanonical() {
  g_scenario = "canonical addresses";
  // Parsed once: a web page without a user name or password, in the spelling Chromium gives it; anything else has none.
  Check(CanonicalUrl("https://user:secret@example.com/path?q=1#frag") == "https://example.com/path?q=1#frag", "a user name and password are removed, the rest as it was");
  Check(CanonicalUrl("https://user@example.com/") == "https://example.com/" && CanonicalUrl("http://:secret@example.com:8080/a") == "http://example.com:8080/a", "a user name alone, a password alone: both removed, the port stays");
  Check(CanonicalUrl("HTTPS://EXAMPLE.com") == "https://example.com/", "the scheme and host in lower case, a path given");
  Check(CanonicalUrl("https://example.com/a@b") == "https://example.com/a@b", "an @ in the path is not a sign-in");
  Check(CanonicalUrl("https://example.com/\xE2\x82\xAC") == "https://example.com/%E2%82%AC", "a character outside ASCII in the path is escaped as the browser does");
  Check(CanonicalUrl("https://a_b.example.com/x") == "https://a_b.example.com/x" && CanonicalUrl("https://192.0.2.1:8080/") == "https://192.0.2.1:8080/" && CanonicalUrl("https://[2001:db8::1]/a") == "https://[2001:db8::1]/a",
        "a host with an underscore, a number and an IPv6 address are hosts");
  Check(CanonicalUrl("https://m\xC3\xBCnchen.example/") == "https://xn--mnchen-3ya.example/", "an international name is spelled in punycode, and is a host");
  for (const char* bad : {"", "https://", "http://", "https://exa mple.com/", "https://exa%20mple.com/", "https://example .com/", "https://exa<mple.com/", "https://exa\"mple.com/", "javascript:alert(1)", "file:///etc/hosts", "chrome://settings", "data:text/html,x", "ftp://example.com/",
                          "view-source:https://example.com/", "blob:https://example.com/id", "example.com", "HTTPS-not://x", "https://user:secret@/"}) {
    Check(CanonicalUrl(bad).empty() && !IsOpenable(bad), std::string("not a web page with a host, so no row: \"") + bad + "\"");
  }
  Check(CanonicalUrl(std::string(9000, 'x')).empty() && CanonicalUrl("https://example.com/" + std::string(9000, 'x')).empty(), "an address of more than 8192 bytes is none");
  // In a result, a row has only the canonical address; the one that has none is not listed, and what the device published (user name, password) is nowhere in it.
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://user:secret@example.com/a?x=1", "A") + "," + Tab("b", "p1_home", "b", "mac", kNow, "https://", "Broken") + "," +
                                    Tab("c", "p1_home", "c", "mac", kNow, "https://:secret@/c", "No host") + "," + Tab("d", "p1_home", "d", "mac", kNow, "HTTPS://Example.ORG", ""),
                                Label("mac", "Studio", "macos"));
  const Sections sections = ShownFrom(tree, {"mac"});
  const Group* studio = GroupOf(sections, "home", "Studio");
  Check(studio && studio->rows.size() == 2 && studio->rows[0].id == "a" && studio->rows[0].url == "https://example.com/a?x=1" && studio->rows[1].id == "d" && studio->rows[1].url == "https://example.org/",
        "rows keep only the canonical address; malformed ones are not listed");
  bool leaked = false;
  for (const auto& [key, section] : sections) {
    for (const Group& group : section.groups) {
      for (const Row& row : group.rows) leaked = leaked || row.url.find("secret") != std::string::npos || row.url.find('@') != std::string::npos;
    }
  }
  Check(!leaked, "no row holds a user name or a password");
  Check(studio && RowTitle(studio->rows[1].title, studio->rows[1].url) == "example.org", "a row with no title says the site of the canonical address");
}

void LabelsAreUnique() {
  g_scenario = "unique labels";
  const auto of = [](std::initializer_list<std::pair<const char*, const char*>> devices) {
    std::map<std::string, std::string> in;
    for (const auto& [device, label] : devices) in[device] = label;
    return UniqueLabels(in);
  };
  auto one = of({{"a", "Studio"}, {"b", "Studio"}, {"c", "Studio (1)"}});
  Check(one["a"] == "Studio (2)" && one["b"] == "Studio (3)" && one["c"] == "Studio (1)", "two \"Studio\" and a literal \"Studio (1)\": the literal keeps its heading, the others are numbered around it");
  one = of({{"a", "Studio"}, {"b", "Desk"}});
  Check(one["a"] == "Studio" && one["b"] == "Desk", "labels that are alone are not numbered");
  one = of({{"x", "Computer"}, {"a", "Computer"}, {"m", "Computer"}});
  Check(one["a"] == "Computer (1)" && one["m"] == "Computer (2)" && one["x"] == "Computer (3)", "numbered in order of device id, whatever the order they came in");
  one = of({{"a", "Studio"}, {"b", "Studio"}, {"c", "Studio (1)"}, {"d", "Studio (1)"}});
  std::set<std::string> distinct;
  for (const auto& [device, label] : one) distinct.insert(label);
  Check(distinct.size() == 4, "two pairs, one numbered into the other's headings: four different headings");
  one = of({{"a", "Studio"}, {"b", "Studio"}, {"c", "Studio (1)"}, {"d", "Studio (2)"}, {"e", "Studio (3)"}});
  distinct.clear();
  for (const auto& [device, label] : one) distinct.insert(label);
  Check(distinct.size() == 5 && one["c"] == "Studio (1)" && one["d"] == "Studio (2)" && one["e"] == "Studio (3)" && one["a"] == "Studio (4)" && one["b"] == "Studio (5)", "every literal heading is kept, and the duplicates take the next free numbers");
  // In a result: the headings of one Space differ, and a computer with no label is "Computer" (a desktop platform) or "Another computer" (an unknown one).
  const std::string tree = Tree(Tab("a", "p1_home", "a", "m-a", kNow, "https://example.com/a", "A") + "," + Tab("b", "p1_home", "a", "m-b", kNow, "https://example.com/b", "B") + "," +
                                    Tab("c", "p1_home", "a", "m-c", kNow, "https://example.com/c", "C") + "," + Tab("d", "p1_home", "a", "m-d", kNow, "https://example.com/d", "D"),
                                Label("m-a", "Studio", "macos") + "," + Label("m-b", "Studio", "macos") + "," + Label("m-c", "Studio (1)", "windows") + "," + Label("m-d", "", "linux"));
  const Sections sections = ShownFrom(tree, {"m-a", "m-b", "m-c", "m-d"});
  std::set<std::string> headings;
  size_t groups = 0;
  if (sections.count({kProfile, "home"})) {
    for (const Group& group : sections.at({kProfile, "home"}).groups) {
      headings.insert(group.label);
      ++groups;
    }
  }
  Check(groups == 4 && headings == std::set<std::string>({"Studio (1)", "Studio (2)", "Studio (3)", "Computer"}), "four computers, four different headings, the blank label is \"Computer\"");
}

void OnlyLinkedProfiles() {
  g_scenario = "linked Profiles only";
  const std::string tree = "{\"ok\":true,\"state\":{\"nodes\":[" + Node("p1", "profile", "root", "i") + "," + Node("p1_home", "space", "p1", "i") + "," + Node("p2", "profile", "root", "j") + "," +
                           Node("p2_home", "space", "p2", "i") + "," + Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A") + "," + Tab("b", "p2_home", "a", "mac", kNow, "https://example.com/b", "B") +
                           "],\"collections\":{}}}";
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  NodeIds ids;
  const std::set<std::string> members = {"mac"};
  Check(Build(other, ids, members, kNow).size() == 2, "with no list of linked Profiles: every Profile that has a mapping");
  const LinkedFolders only_first = {{"p1", {"folder-a"}}};
  const Sections linked = Build(other, ids, members, kNow, &only_first);
  Check(linked.size() == 1 && linked.count({"p1", "home"}) == 1, "only the Profile that is linked is shown");
  const LinkedFolders none;
  Check(Build(other, ids, members, kNow, &none).empty(), "nothing linked: nothing shown");
  const LinkedFolders no_folder = {{"p1", {}}};
  Check(Build(other, ids, members, kNow, &no_folder).empty(), "a link with no folder is no link: nothing shown");
  // A computer whose only rows are in a Profile that is not linked takes no number and no heading from it.
  const std::string two = "{\"ok\":true,\"state\":{\"nodes\":[" + Node("p1", "profile", "root", "i") + "," + Node("p1_home", "space", "p1", "i") + "," + Node("p2", "profile", "root", "j") + "," +
                          Node("p2_home", "space", "p2", "i") + "," + Tab("a", "p1_home", "a", "m-a", kNow, "https://example.com/a", "A") + "," + Tab("b", "p2_home", "a", "m-b", kNow, "https://example.com/b", "B") +
                          "],\"collections\":{\"devices\":{" + Label("m-a", "Studio", "macos") + "," + Label("m-b", "Studio", "macos") + "}}}}";
  other.clear();
  crescent::sync::HubNodesOfAnswer(two, "me", &other);
  const Sections one = Build(other, ids, std::set<std::string>{"m-a", "m-b"}, kNow, &only_first);
  Check(one.size() == 1 && one.begin()->second.groups.size() == 1 && one.begin()->second.groups[0].label == "Studio", "a hidden computer is not counted when the others are told apart");
}

void LinkedFolderIsPartOfTheLookup() {
  g_scenario = "linked folder";
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A"), Label("mac", "Studio", "macos"));
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  NodeIds ids;
  const std::set<std::string> members = {"mac"};
  // The computer that hosts the Hub has no links: its sections name no folder and any Profile with the id may show them.
  const Sections host = Build(other, ids, members, kNow);
  Check(host.size() == 1 && host.begin()->second.folders.empty() && FolderMayShow(host.begin()->second, "any-folder") && FolderMayShow(host.begin()->second, ""), "the Hub computer's section is for any folder");
  // A joined computer's section is for the folder linked to the Hub's Profile, and for no other folder with the same prefs and Spaces.
  const LinkedFolders links = {{"p1", {"folder-a"}}};
  const Sections joined = Build(other, ids, members, kNow, &links);
  Check(joined.size() == 1 && joined.begin()->second.folders == std::set<std::string>{"folder-a"}, "the section names the folder it is linked in");
  const Section& section = joined.begin()->second;
  Check(FolderMayShow(section, "folder-a"), "the linked folder shows it");
  Check(!FolderMayShow(section, "folder-b") && !FolderMayShow(section, "") && !FolderMayShow(section, "Folder-A"), "a Profile restored into another folder, with the same prefs and Spaces, shows nothing and acts on nothing");
  // Two folders linked to one Hub Profile (a rejoin that linked both): both show it.
  const LinkedFolders two = {{"p1", {"folder-a", "folder-b"}}};
  const Sections both = Build(other, ids, members, kNow, &two);
  Check(both.size() == 1 && FolderMayShow(both.begin()->second, "folder-a") && FolderMayShow(both.begin()->second, "folder-b") && !FolderMayShow(both.begin()->second, "folder-c"), "every folder linked to the Profile shows it, no other");
  // A change of the link is a change of the section (the store compares sections, so a window redraws).
  const LinkedFolders moved = {{"p1", {"folder-b"}}};
  Check(Build(other, ids, members, kNow, &moved) != joined, "relinked in another folder: not the same section");
}

void ListedMeansOpenable() {
  g_scenario = "listed means openable";
  // An address that is short as given but longer once spelled canonically (each character outside ASCII becomes nine bytes) is no row: it would be listed and then refused by every action.
  std::string expands = "https://example.com/";
  for (int i = 0; i < 2700; ++i) expands += "\xE2\x82\xAC";  // 8100 bytes + 20: under the limit as given, about 24000 as spelled
  Check(expands.size() <= kMaxUrlBytes, "the test address is within the limit as given");
  Check(CanonicalUrl(expands).empty() && !IsOpenable(expands), "more than the limit once spelled canonically: no address");
  std::string fits = "https://example.com/";
  for (int i = 0; i < 800; ++i) fits += "\xE2\x82\xAC";  // about 7200 bytes spelled
  Check(!CanonicalUrl(fits).empty() && CanonicalUrl(fits).size() <= kMaxUrlBytes, "one that stays within the limit as spelled is an address");
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A") + "," + Tab("b", "p1_home", "b", "mac", kNow, expands, "Expands") + "," + Tab("c", "p1_home", "c", "mac", kNow, fits, "Fits"),
                                Label("mac", "Studio", "macos"));
  const Sections sections = ShownFrom(tree, {"mac"});
  const Group* group = GroupOf(sections, "home", "Studio");
  Check(group && group->rows.size() == 2 && group->rows[0].id == "a" && group->rows[1].id == "c", "the row whose address expands past the limit is not listed, the others are");
  bool all_openable = group != nullptr;
  for (const Row& row : group ? group->rows : std::vector<Row>()) all_openable = all_openable && IsOpenable(row.url) && CanonicalUrl(row.url) == row.url;
  Check(all_openable, "every row that is listed is openable as listed, and its address is its own canonical address (the click and the menu ask the same)");
}

void ReadsBelongToTheirPairing() {
  g_scenario = "pairing generation";
  Check(ReadIsCurrent(3, 3), "a read asked under the pairing that is still open is taken");
  Check(!ReadIsCurrent(3, 4) && !ReadIsCurrent(4, 3) && !ReadIsCurrent(0, 1), "a read asked under a pairing that has closed since is not");
}

void MembershipOfEveryRead() {
  g_scenario = "membership of every read";
  // A read of the pairing that is open applies its membership whether or not its tree can be applied; one of a closed pairing applies nothing.
  Check(FeedUpdateOf(true, true, true) == FeedUpdate::kRowsAndMembers, "a read with its tree, with no Space moving: rows and membership");
  Check(FeedUpdateOf(true, false, true) == FeedUpdate::kMembersOnly, "a read whose tree could not be read still applies its membership");
  Check(FeedUpdateOf(true, true, false) == FeedUpdate::kMembersOnly, "a read that arrives while a Space is being moved still applies its membership");
  Check(FeedUpdateOf(true, false, false) == FeedUpdate::kMembersOnly, "no tree and a Space moving: membership");
  Check(FeedUpdateOf(false, true, true) == FeedUpdate::kNothing && FeedUpdateOf(false, false, false) == FeedUpdate::kNothing, "a read of a pairing that has closed applies nothing");
  // What a members-only update does to rows already kept: a membership that could not be read hides every device, a new one hides those that left.
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A") + "," + Tab("b", "p1_home", "b", "phone", kNow, "https://example.com/b", "B"),
                                Label("mac", "Studio", "macos") + "," + Label("phone", "Pocket", "ios"));
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  NodeIds ids;
  const std::optional<std::set<std::string>> both = std::set<std::string>{"mac", "phone"};
  const std::optional<std::set<std::string>> only_mac = std::set<std::string>{"mac"};
  Check(Build(other, ids, both, kNow).size() == 1 && Build(other, ids, both, kNow).begin()->second.count() == 2, "both devices show while both are members");
  Check(Build(other, ids, only_mac, kNow).begin()->second.count() == 1, "a device that left is hidden by the membership alone");
  Check(Build(other, ids, std::nullopt, kNow).empty(), "a membership that could not be read hides every row kept");
}

void AgeChangesWithNoNewRead() {
  g_scenario = "age boundaries";
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A") + "," + Tab("b", "p1_home", "a", "phone", kNow - 5 * kDayMs, "https://example.com/b", "B"),
                                Label("mac", "Studio", "macos") + "," + Label("phone", "Pocket", "ios"));
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  const std::optional<std::set<std::string>> members = std::set<std::string>{"mac", "phone"};
  NodeIds ids;
  // The same read, later: nothing is read again, and the rows age.
  const auto groups_at = [&](int64_t now) {
    const Sections sections = Build(other, ids, members, now);
    const auto found = sections.find({kProfile, "home"});
    return found == sections.end() ? std::vector<Group>() : found->second.groups;
  };
  Check(groups_at(kNow).size() == 2 && !groups_at(kNow)[0].stale && !groups_at(kNow)[1].stale, "now: both shown, neither marked");
  const std::optional<int64_t> next = NextAgeChange(other, members, kNow);
  Check(next && *next == kNow - 5 * kDayMs + kStaleAfterDays * kDayMs, "the next change is the phone turning \"last updated\" 14 days after its newest change: " + std::to_string(next.value_or(-1)));
  Check(groups_at(*next - 1)[1].stale == false && groups_at(*next).size() == 2 && groups_at(*next)[1].stale, "at that moment (and not a millisecond before) the phone is marked");
  const std::optional<int64_t> mac_stale = NextAgeChange(other, members, *next);
  Check(mac_stale && *mac_stale == kNow + kStaleAfterDays * kDayMs && groups_at(*mac_stale)[0].stale && !groups_at(*mac_stale - 1)[0].stale, "then the computer's own 14 days come");
  const std::optional<int64_t> hide = NextAgeChange(other, members, *mac_stale);
  Check(hide && *hide == kNow - 5 * kDayMs + kHiddenAfterDays * kDayMs, "then the phone is hidden at 90 days");
  Check(groups_at(*hide - 1).size() == 2 && groups_at(*hide).size() == 1 && groups_at(*hide)[0].device == "mac" && groups_at(*hide)[0].stale, "at that moment the phone is gone and the computer stays, marked");
  const std::optional<int64_t> mac_hidden = NextAgeChange(other, members, *hide);
  Check(mac_hidden && *mac_hidden == kNow + kHiddenAfterDays * kDayMs && groups_at(*mac_hidden - 1).size() == 1 && groups_at(*mac_hidden).empty(), "and last the computer's own 90 days: nothing is left");
  Check(!NextAgeChange(other, members, kNow + kHiddenAfterDays * kDayMs + 1), "when every device is hidden there is no next change");
  Check(!NextAgeChange(other, std::nullopt, kNow), "membership not known: nothing is shown, so nothing changes with time");
  Check(!NextAgeChange(other, std::set<std::string>{}, kNow) && NextAgeChange(other, std::set<std::string>{"phone"}, kNow) == next, "a device that is not a member has no turn");
  Check(!NextAgeChange({}, members, kNow), "no rows: no next change");
  // A device with no time known, or one in the future, never ages.
  const std::string bare = Tree(Node("t", "tab", "today:p1_home", "a", "\"content\":{\"url\":\"https://example.com/t\",\"title\":\"T\"},\"held\":{\"device\":\"mac\"}"), Label("mac", "Studio", "macos"));
  other.clear();
  crescent::sync::HubNodesOfAnswer(bare, "me", &other);
  Check(!NextAgeChange(other, members, kNow), "a device the Hub gives no time for has no next change");
}

}  // namespace

// The computer that hosts the Hub binds each Hub Profile to the one folder it is read in; two folders that claim one id (a restored copy) bind it to neither.
void HostBindsProfilesToFolders() {
  g_scenario = "host links";
  using Claims = std::map<std::string, std::set<std::string>>;
  const std::map<std::string, std::string> known = {{"p1", "folder-a"}, {"p2", "folder-c"}};
  // One folder each: bound to it.
  LinkedFolders links = HostLinks(known, Claims{{"p1", {"folder-a"}}, {"p2", {"folder-c"}}});
  Check(links.size() == 2 && links["p1"] == std::set<std::string>{"folder-a"} && links["p2"] == std::set<std::string>{"folder-c"}, "each Hub Profile is bound to the folder it is read in");
  // A restored copy carries the id of the original: two folders claim p1, and neither is the Hub's Profile.
  links = HostLinks(known, Claims{{"p1", {"folder-a", "folder-copy"}}, {"p2", {"folder-c"}}});
  Check(links.count("p1") == 0 && links.count("p2") == 1, "an id two folders claim is bound to none; the other Profile is not touched by it");
  // The folder the host last read the id in counts as a claim too: a copy that is the only one loaded now is still not taken for the Profile.
  links = HostLinks(known, Claims{{"p1", {"folder-copy"}}});
  Check(links.count("p1") == 0, "the known folder and the copy's folder disagree: nothing is bound");
  // A Profile not loaded now is still bound by what the host last read.
  links = HostLinks(known, Claims{});
  Check(links.size() == 2 && links["p1"] == std::set<std::string>{"folder-a"}, "a Profile that is not loaded now keeps the folder it was read in");
  // A claim with no host record (a Profile never published yet) is bound when it is the only one.
  links = HostLinks({}, Claims{{"p9", {"folder-z"}}, {"", {"folder-y"}}});
  Check(links.size() == 1 && links["p9"] == std::set<std::string>{"folder-z"}, "an id claimed by one folder with no record is bound to it; an empty id is bound to nothing");
  links = HostLinks({{"p1", ""}}, Claims{});
  Check(links.empty(), "a record with no folder binds nothing");
  // Through Build: the original's folder shows the section and the copy's does not; with the id ambiguous nothing is shown anywhere.
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A"), Label("mac", "Studio", "macos"));
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  NodeIds ids;
  const std::set<std::string> members = {"mac"};
  const LinkedFolders owner = HostLinks({{"p1", "folder-a"}}, Claims{{"p1", {"folder-a"}}});
  const Sections shown = Build(other, ids, members, kNow, &owner);
  Check(shown.size() == 1 && FolderMayShow(shown.begin()->second, "folder-a") && !FolderMayShow(shown.begin()->second, "folder-copy"),
        "the original's folder shows the section; a copy with the same id, prefs and Spaces shows nothing and opens nothing");
  const LinkedFolders ambiguous = HostLinks({{"p1", "folder-a"}}, Claims{{"p1", {"folder-a", "folder-copy"}}});
  Check(Build(other, ids, members, kNow, &ambiguous).empty(), "two folders claiming one Hub Profile: nothing is shown");
}

// What an incomplete pull of a joined computer does to the others' rows: its membership is read and applied, and the rows stay as they were read.
void IncompletePullMembership() {
  g_scenario = "incomplete pull";
  Check(MembersReadAfterPull(false), "a pull that stopped short still reads the replica's members");
  Check(!MembersReadAfterPull(true), "a pull that found this computer removed reads nothing of the others");
  Check(FeedUpdateOf(true, false, false) == FeedUpdate::kMembersOnly, "the members of a read with no tree are applied, and no rows are replaced");
  // The members the replica has after applying a revocation hide the revoked computer's rows, which the same pull could not replace.
  const std::string tree = Tree(Tab("a", "p1_home", "a", "mac", kNow, "https://example.com/a", "A") + "," + Tab("b", "p1_home", "b", "phone", kNow, "https://example.com/b", "B"),
                                Label("mac", "Studio", "macos") + "," + Label("phone", "Pocket", "ios"));
  std::vector<crescent::sync::OtherSpaceTabs> other;
  crescent::sync::HubNodesOfAnswer(tree, "me", &other);
  NodeIds ids;
  Check(Build(other, ids, std::set<std::string>{"mac", "phone"}, kNow).begin()->second.count() == 2, "both show before the revocation");
  Check(Build(other, ids, std::set<std::string>{"mac"}, kNow).begin()->second.count() == 1, "after the revocation the revoked computer's rows are gone from what is shown");
}

// A row menu that is open while the section changes.
void MenuOpenWhileTheSectionChanges() {
  g_scenario = "menu open";
  Check(RefreshOf(false, false) == MenuRefresh::kNothing, "nothing differs, no menu: nothing is done");
  Check(RefreshOf(true, false) == MenuRefresh::kNothing, "nothing differs, a menu open: the menu is left alone");
  Check(RefreshOf(false, true) == MenuRefresh::kRedraw, "it differs and no menu is open: drawn again at once");
  Check(RefreshOf(true, true) == MenuRefresh::kHideAndDismissMenu, "it differs while a menu is open: hidden now and the menu dismissed, drawn again when the menu has gone");
}

#endif  // CRESCENT_RULES_ONLY

// The computer that hosts the Hub shows nothing until the first claim scan of every Profile folder has finished: an unloaded Profile that has not been read yet claims no id, so a restored copy of
// the loaded Profile would go unseen and the loaded one would be taken as the only owner (P2: rows shown while two folders claim one id).
void HostShowsNothingBeforeTheFirstScan() {
  g_scenario = "host waits for the first claim scan";
  const std::map<std::string, std::string> known = {{"p1", "folder-a"}};
  // Only the loaded folder is seen: this is what the claims look like BEFORE the unloaded copy has been read.
  const IdClaims loaded_only = {{"p1", {"folder-a"}}};
  Check(!HostLinksOnceScanned(false, known, loaded_only).has_value(), "before the first scan finished: no links at all (nothing is shown), whatever the claims say");
  Check(!HostLinksOnceScanned(false, {}, {}).has_value(), "before the first scan, with nothing known or claimed: still nothing");
  const std::optional<LinkedFolders> scanned = HostLinksOnceScanned(true, known, loaded_only);
  Check(scanned && scanned->size() == 1 && scanned->at("p1") == std::set<std::string>{"folder-a"}, "after the scan, one claimant: bound to its folder");
  // The scan found the restored copy: the same id in a second folder.
  const std::optional<LinkedFolders> two = HostLinksOnceScanned(true, known, IdClaims{{"p1", {"folder-a", "folder-copy"}}});
  Check(two && two->empty(), "after the scan found a second folder claiming the id: bound to none, so nothing is shown for it");
  Check(HostLinksOnceScanned(true, known, loaded_only) == HostLinks(known, loaded_only), "a finished scan gives exactly the links HostLinks gives");
}

void ClaimsChangeProjectsAgain() {
  g_scenario = "claims reproject";
  const IdClaims one = {{"p1", {"folder-a"}}};
  const IdClaims two = {{"p1", {"folder-a", "folder-copy"}}};
  Check(!ReprojectOnClaims(false, false, one, one), "before the first scan finished nothing is projected, however the claims move");
  Check(!ReprojectOnClaims(false, false, one, two), "claims that change before the first scan finished: still nothing to project");
  Check(ReprojectOnClaims(false, true, one, one), "the first scan has just finished: the rows are projected, though the claims did not change");
  Check(ReprojectOnClaims(false, true, {}, one), "the first scan has just finished and the claims appeared: projected");
  Check(ReprojectOnClaims(true, true, one, two), "after the first scan, a second folder claims the id: projected again (the rows go)");
  Check(ReprojectOnClaims(true, true, two, one), "after the first scan, the copy is gone: projected again (the rows return)");
  Check(ReprojectOnClaims(true, true, one, {}), "after the first scan, the only claimant is gone: projected again");
  Check(!ReprojectOnClaims(true, true, one, one), "after the first scan, claims that did not change: nothing is redone");
  Check(!ReprojectOnClaims(true, true, {}, {}), "no claims before or after: nothing is redone");
  // The claims stop being known (a folder's Preferences cannot be read now): the rows already shown must go, though who claims what did not change; and they return when it is known again.
  Check(ReprojectOnClaims(true, false, one, one), "the claims were known and a folder is now unreadable: projected again, so the section is hidden");
  Check(ReprojectOnClaims(false, true, one, one), "an unreadable folder has been read: projected again, so the rows return");
  Check(!ReprojectOnClaims(false, false, one, two), "the claims are still not known, whatever moves: nothing to project");
}

// A failed read of a folder's Preferences is not "no claim" (P1): a restored copy that cannot be read for a while must keep the section hidden, and a later scan must read it again even though its
// modification time did not change when the permission was given back.
void AFailedReadIsNeverNoClaim() {
  g_scenario = "failed claim reads";
  Check(ClaimIsKnown(ClaimRead::kRead) && ClaimIsKnown(ClaimRead::kNoFile), "a file that was read, or that does not exist, is a known claim result");
  Check(!ClaimIsKnown(ClaimRead::kUnreadable) && !ClaimIsKnown(ClaimRead::kNotRead), "a file that exists but could not be read or parsed, or one not read yet, is not known");
  Check(!ReadClaimAgain(ClaimRead::kRead, /*file_unchanged=*/true), "a known read of a file that has not changed is not repeated");
  Check(ReadClaimAgain(ClaimRead::kRead, false), "a known read of a file that has changed is repeated");
  Check(ReadClaimAgain(ClaimRead::kUnreadable, /*file_unchanged=*/true), "a failed read is repeated by the next scan though the modification time is the same (a permission given back does not change it)");
  Check(ReadClaimAgain(ClaimRead::kNotRead, true) && ReadClaimAgain(ClaimRead::kNoFile, false), "a folder not read yet, and one whose file has appeared, are read");

  // A file atomically put in the place of the one that was read, with the same modification time and size, is another file (P2): its claim is read, not the old one's.
  FileStamp read;
  read.valid = true;
  read.modified_us = 1700000000123456;
  read.changed_s = 1700000000;
  read.size = 4096;
  read.device = 16777234;
  read.file_number = 8812345;
  read.has_identity = true;
  Check(FileUnchanged(read, read), "the same file, in the same state, is unchanged");
  FileStamp replaced = read;
  replaced.file_number = read.file_number + 1;  // a different file with the same size and time (a rename over it)
  Check(!FileUnchanged(read, replaced) && ReadClaimAgain(ClaimRead::kRead, FileUnchanged(read, replaced)), "a replacement with the same size and modification time is a different file, and is read again");
  FileStamp other_volume = read;
  other_volume.device = read.device + 1;
  Check(!FileUnchanged(read, other_volume), "the same file number on another device is not the same file");
  FileStamp touched = read;
  touched.modified_us += 1;
  FileStamp grown = read;
  grown.size += 1;
  FileStamp rewritten = read;
  rewritten.changed_s += 1;  // rewritten in place, the modification time put back
  Check(!FileUnchanged(read, touched) && !FileUnchanged(read, grown) && !FileUnchanged(read, rewritten), "a changed modification time, size, or status change time is a changed file");
  FileStamp no_identity = read;
  no_identity.has_identity = false;
  Check(!FileUnchanged(no_identity, no_identity) && !FileUnchanged(read, no_identity) && !FileUnchanged(no_identity, read), "a stamp without an identity is never unchanged: the system gave no way to tell a replacement");
  Check(!FileUnchanged(FileStamp(), read) && !FileUnchanged(FileStamp(), FileStamp()), "a file never stamped is read");

  const std::map<std::string, std::string> known = {{"p1", "folder-a"}};
  IdClaims claims = {{"p1", {"folder-a"}}};  // the loaded Profile
  std::set<std::string> unknown;
  AddFolderClaim("folder-copy", ClaimRead::kUnreadable, "", &claims, &unknown);  // the restored copy, its Preferences not readable yet
  Check(unknown == std::set<std::string>{"folder-copy"} && claims == IdClaims{{"p1", {"folder-a"}}}, "an unreadable folder is unknown, and claims nothing yet");
  Check(!ClaimsKnown(/*scanned=*/true, unknown) && !HostLinksOnceScanned(ClaimsKnown(true, unknown), known, claims).has_value(), "the first scan is complete but a folder's claim is unknown: nothing is shown, not the loaded Profile's rows");
  // The permission is given back: the file's modification time is unchanged, so only the retry rule finds it.
  Check(ReadClaimAgain(ClaimRead::kUnreadable, true), "the scan after the permission came back reads the file again");
  unknown.clear();
  claims = {{"p1", {"folder-a"}}};
  AddFolderClaim("folder-copy", ClaimRead::kRead, "p1", &claims, &unknown);
  Check(unknown.empty() && ClaimsKnown(true, unknown), "the folder was read: every claim is known");
  const std::optional<LinkedFolders> two = HostLinksOnceScanned(ClaimsKnown(true, unknown), known, claims);
  Check(two && two->empty(), "and it claims the same id: two folders, so the id is bound to none and nothing is shown for it");

  // A folder with no Preferences file claims nothing, and that is known; so does a Preferences file with no id.
  claims = {{"p1", {"folder-a"}}};
  unknown.clear();
  AddFolderClaim("folder-new", ClaimRead::kNoFile, "", &claims, &unknown);
  AddFolderClaim("folder-plain", ClaimRead::kRead, "", &claims, &unknown);
  const std::optional<LinkedFolders> alone = HostLinksOnceScanned(ClaimsKnown(true, unknown), known, claims);
  Check(unknown.empty() && alone && alone->size() == 1 && alone->at("p1") == std::set<std::string>{"folder-a"}, "no file, or a file with no id, is a known 'no claim': the loaded Profile is the only claimant");
  AddFolderClaim("folder-unread", ClaimRead::kNotRead, "p1", &claims, &unknown);
  Check(unknown.count("folder-unread") == 1 && claims.at("p1").size() == 1, "a folder not read yet is unknown, and a claim it was given is not taken");
  Check(!ClaimsKnown(/*scanned=*/false, {}) && ClaimsKnown(true, {}), "claims are known only once the first scan has finished and no folder is unknown");
}

// A host has only the characters a host has: the parser may let others through, and the row is then never listed.
void OnlyPlainHosts() {
  g_scenario = "plain hosts";
  Check(IsPlainHost("example.com") && IsPlainHost("a-b.example.com") && IsPlainHost("a_b.example.com") && IsPlainHost("xn--mnchen-3ya.example") && IsPlainHost("192.0.2.1") && IsPlainHost("localhost") &&
            IsPlainHost("example.com."),
        "names, an international name in punycode, a number and a trailing dot are hosts");
  Check(IsPlainHost("[::1]") && IsPlainHost("[2001:db8::1]") && IsPlainHost("[::ffff:192.0.2.1]"), "an IPv6 address in brackets is a host");
  Check(!IsPlainHost("") && !IsPlainHost("exa mple.com") && !IsPlainHost("exa%20mple.com") && !IsPlainHost("example .com") && !IsPlainHost(" example.com") && !IsPlainHost("example.com "),
        "a space, or an escaped one, is no host character");
  Check(!IsPlainHost("exa\tmple.com") && !IsPlainHost(std::string("exa\0mple.com", 12)) && !IsPlainHost("exa\x7f" "mple.com") && !IsPlainHost("exa\xC3\xA9mple.com"), "a control character, a delete or a byte outside ASCII is none");
  Check(!IsPlainHost("exa<mple.com") && !IsPlainHost("exa\"mple.com") && !IsPlainHost("exa'mple.com") && !IsPlainHost("exa/mple.com") && !IsPlainHost("exa@mple.com") && !IsPlainHost("exa?mple.com") && !IsPlainHost("exa#mple.com") &&
            !IsPlainHost("exa\\mple.com") && !IsPlainHost("exa|mple.com") && !IsPlainHost("exa^mple.com"),
        "characters that end or break a host are none");
  Check(!IsPlainHost("example.com:80") && !IsPlainHost("[::1") && !IsPlainHost("::1]") && !IsPlainHost("[]") && !IsPlainHost("[::g]") && !IsPlainHost("[:: 1]") && !IsPlainHost("[::1]x"), "a colon outside brackets, a bracket left open, an address that is not hex, a space or text after it: none");
}

// A row menu that Chromium never started (it cancels a menu that is already active and returns) must not leave the section hidden, waiting for a close that cannot come.
void MenuTallyBalancesEveryOpen() {
  g_scenario = "menu tally";
  MenuTally menus;
  Check(!menus.AnyOpen() && menus.count() == 0, "no menu is open to begin with");
  const uint64_t shown = menus.Opened();
  Check(shown != 0 && menus.AnyOpen(), "an open menu is counted, with a token that is never 0");
  Check(menus.Closed(shown) && !menus.AnyOpen(), "the menu ends: balanced, none open");
  Check(!menus.Closed(shown), "a second close for the same menu is ignored");
  // The menu that never started: its token is balanced by the row after RunMenuAt, never by a callback.
  const uint64_t declined = menus.Opened();
  Check(menus.AnyOpen(), "while the menu is being started it counts as open");
  Check(menus.Closed(declined), "a menu that was never started is balanced by the row: the section is not left waiting");
  Check(!menus.AnyOpen(), "none open after the declined menu: the section may be hidden and rebuilt without waiting for a callback that cannot come");
  // A late callback of a runner that was reset belongs to a token that is already balanced: it must not close the next menu.
  const uint64_t first = menus.Opened();
  Check(menus.Closed(first), "the first menu of a row is balanced when its runner is reset");
  const uint64_t second = menus.Opened();
  Check(second != first, "a token is never reused");
  Check(!menus.Closed(first) && menus.AnyOpen(), "the late close of the reset runner's token leaves the second menu counted");
  Check(menus.Closed(second) && !menus.AnyOpen(), "the second menu's own close balances it");
  // Two rows with a menu each (never both at once in the browser, but the count must stay right).
  const uint64_t a = menus.Opened(), b = menus.Opened();
  Check(menus.count() == 2, "two open menus are two");
  Check(menus.Closed(a) && menus.AnyOpen() && menus.count() == 1, "closing one leaves the other");
  Check(!menus.Closed(0) && !menus.Closed(9999), "tokens that were never given close nothing");
  Check(menus.Closed(b) && !menus.AnyOpen(), "closing the last leaves none");
}

// Review 3, point 4: a copy of a Profile folder that is registered as a Profile holds the original's id: deleting the copy must not delete the Hub's Profile.
void ACopyOfAProfileFolder() {
  const IdClaims claims = {{"id-a", {"Default", "Profile 2"}}, {"id-b", {"Profile 3"}}};
  Check(ClaimedByAnotherFolder(claims, "id-a", "Profile 2"), "the copy's id is held by the original too: its deletion is not the Profile's");
  Check(ClaimedByAnotherFolder(claims, "id-a", "Default"), "and the other way round");
  Check(!ClaimedByAnotherFolder(claims, "id-b", "Profile 3"), "a Profile that only this folder holds is deleted");
  Check(!ClaimedByAnotherFolder(claims, "id-z", "Profile 3") && !ClaimedByAnotherFolder({}, "id-a", "Default"), "an id nobody holds, or no claims at all");
  // One function for the press, the moment a deletion is certain and the start: a folder that is not read may hold the id, and the deletion waits for it.
  Check(HeldByAnotherFolder(claims, {}, "id-a", "Profile 2") == IdHeld::kYes, "another folder holds it");
  Check(HeldByAnotherFolder(claims, {"Default"}, "id-b", "Profile 3") == IdHeld::kUnknown, "the original's Preferences are not read yet: it may hold the id; the deletion waits");
  Check(HeldByAnotherFolder(claims, {"Profile 3"}, "id-b", "Profile 3") == IdHeld::kNo, "the unread folder is the one deleted itself: it says nothing");
  Check(HeldByAnotherFolder(claims, {}, "id-b", "Profile 3") == IdHeld::kNo, "every other folder read, none holds it: the deletion goes");
  Check(HeldByAnotherFolder(claims, {"Default"}, "id-a", "Profile 2") == IdHeld::kYes, "one that holds it wins over one that is unread");
}

#ifndef CRESCENT_RULES_ONLY
// A tab archived on the computer that has it (crescent/archive_elsewhere.h): the question and the answers in words.
void ArchivedElsewhereInWords() {
  using namespace crescent::archive_elsewhere;
  Check(AskTitle("Soup", "Study Mac") == "Archive “Soup” on Study Mac?", "the question");
  Check(AskBody("Study Mac") == "It is open on Study Mac. Archiving it closes the page there too.", "what it does");
  Check(CrossText("Soup", "Study Mac") == "Archive “Soup” on Study Mac" && MenuText("Study Mac") == "Archive on Study Mac…", "the cross names the page, the menu the computer");
  // What a waiting row says is what is known, and no more.
  const int64_t minute = 60000, asked = 100 * minute;
  Check(WaitingText("Study Mac", asked, asked + 5000, true, 0) == "Archiving on Study Mac…", "just asked");
  Check(WaitingText("Study Mac", asked, asked + minute, true, asked + 1) == "Will be sent when this computer is online", "this computer is the one that is offline");
  Check(WaitingText("Study Mac", asked, asked + minute, false, asked + 1) == "Waiting for Study Mac to archive it", "the other one was heard of since: it is online");
  Check(WaitingText("Study Mac", asked, asked + minute, false, asked - 1) == "Will be archived when Study Mac is online", "not heard of since");
  Check(AnswerText("refused:unsaved", "it", "Study Mac") == "Study Mac kept it open. It may have unsaved changes.", "a page with something to lose");
  for (const char* why : {"refused:busy", "refused:loaded", "refused:used", "refused:kept"}) Check(AnswerText(why, "it", "Study Mac").find("unsaved") == std::string::npos, std::string(why) + " says nothing of unsaved changes");
  Check(AnswerText("refused:late", "it", "Study Mac").find("online") == std::string::npos, "no answer in 7 days: nobody is said to have been offline");
  Check(AnswerText("done", Quoted("Soup"), "Study Mac") == "“Soup” was archived on Study Mac.", "done");
  Check(AnswerText("done", "It", "Study Mac") == "It was archived on Study Mac." && AnswerText("refused:pinned", "It", "Study Mac") == "Study Mac kept it open. It is pinned there now.", "on the page's own row");
  std::set<std::string> all;
  for (const char* why : {"done", "refused:gone", "refused:moved", "refused:pinned", "refused:split", "refused:twice", "refused:unsaved", "refused:busy", "refused:loaded", "refused:used", "refused:kept", "refused:late"}) all.insert(AnswerText(why, "it", "Study Mac"));
  Check(all.size() == 12, "each answer has words of its own");
  Check(AnswerText("refused:gone", "It", "Study Mac") == "It is no longer listed on Study Mac." && AnswerText("refused:unlisted", "It", "Study Mac") == AnswerText("refused:gone", "It", "Study Mac"), "only what is known: it may be in another Profile there");
  Check(AnswerText("refused:somethingnew", "it", "X") == AnswerText("refused:kept", "it", "X"), "an answer this version does not know");
  Check(!StaysOpen("done") && !StaysOpen("refused:gone") && !StaysOpen("refused:pinned") && StaysOpen("refused:unsaved") && StaysOpen("refused:late"), "whether the row stays to say it");
  // Several at once.
  const Told soup{"1", "done", "Soup", "Study Mac"}, plan{"2", "done", "Plan", "Study Mac"}, letter{"3", "refused:unsaved", "Letter", "Study Mac"}, trains{"4", "refused:gone", "Trains", "Attic"};
  Check(SummaryText({soup}) == "“Soup” was archived on Study Mac.", "one is said in full");
  Check(SummaryText({soup, plan}) == "2 pages archived on Study Mac.", "two of a kind");
  Check(SummaryText({soup, plan, letter}) == "2 pages archived, 1 kept open on Study Mac.", "two kinds");
  Check(SummaryText({soup, letter, trains}) == "1 page archived, 1 no longer listed, 1 kept open on your other computers.", "several computers");
  // Its row was gone, and then its computer said that it had archived it: one page, once.
  std::vector<Told> told;
  AddTold(&told, {"1", "refused:unlisted", "Soup", "Study Mac"});
  Check(SummaryText(told) == "“Soup” is no longer listed on Study Mac." && !StaysOpen("refused:unlisted"), "no row there any more: only what is known");
  AddTold(&told, {"2", "refused:unlisted", "Plan", "Study Mac"});
  Check(SummaryText(told) == "2 pages no longer listed on Study Mac.", "two of them");
  AddTold(&told, soup);
  Check(told.size() == 2 && SummaryText(told) == "1 page archived, 1 no longer listed on Study Mac.", "a later word takes the place of the earlier one");
  Check(TakenText({{"Soup", "Kitchen Mac"}}) == "Archived from Kitchen Mac: Soup" && TakenText({{"Soup", "Kitchen Mac"}, {"Plan", "Kitchen Mac"}}) == "Archived from Kitchen Mac: 2 pages" &&
            TakenText({{"Soup", "Kitchen Mac"}, {"Plan", "Attic"}}) == "Archived from your other computers: 2 pages", "the notice on the computer that had them");
  const std::string moon(60, 'a'), cut = ShortTitle(moon + "éééééééééééééééé");
  Check(cut.size() <= kMaxTitleShown + 3 && cut.ends_with("é…"), "a long title is cut between characters");
  Check(ShortTitle("Soup") == "Soup", "a short one is not");
}

// When a page is in use, and what a kept form says (crescent/tab_use_policy.h).
void PagesInUse() {
  using namespace crescent;
  const int64_t minute = 60000, now = 1000 * minute, used = 5 * minute, front = 30 * minute;
  const auto in_use = [&](bool in_front, bool usable, bool full, int64_t ago) { return TabInUse({in_front, usable, full, now - ago * minute}, now, used, front); };
  Check(in_use(false, true, false, 4) && !in_use(false, true, false, 6), "a tab in the background: five minutes");
  Check(in_use(true, true, false, 6) && in_use(true, true, false, 29) && !in_use(true, true, false, 31), "a page in front: thirty");
  Check(in_use(true, false, false, 4) && !in_use(true, false, false, 6), "with the screen locked or off: five");
  Check(in_use(true, true, true, 600) && !in_use(true, false, true, 600) && !in_use(false, true, true, 600), "full screen: always, while somebody can see it");
  // Waking the computer.
  Check(UseOfTouch(now, true, 0) == now, "a touch, on a computer that did not sleep since the browser started");
  Check(UseOfTouch(now, true, now - 1000) == 0 && UseOfTouch(now, true, now - 2 * minute) == now, "the touch that wakes it is no use; one two minutes later is");
  Check(UseOfTouch(now, false, 0) == 0, "nor is one while the screen is locked");
  Check(NextRetryMs(0) == minute && NextRetryMs(minute) == 2 * minute && NextRetryMs(50 * minute) == 60 * minute, "a minute, doubling, at most an hour");
  Check(IsHomeProfile("work", true, "work") && !IsHomeProfile("home", true, "work") && !IsHomeProfile("work", false, "work"), "the Profile a tab is in");
  Check(!IsHomeProfile("", true, "work") && !IsHomeProfile("", true, ""), "one that has no id yet is not known to be: the request waits");
  // Forms, as Blink writes them.
  using State = std::vector<std::optional<std::u16string>>;
  Check(!FormStateHasText({}), "no form");
  Check(!FormStateHasText(State{u"\n\r?% Blink serialized form state version 10 \n\r=&", u"No owner", u"2", u"q", u"text", u"0", u"on", u"checkbox", u"1", u"on"}), "nothing typed; a check box always says something");
  Check(FormStateHasText(State{u"sig", u"No owner", u"2", u"q", u"text", u"0", u"body", u"textarea", u"1", u"Dear Ada"}), "text in the second control");
  Check(FormStateHasText(State{u"sig", u"a", u"1", u"q", u"text", u"0", u"b", u"1", u"", u"email", u"1", u"x"}), "text in the second form");
  Check(!FormStateHasText(State{u"sig", u"a", u"1", u"t", u"hidden", u"1", u"token"}) && !FormStateHasText(State{u"sig", u"a", u"1", u"s", u"select-one", u"2", u"v", u"0"}), "what a script or a list keeps is no draft");
  for (const State& odd : {State{u"sig", u"a"}, State{u"sig", u"a", u"x"}, State{u"sig", u"a", u"1", u"q"}, State{u"sig", u"a", u"1", u"q", u"text", u"9", u"x"}}) Check(FormStateHasText(odd), "a state that reads another way may hold anything");
}
#endif

int main() {
#ifndef CRESCENT_RULES_ONLY
  CHECK(base::i18n::InitializeICU());  // GURL's IDNA tables: an international host name is turned into punycode with ICU
  ACopyOfAProfileFolder();
  GroupingAndOrder();
  LabelsAndFallbacks();
  TwoDevicesOneLabel();
  WhoIsHidden();
  SilentDevices();
  WhatCanBeOpened();
  SpaceMapping();
  UrlsAreCanonical();
  LabelsAreUnique();
  OnlyLinkedProfiles();
  LinkedFolderIsPartOfTheLookup();
  ListedMeansOpenable();
  ReadsBelongToTheirPairing();
  MembershipOfEveryRead();
  AgeChangesWithNoNewRead();
  HostBindsProfilesToFolders();
  IncompletePullMembership();
  MenuOpenWhileTheSectionChanges();
  ArchivedElsewhereInWords();
  PagesInUse();
#endif
  HostShowsNothingBeforeTheFirstScan();
  ClaimsChangeProjectsAgain();
  AFailedReadIsNeverNoClaim();
  OnlyPlainHosts();
  MenuTallyBalancesEveryOpen();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
