// Copyright 2026 Crescent Authors. MIT License.
// Archive requests (archive_request.h, SPEC 6.14): the memory on disk, both sides' plans, what a row offers, and two computers played against one vault, for every rule once with it and once
// without: a scenario that ends the same without its rule proves nothing. The records themselves are held by vectors/archive-requests.json (vectors_more.cc); the guard in place is
// desktop_replica_test.cc.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/archive_request.h"
#include "native/core/sync/json.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/replica.h"

// The values here name only the members a case is about. GCC (Linux) warns about the others, which keep their defaults; Clang and MSVC do not.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

using namespace crescent::sync;

namespace {

int g_failures = 0, g_checks = 0;
std::string g_section;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
  }
}

providers::OpenSslCrypto g_provider;
const Crypto g_crypto(g_provider.table());

constexpr int64_t kNow = 1798243200000;
const std::string kStudy = "study", kKitchen = "kitchen", kAttic = "attic";
// (as long as the ids of real tabs are: longer than a member name of a record may be)
const std::string kProfile = "3f0c1b9e-0000-4000-8000-000000000001", kTab = kProfile + "_3f0c1b9e-0000-4000-8000-000000000002", kUrl = "https://example.com/soup";

// The vault as both see it, one tab strip (the holder's) and what each computer keeps.
struct World {
  int64_t now = kNow;
  std::map<std::string, Json> settings;
  std::set<std::string> members{kStudy, kKitchen, kAttic};
  struct Tab {
    std::string id, url;
    bool pinned = false, split = false;
    std::string lose{};
    bool used = false;
    int64_t used_at = 0;
  };
  std::vector<Tab> tabs{{kTab, kUrl}, {"work_tab-2", "https://example.com/other"}};
  std::vector<std::string> archive;  // the holder's
  std::vector<std::string> here;     // the asker's
  bool window = true;
  ArchiveRules rules;
  std::map<std::string, std::string> disk;  // device -> its memory
  std::map<std::string, std::map<std::string, Json>> pulled;  // device -> what it read last
  std::vector<std::string> told;
  bool pull_wanted = false;

  void Pull(const std::string& device) { pulled[device] = settings; }
  ArchiveRecords Read(const std::string& device) {
    State state;
    for (const auto& [key, value] : pulled[device]) state.collections["settings"][key].value = value;
    state.nodes["space"] = Node{.id = "space", .type = "space", .parent = kProfile};
    for (const Tab& tab : tabs) state.nodes[tab.id] = Node{.id = tab.id, .type = tab.pinned ? "pin" : "tab", .parent = tab.pinned ? "space" : "today:space"};
    for (const Tab& tab : tabs) {
      Json held = Json::MakeObject();
      held.Set("device", kStudy);
      if (!tab.pinned) state.nodes[tab.id].held = held;
    }
    state.collections["devices"][kStudy].value = ParseJson(R"({"name":"Study"})");
    Json list = Json::MakeArray();
    for (const std::string& member : members) {
      Json one = Json::MakeObject();
      one.Set("device", member);
      one.Set("role", "member");
      list.Push(std::move(one));
    }
    ArchiveRecords records;
    Check(ReadArchiveRecords(g_crypto, CanonicalJson(ArchiveRecordsAnswer(state, {}, "vault", device, std::move(list))), &records), "the answer reads");
    return records;
  }
  ArchiveMemory Memory(const std::string& device) { return ReadArchiveMemory(g_crypto, disk[device]); }
  void Send(const std::string& device, const std::string& args) {
    if (args.empty()) return;
    const Json parsed = ParseJson(args);
    const Json* ops = parsed.Get("command")->Get("ops");
    Check(ArchiveOpsAllowed(g_crypto, *ops, device), device + " may send it");
    for (const Json& op : ops->items()) {
      const std::string key = op.Get("key")->as_string();
      if (op.Get("op")->as_string() == "collection.delete") settings.erase(key);
      else settings[key] = *op.Get("value");
    }
  }
  std::string Ask(const std::string& asker, const std::string& tab = kTab, const std::string& url = kUrl) {
    const ArchiveRequest request = MakeArchiveRequest(g_crypto, tab, kStudy, url, asker, now);
    ArchiveMemory memory = Memory(asker);
    memory.asked[request.key] = {request, "Soup", url, "Study", "Default", "space", false, true};
    disk[asker] = WriteArchiveMemory(memory);
    Send(asker, ArchivePutCommand({request}, now));
    return request.key;
  }
  void Undo(const std::string& asker, const std::string& key) {
    ArchiveMemory memory = Memory(asker);
    memory.asked[key].undone = true;
    disk[asker] = WriteArchiveMemory(memory);
    Send(asker, ArchiveDeleteCommand({key}));
  }
  ArchiveTab Has(const std::string& id) {
    ArchiveTab has{.ready = window};
    if (!window) return has;
    for (const Tab& tab : tabs) {
      if (tab.id != id) continue;
      ++has.count;
      has.pinned = tab.pinned;
      has.split = tab.split;
      has.today = !tab.pinned;
      has.url = tab.url;
      has.archivable = true;
      has.lose = tab.lose;
      has.used_lately = tab.used;
      has.used_at = tab.used_at;
    }
    return has;
  }
  // One pass of the holder. `die`: the browser goes away right after the tab closed, before it could say so.
  void Holder(bool reach = true, bool die = false) {
    if (reach) Pull(kStudy);
    const ArchiveRecords records = Read(kStudy);
    ArchiveMemory memory = Memory(kStudy);
    if (memory.damaged) memory = RecoverArchiveMemory(records, now);
    ArchiveHolderPlan plan = PlanArchiveHolder(records, memory, now, rules);
    for (const ArchiveRequest& request : plan.look) {
      const std::string step = ArchiveHolderStep(g_crypto, request, records, now, memory.handled.contains(request.key), reach, Has(request.tab), rules);
      if (step.empty() || step == "wait") continue;
      ArchiveHandled one{request, now, false};
      if (step != "archive") one.request.answer = step;
      memory.handled[request.key] = one;
      disk[kStudy] = WriteArchiveMemory(memory);
      if (step != "archive") continue;
      for (size_t i = 0; i < tabs.size(); ++i) {
        if (tabs[i].id != request.tab) continue;
        archive.push_back(tabs[i].id + " " + tabs[i].url);
        tabs.erase(tabs.begin() + static_cast<std::ptrdiff_t>(i));
        break;
      }
      if (die) return;
    }
    for (auto& [key, one] : memory.handled) {
      if (one.request.answer.empty()) one.request.answer = ArchiveOutcome(Has(one.request.tab), one.began, now);
    }
    plan = PlanArchiveHolder(records, memory, now, rules);
    Send(kStudy, ArchivePutCommand(plan.answer, now));
    for (const ArchiveRequest& request : plan.answer) memory.handled[request.key].sent = true;
    Send(kStudy, ArchiveDeleteCommand(plan.remove));
    for (const std::string& key : plan.forget) memory.handled.erase(key);
    disk[kStudy] = WriteArchiveMemory(memory);
  }
  void Asker(const std::string& asker, bool reach = true) {
    if (reach) Pull(asker);
    const ArchiveRecords records = Read(asker);
    ArchiveMemory memory = Memory(asker);
    const ArchiveAskerPlan plan = PlanArchiveAsker(records, memory, {}, reach, now);
    std::vector<std::string> remove = plan.remove;
    pull_wanted = plan.pull;
    memory.missing = plan.missing;
    for (const ArchiveRequest& request : plan.withdraw) {
      told.push_back(request.answer);
      memory.asked[request.key].undone = true;
      remove.push_back(request.key);
    }
    for (const ArchiveRequest& request : plan.told) {
      told.push_back(request.answer);
      if (request.answer == "done") here.push_back(memory.asked[request.key].url);
      memory.asked.erase(request.key);
      remove.push_back(request.key);
    }
    for (const std::string& key : plan.taken_back) memory.asked[key].undone = true;
    for (const std::string& key : plan.forget) memory.asked.erase(key);
    disk[asker] = WriteArchiveMemory(memory);
    Send(asker, ArchiveDeleteCommand(remove));
  }
  bool Open(const std::string& id = kTab) const {
    return std::any_of(tabs.begin(), tabs.end(), [&](const Tab& tab) { return tab.id == id; });
  }
};

using Told = std::vector<std::string>;

void Plain() {
  g_section = "asked, done, told";
  World w;
  const std::string key = w.Ask(kKitchen);
  w.Pull(kStudy);
  Check(w.Read(kStudy).tabs == std::map<std::string, ArchiveRow>{{kTab, {kProfile, kStudy}}} && w.Read(kStudy).names.at(kStudy) == "Study", "the vault says which Profile the tab is in, who has it open, and what that computer is called");
  w.Holder();
  Check(w.Read(kStudy).tabs.empty() && !w.Open() && w.Open("work_tab-2") && w.archive == Told{kTab + " " + kUrl}, "that tab is archived, and no other");
  w.Asker(kKitchen);
  Check(w.told == Told{"done"} && w.here == Told{kUrl} && w.settings.empty(), "told once, listed here, the record is gone");
  Check(w.Memory(kKitchen).asked.empty() && w.Memory(kStudy).handled.contains(key), "the holder remembers");
  w.Asker(kKitchen);
  w.Holder();
  Check(w.told.size() == 1 && w.settings.empty() && w.archive.size() == 1, "and nothing more");
  w.now += 9 * kArchiveDayMs;
  w.Holder();
  Check(w.disk[kStudy].empty(), "the handled key goes after 8 days");
}

void Undone() {
  g_section = "taken back";
  World w;
  w.Undo(kKitchen, w.Ask(kKitchen));
  w.Holder();
  w.Asker(kKitchen);
  Check(w.Open() && w.told.empty() && w.settings.empty(), "before the holder came: nothing happens");
  // The holder had acted already: the page is closed, and the person hears it although the record was deleted.
  World late;
  const std::string key = late.Ask(kKitchen);
  late.Holder(true, /*die=*/true);
  late.Undo(kKitchen, key);
  late.Asker(kKitchen);
  Check(late.told.empty() && late.Memory(kKitchen).asked.contains(key), "a record that is gone is no answer, and it is remembered as taken back");
  late.now += kArchiveClosingMs;
  late.Holder();
  late.Asker(kKitchen);
  Check(late.told == Told{"done"} && late.settings.empty(), "the late answer is told");
  // The same, taken back by another computer: the one that asked hears it all the same, and its row may ask again meanwhile.
  World other;
  other.Ask(kKitchen);
  other.Holder(true, /*die=*/true);
  other.Send(kAttic, ArchiveDeleteCommand({other.settings.begin()->first}));
  other.Asker(kKitchen);
  Check(other.told.empty() && other.Memory(kKitchen).asked.size() == 1 && OpenArchiveRequests(other.Read(kKitchen), other.Memory(kKitchen), kTab, other.now).empty(), "gone without an answer: remembered as taken back");
  other.now += kArchiveClosingMs;
  other.Holder();
  other.Asker(kKitchen);
  Check(other.told == Told{"done"} && other.here == Told{kUrl} && other.settings.empty(), "a done that comes late is told, and listed here");
  other.now += 9 * kArchiveDayMs;
  other.Asker(kKitchen);
  Check(other.Memory(kKitchen).asked.empty(), "and nothing is kept for longer than 8 days");
  // Refused after it was taken back: nothing to tell, and the record goes.
  World no;
  no.tabs[0].used = true;
  const std::string refused = no.Ask(kKitchen);
  no.Pull(kStudy);
  no.Undo(kKitchen, refused);
  no.rules.fresh = false;  // (it read the request just before it was taken back)
  no.Holder(false);
  no.Asker(kKitchen);
  Check(no.Open() && no.told.empty() && no.settings.empty(), "a refusal of a request that was taken back is not told");
}

void Crashes() {
  g_section = "crashes";
  World w;
  w.Ask(kKitchen);
  w.Holder(true, /*die=*/true);
  Check(!w.Open() && w.Memory(kStudy).handled.size() == 1, "the key was on disk before the tab closed");
  w.window = false;
  w.Holder();
  Check(w.settings.size() == 1 && !w.settings.begin()->second.Has("answer"), "no answer while the Profile cannot be looked at");
  w.window = true;
  w.Holder();
  w.Asker(kKitchen);
  Check(w.told == Told{"done"} && w.archive.size() == 1, "after the start: it is gone, so it was done");
  World back;
  back.Ask(kKitchen);
  const auto before = back.tabs;
  back.Holder(true, /*die=*/true);
  back.tabs = before;  // the session on disk was older than the close
  back.now += kArchiveClosingMs;
  back.Holder();
  back.Asker(kKitchen);
  Check(back.Open() && back.told == Told{"refused:kept"}, "a tab that came back is kept, and said so");
  back.Holder();
  Check(back.Open(), "and not tried again");
}

void LostAnswer() {
  g_section = "a lost answer";
  World w;
  const std::string key = w.Ask(kKitchen);
  const Json asked = w.settings[key];
  w.Holder();
  w.settings[key] = asked;  // the request written again over the answer
  w.Holder();
  Check(w.settings[key].Has("answer") && w.archive.size() == 1, "answered again, not acted on again");
}

void Damaged() {
  g_section = "a damaged memory";
  World w;
  w.Ask(kKitchen);
  w.disk[kStudy] = "{\"v\":1,\"handled\":[{";
  Check(w.Memory(kStudy).damaged && WriteArchiveMemory(w.Memory(kStudy)) == "damaged", "is known to be one, and stays one");
  w.Holder();
  w.Asker(kKitchen);
  Check(w.Open() && w.told == Told{"refused:kept"}, "what is open then is not acted on");
  w.now += 1000;
  w.Ask(kKitchen);
  w.Holder();
  Check(!w.Open(), "a new request is");
  for (const std::string& bad : {std::string("[]"), std::string("x"), std::string("{}"), std::string(R"({"v":2,"handled":[],"asked":[]})"), std::string(R"({"v":1,"handled":[1],"asked":[]})"), std::string(R"({"v":1,"handled":[],"asked":[{"request":{}}]})")})
    Check(ReadArchiveMemory(g_crypto, bad).damaged, bad);
  Check(!ReadArchiveMemory(g_crypto, "").damaged && WriteArchiveMemory({}).empty(), "none is not a damaged one");
  ArchiveMemory full;
  const ArchiveRequest request = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kKitchen, kNow);
  full.asked[request.key] = {request, "Täfel \"x\"", kUrl, "Study", "Profile 1", "s", true, true};
  full.handled[request.key] = {request, kNow, true};
  full.handled[request.key].request.answer = "refused:unsaved";
  full.missing[request.key] = kNow;
  Check(ReadArchiveMemory(g_crypto, WriteArchiveMemory(full)) == full, "everything comes back from the disk");
}

void Late() {
  g_section = "too late";
  World w;
  w.Ask(kKitchen);
  w.now += 7 * kArchiveDayMs;
  w.Holder();
  Check(w.Open(), "nothing after 7 days");
  w.Asker(kKitchen);
  Check(w.told == Told{"refused:late"} && w.settings.empty(), "the one who asked hears it, and deletes the record");
  World left;
  left.Ask(kKitchen);
  left.now += 8 * kArchiveDayMs + 1;
  left.Holder();
  Check(left.Open() && left.settings.empty(), "one whose asker is gone is deleted by the holder after 8 days");
}

void TwoAsk() {
  g_section = "two computers ask";
  World w;
  w.Ask(kKitchen);
  w.Ask(kAttic);
  w.Holder();
  w.Holder();
  w.Asker(kKitchen);
  w.Asker(kAttic);
  Check(!w.Open() && w.archive.size() == 1 && w.told.size() == 2 && w.told != Told({"done", "done"}) && w.settings.empty(), "one close; one is told it was closed already");
}

// Each scenario ends with every tab open while the rule stands, and with one closed that should not be when the rule is out.
void RulesMatter() {
  struct Case {
    std::string name;
    std::function<void(ArchiveRules&)> without;
    std::function<void(World&)> play;
  };
  const std::vector<Case> cases{
      {"asked by a removed computer", [](ArchiveRules& r) { r.member = false; }, [](World& w) { w.Ask(kAttic); w.members.erase(kAttic); w.Holder(); }},
      {"older than 7 days", [](ArchiveRules& r) { r.age = false; }, [](World& w) { w.Ask(kKitchen); w.now += 7 * kArchiveDayMs + 1; w.Holder(); }},
      {"taken out of the Archive, and the request comes again", [](ArchiveRules& r) { r.handled = false; }, [](World& w) {
         const auto tabs = w.tabs;
         const std::string key = w.Ask(kKitchen);
         const Json asked = w.settings[key];
         w.Holder();
         w.tabs = tabs;
         w.settings[key] = asked;
         w.Holder();
       }},
      {"taken back while the holder slept", [](ArchiveRules& r) { r.fresh = false; }, [](World& w) { const std::string key = w.Ask(kKitchen); w.Pull(kStudy); w.Undo(kKitchen, key); w.Holder(/*reach=*/false); }},
      {"two tabs with one id", [](ArchiveRules& r) { r.one = false; }, [](World& w) { w.tabs.push_back(w.tabs[0]); w.Ask(kKitchen); w.Holder(); }},
      {"pinned since", [](ArchiveRules& r) { r.pin = false; }, [](World& w) { w.Ask(kKitchen); w.tabs[0].pinned = true; w.Holder(); }},
      {"in a split view", [](ArchiveRules& r) { r.split = false; }, [](World& w) { w.Ask(kKitchen); w.tabs[0].split = true; w.Holder(); }},
      {"on another page", [](ArchiveRules& r) { r.address = false; }, [](World& w) { w.Ask(kKitchen); w.tabs[0].url = "https://example.com/elsewhere"; w.Holder(); }},
      {"typed text", [](ArchiveRules& r) { r.lose = false; }, [](World& w) { w.Ask(kKitchen); w.tabs[0].lose = "unsaved"; w.Holder(); }},
      {"asked for on Monday, used on Tuesday, the computer is back on Wednesday", [](ArchiveRules& r) { r.since = false; }, [](World& w) {
         w.Ask(kKitchen);
         w.now += kArchiveDayMs;
         w.tabs[0].used_at = w.now;
         w.now += kArchiveDayMs;
         w.Holder();
       }},
      {"taken back out of the Archive, and then another computer's older request arrives", [](ArchiveRules& r) { r.since = false; }, [](World& w) {
         const std::string late = w.Ask(kAttic);  // (made first, while that computer is offline)
         const Json older = w.settings[late];
         w.settings.erase(late);
         w.now += kArchiveHourMs;
         const auto tabs = w.tabs;
         w.Ask(kKitchen);
         w.Holder();
         Check(!w.Open(), "the first one is carried out");
         w.archive.clear();
         w.now += kArchiveHourMs;
         w.tabs = tabs;
         w.tabs[0].used_at = w.now;  // (taken back out)
         w.now += kArchiveHourMs;
         w.settings[late] = older;
         w.Holder();
       }},
      {"used just after it was asked for, by a clock that is nine minutes behind", [](ArchiveRules& r) { r.since = false; }, [](World& w) {
         w.Ask(kKitchen);
         w.tabs[0].used_at = w.now - 9 * 60 * 1000;
         w.now += kArchiveHourMs;
         w.Holder();
       }},
      {"asked for by a clock that is far ahead", [](ArchiveRules& r) { r.since = false; }, [](World& w) {
         w.now += 50 * 60 * 1000;
         w.Ask(kKitchen);
         w.now -= 50 * 60 * 1000;
         w.Holder();
       }},
      {"used a moment ago", [](ArchiveRules& r) { r.used = false; }, [](World& w) { w.Ask(kKitchen); w.tabs[0].used = true; w.Holder(); }},
  };
  for (const Case& c : cases) {
    g_section = c.name;
    World with, without;
    c.without(without.rules);
    c.play(with);
    c.play(without);
    Check(with.Open(), "it stays open");
    Check(without.archive.size() > with.archive.size(), "without the rule it is closed");
  }
  // A Profile with no window: with the rule it waits; without it the asker hears that the tab was closed already, which is not so.
  g_section = "a Profile with no window";
  for (const bool on : {true, false}) {
    World w;
    w.rules.ready = on;
    w.window = false;
    w.Ask(kKitchen);
    w.Holder();
    w.Asker(kKitchen);
    Check(w.told == (on ? Told{} : Told{"refused:gone"}), on ? "it waits" : "without the rule it is answered wrongly");
    w.window = true;
    w.Holder();
    Check(w.Open() != on, on ? "and is done once a window opens" : "and never done");
  }
}

void LostItsRow() {
  g_section = "a request that lost its row";
  // The tab is closed there while that computer's Profile has no window: no answer, and no row to take it back by.
  World w;
  const std::string key = w.Ask(kKitchen);
  w.Asker(kKitchen);
  Check(w.told.empty() && w.settings.size() == 1, "it waits while the row is there");
  w.window = false;
  const auto tabs = w.tabs;
  w.tabs.erase(w.tabs.begin());
  w.Pull(kKitchen);
  w.Asker(kKitchen, /*reach=*/false);
  Check(w.told.empty() && w.pull_wanted && w.settings.size() == 1, "nothing is done on what an old read says: the Hub is asked first");
  w.Asker(kKitchen);
  Check(w.told.empty() && w.settings.size() == 1 && !w.pull_wanted, "one complete read without the row is not enough: it may be on its way back");
  w.now += kArchiveMissingMs - 1;
  w.Asker(kKitchen);
  Check(w.told.empty() && w.settings.size() == 1, "nor is a second one right after it");
  w.now += 1;
  w.Asker(kKitchen, /*reach=*/false);
  Check(w.told.empty() && w.pull_wanted, "nor an old read some minutes later");
  w.Asker(kKitchen);
  Check(w.told == Told{"refused:unlisted"} && w.settings.empty() && !w.pull_wanted, "taken back, and said, after a second complete read some minutes later");
  Check(w.Memory(kKitchen).asked.at(key).undone, "remembered as taken back, not forgotten");
  w.Asker(kKitchen);
  Check(w.told.size() == 1, "said once");
  w.tabs = tabs;
  w.window = true;
  w.Holder();
  Check(w.Open(), "and when the tab is back with its window, it stays");
  // The holder was quicker: its late answer is told all the same.
  World late;
  late.Ask(kKitchen);
  late.Holder(true, /*die=*/true);
  late.Asker(kKitchen);
  late.now += kArchiveMissingMs;
  late.Asker(kKitchen);
  late.Holder();
  late.Asker(kKitchen);
  Check(late.told == Told({"refused:unlisted", "done"}) && late.here.size() == 1 && late.settings.empty(), "a late done is told, and the page listed here");
  // The row was away for a moment only (the computer with the tab started again): the request stands, and the count starts anew.
  World back;
  back.Ask(kKitchen);
  const auto there = back.tabs;
  back.tabs.erase(back.tabs.begin());
  back.Asker(kKitchen);
  back.tabs = there;
  back.now += kArchiveMissingMs;
  back.Asker(kKitchen);
  Check(back.told.empty() && back.settings.size() == 1 && back.Memory(kKitchen).missing.empty(), "a row that came back");
  back.tabs[0].pinned = true;
  back.Asker(kKitchen);
  Check(back.told.empty() && back.settings.size() == 1, "gone again: from the start");
  back.now += kArchiveMissingMs;
  back.Asker(kKitchen);
  Check(back.told == Told{"refused:unlisted"} && back.settings.empty(), "a tab that is a pin now has no row either");
}

void Dead() {
  g_section = "nobody left to clean up";
  World w;
  w.Send(kAttic, ArchiveCanCommand(kAttic, w.now));
  w.Send(kStudy, ArchiveCanCommand(kStudy, w.now));
  w.Ask(kAttic);
  w.settings["closetab." + std::string(32, '0')] = ParseJson("7");
  w.members = {kKitchen};
  w.Pull(kKitchen);
  ArchiveMemory memory;
  ArchiveDeadPlan plan = PlanArchiveDead(w.Read(kKitchen), memory, w.now);
  Check(plan.remove.empty() && plan.broken.size() == 1, "nothing at once; the broken one is remembered");
  memory.broken = plan.broken;
  Check(ReadArchiveMemory(g_crypto, WriteArchiveMemory(memory)) == memory, "on the disk too");
  plan = PlanArchiveDead(w.Read(kKitchen), memory, w.now + 31 * kArchiveDayMs);
  Check(plan.remove.size() == 4 && plan.broken.empty(), "after 30 days: the request, what the two could, and the broken one");
  w.Send(kKitchen, ArchiveDeleteCommand(plan.remove));
  Check(w.settings.empty(), "and any computer may delete them");
}

void Offers() {
  g_section = "what a row offers";
  World w;
  const auto offer = [&](bool silent = false, const std::string& tab = kTab, const std::string& device = kStudy) {
    w.Pull(kKitchen);
    return ArchiveOfferOf(w.Read(kKitchen), w.Memory(kKitchen), device, tab, silent, w.now);
  };
  Check(offer() == ArchiveOffer::kNone, "nothing for a computer that has not said it can");
  w.Send(kStudy, ArchiveCanCommand(kStudy, kNow));
  Check(offer() == ArchiveOffer::kAsk && offer(true) == ArchiveOffer::kNone, "the cross for one that has, unless it is silent");
  w.now += 14 * kArchiveDayMs;
  Check(offer() == ArchiveOffer::kNone, "nothing when it said so 14 days ago");
  w.now = kNow;
  w.members.erase(kStudy);
  Check(offer() == ArchiveOffer::kNone, "nothing for a computer that was removed");
  w.members.insert(kStudy);
  const std::string key = w.Ask(kAttic);
  Check(offer() == ArchiveOffer::kWaiting && offer(false, "work_tab-2") == ArchiveOffer::kAsk, "waiting, also when another computer asked; the next tab is not");
  Check(OpenArchiveRequests(w.Read(kKitchen), w.Memory(kKitchen), kTab, w.now) == Told{key}, "and Undo takes that one back");
  w.Undo(kAttic, key);
  Check(offer() == ArchiveOffer::kAsk, "asked again after it was taken back");
  // A request of this computer's shows at once, before the vault has it, and is gone at once when it is taken back.
  const ArchiveRequest mine = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kKitchen, w.now);
  ArchiveMemory memory;
  memory.asked[mine.key] = {mine, "Soup", kUrl, "Study", "Default", "space", false, true};
  w.disk[kKitchen] = WriteArchiveMemory(memory);
  Check(offer() == ArchiveOffer::kWaiting, "waiting before it was sent");
  memory.asked[mine.key].undone = true;
  w.disk[kKitchen] = WriteArchiveMemory(memory);
  w.Send(kKitchen, ArchivePutCommand({mine}, w.now));
  Check(offer() == ArchiveOffer::kAsk, "and not after Undo, though the vault still has it");
  w.settings.clear();
  w.disk.clear();
  w.Send(kStudy, ArchiveCanCommand(kStudy, kNow));
  for (int i = 0; i < 99; ++i) w.Ask(kKitchen, "many-" + std::to_string(i));
  Check(offer() == ArchiveOffer::kAsk, "99 are open");
  w.Ask(kAttic, "many-99");
  Check(offer() == ArchiveOffer::kNone, "no more than 100");
}

void Plans() {
  g_section = "plans";
  ArchiveRecords records;
  records.self = kKitchen;
  records.members = {kStudy};
  ArchiveMemory memory;
  const ArchiveRequest request = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kKitchen, kNow);
  memory.asked[request.key] = {request, "", kUrl, "Study", "Default", "space", false, true};
  Check(PlanArchiveAsker(records, memory, {request.key}, true, kNow).forget.empty(), "a request on its way is not gone");
  records.queued = {request.key};
  Check(PlanArchiveAsker(records, memory, {}, true, kNow).forget.empty(), "nor one that waits for the Hub");
  records.queued.clear();
  const ArchiveAskerPlan gone = PlanArchiveAsker(records, memory, {}, true, kNow);
  Check(gone.taken_back == Told{request.key} && gone.forget.empty() && gone.told.empty(), "one that is nowhere was taken back elsewhere, and nothing is said");
  // Asked, and the browser quit before the request was even queued: it is made again, not forgotten.
  memory.asked[request.key].sent = false;
  const ArchiveAskerPlan again = PlanArchiveAsker(records, memory, {}, true, kNow);
  Check(again.forget.empty() && again.resend == std::vector<ArchiveRequest>{request}, "one that never left is sent again");
  Check(PlanArchiveAsker(records, memory, {request.key}, true, kNow).resend.empty() && PlanArchiveAsker(records, memory, {}, true, kNow + 8 * kArchiveDayMs).resend.empty(), "not while it is on its way, nor when it is too old");
  memory.asked[request.key].undone = true;
  Check(PlanArchiveAsker(records, memory, {}, true, kNow).resend.empty(), "nor when it was taken back");
  memory.asked[request.key].undone = false;
  memory.asked[request.key].sent = true;
  // The key is seen in the vault, or on its way to it: it was queued, whatever the disk says.
  memory.asked[request.key].sent = false;
  ArchiveRecords seen = records;
  seen.requests[request.key] = request;
  seen.tabs[kTab] = {kProfile, kStudy};
  Check(PlanArchiveAsker(seen, memory, {}, false, kNow).seen == Told{request.key} && PlanArchiveAsker(seen, memory, {}, false, kNow).resend.empty(), "seen in the vault");
  seen.requests.clear();
  seen.queued = {request.key};
  Check(PlanArchiveAsker(seen, memory, {}, false, kNow).seen == Told{request.key}, "or waiting for the Hub");
  // Taken back, and still there: deleted again until it is gone, whoever asked and also while the request itself still waits.
  memory.asked[request.key].undone = true;
  Check(PlanArchiveAsker(seen, memory, {}, false, kNow).remove == Told{request.key}, "taken back while the request waits for the Hub");
  seen.deleting = {request.key};
  Check(PlanArchiveAsker(seen, memory, {}, false, kNow).remove.empty(), "not twice while the deletion waits");
  seen = records;
  ArchiveRequest theirs = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kAttic, kNow);
  seen.requests = {{request.key, request}, {theirs.key, theirs}};
  memory.asked[theirs.key] = {.request = theirs, .undone = true};
  Check(PlanArchiveAsker(seen, memory, {}, false, kNow).remove.size() == 2, "and one that another computer made");
  memory.asked[theirs.key].undone = false;
  seen.requests.clear();
  Check(PlanArchiveAsker(seen, memory, {}, false, kNow).resend.empty(), "nobody makes another computer's request again");
  memory.asked.erase(theirs.key);
  memory.asked[request.key].undone = false;
  memory.asked[request.key].sent = true;
  // Somebody else's requests are nobody's business here.
  const ArchiveRequest other = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kAttic, kNow - 9 * kArchiveDayMs);
  records.requests[other.key] = other;
  Check(PlanArchiveAsker(records, memory, {}, true, kNow).remove.empty() && PlanArchiveHolder(records, memory, kNow).remove.empty(), "another's record is left alone");
  // Two computers asked for one tab: one request at a time, the older first, and none while the tab is being closed for another.
  ArchiveRecords both;
  both.self = kStudy;
  both.vault = "vault";
  both.members = {kKitchen, kAttic};
  const ArchiveRequest second = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kAttic, kNow + 5);
  both.requests = {{request.key, request}, {second.key, second}};
  ArchiveMemory closing;
  Check(PlanArchiveHolder(both, closing, kNow + 10).look == std::vector<ArchiveRequest>{request}, "the older one");
  closing.handled[request.key] = {request, kNow, false};
  Check(PlanArchiveHolder(both, closing, kNow + 10).look.empty(), "none while it is being closed");
  closing.handled[request.key].request.answer = "refused:used";
  Check(PlanArchiveHolder(both, closing, kNow + 10).look == std::vector<ArchiveRequest>{second}, "then the other");
  // Refused, and the request is gone before that could be said.
  ArchiveRecords holder;
  holder.self = kStudy;
  holder.members = {kKitchen};
  ArchiveMemory refused;
  refused.handled[request.key] = {request, kNow, false};
  refused.handled[request.key].request.answer = "refused:used";
  Check(PlanArchiveHolder(holder, refused, kNow).settled == Told{request.key} && PlanArchiveHolder(holder, refused, kNow).answer.empty(), "a refusal with nobody to tell is settled");
  // A flood: the oldest hundred.
  ArchiveRecords flood;
  flood.self = kStudy;
  flood.members = {kKitchen};
  for (int i = 0; i < 150; ++i) {
    const ArchiveRequest one = MakeArchiveRequest(g_crypto, "t" + std::to_string(i), kStudy, kUrl, kKitchen, kNow + i);
    flood.requests[one.key] = one;
  }
  const ArchiveHolderPlan plan = PlanArchiveHolder(flood, {}, kNow + 1000);
  Check(plan.look.size() == 100 && plan.look.front().tab == "t0" && plan.look.back().tab == "t99", "at most 100 are looked at");
  Check(ArchiveOutcome({.ready = true, .count = 1}, kNow, kNow + 5000).empty() && ArchiveOutcome({.ready = true, .count = 1}, kNow, kNow + 30000) == "refused:kept" && ArchiveOutcome({.ready = true}, kNow, kNow) == "done" && ArchiveOutcome({}, kNow, kNow + 90000).empty(),
        "what became of the tab");
}

// A computer that was removed from the library and is back is another device: nothing waits for the one it was, and nothing it did is told to nobody again and again.
void CameBack() {
  g_section = "a computer that left and came back as another device";
  const std::string study2 = "study-2", kitchen2 = "kitchen-2";
  // The computer with the tab was removed. Its rows may stay in the vault (Crescent Cloud): nobody shows them, and nobody would ever answer.
  World w;
  const std::string key = w.Ask(kKitchen);
  w.members.erase(kStudy);
  w.Pull(kKitchen);
  Check(!w.Read(kKitchen).tabs.empty() && OpenArchiveRequests(w.Read(kKitchen), w.Memory(kKitchen), kTab, w.now).empty(), "no row waits for it: its tab may be another device's by now");
  w.Asker(kKitchen);
  w.now += kArchiveMissingMs;
  w.Asker(kKitchen);
  Check(w.told == Told{"refused:unlisted"} && w.settings.empty() && w.Memory(kKitchen).asked.at(key).undone, "its request is taken back and said, not 7 days later");
  // The computer that asked was removed, and is back: the holder never acts on what it asked before. Its row offers it again.
  World asker;
  const std::string old = asker.Ask(kKitchen);
  asker.disk[kitchen2] = asker.disk[kKitchen];
  asker.members.erase(kKitchen);
  asker.members.insert(kitchen2);
  asker.Send(kStudy, ArchiveCanCommand(kStudy, asker.now));
  asker.Pull(kitchen2);
  asker.Pull(kAttic);
  Check(ArchiveOfferOf(asker.Read(kitchen2), asker.Memory(kitchen2), kStudy, kTab, false, asker.now) == ArchiveOffer::kAsk, "it is offered again");
  Check(ArchiveOfferOf(asker.Read(kAttic), asker.Memory(kAttic), kStudy, kTab, false, asker.now) == ArchiveOffer::kAsk, "on a third computer too");
  asker.Asker(kitchen2);
  asker.Asker(kitchen2);
  Check(asker.settings.count(old) == 0 && asker.Memory(kitchen2).asked.empty() && asker.told.empty(), "and the old one is cleaned up");
  asker.now += 1000;
  asker.Ask(kitchen2);
  asker.Holder();
  asker.Asker(kitchen2);
  Check(!asker.Open() && asker.told == Told{"done"}, "asked again, it is done");
  // It had been carried out before the removal: that is still told.
  World told;
  told.Ask(kKitchen);
  told.Holder();
  told.disk[kitchen2] = told.disk[kKitchen];
  told.members.erase(kKitchen);
  told.members.insert(kitchen2);
  told.Asker(kitchen2);
  Check(told.told == Told{"done"} && told.here.size() == 1 && told.settings.empty(), "an answer that was there already is heard");
  // The computer that had the tab closed it, was removed before it could say so, and is back: the answer is no longer its to give (the guard refuses it), so it is not tried again.
  ArchiveRecords records;
  records.self = study2;
  records.members = {kKitchen};
  ArchiveMemory memory;
  const ArchiveRequest request = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kKitchen, kNow);
  memory.handled[request.key] = {request, kNow, false};
  Check(PlanArchiveHolder(records, memory, kNow).unfinished.size() == 1, "what became of the tab is still looked at");
  memory.handled[request.key].request.answer = "done";
  const ArchiveHolderPlan plan = PlanArchiveHolder(records, memory, kNow);
  Check(plan.answer.empty() && plan.settled == Told{request.key} && plan.forget.empty(), "nothing is sent, and the key is kept");
  // Its old request for this computer as it was is nobody's business; one for what it is now is.
  records.requests[request.key] = request;
  Check(PlanArchiveHolder(records, {}, kNow).look.empty(), "a request for the device it was is not carried out");
}

// Nothing about a request stays longer than 8 days, told or not.
void Pruned() {
  g_section = "what is kept, and for how long";
  ArchiveMemory memory;
  for (const int64_t days : {0, 7, 9}) {
    const ArchiveRequest one = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kKitchen, kNow - days * kArchiveDayMs);
    memory.asked[one.key] = {one, "Soup", kUrl, "Study", "Profile 7", "space", false, true};
    memory.asked[one.key].request.answer = "done";  // (its Profile was not opened since)
    memory.handled[one.key] = {one, one.at, true};
    memory.missing[one.key] = one.at;
    memory.broken[one.key] = one.at;
  }
  const ArchiveMemory kept = PruneArchiveMemory(memory, kNow);
  Check(kept.asked.size() == 2 && kept.handled.size() == 2 && kept.missing.size() == 2 && kept.broken.size() == 3, "what is 9 days old goes, what is 7 stays; a broken record is counted for longer");
  Check(PruneArchiveMemory(memory, kNow + 60 * kArchiveDayMs) == ArchiveMemory(), "and in the end everything");
  Check(PruneArchiveMemory(ReadArchiveMemory(g_crypto, "x"), kNow).damaged, "a damaged one stays damaged");
}

// ---- Undo, through whatever happens ----
//
// Two computers that ask and take back, the one that has the tab, and the Hub between them, with the real replica (its queue and the ids it made are one transaction on disk, as in core.cc) and the
// real plans. What the browser keeps in memory, the calls that wait for the sync core and its answers are lost when it stops, and its own file is only as new as its last write. The computer with the
// tab reads, writes its keys down and closes the tab in three steps, and anything may come between. The order of events is random.
struct StormRules {
  bool own_id = true;       // a request's command id is made from its key
  bool never = true;        // an Undo makes sure that a request that was not queued yet never is
  bool replan = true;       // an Undo is planned again until the record is gone
  bool others = true;       // the Undo of another computer's request is remembered
  bool in_a_move = true;    // an Undo is remembered also while the Hub is being moved
};
struct Storm {
  struct Computer {
    explicit Computer(const std::string& n) : name(n), core(n, /*allow_opened=*/true) {}
    std::string name;
    Replica core;                      // on disk, with its queue
    ArchiveMemory memory;              // the browser's, in memory
    std::string disk;                  // and as last written
    ArchiveRecords seen;               // the last read, nothing before the first
    std::vector<std::string> calls;    // posted to the sync core, not run yet
    std::vector<std::string> answers;  // keys whose command went well, not heard yet
    std::set<std::string> sending;
    std::set<std::string> pressed;     // taken back by the person at this computer since it started
    bool up = true, online = true;
  };
  explicit Storm(uint64_t seed, const StormRules& r) : random(seed), rules(r) {}

  std::mt19937_64 random;
  StormRules rules;
  int64_t now = kNow;
  int ids = 0;
  Computer kitchen{kKitchen}, attic{kAttic}, study{kStudy};
  Json journal = Json::MakeArray();
  std::set<std::string> receipts;
  std::set<std::string> deleted;   // requests whose deletion the Hub has
  std::set<std::string> lasting;   // taken back, and on that computer's disk
  std::set<std::string> archived;  // by request
  std::set<std::string> known_deleted;       // what the computer with the tab could know at its last pull
  std::vector<ArchiveRequest> about_to;      // the tabs it is about to close
  bool written = false;                      // their keys are on its disk
  bool open = true;
  bool moving = false;                       // the Hub is being moved: nothing is sent or taken in
  int broken_promises = 0;

  int Roll(int sides) { return static_cast<int>(random() % static_cast<uint64_t>(sides)); }

  void Deliver(Computer& c) {
    if (!c.online || moving) return;
    for (const Replica::Pending& pending : c.core.pending()) {
      const std::string id = pending.command.Get("id")->as_string();
      if (!receipts.insert(c.name + " " + id).second) continue;  // (its receipt was lost: taken once)
      Json entry = Json::MakeObject();
      entry.Set("seq", static_cast<int64_t>(journal.items().size()) + 1);
      entry.Set("device", c.name);
      entry.Set("baseSeq", pending.base_seq);
      entry.Set("command", pending.command);
      journal.Push(std::move(entry));
      for (const Json& op : pending.command.Get("ops")->items()) {
        if (op.Get("op")->as_string() == "collection.delete") deleted.insert(op.Get("key")->as_string());
      }
    }
  }
  bool Pull(Computer& c) {
    if (!c.online || moving) return false;
    Deliver(c);
    c.core.Remote(journal, nullptr);
    return true;
  }
  // The sync core takes the oldest call: queued on its disk at once, sent if the Hub is there.
  void Work(Computer& c) {
    if (!c.up || c.calls.empty()) return;
    const std::string args = c.calls.front();
    c.calls.erase(c.calls.begin());
    Json command = *ParseJson(args).Get("command");
    const Json* own = command.Get("id");
    const std::string id = own && rules.own_id ? own->as_string() : "c" + std::to_string(++ids);
    command.Set("v", 2);
    command.Set("id", id);
    command.Set("cause", id);
    const bool made = c.core.Local(command);
    for (const Json& op : command.Get("ops")->items()) {
      const std::string key = op.Get("key")->as_string();
      if (op.Get("op")->as_string() == "collection.delete") {
        if (made) Lasting(c, key);
      } else {
        c.answers.push_back(key);
      }
    }
    if (Roll(2)) Deliver(c);
  }
  void Lasting(const Computer& c, const std::string& key) {
    if (c.pressed.contains(key)) lasting.insert(key);
  }
  void Hear(Computer& c) {
    if (!c.up || c.answers.empty()) return;
    const std::string key = c.answers.front();
    c.answers.erase(c.answers.begin());
    c.sending.erase(key);
    if (const auto one = c.memory.asked.find(key); one != c.memory.asked.end()) one->second.sent = true;
    if (const auto one = c.memory.handled.find(key); one != c.memory.handled.end()) one->second.sent = true;
  }
  void Write(Computer& c) {
    if (!c.up) return;
    c.disk = WriteArchiveMemory(c.memory);
    for (const std::string& key : c.pressed) Lasting(c, key);
  }
  // The sync core is started anew under the browser (a pairing, a Hub that moved): what waited for it is lost, and no answer comes.
  void Cut(Computer& c) {
    c.calls.clear();
    c.answers.clear();
    c.sending.clear();
  }
  void Stop(Computer& c, bool kill) {
    if (!c.up) return;
    if (!kill) Write(c);
    c.up = false;
    Cut(c);
    c.pressed.clear();
    if (&c == &study) about_to.clear();
  }
  void Start(Computer& c) {
    if (c.up) return;
    c.up = true;
    c.memory = ReadArchiveMemory(g_crypto, c.disk);
    c.seen = {};
  }
  ArchiveRecords Read(Computer& c) {
    Json members = Json::MakeArray();
    for (const std::string& name : {kKitchen, kAttic, kStudy}) {
      Json one = Json::MakeObject();
      one.Set("device", name);
      one.Set("role", "member");
      members.Push(std::move(one));
    }
    ArchiveRecords records;
    Check(ReadArchiveRecords(g_crypto, CanonicalJson(ArchiveRecordsAnswer(c.core.confirmed(), c.core.pending(), "vault", c.name, std::move(members))), &records), "the answer reads");
    if (open) records.tabs[kTab] = {kProfile, kStudy};
    return records;
  }
  // The browser of a computer that asks looks at the vault.
  void Look(Computer& c, bool reach) {
    if (!c.up || moving) return;
    const bool fresh = reach && Pull(c);
    c.seen = Read(c);
    const ArchiveAskerPlan plan = PlanArchiveAsker(c.seen, c.memory, c.sending, fresh, now);
    std::vector<std::string> remove;
    for (const std::string& key : plan.remove) {
      const auto one = c.memory.asked.find(key);
      if (rules.replan || one == c.memory.asked.end() || !one->second.undone) remove.push_back(key);
    }
    c.memory.missing = plan.missing;
    for (const std::string& key : plan.seen) c.memory.asked[key].sent = true;
    for (const std::string& key : plan.taken_back) c.memory.asked[key].undone = true;
    for (const ArchiveRequest& request : plan.withdraw) {
      c.memory.asked[request.key].undone = true;
      remove.push_back(request.key);
    }
    for (const ArchiveRequest& request : plan.told) {
      c.memory.asked.erase(request.key);
      remove.push_back(request.key);
    }
    for (const std::string& key : plan.forget) c.memory.asked.erase(key);
    for (const ArchiveRequest& request : plan.resend) {
      c.sending.insert(request.key);
      c.calls.push_back(ArchiveAskCommand(request));
    }
    if (const std::string args = ArchiveDeleteCommand(remove); !args.empty()) c.calls.push_back(args);
  }
  void Ask(Computer& c) {
    if (!c.up || c.seen.self.empty() || moving || !open || !OpenArchiveRequests(c.seen, c.memory, kTab, now).empty()) return;
    const ArchiveRequest request = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, c.name, now);
    c.memory.asked[request.key] = {request, "Soup", kUrl, "Study", "Default", "space", false, false};
    c.sending.insert(request.key);
    if (Roll(4)) Write(c);
    c.calls.push_back(ArchiveAskCommand(request));
  }
  void Undo(Computer& c) {
    if (!c.up || c.seen.self.empty()) return;
    const std::vector<std::string> keys = OpenArchiveRequests(c.seen, c.memory, kTab, now);
    if (keys.empty()) return;
    c.pressed.insert(keys.begin(), keys.end());
    if (moving && !rules.in_a_move) return;
    std::vector<std::string> calls;
    for (const std::string& key : keys) {
      if (const auto mine = c.memory.asked.find(key); mine != c.memory.asked.end()) {
        mine->second.undone = true;
        if (rules.never) calls.push_back(ArchiveNeverCommand(mine->second.request));
      } else if (rules.others) {
        c.memory.asked[key] = {.request = c.seen.requests.at(key), .undone = true};
      } else {
        c.seen.requests.erase(key);
      }
    }
    calls.push_back(ArchiveDeleteCommand(keys));
    if (!moving) c.calls.insert(c.calls.end(), calls.begin(), calls.end());
    if (Roll(4)) Write(c);
  }
  // The computer with the tab: decides on what it reads right after a pull.
  void HoldRead() {
    if (!study.up || !about_to.empty() || !Pull(study)) return;
    known_deleted = deleted;
    const ArchiveRecords records = Read(study);
    for (auto& [key, one] : study.memory.handled) {
      if (one.request.answer.empty()) one.request.answer = ArchiveOutcome({.ready = true, .count = open ? 1 : 0}, one.began, now);
    }
    const ArchiveHolderPlan plan = PlanArchiveHolder(records, study.memory, now);
    for (const std::string& key : plan.settled) study.memory.handled[key].sent = true;
    for (const ArchiveRequest& request : plan.look) {
      const ArchiveTab has{.ready = true, .count = open ? 1 : 0, .today = true, .url = kUrl, .archivable = true};
      const std::string step = ArchiveHolderStep(g_crypto, request, records, now, study.memory.handled.contains(request.key), true, has);
      if (step.empty() || step == "wait") continue;
      ArchiveHandled one{request, now, false};
      if (step == "archive") about_to.push_back(request);
      else one.request.answer = step;
      study.memory.handled[request.key] = one;
    }
    written = false;
    if (const std::string args = ArchivePutCommand(plan.answer, now); !args.empty()) study.calls.push_back(args);
  }
  void HoldWrite() {
    if (!study.up || about_to.empty()) return;
    Write(study);
    written = true;
  }
  void HoldClose() {
    if (!study.up || !written) return;
    for (const ArchiveRequest& request : about_to) {
      if (!open) continue;
      open = false;
      study.memory.handled[request.key].began = now;
      archived.insert(request.key);
      if (known_deleted.contains(request.key)) ++broken_promises;
    }
    about_to.clear();
    written = false;
  }
  // `late`: the computer with the tab is away until everything else has come to rest.
  void Run(bool late) {
    for (int step = 0, steps = 10 + Roll(60); step < steps; ++step) {
      now += 1000;
      Computer& c = Roll(2) ? kitchen : attic;
      switch (Roll(17)) {
        case 0: case 1: Ask(c); break;
        case 2: case 3: Undo(c); break;
        case 4: case 5: case 6: Work(c); break;
        case 7: Hear(c); break;
        case 8: Write(c); break;
        case 9: Stop(c, /*kill=*/Roll(2) == 0); break;
        case 10: Start(c); break;
        case 11: c.online = !c.online; break;
        case 12: Cut(c); break;
        case 13: moving = !moving && Roll(3) == 0; break;
        default: Look(c, Roll(2) == 0); break;
      }
      if (late) continue;
      switch (Roll(24)) {
        case 0: case 1: case 2: HoldRead(); break;
        case 3: case 4: case 5: HoldWrite(); break;
        case 6: case 7: case 8: HoldClose(); break;
        case 9: case 10: Work(study); break;
        case 11: Hear(study); break;
        case 12: Stop(study, /*kill=*/Roll(2) == 0); break;
        case 13: case 14: Start(study); break;
        case 15: study.online = !study.online; break;
        case 16: Cut(study); break;
        default: break;
      }
    }
    moving = false;
    for (Computer* c : {&kitchen, &attic, &study}) {
      Start(*c);
      c->online = true;
    }
    HoldWrite();  // (what it had decided already)
    HoldClose();
    const std::set<std::string> before = archived;
    const auto rest = [&](Computer* c) {
      while (!c->calls.empty()) Work(*c);
      while (!c->answers.empty()) Hear(*c);
      Deliver(*c);
    };
    for (int round = 0; round < 8; ++round) {
      for (Computer* c : {&kitchen, &attic}) {
        now += 1000;
        Look(*c, true);
        rest(c);
      }
    }
    for (int i = 0; i < 4; ++i) {
      now += kArchiveClosingMs;
      HoldRead();
      HoldWrite();
      HoldClose();
      rest(&study);
    }
    // Everything is at rest and everybody was heard: what was taken back and had not been carried out by then never is.
    for (const std::string& key : archived) broken_promises += !before.contains(key) && lasting.contains(key);
  }
};

void UndoHolds() {
  g_section = "Undo, in any order of events";
  constexpr int kRuns = 2500;
  // The first run in which the promise is broken, or kRuns.
  const auto first_broken = [](const StormRules& rules, int from = 0, int* archived = nullptr, int* undone = nullptr) {
    for (int run = from; run < from + kRuns; ++run) {
      Storm storm(static_cast<uint64_t>(run) + 1, rules);
      storm.Run(/*late=*/run % 2 == 0);
      if (storm.broken_promises > 0) return run - from;
      if (archived) *archived += !storm.archived.empty();
      if (undone) *undone += !storm.lasting.empty();
    }
    return kRuns;
  };
  int archived = 0, undone = 0;
  const int broken = first_broken({}, 0, &archived, &undone);
  Check(broken == kRuns, "never archived after an Undo that could reach the computer with the tab; run " + std::to_string(broken));
  Check(archived > kRuns / 5 && undone > kRuns / 5, "requests are carried out, and taken back: " + std::to_string(archived) + ", " + std::to_string(undone));
  // Each part taken out breaks it.
  Check(first_broken({.own_id = false}) < kRuns, "a request sent again under another command id");
  Check(first_broken({.never = false}, 6000) < kRuns, "an Undo of a request that was not queued yet");  // (a rare one: from a run near the first that shows it)
  Check(first_broken({.replan = false}) < kRuns, "an Undo that is not planned again");
  Check(first_broken({.others = false}) < kRuns, "an Undo of another computer's request that is not remembered");
  Check(first_broken({.in_a_move = false}) < kRuns, "an Undo while the Hub is being moved that is not remembered");
}

}  // namespace

int main() {
  Plain();
  Undone();
  Crashes();
  LostAnswer();
  Damaged();
  Late();
  TwoAsk();
  RulesMatter();
  LostItsRow();
  Dead();
  Offers();
  Plans();
  CameBack();
  Pruned();
  UndoHolds();
  std::printf("archive_request_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
