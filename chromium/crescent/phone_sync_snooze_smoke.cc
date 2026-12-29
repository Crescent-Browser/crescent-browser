// Copyright 2026 Crescent Authors. MIT License.
// Snooze over phone sync (docs/plans/all-snoozed-list.md, "The desktop", PR 1; docs/plans/profile-delete-and-snooze-integration.md, "Snooze"). The owner's required test comes first here: a pin
// snoozed on the phone, renamed on the computer, keeps its snooze (and the reverse, a due pin). The computer is a model built from the browser's own pieces (the collector's types and
// AppendProfile, PinSnooze, SnapshotKey, CopyCanHoldSnooze), the phone is a command into the core's Hub (DesktopHub on in-memory stores), and what runs between them is the real publisher
// and the real apply planner. Synthetic values; no browser, no network.
#include <stdio.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/phone_sync_snooze.h"
#include <native/core/sync/apply.h>
#include <native/core/sync/desktop.h>
#include <native/core/sync/providers/openssl_crypto.h>
#include <native/core/sync/publisher.h>
#include <native/core/sync/store.h>

namespace {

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

using namespace crescent::phone_sync;
using crescent::sync::ApplyAction;
using crescent::sync::ApplyPlan;
using crescent::sync::HubNode;
using crescent::sync::Published;
using crescent::sync::PublishNode;
using crescent::sync::PublishResult;
using crescent::sync::PublishSnapshot;

constexpr int64_t kWake = 1'900'000'000'000, kLater = 1'950'000'000'000, kPast = 1'700'000'000'000;  // snooze times
constexpr char kProfile[] = "11111111-1111-4111-8111-111111111111";
constexpr char kHome[] = "aaaaaaaa-0000-4000-8000-000000000001";

int64_t g_now = 1'800'000'000'000;
int64_t Now() { return ++g_now; }

// The Hub, as the computer's own DesktopHub holds it; the phone's commands go in as text.
struct Hub {
  crescent::sync::providers::OpenSslCrypto provider;
  crescent::sync::MemoryStore device, store;
  std::unique_ptr<crescent::sync::DesktopHub> hub;
  Hub() {
    crescent::sync::DesktopHub::Config config;
    config.crypto = provider.table();
    config.device_store = device.table();
    config.hub_store = store.table();
    config.now = Now;
    hub = std::make_unique<crescent::sync::DesktopHub>(std::move(config));
    Check(hub->OpenText(crescent::sync::Bytes(32, 0x42)).find("\"ok\":true") != std::string::npos, "the vault is founded");
  }
  std::string Call(const std::string& action, const std::string& args) { return hub->CallText(action, args); }
  std::map<std::string, HubNode> Nodes() { return crescent::sync::HubNodesOfAnswer(Call("tree", "{}")); }
  // A phone rewrites a pin's content, whole (SPEC 6.1); `snooze` 0 leaves the field out. Built as text: a wake time is an integer beyond what base::Value holds as one.
  bool PhoneSetsContent(const std::string& id, const std::string& url, const std::string& title, int64_t snooze) {
    const std::string content = "{\"url\":\"" + url + "\",\"title\":\"" + title + "\"" + (snooze ? ",\"snooze\":" + std::to_string(snooze) : std::string()) + "}";
    const std::string args = "{\"command\":{\"actor\":{\"type\":\"user\",\"name\":\"phone\"},\"ops\":[{\"op\":\"node.setContent\",\"id\":\"" + id + "\",\"content\":" + content + "}]}}";
    return Call("command", args).find("\"ok\":true") != std::string::npos;
  }
  std::string HubTitle(const std::string& id) { return Content(id).FindString("title") ? *Content(id).FindString("title") : std::string(); }
  int64_t HubSnooze(const std::string& id) {
    const base::DictValue content = Content(id);
    // The Hub stores integers; JSON reads them as int or double.
    const base::Value* v = content.Find("snooze");
    return v && v->is_int() ? v->GetInt() : v && v->is_double() ? static_cast<int64_t>(v->GetDouble()) : 0;
  }
  base::DictValue Content(const std::string& id) {
    const auto nodes = Nodes();
    const auto it = nodes.find(id);
    std::optional<base::DictValue> parsed = it == nodes.end() ? std::nullopt : base::JSONReader::ReadDict(it->second.content, base::JSON_PARSE_RFC);
    return parsed ? std::move(*parsed) : base::DictValue();
  }
};

// One pin as the model computer has it.
struct ModelPin {
  std::string id, url, title, name;  // `title` is the page's own, `name` what somebody calls the pin
  // The browser's own copies of the pin (tabs): none for a pin it keeps without a tab. A copy holds the snooze, and can sleep unless it is a page of a split view.
  struct Copy {
    int64_t until = 0;
    bool in_split = false;
  };
  std::vector<Copy> copies;
  std::optional<int64_t> kept;  // what the Profile keeps for the pin (RetainedPin): known, or not
  bool favorite = false;
};

struct Computer {
  std::vector<ModelPin> pins;
  bool broken_unknown_is_awake = false;  // the rule broken once: a pin with nothing to read passes 0 instead of nothing

  ModelPin* Find(const std::string& id) {
    for (ModelPin& p : pins) {
      if (p.id == id) return &p;
    }
    return nullptr;
  }
  // The collector's choice for a pin: the tab's snooze when a tab holds it, else what the Profile kept, else nothing.
  std::optional<int64_t> SnoozeOf(const ModelPin& pin) const {
    std::optional<int64_t> tab;
    if (!pin.copies.empty()) tab = pin.copies.front().until;
    const std::optional<int64_t> snooze = PinSnooze(tab, pin.kept);
    return !snooze && broken_unknown_is_awake ? std::optional<int64_t>(0) : snooze;
  }
  PublishSnapshot Snapshot() const {
    CollectedProfile profile;
    profile.id = kProfile;
    profile.name = "Personal";
    profile.spaces = {{kHome, "Home", ""}};
    for (const ModelPin& pin : pins) {
      CollectedPin collected;
      collected.identity = pin.id;
      collected.url = pin.url;
      collected.title = pin.title;
      collected.name = pin.name;
      collected.space = kHome;
      collected.favorite = pin.favorite;
      collected.snooze = SnoozeOf(pin);
      profile.pins.push_back(collected);
    }
    PublishSnapshot snapshot;
    AppendProfile(profile, &snapshot);
    return snapshot;
  }
  std::string HubId(const std::string& id) const { return std::string(kProfile) + "_" + id; }
};

struct Sync {
  Hub hub;
  Computer computer;
  std::string record;

  PublishResult Publish(const std::string& what) {
    const crescent::sync::HubCall call = [this](const std::string& action, const std::string& args) { return hub.Call(action, args); };
    const PublishResult result = crescent::sync::PublishNow(computer.Snapshot(), record, std::string(), call);
    Check(result.error.empty(), what + ": the send goes through (" + result.error + ")");
    record = result.record;
    return result;
  }
  // An apply round as the browser's executor runs it: SetPinContent for each kSetContent, with the snooze set on every copy that can hold it and the action done when no copy fails for any
  // other reason. Returns the plan.
  ApplyPlan Apply(const std::string& what) {
    const ApplyPlan plan = crescent::sync::PlanApply(computer.Snapshot(), Published::Parse(record), hub.Nodes());
    Check(plan.error.empty(), what + ": the plan is made");
    std::vector<bool> done;
    for (const ApplyAction& a : plan.actions) {
      ModelPin* pin = a.kind == ApplyAction::Kind::kSetContent ? computer.Find(a.id.substr(a.id.find('_') + 1)) : nullptr;
      bool ok = pin && !pin->copies.empty();
      if (ok && a.title_changed) pin->name = a.title;
      if (ok && a.url_changed) pin->url = a.url;
      if (ok && a.snooze_changed) {
        for (ModelPin::Copy& copy : pin->copies) {
          if (CopyCanHoldSnooze(/*pinned=*/true, copy.in_split, pin->favorite, a.snooze)) copy.until = a.snooze;
        }
        pin->kept = a.snooze;  // the Profile keeps what the pin has
      }
      done.push_back(ok);
    }
    record = crescent::sync::RecordTextAfterApply(plan, record, done, computer.Snapshot());
    return plan;
  }
};

const ApplyAction* ContentAction(const ApplyPlan& plan, const std::string& raw) {
  for (const ApplyAction& a : plan.actions) {
    if (a.kind == ApplyAction::Kind::kSetContent && a.id.size() >= raw.size() && a.id.compare(a.id.size() - raw.size(), raw.size(), raw) == 0) return &a;
  }
  return nullptr;
}

ModelPin Pin(const std::string& id, const std::string& title, int64_t until = 0) {
  ModelPin pin;
  pin.id = id;
  pin.url = "https://example.com/" + id;
  pin.title = title;
  pin.copies.push_back({until, false});
  return pin;
}

// The first publish: the Profile, its Space and three pins that are awake.
void Start(Sync* s) {
  s->computer.pins = {Pin("a", "A"), Pin("b", "B"), Pin("c", "C")};
  s->Publish("first publish");
}

// ---- the owner's required test ----
void SnoozedOnThePhoneRenamedOnTheComputer() {
  g_scenario = "snoozed on the phone, renamed on the computer";
  Sync s;
  Start(&s);
  Check(s.hub.PhoneSetsContent(s.computer.HubId("a"), "https://example.com/a", "A", kWake), "the phone snoozes A");
  const ApplyPlan plan = s.Apply("snoozed on the phone");
  const ApplyAction* a = ContentAction(plan, "_a");
  Check(plan.actions.size() == 1 && a && a->snooze_changed && a->snooze == kWake && !a->url_changed && !a->title_changed, "one change comes in: the snooze, nothing else");
  Check(s.computer.Find("a")->copies.front().until == kWake, "A sleeps on the computer");
  Check(s.Publish("nothing to send").ops == 0, "and nothing is sent back for it (no echo)");
  s.computer.Find("a")->name = "Renamed on the computer";
  const PublishResult sent = s.Publish("renamed on the computer");
  Check(sent.ops == 1, "one change is sent: the rename");
  Check(s.hub.HubTitle(s.computer.HubId("a")) == "Renamed on the computer" && s.hub.HubSnooze(s.computer.HubId("a")) == kWake, "the Hub has the new name and the phone's snooze");
  Check(crescent::sync::PlanApply(s.computer.Snapshot(), Published::Parse(s.record), s.hub.Nodes()).actions.empty(), "and the computer has nothing more to bring in");
  // The phone wakes it.
  Check(s.hub.PhoneSetsContent(s.computer.HubId("a"), "https://example.com/a", "Renamed on the computer", 0), "the phone wakes A");
  s.Apply("woken on the phone");
  Check(s.computer.Find("a")->copies.front().until == 0, "A is awake on the computer");
  Check(s.Publish("after the wake").ops == 0, "nothing is sent back");
}

// The reverse, and a pin that is already due.
void RenamedOnThePhoneSnoozedOnTheComputer() {
  g_scenario = "renamed on the phone, snoozed on the computer";
  Sync s;
  Start(&s);
  Check(s.hub.PhoneSetsContent(s.computer.HubId("b"), "https://example.com/b", "B on the phone", 0), "the phone renames B");
  s.computer.Find("b")->copies.front().until = kLater;  // the person snoozes it before the round comes in
  s.Apply("crossing");
  s.Publish("crossing");
  Check(s.hub.HubTitle(s.computer.HubId("b")) == "B on the phone" && s.hub.HubSnooze(s.computer.HubId("b")) == kLater, "the phone's name and the computer's snooze both hold");
  // Both touched the pin before either heard of the other: the computer's change is sent over the Hub's, only the part it changed, and the next round brings in the phone's name.
  s.Apply("the next round");
  Check(s.computer.Find("b")->name == "B on the phone" && s.computer.Find("b")->copies.front().until == kLater, "and so on the computer after the next round");
  Check(s.Publish("settled").ops == 0, "nothing more to send");
  // A due pin: its time has passed and it keeps it until it is opened.
  Check(s.hub.PhoneSetsContent(s.computer.HubId("c"), "https://example.com/c", "C", kPast), "the phone snoozes C for a time that is over");
  s.Apply("due");
  Check(s.computer.Find("c")->copies.front().until == kPast, "C is due on the computer: it keeps its time");
  s.computer.Find("c")->name = "C renamed";
  s.Publish("due and renamed");
  Check(s.hub.HubSnooze(s.computer.HubId("c")) == kPast && s.hub.HubTitle(s.computer.HubId("c")) == "C renamed", "renamed, it is still due on the Hub");
  s.computer.Find("c")->copies.front().until = 0;  // opened: awake
  s.Publish("opened");
  Check(s.hub.HubSnooze(s.computer.HubId("c")) == 0, "opened on the computer, it is awake on the Hub");
}

// A pin the browser has no tab of and keeps no wake time for: nothing is known, and nothing is said about the snooze (never 0, which wakes the pin on every phone).
void ANotKnownSnoozeIsNeverSentAsAwake() {
  for (const bool broken : {false, true}) {
    g_scenario = broken ? "rule broken once: nothing known is passed as awake" : "a pin with no tab and no known snooze";
    Sync s;
    Start(&s);
    // The person snoozes D here and the Hub has it; then its window closes, and the Profile keeps no wake time for it (unknown).
    s.computer.pins.push_back(Pin("d", "D"));
    s.computer.Find("d")->copies.front().until = kLater;
    s.Publish("D is made, asleep");
    Check(s.hub.HubSnooze(s.computer.HubId("d")) == kLater, "the Hub has D asleep");
    s.computer.Find("d")->copies.clear();
    s.computer.Find("d")->kept = std::nullopt;
    s.computer.broken_unknown_is_awake = broken;
    s.computer.Find("d")->name = "D renamed";
    s.Publish("renamed with no tab");
    if (broken) {
      Check(s.hub.HubSnooze(s.computer.HubId("d")) == 0, "(the broken rule wakes it on the Hub: the test sees it)");
    } else {
      Check(s.hub.HubTitle(s.computer.HubId("d")) == "D renamed" && s.hub.HubSnooze(s.computer.HubId("d")) == kLater, "the rename is sent and the snooze is not touched");
    }
  }
  g_scenario = "a phone snoozes a pin the computer has no tab of";
  Sync s;
  Start(&s);
  ModelPin d = Pin("d", "D");
  d.copies.clear();
  s.computer.pins.push_back(d);
  s.Publish("D is made");
  Check(s.hub.PhoneSetsContent(s.computer.HubId("d"), "https://example.com/d", "D", kWake), "the phone snoozes D");
  s.computer.Find("d")->name = "D renamed";
  s.Publish("renamed with no tab");
  Check(s.hub.HubTitle(s.computer.HubId("d")) == "D renamed" && s.hub.HubSnooze(s.computer.HubId("d")) == kWake, "the rename is sent and the phone's snooze is not touched");
  // No tab: the change cannot be brought in (not done, as today). A window opens and makes a tab from the kept pin, awake (nothing was kept): the round that follows brings the phone's
  // snooze into it before anything is sent.
  const ApplyPlan no_tab = s.Apply("no tab");
  Check(no_tab.actions.size() == 1 && ContentAction(no_tab, "_d") && ContentAction(no_tab, "_d")->snooze == kWake && s.computer.Find("d")->copies.empty(), "with no tab the snooze is planned and not made");
  s.computer.Find("d")->copies.push_back({0, false});
  s.Apply("a window opens");
  s.Publish("after the window");
  Check(s.computer.Find("d")->copies.front().until == kWake && s.hub.HubSnooze(s.computer.HubId("d")) == kWake, "the tab is asleep as the phone left it, and the Hub still has it");
}

// A kept pin whose snooze the Profile knows is sent as it is (RetainedPin carries it), and a tab made from it has it again.
void ARetainedPinKeepsItsSnooze() {
  g_scenario = "a retained pin";
  Sync s;
  Start(&s);
  s.computer.Find("a")->copies.front().until = kLater;  // snoozed on the computer
  s.Publish("snoozed on the computer");
  Check(s.hub.HubSnooze(s.computer.HubId("a")) == kLater, "the phone sees it");
  ModelPin* a = s.computer.Find("a");
  a->kept = a->copies.front().until;  // RetainPin keeps the wake time
  a->copies.clear();                  // every window of the Profile closed
  Check(s.computer.SnoozeOf(*a) == std::optional<int64_t>(kLater), "with no tab the collector passes what the Profile kept");
  Check(s.Publish("no window").ops == 0 && s.hub.HubSnooze(s.computer.HubId("a")) == kLater, "so nothing changes on the Hub");
  a->name = "A renamed";
  s.Publish("renamed with no tab");
  Check(s.hub.HubSnooze(s.computer.HubId("a")) == kLater, "a rename keeps the snooze");
  // A window opens: the tab made from the kept pin has the wake time (SpaceTabSpec::snooze_until_ms) and reads as asleep, not awake.
  a->copies.push_back({a->kept.value_or(0), false});
  Check(s.Publish("a window opens").ops == 0 && s.hub.HubSnooze(s.computer.HubId("a")) == kLater, "and a tab made from it does not wake it");
}

// A copy that cannot sleep (a page of a split view): the action is done, and the phone's snooze is left alone.
void ACopyThatCannotSleep() {
  g_scenario = "a page of a split view";
  Sync s;
  Start(&s);
  s.computer.Find("a")->copies.front().in_split = true;
  Check(s.hub.PhoneSetsContent(s.computer.HubId("a"), "https://example.com/a", "A", kWake), "the phone snoozes A, which is a page of a split view here");
  const ApplyPlan plan = s.Apply("split");
  Check(plan.actions.size() == 1 && !CopyCanHoldSnooze(true, true, false, kWake) && CopyCanHoldSnooze(true, true, false, 0), "a split page cannot sleep, and can be woken");
  Check(s.computer.Find("a")->copies.front().until == 0, "it stays awake");
  const PublishResult sent = s.Publish("after the split");
  Check(sent.ops == 0 && s.hub.HubSnooze(s.computer.HubId("a")) == kWake, "the browser's awake is not sent over the phone's snooze");
  Check(crescent::sync::PlanApply(s.computer.Snapshot(), Published::Parse(s.record), s.hub.Nodes()).actions.empty(), "and the next round plans nothing");
}

// The rules that decide what is sent, on their own.
void Rules() {
  g_scenario = "the collector's rules";
  Check(PinSnooze(kWake, std::nullopt) == std::optional<int64_t>(kWake), "a tab's snooze is passed");
  Check(PinSnooze(0, kWake) == std::optional<int64_t>(0), "a tab that is awake is passed as awake, over what the Profile kept (the tab is the truth)");
  Check(PinSnooze(std::nullopt, kWake) == std::optional<int64_t>(kWake), "no tab: what the Profile kept");
  Check(!PinSnooze(std::nullopt, std::nullopt).has_value(), "no tab and nothing kept: not known, so not passed (never 0)");
  Check(CopyCanHoldSnooze(true, false, false, kWake) && !CopyCanHoldSnooze(false, false, false, kWake) && !CopyCanHoldSnooze(true, false, true, kWake) && CopyCanHoldSnooze(false, true, true, 0),
        "a pinned page that is not a Favorite or a split page can sleep; anything can be woken");
  // The snapshot key has the snooze in both keys: a snooze on its own is sent.
  Computer c;
  c.pins = {Pin("a", "A")};
  const PublishSnapshot awake = c.Snapshot();
  c.pins[0].copies.front().until = kWake;
  const PublishSnapshot asleep = c.Snapshot();
  Check(SnapshotKey(awake) != SnapshotKey(asleep), "a pin that falls asleep changes the snapshot's key");
  Check(SnapshotKey(awake, false) != SnapshotKey(asleep, false), "and its structure key: the gate would otherwise hold a snooze back until something else changed");
  c.pins[0].copies.front().until = kLater;
  Check(SnapshotKey(asleep) != SnapshotKey(c.Snapshot()) && SnapshotKey(asleep, false) != SnapshotKey(c.Snapshot(), false), "so does a changed wake time");
  c.pins[0].copies.clear();
  c.pins[0].kept = std::nullopt;
  const PublishSnapshot unknown = c.Snapshot();
  Check(!unknown.nodes.back().snooze.has_value() && SnapshotKey(unknown) != SnapshotKey(awake), "a pin whose snooze is not known is not the same as one that is awake");
}

}  // namespace

int main() {
  base::AtExitManager exit_manager;
  SnoozedOnThePhoneRenamedOnTheComputer();
  RenamedOnThePhoneSnoozedOnTheComputer();
  ANotKnownSnoozeIsNeverSentAsAwake();
  ARetainedPinKeepsItsSnooze();
  ACopyThatCannotSleep();
  Rules();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
