// Copyright 2026 Crescent Authors. MIT License.
// Linking a Profile to the Hub's (publisher.h: LinkBaseline, ReleaseProfile, MatchProfileText, PublishActor), one browser against DesktopHub: what a link does to the Hub and to the
// browser, what it never does, and what a release leaves. The two-desktop test (two_desktop_test.cc) is the random oracle for the same functions.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/apply.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/publisher.h"
#include "native/core/sync/store.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str());
  }
}
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
int64_t g_now = 1'800'000'000'000;
int64_t Now() { return ++g_now; }

struct Host {
  OpenSslCrypto provider;
  MemoryStore device, hub_store;
  std::unique_ptr<DesktopHub> hub;
  Host() {
    DesktopHub::Config config;
    config.crypto = provider.table();
    config.device_store = device.table();
    config.hub_store = hub_store.table();
    config.now = Now;
    hub = std::make_unique<DesktopHub>(std::move(config));
    Check(Ok(hub->Open(Bytes(32, 0x42))), "the vault is founded");
  }
  std::map<std::string, HubNode> Nodes() { return HubNodes(hub->Call("tree", Json::MakeObject())); }
  std::string Call(const std::string& a, const std::string& b) { return hub->CallText(a, b); }
};

PublishNode Group(const std::string& id, const std::string& type, const std::string& parent, const std::string& name) {
  PublishNode n;
  n.id = id; n.type = type; n.parent = parent; n.name = name;
  return n;
}
PublishNode Pin(const std::string& id, const std::string& parent, const std::string& url, const std::string& title) {
  PublishNode n;
  n.id = id; n.type = "pin"; n.parent = parent; n.url = url; n.title = title;
  return n;
}
PublishNode* Find(PublishSnapshot* snap, const std::string& id) {
  for (PublishNode& n : snap->nodes) if (n.id == id) return &n;
  return nullptr;
}
bool Has(const PublishSnapshot& snap, const std::string& id) {
  return std::any_of(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& n) { return n.id == id; });
}

// The Hub Mac's library goes in first (a browser that owns the Hub, as PhoneSync publishes it).
void Seed(Host* host, const PublishSnapshot& library) {
  Published record;
  const PublishResult result = PublishNow(library, "", "hubmac1", [host](const std::string& a, const std::string& b) { return host->Call(a, b); });
  Check(result.error.empty(), "the Hub Mac's library is sent: " + result.error);
}

bool Execute(PublishSnapshot* snap, const ApplyAction& a) {
  auto strip = [](const std::string& key) { return key.rfind("fav:", 0) == 0 ? key.substr(4) : key; };
  switch (a.kind) {
    case ApplyAction::Kind::kCreate: {
      if (Find(snap, a.id) || !Find(snap, strip(a.parent))) return false;
      PublishNode n = a.type == "pin" ? Pin(a.id, a.parent, a.url, a.title) : Group(a.id, a.type, a.parent, a.name);
      if (a.type == "pin") n.snooze = a.snooze;
      snap->nodes.push_back(std::move(n));
      return true;
    }
    case ApplyAction::Kind::kMove: {
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      n->parent = a.parent;
      return true;
    }
    case ApplyAction::Kind::kSetMeta: {
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      n->name = a.name;
      return true;
    }
    case ApplyAction::Kind::kSetContent: {
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      if (a.url_changed) n->url = a.url;
      if (a.title_changed) n->title = a.title;
      return true;
    }
    case ApplyAction::Kind::kRemoveEmpty:  // only for a host that has opted in (ApplyOptions::evidence): none of these scenarios does
      return false;
    case ApplyAction::Kind::kUnpin:  // only for a pin another computer holds as an open tab: no scenario here has one (apply_test.cc plays it)
      return false;
    case ApplyAction::Kind::kRemove: {
      if (!Find(snap, a.id)) return false;
      snap->nodes.erase(std::remove_if(snap->nodes.begin(), snap->nodes.end(), [&](const PublishNode& n) { return n.id == a.id; }), snap->nodes.end());
      return true;
    }
    case ApplyAction::Kind::kOrder: {
      std::vector<size_t> slots;
      for (size_t i = 0; i < snap->nodes.size(); ++i) if (snap->nodes[i].parent == a.parent) slots.push_back(i);
      std::vector<PublishNode> placed;
      for (const std::string& id : a.order) if (PublishNode* n = Find(snap, id)) placed.push_back(*n);
      if (placed.size() != slots.size()) return false;
      for (size_t k = 0; k < slots.size(); ++k) snap->nodes[slots[k]] = placed[k];
      return true;
    }
  }
  return false;
}

struct Mac {
  PublishSnapshot snap;
  std::string record;
  std::set<std::string> linked;
  bool keep_profile_places = true;  // a joined Mac never writes a Profile's place (the browser sets it on every send)
  bool profile_names = false;       // a Profile's name is synced both ways (ApplyOptions::profile_names; the browser turns it on)
};

// What a joined Mac does in a round: apply what the Hub has, then send what is the browser's. The Hub's text for a linked Profile is what the browser's snapshot carries.
struct Round { size_t actions = 0, ops = 0; std::string error; std::vector<Json> commands; };
Round RunRound(Host* host, Mac* mac, const PublishActor* actor = nullptr) {
  Round r;
  const std::map<std::string, HubNode> nodes = host->Nodes();
  PublishSnapshot view = mac->snap;
  view.covered = mac->linked;
  view.keep_profile_places = mac->keep_profile_places;
  const Published before = Published::Parse(mac->record);
  MatchProfileText(&view, nodes, mac->linked, mac->profile_names ? &before : nullptr);
  ApplyOptions options;
  options.profile_names = options.adopt_profile_names = mac->profile_names;
  const ApplyPlan plan = PlanApply(view, before, nodes, options);
  std::vector<bool> done;
  for (const ApplyAction& a : plan.actions) done.push_back(Execute(&mac->snap, a));
  r.actions = plan.actions.size();
  const Published after_record = RecordAfterApply(plan, before, done);
  view = mac->snap;
  view.covered = mac->linked;
  view.keep_profile_places = mac->keep_profile_places;
  MatchProfileText(&view, nodes, mac->linked, mac->profile_names ? &after_record : nullptr);
  mac->record = RecordTextAfterApply(plan, mac->record, done, view);
  const HubCall call = [&](const std::string& a, const std::string& b) {
    if (a == "command") {
      const Json args = ParseJson(b);
      r.commands.push_back(*args.Get("command"));
    }
    return host->Call(a, b);
  };
  const PublishResult result = PublishNow(view, mac->record, "joined1", call, actor);
  mac->record = result.record;
  r.ops = result.ops;
  r.error = result.error;
  return r;
}
void Settle(Host* host, Mac* mac) {
  for (int i = 0; i < 8; ++i) {
    const Round r = RunRound(host, mac);
    if (r.actions == 0 && r.ops == 0) return;
  }
  Check(false, "the Mac settles");
}

PublishSnapshot HubLibrary() {
  PublishSnapshot s;
  s.nodes = {Group("pa", "profile", "root", "Work"),
             Group("pa_s1", "space", "pa", "Home"), Group("pa_s2", "space", "pa", "Reading"),
             Group("pa_f1", "folder", "pa_s1", "Docs"),
             Pin("pa_a", "pa_s1", "https://example.com/a", "A on the Hub"), Pin("pa_b", "pa_f1", "https://example.com/b", "B"),
             Pin("pa_c", "pa_s2", "https://example.com/c", "C"), Pin("pa_fav", "fav:pa", "https://example.com/fav", "Fav on the Hub"),
             Group("pb", "profile", "root", "Private"), Group("pb_s1", "space", "pb", "Mine"), Pin("pb_x", "pb_s1", "https://private.example.com/", "Private")};
  s.covered = {"pa", "pb"};
  return s;
}

// The Mac's own library: its own Spaces and pins, and two nodes the Hub has too (an import made on both Macs).
PublishSnapshot MacLibrary() {
  PublishSnapshot s;
  s.nodes = {Group("pa", "profile", "root", "This Mac's name for it"),
             Group("pa_jsp", "space", "pa", "Only here"), Group("pa_s1", "space", "pa", "Home, the Mac's name"),
             Group("pa_jf", "folder", "pa_jsp", "Local folder"), Pin("pa_jp", "pa_jf", "https://only-here.example.com/", "Only here pin"),
             Pin("pa_a", "pa_s1", "https://example.com/a-mac", "A on the Mac"), Pin("pa_jfav", "fav:pa", "https://j-fav.example.com/", "Local fav")};
  return s;
}

Mac Link(Host* host, const PublishSnapshot& library, const std::string& record_before = "") {
  Mac mac;
  mac.snap = library;
  mac.linked = {"pa"};
  const std::map<std::string, HubNode> nodes = host->Nodes();
  PublishSnapshot view = mac.snap;
  view.covered = mac.linked;
  const std::string own_name = Find(&mac.snap, "pa") ? Find(&mac.snap, "pa")->name : std::string();
  MatchProfileText(&view, nodes, mac.linked);
  const LinkResult linked = LinkBaseline(record_before, "pa", view, nodes, own_name.empty() ? nullptr : &own_name);
  Check(linked.error.empty(), "the link's baseline is made");
  mac.record = linked.record;
  return mac;
}

void AUnionRemovesNothing() {
  g_scenario = "a union";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac = Link(&host, MacLibrary());
  Settle(&host, &mac);
  const std::map<std::string, HubNode> hub = host.Nodes();
  // Everything either side had is on both.
  for (const char* id : {"pa_jsp", "pa_jf", "pa_jp", "pa_jfav", "pa_s1", "pa_s2", "pa_f1", "pa_a", "pa_b", "pa_c", "pa_fav"}) {
    Check(Has(mac.snap, id), std::string("the Mac has ") + id);
    Check(hub.count(id) && hub.at(id).parent != "trash", std::string("the Hub has ") + id + " live");
  }
  // What both had takes the Hub's form; what only one had keeps its own.
  Check(Find(&mac.snap, "pa_s1")->name == "Home", "the shared Space has the Hub's name");
  Check(Find(&mac.snap, "pa_a")->title == "A on the Hub" && Find(&mac.snap, "pa_a")->url == "https://example.com/a", "the shared pin has the Hub's address and title");
  Check(Find(&mac.snap, "pa_jp")->title == "Only here pin" && S(ParseJson(hub.at("pa_jp").content), "title") == "Only here pin", "a pin only the Mac had keeps its own text on the Hub");
  // The Hub Mac's other Profile never reaches the Mac, and the Mac's Profile name is the Hub's own on the Hub.
  Check(!Has(mac.snap, "pb") && !Has(mac.snap, "pb_s1") && !Has(mac.snap, "pb_x"), "the other Profile is not on the Mac");
  Check(S(ParseJson(hub.at("pa").meta), "name") == "Work", "the Hub's Profile keeps the Hub's name");
  Check(hub.at("pb_x").parent == "pb_s1" && S(ParseJson(hub.at("pb").meta), "name") == "Private", "the other Profile on the Hub is as it was");
  // Settled: another round finds nothing to do on either side.
  const Round again = RunRound(&host, &mac);
  Check(again.actions == 0 && again.ops == 0, "nothing more to do");
}

void WithoutABaselineTheMacWins() {
  g_scenario = "without a baseline";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac;
  mac.snap = MacLibrary();
  mac.linked = {"pa"};
  const Round r = RunRound(&host, &mac);  // the first run with no record: the browser's state is set over what the Hub has (the reason a link seeds one)
  (void)r;
  const std::map<std::string, HubNode> hub = host.Nodes();
  Check(hub.at("pa_s1").meta.find("Home, the Mac's name") != std::string::npos || hub.at("pa_a").content.find("a-mac") != std::string::npos, "with no baseline the Mac's text goes over the Hub's");
}

void TheStarterSpaceBecomesTheHubsFirst() {
  g_scenario = "starter";
  Host host;
  Seed(&host, HubLibrary());
  PublishSnapshot starter;
  starter.nodes = {Group("pa", "profile", "root", "Starter Profile"), Group("pa_s1", "space", "pa", "Space 1")};  // its id is the Hub's first Space's
  Mac mac = Link(&host, starter);
  const Round first = RunRound(&host, &mac);
  Check(first.actions > 0, "the Hub's Spaces, folders and pins are made");
  Settle(&host, &mac);
  Check(Find(&mac.snap, "pa_s1")->name == "Home", "the starter Space has the Hub's name");
  Check(Has(mac.snap, "pa_s2") && Has(mac.snap, "pa_f1") && Has(mac.snap, "pa_a") && Has(mac.snap, "pa_fav"), "the rest of the Hub's library is on the Mac");
  const std::map<std::string, HubNode> hub = host.Nodes();
  size_t spaces = 0;
  for (const auto& [id, n] : hub) if (n.type == "space" && n.parent == "pa") ++spaces;
  Check(spaces == 2, "the Hub has no third Space: the starter one is the Hub's first");
  Check(S(ParseJson(hub.at("pa").meta), "name") == "Work", "the Hub's Profile name is untouched");
}

void ABaselineChangesNothingTwice() {
  g_scenario = "idempotent";
  Host host;
  Seed(&host, HubLibrary());
  const std::map<std::string, HubNode> nodes = host.Nodes();
  PublishSnapshot view = MacLibrary();
  view.covered = {"pa"};
  const LinkResult first = LinkBaseline("", "pa", view, nodes);
  Check(first.changed && first.seeded == 3, "the Profile and the two nodes both have are seeded (" + std::to_string(first.seeded) + ")");  // pa, pa_s1, pa_a
  const LinkResult second = LinkBaseline(first.record, "pa", view, nodes);
  Check(!second.changed && second.record == first.record && second.seeded == 0, "again: nothing changes, the record is the same text");
  const LinkResult unreadable = LinkBaseline("not a record", "pa", view, nodes);
  Check(unreadable.error == "RECORD_UNREADABLE" && unreadable.record == "not a record" && !unreadable.changed, "a record that cannot be read is not written over");
  // Another Profile's nodes and a Profile the snapshot lacks seed nothing.
  const LinkResult other = LinkBaseline("", "pb", view, nodes);
  Check(other.seeded == 0 && !other.changed, "a Profile the snapshot does not have seeds nothing");
  const Published record = Published::Parse(first.record);
  for (const auto& [id, e] : record.entries) Check(id == "pa" || id == "pa_s1" || id == "pa_a", "only what both have is in the record (" + id + ")");
  // The Hub's own text for the Profile is in its entry, whatever the Mac calls it.
  Check(record.entries.at("pa").meta.find("Work") != std::string::npos, "the Profile's entry holds the Hub's name");
}

void ATrashedNodeComesBack() {
  g_scenario = "trashed";
  Host host;
  Seed(&host, HubLibrary());
  // The Hub Mac deleted pa_a (it is in the Hub's Trash); the joined Mac has a pin with that id.
  Json args = Json::MakeObject();
  Json command = Json::MakeObject();
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  Json ops = Json::MakeArray();
  Json trash = Json::MakeObject();
  trash.Set("op", "node.trash"); trash.Set("id", "pa_a");
  ops.Push(trash);
  command.Set("actor", actor);
  command.Set("ops", ops);
  args.Set("command", command);
  Check(Ok(host.hub->Call("command", args)), "the Hub Mac trashes a pin");
  Mac mac = Link(&host, MacLibrary());
  Check(!Published::Parse(mac.record).entries.count("pa_a"), "a node in the Hub's Trash is not seeded");
  Settle(&host, &mac);
  Check(Has(mac.snap, "pa_a") && host.Nodes().at("pa_a").parent != "trash", "linking removes nothing: it is out of the Trash on the Hub and still on the Mac");
}

void AnActorOverride() {
  g_scenario = "actor";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac = Link(&host, MacLibrary());
  const PublishActor merge{"sync", "mac-link"};
  const Round r = RunRound(&host, &mac, &merge);
  Check(r.ops > 0 && !r.commands.empty(), "the first send has commands");
  for (const Json& command : r.commands) {
    const Json* a = command.Get("actor");
    Check(a && S(*a, "type") == "sync" && S(*a, "name") == "mac-link", "every command of the link's send is the sync's, named mac-link");
  }
  // An ordinary send afterwards is the person's.
  PublishNode* pin = Find(&mac.snap, "pa_jp");
  pin->title = "Retitled";
  const Round next = RunRound(&host, &mac);
  Check(next.ops > 0 && S(*next.commands.front().Get("actor"), "type") == "user" && S(*next.commands.front().Get("actor"), "name") == "browser", "later sends are the user's, as before");
}

void TheProfileTextIsTheHubs() {
  g_scenario = "profile text";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac = Link(&host, MacLibrary());
  Settle(&host, &mac);
  // The person renames the Profile on this Mac: that is theirs alone, and the Hub's name stays.
  mac.snap.nodes.front().name = "Renamed on this Mac";
  mac.snap.nodes.front().icon = "star";
  const Round r = RunRound(&host, &mac);
  Check(r.ops == 0 && r.actions == 0, "a Profile renamed on the joined Mac sends nothing");
  Check(S(ParseJson(host.Nodes().at("pa").meta), "name") == "Work" && host.Nodes().at("pa").meta.find("icon") == std::string::npos, "the Hub's Profile text is as it was");
  // MatchProfileText on its own.
  PublishSnapshot view = mac.snap;
  MatchProfileText(&view, host.Nodes(), {"pa"});
  Check(view.nodes.front().name == "Work" && view.nodes.front().icon.empty(), "the snapshot's Profile text is the Hub's");
  PublishSnapshot unlinked = mac.snap;
  MatchProfileText(&unlinked, host.Nodes(), {});
  Check(unlinked.nodes.front().name == "Renamed on this Mac", "a Profile that is not linked is left alone");
}

void AReleaseSendsNoTrash() {
  g_scenario = "release";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac = Link(&host, MacLibrary());
  Settle(&host, &mac);
  const std::map<std::string, HubNode> before = host.Nodes();
  const ReleaseResult released = ReleaseProfile(mac.record, "pa");
  Check(released.error.empty() && released.changed, "the Profile is released");
  Check(Published::Parse(released.record).entries.empty(), "nothing of it is left in the record");
  Check(ReleaseProfile("not a record", "pa").error == "RECORD_UNREADABLE", "a record that cannot be read is not written over");
  const ReleaseResult again = ReleaseProfile(released.record, "pa");
  Check(!again.changed && again.record == released.record, "releasing again changes nothing");
  // The Mac no longer has the Profile (deleted here): a send with a snapshot that lacks it trashes nothing.
  PublishSnapshot gone;
  gone.covered = {"pa"};
  gone.nodes = {Group("zz", "profile", "root", "Another Profile on this Mac")};
  PublishResult sent = PublishNow(gone, released.record, "joined1", [&](const std::string& a, const std::string& b) { return host.Call(a, b); });
  Check(sent.error.empty(), "the send goes through");
  const std::map<std::string, HubNode> after = host.Nodes();
  for (const auto& [id, n] : before) Check(after.count(id) && after.at(id).parent == n.parent, "the Hub still has " + id + " where it was");
  // A second link after the release starts from the Hub as it is, and trashes nothing.
  Mac relinked;
  relinked.snap = MacLibrary();
  relinked.linked = {"pa"};
  relinked.record = Link(&host, MacLibrary(), released.record).record;
  Settle(&host, &relinked);
  for (const auto& [id, n] : before) Check(host.Nodes().count(id) && host.Nodes().at(id).parent != "trash", "after a second link the Hub still has " + id + " live");
  // Other Profiles' entries are kept by a release.
  Mac two;
  two.snap = MacLibrary();
  two.linked = {"pa"};
  Published both = Published::Parse(mac.record);
  Published::Entry other;
  other.type = "profile"; other.parent = "root"; other.pos = "n"; other.owner = "pq";
  both.entries["pq"] = other;
  Published::Entry inner;
  inner.type = "space"; inner.parent = "pq"; inner.pos = "i"; inner.owner = "pq";
  both.entries["pq_s"] = inner;
  const ReleaseResult one = ReleaseProfile(both.Serialize(), "pa");
  const Published kept = Published::Parse(one.record);
  Check(kept.entries.size() == 2 && kept.entries.count("pq") && kept.entries.count("pq_s"), "another Profile's entries stay");
}

// Add for a second Hub Profile (real Macs, 2026-12-06): a second linked Profile ties with the first one's position in the record, and the browser lists its Profiles in its own order. The
// planner then moved a Profile node, the replica's guard refused the command (UNSAFE_OP) and every Profile's send stopped. A joined Mac never writes a Profile at all.
void ALinkedMacNeverWritesAProfile() {
  g_scenario = "profile places";
  for (const bool keep : {true, false}) {
    Host host;
    Seed(&host, HubLibrary());
    const std::map<std::string, HubNode> nodes = host.Nodes();
    Mac mac;
    mac.keep_profile_places = keep;
    // The browser lists its Profiles the other way round from the Hub's (the Hub made pa first).
    PublishSnapshot library = HubLibrary();
    std::stable_partition(library.nodes.begin(), library.nodes.end(), [](const PublishNode& n) { return n.id.rfind("pb", 0) == 0; });
    mac.snap = library;
    mac.linked = {"pa"};
    PublishSnapshot view = mac.snap;
    view.covered = {"pa"};
    MatchProfileText(&view, nodes, {"pa"});
    LinkResult first = LinkBaseline("", "pa", view, nodes);
    // Add: the second Profile is linked later, from its own call.
    mac.linked = {"pa", "pb"};
    view = mac.snap;
    view.covered = mac.linked;
    MatchProfileText(&view, nodes, mac.linked);
    LinkResult second = LinkBaseline(first.record, "pb", view, nodes);
    Check(first.error.empty() && second.error.empty(), "both links are made");
    const Published seeded = Published::Parse(second.record);
    Check(seeded.entries.at("pa").pos == nodes.at("pa").pos && seeded.entries.at("pb").pos == nodes.at("pb").pos, "a Profile is seeded at the Hub's place for it, not at one that ties with another Profile's");
    mac.record = second.record;
    size_t profile_ops = 0;
    for (int round = 0; round < 6; ++round) {
      const Round r = RunRound(&host, &mac);
      Check(r.error.empty() || !keep, std::string("the round has no error: ") + r.error);
      for (const Json& command : r.commands) {
        for (const Json& op : command.Get("ops")->items()) {
          const std::string id = S(op, "id");
          if (id == "pa" || id == "pb") ++profile_ops;
        }
      }
    }
    if (keep) {
      Check(profile_ops == 0, "no op names a Profile (" + std::to_string(profile_ops) + ")");
    } else {
      Check(profile_ops > 0, "without the rule the Profiles' order is written (the reason for it)");
    }
    // The Hub's place and text for both Profiles are as they were.
    const std::map<std::string, HubNode> after = host.Nodes();
    if (keep) {
      for (const char* id : {"pa", "pb"}) Check(after.at(id).pos == nodes.at(id).pos && after.at(id).parent == "root" && after.at(id).meta == nodes.at(id).meta, std::string("the Hub's ") + id + " is untouched");
    }
  }
}

// One Profile whose command is refused must not stop the others (real Macs, 2026-12-06: COMMAND_REFUSED:UNSAFE_OP stopped every Profile's send, for ever).
void ARefusedProfileDoesNotStopTheOthers() {
  g_scenario = "isolated send";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac;
  PublishSnapshot library = HubLibrary();
  std::stable_partition(library.nodes.begin(), library.nodes.end(), [](const PublishNode& n) { return n.id.rfind("pb", 0) == 0; });  // pb first: its refusal comes before pa's commands
  mac.snap = library;
  mac.linked = {"pa", "pb"};
  {
    const std::map<std::string, HubNode> nodes = host.Nodes();
    PublishSnapshot view = mac.snap;
    view.covered = mac.linked;
    const LinkResult a = LinkBaseline("", "pa", view, nodes);
    mac.record = LinkBaseline(a.record, "pb", view, nodes).record;
  }
  Settle(&host, &mac);
  Find(&mac.snap, "pa_a")->title = "Retitled in pa";
  Find(&mac.snap, "pb_x")->title = "Retitled in pb";
  PublishSnapshot view = mac.snap;
  view.covered = mac.linked;
  view.keep_profile_places = true;
  // The Hub refuses what is about pb (as the replica's guard refuses a command it cannot show to be inside a link).
  const HubCall refusing = [&](const std::string& a, const std::string& b) {
    if (a == "command" && b.find("\"pb_") != std::string::npos) return std::string("{\"error\":\"UNSAFE_OP\",\"ok\":false}");
    return host.Call(a, b);
  };
  const PublishResult whole = PublishNow(view, mac.record, "joined1", refusing);
  Check(whole.error == "COMMAND_REFUSED:UNSAFE_OP", "one send of both Profiles is refused as a whole: " + whole.error);
  Check(S(ParseJson(host.Nodes().at("pa_a").content), "title") == "A on the Hub", "and pa's change did not go (before the fix this is what stopped every Profile)");
  std::vector<std::string> refused;
  const PublishResult isolated = PublishNowIsolated(view, mac.record, "joined1", refusing, nullptr, &refused);
  Check(isolated.error.empty(), "sent Profile by Profile, the send has no error: " + isolated.error);
  Check(refused == std::vector<std::string>{"pb"}, "pb is named as the refused one");
  Check(S(ParseJson(host.Nodes().at("pa_a").content), "title") == "Retitled in pa", "pa's change reached the Hub");
  Check(S(ParseJson(host.Nodes().at("pb_x").content), "title") == "Private", "pb's did not (it is refused)");
  Check(isolated.ops > 0 && isolated.changed, "the record moved on for what went");
  // The record forgot nothing of pb: when it is accepted again, its change goes.
  std::vector<std::string> none;
  const PublishResult later = PublishNowIsolated(view, isolated.record, "joined1", [&](const std::string& a, const std::string& b) { return host.Call(a, b); }, nullptr, &none);
  Check(later.error.empty() && none.empty(), "later, with the Hub taking it: no error and nothing refused");
  Check(S(ParseJson(host.Nodes().at("pb_x").content), "title") == "Retitled in pb", "pb's change reached the Hub when it was accepted");
  // One Profile alone: the refusal stands, as before.
  PublishSnapshot alone = view;
  alone.covered = {"pb"};
  std::vector<std::string> one;
  Find(&alone, "pb_x")->title = "Again";
  const PublishResult single = PublishNowIsolated(alone, later.record, "joined1", refusing, nullptr, &one);
  Check(single.error == "COMMAND_REFUSED:UNSAFE_OP", "one Profile's refusal is that Profile's error");
}

// "Deleted on <device>": the Hub says which device last placed a node (the Hub Mac keeps the devices' names).
void PlacedByNamesTheDevice() {
  g_scenario = "placed by";
  Host host;
  Seed(&host, HubLibrary());
  Json args = Json::MakeObject();
  Json command = Json::MakeObject();
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  Json ops = Json::MakeArray();
  Json trash = Json::MakeObject();
  trash.Set("op", "node.trash"); trash.Set("id", "pa_s2");
  ops.Push(trash);
  command.Set("actor", actor);
  command.Set("ops", ops);
  args.Set("command", command);
  Check(Ok(host.hub->Call("command", args)), "a Space is trashed");
  const std::string self = S(host.hub->Call("status", Json::MakeObject()), "device");
  Json ask = Json::MakeObject();
  Json ids = Json::MakeArray();
  ids.Push(Json("pa_s2"));
  ids.Push(Json("not_there"));
  ask.Set("ids", ids);
  const Json answer = host.hub->Call("placedBy", ask);
  Check(Ok(answer), "the Hub answers");
  const Json* by = answer.Get("by");
  Check(by && S(*by, "pa_s2") == self && !self.empty(), "the device that trashed it is named");
  Check(by && by->Get("not_there") == nullptr, "a node the Hub has not is left out");
  Json none = Json::MakeObject();
  Check(!Ok(host.hub->Call("placedBy", none)), "ids are required");
}

// A phone's (or the Hub Mac's) rename of a Profile, as the Hub gets it.
void HubRenames(Host* host, const std::string& id, const std::string& name) {
  Json meta = Json::MakeObject();
  meta.Set("name", name);
  Json op = Json::MakeObject();
  op.Set("op", "node.setMeta");
  op.Set("id", id);
  op.Set("meta", meta);
  Json ops = Json::MakeArray();
  ops.Push(op);
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", "hub-mac");
  Json command = Json::MakeObject();
  command.Set("actor", actor);
  command.Set("ops", ops);
  Json args = Json::MakeObject();
  args.Set("command", command);
  Check(Ok(ParseJson(host->Call("command", CanonicalJson(args)))), "the Hub takes the rename of " + id);
}
std::string HubName(Host* host, const std::string& id) { return S(ParseJson(host->Nodes().at(id).meta), "name"); }
// The ops of a round's commands that write the node `id`.
size_t ProfileOps(const Round& round, const std::string& id = "pa") {
  size_t n = 0;
  for (const Json& command : round.commands) {
    for (const Json& op : command.Get("ops")->items()) n += S(op, "id") == id;
  }
  return n;
}
bool NameSynced(const Mac& mac, const std::string& id) {
  const Published record = Published::Parse(mac.record);
  const auto at = record.entries.find(id);
  return at != record.entries.end() && at->second.name_synced;
}

// Owner decision 2026-12-07: a Profile's name is eventually consistent between the Hub Mac and a joined Mac, under the rule every other synced name has.
void AProfileNameIsSyncedBothWays() {
  g_scenario = "profile names";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac = Link(&host, MacLibrary());
  mac.profile_names = true;
  // Linking sent nothing over the Hub's name, and marked nothing: the Mac's own name for it ("This Mac's name for it") is not the Hub's yet.
  Check(!NameSynced(mac, "pa") && HubName(&host, "pa") == "Work", "a link neither marks the Profile nor touches the Hub's name");
  Settle(&host, &mac);
  // The first round makes the Hub's name this Mac's, and marks the Profile; nothing was sent for it.
  Check(Find(&mac.snap, "pa")->name == "Work" && NameSynced(mac, "pa") && HubName(&host, "pa") == "Work", "the first round takes the Hub's name and sends none");

  // Renamed on the joined Mac only: sent.
  Find(&mac.snap, "pa")->name = "Renamed here";
  Round r = RunRound(&host, &mac);
  Check(r.ops == 1 && HubName(&host, "pa") == "Renamed here" && r.actions == 0, "a rename on the joined Mac is sent");
  Settle(&host, &mac);
  Check(Find(&mac.snap, "pa")->name == "Renamed here" && HubName(&host, "pa") == "Renamed here", "and stays");
  // The Hub's emoji and colour are not the joined Mac's to write: a rename sends the name and nothing else.
  Check(host.Nodes().at("pa").meta.find("icon") == std::string::npos, "no emoji went with it");

  // Renamed on the Hub only: taken.
  HubRenames(&host, "pa", "Renamed on the Hub");
  r = RunRound(&host, &mac);
  Check(r.actions == 1 && r.ops == 0 && Find(&mac.snap, "pa")->name == "Renamed on the Hub", "a rename on the Hub is taken here, and not sent back");
  Settle(&host, &mac);
  Check(HubName(&host, "pa") == "Renamed on the Hub", "the Hub's name is as it was");

  // Both renamed: this Mac's stands and is sent over the Hub's; the Hub's order then decides, so a rename the Hub gets after that is taken.
  HubRenames(&host, "pa", "Hub's new name");
  Find(&mac.snap, "pa")->name = "Joined Mac's new name";
  r = RunRound(&host, &mac);
  Check(r.actions == 0 && r.ops == 1 && HubName(&host, "pa") == "Joined Mac's new name" && Find(&mac.snap, "pa")->name == "Joined Mac's new name", "both renamed: this Mac's stands and is sent");
  HubRenames(&host, "pa", "The Hub Mac renamed last");
  Settle(&host, &mac);
  Check(Find(&mac.snap, "pa")->name == "The Hub Mac renamed last" && HubName(&host, "pa") == "The Hub Mac renamed last", "the rename the Hub got last wins here too");

  // A name the browser cannot use is not taken, and does not stop anything.
  HubRenames(&host, "pa", "Tab\there");
  const ApplyPlan bad = PlanApply([&] { PublishSnapshot v = mac.snap; v.covered = mac.linked; return v; }(), Published::Parse(mac.record), host.Nodes(), [] { ApplyOptions o; o.profile_names = o.adopt_profile_names = true; return o; }());
  Check(bad.actions.empty() && std::any_of(bad.skipped.begin(), bad.skipped.end(), [](const ApplySkip& k) { return k.id == "pa" && k.reason == "BAD_TEXT"; }), "a name with a control character is skipped");
  HubRenames(&host, "pa", "Fine again");
  Settle(&host, &mac);
  Check(Find(&mac.snap, "pa")->name == "Fine again", "and a good one after it is taken");
}

// A Mac linked by an earlier build holds a record whose Profile entry has the Hub's text, and a local name that may differ: older builds never took the Hub's name. Under the new rule that
// difference must not read as a rename and push the stale name over the Hub's.
void AnOlderLinkNeverPushesItsStaleName() {
  g_scenario = "older link";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac = Link(&host, MacLibrary());
  Settle(&host, &mac);  // the old rules: the Hub's text for the Profile is the Hub's, whatever this Mac calls it
  Check(!NameSynced(mac, "pa") && Find(&mac.snap, "pa")->name == "This Mac's name for it" && HubName(&host, "pa") == "Work", "the earlier build leaves the Mac's own name beside the Hub's");
  HubRenames(&host, "pa", "Work, renamed");
  // The new build.
  mac.profile_names = true;
  const std::string hub_before = host.Nodes().at("pa").meta;
  const Round first = RunRound(&host, &mac);
  Check(ProfileOps(first) == 0 && host.Nodes().at("pa").meta == hub_before && HubName(&host, "pa") == "Work, renamed", "the first round sends no name");
  Check(first.actions == 1 && Find(&mac.snap, "pa")->name == "Work, renamed" && NameSynced(mac, "pa"), "it takes the Hub's name instead, and marks the Profile");
  Settle(&host, &mac);
  Check(host.Nodes().at("pa").meta == hub_before, "and the Hub's name is as the Hub Mac had it");
  Find(&mac.snap, "pa")->name = "Now a real rename";
  Settle(&host, &mac);
  Check(HubName(&host, "pa") == "Now a real rename", "a later change of the name is sent");
  // A Mac whose own name already is the Hub's is marked with no change to the browser.
  Host same;
  Seed(&same, HubLibrary());
  PublishSnapshot library = MacLibrary();
  Find(&library, "pa")->name = "Work";
  Mac equal = Link(&same, library);
  equal.profile_names = true;
  const Round marked = RunRound(&same, &equal);
  Check(NameSynced(equal, "pa") && ProfileOps(marked) == 0 && HubName(&same, "pa") == "Work", "a name that is the Hub's already is only marked");
}

// A Profile renamed on this Mac after it was linked and before the first round (Welcome holds sync back while an import names the Profile after the source's): the rename is this Mac's own,
// so it stands and is sent, and the Profile is under the rule from then on. Before, the first round took the Hub's name over it, and the import's name was lost on every Mac.
void ARenameSinceTheLinkIsSent() {
  g_scenario = "rename since the link";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac = Link(&host, MacLibrary());
  Check(Published::Parse(mac.record).entries.at("pa").linked_name == "This Mac's name for it", "a link keeps what this Mac called the Profile, through the record's text");
  mac.profile_names = true;
  Find(&mac.snap, "pa")->name = "Studio";
  RunRound(&host, &mac);
  Check(Find(&mac.snap, "pa")->name == "Studio" && NameSynced(mac, "pa"), "the first round keeps the rename and marks the Profile");
  Settle(&host, &mac);
  Check(HubName(&host, "pa") == "Studio" && Find(&mac.snap, "pa")->name == "Studio", "and the rename reaches the Hub");
  HubRenames(&host, "pa", "Renamed on the Hub");
  Settle(&host, &mac);
  Check(Find(&mac.snap, "pa")->name == "Renamed on the Hub", "a later rename on the Hub is taken as usual");

  // Unchanged since the link: the Hub's name is taken, as before.
  Host same;
  Seed(&same, HubLibrary());
  Mac joined = Link(&same, MacLibrary());
  joined.profile_names = true;
  Settle(&same, &joined);
  Check(Find(&joined.snap, "pa")->name == "Work" && HubName(&same, "pa") == "Work" && NameSynced(joined, "pa"), "a name this Mac had before it joined gives way to the Hub's");

  // A record an earlier build linked says nothing of the name then: the Hub's is taken whatever the browser's is (AnOlderLinkNeverPushesItsStaleName).
  Host old;
  Seed(&old, HubLibrary());
  Mac earlier = Link(&old, MacLibrary());
  Published record = Published::Parse(earlier.record);
  record.entries.at("pa").linked_name.clear();
  earlier.record = record.Serialize();
  earlier.profile_names = true;
  Find(&earlier.snap, "pa")->name = "Some other name";
  Settle(&old, &earlier);
  Check(Find(&earlier.snap, "pa")->name == "Work" && HubName(&old, "pa") == "Work", "without the name at the link, the Hub's name is taken");
}

// A Profile no window covers is not looked at: it is not renamed, not marked, and nothing of it is sent.
void AProfileWithNoWindowKeepsItsName() {
  g_scenario = "profile names, no window";
  Host host;
  Seed(&host, HubLibrary());
  Mac mac = Link(&host, MacLibrary());
  mac.profile_names = true;
  HubRenames(&host, "pa", "Hub name");
  PublishSnapshot view = mac.snap;
  view.covered = {"nobody"};  // no window of "pa"
  const ApplyPlan plan = [&] { ApplyOptions o; o.profile_names = o.adopt_profile_names = true; return PlanApply(view, Published::Parse(mac.record), host.Nodes(), o); }();
  Check(plan.actions.empty(), "nothing is planned for a Profile that is not covered");
  Check(!NameSynced(mac, "pa") && Find(&mac.snap, "pa")->name == "This Mac's name for it", "so it is neither renamed nor marked");
}

}  // namespace

int main() {
  AUnionRemovesNothing();
  WithoutABaselineTheMacWins();
  TheStarterSpaceBecomesTheHubsFirst();
  ABaselineChangesNothingTwice();
  ATrashedNodeComesBack();
  AnActorOverride();
  TheProfileTextIsTheHubs();
  AReleaseSendsNoTrash();
  ALinkedMacNeverWritesAProfile();
  ARefusedProfileDoesNotStopTheOthers();
  PlacedByNamesTheDevice();
  AProfileNameIsSyncedBothWays();
  AnOlderLinkNeverPushesItsStaleName();
  ARenameSinceTheLinkIsSent();
  AProfileWithNoWindowKeepsItsName();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
