// Copyright 2026 Crescent Authors. MIT License.
// Deleting a Profile through the host's path (docs/plans/profile-delete-and-snooze-integration.md, "Deleting a Profile"): the browser is a model built from the host's own pieces (the
// collector's types and AppendProfile, which lists a Profile with no window as its Spaces and not covered; NodeIds and KeepMovedSpace for a moved Space; the host's list of deleted Profiles
// and what a start does with it; DeletedToCover), and what runs between it and the Hub is the real publisher (PublishNow, ForgetDeletedProfile, UnmarkDeletedProfile) against the core's Hub
// (DesktopHub on in-memory stores). Three things of the core's fifth re-check and two of its sixth touch the host and are checked here:
//   1. a snapshot of a moved Space that is stale (the receiving Profile's registry read before the move shows, or the Profile not listed) is recovered by the next send: the Space comes back
//      with its pins and folder (the host holds sends while a Space moves, so this is a second line of defence);
//   2. a deletion called off with no window open: unmark, one send, and the Profile comes out of the Trash with everything that went in with it (pins included);
//   3. a Profile deleted before any send reached the Hub, then called off and sent, is created on the Hub;
//   4. (sixth re-check) an apply round with no window open is not made: a Profile that is owed one stays owed, a round that reads it ends the debt, and an action planned into a Profile the
//      round did not read is refused (PhoneSync::OnApplyRead's ApplyRoundMayRun and RunApplyActions, the same functions, between the real planner and a model browser);
//   5. (sixth re-check) a deletion called off is reported as owing its round again: delete -> unmark -> send -> the round runs and clears it.
// Synthetic values; no browser, no network.
#include <stdio.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/profile_delete_policy.h"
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

using namespace crescent;
using namespace crescent::phone_sync;
using crescent::sync::HubNode;
using crescent::sync::PublishNode;
using crescent::sync::PublishResult;
using crescent::sync::PublishSnapshot;

constexpr char kA[] = "11111111-1111-4111-8111-111111111111";  // the Profile that is deleted
constexpr char kB[] = "22222222-2222-4222-8222-222222222222";  // the one that stays (no window in some scenarios)
constexpr char kSpaceA[] = "aaaaaaaa-0000-4000-8000-000000000001";
constexpr char kSpaceB[] = "bbbbbbbb-0000-4000-8000-000000000001";

int64_t g_now = 1'800'000'000'000;
int64_t Now() { return ++g_now; }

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
  std::map<std::string, HubNode> Nodes() { return crescent::sync::HubNodesOfAnswer(hub->CallText("tree", "{}")); }
  // Whether the node is live: its chain of parents reaches the root without passing the Trash.
  bool Live(const std::string& id) {
    const std::map<std::string, HubNode> nodes = Nodes();
    std::string at = id;
    for (int step = 0; step < 64; ++step) {
      const auto it = nodes.find(at);
      if (it == nodes.end()) return false;
      const std::string& parent = it->second.parent;
      if (parent == "root") return true;
      if (parent == "trash") return false;
      at = parent.rfind("fav:", 0) == 0 ? parent.substr(4) : parent;
    }
    return false;
  }
  bool Has(const std::string& id) { return Nodes().count(id) > 0; }
  std::string ParentOf(const std::string& id) {
    const auto nodes = Nodes();
    const auto it = nodes.find(id);
    return it == nodes.end() ? std::string("(none)") : it->second.parent;
  }
};

// One Profile as the model browser has it.
struct ModelProfile {
  std::string id, folder, name;
  bool exists = true;
  bool window = true;  // with a window its pages are read and it is covered; without, it is listed with its Spaces
  bool ephemeral = false;  // a temporary Profile (a policy can force them): never published
  CollectedProfile data;
};

CollectedPin Pin(const std::string& id, const std::string& space, const std::string& folder = std::string()) {
  CollectedPin pin;
  pin.identity = id;
  pin.url = "https://example.com/" + id;
  pin.title = id;
  pin.space = space;
  pin.folder = folder;
  return pin;
}

// The host: the Hub, the record, the ids and the list of deleted Profiles, with the model browser's Profiles.
struct Host {
  Hub hub;
  std::string record;
  NodeIds ids;
  DeletedList deleted;
  std::vector<ModelProfile> profiles;
  std::set<std::string> extra_covered;  // Profiles the snapshot also speaks for (the ones the browser has lost: GoneProfiles)

  ModelProfile* Find(const std::string& id) {
    for (ModelProfile& p : profiles) {
      if (p.id == id) return &p;
    }
    return nullptr;
  }
  // What the browser has (CollectPublishSnapshot): every Profile that exists, one with no window as its Spaces and not covered.
  PublishSnapshot Looked() {
    PublishSnapshot s;
    for (const ModelProfile& p : profiles) {
      if (p.exists && ProfileMayBePublished(true, false, false, p.ephemeral)) AppendProfile(p.data, &s, &ids, p.window);  // (the collector: CollectPublishSnapshot)
    }
    return s;
  }
  // What every send takes (PhoneSync::BuildSnapshot): what the browser has, and the deleted ones it does not list covered.
  PublishSnapshot Snapshot() {
    PublishSnapshot s = Looked();
    for (const std::string& id : DeletedToCover(CoverableDeletedIds(deleted), s)) s.covered.insert(id);
    for (const std::string& id : extra_covered) s.covered.insert(id);
    return s;
  }
  // A phone's command on one node (trash, purge).
  void HubOp(const char* op, const std::string& id) {
    hub.hub->CallText("command", std::string("{\"command\":{\"actor\":{\"type\":\"user\",\"name\":\"phone\"},\"ops\":[{\"op\":\"") + op + "\",\"id\":\"" + id + "\"}]}}");
  }
  PublishResult Send(const std::string& what) {
    const crescent::sync::HubCall call = [this](const std::string& action, const std::string& args) { return hub.hub->CallText(action, args); };
    const PublishResult result = crescent::sync::PublishNow(Snapshot(), record, std::string(), call);
    Check(result.error.empty(), what + ": the send goes through (" + result.error + ")");
    record = result.record;
    return result;
  }
  // The deletion is certain: the id goes on the list, then it is forgotten in the record with what the browser has then (the Profile gone).
  void Delete(const std::string& id) {
    ModelProfile* p = Find(id);
    AddDeleted(&deleted, {id, p->folder});
    p->exists = false;
    const crescent::sync::ForgetResult forgot = crescent::sync::ForgetDeletedProfile(record, id, Snapshot());
    Check(forgot.error.empty(), "the delete is forgotten in the record: " + forgot.error);
    record = forgot.record;
  }
  // A phone makes a pin under `parent` (a Hub id): a command on the Hub, as a phone's is.
  void PhonePin(const std::string& id, const std::string& parent) {
    const std::string args = "{\"command\":{\"actor\":{\"type\":\"user\",\"name\":\"phone\"},\"ops\":[{\"op\":\"node.create\",\"id\":\"" + id + "\",\"type\":\"pin\",\"parent\":\"" + parent +
                             "\",\"pos\":\"z\",\"content\":{\"url\":\"https://phone.example/" + id + "\",\"title\":\"Made on the phone\"}}]}}";
    hub.hub->CallText("command", args);
    Check(hub.Has(id), "the phone's pin is on the Hub");
  }
  // A phone moves a node to `parent` (a Hub id, "fav:<profile>" for a Profile's Favorites): a command on the Hub, as a phone's is.
  void PhoneMove(const std::string& id, const std::string& parent) {
    hub.hub->CallText("command", "{\"command\":{\"actor\":{\"type\":\"user\",\"name\":\"phone\"},\"ops\":[{\"op\":\"node.move\",\"id\":\"" + id + "\",\"parent\":\"" + parent + "\",\"pos\":\"n\"}]}}");
    Check(hub.ParentOf(id) == parent, "the phone's move is on the Hub");
  }
  // What a purge that moved a page into a kept Profile leaves in the record: that Profile is owed an apply round (the core's own tests reach it through a real purge, 32 days on).
  void SeedOwed(const std::set<std::string>& owed) {
    crescent::sync::Published published = crescent::sync::Published::Parse(record);
    published.owed = owed;
    record = published.Serialize();
  }
  std::set<std::string> Owed() const { return crescent::sync::Published::Parse(record).owed; }
  // PurgeNow as the hourly timer makes it: its words on what is owed.
  crescent::sync::PurgeResult Purge() {
    const crescent::sync::HubCall call = [this](const std::string& action, const std::string& args) { return hub.hub->CallText(action, args); };
    const crescent::sync::PurgeResult result = crescent::sync::PurgeNow(record, Now(), call);
    Check(result.error.empty(), std::string("the purge look goes through (") + result.error + ")");
    record = result.record;
    return result;
  }
  // One apply round as PhoneSync::OnApplyRead makes it: the Hub's tree, what the browser has, no round at all when nothing is covered (ApplyRoundMayRun), the planner's plan, its actions
  // through RunApplyActions with a browser that makes a phone's pin, and the record kept (RecordTextAfterApply, with what the browser has after).
  struct Round {
    bool ran = false;
    size_t actions = 0, made = 0, refused = 0;
    std::set<std::string> reached;
  };
  Round Apply() {
    Round round;
    const PublishSnapshot snapshot = Looked();
    if (!ApplyRoundMayRun(snapshot)) return round;
    round.ran = true;
    const crescent::sync::ApplyPlan plan = crescent::sync::PlanApply(snapshot, crescent::sync::Published::Parse(record), hub.Nodes());
    round.actions = plan.actions.size();
    round.reached = plan.reached;
    const std::vector<bool> done = RunApplyActions(plan, snapshot, [this, &round](const crescent::sync::ApplyAction& a) { return MakePin(a, &round); }, &round.refused);
    record = crescent::sync::RecordTextAfterApply(plan, record, done, Looked());
    return round;
  }
  // The model browser makes a phone's pin in the Space it was made under (only pins are modelled).
  bool MakePin(const crescent::sync::ApplyAction& a, Round* round) {
    ModelProfile* p = Find(a.profile);
    if (!p) return false;
    if (a.kind == crescent::sync::ApplyAction::Kind::kOrder) return true;  // (one pin in the list: it is in order)
    if (a.kind != crescent::sync::ApplyAction::Kind::kCreate || a.type != "pin") return false;
    for (const CollectedSpace& space : p->data.spaces) {
      if (ids.HubId(a.profile, space.id) != a.parent) continue;
      const std::string raw = ids.Adopt(a.profile, a.id, [](const std::string&) { return false; });
      CollectedPin pin = Pin(raw, space.id);
      pin.url = a.url;  // the pin the browser makes has the phone's address and title
      pin.title = a.title;
      p->data.pins.push_back(pin);
      ++round->made;
      return true;
    }
    return false;
  }
  // A start: the list is walked; what still exists comes off it and is unmarked (the host's PhoneSync::ReconcileDeletedProfiles).
  // `hub_folders`: the Hub's own list of the Profiles it has read (profiles.json: id -> folder); by default the folders the model's Profiles have, as the Hub read them before the deletion.
  void Start(const std::map<std::string, std::string>* hub_folders = nullptr) {
    std::map<std::string, std::string> model_folders;
    for (const ModelProfile& p : profiles) model_folders[p.id] = p.folder;
    const std::map<std::string, std::string>& folders = hub_folders ? *hub_folders : model_folders;
    const ReconcilePlan plan = PlanReconcile(deleted, [&](const DeletedProfile& listed) {
      ModelProfile* p = Find(listed.id);
      return ExistenceOf(listed, p && p->exists, p && p->exists ? std::optional<std::string>(p->id) : std::nullopt, LinkOf(listed, /*folders_read=*/true, folders));
    });
    for (const DeletedProfile& listed : plan.unmark) DropDeleted(&deleted, listed.id);
    for (const DeletedProfile& listed : plan.unmark) {
      const crescent::sync::ForgetResult unmarked = crescent::sync::UnmarkDeletedProfile(record, listed.id);
      Check(unmarked.error.empty(), "the deletion called off is unmarked: " + unmarked.error);
      record = unmarked.record;
    }
  }
};

CollectedProfile Profile(const std::string& id, const std::string& name) {
  CollectedProfile p;
  p.id = id;
  p.name = name;
  return p;
}

// Profile A: a Space with two pins, a folder, and a pin in it; Profile B: a Space of its own.
void Setup(Host* h, bool b_has_window) {
  ModelProfile a;
  a.id = kA;
  a.folder = "Default";
  a.name = "Personal";
  a.data = Profile(kA, "Personal");
  a.data.spaces = {{kSpaceA, "Reading", ""}};
  a.data.folders = {{"fold-a", "Saved", kSpaceA, "", std::nullopt, std::nullopt}};
  a.data.pins = {Pin("pin-a1", kSpaceA), Pin("pin-a2", kSpaceA), Pin("pin-a3", kSpaceA, "fold-a")};
  ModelProfile b;
  b.id = kB;
  b.folder = "Profile 2";
  b.name = "Work";
  b.window = b_has_window;
  b.data = Profile(kB, "Work");
  b.data.spaces = {{kSpaceB, "Home", ""}};
  b.data.pins = {Pin("pin-b1", kSpaceB)};
  h->profiles = {a, b};
}

std::string Hid(const std::string& profile, const std::string& raw, const Host& h) { return h.ids.HubId(profile, raw); }

// 1. A Space moved to a Profile with no window, and a snapshot that does not show the move yet.
void AStaleSnapshotOfAMovedSpace() {
  for (const bool recovered : {true, false}) {
    g_scenario = recovered ? "a stale snapshot of a moved Space: the receiving Profile is listed without it" : "a stale snapshot of a moved Space: the receiving Profile is not listed at all";
    Host h;
    Setup(&h, /*b_has_window=*/false);
    h.Send("the first send");
    const std::string space = Hid(kA, kSpaceA, h), pin1 = Hid(kA, "pin-a1", h), pin3 = Hid(kA, "pin-a3", h), fold = Hid(kA, "fold-a", h);
    Check(h.hub.Live(space) && h.hub.Live(pin1) && h.hub.Live(pin3) && h.hub.Live(fold), "the Space, its folder and its pins are on the Hub");

    // "Move its Spaces": the receiving Profile's registry gets the Space with its ids kept, and the old Profile loses it.
    MovedSpace moved;
    moved.from_profile = kA;
    moved.to_profile = kB;
    moved.space_from = moved.space_to = kSpaceA;
    moved.folders = {{"fold-a", "fold-a"}};
    moved.pins = {"pin-a1", "pin-a2", "pin-a3"};
    Check(KeepMovedSpace(moved, &h.ids), "the Space's ids are kept");
    ModelProfile* a = h.Find(kA);
    ModelProfile* b = h.Find(kB);
    const CollectedProfile receiving_before = b->data;
    b->data.spaces.push_back({kSpaceA, "Reading", ""});
    a->data.spaces.clear();
    a->data.folders.clear();
    a->data.pins.clear();
    a->data.spaces = {{"aaaaaaaa-0000-4000-8000-0000000000ff", "Home", ""}};  // a Profile keeps one Space: an empty Home takes its place
    // Step 0 reads the receiving Profile's registry before the move shows in it (or, broken once, does not list the Profile at all).
    ModelProfile stale_b = *b;
    b->data = receiving_before;
    if (!recovered) b->exists = false;
    const PublishResult stale = h.Send("the stale send");
    // A Space that is only missing (nothing noted it as deleted, and its pins are still live) is lost, not removed: it stays on the Hub (the old rule trashed it "as a Space closed"). The deletion that IS the person's is 8b below.
    Check(h.hub.Live(space) && h.hub.Live(pin1) && h.hub.Live(pin3) && h.hub.Live(fold), "the stale snapshot trashes nothing: a Space that is only missing is lost, not deleted");
    // The next send lists it under its new Profile.
    *b = stale_b;
    b->exists = true;
    h.Send("the next send");
    Check(h.hub.Live(space) && h.hub.ParentOf(space) == kB, "the next send brings the Space back, under the Profile it moved to: " + h.hub.ParentOf(space));
    Check(h.hub.Live(pin1) && h.hub.Live(Hid(kA, "pin-a2", h)) && h.hub.Live(fold) && h.hub.Live(pin3), "and with it its pins, its folder and the pin in the folder: all of what was dropped in the same send");
    // The old Profile is deleted now; what moved stays.
    h.Delete(kA);
    h.Send("after the delete");
    Check(h.hub.Live(space) && h.hub.Live(pin1) && h.hub.Live(pin3) && !h.hub.Live(kA), "the old Profile is in the Trash and the moved Space, with its pins, is not");
    (void)stale;
  }
}

// 2. A deletion called off with no window open: everything that went into the Trash comes out.
void ACalledOffDeleteWithNoWindow() {
  g_scenario = "a deletion called off, the Profile has no window";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  const std::string space = Hid(kB, kSpaceB, h), pin = Hid(kB, "pin-b1", h);
  Check(h.hub.Live(space) && h.hub.Live(pin), "Work's Space and pin are on the Hub");
  h.Delete(kB);
  h.Send("the delete");
  Check(!h.hub.Live(kB) && !h.hub.Live(space) && !h.hub.Live(pin), "deleted: the Profile, its Space and its pin are in the Trash");
  // The next start: the Profile is there, with no window open yet (a window that is not open cannot cover it, so only the unmark can bring it back).
  ModelProfile* b = h.Find(kB);
  b->exists = true;
  b->window = false;
  h.Start();
  Check(h.deleted.empty(), "the Profile comes off the list of deleted ones");
  h.Send("the one send after the unmark");
  Check(h.hub.Live(kB) && h.hub.Live(space) && h.hub.Live(pin), "that send takes the Profile out of the Trash, with its Space and its pin: " + h.hub.ParentOf(kB) + " " + h.hub.ParentOf(pin));
  // The window opens: nothing is lost, nothing is sent.
  b->window = true;
  const PublishResult again = h.Send("a window opens");
  Check(again.ops == 0 && h.hub.Live(pin), "and when a window opens there is nothing to send");
  const crescent::sync::Published after = crescent::sync::Published::Parse(h.record);
  Check(after.entries.count(kB) && !after.entries.at(kB).deleted_profile, "the record no longer marks it as deleted: it is never purged");
}

// 3. A Profile deleted before any send reached the Hub, called off, then sent.
void AProfileNeverSent() {
  g_scenario = "a Profile deleted before any send, then called off";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  // Phone sync was off: nothing was sent. The deletion is forgotten in an empty record.
  h.Delete(kB);
  Check(!h.record.empty() && crescent::sync::Published::Readable(h.record), "the delete leaves a record that holds the Profile's mark");
  ModelProfile* b = h.Find(kB);
  b->exists = true;
  b->window = false;
  h.Start();
  Check(h.deleted.empty(), "called off: the Profile is not on the list");
  h.Send("the first send, after the unmark");
  Check(h.hub.Live(kB) && h.hub.Live(Hid(kB, kSpaceB, h)), "the Profile and its Space reach the Hub: " + h.hub.ParentOf(kB));
  Check(h.hub.Live(kA) && h.hub.Live(Hid(kA, "pin-a1", h)), "and the other Profile is as it was");
  b->window = true;
  h.Send("a window opens");
  Check(h.hub.Live(Hid(kB, "pin-b1", h)), "its pin follows when a window opens");
}

// 4. ForgetDeletedProfile is given what the browser has outside the Profile, named by the Hub's ids: a pin that moved with its Space and was not sent yet keeps its text in the record when the ids are read; named by
// ids of the browser's own (the ids not read, as while phone sync is off) it looks like a pin closed in the deleted Profile and loses its text there, which the next apply round only has to bring
// back. The host reads the ids from their file for that call, so that it does not.
void ForgetNamesMovedPagesByTheHubsIds() {
  for (const bool ids_read : {true, false}) {
    g_scenario = ids_read ? "a moved Space, the ids are read" : "a moved Space, the ids are not read (the rule broken once)";
    Host h;
    Setup(&h, /*b_has_window=*/true);
    h.Send("the first send");
    MovedSpace moved;
    moved.from_profile = kA;
    moved.to_profile = kB;
    moved.space_from = moved.space_to = kSpaceA;
    moved.folders = {{"fold-a", "fold-a"}};
    moved.pins = {"pin-a1", "pin-a2", "pin-a3"};
    KeepMovedSpace(moved, &h.ids);
    ModelProfile* a = h.Find(kA);
    ModelProfile* b = h.Find(kB);
    b->data.spaces.push_back({kSpaceA, "Reading", ""});
    b->data.folders = {{"fold-a", "Saved", kSpaceA, "", std::nullopt, std::nullopt}};
    for (const CollectedPin& pin : a->data.pins) b->data.pins.push_back(pin);
    a->data.spaces = {{"aaaaaaaa-0000-4000-8000-0000000000ff", "Home", ""}};
    a->data.folders.clear();
    a->data.pins.clear();
    // The move has not been sent yet (the record still has the pins as the old Profile's): what Forget is told the browser has is what keeps their text.
    const std::string hub_pin = Hid(kA, "pin-a1", h);
    h.deleted.push_back({kA, "Default"});
    a->exists = false;
    NodeIds empty;
    PublishSnapshot remaining;
    for (const ModelProfile& p : h.profiles) {
      if (p.exists) AppendProfile(p.data, &remaining, ids_read ? &h.ids : &empty, p.window);
    }
    const crescent::sync::ForgetResult forgot = crescent::sync::ForgetDeletedProfile(h.record, kA, remaining);
    const crescent::sync::Published after = crescent::sync::Published::Parse(forgot.record);
    const bool kept = after.entries.count(hub_pin) && !after.entries.at(hub_pin).content.empty();
    Check(forgot.error.empty(), "the delete is forgotten");
    Check(kept == ids_read, ids_read ? "the moved pin keeps its text in the record" : "(without the ids the moved pin loses its text in the record: the test sees it)");
  }
}

// 4. An apply round with no window open (the sixth re-check): the browser read none of its Profiles, so no round is made and nothing owed is let go of.
void AnApplyRoundWithNoWindow() {
  g_scenario = "an apply round with no window open";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  const std::string work_space = Hid(kB, kSpaceB, h);
  const std::string phone_pin = "cccccccc-0000-4000-8000-000000000001";
  // A purge moved a page into Work and no round has reached Work since; and a phone made a pin in Work's Space.
  h.SeedOwed({kB});
  h.PhonePin(phone_pin, work_space);
  Check(h.Purge().apply_owed, "a look says an apply round is owed");

  for (ModelProfile& p : h.profiles) p.window = false;
  const PublishSnapshot none = h.Looked();
  Check(none.covered.empty() && !none.nodes.empty(), "no window is open: every Profile is listed and none is covered");
  Check(!ApplyRoundMayRun(none), "so no round may run");
  const Host::Round blind = h.Apply();
  Check(!blind.ran && blind.made == 0 && h.Owed() == std::set<std::string>{kB}, "no round runs, and Work is still owed one");
  Check(h.Purge().apply_owed && h.Owed() == std::set<std::string>{kB}, "the next look still says so");

  // What the planner would say to a snapshot that covers nothing (it reads that as "every Profile listed"): it names the phone's pin, and reaches no Profile. Run anyway, nothing is made and
  // nothing is let go of.
  const crescent::sync::ApplyPlan blind_plan = crescent::sync::PlanApply(none, crescent::sync::Published::Parse(h.record), h.hub.Nodes());
  Check(!blind_plan.actions.empty() && blind_plan.reached.empty(), "the planner names the pin and reaches no Profile: " + std::to_string(blind_plan.actions.size()) + " actions, " + std::to_string(blind_plan.reached.size()) + " reached");
  size_t refused = 0, ran = 0;
  const std::vector<bool> done = RunApplyActions(blind_plan, none, [&ran](const crescent::sync::ApplyAction&) { ++ran; return true; }, &refused);
  Check(ran == 0 && refused == blind_plan.actions.size() && std::find(done.begin(), done.end(), true) == done.end(), "run anyway, no action is made: every one is refused");
  Check(crescent::sync::Published::Parse(crescent::sync::RecordTextAfterApply(blind_plan, h.record, done, none)).owed == std::set<std::string>{kB}, "and the record still owes Work");

  // Personal has a window and Work has none: the round reads Personal only. Work stays owed; the phone's pin is not made.
  h.Find(kA)->window = true;
  const PublishSnapshot only_a = h.Looked();
  Check(only_a.covered == std::set<std::string>{kA}, "one window is open, Personal's");
  const Host::Round personal = h.Apply();
  Check(personal.ran && personal.reached == std::set<std::string>{kA} && personal.made == 0, "the round reads Personal only: it makes nothing in Work");
  Check(h.Owed() == std::set<std::string>{kB} && h.Purge().apply_owed, "and Work is still owed one");
  // The plan made against everything (no window) and run against Personal's alone: the action in Work is refused.
  size_t refused_in_work = 0, run_in_work = 0;
  RunApplyActions(blind_plan, only_a, [&run_in_work](const crescent::sync::ApplyAction&) { ++run_in_work; return true; }, &refused_in_work);
  Check(run_in_work == 0 && refused_in_work == blind_plan.actions.size(), "an action planned into Work is refused by a round that read Personal alone");

  // Work's window opens: the round reaches it, makes the phone's pin, and the debt is ended.
  h.Find(kB)->window = true;
  const Host::Round work = h.Apply();
  Check(work.ran && work.reached.count(kB) && work.made == 1 && work.refused == 0, "Work's window opens: the round reaches Work and makes the pin: made " + std::to_string(work.made));
  Check(h.Owed().empty() && !h.Purge().apply_owed, "and nothing is owed any more");
  const PublishResult after = h.Send("after the round");
  Check(after.ops == 0 && !after.apply_owed, "the pin the round made is not sent back: " + std::to_string(after.ops));
}

// 5. A deletion called off owes its round again (the sixth re-check): while the Profile is marked as deleted it is not reported; once it is unmarked the next send says so, and the round
// that reaches it clears it.
void ACalledOffDeleteOwesItsRound() {
  g_scenario = "a deletion called off: delete, unmark, send, the apply round";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  h.SeedOwed({kB});
  h.Delete(kB);
  const PublishResult trashed = h.Send("the delete");
  Check(!trashed.apply_owed, "a Profile marked as deleted is not reported as owed a round");
  Check(!h.Purge().apply_owed && h.Owed() == std::set<std::string>{kB}, "nor by the look that waits on its purge, which keeps the debt in the record");

  // The deletion is called off: the Profile is there at the next start, with no window open yet.
  ModelProfile* b = h.Find(kB);
  b->exists = true;
  b->window = false;
  h.Start();
  Check(h.deleted.empty(), "the Profile comes off the list of deleted ones");
  const PublishResult back = h.Send("the one send after the unmark");
  Check(back.apply_owed && h.Owed() == std::set<std::string>{kB}, "that send says an apply round is owed again, and the record has kept it");
  Check(h.hub.Live(kB), "and the Profile is out of the Trash");
  // The last window is closed: no round is made, and it is still owed.
  h.Find(kA)->window = false;
  const Host::Round blind = h.Apply();
  Check(!blind.ran && h.Owed() == std::set<std::string>{kB} && h.Purge().apply_owed, "no window is open: no round, and the debt stands");
  // The window opens: the round runs and clears it.
  b->window = true;
  h.Find(kA)->window = true;
  const Host::Round round = h.Apply();
  Check(round.ran && round.reached.count(kB), "the window opens: the round runs and reaches the Profile");
  Check(h.Owed().empty() && !h.Purge().apply_owed && !h.Send("a send after the round").apply_owed, "and it clears: nothing is owed, no look says so");
}

// 6. Favorites (the review's fourth finding): a Profile with a Favorite and no other pin. Favorites are per Profile: no move carries them, so they are counted apart, are not "something a move
// left behind", and are no reason to ask where the Spaces go.
void AFavoriteAlone() {
  g_scenario = "a Profile with a Favorite and no other pin";
  CollectedProfile p = Profile(kA, "Personal");
  p.spaces = {{kSpaceA, "Home", ""}};
  CollectedPin favorite = Pin("fav-1", kSpaceA);
  favorite.favorite = true;
  p.pins = {favorite};
  PinCounts counts = CountPins(p.pins);
  Check(counts.pins == 0 && counts.favorites == 1, "the Favorite is counted as a Favorite and not as a pin: " + std::to_string(counts.pins) + " pins, " + std::to_string(counts.favorites) + " Favorites");
  const bool content = SpacesHoldContent(counts.pins, 0, false);
  Check(!content && !OffersSpaceChoice(1, content), "an empty Home and a Favorite: the Spaces are not asked about, 'Move' is not the default");
  // Every Space moved: the Profile holds the empty Home that takes the place of the last Space moved, and the Favorite. Nothing arrived, so the delete is not refused.
  Check(!LeftAfterEveryMove(Content{{"home"}, {}, counts.pin_ids}, std::nullopt), "after every Space moved the delete is not refused for the Favorite that stays");
  ProfileCounts shown;
  shown.spaces = 1;
  shown.pins = counts.pins;
  shown.favorites = counts.favorites;
  shown.passwords = 0;
  const std::u16string sentence = ConfirmationText(shown);
  Check(sentence.find(u"1 Favorite") != std::u16string::npos && sentence.find(u"removed with it") != std::u16string::npos, "the dialog says that the Favorite is removed with the Profile");
  // With a regular pin as well: that one is a pin, the Favorite is not.
  p.pins.push_back(Pin("pin-1", kSpaceA));
  counts = CountPins(p.pins);
  Check(counts.pins == 1 && counts.favorites == 1 && SpacesHoldContent(counts.pins, 0, false), "a regular pin is counted as one and makes the Spaces worth asking about");
  Check(LeftAfterEveryMove(Content{{"home"}, {}, counts.pin_ids}, std::nullopt), "and a regular pin left after every Space moved is something that stayed");
}

// 7. Restoring one purged pin (the review's first finding): the Hub says the pin's id is purged. The host gives that pin a new id of its own; its Profile stays live with everything else in it.
// The old reaction, a new id for the whole Profile with the old one covered as gone, trashes the live Profile on the Hub.
void AOnePurgedPin() {
  for (const bool whole_profile : {false, true}) {
    g_scenario = whole_profile ? "a purged pin restored, the old reaction (the whole Profile gets a new id)" : "a purged pin restored";
    Host h;
    Setup(&h, /*b_has_window=*/true);
    h.Send("the first send");
    const std::string space = Hid(kA, kSpaceA, h), pin1 = Hid(kA, "pin-a1", h), pin2 = Hid(kA, "pin-a2", h), pin3 = Hid(kA, "pin-a3", h), fold = Hid(kA, "fold-a", h), work_pin = Hid(kB, "pin-b1", h);
    h.HubOp("node.trash", pin1);
    h.HubOp("node.purge", pin1);
    ModelProfile* a = h.Find(kA);
    const CollectedPin restored = a->data.pins.front();
    a->data.pins.erase(a->data.pins.begin());
    h.Send("the pin is gone from the browser");
    a->data.pins.insert(a->data.pins.begin(), restored);
    const PublishSnapshot snapshot = h.Snapshot();
    const PublishResult told = h.Send("the pin is back");
    Check(told.purged_ids == std::vector<std::string>{pin1} && told.purged_profiles.empty(), "the Hub names the pin's id as purged, and it is no Profile");
    int made = 0;
    if (!whole_profile) {
      const PurgedReissue re = ReissuePurged(told.purged_profiles, told.purged_ids, ProfilesOfNodes(snapshot), &h.ids, [&made] { return std::string("dddddddd-0000-4000-8000-00000000000") + std::to_string(++made); });
      Check(re.profiles.empty() && re.nodes == 1 && re.unplaced == 0, "the host gives that pin a new id and no Profile one");
    } else {
      // what the host did before: every Profile that had a purged id gets a new id, and the old one is covered as gone
      h.extra_covered.insert(kA);
      a->id = a->data.id = "99999999-9999-4999-8999-999999999999";
    }
    h.Send("after the reissue");
    if (whole_profile) {
      Check(!h.hub.Live(kA) && !h.hub.Live(pin2), "(the old reaction trashes the live Profile and the pins in it: the test sees it)");
      continue;
    }
    Check(h.hub.Live(kA) && h.hub.Live(space) && h.hub.Live(fold) && h.hub.Live(pin2) && h.hub.Live(pin3) && h.hub.Live(work_pin), "the Profile is live on the Hub with the rest of its Space, its folder and its pins, and the other Profile is as it was");
    Check(Hid(kA, "pin-a2", h) == pin2 && Hid(kA, "pin-a3", h) == pin3 && Hid(kA, kSpaceA, h) == space && Hid(kA, "fold-a", h) == fold, "the other ids did not change");
    const std::string fresh = Hid(kA, "pin-a1", h);
    Check(fresh != pin1 && h.hub.Live(fresh) && h.hub.ParentOf(fresh) == space, "the restored pin has a fresh id, is live, and is in its Space: " + fresh);
    const PublishResult again = h.Send("once more");
    Check(again.ops == 0 && again.purged_ids.empty(), "and nothing is left to say");
  }
}

// 8. The Hub ids of a moved Space go with it only when the move is final (the review's fourth finding). A move that is taken back must leave the old Profile's ids as they were: a pin a phone
// made has the phone's id, bound in the ids; moving the binding to the receiving Profile first and taking the move back left the pin in the old Profile under an id of the browser's own,
// a second node on the Hub, and the phone's original in the Trash. The binding that goes with a move is in the journal, so a start that finds the move done completes it.
void AMoveTakenBackKeepsTheHubIds() {
  for (const bool moved_early : {false, true}) {
    g_scenario = moved_early ? "a move taken back, the Hub ids moved before it was final (the old order)" : "a move taken back, the Hub ids move only when it is final";
    Host h;
    Setup(&h, /*b_has_window=*/true);
    h.Send("the first send");
    const std::string phone_pin = "CCCCCCCC-0000-4000-8000-000000000002";
    h.PhonePin(phone_pin, Hid(kA, kSpaceA, h));
    const Host::Round round = h.Apply();
    Check(round.ran && round.made == 1, "the browser makes the phone's pin");
    h.Send("after the round");
    Check(h.hub.Live(phone_pin), "the phone's pin is live under the phone's id");
    const std::string raw = *h.ids.RawId(kA, phone_pin);
    MovedSpace moved;
    moved.from_profile = kA;
    moved.to_profile = kB;
    moved.space_from = moved.space_to = kSpaceA;
    moved.folders = {{"fold-a", "fold-a"}};
    moved.pins = {"pin-a1", "pin-a2", "pin-a3", raw};
    if (moved_early) KeepMovedSpace(moved, &h.ids);
    // The move is taken back: the receiving Profile's copy is gone, the old Profile is as it was.
    Check((h.ids.HubId(kA, raw) == phone_pin) == !moved_early, moved_early ? "(the old order lost the old Profile's binding of the phone's pin: the test sees it)" : "the old Profile still publishes the phone's pin under the phone's id");
    const PublishResult after = h.Send("after the move was taken back");
    if (!moved_early) {
      Check(after.ops == 0 && h.hub.Live(phone_pin) && h.hub.Live(Hid(kA, kSpaceA, h)) && h.hub.Live(Hid(kA, "pin-a1", h)), "nothing is sent and the Space and its pins stay as they were");
    } else {
      Check(h.hub.Live(phone_pin), "(the old order sent the pin again under another id; it can no longer trash the phone's, which is only missing: the first check above is what sees the old order)");
    }
  }
}

// 9. The binding goes in the journal as text, and a start that finds the move done (the old Profile has lost the Space, the receiving one has it, the entry is not cleared) moves it.
void ABindingInTheJournal() {
  g_scenario = "the binding in the journal";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  MovedSpace moved;
  moved.from_profile = kA;
  moved.to_profile = kB;
  moved.space_from = kSpaceA;
  moved.space_to = "aaaaaaaa-0000-4000-8000-0000000000a2";
  moved.folders = {{"fold-a", "fold-b"}};
  moved.pins = {"pin-a1", "pin-a2", "pin-a3"};
  const std::string text = MovedSpaceToJson(moved);
  const std::optional<MovedSpace> read = MovedSpaceFromJson(text);
  Check(read && read->from_profile == kA && read->to_profile == kB && read->space_from == kSpaceA && read->space_to == moved.space_to && read->folders == moved.folders && read->pins == moved.pins && read->hubs.empty(), "the binding round-trips as text");
  MovedSpace with_hubs = moved;
  ResolveMovedHubs(&with_hubs, h.ids);
  const std::optional<MovedSpace> read_hubs = MovedSpaceFromJson(MovedSpaceToJson(with_hubs));
  Check(read_hubs && read_hubs->hubs == with_hubs.hubs && read_hubs->hubs.size() == 5, "and with the Hub ids resolved when the move began");
  Check(!MovedSpaceFromJson("{\"from\":\"a\",\"to\":\"b\",\"space_from\":\"s\",\"space_to\":\"s\",\"folders\":[],\"pins\":[],\"hubs\":[1]}").has_value(), "Hub ids that are not text are not a binding");
  Check(!MovedSpaceFromJson("").has_value() && !MovedSpaceFromJson("{}").has_value() && !MovedSpaceFromJson("[]").has_value() && !MovedSpaceFromJson("{\"from\":1}").has_value(), "text that is not a binding is not one");
  NodeIds from_text;
  Check(read && KeepMovedSpace(*read, &from_text), "a start that finds the move done moves the ids from the journal's text");
  Check(from_text.HubId(kB, "aaaaaaaa-0000-4000-8000-0000000000a2") == Hid(kA, kSpaceA, h) && from_text.HubId(kB, "fold-b") == Hid(kA, "fold-a", h) && from_text.HubId(kB, "pin-a1") == Hid(kA, "pin-a1", h),
        "the Space, its folder and its pin are under the Hub ids they had");
  Check(RepairOf(false, true) == MoveRepair::kComplete && RepairOf(true, true) == MoveRepair::kRollBack, "a move that was done is completed, one that was not is taken back (and then moves nothing)");
  Check(RepairOf(true, true, true) == MoveRepair::kFinish, "a move marked final is finished even with the old Profile still holding the Space (and then moves the ids)");
}

// 9b. The ids moved and could not be saved: the old Profile has lost nothing yet, the ids are given back and the move is taken back (crescent/space_menu.cc). Everything, a phone's pin too, is
// published under the ids it had.
void AMoveWhoseHubIdsAreGivenBack() {
  g_scenario = "a move whose Hub ids are given back";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  const std::string phone_pin = "CCCCCCCC-0000-4000-8000-000000000003";
  h.PhonePin(phone_pin, Hid(kA, kSpaceA, h));
  const Host::Round round = h.Apply();
  Check(round.ran && round.made == 1, "the browser makes the phone's pin");
  h.Send("after the round");
  const std::string raw = *h.ids.RawId(kA, phone_pin);
  MovedSpace moved;
  moved.from_profile = kA;
  moved.to_profile = kB;
  moved.space_from = kSpaceA;
  moved.space_to = "aaaaaaaa-0000-4000-8000-0000000000a2";
  moved.folders = {{"fold-a", "fold-b"}};
  moved.pins = {"pin-a1", "pin-a2", "pin-a3", raw};
  ResolveMovedHubs(&moved, h.ids);
  const std::string space_hub = Hid(kA, kSpaceA, h), folder_hub = Hid(kA, "fold-a", h), pin_hub = Hid(kA, "pin-a1", h);
  Check(KeepMovedSpace(moved, &h.ids) && h.ids.HubId(kB, raw) == phone_pin, "the ids go to the receiving Profile");
  const MovedSpace back = ReversedMove(moved);
  Check(KeepMovedSpace(back, &h.ids) && MovedSpaceHolds(back, h.ids), "and come back");
  Check(h.ids.HubId(kA, kSpaceA) == space_hub && h.ids.HubId(kA, "fold-a") == folder_hub && h.ids.HubId(kA, "pin-a1") == pin_hub && h.ids.HubId(kA, raw) == phone_pin, "the old Profile has the ids it had");
  const PublishResult after = h.Send("after the ids were given back");
  Check(after.ops == 0 && h.hub.Live(phone_pin) && h.hub.Live(space_hub) && h.hub.Live(pin_hub), "nothing is sent and the Space and its pins stay as they were");
}

// 10. A deletion nobody told the host of (the review's sixth and seventh findings). Chromium records a deletion in Local State and finishes it at the next start, a crash can come between that and
// the host's own list, and a deletion can be Chromium's own (a policy that forbids the signed-in account) and never pass through Crescent's dialog. The text of the Profile (its pages' addresses
// and titles) must not stay in the record: the host takes the Profile from Chromium's list and the folders it has read, and forgets it.
void ADeletionNobodyToldTheHostOf() {
  g_scenario = "a deletion the host was not told of";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  const std::map<std::string, std::string> known = {{kA, "Default"}, {kB, "Profile 2"}};
  Check(h.record.find("example.com/pin-b1") != std::string::npos, "the record holds the address of Work's pin");
  // Chromium's deletion survived a crash: the Profile is gone from the browser, the host's list never got it.
  h.Find(kB)->exists = false;
  Check(h.deleted.empty(), "the host's list does not know of it");
  Check(h.record.find("example.com/pin-b1") != std::string::npos, "(without a list entry nothing forgets it: the address stays in the record, as the review found)");
  // The start reads Chromium's list as a second source.
  const DeletedList found = UnlistedNukedProfiles({"Profile 2"}, known, h.deleted);
  Check(found.size() == 1 && found[0].id == kB && found[0].folder == "Profile 2", "the start finds the Profile in Chromium's list by its folder");
  Check(UnlistedNukedProfiles({"Profile 2"}, known, found).empty(), "one already on the host's list is not found again");
  Check(UnlistedNukedProfiles({"Profile 9"}, known, {}).empty() && UnlistedNukedProfiles({"../Default"}, known, {}).empty() && UnlistedNukedProfiles({}, known, {}).empty(), "a folder the host never read, one that is not a plain name, and an empty list find none");
  // A joined computer that becomes the Hub with a deletion it has not let go of yet: its own copy went, and no more. The new Hub must not know the folder, by either way of finding one gone.
  const std::vector<std::pair<std::string, std::string>> links = {{"Default", kA}, {"Profile 2", kB}};
  const KnownProfiles staged = KnownFromLinks(links, /*gone=*/{"Profile 2"});
  Check(staged.folders.size() == 1 && staged.folders.at(kA) == "Default" && staged.present == std::set<std::string>({kA}), "the new Hub knows the Profiles that are still here, and no other");
  Check(UnlistedNukedProfiles({"Profile 2"}, staged.folders, {}).empty(), "so Chromium's list of deleted folders does not make it the Hub's deletion");
  Check(DeletedByAbsence(RecordProfileIds(h.record), staged.folders, staged.present, {}, [](const std::string& folder) { return folder == "Profile 2"; }).empty(),
        "nor does its absence, though the record still names it");
  Check(KnownFromLinks(links, {}).folders == known && KnownFromLinks(links, {}).present == std::set<std::string>({kA, kB}), "every linked Profile that is here is known, and seen present");
  for (const DeletedProfile& p : found) AddDeleted(&h.deleted, p);
  const crescent::sync::ForgetResult forgot = crescent::sync::ForgetDeletedProfile(h.record, kB, h.Snapshot());
  Check(forgot.error.empty() && forgot.changed && forgot.record.find("example.com/pin-b1") == std::string::npos && forgot.record.find("example.com/pin-a1") != std::string::npos, "forgotten: no address of the deleted Profile is left in the record, the other Profile's are");
  h.record = forgot.record;
  h.Send("the send that trashes it");
  Check(!h.hub.Live(kB) && h.hub.Live(Hid(kA, "pin-a1", h)), "the Hub has it in the Trash and the other Profile live");
}

// Which Profile a deletion is (review 2, point 1): only the id read from that Profile itself (the loaded preference, its Preferences file, its id file) names it. The folder's history never does, not even
// when it knows only one id: a folder is reused by other Profiles.
void WhichProfileADeletionIs() {
  g_scenario = "which Profile a deletion is";
  Check(VerifiedProfileId(kA, kA, kA) == kA && VerifiedProfileId(kA, "", "") == kA, "the loaded Profile's id");
  Check(VerifiedProfileId("", kB, "") == kB && VerifiedProfileId("", "", kB) == kB && VerifiedProfileId("", kB, kB) == kB, "else the id in its Preferences file or its id file");
  Check(VerifiedProfileId(kA, kB, "").empty() && VerifiedProfileId("", kA, kB).empty() && VerifiedProfileId(kA, "", kB).empty(), "two sources that say different ids name nothing for certain");
  Check(VerifiedProfileId("", "", "").empty() && VerifiedProfileId("not-an-id", "also-not", "").empty(), "none valid: a Profile phone sync never read, of which nothing was sent");
}

// 11. A move's Hub ids replayed after a crash (the review's second round, finding 2). The reviewer applied the same journal twice and the destination's id changed from the phone's to the old Space's
// raw id: the first transfer takes the old Profile's binding away, so the second looked it up again and found a fallback. And the journal was cleared without the ids file being checked.
void AMoveReplayedAfterACrash() {
  g_scenario = "a move's Hub ids replayed";
  const std::string raw = "cccccccc-0000-4000-8000-0000000000aa";
  NodeIds ids;
  ids.Keep(kA, raw, "PHONE-SPACE-ID");  // a Space a phone made in Personal: bound to the phone's id
  const std::string hub = ids.HubId(kA, raw);
  Check(hub == "PHONE-SPACE-ID", "the Space has the phone's id");
  MovedSpace moved;
  moved.from_profile = kA;
  moved.to_profile = kB;
  moved.space_from = moved.space_to = raw;
  // applied twice (the reviewer's replay)
  NodeIds twice = ids;
  Check(KeepMovedSpace(moved, &twice) && twice.HubId(kB, raw) == hub, "the first transfer gives the destination the phone's id");
  const std::string fallback = twice.HubId(kA, raw);
  Check(fallback != hub, "(the old Profile's binding went with it: what it has now is a fallback)");
  KeepMovedSpace(moved, &twice);
  Check(twice.HubId(kB, raw) == hub, "applied again, the destination still has the phone's id, never the fallback");
  Check(!KeepMovedSpace(moved, &twice), "and nothing is bound the second time");
  // A crash at every point of the final steps: the ids file written, read back, then the entry cleared. A start that finds the entry applies it again.
  struct Disk {
    std::string ids_text;
    bool journal = true;
  };
  const auto start_repair = [&](Disk disk) {
    if (disk.journal) {
      NodeIds repaired = NodeIds::Parse(disk.ids_text);
      KeepMovedSpace(moved, &repaired);
      disk.ids_text = repaired.Serialize();
      disk.journal = false;
    }
    return disk;
  };
  NodeIds applied = ids;
  KeepMovedSpace(moved, &applied);
  const Disk before_write{ids.Serialize(), true}, written{applied.Serialize(), true}, cleared{applied.Serialize(), false};
  for (const Disk& crash : {before_write, written, cleared}) {
    const Disk after = start_repair(crash);
    const NodeIds final_ids = NodeIds::Parse(after.ids_text);
    Check(final_ids.HubId(kB, raw) == hub && !after.journal, "a crash at any point of the transfer: the start leaves the destination with the phone's id and no entry");
    Check(NodeIds::Parse(start_repair({after.ids_text, true}).ids_text).HubId(kB, raw) == hub, "and a start that repeats it changes nothing");
  }
  // The entry is cleared only when the ids file, read back, holds the move.
  Check(!MovedSpaceHolds(moved, NodeIds::Parse(before_write.ids_text)) && MovedSpaceHolds(moved, NodeIds::Parse(written.ids_text)), "the file before the write does not hold the move; the file after it does");
  // The order before this (the entry cleared without the ids file read back, and the write lost): the binding is gone for good.
  const Disk old_order = start_repair({before_write.ids_text, /*journal=*/false});
  Check(NodeIds::Parse(old_order.ids_text).HubId(kB, raw) != hub, "(the entry cleared before the ids landed leaves the destination without the phone's id: the test sees it)");
}

// 12. What is published and what is read (the review's second round, findings 5 and 7). A temporary Profile is never published, and a send that could only cover a Profile that is gone read nothing.
void WhatIsPublishedAndRead() {
  g_scenario = "what is published and what is read";
  Check(ProfileMayBePublished(true, false, false, false) && !ProfileMayBePublished(false, false, false, false) && !ProfileMayBePublished(true, true, false, false) &&
            !ProfileMayBePublished(true, false, true, false) && !ProfileMayBePublished(true, false, false, true),
        "a regular Profile that is not restoring, marked for deletion or temporary is published; no other");
  {
    Host h;
    Setup(&h, /*b_has_window=*/true);
    h.Find(kB)->ephemeral = true;
    h.Send("the first send");
    Check(h.hub.Live(Hid(kA, "pin-a1", h)) && !h.hub.Has(kB) && !h.hub.Has(Hid(kB, kSpaceB, h)) && !h.hub.Has(Hid(kB, "pin-b1", h)), "a temporary Profile's Spaces and pins never reach the Hub (nor the record)");
    Check(h.record.find("example.com/pin-b1") == std::string::npos, "nor the record: nothing of it is left to scrub if its folder is nuked after a crash");
  }
  {
    // one Profile deleted earlier is still known, and every normal window is closed
    Host h;
    Setup(&h, /*b_has_window=*/true);
    h.Send("the first send");
    h.Delete(kB);
    h.Send("the delete");
    h.Find(kA)->window = false;
    Check(!SomethingWasRead(h.Looked()), "no Profile is read when every window is closed");
    Check(!h.Snapshot().covered.empty(), "though the snapshot as a send takes it covers the deleted Profile with nothing in it");
    Check(SomethingWasRead(h.Snapshot()) && !SomethingWasRead(h.Looked()), "so the rule is asked of what was read, not of what was added (a step before a delete that could only trash a gone Profile is not a send of the browser's state)");
    h.Find(kA)->window = true;
    Check(SomethingWasRead(h.Looked()), "a window open: something is read");
  }
}

// 13. A Profile the record knows whose folder is gone (the review's second round, finding 4c), through the real core: found at the start whatever order Chromium and the host recorded the
// deletion in (a policy, a picker, a temporary Profile's cleanup), and its text scrubbed.
void AProfileTheRecordKnowsWhoseFolderIsGone() {
  g_scenario = "a Profile the record knows whose folder is gone";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  const std::map<std::string, std::string> known = {{kA, "Default"}, {kB, "Profile 2"}};
  const std::set<std::string> in_record = RecordProfileIds(h.record);
  Check(in_record == std::set<std::string>({kA, kB}), "the record knows both Profiles");
  h.Find(kB)->exists = false;  // deleted without a word to the host: not on the list, nothing recorded
  const DeletedList lost = DeletedByAbsence(in_record, known, /*seen_present=*/{kA, kB}, h.deleted, [](const std::string& folder) { return folder == "Profile 2"; });
  Check(lost.size() == 1 && lost[0].id == kB, "found by the absence of its folder");
  for (const DeletedProfile& p : lost) AddDeleted(&h.deleted, p);
  const crescent::sync::ForgetResult forgot = crescent::sync::ForgetDeletedProfile(h.record, kB, h.Snapshot());
  Check(forgot.error.empty() && forgot.record.find("example.com/pin-b1") == std::string::npos && forgot.record.find("example.com/pin-a1") != std::string::npos, "forgotten: none of its text is left in the record");
  h.record = forgot.record;
  Check(RecordProfileIds(h.record) == std::set<std::string>({kA}), "and the record no longer counts it among the Profiles it knows");
  Check(MayStartDelete(true, true) == StartDelete::kYes && MayStartDelete(false, true) == StartDelete::kListNotSaved && MayStartDelete(true, false) == StartDelete::kSomethingArrived && MayStartDelete(false, false) == StartDelete::kListNotSaved,
        "the delete starts only when its list entry was saved and nothing arrived since");
}


// 14. A Space moved A, then B, then A again (the third review's fifth finding). The Hub id a desktop-made Space has is the one the browser would make, so coming back to the Profile it was
// made in the binding of the Profile it left had to be let go, and the old code reported a successful read-back while the Hub id still resolved in B and failed in A: a phone's snooze on a
// returned pin found no copy. The journal now carries the Hub ids resolved once, when the move began, so the transfer is an assignment and a replay changes nothing.
void AMoveThereAndBack() {
  g_scenario = "a Space moved A, B, A";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  const std::string space_hub = Hid(kA, kSpaceA, h), pin_hub = Hid(kA, "pin-a1", h), folder_hub = Hid(kA, "fold-a", h);
  const auto make = [](const std::string& from, const std::string& to) {
    MovedSpace moved;
    moved.from_profile = from;
    moved.to_profile = to;
    moved.space_from = moved.space_to = kSpaceA;
    moved.folders = {{"fold-a", "fold-a"}};
    moved.pins = {"pin-a1", "pin-a2", "pin-a3"};
    return moved;
  };
  // The model browser moves the Space, its folder and its pins from one Profile to the other (B's own Space and pin stay; a Profile with no Space is listed with the Home made up for it).
  const auto move_model = [&h](const std::string& from, const std::string& to) {
    ModelProfile* source = h.Find(from);
    ModelProfile* target = h.Find(to);
    for (const CollectedSpace& space : source->data.spaces) {
      if (space.id == kSpaceA) target->data.spaces.push_back(space);
    }
    for (const CollectedFolder& folder : source->data.folders) {
      if (folder.space == kSpaceA) target->data.folders.push_back(folder);
    }
    for (const CollectedPin& pin : source->data.pins) {
      if (pin.space == kSpaceA) target->data.pins.push_back(pin);
    }
    std::erase_if(source->data.spaces, [](const CollectedSpace& space) { return space.id == kSpaceA; });
    std::erase_if(source->data.folders, [](const CollectedFolder& folder) { return folder.space == kSpaceA; });
    std::erase_if(source->data.pins, [](const CollectedPin& pin) { return pin.space == kSpaceA; });
  };

  // A to B.
  MovedSpace ab = make(kA, kB);
  ResolveMovedHubs(&ab, h.ids);
  Check(ab.hubs.size() == 5 && ab.hubs.at(kSpaceA) == space_hub && ab.hubs.at("pin-a1") == pin_hub && ab.hubs.at("fold-a") == folder_hub, "the Hub ids the Space, its folder and its pins have in A are resolved when the move begins");
  Check(KeepMovedSpace(ab, &h.ids), "the transfer to B binds the Hub ids");
  Check(h.ids.RawId(kB, space_hub) == std::optional<std::string>(kSpaceA) && !h.ids.RawId(kA, space_hub), "the Space's Hub id now names the node in B and none in A");
  {
    // The forward transfer applied again after it was done (a crash between the ids file and the entry's clearing): nothing changes, and the ids are not kept again.
    const uint64_t revision_after = h.ids.revision();
    const std::string text_after = h.ids.Serialize();
    Check(!KeepMovedSpace(ab, &h.ids) && h.ids.revision() == revision_after && h.ids.Serialize() == text_after, "the transfer to B applied again after it was done changes nothing, and the ids are not kept again");
  }
  move_model(kA, kB);
  h.Send("the move to B");
  Check(h.hub.Live(space_hub) && h.hub.ParentOf(space_hub) == kB && h.hub.Live(pin_hub), "on the Hub it is the same Space, under B");
  // B to A.
  MovedSpace ba = make(kB, kA);
  ResolveMovedHubs(&ba, h.ids);
  Check(ba.hubs.at(kSpaceA) == space_hub && ba.hubs.at("pin-a1") == pin_hub && ba.hubs.at("fold-a") == folder_hub, "coming back it has the Hub ids it had in B: the same ones");
  Check(KeepMovedSpace(ba, &h.ids), "the transfer back reports that it changed the ids");
  Check(h.ids.RawId(kA, space_hub) == std::optional<std::string>(kSpaceA), "the Space's Hub id resolves in A again");
  Check(!h.ids.RawId(kB, space_hub) && !h.ids.RawId(kB, pin_hub) && !h.ids.IsBound(kB, kSpaceA), "and in B no longer: the binding B had is let go");
  Check(h.ids.HubId(kA, kSpaceA) == space_hub && h.ids.HubId(kA, "pin-a1") == pin_hub && h.ids.HubId(kA, "fold-a") == folder_hub && h.ids.size() == 0, "the ids are as they were before the first move: nothing is left bound");
  Check(MovedSpaceHolds(ba, h.ids), "the ids file, read back, holds the move");
  // A replay of the return (a crash after the ids landed and before the entry was cleared), also as the journal's text: nothing changes, the Hub id is not made over.
  const std::string before = h.ids.Serialize();
  const uint64_t revision = h.ids.revision();
  const std::optional<MovedSpace> from_text = MovedSpaceFromJson(MovedSpaceToJson(ba));
  Check(from_text && from_text->hubs == ba.hubs, "the Hub ids go through the journal's text");
  Check(from_text && !KeepMovedSpace(*from_text, &h.ids) && h.ids.Serialize() == before && h.ids.revision() == revision && h.ids.RawId(kA, space_hub) == std::optional<std::string>(kSpaceA), "applied again after it was done, the return changes nothing");
  // The Space is back in A's registry, not B's.
  move_model(kB, kA);
  h.Send("the move back to A");
  Check(h.hub.Live(space_hub) && h.hub.ParentOf(space_hub) == kA && h.hub.Live(pin_hub) && h.hub.Live(folder_hub), "on the Hub it is the same Space, under A again, with its pins");
  // A phone snoozes a pin of the returned Space: the browser finds its copy.
  const std::string content = "{\"url\":\"https://example.com/pin-a1\",\"title\":\"pin-a1\",\"snooze\":1900000000000}";
  h.hub.hub->CallText("command", "{\"command\":{\"actor\":{\"type\":\"user\",\"name\":\"phone\"},\"ops\":[{\"op\":\"node.setContent\",\"id\":\"" + pin_hub + "\",\"content\":" + content + "}]}}");
  const crescent::sync::ApplyPlan plan = crescent::sync::PlanApply(h.Looked(), crescent::sync::Published::Parse(h.record), h.hub.Nodes());
  const crescent::sync::ApplyAction* snooze = nullptr;
  for (const crescent::sync::ApplyAction& action : plan.actions) {
    if (action.kind == crescent::sync::ApplyAction::Kind::kSetContent && action.id == pin_hub) snooze = &action;
  }
  Check(snooze && snooze->profile == kA && snooze->snooze_changed, "the phone's snooze is an action on the pin in A");
  Check(snooze && h.ids.RawId(snooze->profile, snooze->id) == std::optional<std::string>("pin-a1"), "and the browser finds the pin's copy by the Hub id (the code before the fix found none)");
  // What the first version did: the same walk, the old transfer (no resolved ids): the Hub id still names the node in B, and none in A.
  NodeIds broken;
  broken.Keep(kB, kSpaceA, space_hub);  // (the transfer to B)
  broken.Keep(kA, kSpaceA, broken.HubId(kB, kSpaceA));
  Check(broken.RawId(kA, space_hub) == std::optional<std::string>(kSpaceA) && !broken.RawId(kB, space_hub), "(the transfer without a resolved id also releases B's binding now, with the fix in Keep)");
}

// 15. A Profile an older build already dropped is left alone (the third review's first finding; the owner's decision "Profiles deleted before shipping: leave them"). The record of the build
// before this one has such a Profile dropped (and in the Hub's Trash) with no mark; the scan for Profiles whose folder is gone must not pick it, or it is marked and purged.
void AProfileAnOlderBuildDropped() {
  g_scenario = "a Profile an older build already dropped";
  const std::map<std::string, std::string> known = {{kA, "Default"}, {kB, "Profile 2"}};
  const auto all_gone = [](const std::string&) { return true; };
  // The reviewer's record: a v1 record, no mark, the Profile dropped.
  const std::string legacy = std::string("{\"v\":1,\"g\":1,\"nodes\":[{\"id\":\"") + kB + "\",\"t\":\"profile\",\"p\":\"root\",\"o\":\"a\",\"x\":1,\"m\":\"{}\"}]}";
  Check(crescent::sync::Published::Readable(legacy) && crescent::sync::Published::Parse(legacy).entries.count(kB) == 1 && crescent::sync::Published::Parse(legacy).entries.at(kB).gone_at == 1, "(the old record is readable and shows the Profile dropped)");
  Check(RecordProfileIds(legacy).empty(), "a Profile the record shows dropped is not one the scan looks at");
  Check(DeletedByAbsence(RecordProfileIds(legacy), known, {kA, kB}, {}, all_gone).empty(), "so it is not put on the list, not forgotten and not marked for the purge: it stays in the Hub's Trash");
  // The same through the real send: a Profile the browser stopped listing (no mark) is dropped in the record, and stays out of the scan.
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  Check(RecordProfileIds(h.record) == std::set<std::string>({kA, kB}), "both Profiles are live in the record");
  h.Find(kB)->exists = false;
  h.extra_covered.insert(kB);  // (what an older build did for a Profile the browser had lost: the send speaks for it, and drops it)
  h.Send("the send after an older build lost the Profile");
  Check(crescent::sync::Published::Parse(h.record).entries.at(kB).gone_at != 0 && !crescent::sync::Published::Parse(h.record).entries.at(kB).deleted_profile, "the record shows it dropped, with no mark");
  Check(RecordProfileIds(h.record) == std::set<std::string>({kA}), "a live Profile is in the scan, a dropped one is not");
  Check(DeletedByAbsence(RecordProfileIds(h.record), known, {kA, kB}, {}, all_gone).size() == 1 && DeletedByAbsence(RecordProfileIds(h.record), known, {kA, kB}, {}, all_gone)[0].id == kA, "(and a live one whose folder is gone still is found)");
  // A Profile in the Trash by its parent alone (a record where the entry's parent is the Trash) is not live either.
  crescent::sync::Published trashed = crescent::sync::Published::Parse(h.record);
  trashed.entries[kA].gone_at = 0;
  trashed.entries[kA].parent = "trash";
  Check(RecordProfileIds(trashed.Serialize()).empty(), "nor is one whose entry sits in the Trash");
  // A record that already marks the Profile deleted is not scanned again either.
  crescent::sync::Published marked = crescent::sync::Published::Parse(h.record);
  marked.entries[kA].deleted_profile = true;
  Check(RecordProfileIds(marked.Serialize()).empty(), "a Profile already marked as deleted is not scanned again");
}

// 16. A Profile deleted before this build shipped (the fourth review's first finding; the owner's decision: leave them). Publish on the old build (the record shows the Profile live), phone sync off,
// delete the Profile, upgrade: at the first start the folder is gone, the record says live, and the old scan listed it and had it forgotten, which makes it purge-eligible. Only a Profile the host has
// seen present under this build may be taken: this one was already gone when the build first ran.
void ADeletionBeforeThisBuildShipped() {
  g_scenario = "a Profile deleted before this build shipped";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the old build's last send");
  const std::map<std::string, std::string> known = {{kA, "Default"}, {kB, "Profile 2"}};
  Check(RecordProfileIds(h.record) == std::set<std::string>({kA, kB}), "the record says both Profiles are live");
  // The upgrade: profiles.json is the old build's (no "present"); Work's folder was deleted by hand while the old build ran with phone sync off.
  const KnownProfiles old_file = ParseKnownProfiles("{\"profiles\":{\"" + std::string(kA) + "\":\"Default\",\"" + kB + "\":\"Profile 2\"}}");
  std::set<std::string> present = old_file.present;
  NoteProfilesPresent(&present, old_file.folders, [](const std::string& folder) { return folder == "Default"; });
  const auto gone = [](const std::string& folder) { return folder == "Profile 2"; };
  Check(DeletedByAbsence(RecordProfileIds(h.record), known, present, h.deleted, gone).empty(), "the first start under this build lists nothing: Work was already gone");
  Check(h.record.find("example.com/pin-b1") != std::string::npos && !crescent::sync::Published::Parse(h.record).entries.at(kB).deleted_profile, "and nothing of Work was forgotten or marked for the purge: it stays as the old build left it");
  // The same Profile seen present under this build, then deleted by hand: found at the next start, forgotten, scrubbed.
  std::set<std::string> seen;
  NoteProfilesPresent(&seen, known, [](const std::string&) { return true; });
  const DeletedList lost = DeletedByAbsence(RecordProfileIds(h.record), known, seen, h.deleted, gone);
  Check(lost.size() == 1 && lost[0].id == kB, "a Profile seen present under this build and gone at a later start is found");
  for (const DeletedProfile& p : lost) AddDeleted(&h.deleted, p);
  h.Find(kB)->exists = false;
  const crescent::sync::ForgetResult forgot = crescent::sync::ForgetDeletedProfile(h.record, kB, h.Snapshot());
  Check(forgot.error.empty() && forgot.record.find("example.com/pin-b1") == std::string::npos, "and its text is scrubbed");
}

}  // namespace

// A folder kept apart on a promoted Mac is named "Profile N" like the folder of a Profile the Hub deleted, and may hold the deleted id: it is not that Profile coming back.
void AKeptApartFolderOfTheSameName() {
  g_scenario = "a kept-apart folder with the name of a deleted Profile's folder";
  Host h;
  Setup(&h, /*b_has_window=*/true);
  h.Send("the first send");
  h.Delete(kB);
  h.Send("the delete");
  Check(h.deleted.size() == 1 && h.deleted[0].folder == "Profile 2", "Work is on the list of deleted Profiles");
  // This Mac's own folder "Profile 2" exists and holds Work's id, but the Hub's profiles.json knows Work only as another folder: not Work.
  h.Find(kB)->exists = true;
  const std::map<std::string, std::string> unlinked = {{kA, "Default"}, {kB, "Profile 7"}};
  h.Start(&unlinked);
  Check(h.deleted.size() == 1, "an unlinked folder of the same name does not take the deletion off the list");
  Check(crescent::sync::Published::Parse(h.record).entries.at(kB).deleted_profile, "and the record still marks Work as deleted: it is not unmarked");
  const std::map<std::string, std::string> none = {{kA, "Default"}};
  h.Start(&none);
  Check(h.deleted.size() == 1, "a Hub list that does not name Work at all is the same");
  // The Hub's own folder (a deletion that did not complete) is linked: the deletion comes off the list.
  const std::map<std::string, std::string> linked = {{kA, "Default"}, {kB, "Profile 2"}};
  h.Start(&linked);
  Check(h.deleted.empty(), "a folder the Hub's list links to Work is Work: its deletion did not happen, and it comes off the list");
}

// 8. Delete Space on a Profile's last Space (space_menu.cc DeleteLastSpace): the window moves to another Profile's Space, so the old Profile has NO window when the next look is taken, and its registry is empty. What the Hub
// holds of the deleted Space must still go to the Trash (the finding: the snapshot listed the Profile and did not cover it, so the publisher kept the old Space and its pins live beside the made-up Home). The person's
// deletion marks the Profile `emptied` (EmptiedOnPurpose, kProfileSpacesRemovedPref): its Spaces and what is in them go, and nothing else of the Profile is spoken for. A Favorite belongs to the Profile, not to the Space, so it
// stays live on the Hub (Astra's blocker 1: covering the whole emptied Profile read every Favorite as deleted and sent it to the Trash). A Profile that is empty for any other reason is not marked, and what the Hub holds of it is
// not touched. Then the Profile is opened again (the window gets a Home with a fresh id: FirstSpaceGuard, which clears the flag) and the Hub converges: the new Home, not the old Space, the Favorite, no second Home.
void AProfilesLastSpaceDeletedWithNoWindowLeft() {
  // The third pass: before the Space is deleted a phone moves one of its pins into the Profile's Favorites and another into the other Profile's Space (the record still has them in the Space): the Hub's CURRENT place
  // decides, so neither is trashed with the Space.
  for (const int variant : {0, 1, 2}) {
    const bool on_purpose = variant >= 1, phone_moved = variant == 2;
    g_scenario = phone_moved ? "a phone moved pins out of a Space whose Profile's last Space is then deleted" : on_purpose ? "a Profile's last Space deleted, no window of it left" : "a Profile that is empty and was not emptied by the person";
    Host h;
    Setup(&h, /*b_has_window=*/true);
    CollectedPin favorite = Pin("fav-a1", kSpaceA);
    favorite.favorite = true;
    h.Find(kA)->data.pins.push_back(favorite);
    h.Send("the first send");
    const std::string space = Hid(kA, kSpaceA, h), pin = Hid(kA, "pin-a1", h), folder = Hid(kA, "fold-a", h), fav = Hid(kA, "fav-a1", h);
    Check(h.hub.Live(space) && h.hub.Live(pin) && h.hub.Live(folder), "A's Space, pin and folder are on the Hub");
    Check(h.hub.Live(fav) && h.hub.ParentOf(fav) == std::string("fav:") + kA, "and A's Favorite is in its Favorites");
    if (phone_moved) {
      h.PhoneMove(pin, std::string("fav:") + kA);
      h.PhoneMove(Hid(kA, "pin-a2", h), Hid(kB, kSpaceB, h));
    }
    // The deletion: A's registry is empty, A's window went to B's Space (no window of A), and B's window is the only one. The Favorite is still the Profile's.
    ModelProfile* a = h.Find(kA);
    a->data.spaces.clear();
    a->data.folders.clear();
    a->data.pins = {favorite};
    a->data.emptied_on_purpose = on_purpose;
    a->data.removed_space = on_purpose ? kSpaceA : std::string();  // (kProfileTrashedSpacePref: kept when the Profile is opened again)
    a->window = false;
    Check(on_purpose == EmptiedOnPurpose(a->data), "only a deletion by the person marks the Profile");
    h.Send("the send after the window closed");
    Check(h.hub.Live(fav) && h.hub.ParentOf(fav) == std::string("fav:") + kA, "the Favorite is still live in the Profile's Favorites");
    if (on_purpose) {
      Check(!h.hub.Live(space) && !h.hub.Live(folder) && (phone_moved || !h.hub.Live(pin)), "the Space, its pin and its folder are in the Trash");
      if (phone_moved) {
        Check(h.hub.Live(pin) && h.hub.ParentOf(pin) == std::string("fav:") + kA, "the pin the phone promoted is a live Favorite: not trashed with the Space it was recorded in");
        Check(h.hub.Live(Hid(kA, "pin-a2", h)) && h.hub.ParentOf(Hid(kA, "pin-a2", h)) == Hid(kB, kSpaceB, h), "and the one it moved into the other Profile's Space is still there");
        Check(h.hub.Live(Hid(kA, "pin-a3", h)) == false, "(the pin that stayed in the folder of the removed Space went with it)");
      }
      Check(h.hub.Live(kA) && !h.hub.Live(MadeUpHomeId(kA)), "the Profile stays on the Hub with no Space, and no Home made up for it (another computer would make it a Space)");
      Check(h.hub.Live(Hid(kB, kSpaceB, h)) && h.hub.Live(Hid(kB, "pin-b1", h)), "and B is as it was");
    } else {
      Check(h.hub.Live(space) && h.hub.Live(pin) && h.hub.Live(folder), "(a Profile that is listed and not covered keeps what the Hub holds: nothing is trashed)");
    }
    // A later look changes nothing (the deletion is not sent twice).
    const PublishResult again = h.Send("the next look");
    Check(again.ops == 0 || !on_purpose, "the next look has nothing more to send");
    Check(h.hub.Live(fav), "and the Favorite is still there");
    if (!on_purpose) continue;
    // The Profile is opened again: a window of it makes the Home (a fresh id), the flag is cleared, the Favorite is read with the window.
    const std::string new_home = "cccccccc-0000-4000-8000-000000000009";
    a->window = true;
    a->data.emptied_on_purpose = false;
    a->data.spaces = {{new_home, "Home", ""}};
    a->data.pins = {favorite};
    h.Send("the Profile is opened again");
    size_t live_spaces = 0;
    for (const auto& [id, node] : h.hub.Nodes()) live_spaces += node.type == "space" && node.parent == kA ? 1 : 0;
    Check(h.hub.Live(Hid(kA, new_home, h)) && !h.hub.Live(space) && (phone_moved || !h.hub.Live(pin)) && !h.hub.Live(folder), "the Hub has the new Home, and not the old Space with its pin and folder");
    if (phone_moved) Check(h.hub.Live(pin) && h.hub.Live(Hid(kA, "pin-a2", h)), "the pins the phone moved out are still live");
    Check(h.hub.Live(fav) && h.hub.ParentOf(fav) == std::string("fav:") + kA, "the Favorite is intact");
    Check(!h.hub.Live(MadeUpHomeId(kA)) && live_spaces == 1, "no second Home: the made-up one is gone, the Profile has one Space");
    Check(h.hub.Live(Hid(kB, kSpaceB, h)) && h.hub.Live(Hid(kB, "pin-b1", h)), "B is as it was");
    Check(h.Send("the look after").ops == 0, "and the next look has nothing to send");
  }
}

// 8b. The same deletion while a window of the Profile is still open (a Profile with a window is COVERED: its absent pages read as deleted, and nothing else checks where the Hub has them), and a Profile opened again before the
// deletion was sent. The removed Space is named (CollectedProfile::removed_space, kept after the Profile has a Space again), and what a phone moved out of it is never trashed: a pin promoted to the Favorites stays a live
// Favorite. Opened again, the Profile has exactly its new Home.
void AProfilesLastSpaceDeletedWhileItsWindowIsOpen() {
  for (const bool reopened_before_the_send : {false, true}) {
    g_scenario = reopened_before_the_send ? "a Profile's last Space deleted and the Profile opened again before the deletion was sent" : "a Profile's last Space deleted while a window of it is open";
    Host h;
    Setup(&h, /*b_has_window=*/true);
    CollectedPin favorite = Pin("fav-a1", kSpaceA);
    favorite.favorite = true;
    h.Find(kA)->data.pins.push_back(favorite);
    h.Send("the first send");
    const std::string space = Hid(kA, kSpaceA, h), pin = Hid(kA, "pin-a1", h), folder = Hid(kA, "fold-a", h), fav = Hid(kA, "fav-a1", h);
    h.PhoneMove(pin, std::string("fav:") + kA);
    ModelProfile* a = h.Find(kA);
    const std::string new_home = "cccccccc-0000-4000-8000-000000000009";
    a->data.folders.clear();
    a->data.pins = {favorite};
    a->data.emptied_on_purpose = true;
    a->data.removed_space = kSpaceA;
    a->data.removed_pins = {"pin-a1", "pin-a2", "pin-a3"};  // (ForgetRetainedPins: the pins that went with the Space are noted, as the host's Delete Space does)
    a->window = true;
    if (reopened_before_the_send) {
      a->data.emptied_on_purpose = false;  // FirstSpaceGuard made the Home and cleared this; the removed Space stays named
      a->data.spaces = {{new_home, "Home", ""}};
    } else {
      a->data.spaces.clear();
      h.Send("the send with the window open");
      Check(!h.hub.Live(space) && !h.hub.Live(folder) && !h.hub.Live(Hid(kA, "pin-a3", h)), "the Space, its folder and the pin in it are in the Trash");
      Check(h.hub.Live(pin) && h.hub.ParentOf(pin) == std::string("fav:") + kA, "the pin the phone promoted is a live Favorite, not trashed with the Space");
      a->data.spaces = {{new_home, "Home", ""}};
    }
    h.Send("the Profile with its new Home");
    size_t live_spaces = 0;
    for (const auto& [id, node] : h.hub.Nodes()) live_spaces += node.type == "space" && node.parent == kA ? 1 : 0;
    Check(!h.hub.Live(space) && !h.hub.Live(folder) && !h.hub.Live(Hid(kA, "pin-a2", h)) && !h.hub.Live(Hid(kA, "pin-a3", h)), "the old Space, its folder and its pages are in the Trash");
    Check(h.hub.Live(pin) && h.hub.ParentOf(pin) == std::string("fav:") + kA, "the promoted pin is still a live Favorite");
    Check(h.hub.Live(fav) && h.hub.ParentOf(fav) == std::string("fav:") + kA, "and so is the Profile's other Favorite");
    Check(h.hub.Live(Hid(kA, new_home, h)) && !h.hub.Live(MadeUpHomeId(kA)) && live_spaces == 1, "the Profile has exactly its new Home");
    Check(h.hub.Live(Hid(kB, kSpaceB, h)) && h.hub.Live(Hid(kB, "pin-b1", h)), "B is as it was");
    Check(h.Send("the look after").ops == 0, "and the next look has nothing to send");
    // Later deletions in the new Home are not held back by the old marker: a pin the person removes there goes to the Trash.
    a->data.pins = {favorite, Pin("pin-new", new_home)};
    h.Send("a pin is added to the new Home");
    const std::string added = Hid(kA, "pin-new", h);
    Check(h.hub.Live(added), "a pin added to the new Home is on the Hub");
    a->data.pins = {favorite};
    a->data.removed_pins = {"pin-new"};  // (the person removed it: noted)
    h.Send("and removed");
    Check(!h.hub.Live(added), "and removing it sends it to the Trash: the named old Space does not hold later deletions back");
  }
}

int main() {
  base::AtExitManager exit_manager;
  AProfilesLastSpaceDeletedWithNoWindowLeft();
  AProfilesLastSpaceDeletedWhileItsWindowIsOpen();
  AKeptApartFolderOfTheSameName();
  AStaleSnapshotOfAMovedSpace();
  ACalledOffDeleteWithNoWindow();
  AProfileNeverSent();
  ForgetNamesMovedPagesByTheHubsIds();
  AnApplyRoundWithNoWindow();
  ACalledOffDeleteOwesItsRound();
  AFavoriteAlone();
  AOnePurgedPin();
  AMoveTakenBackKeepsTheHubIds();
  ABindingInTheJournal();
  AMoveWhoseHubIdsAreGivenBack();
  ADeletionNobodyToldTheHostOf();
  WhichProfileADeletionIs();
  AMoveReplayedAfterACrash();
  WhatIsPublishedAndRead();
  AProfileTheRecordKnowsWhoseFolderIsGone();
  AMoveThereAndBack();
  AProfileAnOlderBuildDropped();
  ADeletionBeforeThisBuildShipped();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
