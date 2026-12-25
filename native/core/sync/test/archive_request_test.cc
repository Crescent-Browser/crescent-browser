// Copyright 2026 Crescent Authors. MIT License.
// Archive requests (archive_request.h, SPEC 6.14): the memory on disk, both sides' plans, what a row offers, and two computers played against one vault, for every rule once with it and once
// without: a scenario that ends the same without its rule proves nothing. The records themselves are held by vectors/archive-requests.json (vectors_more.cc); the guard in place is
// desktop_replica_test.cc.
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/archive_request.h"
#include "native/core/sync/json.h"
#include "native/core/sync/providers/openssl_crypto.h"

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
    Check(ReadArchiveRecords(g_crypto, CanonicalJson(ArchiveRecordsAnswer(state, {}, device, std::move(list))), &records), "the answer reads");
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
  Check(w.told == Told{"refused:gone"} && w.settings.empty() && !w.pull_wanted, "taken back, and said");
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
  late.now += kArchiveClosingMs;
  late.Holder();
  late.Asker(kKitchen);
  Check(late.told == Told({"refused:gone", "done"}) && late.here.size() == 1 && late.settings.empty(), "a late done is told, and the page listed here");
  World pinned;
  pinned.Ask(kKitchen);
  pinned.tabs[0].pinned = true;
  pinned.Asker(kKitchen);
  Check(pinned.told == Told{"refused:pinned"} && pinned.settings.empty(), "a tab that is a pin now");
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
  Check(gone.forget == Told{request.key} && gone.told.empty(), "one that is nowhere is forgotten, and nothing is said");
  // Asked, and the browser quit before the request was even queued: it is made again, not forgotten.
  memory.asked[request.key].sent = false;
  const ArchiveAskerPlan again = PlanArchiveAsker(records, memory, {}, true, kNow);
  Check(again.forget.empty() && again.resend == std::vector<ArchiveRequest>{request}, "one that never left is sent again");
  Check(PlanArchiveAsker(records, memory, {request.key}, true, kNow).resend.empty() && PlanArchiveAsker(records, memory, {}, true, kNow + 8 * kArchiveDayMs).resend.empty(), "not while it is on its way, nor when it is too old");
  memory.asked[request.key].undone = true;
  Check(PlanArchiveAsker(records, memory, {}, true, kNow).resend.empty(), "nor when it was taken back");
  memory.asked[request.key].undone = false;
  memory.asked[request.key].sent = true;
  // Somebody else's requests are nobody's business here.
  const ArchiveRequest other = MakeArchiveRequest(g_crypto, kTab, kStudy, kUrl, kAttic, kNow - 9 * kArchiveDayMs);
  records.requests[other.key] = other;
  Check(PlanArchiveAsker(records, memory, {}, true, kNow).remove.empty() && PlanArchiveHolder(records, memory, kNow).remove.empty(), "another's record is left alone");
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
  std::printf("archive_request_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
