// Copyright 2026 Crescent Authors. MIT License.
// The choices phone sync makes about what the browser has (crescent/phone_sync_collect.h): where each pin, folder and Space goes, in what order, under what id, what a pin is called, a
// Profile with no Space yet, and what tells two snapshots apart. The snapshots it makes are also given to the publisher's planner, which must find nothing in them to skip. Synthetic values.
#include <stdio.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include <native/core/sync/hub.h>
#include "crescent/kept_pins.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/moving_in.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/profile_id_file.h"
#include "crescent/phone_sync_files.h"
#include "crescent/phone_sync_gate.h"
#include "crescent/phone_sync_strip.h"

#if BUILDFLAG(IS_POSIX)
#include <unistd.h>
#endif

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

using namespace crescent::phone_sync;
using crescent::sync::PublishNode;
using crescent::sync::PublishSnapshot;

const PublishNode* Find(const PublishSnapshot& s, const std::string& id) {
  for (const PublishNode& n : s.nodes) {
    if (n.id == id) return &n;
  }
  return nullptr;
}

std::string Join(const std::vector<std::string>& v) {
  std::string out;
  for (const std::string& s : v) out += (out.empty() ? "" : ", ") + s.substr(s.find('_') == std::string::npos ? 0 : s.find('_') + 1);
  return out;
}

// The ids under one parent, in the order the snapshot lists them.
std::vector<std::string> Children(const PublishSnapshot& s, const std::string& parent) {
  std::vector<std::string> out;
  for (const PublishNode& n : s.nodes) {
    if (n.parent == parent) out.push_back(n.id);
  }
  return out;
}

const char kHome[] = "aaaaaaaa-0000-4000-8000-000000000001";
const char kWork[] = "aaaaaaaa-0000-4000-8000-000000000002";
const char kProfile[] = "11111111-1111-4111-8111-111111111111";

// The node id of a Space, folder or pin of a Profile.
std::string Id(const CollectedProfile& p, const std::string& raw) {
  return p.id + "_" + raw;
}

CollectedProfile Full() {
  CollectedProfile p;
  p.id = kProfile;
  p.name = "Personal";
  p.emoji = "P";
  p.spaces = {{kHome, "Home", "house"}, {kWork, "Work", ""}};
  p.folders = {{"f1", "Reading", kHome, "", std::nullopt, std::nullopt}, {"f2", "Later", kHome, "f1", std::nullopt, std::nullopt}};
  p.pins = {{"pin-1", "https://example.com/a", "A page", "", kHome, "", false},
            {"pin-2", "https://example.com/b", "B page", "My B", kHome, "f2", false},
            {"pin-3", "https://example.com/c", "C page", "", kWork, "", true}};
  return p;
}

void Mapping() {
  const CollectedProfile full = Full();
  PublishSnapshot s;
  AppendProfile(full, &s);
  const PublishNode* p = Find(s, kProfile);
  Check(p && p->type == "profile" && p->parent == "root" && p->name == "Personal" && p->icon == "P", "the Profile is a profile node with its name and emoji, under its own id");
  Check(s.covered.size() == 1 && s.covered.count(kProfile) == 1, "it is the Profile the snapshot speaks for");
  const PublishNode* home = Find(s, Id(full, kHome));
  Check(home && home->type == "space" && home->parent == kProfile && home->name == "Home" && home->icon == "house", "a Space is under the Profile, with its icon, its id made from the Profile's and its own");
  const PublishNode* f1 = Find(s, Id(full, "f1"));
  const PublishNode* f2 = Find(s, Id(full, "f2"));
  Check(f1 && f1->parent == Id(full, kHome) && f2 && f2->parent == Id(full, "f1"), "a folder is under its Space, a nested one under its folder");
  Check(Find(s, Id(full, "pin-1"))->parent == Id(full, kHome), "a pin is under its Space");
  Check(Find(s, Id(full, "pin-2"))->parent == Id(full, "f2"), "a pin in a folder is under the folder");
  Check(Find(s, Id(full, "pin-3"))->parent == std::string("fav:") + kProfile, "a Favorite is under its Profile's Favorites, whatever Space it keeps");
  Check(Find(s, Id(full, "pin-2"))->title == "My B" && Find(s, Id(full, "pin-1"))->title == "A page", "a pin is called what the person called it, or its page's title");
  Check(Find(s, Id(full, "pin-1"))->url == "https://example.com/a", "and its saved address");

  // What the planner makes of it: nothing is skipped, and every node is made.
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(s, crescent::sync::Published(), "phsync01");
  Check(plan.skipped.empty() && plan.ops == s.nodes.size(), "the planner skips nothing and makes every node");
}

void LocalWelcome() {
  CollectedProfile profile = Full();
  profile.folders.push_back({"guide", "Renamed guide", kHome, "f1",
                             std::nullopt, std::nullopt, /*local_welcome=*/true});
  profile.folders.push_back({"notes", "Notes", kHome, "guide",
                             std::nullopt, std::nullopt});
  profile.pins.push_back({"guide-start", "chrome://crescent-welcome/guide",
                          "Start here", "", kHome, "guide", false});
  profile.pins.push_back({"guide-moved", "chrome://crescent-welcome/guide#sync",
                          "Your sync Hub", "", kWork, "", false});
  profile.pins.push_back({"my-note", "https://example.com/note",
                          "My note", "", kHome, "guide", false});

  PublishSnapshot snapshot;
  AppendProfile(profile, &snapshot);
  Check(!Find(snapshot, Id(profile, "guide")) &&
            !Find(snapshot, Id(profile, "guide-start")) &&
            !Find(snapshot, Id(profile, "guide-moved")),
        "the built-in folder and guide links stay local after a rename or move");
  const auto* notes = Find(snapshot, Id(profile, "notes"));
  const auto* note = Find(snapshot, Id(profile, "my-note"));
  Check(notes && note && notes->parent == Id(profile, "f1") &&
            note->parent == Id(profile, "f1"),
        "user-created content in the local folder syncs under its shared parent");
}

void Fallbacks() {
  CollectedProfile p = Full();
  p.name = "  ";
  p.emoji = "";
  p.folders.push_back({"f3", "Lost parent", kWork, "gone", std::nullopt, std::nullopt});
  p.folders.push_back({"f4", "Lost space", "no-such-space", "", std::nullopt, std::nullopt});
  p.folders.push_back({"", "No id", "", "", std::nullopt, std::nullopt});
  p.pins.push_back({"pin-4", "https://example.com/d", "", "", "no-such-space", "no-such-folder", false});
  p.pins.push_back({"pin-1", "https://example.com/dup", "again", "", "", "", false});  // the same identity twice
  p.pins.push_back({"", "https://example.com/noid", "", "", "", "", false});
  p.pins.push_back({"pin-5", "https://example.com/e", "   ", "   ", "", "", false});
  PublishSnapshot s;
  AppendProfile(p, &s);
  const std::string first_space = Id(p, kHome);
  Check(Find(s, p.id)->name == "Profile" && Find(s, p.id)->icon.empty(), "a blank Profile name is Profile, with no emoji");
  Check(Find(s, Id(p, "f3"))->parent == Id(p, kWork), "a folder whose parent is not a folder is at the top of its Space");
  Check(Find(s, Id(p, "f4"))->parent == first_space, "a folder whose Space is not the Profile's is in its first Space");
  Check(Find(s, Id(p, "")) == nullptr, "a folder with no id is left out");
  Check(Find(s, Id(p, "pin-4"))->parent == first_space, "a pin whose folder and Space are not the Profile's is in its first Space");
  Check(Find(s, Id(p, "pin-4"))->title.empty() && Find(s, Id(p, "pin-5"))->title.empty(), "a pin with no name and no title (or blank ones) has none: its title is not known");
  size_t pin1 = 0;
  for (const PublishNode& n : s.nodes) if (n.id == Id(p, "pin-1")) ++pin1;
  Check(pin1 == 1 && Find(s, Id(p, "pin-1"))->url == "https://example.com/a", "the same identity twice is one pin, the first");
}

// A pin an import made says so to the publisher; one the person made does not, a page imported as a Today tab and then pinned included.
void ImportedPins() {
  base::ListValue nodes;
  auto node = [&nodes](const char* id, const char* kind, const char* category, const char* brought) {
    base::DictValue d = base::DictValue().Set("id", id).Set("kind", kind).Set("category", category);
    if (brought) d.Set("imported_category", brought);
    nodes.Append(std::move(d));
  };
  node("saved", "tab", "saved", nullptr);
  node("favorite", "tab", "favorite", nullptr);
  node("repinned", "tab", "saved", "saved");
  node("today-then-pinned", "tab", "saved", "today");
  node("bookmark", "tab", "bookmark", nullptr);
  node("folder", "folder", "saved", nullptr);
  const base::DictValue library = base::DictValue().Set("nodes", std::move(nodes));
  CollectedProfile p;
  p.id = kProfile;
  p.name = "Personal";
  p.spaces = {{kHome, "Home", ""}};
  for (const char* id : {"saved", "favorite", "repinned", "today-then-pinned", "bookmark", "folder", "mine"}) {
    p.pins.push_back({id, std::string("https://example.com/") + id, id, "", kHome, "", std::string(id) == "favorite"});
  }
  MarkImportedPins(library, &p);
  PublishSnapshot s;
  AppendProfile(p, &s);
  for (const char* id : {"saved", "favorite", "repinned"}) Check(Find(s, Id(p, id)) && Find(s, Id(p, id))->imported, std::string(id) + " is the import's");
  for (const char* id : {"today-then-pinned", "bookmark", "folder", "mine"}) Check(Find(s, Id(p, id)) && !Find(s, Id(p, id))->imported, std::string(id) + " is the person's");
  const auto plan = crescent::sync::PlanPublish(s, crescent::sync::Published(), "br0wser1");
  size_t imports = 0;
  for (const auto& command : plan.commands) {
    if (crescent::sync::CanonicalJson(*command.Get("actor")).find("\"import\"") != std::string::npos) imports += command.Get("ops")->items().size();
  }
  Check(imports == 3, "three creations are published as the import's: " + std::to_string(imports));
  CollectedProfile none = p;
  MarkImportedPins(base::DictValue(), &none);
  Check(!none.pins.empty() && none.pins.front().imported, "(with no library nothing is marked anew)");
}

// A title that is not known (an unloaded pin has not got its page's yet) is not an empty one: the planner keeps the one the Hub has, and uses the address when there is none.
void UnknownTitles() {
  CollectedProfile p;
  p.id = "66666666-6666-4666-8666-666666666666";
  p.name = "Titles";
  p.spaces = {{kHome, "Home", ""}};
  p.pins = {{"known", "https://example.com/known", "Known title", "", kHome, "", false}, {"fresh", "https://example.com/fresh", "", "", kHome, "", false}};
  // What the browser gives as the title of a page that has not loaded: its address, without the scheme and the trailing slash.
  CollectedProfile q = p;
  q.pins = {{"a", "http://127.0.0.1:18765/pin.html", "127.0.0.1:18765/pin.html", "", kHome, "", false},
            {"b", "https://example.com/", "example.com", "", kHome, "", false},
            {"c", "https://www.example.com/a/b", "example.com/a/b", "", kHome, "", false},
            {"d", "https://example.com/d", "https://example.com/d", "", kHome, "", false},
            {"e", "https://example.com/e", "Example E", "", kHome, "", false},
            {"f", "https://example.com/f", "example.com/other", "", kHome, "", false}};
  PublishSnapshot addresses;
  AppendProfile(q, &addresses);
  Check(Find(addresses, Id(q, "a"))->title.empty() && Find(addresses, Id(q, "b"))->title.empty() && Find(addresses, Id(q, "c"))->title.empty() && Find(addresses, Id(q, "d"))->title.empty(),
        "an address shown as a title (without its scheme, its trailing slash, its www) is not a title");
  Check(Find(addresses, Id(q, "e"))->title == "Example E" && Find(addresses, Id(q, "f"))->title == "example.com/other", "a title is kept, even one that looks like an address of another page");
  PublishSnapshot s;
  AppendProfile(p, &s);
  const crescent::sync::PublishPlan first = crescent::sync::PlanPublish(s, crescent::sync::Published(), "phsync01");
  auto title_of = [](const crescent::sync::Published& record, const std::string& id) { return crescent::sync::ParseJson(record.entries.at(id).content).Get("title")->as_string(); };
  Check(title_of(first.after, Id(p, "known")) == "Known title" && title_of(first.after, Id(p, "fresh")) == "https://example.com/fresh", "a pin whose title is not known is called by its address the first time");
  // After a restart the same pins are unloaded: no title for either.
  p.pins[0].title.clear();
  PublishSnapshot t;
  AppendProfile(p, &t);
  const crescent::sync::PublishPlan second = crescent::sync::PlanPublish(t, first.after, "phsync01");
  Check(second.ops == 0, "when it is not known again nothing is sent: the title the Hub has is kept, not overwritten by the address");
  p.pins[0].title = "A new title";
  PublishSnapshot u;
  AppendProfile(p, &u);
  const crescent::sync::PublishPlan third = crescent::sync::PlanPublish(u, first.after, "phsync01");
  Check(third.ops == 1, "and a title that is known and changed is sent");
}

void NoSpacesYet() {
  CollectedProfile p;
  p.id = "22222222-2222-4222-8222-222222222222";
  p.name = "Fresh";
  p.pins = {{"p1", "https://example.com/1", "One", "", "", "", false}, {"p2", "https://example.com/2", "Two", "", "ignored-space", "", false}, {"p3", "https://example.com/3", "Three", "", "", "", true}};
  p.folders = {{"fx", "Folder", "", "", std::nullopt, std::nullopt}};
  p.tabs = {{"x1", "https://example.com/x1", "X", "", 1}};
  PublishSnapshot s;
  s.open_tabs = true;
  AppendProfile(p, &s);
  // A Profile with no Space is the Profile and its Favorites, and nothing else: no Home is made up for what is not in a Space (a second computer once made it a real Space of its own, in a Profile the person had
  // emptied: 2026-12-14), and a pin, a folder or an open page that is in no Space is not published.
  const std::string home = MadeUpHomeId(p.id);
  Check(Find(s, p.id) && !Find(s, home) && s.made_up_spaces.empty(), "a Profile with no Space has no Home made up for it");
  Check(!Find(s, Id(p, "p1")) && !Find(s, Id(p, "p2")) && !Find(s, Id(p, "fx")) && !Find(s, Id(p, "x1")), "and what is in no Space (pins, a folder, an open page) is not published");
  Check(Find(s, Id(p, "p3")) && Find(s, Id(p, "p3"))->parent == "fav:" + p.id, "a Favorite is the Profile's and is published");
  Check(s.nodes.size() == 2, "the Profile and its Favorite are all of it");
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(s, crescent::sync::Published(), "phsync01");
  Check(plan.skipped.empty(), "the planner takes it");
  // The registry gets its first real Space later: the pins that were not published are, under it.
  CollectedProfile later = p;
  later.spaces = {{"aaaaaaaa-0000-4000-8000-000000000009", "Home", ""}};
  PublishSnapshot t;
  AppendProfile(later, &t);
  Check(Find(t, Id(later, "p1")) && Find(t, Id(later, "p1"))->parent == Id(later, "aaaaaaaa-0000-4000-8000-000000000009") && !Find(t, home), "with a Space, its pins and folder are published under it");
}

// The Profile's last Space deleted: it goes to the Trash and nothing takes its place, and a Home an older build made up is left alone on the Hub (it is not claimed any more, and nothing trashes it).
void AnEmptiedProfileHasNoHome() {
  const std::string profile = "44444444-4444-4444-8444-444444444444";
  const std::string home = MadeUpHomeId(profile);
  CollectedProfile empty;
  empty.id = profile;
  empty.name = "Emptied";
  CollectedProfile had = empty;
  had.spaces = {{"aaaaaaaa-0000-4000-8000-000000000009", "Only", ""}};
  PublishSnapshot before;
  AppendProfile(had, &before);
  crescent::sync::Published record = crescent::sync::PlanPublish(before, crescent::sync::Published(), "phsync01").after;
  CollectedProfile gone = empty;
  PublishSnapshot after;
  AppendProfile(gone, &after, nullptr, /*covered=*/true);
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(after, record, "phsync01");
  size_t creates = 0, trashes = 0;
  for (const crescent::sync::Json& c : plan.commands) {
    for (const crescent::sync::Json& op : c.Get("ops")->items()) {
      creates += op.Get("op")->as_string() == "node.create";
      trashes += op.Get("op")->as_string() == "node.trash";
    }
  }
  Check(!Find(after, home) && creates == 0 && trashes == 1, "deleting the last Space sends the Space to the Trash and makes nothing: no Home for another computer to turn into a Space");
  // A Home an older build published (it is in the record): the Profile is empty now, and the Home is neither listed nor trashed.
  crescent::sync::PublishSnapshot old_snapshot;
  crescent::sync::PublishNode old_profile, old_home;
  old_profile.id = profile; old_profile.type = "profile"; old_profile.parent = "root"; old_profile.name = "Emptied";
  old_home.id = home; old_home.type = "space"; old_home.parent = profile; old_home.name = "Home";
  old_snapshot.nodes = {old_profile, old_home};
  old_snapshot.covered = {profile};
  crescent::sync::Published old_record = crescent::sync::PlanPublish(old_snapshot, crescent::sync::Published(), "phsync01").after;
  const crescent::sync::PublishPlan stopped = crescent::sync::PlanPublish(after, old_record, "phsync01");
  size_t stopped_trashes = 0;
  for (const crescent::sync::Json& c : stopped.commands) {
    for (const crescent::sync::Json& op : c.Get("ops")->items()) stopped_trashes += op.Get("op")->as_string() == "node.trash";
  }
  Check(stopped_trashes == 0 && stopped.released.contains(home), "a Home an older build made up is not trashed when the browser stops listing it: the record lets go of it");
}

// A joined Mac's stand-in Space (workspace_registry.h: kSpaceStandInKey) is not published until something of the person's is in it, so that a Mac that joins a Profile the Hub has no Space in does not make one.
void AStandInSpaceIsNotPublishedUntilClaimed() {
  CollectedProfile p;
  p.id = "66666666-6666-4666-8666-666666666666";
  p.name = "Joined";
  const std::string space = "cccccccc-0000-4000-8000-000000000001";
  p.spaces = {{space, "Home", "", /*stand_in=*/true}};
  PublishSnapshot unclaimed;
  AppendProfile(p, &unclaimed);
  Check(Find(unclaimed, p.id) && unclaimed.nodes.size() == 2 && unclaimed.stand_in_spaces.count(Id(p, space)) == 1, "a stand-in with nothing in it is a node the snapshot names as a stand-in (the publisher never sends it)");
  // The Hub's Profile got its first Space: the stand-in is bound to it (mac_sync.cc: BindStandIns) and is that Space from then on, so that what the Hub has there can be brought in.
  {
    NodeIds ids;
    ids.Keep(p.id, space, "hub-space");
    PublishSnapshot bound;
    AppendProfile(p, &bound, &ids);
    Check(Find(bound, "hub-space") && Find(bound, "hub-space")->type == "space" && bound.nodes.size() == 2, "a stand-in bound to a Space of the Hub is that Space");
  }
  // A pin of the person's in it makes it theirs, and it is published with the pin.
  auto pinned_profile = [](CollectedProfile copy) { return copy; };
  p.pins = {{"p1", "https://example.com/1", "One", "", space, "", false}};
  PublishSnapshot pinned;
  AppendProfile(p, &pinned);
  Check(Find(pinned, Id(p, space)) && Find(pinned, Id(p, "p1")) && Find(pinned, Id(p, "p1"))->parent == Id(p, space), "a pin in it makes it a Space of the Profile, published with the pin");
  // The pins the browser put into it because their own Space was lost (the kept pins come back into the first Space) are not the person's: they do not make it theirs. A pin made after that does.
  {
    CollectedProfile back = p;
    back.spaces[0].inherited_pins = {"p1"};
    Check(!StandInIsClaimed(back, back.spaces[0]), "a pin the browser carried into a stand-in does not claim it");
    PublishSnapshot carried;
    crescent::removals::Noted carried_noted;  // (displacement is told only when the deletions are noted: AppendProfile's `noted`)
    AppendProfile(back, &carried, nullptr, true, &carried_noted);
    Check(carried.stand_in_spaces.count(Id(back, space)) == 1 && carried.displaced.count(Id(back, "p1")) == 1, "and it stays a stand-in, and the pin in it is displaced (it is not where the Hub has it)");
    back.pins.push_back({"p2", "https://example.com/2", "Two", "", space, "", false});
    Check(StandInIsClaimed(back, back.spaces[0]), "a pin the person made in it does");
    // A pin of a restored window whose own Space is not here is only shown in the stand-in (window_pins.cc: CollectPins): it does not claim it either, and it is displaced.
    CollectedProfile shown = back;
    shown.pins.back().put_elsewhere = true;
    Check(!StandInIsClaimed(shown, shown.spaces[0]), "a pin that is only shown in it, its own Space being gone, does not");
  }
  // An open web tab in an unclaimed stand-in is neither published under it nor under another Space, and does not claim it.
  {
    const std::string other_space = "cccccccc-0000-4000-8000-000000000002";
    CollectedProfile two = p;
    two.pins.clear();
    two.spaces = {{space, "Home", "", true}, {other_space, "Work", "", false}};
    two.tabs = {{"t1", "https://example.com/t1", "T1", space, 1}, {"t2", "https://example.com/t2", "T2", other_space, 1}};
    PublishSnapshot with_tabs;
    with_tabs.open_tabs = true;
    AppendProfile(two, &with_tabs);
    Check(with_tabs.stand_in_spaces.count(Id(two, space)) == 1 && !Find(with_tabs, Id(two, "t1")), "a tab open in an unclaimed stand-in is not published, nor moved under another Space");
    Check(Find(with_tabs, Id(two, "t2")) && Find(with_tabs, Id(two, "t2"))->parent == "today:" + Id(two, other_space), "a tab of a real Space is");
  }
  // Welcome's own guide pin and its folder are the browser's, not the person's: they do not promote a stand-in.
  CollectedProfile guide = p;
  guide.pins = {{"g1", "chrome://crescent-welcome/guide", "Guide", "", space, "", false}};
  guide.folders = {{"wf", "Welcome", space, "", std::nullopt, std::nullopt, /*local_welcome=*/true}};
  PublishSnapshot with_guide;
  AppendProfile(guide, &with_guide);
  Check(with_guide.stand_in_spaces.count(Id(guide, space)) == 1 && !StandInIsClaimed(guide, guide.spaces[0]), "Welcome's guide pin and folder do not make a stand-in a Space");
  Check(StandInIsClaimed(pinned_profile(p), p.spaces[0]), "a pin of the person's does (the one helper both the snapshot and the reader use)");
  // A folder too; a Favorite does not (it is the Profile's).
  CollectedProfile folder = p;
  folder.pins.clear();
  folder.folders = {{"fx", "Folder", space, "", std::nullopt, std::nullopt}};
  PublishSnapshot with_folder;
  AppendProfile(folder, &with_folder);
  Check(Find(with_folder, Id(folder, space)) != nullptr, "a folder in it does too");
  CollectedProfile favorite = p;
  favorite.pins = {{"f1", "https://example.com/f", "Fav", "", "", "", true}};
  PublishSnapshot with_favorite;
  AppendProfile(favorite, &with_favorite);
  Check(with_favorite.stand_in_spaces.count(Id(favorite, space)) == 1 && !IsRealSpace(with_favorite, *Find(with_favorite, Id(favorite, space))) && Find(with_favorite, Id(favorite, "f1")),
        "a Favorite does not: the stand-in stays a stand-in (a node the publisher never sends, and no real Space), the Favorite is the Profile's");
  // Both readers (the open window's and the Preferences file's) read a registry record with this one function, so the live path does not publish the untouched starter either.
  {
    base::DictValue record;
    record.Set("id", space);
    record.Set("name", "Home");
    record.Set("standin", true);
    const CollectedSpace read = CollectedSpaceOf(record);
    Check(read.id == space && read.name == "Home" && read.stand_in, "a record with the flag is read as a stand-in by the one reader both paths use");
    record.Remove("standin");
    record.Set("icon", "x");
    const CollectedSpace plain = CollectedSpaceOf(record);
    Check(!plain.stand_in && plain.icon == "x", "and without it as a Space");
  }
  // Read from a registry (a Profile with no window): the flag is read, and a rename that takes it off is a Space.
  const std::string head = std::string("{\"crescent\":{\"profile_id\":\"") + p.id + "\",";
  const std::optional<CollectedProfile> standin = ParseWindowlessProfile(head + "\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"" + space + "\",\"name\":\"Home\",\"standin\":true}]}}}", "x");
  Check(standin && standin->spaces.size() == 1 && standin->spaces[0].stand_in, "a registry record with the flag is read as a stand-in");
  const std::optional<CollectedProfile> named = ParseWindowlessProfile(head + "\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"" + space + "\",\"name\":\"Reading\"}]}}}", "x");
  Check(named && !named->spaces[0].stand_in, "one the person renamed (the flag is gone) is a Space");
}

// A real Space of the browser that is bound to the Hub's "home-<profile>" is noted in the snapshot, so that its deletion by the person is a deletion; nothing else is.
void BoundHomesAreNoted() {
  const std::string profile = "55555555-5555-4555-8555-555555555555";
  const std::string home = MadeUpHomeId(profile);
  CollectedProfile p;
  p.id = profile;
  p.name = "Bound";
  p.spaces = {{"bbbbbbbb-0000-4000-8000-000000000001", "Home", ""}};
  NodeIds none;
  PublishSnapshot unbound;
  AppendProfile(p, &unbound, &none, true);
  Check(unbound.bound_homes.empty(), "a Profile whose Space is not bound to the Home's id notes nothing");
  NodeIds bound;
  bound.Keep(profile, "bbbbbbbb-0000-4000-8000-000000000001", home);
  PublishSnapshot snapshot;
  AppendProfile(p, &snapshot, &bound, true);
  Check(snapshot.bound_homes == std::set<std::string>({home}) && Find(snapshot, home) && Find(snapshot, home)->type == "space", "a Space bound to it is published under that id and noted");
  // Bound, and deleted (the Profile has no Space now): it is still noted, and the publisher sends the Hub's node to the Trash.
  crescent::sync::Published record = crescent::sync::PlanPublish(snapshot, crescent::sync::Published(), "phsync01").after;
  CollectedProfile gone = p;
  gone.spaces.clear();
  PublishSnapshot after;
  AppendProfile(gone, &after, &bound, true);
  Check(after.bound_homes == std::set<std::string>({home}), "noted after it is deleted");
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(after, record, "phsync01");
  size_t trashes = 0;
  for (const crescent::sync::Json& c : plan.commands) {
    for (const crescent::sync::Json& op : c.Get("ops")->items()) trashes += op.Get("op")->as_string() == "node.trash";
  }
  Check(trashes == 1 && plan.released.empty(), "and its deletion goes to the Hub's Trash");
}

void TwoProfiles() {
  PublishSnapshot s;
  AppendProfile(Full(), &s);
  CollectedProfile second;
  second.id = "33333333-3333-4333-8333-333333333333";
  second.name = "Work";
  AppendProfile(second, &s);
  Check(s.covered.size() == 2, "both Profiles are covered");
  CollectedProfile none;
  AppendProfile(none, &s);
  Check(s.covered.size() == 2 && s.nodes.size() > 0, "a Profile with no id is left out and not covered");
}

// One source imported into two Profiles gives both the same Space, folder and pin ids: each is published under its own Profile's id, and neither is taken for the other's copy.
void TheSameIdsInTwoProfiles() {
  auto make = [](const char* id) {
    CollectedProfile p;
    p.id = id;
    p.name = "Imported";
    p.spaces = {{"same-space", "Imported Space", ""}};
    p.folders = {{"same-folder", "Imported Folder", "same-space", "", std::nullopt, std::nullopt}};
    p.pins = {{"same-pin", "https://example.com/imported", "Imported page", "", "same-space", "same-folder", false}, {"same-fav", "https://example.com/fav", "Fav", "", "same-space", "", true}};
    return p;
  };
  const CollectedProfile a = make("aaaaaaaa-1111-4111-8111-aaaaaaaaaaaa");
  const CollectedProfile b = make("bbbbbbbb-2222-4222-8222-bbbbbbbbbbbb");
  PublishSnapshot s;
  AppendProfile(a, &s);
  AppendProfile(b, &s);
  std::map<std::string, int> seen;
  for (const PublishNode& n : s.nodes) ++seen[n.id];
  bool unique = true;
  for (const auto& [id, count] : seen) unique = unique && count == 1;
  Check(unique && s.nodes.size() == 2 * 5, "no id is in the snapshot twice: both Profiles' nodes are all there (" + std::to_string(s.nodes.size()) + " nodes)");
  Check(Find(s, Id(a, "same-pin"))->parent == Id(a, "same-folder") && Find(s, Id(b, "same-pin"))->parent == Id(b, "same-folder"), "each pin is in its own Profile's folder");
  Check(Find(s, Id(b, "same-space"))->parent == b.id, "and each Space under its own Profile");
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(s, crescent::sync::Published(), "phsync01");
  Check(plan.skipped.empty() && plan.ops == s.nodes.size(), "the planner skips nothing (it would have skipped the second copy as a duplicate)");
}

// The folders and pins of one list are in the order the sidebar shows them (crescent/sidebar_outline.h).
void TheOrderOfAList() {
  CollectedProfile p;
  p.id = "44444444-4444-4444-8444-444444444444";
  p.name = "Ordered";
  p.spaces = {{kHome, "Home", ""}};
  auto pin = [](const char* id) { return CollectedPin{id, std::string("https://example.com/") + id, id, "", kHome, "", false}; };
  p.pins = {pin("A"), pin("B"), pin("C")};
  CollectedFolder before_b{"F", "Before B", kHome, "", std::string("B"), std::nullopt};
  CollectedFolder after_all{"G", "After all", kHome, "", std::string(), std::nullopt};
  CollectedFolder at_slot_1{"H", "At slot 1", kHome, "", std::nullopt, 1};
  CollectedFolder unplaced{"U", "Unplaced", kHome, "", std::nullopt, std::nullopt};
  p.folders = {unplaced, before_b, after_all, at_slot_1};
  PublishSnapshot s;
  AppendProfile(p, &s);
  const std::vector<std::string> want = {Id(p, "U"), Id(p, "A"), Id(p, "F"), Id(p, "H"), Id(p, "B"), Id(p, "C"), Id(p, "G")};
  // A folder with no place is at the top of a Space; one before B (and one at slot 1, which is before B) come in record order before B; one after every pin is last.
  Check(Children(s, Id(p, kHome)) == want, "a Space's list: the unplaced folder first, folders before the pin they are placed before, the folder after every pin last; got [" + Join(Children(s, Id(p, kHome))) + "]");

  // Inside a folder an unplaced folder comes after the folder's pins.
  CollectedProfile q;
  q.id = "55555555-5555-4555-8555-555555555555";
  q.name = "Nested";
  q.spaces = {{kHome, "Home", ""}};
  q.folders = {{"X", "Outer", kHome, "", std::nullopt, std::nullopt}, {"Y", "Inner", kHome, "X", std::nullopt, std::nullopt}};
  q.pins = {{"p1", "https://example.com/1", "1", "", kHome, "X", false}, {"p2", "https://example.com/2", "2", "", kHome, "X", false}};
  PublishSnapshot t;
  AppendProfile(q, &t);
  Check(Children(t, Id(q, "X")) == std::vector<std::string>({Id(q, "p1"), Id(q, "p2"), Id(q, "Y")}), "in a folder the unplaced folder is after the pins");

  // Moving a folder across pins changes the snapshot, and the planner moves only that folder.
  const crescent::sync::PublishPlan first = crescent::sync::PlanPublish(s, crescent::sync::Published(), "phsync01");
  CollectedProfile moved = p;
  moved.folders[1].before_pin = std::string("C");  // F: before C instead of before B
  PublishSnapshot s2;
  AppendProfile(moved, &s2);
  Check(SnapshotKey(s) != SnapshotKey(s2), "moving a folder across pins changes the snapshot");
  const crescent::sync::PublishPlan second = crescent::sync::PlanPublish(s2, first.after, "phsync01");
  Check(second.ops == 1, "and is one move");
}

// The order of Spaces changed and nothing else (a drag in the footer): the snapshot lists them in the new order, which is a change to send, and what is sent is one move.
void ReorderedSpaces() {
  const char kReading[] = "aaaaaaaa-0000-4000-8000-000000000003";
  CollectedProfile p = Full();
  p.spaces.push_back({kReading, "Reading", ""});
  CollectedProfile moved = p;
  moved.spaces = {p.spaces[2], p.spaces[0], p.spaces[1]};
  PublishSnapshot before, after;
  AppendProfile(p, &before);
  AppendProfile(moved, &after);
  const std::vector<std::string> order = {Id(p, kReading), Id(p, kHome), Id(p, kWork)};
  Check(Children(after, p.id) == order, "the Spaces are listed in the new order; got [" + Join(Children(after, p.id)) + "]");
  Check(SnapshotKey(before) != SnapshotKey(after) && SnapshotKey(before, false) != SnapshotKey(after, false), "a new order of Spaces alone changes the snapshot, and what has to hold still");

  PublishGate gate;
  int64_t now = 0;
  const auto sends = [&gate, &now](const PublishSnapshot& s) {
    for (int look = 0; look < 10; ++look, now += 5000) {
      if (gate.Observe(SnapshotKey(s), SnapshotKey(s, false), SnapshotKey(s, false, false), now) == PublishGate::Look::kSend) {
        gate.Done(false, 0, false);
        return true;
      }
    }
    return false;
  };
  Check(sends(before) && !sends(before), "the first state is sent once");
  Check(sends(after) && !sends(after), "and the new order once");

  const crescent::sync::PublishPlan first = crescent::sync::PlanPublish(before, crescent::sync::Published(), "phsync01");
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(after, first.after, "phsync01");
  std::vector<std::string> ops;
  for (const crescent::sync::Json& c : plan.commands) {
    for (const crescent::sync::Json& op : c.Get("ops")->items()) ops.push_back(op.Get("op")->as_string() + " " + op.Get("id")->as_string());
  }
  Check(plan.skipped.empty() && ops == std::vector<std::string>({"node.move " + Id(p, kReading)}), "one move, of the Space that was dragged");
  std::vector<std::pair<std::string, std::string>> placed;
  for (const std::string& id : order) placed.push_back({plan.after.entries.at(id).pos, id});
  Check(std::is_sorted(placed.begin(), placed.end()), "the places sent are in the new order");
  Check(crescent::sync::PlanPublish(after, plan.after, "phsync01").commands.empty(), "and nothing more is sent after it");

  // A Profile with no window is listed from its registry, in the registry's order.
  base::ListValue spaces;
  for (const CollectedSpace& space : moved.spaces) spaces.Append(base::DictValue().Set("id", space.id).Set("name", space.name));
  const base::DictValue registry = base::DictValue().Set("version", 1).Set("spaces", std::move(spaces));
  const std::optional<CollectedProfile> asleep = ProfileFromRegistry(p.id, p.name, p.emoji, &registry);
  PublishSnapshot listed;
  if (asleep) AppendProfile(*asleep, &listed, nullptr, /*covered=*/false);
  Check(Children(listed, p.id) == order, "and so is one with no window");
}

void Keys() {
  CollectedProfile base = Full();
  base.pins.push_back({"pin-4", "https://example.com/4", "Four", "", kHome, "", false});  // in the same list as pin-1
  PublishSnapshot a, b, c, d, e, f, g;
  AppendProfile(base, &a);
  AppendProfile(base, &b);
  CollectedProfile changed = base;
  changed.pins[0].title = "Another title";
  AppendProfile(changed, &c);
  CollectedProfile reordered = base;
  std::swap(reordered.pins[0], reordered.pins[3]);  // pin-1 and pin-4 swap places in one list
  AppendProfile(reordered, &d);
  Check(SnapshotKey(a) == SnapshotKey(b), "the same snapshot has the same key");
  Check(SnapshotKey(a) != SnapshotKey(c), "a changed title changes it");
  Check(SnapshotKey(a) != SnapshotKey(d), "so does the order of the pins of a list");
  e = a;
  e.covered.insert("another");
  Check(SnapshotKey(a) != SnapshotKey(e), "and a different set of Profiles");

  // The structure key does not move with a page title, and does with everything else.
  Check(SnapshotKey(a, false) == SnapshotKey(c, false), "a page title does not change the structure key");
  Check(SnapshotKey(a, false) != SnapshotKey(d, false), "the order of the pins does");
  CollectedProfile renamed = base;
  renamed.folders[0].name = "Renamed";
  AppendProfile(renamed, &f);
  Check(SnapshotKey(a, false) != SnapshotKey(f, false), "and a folder's name");
  CollectedProfile new_pin = base;
  new_pin.pins.push_back({"pin-9", "https://example.com/9", "Nine", "", kHome, "", false});
  AppendProfile(new_pin, &g);
  Check(SnapshotKey(a, false) != SnapshotKey(g, false), "and a pin made");
}

// The open Today tabs (docs/device-open-tabs.md): which become nodes, where, in what order, under what id, and what the planner does with them.
void OpenTabs() {
  CollectedProfile p = Full();
  p.tabs = {{"ta", "https://example.com/ta", "Tab A", kHome, 30},
            {"tb", "https://example.com/tb", "Tab B", kWork, 20},
            {"tc", "https://example.com/tc", "", "not-a-space-of-this-profile", 10},  // no title yet; a Space the Profile does not have
            {"pin-1", "https://example.com/a", "A page", kHome, 5},                  // the identity of a pin: the pin is the node
            {"td", "https://example.com/td", "example.com/td", kHome, 1},            // a title that is the address
            {"ta", "https://example.com/again", "Again", kHome, 0},                  // a second of one identity
            {"", "https://example.com/none", "No identity", kHome, 0}};
  PublishSnapshot s;
  s.open_tabs = true;
  s.device_name = "Computer";
  s.device_platform = "macos";
  AppendProfile(p, &s);
  const PublishNode* ta = Find(s, Id(p, "ta"));
  Check(ta && ta->type == "tab" && ta->parent == "today:" + Id(p, kHome) && ta->url == "https://example.com/ta" && ta->title == "Tab A" && ta->viewed_ms == 30, "a tab is a tab node under its Space's Today, with its address, title and when it was last in front");
  const PublishNode* tb = Find(s, Id(p, "tb"));
  Check(tb && tb->parent == "today:" + Id(p, kWork), "a tab of another Space is under that Space's Today");
  const PublishNode* tc = Find(s, Id(p, "tc"));
  Check(tc && tc->parent == "today:" + Id(p, kHome) && tc->title.empty(), "a tab of a Space the Profile does not have is in its first Space, and a title not known is left empty");
  Check(Find(s, Id(p, "td")) && Find(s, Id(p, "td"))->title.empty(), "a title that is only the address is not a title");
  Check(Find(s, Id(p, "pin-1")) && Find(s, Id(p, "pin-1"))->type == "pin", "a tab with a pin's identity is not a second node: the pin stays the one");
  // The title a tab made from a pin holds (#334 round 15): its page has not loaded, and the title it kept is the pin's. It is a real title and is published; only the address (formatted as the
  // browser shows a page with no title) or nothing is no title.
  Check(TitleUnlessAddress("Alpha travel notes", "127.0.0.1:8411/alpha.html") == "Alpha travel notes", "the title a tab made from a pin holds is published while its page has not loaded");
  Check(TitleUnlessAddress("127.0.0.1:8411/alpha.html", "127.0.0.1:8411/alpha.html").empty(), "the address shown as a title is no title");
  Check(TitleUnlessAddress("", "127.0.0.1:8411/alpha.html").empty(), "no title is no title");
  {
    CollectedProfile q = Full();
    q.tabs = {{"made-from-pin", "http://127.0.0.1:8411/alpha.html", TitleUnlessAddress("Alpha travel notes", "127.0.0.1:8411/alpha.html"), kHome, 7}};
    PublishSnapshot t;
    t.open_tabs = true;
    AppendProfile(q, &t);
    const PublishNode* made = Find(t, Id(q, "made-from-pin"));
    Check(made && made->title == "Alpha travel notes" && made->url == "http://127.0.0.1:8411/alpha.html", "a tab made from a pin is a node that carries the pin's title, not its address");
  }
  size_t nodes_of_ta = 0;
  for (const PublishNode& n : s.nodes) nodes_of_ta += n.id == Id(p, "ta");
  Check(nodes_of_ta == 1 && Find(s, Id(p, "")) == nullptr, "one tab of an identity, and none without one");
  Check(Children(s, "today:" + Id(p, kHome)) == std::vector<std::string>({Id(p, "ta"), Id(p, "tc"), Id(p, "td")}), "the tabs of a Space are in the order they were collected");
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(s, crescent::sync::Published(), "phsync01");
  Check(plan.skipped.empty(), "the planner skips none of them");

  // A Profile with no Space yet: its tabs are under the made-up Home's Today.
  CollectedProfile none;
  none.id = kProfile;
  none.name = "Plain";
  none.tabs = {{"x1", "https://example.com/x1", "X", "", 1}};
  PublishSnapshot made_up;
  made_up.open_tabs = true;
  AppendProfile(none, &made_up);
  Check(!Find(made_up, Id(none, "x1")) && !Find(made_up, MadeUpHomeId(kProfile)), "with no Space yet an open page is not published, and no Home is made up for it");

  // A Space a phone made has the Hub id the phone gave it: the tabs go under that one.
  NodeIds ids;
  ids.Keep(kProfile, kWork, "PHONE-MADE-SPACE");
  PublishSnapshot phone;
  phone.open_tabs = true;
  AppendProfile(p, &phone, &ids);
  Check(Find(phone, Id(p, "tb")) && Find(phone, Id(p, "tb"))->parent == "today:PHONE-MADE-SPACE", "a tab is under the Hub's id of its Space");

  // A Profile that is listed and not read has no tabs here, and says whether its last window was closed.
  PublishSnapshot unread;
  unread.open_tabs = true;
  AppendProfile(p, &unread, nullptr, /*covered=*/false);
  Check(Find(unread, Id(p, "ta")) == nullptr && unread.no_open_tabs.empty(), "a Profile that is not read gives no tabs and is not said to have none");
  CollectedProfile closed = p;
  closed.closed_all_windows = true;
  PublishSnapshot gone;
  gone.open_tabs = true;
  AppendProfile(closed, &gone, nullptr, /*covered=*/false);
  Check(gone.covered.empty() && gone.no_open_tabs == std::set<std::string>({kProfile}) && Find(gone, Id(p, "ta")) == nullptr, "one whose last window was closed has none open, and is still not covered");
  PublishSnapshot read;
  read.open_tabs = true;
  AppendProfile(closed, &read, nullptr, /*covered=*/true);
  Check(read.no_open_tabs.empty(), "a Profile that is read is never said to have none");

  // A tab and the pin it becomes (Cmd+D) have one id, so the planner moves the node and never closes one and makes another.
  PublishSnapshot before, after;
  before.open_tabs = after.open_tabs = true;
  CollectedProfile open = Full();
  open.pins.clear();
  open.tabs = {{"x", "https://example.com/x", "X", kHome, 1}};
  AppendProfile(open, &before);
  CollectedProfile pinned = open;
  pinned.tabs.clear();
  pinned.pins = {{"x", "https://example.com/x", "X", "", kHome, "", false}};
  AppendProfile(pinned, &after);
  const PublishNode* as_tab = Find(before, Id(open, "x"));
  const PublishNode* as_pin = Find(after, Id(open, "x"));
  Check(as_tab && as_tab->type == "tab" && as_pin && as_pin->type == "pin" && as_tab->id == as_pin->id, "a tab and the pin it becomes have one id (the planner then moves the node: native/core/sync/test/publisher_test.cc, OpenTabsPinAndUnpin)");

  // What counts as a Profile that can be published at all: never an off-the-record one, a Guest's or a temporary one.
  Check(!ProfileMayBePublished(/*regular=*/false, false, false, false), "an incognito or Guest window is never read, so its tabs are never published");

  // The keys: an address is structure, a title and when the tab was last in front are not, and sharing and the name are.
  PublishSnapshot k1, k2, k3, k4, k5;
  CollectedProfile baseline = p;
  AppendProfile(baseline, &k1);
  k1.open_tabs = true;
  CollectedProfile retitled = baseline;
  retitled.tabs[0].title = "Another";
  retitled.tabs[0].viewed_ms = 999;
  AppendProfile(retitled, &k2);
  k2.open_tabs = true;
  CollectedProfile navigated = baseline;
  navigated.tabs[0].url = "https://example.com/elsewhere";
  AppendProfile(navigated, &k3);
  k3.open_tabs = true;
  k4 = k1;
  k4.device_name = "Study";
  k5 = k1;
  k5.open_tabs = false;
  Check(SnapshotKey(k1, false) == SnapshotKey(k2, false), "a tab's title and when it was last in front do not change the structure key");
  Check(SnapshotKey(k1) != SnapshotKey(k2), "a tab's title changes the whole key");
  Check(SnapshotKey(k1, false) != SnapshotKey(k3, false), "a tab's address is structure");
  {
    // More tabs than a Space may share: bringing a tab that was left out to the front changes which are sent, though no node changed.
    PublishSnapshot many;
    many.open_tabs = true;
    many.device_name = "Computer";
    many.device_platform = "macos";
    many.covered = {"p"};
    for (const std::vector<std::string>& group : {std::vector<std::string>{"p", "profile", "root"}, std::vector<std::string>{"s", "space", "p"}}) {
      PublishNode node;
      node.id = group[0];
      node.type = group[1];
      node.parent = group[2];
      many.nodes.push_back(node);
    }
    for (int i = 0; i < 205; ++i) {
      PublishNode tab;
      tab.id = "t" + std::to_string(i);
      tab.type = "tab";
      tab.parent = "today:s";
      tab.url = "https://example.com/" + std::to_string(i);
      tab.viewed_ms = 1000 + i;
      many.nodes.push_back(tab);
    }
    PublishSnapshot front = many;
    for (PublishNode& n : front.nodes) if (n.id == "t0") n.viewed_ms = 99999;  // an omitted tab comes to the front
    PublishSnapshot busy = many;
    for (PublishNode& n : busy.nodes) if (n.id == "t204") n.viewed_ms = 5000;  // a kept tab is used again: nothing changes in what is sent
    Check(SnapshotKey(many, false) != SnapshotKey(front, false) && SnapshotKey(many) != SnapshotKey(front), "an omitted tab brought to the front changes the key (the 200 most recent are what is sent)");
    Check(SnapshotKey(many, false) == SnapshotKey(busy, false), "a kept tab used again does not");
    // A saved page the Hub shows on a row is part of its size in what is sent (as in the plan): the 256 KiB budget is then spent, an older tab that fitted is out, and the key says so.
    PublishSnapshot paged = many;
    paged.open_tab_saved["t204"].capture_bytes = 300000;  // (more than the whole budget: the row cannot be sent at all while it has that page)
    Check(SnapshotKey(many, false) != SnapshotKey(paged, false) && SnapshotKey(many) != SnapshotKey(paged), "a saved page on the Hub that pushes a row out of the 256 KiB changes the key");
    const std::vector<std::string> kept_ids = crescent::sync::PublishedOpenTabIds(paged);
    Check(std::count(kept_ids.begin(), kept_ids.end(), "t204") == 0 && std::count(kept_ids.begin(), kept_ids.end(), "t4") == 1, "the newest row is out and the most recent tab that was left out is in");
    PublishSnapshot brought_to_front = paged;
    for (PublishNode& n : brought_to_front.nodes) if (n.id == "t0") n.viewed_ms = 99999;
    Check(SnapshotKey(paged, false) != SnapshotKey(brought_to_front, false), "and a tab brought to the front is still a change of what is sent");
  }
  Check(SnapshotKey(k1, false) != SnapshotKey(k4, false), "this computer's name is part of what is sent");
  Check(SnapshotKey(k1, false) != SnapshotKey(k5, false), "and so is whether it shares");
  // With sharing off the open tabs are no part of the key: a person browsing does not start a send that has nothing to send.
  PublishSnapshot off_a = k1, off_b = k3;
  off_a.open_tabs = off_b.open_tabs = false;
  Check(SnapshotKey(off_a) == SnapshotKey(off_b) && SnapshotKey(off_a, false) == SnapshotKey(off_b, false), "with sharing off an open tab's address and title are not in either key");
  PublishSnapshot gone_a = gone, gone_b = gone;
  gone_b.no_open_tabs.clear();
  Check(SnapshotKey(gone_a, false) != SnapshotKey(gone_b, false), "a Profile's last window closed is a change to send");
}

// The person's choice about sharing open tabs, and this computer's name (crescent/phone_sync_collect.h: ShareSettings).
void Sharing() {
  const std::optional<ShareSettings> none = ParseShareSettings("");
  Check(none && none->open_tabs && none->name.empty(), "with no file sharing is on, and the name is the default");
  const std::optional<ShareSettings> off = ParseShareSettings(SerializeShareSettings({false, "Study"}));
  Check(off && !off->open_tabs && off->name == "Study", "what was kept comes back: off, and the name");
  Check(!ParseShareSettings("{not json") && !ParseShareSettings("{\"open_tabs\":\"yes\"}") && !ParseShareSettings("{\"name\":5}"), "text that is not whole is not read as a choice");
  const std::optional<ShareSettings> partial = ParseShareSettings("{\"name\":\"Desk\"}");
  Check(partial && partial->open_tabs && partial->name == "Desk", "a file with no switch has sharing on");
  Check(ShownComputerName("") == "Computer" && ShownComputerName("   ") == "Computer" && ShownComputerName("Desk") == "Desk", "a blank name is Computer");
  Check(ShownComputerName("", "Study Mac mini") == "Study Mac mini" && ShownComputerName("  ", "Study Mac mini") == "Study Mac mini", "with no typed name the system's name for the computer is used");
  Check(ShownComputerName("Desk", "Study Mac mini") == "Desk", "a typed name goes before the system's");
  Check(SerializeShareSettings({true, "", "Study Mac mini"}) == SerializeShareSettings({true, ""}), "the system's name is never kept in the file");
  Check(ShownComputerName("Line one\nline two") == "Line one line two", "a name is one line");
  Check(ShownComputerName(std::string(100, 'a')).size() == 64, "and at most 64 bytes");
  PublishSnapshot on, disabled;
  SetOpenTabFields({true, "Desk"}, &on);
  SetOpenTabFields({false, "Desk"}, &disabled);
  Check(on.open_tabs && on.device_name == "Desk" && !on.device_platform.empty() && !disabled.open_tabs, "the snapshot speaks for open tabs exactly when the person shares them");
  PublishSnapshot unnamed;
  SetOpenTabFields({true, "", "Study Mac mini"}, &unnamed);
  Check(unnamed.device_name == "Study Mac mini", "the others are told the system's name when none is typed");
  Check(on.device_platform == "macos" || on.device_platform == "windows" || on.device_platform == "linux", "the platform is one of the three");
  std::map<std::string, crescent::sync::OpenTabSaved> pages;
  pages["t1"].capture_bytes = 1234;
  pages["t1"].hub_content = "{\"title\":\"Saved\",\"url\":\"https://example.com/\"}";
  PublishSnapshot looked, sent;
  SetOpenTabFields({true, "Desk"}, &looked, &pages);
  SetOpenTabFields({true, "Desk"}, &sent);
  Check(looked.open_tab_saved.size() == 1 && looked.open_tab_saved.at("t1").capture_bytes == 1234 && looked.open_tab_saved.at("t1").hub_content == pages.at("t1").hub_content && sent.open_tab_saved.empty(),
        "a look carries the saved titles and pages the Hub showed; a send, which the plan reads the Hub for, carries none");
  PublishSnapshot hidden;
  SetOpenTabFields({false, "Desk"}, &hidden, &pages);
  Check(hidden.open_tab_saved.empty(), "a look with sharing off copies no saved rows");
}

// The choice as the browser holds it while it runs (phone_sync_collect.h: ShareState): read once, and the person's choices after that are what counts.
// The compaction schedule (phone_sync_collect.h: CompactionClock): what failed or went only part of the way is neither done nor forgotten, and a restart keeps the age.
// What a look with no Profile covered still owes the Hub (phone_sync_collect.h: OwnTabsWithoutCoverage).
void OwnTabsCleanup() {
  using crescent::phone_sync::OwnTabsAction;
  using crescent::phone_sync::OwnTabsWithoutCoverage;
  //                          loaded sharing closed quit restoring
  Check(OwnTabsWithoutCoverage(true, true, true, false, false) == OwnTabsAction::kCloseClosed, "the last window of a Profile was closed: its tabs are closed on the Hub");
  Check(OwnTabsWithoutCoverage(true, true, false, false, false) == OwnTabsAction::kNone, "no window closed (none read yet): nothing is known, nothing is sent");
  Check(OwnTabsWithoutCoverage(true, false, false, false, false) == OwnTabsAction::kForget, "sharing off: the forget goes even with no Profile covered");
  Check(OwnTabsWithoutCoverage(true, false, true, false, false) == OwnTabsAction::kForget, "sharing off beats a closed window");
  Check(OwnTabsWithoutCoverage(true, true, true, true, false) == OwnTabsAction::kNone, "nothing at quit");
  Check(OwnTabsWithoutCoverage(true, false, false, true, false) == OwnTabsAction::kNone, "not even the forget at quit");
  Check(OwnTabsWithoutCoverage(true, true, true, false, true) == OwnTabsAction::kNone, "nothing while a Profile is restoring");
  Check(OwnTabsWithoutCoverage(true, false, false, false, true) == OwnTabsAction::kNone, "the forget waits for the restore too");
  Check(OwnTabsWithoutCoverage(false, false, true, false, false) == OwnTabsAction::kNone, "nothing before the choice is read");
}

// The schedule of the Hub's sweep of the files no node names (phone_sync_collect.h: FileSweepClock): soon after a start but not at once, then every six hours, only while the Hub serves and no move holds.
void FileSweepSchedule() {
  using crescent::phone_sync::FileSweepClock;
  using crescent::sync::kFileSweepEverySeconds;
  using crescent::sync::kFileSweepFirstSeconds;
  Check(kFileSweepFirstSeconds > 0 && kFileSweepFirstSeconds <= 30 * 60 && kFileSweepEverySeconds == 6 * 60 * 60 && FileSweepClock::kRetrySeconds < kFileSweepEverySeconds, "the schedule's constants: soon, then six hours, retries sooner");
  Check(crescent::sync::kUnusedFileGraceMs == 30LL * 24 * 60 * 60 * 1000, "the grace is 30 days");
  Check(crescent::sync::kFileSweepMaxStepMs == 2 * kFileSweepEverySeconds * 1000, "the Hub counts at most two schedule periods between two sweeps");
  FileSweepClock c;
  Check(!c.started() && !c.Due(1'000'000, true, false), "nothing is asked before the Hub has started");
  c.Start(1000);
  Check(!c.Due(1000, true, false), "not at once after a start");
  Check(!c.Due(1000 + kFileSweepFirstSeconds - 1, true, false) && c.Due(1000 + kFileSweepFirstSeconds, true, false), "but soon: kFileSweepFirstSeconds after it");
  Check(!c.Due(1000 + kFileSweepFirstSeconds, false, false), "not while the Hub does not serve");
  Check(!c.Due(1000 + kFileSweepFirstSeconds, true, true), "not while a move of the Hub holds");
  uint64_t ask = c.Asked();
  Check(c.in_flight() && !c.Due(1000 + 100 * kFileSweepEverySeconds, true, false), "no second ask while one is open");
  const int64_t t = 5000;
  Check(c.Answered(ask, true, t), "its answer is taken");
  Check(!c.in_flight() && !c.Due(t + kFileSweepEverySeconds - 1, true, false) && c.Due(t + kFileSweepEverySeconds, true, false), "after a sweep that worked: the next is six hours on");
  ask = c.Asked();
  c.Answered(ask, false, t + 7);
  Check(!c.Due(t + 7 + FileSweepClock::kRetrySeconds - 1, true, false) && c.Due(t + 7 + FileSweepClock::kRetrySeconds, true, false), "a sweep that failed or was refused is asked again after the retry time");
  const uint64_t stale = c.Asked();
  c.Start(90000);
  Check(!c.in_flight() && c.next_s() == 90000 + kFileSweepFirstSeconds, "a restart of the Hub counts again from the start, and forgets an open ask");
  // The answer of an ask made before the restart comes in late: it must not move the new first sweep to six hours on, nor free a new ask that is open.
  Check(!c.Answered(stale, true, 90100) && c.next_s() == 90000 + kFileSweepFirstSeconds, "an answer from before the restart is dropped, and the new first sweep stays");
  Check(c.Due(90000 + kFileSweepFirstSeconds, true, false), "and it is still due then");
  const uint64_t fresh = c.Asked();
  Check(!c.Answered(stale, false, 90200) && c.in_flight(), "nor does an old answer end the new ask");
  Check(c.Answered(fresh, true, 90300) && !c.in_flight() && c.next_s() == 90300 + kFileSweepEverySeconds, "the answer of the new ask does");
}

void Compaction() {
  using crescent::phone_sync::CompactionClock;
  const int64_t day = 24 * 60 * 60;
  CompactionClock c;
  Check(!c.Due(10000, 1000), "nothing is asked before the baselines are restored");
  c.Restore(/*checkpoint_s=*/1000, /*through=*/100, /*now_s=*/1000 + 3600);
  Check(c.checkpoint_s() == 1000, "the age baseline is the one the last run wrote down");
  Check(!c.Due(120, 1000 + 3600), "a few entries within the day are not due");
  Check(c.Due(100 + 500, 1000 + 3600), "500 new entries are due");
  Check(c.Due(101, 1000 + day), "one new entry is due after a day");
  Check(!c.Due(100, 1000 + 2 * day), "nothing changed: never due");
  // A restart that comes a day after the last compaction asks on the first look (the age is kept), not a day later.
  CompactionClock again;
  again.Restore(1000, 100, 1000 + day + 5);
  Check(again.Due(101, 1000 + day + 5), "the age survives a restart");
  // No file, no age: counts from now, and the Hub's own head baseline holds.
  CompactionClock fresh;
  fresh.Restore(0, 100, 5000);
  Check(fresh.checkpoint_s() == 5000 && !fresh.Due(101, 5000 + day - 1) && fresh.Due(101, 5000 + day), "no file: the day counts from now");
  // A failed call moves nothing: it is asked again after the retry time, with the day still counted from the last success.
  c.Asked(700, 5000);
  Check(!c.Due(800, 5001), "no second ask while one is open");
  Check(!c.Answered(/*ok=*/false, std::nullopt, 5002), "a failed answer does not move the age");
  Check(c.checkpoint_s() == 1000 && c.through() == 100 && c.outstanding(), "a failed call changes no baseline and stays owed");
  Check(!c.Due(800, 5000 + CompactionClock::kRetrySeconds - 1) && c.Due(800, 5000 + CompactionClock::kRetrySeconds), "it is asked again after the retry time");
  // Part of it (a device in use has not read that far): the head baseline moves to what was reached, the age does not, and the rest is owed.
  c.Asked(800, 6000);
  Check(!c.Answered(true, 750, 6001), "a partial compaction is not a full success");
  Check(c.through() == 750 && c.checkpoint_s() == 1000 && c.outstanding(), "a partial compaction moves the head baseline only");
  Check(c.Due(800, 6000 + CompactionClock::kRetrySeconds), "what is left is asked again");
  // The whole of it: the age moves, and nothing is owed.
  c.Asked(800, 7000);
  Check(c.Answered(true, 800, 7001), "a full compaction moves the age");
  Check(c.through() == 800 && c.checkpoint_s() == 7001 && !c.outstanding(), "a full compaction settles both baselines");
  Check(!c.Due(801, 7002) && c.Due(801, 7001 + day), "the day counts from the last success");
  // An answer with no number counts as reaching what was asked.
  c.Asked(900, 8000);
  Check(c.Answered(true, std::nullopt, 8001) && c.through() == 900, "an answer without the Hub's number reached what was asked");
  // A Hub that is restarted more often than daily, with a journal that stays short and no compaction yet: the first baseline is written down when it is made (Restore says so), and the
  // later starts read it, so that the day is counted from the first start and not from each.
  {
    const int64_t t0 = 100000;
    int64_t file = 0;  // compaction.json: nothing yet
    CompactionClock first;
    Check(first.Restore(file, 100, t0), "a start with no baseline makes one, and says it is to be written down");
    file = first.checkpoint_s();
    Check(file == t0, "the baseline is the first start");
    CompactionClock second;
    Check(!second.Restore(file, 100, t0 + 14 * 3600), "the second start reads the baseline: nothing new to write");
    Check(second.checkpoint_s() == t0 && !second.Due(101, t0 + 14 * 3600), "a day has not passed yet");
    CompactionClock third;
    Check(!third.Restore(file, 100, t0 + 28 * 3600), "and the third reads it too");
    Check(third.Due(101, t0 + 28 * 3600), "two restarts more than a day apart in all, and no compaction: it is due");
    CompactionClock never_restarted;
    never_restarted.Restore(0, 100, t0 + 28 * 3600);
    Check(!never_restarted.Due(101, t0 + 28 * 3600), "(a baseline that was never written would have started the day again)");
    CompactionClock future;
    Check(future.Restore(t0 + 5000, 100, t0), "a baseline from the future (the clock was set back) is a new one");
    Check(future.checkpoint_s() == t0, "which counts from now");
    // A compaction that worked replaces it.
    second.Asked(101, t0 + 28 * 3600);
    Check(second.Answered(true, 101, t0 + 28 * 3600 + 1) && second.checkpoint_s() == t0 + 28 * 3600 + 1, "a full compaction moves the baseline to the time it ended");
  }
}

// compaction.json at a start (phone_sync_collect.h: ReadCompactionBaseline): only a file that is missing is given a baseline; one that cannot be read is never replaced.
void CompactionFileCases() {
  using crescent::phone_sync::CompactionBaseline;
  using crescent::phone_sync::CompactionFile;
  using crescent::phone_sync::ReadCompactionBaseline;
  using crescent::phone_sync::WriteCompactionBaselineAfterSuccess;
  using crescent::phone_sync::WriteCompactionBaselineAtStart;
  const int64_t now = 1'800'000'000;
  auto state = [&](const std::optional<std::string>& text) { return ReadCompactionBaseline(text, now).file; };
  // Missing: no such file (ReadSyncFile says ""), the one case a baseline is written to at once.
  Check(state(std::string()) == CompactionFile::kMissing, "no file is missing");
  // Unreadable: an I/O error (or an empty file), text that is not JSON, JSON that is not an object with a number, a number out of range.
  Check(state(std::nullopt) == CompactionFile::kUnreadable, "a file that cannot be read is unreadable, not missing");
  for (const char* text : {"{", "not json", "[]", "17", "null", "{}", "{\"checkpoint\":\"1799999000\"}", "{\"checkpoint\":null}", "{\"checkpoint\":[1]}", "{\"checkpoint\":0}", "{\"checkpoint\":-5}",
                           "{\"checkpoint\":0.5}", "{\"checkpoint\":1e300}", "{\"checkpoint\":253402300800}", "{\"checkpoint\":9007199254740993}", "{\"other\":1799999000}"}) {
    Check(state(std::string(text)) == CompactionFile::kUnreadable, std::string("unreadable: ") + text);
  }
  // A time ahead of the computer's clock (it was set back) is well formed but not believed.
  Check(state(std::string("{\"checkpoint\":1800000001}")) == CompactionFile::kFuture, "a time in the future is future");
  Check(ReadCompactionBaseline(std::string("{\"checkpoint\":1800000001}"), now).checkpoint_s == 0, "and gives no baseline");
  // Known: the file as written (a whole number, written as a double), or the same time written otherwise.
  const CompactionBaseline known = ReadCompactionBaseline(std::string("{\"checkpoint\":1799999000}"), now);
  Check(known.file == CompactionFile::kKnown && known.checkpoint_s == 1799999000, "a valid file is used as it is");
  Check(ReadCompactionBaseline(std::string("{\"checkpoint\":1.799999e9}"), now).checkpoint_s == 1799999000, "also written as a double");
  Check(ReadCompactionBaseline(std::string("{\"checkpoint\":1800000000}"), now).file == CompactionFile::kKnown, "a time that is now is known");
  Check(ReadCompactionBaseline(std::string("{\"checkpoint\":1}"), now).file == CompactionFile::kKnown, "and the first second of 1970 is in range");
  // What is written, and when.
  Check(WriteCompactionBaselineAtStart(CompactionFile::kMissing), "a missing file is given a baseline at once");
  Check(!WriteCompactionBaselineAtStart(CompactionFile::kUnreadable) && !WriteCompactionBaselineAtStart(CompactionFile::kFuture) && !WriteCompactionBaselineAtStart(CompactionFile::kKnown), "no other file is written at a start");
  Check(WriteCompactionBaselineAfterSuccess(CompactionFile::kMissing) && WriteCompactionBaselineAfterSuccess(CompactionFile::kKnown) && WriteCompactionBaselineAfterSuccess(CompactionFile::kFuture),
        "a compaction that worked is written down over a missing, a known and a future-dated file");
  Check(!WriteCompactionBaselineAfterSuccess(CompactionFile::kUnreadable), "never over an unreadable file, not even after a compaction that worked");
  // The clock for an unreadable file runs in memory from the start.
  crescent::phone_sync::CompactionClock clock;
  const CompactionBaseline bad = ReadCompactionBaseline(std::string("{"), now);
  clock.Restore(bad.checkpoint_s, 100, now);
  Check(clock.checkpoint_s() == now && !clock.Due(101, now + 3600) && clock.Due(101, now + 24 * 3600), "an unreadable file: the day counts from the start, in memory");
}

void ShareChoice() {
  // The choice is kept outside everything a move of the Hub swaps, retires or stages (hub_move.cc: "Crescent Sync", "Crescent Sync.staged-*", "Crescent Retired Hub *", "Crescent Move Staging *"):
  // a Hub that moved away and back, or a joined computer that became the Hub, kept its sharing off (#334 round 3).
  {
    const std::string folder = crescent::phone_sync::kShareFolder;
    Check(folder.rfind("Crescent Sync", 0) == std::string::npos && folder.rfind("Crescent Retired", 0) == std::string::npos && folder.rfind("Crescent Move", 0) == std::string::npos,
          "the sharing choice lives outside every folder a move of the Hub touches");
  }
  {
    ShareState state;
    Check(!state.loaded() && !state.ChooseOpenTabs(false) && !state.ChooseName("Desk"), "nothing can be chosen before the file has been read");
    Check(state.OnRead(SerializeShareSettings({true, "Study"})) && state.loaded() && state.settings().open_tabs && state.settings().name == "Study" && !state.unreadable(), "the file is read");
    Check(!state.OnRead(SerializeShareSettings({false, "Else"})) && state.settings().name == "Study", "a second read changes nothing");
  }
  {
    // The race that undid an opt-out on a joined computer: the person turns sharing off, and a read that began before it comes back with the old file.
    ShareState state;
    state.OnRead(SerializeShareSettings({true, ""}));
    const std::optional<std::string> written = state.ChooseOpenTabs(false);
    Check(written && !ParseShareSettings(*written)->open_tabs, "turning sharing off writes the whole file, off");
    Check(state.chosen() && !state.settings().open_tabs, "the choice is held in memory");
    Check(!state.OnRead(SerializeShareSettings({true, ""})) && !state.settings().open_tabs, "a late read of the old file does not turn sharing back on");
    Check(!state.ChooseOpenTabs(false), "choosing what is already so writes nothing");
    const std::optional<std::string> named = state.ChooseName("  Desk  ");
    Check(named && ParseShareSettings(*named)->name == "Desk" && !ParseShareSettings(*named)->open_tabs, "a name is kept trimmed, with the choice that stands");
    Check(!state.ChooseName("Desk") && state.ChooseName("") && state.settings().name.empty(), "a blank name is none");
  }
  {
    // A file that is there and cannot be read: off for this run, nothing is written over it until the person chooses.
    ShareState state;
    state.OnRead(std::nullopt);
    Check(state.loaded() && state.unreadable() && !state.settings().open_tabs, "an unreadable file leaves sharing off");
    const std::optional<std::string> again = state.ChooseOpenTabs(false);
    Check(again && !state.unreadable() && state.chosen(), "choosing off is a choice even though it is the same value: it replaces the file");
  }
  {
    ShareState state;
    state.OnRead("");
    Check(state.settings().open_tabs, "no file: on");
    state.ChooseOpenTabs(false);
    Check(!state.write_failed(), "no write has failed");
    state.OnWritten(false);
    Check(state.write_failed(), "a write that failed is said");
    state.OnWritten(true);
    Check(!state.write_failed(), "and not once a later one went through");
  }
  Check(std::string(kShareFolder) != "Crescent Sync" && std::string(kShareFolder).find("Sync") == std::string::npos, "the choice is kept outside the folder a move of the Hub swaps");
}

// The looks at the browser, and when what it has is sent (phone_sync_gate.h). Times are in seconds, as the looks are five apart in the browser.
void Gate() {
  using Look = PublishGate::Look;
  constexpr uint64_t A = 11, B = 22, TA = 111, TB = 222;  // snapshot keys, and the structures they have
  const auto at = [](PublishGate& gate, uint64_t key, uint64_t structure, int seconds) { return gate.Observe(key, structure, structure, int64_t{seconds} * 1000); };

  {
    PublishGate gate;
    Check(at(gate, A, TA, 5) == Look::kNothing, "the first look only notes the structure");
    Check(at(gate, A, TA, 10) == Look::kNothing, "one equal look is not enough (windows restore their pins in batches)");
    Check(at(gate, A, TA, 15) == Look::kSend, "the third look sends");
    Check(gate.in_flight() && at(gate, A, TA, 20) == Look::kNothing, "nothing is sent while a send is under way");
    gate.Done(false, 0, false);
    Check(!gate.in_flight() && at(gate, A, TA, 25) == Look::kNothing && at(gate, A, TA, 30) == Look::kNothing, "a snapshot that was sent is not sent again");
  }
  {
    // Other correctness: a send that ends with a deletion marker still open does not make the snapshot "sent": the same snapshot goes again after the wait, each wait twice the one before, until the marker ends.
    PublishGate gate;
    at(gate, A, TA, 5);
    at(gate, A, TA, 10);
    Check(at(gate, A, TA, 15) == Look::kSend, "sent, with a marker in it");
    gate.Done(false, 0, /*markers_open=*/true);
    Check(at(gate, A, TA, 20) == Look::kNothing, "it waits");
    Check(at(gate, A, TA, 60) == Look::kSend, "and goes again after the wait, though it is the snapshot that was sent");
    gate.Done(false, 0, true);
    Check(at(gate, A, TA, 80) == Look::kNothing && at(gate, A, TA, 100) == Look::kNothing, "the second wait is twice as long");
    Check(at(gate, A, TA, 130) == Look::kSend, "and then it goes");
    gate.Done(false, 0, false);
    Check(at(gate, A, TA, 400) == Look::kNothing, "once the marker has ended it is in step as before");
  }
  {
    // What the Hub changed in the browser, and the person then changed back: not "the snapshot that was sent".
    PublishGate gate;
    at(gate, A, TA, 5);
    at(gate, A, TA, 10);
    Check(at(gate, A, TA, 15) == Look::kSend, "sent once");
    gate.Done(false, 0, false);
    Check(at(gate, A, TA, 40) == Look::kNothing, "in step with what was sent");
    gate.Invalidate();
    Check(at(gate, A, TA, 45) == Look::kSend, "after an apply round changed the browser, the same snapshot is sent again: the Hub is not known to hold it");
    gate.Done(false, 0, false);
    Check(at(gate, A, TA, 80) == Look::kNothing, "and once sent it is in step again");
  }
  {
    // The Hub changed the browser while a send was under way (the round that sent it applied something first): that send's snapshot is not what the Hub holds.
    PublishGate gate;
    at(gate, A, TA, 5);
    at(gate, A, TA, 10);
    Check(at(gate, A, TA, 15) == Look::kSend, "sent");
    gate.Invalidate();
    gate.Done(false, 0, false);
    Check(at(gate, A, TA, 40) == Look::kSend, "a send made while the browser was being changed by the Hub does not make its snapshot the one the Hub holds");
    gate.Done(false, 0, false);
    Check(at(gate, A, TA, 70) == Look::kNothing, "and the next send that was not disturbed does");
  }
  {
    // A title that changes at every look does not hold the structure back, and a change of title alone waits for the gap after the last send.
    PublishGate gate;
    at(gate, 1, TA, 5);
    at(gate, 2, TA, 10);
    Check(at(gate, 3, TA, 15) == Look::kSend, "titles that change at every look: the structure held, so it is sent");
    gate.Done(false, 0, false);
    Check(at(gate, 4, TA, 20) == Look::kNothing && at(gate, 5, TA, 25) == Look::kNothing, "a title that changed waits for the gap");
    Check(at(gate, 6, TA, 30) == Look::kSend, "fifteen seconds after the last send, it is sent");
  }
  {
    // Something new that holds still is also held back by the gap, which is counted from the start of the last send.
    PublishGate gate;
    at(gate, A, TA, 5);
    at(gate, A, TA, 6);
    Check(at(gate, A, TA, 15) == Look::kSend, "sent at 15 s");
    gate.Done(false, 0, false);
    Check(at(gate, B, TB, 16) == Look::kNothing, "something new: its structure is noted");
    Check(at(gate, B, TB, 17) == Look::kNothing, "one equal look");
    Check(at(gate, B, TB, 18) == Look::kNothing, "two, but only 3 s since the last send");
    Check(at(gate, B, TB, 29) == Look::kNothing, "14 s since it");
    Check(at(gate, B, TB, 30) == Look::kSend, "15 s since it: sent");
  }
  {
    // A send that still had ops is followed by another pass with no wait for the gap, three at most; then it is left until the browser changes.
    PublishGate gate;
    at(gate, A, TA, 5);
    at(gate, A, TA, 10);
    Check(at(gate, A, TA, 15) == Look::kSend, "first pass");
    gate.Done(false, 5, false);
    Check(at(gate, A, TA, 20) == Look::kSend, "ops were sent: another pass at the next look");
    gate.Done(false, 2, false);
    Check(at(gate, A, TA, 25) == Look::kSend, "a third pass");
    gate.Done(false, 1, false);
    Check(at(gate, A, TA, 30) == Look::kNothing && at(gate, A, TA, 35) == Look::kNothing, "after three passes that still had ops it is left");
    Check(at(gate, B, TA, 36) == Look::kNothing, "(and a change of title alone waits for the gap, 11 s since the last pass)");
  }
  {
    // A failure is not tried again for six looks, and is not taken as a send.
    PublishGate gate;
    at(gate, A, TA, 5);
    at(gate, A, TA, 10);
    Check(at(gate, A, TA, 15) == Look::kSend, "sent");
    gate.Done(true, 0, false);
    bool waited = true;
    for (int i = 1; i <= PublishGate::kBackoffLooks; ++i) waited = waited && at(gate, A, TA, 15 + 5 * i) == Look::kNothing;
    Check(waited, "six looks of back-off");
    Check(at(gate, A, TA, 50) == Look::kSend, "then the same snapshot is sent again");
    gate.Done(true, 4, false);
    Check(at(gate, A, TA, 55) == Look::kNothing, "a failure that had counted ops is still a back-off, and starts no pass");
  }
  {
    // An undo: A is in step; B is sent and its confirming pass is still to come; the browser goes back to A before it. A is sent, not taken for being in step.
    PublishGate gate;
    at(gate, A, TA, 5);
    at(gate, A, TA, 6);
    Check(at(gate, A, TA, 15) == Look::kSend, "A is sent");
    gate.Done(false, 0, false);
    Check(at(gate, A, TA, 20) == Look::kNothing, "A is in step");
    at(gate, B, TB, 40);
    at(gate, B, TB, 41);
    Check(at(gate, B, TB, 42) == Look::kSend, "B is sent");
    gate.Done(false, 3, false);  // its confirming pass is to come
    Check(at(gate, A, TA, 43) == Look::kNothing, "the browser went back to A: noted");
    Check(at(gate, A, TA, 44) == Look::kNothing, "one equal look");
    Check(at(gate, A, TA, 45) == Look::kNothing, "A is not B's confirming pass: it waits for the gap like any change");
    Check(at(gate, A, TA, 57) == Look::kSend, "A is sent again, the Hub having B (it was taken for being in step before)");
  }
  {
    // A title that changes at every look, each send of it making an op (its setContent): the passes that follow only confirm the snapshot that was sent, so the newer titles wait for the
    // gap like any change, and are sent once every 15 s, not at every pass.
    PublishGate gate;
    at(gate, 1, TA, 5);
    at(gate, 2, TA, 10);
    Check(at(gate, 3, TA, 15) == Look::kSend, "sent at 15 s");
    gate.Done(false, 1, false);
    int sends = 0, last = 15;
    bool spaced = true;
    for (int s = 20; s <= 120; s += 5) {
      if (at(gate, 100 + s, TA, s) == Look::kSend) {
        spaced = spaced && s - last >= 15;
        last = s;
        ++sends;
        gate.Done(false, 1, false);
      }
    }
    Check(spaced, "no send comes sooner than 15 s after the one before");
    Check(sends == 7, "and they keep coming, one every 15 s: " + std::to_string(sends));
  }
  {
    PublishGate gate;
    at(gate, A, TA, 5);
    at(gate, A, TA, 10);
    Check(at(gate, A, TA, 15) == Look::kSend, "sent");
    gate.Done(false, 0, false);
    gate.Reset();
    at(gate, A, TA, 20);
    at(gate, A, TA, 21);
    Check(at(gate, A, TA, 22) == Look::kSend, "after a Reset the same snapshot is sent again, with no gap");
  }
}

// A Profile that becomes readable is owed a round of a phone's changes before anything of its is sent.
void Coverage() {
  ApplyCoverage coverage;
  Check(!coverage.Due({}), "nothing to read, nothing owed");
  Check(coverage.Due({"a"}), "at the start a Profile is owed a round");
  Check(coverage.Due({"a"}), "until one has run");
  coverage.Done({"a"});
  Check(!coverage.Due({"a"}) && !coverage.Due({"a"}), "then none");
  Check(coverage.Due({"a", "b"}), "a second Profile opens: owed");
  coverage.Done({"a", "b"});
  Check(!coverage.Due({"a", "b"}) && !coverage.Due({"b"}), "and done");
  Check(coverage.Due({"a", "b"}), "one that closed and opened again is owed one again");
  coverage.Done({"b"});  // (a round that ran while it was closed)
  Check(coverage.Due({"a", "b"}) && !coverage.Due({"b"}), "a round that left it out does not count for it");
  coverage.Done({"b"});
  Check(!coverage.Due({}) && coverage.Due({"b"}), "all closed, then one back: owed");
  coverage.Done({"b"});
  coverage.Reset();
  Check(coverage.Due({"b"}), "a new start owes it again");
}

void DeletedProfiles() {
  using Folders = std::map<std::string, std::string>;
  using Ids = std::set<std::string>;
  Folders known;
  Check(NoteProfileFolders(&known, Folders{{"p1", "Default"}, {"p2", "Profile 1"}}), "the Profiles read are noted with their folders");
  Check(!NoteProfileFolders(&known, Folders{{"p1", "Default"}}), "reading one of them again changes nothing");
  const auto both = [](const std::string& folder) { return folder == "Default" || folder == "Profile 1"; };
  const auto only_default = [](const std::string& folder) { return folder == "Default"; };
  Check(GoneProfiles(known, Folders{{"p1", "Default"}}, both).empty(), "a Profile with no window open is not gone: nothing is known of it");
  Check(GoneProfiles(known, Folders{}, both).empty(), "nor with no window open at all");
  Check(GoneProfiles(known, Folders{{"p1", "Default"}}, only_default) == Ids{"p2"}, "a Profile whose folder is no longer the browser's is gone");
  Check(GoneProfiles(known, Folders{}, only_default) == Ids{"p2"}, "also when no window is open");
  Check(GoneProfiles(known, Folders{{"p2", "Profile 1"}}, only_default).empty(), "one that is read now is not gone, whatever the folder list says");
  // Its folder taken by a Profile made later.
  Check(NoteProfileFolders(&known, Folders{{"p3", "Profile 1"}}), "a new Profile in that folder is noted");
  Check(GoneProfiles(known, Folders{{"p3", "Profile 1"}}, both) == Ids{"p2"}, "a folder that now holds another Profile: the one it held is gone");
  Check(GoneProfiles(known, Folders{}, both).empty(), "with neither read now, nothing is known");
  // A Profile read from another folder than before is noted there.
  Check(NoteProfileFolders(&known, Folders{{"p1", "Profile 7"}}) && known.at("p1") == "Profile 7", "a Profile's folder is updated");
  Check(GoneProfiles(Folders{{"p9", ""}}, Folders{}, both) == Ids{"p9"}, "an entry with no folder is not kept");
}

// What a phone made keeps the phone's id: the browser makes it with an id of its own and publishes it under the phone's.
void PhoneIds() {
  NodeIds ids;
  std::set<std::string> used = {"aaaaaaaa-0000-4000-8000-0000000000ff"};
  const auto taken = [&used](const std::string& raw) { return used.contains(raw); };
  // A phone's UUID (uppercase, as Swift writes it) becomes the browser's lowercased; a Hub id of the browser's own form is its raw id again.
  const std::string phone = "E621E1F8-C36C-495A-93FC-0C247A3E6E5F";
  const std::string raw = ids.Adopt(kProfile, phone, taken);
  Check(raw == "e621e1f8-c36c-495a-93fc-0c247a3e6e5f", "a phone's UUID is the browser's id, lowercased");
  Check(ids.HubId(kProfile, raw) == phone && ids.RawId(kProfile, phone) == raw, "and maps back to the phone's id");
  Check(!ids.RawId(kProfile, std::string(kProfile) + "_" + raw), "the browser's own form of it names no node of the Hub's");
  Check(ids.Adopt(kProfile, phone, taken) == raw && ids.size() == 1, "adopting it again changes nothing");
  Check(ids.Adopt(kProfile, std::string(kProfile) + "_" + kHome, taken) == kHome && ids.size() == 1, "an id the browser had comes back as itself, with no entry");
  Check(ids.RawId(kProfile, std::string(kProfile) + "_" + kWork) == std::string(kWork) && !ids.RawId("other", std::string(kProfile) + "_" + kWork), "a Hub id is one Profile's");
  // Not a UUID, or one already in use: an id made from it, the same each time.
  const std::string made = ids.Adopt(kProfile, "pin-1700000000000", taken);
  Check(base::Uuid::ParseLowercase(made).is_valid() && made != raw, "an id that is not a UUID gets one made from it: " + made);
  NodeIds again;
  Check(again.Adopt(kProfile, "pin-1700000000000", taken) == made, "the same text gives the same id");
  const std::string clash = ids.Adopt(kProfile, "AAAAAAAA-0000-4000-8000-0000000000FF", taken);
  Check(clash != "aaaaaaaa-0000-4000-8000-0000000000ff" && base::Uuid::ParseLowercase(clash).is_valid(), "a UUID the Profile uses already is not reused");
  Check(ids.Adopt("p2", phone, [](const std::string&) { return false; }) == raw && ids.HubId("p2", raw) == phone && ids.HubId(kProfile, raw) == std::string(kProfile) + "_" + raw,
        "one Hub id is one node: adopted in another Profile, it moves there");
  // Kept as text.
  const NodeIds read = NodeIds::Parse(ids.Serialize());
  Check(read.size() == ids.size() && read.HubId("p2", raw) == phone && read.RawId(kProfile, "pin-1700000000000") == made, "the ids survive being written down");
  Check(NodeIds::Parse("").empty() && NodeIds::Parse("{\"v\":2,\"ids\":{}}").empty() && NodeIds::Parse("[1]").empty(), "text that is not one is none");
  // The collector publishes what a phone made under the phone's id.
  CollectedProfile p = Full();
  p.pins.push_back({"e621e1f8-c36c-495a-93fc-0c247a3e6e5f", "https://example.com/p", "P", "", kHome, "", false});
  NodeIds mine;
  mine.Adopt(kProfile, phone, [](const std::string&) { return false; });
  PublishSnapshot s;
  AppendProfile(p, &s, &mine);
  Check(Find(s, phone) && Find(s, phone)->parent == Id(p, kHome) && !Find(s, Id(p, "e621e1f8-c36c-495a-93fc-0c247a3e6e5f")), "the phone's pin is published under the phone's id");
  Check(Find(s, Id(p, "pin-1")) != nullptr, "and the browser's own pins under theirs");
}

// A phone's order in one window's tab strip: the moves put the pins in that order, a page of a split view is never moved, and an order that would need one moved is refused whole.
std::vector<std::string> Replay(std::vector<StripTab> strip, const std::vector<std::pair<int, int>>& moves) {
  for (const auto& [from, to] : moves) {
    const StripTab tab = strip[static_cast<size_t>(from)];
    strip.erase(strip.begin() + from);
    strip.insert(strip.begin() + to, tab);
  }
  std::vector<std::string> ids;
  for (const StripTab& tab : strip) ids.push_back(tab.id);
  return ids;
}
void StripOrder() {
  using Strip = std::vector<StripTab>;
  const Strip plain = {{"F", -1, true}, {"A", -1, false}, {"B", -1, false}, {"C", -1, false}, {"", -1, false}};
  auto moves = StripMoves(plain, {"C", "A", "B"}, false);
  Check(moves && Replay(plain, *moves) == std::vector<std::string>({"F", "C", "A", "B", ""}), "C first, after the Favorite");
  moves = StripMoves(plain, {"B", "F"}, true);
  Check(moves && Replay(plain, *moves).front() == "B", "a Favorite list starts at the front");
  // A split view (S1+S2) stays where it is; the others can be placed around it.
  const Strip split = {{"S1", 0, false}, {"S2", 0, false}, {"A", -1, false}, {"B", -1, false}};
  moves = StripMoves(split, {"S1", "S2", "B", "A"}, false);
  Check(moves && Replay(split, *moves) == std::vector<std::string>({"S1", "S2", "B", "A"}), "pins after a split view are reordered, the split stays");
  Check(!StripMoves(split, {"A", "S1", "S2", "B"}, false), "an order that needs the split view moved is refused");
  Check(!StripMoves(split, {"B", "A", "S1", "S2"}, false), "so is one that would put pins before it");
  // A window that lacks a copy orders what it has.
  moves = StripMoves(plain, {"C", "X", "A"}, false);
  Check(moves && Replay(plain, *moves) == std::vector<std::string>({"F", "B", "C", "A", ""}), "a pin this window lacks is passed over (C stays, A follows it)");
  Check(StripMoves(plain, {"A", "B", "C"}, false) && StripMoves(plain, {"A", "B", "C"}, false)->empty(), "an order already there moves nothing");
}

// Phone sync's files: one that is not there is "nothing yet", one that cannot be read is not, and neither is one that is damaged.
void OwnFiles() {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "temp dir");
  const base::FilePath file = dir.GetPath().AppendASCII("published.json");
  Check(ReadSyncFile(file) == std::optional<std::string>(""), "no file: nothing yet");
  Check(ReadSyncFile(dir.GetPath().AppendASCII("no such folder").AppendASCII("published.json")) == std::optional<std::string>(""), "no folder: nothing yet");
  Check(base::WriteFile(file, "{\"v\":1,\"nodes\":[]}"), "written");
  Check(ReadSyncFile(file) == std::optional<std::string>("{\"v\":1,\"nodes\":[]}"), "the file's text");
  Check(base::WriteFile(file, ""), "emptied");
  Check(!ReadSyncFile(file), "an empty file is not nothing yet");
  Check(base::DeleteFile(file) && base::CreateDirectory(file), "a folder in its place");
  Check(!ReadSyncFile(file), "what cannot be read is not nothing yet");
#if BUILDFLAG(IS_POSIX)
  const base::FilePath locked = dir.GetPath().AppendASCII("locked.json");
  Check(base::WriteFile(locked, "x") && base::SetPosixFilePermissions(locked, 0), "no permission to read");
  if (geteuid() != 0) {  // root reads it all the same
    Check(!ReadSyncFile(locked), "a file that may not be read");
  }
#endif

  Check(NodeIds::Read("") && NodeIds::Read("")->empty(), "no ids yet");
  NodeIds ids;
  ids.Adopt(kProfile, "F7B1C0DE-0000-4000-8000-000000000001", [](const std::string&) { return false; });
  const std::optional<NodeIds> back = NodeIds::Read(ids.Serialize());
  Check(back && back->size() == ids.size() && back->Serialize() == ids.Serialize(), "kept ids come back");
  const std::string whole = ids.Serialize();
  for (const std::string& damaged : {whole.substr(0, whole.size() / 2), std::string("junk"), std::string("{}"), std::string("{\"v\":2,\"ids\":{}}"), std::string("{\"v\":1,\"ids\":{\"a_b\":5}}"), std::string("{\"v\":1,\"ids\":{\"a_b\":\"\"}}")}) {
    Check(!NodeIds::Read(damaged), "damaged ids are not none: " + damaged);
  }
}

// The invariant (mac_sync_policy.h): a folder that holds a Hub Profile's id and is neither linked nor Hub-owned (a pending or rejoin pair) is never collected or applied. Kept-apart folders are NOT excluded
// (owner decision D4: they "will sync once this computer is your Hub"), except one that holds the id of a held pair. The browser's collector (phone_sync_collector.cc: CollectPublishSnapshot) and the
// apply map (phone_sync_apply.cc: Places) both ask FolderMayBeRead before they read a folder; this is that loop with synthetic Profiles.
// A Profile made for a Hub Profile and not linked has no Spaces and no pins: read as every other Profile, it would be published as a Profile of its own with a Home made up for it.
// The ids in a planner's ops: true when any op names `id`.
bool PlanNames(const PublishSnapshot& snapshot, const std::string& id) {
  crescent::sync::Published record;
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(snapshot, record, "phsync01");
  for (const crescent::sync::Json& c : plan.commands) {
    for (const crescent::sync::Json& op : c.Get("ops")->items()) {
      const crescent::sync::Json* op_id = op.Get("id");
      if (op_id && op_id->is_string() && op_id->as_string().find(id) != std::string::npos) return true;
    }
  }
  return false;
}
void HeldFoldersAreNotCollected() {
  const std::string hub_profile = "0f8fad5b-d9cb-469f-a165-70867728950e";  // the id a Profile made for a Hub Profile holds once its pending note is written
  const std::string rejoin_id = "16fd2706-8baf-433b-82eb-8c7fada847da";   // a pair a rejoin kept
  const std::string kept_id = "7c9e6679-7425-40de-944b-e07fc1f90ae7";
  struct Folder {
    std::string name;
    CollectedProfile profile;
  };
  std::vector<Folder> folders(5);
  folders[0].name = "Default";
  folders[0].profile.id = "11111111-1111-4111-8111-111111111111";
  folders[0].profile.name = "Main";
  folders[0].profile.spaces = {{"aaaaaaaa-0000-4000-8000-000000000001", "Home", ""}};
  folders[1].name = "Profile 1";  // made for the Hub Profile, not linked: empty
  folders[1].profile.id = hub_profile;
  folders[1].profile.name = "Work";
  folders[2].name = "Profile 2";  // kept apart, with an id of its own: collected (D4)
  folders[2].profile.id = kept_id;
  folders[2].profile.name = "Side";
  folders[3].name = "Profile 3";  // a pair a rejoin kept
  folders[3].profile.id = rejoin_id;
  folders[3].profile.name = "Old";
  folders[4].name = "Profile 4";  // kept apart AND holding the id of a held pair: guarded
  folders[4].profile.id = hub_profile;
  folders[4].profile.name = "Twin";
  const std::vector<crescent::mac_sync::LinkPair> pending = {{"Profile 1", hub_profile}};
  const std::vector<crescent::mac_sync::LinkPair> relink = {{"Profile 3", rejoin_id}};
  const std::vector<std::string> kept = {"Profile 2", "Profile 4"};
  std::set<std::string> held = crescent::mac_sync::HeldFolderNames(pending, relink);
  Check(held == std::set<std::string>({"Profile 1", "Profile 3"}), "the held folders are the pending pairs' and a rejoin's: not the kept-apart ones");
  // What PhoneSync::ExcludedFolders adds: the kept-apart folders that hold a held pair's id (claims: id -> folders).
  const std::set<std::string> guarded = crescent::mac_sync::GuardedKeptFolders(kept, crescent::mac_sync::HeldRemotes(pending, relink), {{hub_profile, {"Profile 1", "Profile 4"}}, {kept_id, {"Profile 2"}}}, {});
  Check(guarded == std::set<std::string>({"Profile 4"}), "a kept-apart folder is guarded only when it holds a held pair's id");
  Check(crescent::mac_sync::GuardedKeptFolders(kept, crescent::mac_sync::HeldRemotes(pending, relink), {}, {"Profile 2"}) == std::set<std::string>({"Profile 2"}), "and one whose id cannot be told yet is held back until it can");
  Check(crescent::mac_sync::GuardedKeptFolders(kept, {}, {{hub_profile, {"Profile 4"}}}, {"Profile 2"}).empty(), "with no pair held there is nothing to clash with");
  for (const std::string& folder : guarded) held.insert(folder);

  // Without the exclusion (what the Hub did): the empty Profile is published, with a Home made up for it.
  PublishSnapshot bug;
  for (const Folder& folder : folders) {
    if (folder.name == "Profile 4") continue;  // (the twin holds the same id as Profile 1: one id is published once)
    if (FolderMayBeRead(nullptr, nullptr, folder.name)) AppendProfile(folder.profile, &bug);
  }
  Check(Find(bug, hub_profile) && bug.covered.contains(hub_profile), "(without the exclusion a Profile made for a Hub Profile is published)");

  // With it: every caller passes the set, also with no folder list.
  PublishSnapshot snapshot;
  std::vector<std::string> read;
  for (const Folder& folder : folders) {
    if (!FolderMayBeRead(nullptr, &held, folder.name)) continue;
    read.push_back(folder.name);
    AppendProfile(folder.profile, &snapshot);
  }
  Check(read == std::vector<std::string>({"Default", "Profile 2"}), "the pending, rejoin and guarded folders are not read; a kept-apart folder with an id of its own is");
  Check(!Find(snapshot, hub_profile) && !Find(snapshot, MadeUpHomeId(hub_profile)) && !Find(snapshot, rejoin_id) && !Find(snapshot, MadeUpHomeId(rejoin_id)), "nothing of the held ones is published and no Home is made up");
  Check(Find(snapshot, kept_id), "the kept-apart folder is collected: it syncs once this computer is the Hub");
  Check(!snapshot.covered.contains(hub_profile) && !snapshot.covered.contains(rejoin_id) && snapshot.covered.contains(kept_id) && snapshot.covered.contains(folders[0].profile.id),
        "the held ones are not covered: the Hub's record of them is not touched");
  // The planner has something to say about the held ones when they ARE in its snapshot (the control: this check can fail), and nothing when they are not.
  Check(PlanNames(bug, hub_profile) && PlanNames(bug, rejoin_id), "(control: a planner fed a snapshot that has the held folders names them)");
  Check(!PlanNames(snapshot, hub_profile) && !PlanNames(snapshot, rejoin_id) && PlanNames(snapshot, kept_id), "no command names a held one; the kept-apart Profile is published");

  // The apply map (Places): the same question, with no folder list. An id the Hub has is mapped to the one Profile that is not excluded, never to the pending one.
  std::map<std::string, std::string> map;  // Profile id -> folder
  for (const Folder& folder : folders) {
    if (FolderMayBeRead(nullptr, &held, folder.name)) map[folder.profile.id] = folder.name;
  }
  Check(map.size() == 2 && map.count(folders[0].profile.id) && map.count(kept_id) && !map.count(hub_profile) && !map.count(rejoin_id), "the apply map skips them: nothing the Hub says is applied to them");
  // A folder that is linked is not held: the exclusion names folders, and a joined Mac's linked ones are named by `only_folders`, not excluded.
  const std::set<std::string> linked = {"Default"};
  Check(FolderMayBeRead(&linked, nullptr, "Default") && !FolderMayBeRead(&linked, &held, "Profile 1"), "a linked folder is read, a held one is not, whoever names it");
  Check(FolderMayBeRead(nullptr, &held, "default") && FolderMayBeRead(nullptr, &held, "Profile 11"), "the exclusion is by the folder's whole name");
}

// A look right after a window closed sends at once what is unsent: no holding still, no gap.
void AnUrgedGate() {
  PublishGate gate;
  Check(gate.Observe(1, 1, 1, 0) == PublishGate::Look::kNothing, "a new snapshot first holds still");
  gate.Urge();
  Check(gate.Observe(2, 2, 2, 10) == PublishGate::Look::kSend, "urged, it goes at once");
  gate.Done(false, 0, false);
  gate.Urge();
  Check(gate.Observe(2, 2, 2, 20) == PublishGate::Look::kNothing, "what is already there is not sent again");
  Check(gate.Observe(3, 3, 3, 30) == PublishGate::Look::kNothing, "and the next change holds still as ever");
  // Offline: the prompt send fails. What was urgent goes as soon as the wait is over, though an open tab has another address at every look.
  PublishGate offline;
  offline.Urge();
  uint64_t tabs = 100;
  const auto busy = [&](uint64_t library) { ++tabs; return offline.Observe(tabs, tabs, library, static_cast<int64_t>(tabs) * 5000); };
  Check(busy(7) == PublishGate::Look::kSend, "the window that closed is sent for at once");
  offline.Done(true, 0, false);
  int looks = 1;
  while (busy(7) != PublishGate::Look::kSend && looks < 50) ++looks;
  Check(looks == PublishGate::kBackoffLooks + 1, "after a failure it is sent at the first look after the wait: " + std::to_string(looks));
  offline.Done(false, 0, false);
}

// Open tabs that never hold still do not hold back what the person did to the library, and alone they start nothing.
void TabsDoNotHoldBackTheLibrary() {
  PublishGate gate;
  uint64_t tabs = 100;
  int64_t now = 0;
  const auto look = [&](uint64_t library) { ++tabs; now += 5000; return gate.Observe(tabs, tabs, library, now); };
  const auto looks_until_sent = [&](uint64_t library) { int n = 1; while (look(library) != PublishGate::Look::kSend && n < 50) ++n; return n; };
  Check(looks_until_sent(1) == PublishGate::kStableLooks + 1, "a pin made while a tab changes its address at every look is sent once the library has held still");
  gate.Done(false, 0, false);
  Check(looks_until_sent(1) == 50, "with the library sent, tabs that never hold still are not sent for");
  Check(looks_until_sent(2) <= PublishGate::kStableLooks + 2, "and the next change to the library goes all the same");
  gate.Done(true, 0, false);
  Check(looks_until_sent(2) <= PublishGate::kBackoffLooks + PublishGate::kStableLooks + 2, "also after a send that failed");
}

// A read of an unloaded Profile's file is used only while it is still of the Profile as it is.
void ReadsOfAProfileThatLoads() {
  ReadGenerations reads;
  const uint64_t first = reads.Begin("p");
  Check(reads.MayRead("p") && reads.MayKeep("p", first), "a read of a Profile that stays unloaded is kept");
  reads.Loaded("p");
  Check(!reads.MayKeep("p", first), "one begun before it loaded is thrown away when it comes back");
  const uint64_t while_loaded = reads.Begin("p");
  reads.Unloading("p");
  Check(!reads.MayRead("p") && !reads.MayKeep("p", while_loaded), "nothing is read while what it wrote at unload is on its way");
  reads.Written("p");
  Check(reads.MayRead("p") && !reads.MayKeep("p", while_loaded) && reads.MayKeep("p", reads.Begin("p")), "and only a read begun after the write counts");
  Check(reads.MayKeep("q", reads.Begin("q")), "another Profile is not touched");
  // It unloads, loads and unloads again before the first write is done: the first write's reply does not make the file of the second one readable.
  reads.Unloading("p");
  reads.Loaded("p");
  reads.Unloading("p");
  reads.Written("p");
  Check(!reads.MayRead("p"), "with two writes on their way the first one done is not enough");
  reads.Written("p");
  Check(reads.MayRead("p"), "both are");
}

// A Profile with no window that has its pins kept is read from its Preferences file with its folders and pins, and a send speaks for it (PublishSnapshot::windowless).
void WindowlessProfilesThatKeepPins() {
  const std::string work = "33333333-3333-4333-8333-333333333333";
  const std::string folder = "bbbbbbbb-0000-4000-8000-000000000001";
  const std::string registry = std::string("\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"") + kHome + "\",\"name\":\"Home\"}]}";
  const std::string folders = std::string("\"sidebar_folders\":{\"version\":1,\"folders\":[{\"id\":\"") + folder + "\",\"name\":\"Reading\",\"space_id\":\"" + kHome + "\",\"parent_id\":\"\"}]}";
  const std::string kept = std::string("\"kept_pins\":[{\"id\":\"p1\",\"url\":\"https://example.com/a\",\"space\":\"") + kHome + "\",\"title\":\"A\",\"name\":\"Mine\",\"snooze\":\"1700000000000\"},"
      "{\"id\":\"p2\",\"url\":\"https://example.com/b\",\"space\":\"" + kHome + "\",\"folder\":\"" + folder + "\",\"favorite\":true},{\"id\":\"p1\",\"url\":\"https://example.com/dup\"},{\"id\":\"\",\"url\":\"x\"},7]";
  const auto doc = [&](std::vector<std::string> parts) {
    std::string out = "{\"crescent\":{\"profile_id\":\"" + work + "\"";
    for (const std::string& part : parts) out += "," + part;
    return out + "}}";
  };
  const std::optional<CollectedProfile> read = ParseWindowlessProfile(doc({registry, folders, kept}), "Work");
  Check(read && read->windowless_read && read->kept_read.size() == 2 && read->folders.size() == 1 && read->folders[0].id == folder && read->folders[0].name == "Reading",
        "a file with a kept list gives the folders and the kept pins, one of an id, the ones with no id or address left out");
  Check(read && read->kept_read.size() == 2 && read->kept_read[0].identity == "p1" && read->kept_read[0].name == "Mine" && read->kept_read[0].snooze_until_ms == 1700000000000 && read->kept_read[1].folder == folder && read->kept_read[1].favorite,
        "with name, folder, favorite and snooze as the kept list has them");
  const auto says_nothing = [&](std::vector<std::string> parts) {
    const std::optional<CollectedProfile> one = ParseWindowlessProfile(doc(std::move(parts)), "x");
    return one && !one->windowless_read;
  };
  Check(says_nothing({registry, folders, "\"kept_pins\":null"}) && says_nothing({registry, folders}), "a Profile that kept no list says nothing of its pins (listed as before)");
  Check(says_nothing({"\"spaces_removed\":true", registry, kept}), "one whose last Space was deleted on purpose is listed as before");
  // An import's library stays in the preferences for good; what counts is whether a page of it still waits to become a pin.
  const auto imported = [&](const std::string& id, bool made) {
    return std::string("\"imported_library\":{\"version\":1,\"spaces\":[{\"id\":\"") + kHome + "\",\"name\":\"Home\"}],\"nodes\":[{\"id\":\"" + id + "\",\"kind\":\"tab\",\"category\":\"saved\",\"parent_id\":\"\",\"source_key\":\"k\",\"space_id\":\"" + kHome +
           "\",\"url\":\"https://example.com/i\",\"title\":\"I\",\"openable\":true" + (made ? ",\"materialized\":true" : "") + "}]}";
  };
  const std::string page = "cccccccc-0000-4000-8000-000000000001";
  Check(says_nothing({registry, imported(page, false), kept}), "one with an import not finished is not read without a window: its page is not a pin yet");
  Check(says_nothing({registry, "\"imported_library\":{\"version\":1,\"tabs\":[]}", kept}), "nor one whose import library cannot be read");
  const std::optional<CollectedProfile> done = ParseWindowlessProfile(doc({registry, imported(page, true), kept}), "x");
  Check(done && done->windowless_read, "one whose imported pages have all been made is read like any other, though the import's library is still there");
  Check(says_nothing({registry, "\"sidebar_folders\":{\"version\":1,\"folders\":[{\"id\":\"" + folder + "\",\"name\":\"X\",\"space_id\":\"nowhere\",\"parent_id\":\"\"}]}", kept}),
        "a folder list that does not fit the registry cannot be read as it is: not covered");
  if (!read) return;
  CollectedProfile profile = *read;
  for (const KeptPinRead& one : profile.kept_read) {
    CollectedPin pin;
    pin.identity = one.identity;
    pin.url = one.url;
    pin.space = one.space;
    pin.folder = one.folder;
    pin.favorite = one.favorite;
    profile.pins.push_back(pin);
  }
  crescent::sync::PublishSnapshot snapshot;
  AppendProfile(profile, &snapshot, nullptr, /*covered=*/true);
  Check(snapshot.covered.count(work) == 1 && snapshot.windowless.count(work) == 1 && snapshot.no_open_tabs.empty(), "a send speaks for it, and says nothing of its open tabs");
  Check(Find(snapshot, work + "_p1") != nullptr && Find(snapshot, work + "_" + folder) != nullptr, "its pins and folders are in the snapshot");
  profile.closed_all_windows = true;
  crescent::sync::PublishSnapshot closed;
  AppendProfile(profile, &closed, nullptr, /*covered=*/true);
  Check(closed.windowless.count(work) == 1 && closed.no_open_tabs.count(work) == 1, "one whose last window closed in this run says it has no open tabs");
  crescent::sync::PublishSnapshot listed;
  AppendProfile(profile, &listed, nullptr, /*covered=*/false);
  Check(listed.covered.empty() && listed.windowless.empty() && Find(listed, work + "_p1") == nullptr, "an apply round, which asks for no windowless read, lists it as before: its Spaces only");
  CollectedProfile with_window = profile;
  with_window.windowless_read = false;
  crescent::sync::PublishSnapshot windowed;
  AppendProfile(with_window, &windowed, nullptr, /*covered=*/true);
  Check(windowed.covered.count(work) == 1 && windowed.windowless.empty(), "a Profile with a window is covered and is not named windowless");
}

// A Profile with no window is listed with its Spaces and not covered (docs/plans/profile-delete-and-snooze-integration.md, step 1).
void WindowlessProfiles() {
  const std::string work = "33333333-3333-4333-8333-333333333333";
  const std::string prefs =
      std::string("{\"crescent\":{\"profile_id\":\"") + work + "\",\"profile_emoji\":\"W\",\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"" + kHome +
      "\",\"name\":\"Home\",\"icon\":\"house\"},{\"id\":\"" + kWork + "\",\"name\":\"Work\"},{\"id\":\"aaaaaaaa-0000-4000-8000-000000000003\",\"name\":\"Draft\",\"draft\":true}]}}}";
  const std::optional<CollectedProfile> read = ParseWindowlessProfile(prefs, "Work profile");
  Check(read && read->id == work && read->name == "Work profile" && read->emoji == "W" && read->spaces.size() == 2 && read->spaces[0].id == kHome && read->spaces[0].icon == "house" && read->spaces[1].name == "Work",
        "a Preferences file gives the Profile's id, emoji and Spaces, a draft left out");
  // A draft that is first is the Profile's main Space all the same: the snapshot says that what it lists does not start with it.
  const std::string draft = "{\"id\":\"aaaaaaaa-0000-4000-8000-000000000003\",\"name\":\"Draft\",\"draft\":true}";
  const std::optional<CollectedProfile> ahead = ParseWindowlessProfile(
      std::string("{\"crescent\":{\"profile_id\":\"") + work + "\",\"workspace_registry\":{\"version\":1,\"spaces\":[" + draft + ",{\"id\":\"" + kHome + "\",\"name\":\"Home\"}]}}}", "Work profile");
  Check(read && !read->unfinished_first && ahead && ahead->unfinished_first && ahead->spaces.size() == 1, "a draft that is first is noted, one further down is not");
  if (read && ahead) {
    crescent::sync::PublishSnapshot later, first, listed;
    AppendProfile(*read, &later);
    AppendProfile(*ahead, &first);
    AppendProfile(*ahead, &listed, nullptr, /*covered=*/false);
    Check(later.unfinished_first.empty() && first.unfinished_first.contains(work) && listed.unfinished_first.contains(work), "and the snapshot says so, for a Profile that is read or only listed");
  }
  Check(read && read->pins.empty() && read->folders.empty(), "and no pins or folders: they cannot be read");
  Check(!ParseWindowlessProfile("not json", "x") && !ParseWindowlessProfile("{}", "x") && !ParseWindowlessProfile("{\"crescent\":{}}", "x"), "text that is not Preferences, or has no Profile id, lists nothing");
  Check(!ParseWindowlessProfile("{\"crescent\":{\"profile_id\":\"not-a-uuid\"}}", "x"), "an id that is not a UUID lists nothing");
  const std::string head = std::string("{\"crescent\":{\"profile_id\":\"") + work + "\",";
  Check(!ParseWindowlessProfile(head + "\"workspace_registry\":[]}}", "x") && !ParseWindowlessProfile(head + "\"workspace_registry\":{\"version\":2,\"spaces\":[]}}}", "x") &&
            !ParseWindowlessProfile(head + "\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"x\",\"name\":\"A\"}]}}}", "x") &&
            !ParseWindowlessProfile(head + "\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"" + kHome + "\",\"name\":\"A\"},{\"id\":\"" + kHome + "\",\"name\":\"B\"}]}}}", "x"),
        "a registry that is there and cannot be read is not 'no Spaces': nothing is listed");
  const std::optional<CollectedProfile> none = ParseWindowlessProfile(head + "\"workspace_registry\":{}}}", "x");
  Check(none && none->spaces.empty(), "an empty registry is a Profile with no Space yet");
  const std::optional<CollectedProfile> unpinned = ParseWindowlessProfile(head + "\"removed_pins\":[\"gone\",7],\"workspace_registry\":{}}}", "x");
  Check(unpinned && unpinned->removed_pins == std::set<std::string>{"gone"}, "the pins removed here are read from the file");
  // A Profile whose last Space the person deleted (kProfileSpacesRemovedPref): the Preferences file says so, and only then is it spoken for with no window (EmptiedOnPurpose).
  const std::optional<CollectedProfile> emptied = ParseWindowlessProfile(head + "\"spaces_removed\":true,\"workspace_registry\":{}}}", "x");
  Check(emptied && emptied->emptied_on_purpose && emptied->spaces.empty() && EmptiedOnPurpose(*emptied), "a Profile emptied on purpose is read as one");
  Check(none && !none->emptied_on_purpose && !EmptiedOnPurpose(*none), "a Profile with no Space that nobody emptied is not covered: a new Profile, or one whose Spaces are not read yet");
  Check(ParseWindowlessProfile(head + "\"spaces_removed\":false,\"workspace_registry\":{}}}", "x")->emptied_on_purpose == false, "the flag off is off");
  {
    // A flag left on after the Profile got a Space again covers nothing.
    const std::optional<CollectedProfile> again = ParseWindowlessProfile(
        head + "\"spaces_removed\":true,\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"" + kHome + "\",\"name\":\"Home\"}]}}}", "x");
    Check(again && again->emptied_on_purpose && !EmptiedOnPurpose(*again), "a Profile that has a Space again is not covered this way");
    // A draft in the registry (a Space being made) is not an empty Profile.
    const std::optional<CollectedProfile> making = ParseWindowlessProfile(
        head + "\"spaces_removed\":true,\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"" + kHome + "\",\"name\":\"New Space\",\"draft\":true}]}}}", "x");
    Check(making && !EmptiedOnPurpose(*making), "and neither is one with a Space still being made");
  }
  if (emptied) {
    crescent::sync::PublishSnapshot s;
    AppendProfile(*emptied, &s, nullptr, /*covered=*/false);
    Check(s.covered.empty() && s.emptied.count(work) == 1 && Find(s, MadeUpHomeId(work)) == nullptr && s.made_up_spaces.empty(), "the snapshot lists it with no Home, marks it emptied and does NOT cover it (its Favorites are the Profile's)");
    crescent::sync::PublishSnapshot other;
    AppendProfile(*none, &other, nullptr, /*covered=*/false);
    Check(other.emptied.empty(), "a Profile with no Space that nobody emptied is not marked");
  }
  {
    // The Space the person deleted stays named (kProfileTrashedSpacePref), whether the Profile has a Space again, a window or neither: the snapshot names it, covered or not.
    const std::string gone = "dddddddd-0000-4000-8000-0000000000dd";
    const std::optional<CollectedProfile> again = ParseWindowlessProfile(
        head + "\"trashed_space\":\"" + gone + "\",\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"" + kHome + "\",\"name\":\"Home\"}]}}}", "x");
    Check(again && again->removed_space == gone && !again->emptied_on_purpose, "a Profile with a Space again still names the Space that was deleted");
    Check(none && none->removed_space.empty(), "a Profile that never lost its last Space names none");
    if (again) {
      for (const bool covered : {false, true}) {
        crescent::sync::PublishSnapshot named;
        AppendProfile(*again, &named, nullptr, covered);
        Check(named.removed_spaces.count(work + "_" + gone) == 1 && named.removed_spaces.size() == 1 && named.emptied.empty(), covered ? "a covered Profile names it" : "a Profile with no window names it");
      }
      crescent::sync::PublishSnapshot unnamed;
      AppendProfile(*none, &unnamed, nullptr, true);
      Check(unnamed.removed_spaces.empty(), "and one that never lost a Space names none");
      // Two deletions before either was sent (the last Space, then the new Home): both are named, each as this Profile's.
      CollectedProfile twice = *again;
      const std::string home_gone = "eeeeeeee-0000-4000-8000-0000000000ee";
      twice.removed_space = gone + "," + home_gone;
      crescent::sync::PublishSnapshot both;
      AppendProfile(twice, &both, nullptr, true);
      Check(both.removed_spaces.size() == 2 && both.removed_spaces.count(work + "_" + gone) == 1 && both.removed_spaces.count(work + "_" + home_gone) == 1 &&
                both.removed_spaces.at(work + "_" + gone) == work,
            "two Spaces deleted before a send are both named, as the Profile's own");
      // A publish for another Profile only does not carry this Profile's deletions.
      Check(crescent::sync::SnapshotOfProfiles(both, {"someone-else"}).removed_spaces.empty() && crescent::sync::SnapshotOfProfiles(both, {work}).removed_spaces.size() == 2,
            "a publish of other Profiles leaves this Profile's deletions out");
    }
  }
  // A folder claims its id whether or not its Spaces can be read (a restored copy with a damaged registry is still a second claimant of the Hub Profile).
  Check(ParseProfileIdClaim(prefs) == work && ParseProfileIdClaim(head + "\"workspace_registry\":[]}}") == work && ParseProfileIdClaim(head + "\"workspace_registry\":{\"version\":2,\"spaces\":[]}}}") == work &&
            ParseProfileIdClaim("{\"crescent\":{\"profile_id\":\"not-a-uuid\"}}") == "not-a-uuid",
        "the id a Preferences file claims is read whatever its registry is");
  Check(ParseProfileIdClaim("not json").empty() && ParseProfileIdClaim("{}").empty() && ParseProfileIdClaim("{\"crescent\":{}}").empty() && ParseProfileIdClaim("{\"crescent\":{\"profile_id\":5}}").empty(),
        "text that is not Preferences, or has no id, claims nothing");
  // A claim that cannot be read is told apart from "no claim": a file that is cut short, empty or damaged may carry an id (ReadProfileIdClaim), a Preferences document with no id carries none.
  Check(!ReadProfileIdClaim("not json") && !ReadProfileIdClaim("") && !ReadProfileIdClaim("{\"crescent\":{\"profile_id\":\"") && !ReadProfileIdClaim("[]") && !ReadProfileIdClaim("5"),
        "text that is not a JSON object gives no answer, not 'no claim'");
  Check(ReadProfileIdClaim("{}") == std::string() && ReadProfileIdClaim("{\"crescent\":{}}") == std::string() && ReadProfileIdClaim("{\"crescent\":{\"profile_id\":5}}") == std::string() &&
            ReadProfileIdClaim(prefs) == work && ReadProfileIdClaim(head + "\"workspace_registry\":[]}}") == work,
        "an object with no id claims none, and one with an id claims it");

  // Listed, not covered, no pins; a covered Profile beside it is unchanged.
  PublishSnapshot s;
  AppendProfile(Full(), &s);
  CollectedProfile asleep = *read;
  asleep.pins = Full().pins;  // whatever it holds besides its Spaces is not listed
  asleep.folders = Full().folders;
  AppendProfile(asleep, &s, nullptr, /*covered=*/false);
  Check(s.covered.size() == 1 && s.covered.count(kProfile) == 1 && !s.covered.count(work), "the Profile with a window is covered, the one without is not");
  const PublishNode* node = Find(s, work);
  Check(node && node->type == "profile" && node->parent == "root" && node->name == "Work profile" && node->icon == "W", "it is listed as a Profile node under the root");
  Check(Find(s, work + "_" + kHome) && Find(s, work + "_" + kHome)->parent == work && Find(s, work + "_" + kWork), "with its Spaces under it");
  size_t under = 0;
  for (const PublishNode& n : s.nodes) under += n.id.rfind(work + "_", 0) == 0 && n.type != "space" ? 1 : 0;
  Check(under == 0, "and nothing else of it");
  const crescent::sync::PublishPlan plan = crescent::sync::PlanPublish(s, crescent::sync::Published(), "browser1");
  Check(plan.skipped.empty(), "the planner takes it");
  PublishSnapshot only_asleep;
  AppendProfile(*read, &only_asleep, nullptr, /*covered=*/false);
  Check(only_asleep.covered.empty(), "a snapshot of nothing but Profiles with no window speaks for none (the caller sends nothing then)");
}

// The deleted Profiles a snapshot speaks for are the ones it does not list.
void DeletedCover() {
  PublishSnapshot s;
  AppendProfile(Full(), &s);
  Check(DeletedToCover({kProfile, "33333333-3333-4333-8333-333333333333"}, s) == std::set<std::string>({"33333333-3333-4333-8333-333333333333"}), "a deleted Profile the browser lists exists: it is not covered; one it does not list is");
  Check(DeletedToCover({}, s).empty(), "none on the list: none covered");
  PublishSnapshot windowless;
  AppendProfile(Full(), &windowless, nullptr, /*covered=*/false);
  Check(DeletedToCover({kProfile}, windowless).empty() && windowless.covered.empty(), "a Profile listed with no window (not covered) is listed all the same: the list does not cover it and trash its pages");
}

// A Space moved to another Profile keeps its Hub ids (docs/plans/profile-delete-and-snooze-integration.md, step 2).
void MovedSpaces() {
  const std::string from = "11111111-1111-4111-8111-111111111111", to = "22222222-2222-4222-8222-222222222222";
  NodeIds ids;
  MovedSpace moved;
  moved.from_profile = from;
  moved.to_profile = to;
  moved.space_from = kHome;
  moved.space_to = kHome;  // ids are kept unless taken there
  moved.folders = {{"f1", "f1-here"}};
  moved.pins = {"pin-1", "pin-2"};
  Check(KeepMovedSpace(moved, &ids), "something is bound");
  Check(ids.HubId(to, kHome) == from + "_" + kHome && ids.HubId(to, "f1-here") == from + "_f1" && ids.HubId(to, "pin-1") == from + "_pin-1" && ids.HubId(to, "pin-2") == from + "_pin-2",
        "the receiving Profile's Space, folder and pins are the Hub's ids of the Profile they came from");
  Check(ids.HubId(from, kHome) == from + "_" + kHome, "and the old Profile's own ids are what they were");
  Check(ids.RawId(to, from + "_" + kHome) == std::optional<std::string>(kHome) && ids.RawId(to, from + "_f1") == std::optional<std::string>("f1-here"), "the Hub's ids are read back as the receiving Profile's");
  // Published under those ids, and under the receiving Profile.
  CollectedProfile receiving;
  receiving.id = to;
  receiving.name = "Work";
  receiving.spaces = {{kHome, "Home", ""}};
  receiving.folders = {{"f1-here", "Reading", kHome, "", std::nullopt, std::nullopt}};
  CollectedPin pin;
  pin.identity = "pin-1";
  pin.url = "https://example.com/a";
  pin.title = "A";
  pin.space = kHome;
  pin.folder = "f1-here";
  receiving.pins = {pin};
  PublishSnapshot s;
  AppendProfile(receiving, &s, &ids);
  const PublishNode* space = Find(s, from + "_" + kHome);
  Check(space && space->parent == to && Find(s, from + "_f1") && Find(s, from + "_f1")->parent == from + "_" + kHome && Find(s, from + "_pin-1") && Find(s, from + "_pin-1")->parent == from + "_f1",
        "the receiving Profile's snapshot lists the Space, its folder and its pin under the ids the Hub has: a move, not a Space closed and another made");
  // A phone-made node moves with its Hub id, and only one node has it.
  NodeIds phone;
  phone.Adopt(from, "PHONE-SPACE-1", [](const std::string&) { return false; });
  const std::string raw = *phone.RawId(from, "PHONE-SPACE-1");
  MovedSpace phones;
  phones.from_profile = from;
  phones.to_profile = to;
  phones.space_from = raw;
  phones.space_to = raw;
  Check(KeepMovedSpace(phones, &phone) && phone.HubId(to, raw) == "PHONE-SPACE-1" && !phone.RawId(from, "PHONE-SPACE-1"), "a phone's own id goes with the Space, and the old Profile no longer has it");
  // What is left alone.
  NodeIds none;
  MovedSpace made_up;
  made_up.from_profile = from;
  made_up.to_profile = to;
  made_up.space_from = "home-" + from;
  made_up.space_to = kHome;
  Check(!KeepMovedSpace(made_up, &none) && none.empty(), "the made-up Home of a Profile with no Space cannot keep its id");
  MovedSpace same;
  same.from_profile = from;
  same.to_profile = from;
  same.space_from = same.space_to = kHome;
  Check(!KeepMovedSpace(same, &none) && !KeepMovedSpace(MovedSpace(), &none), "a move into the same Profile, or one with no Profiles, binds nothing");
  // Serialised and read again.
  const std::optional<NodeIds> again = NodeIds::Read(ids.Serialize());
  Check(again && again->HubId(to, kHome) == from + "_" + kHome, "the bindings are kept between runs");
  // The id a Preferences file holds.
  Check(ParseProfileSyncId("{\"crescent\":{\"profile_id\":\"abc\"}}") == std::optional<std::string>("abc") && ParseProfileSyncId("{}") == std::optional<std::string>("") && !ParseProfileSyncId("nope"),
        "the Profile's id in its Preferences: the id, none for a file that has none, not readable for text that is not one");
}

// The Profile as the collector reads it when `pins` are what window_pins keeps for it.
CollectedProfile Keeping(const std::vector<crescent::RetainedPin>& pins) {
  CollectedProfile p = Full();
  p.folders.clear();
  p.pins.clear();
  for (const crescent::RetainedPin& kept : pins) p.pins.push_back({kept.identity, kept.url, kept.title, "", kept.space, kept.folder, kept.favorite});
  return p;
}
PublishSnapshot SnapshotKeeping(const std::vector<crescent::RetainedPin>& pins) {
  PublishSnapshot s;
  AppendProfile(Keeping(pins), &s);
  return s;
}

// The browser quits with 100 pins, all told to the Hub, and the next session restore brings back only 80 of them: the record is whole, the windows are not. The list window_pins
// writes to the Profile's preferences (kept_pins.h) is what says the other 20 were never unpinned.
void APartialRestoreIsNotAnUnpin() {
  using crescent::RetainedPin;
  std::vector<RetainedPin> all;
  for (int i = 0; i < 100; ++i) {
    RetainedPin pin;
    pin.identity = "pin-" + std::to_string(i);
    pin.url = "https://example.com/" + std::to_string(i);
    pin.title = "Page " + std::to_string(i);
    pin.space = kHome;
    all.push_back(pin);
  }
  const crescent::sync::Published record = crescent::sync::PlanPublish(SnapshotKeeping(all), crescent::sync::Published(), "phsync01").after;
  const base::ListValue saved = crescent::EncodeKeptPins(all);
  const auto trashed = [&record](const std::vector<RetainedPin>& pins) {
    size_t n = 0;
    for (const auto& count : crescent::sync::CountDropped(SnapshotKeeping(pins), record)) n += count.dropped;
    return n;
  };

  const std::vector<RetainedPin> restored(all.begin(), all.begin() + 80);
  Check(trashed(restored) == 0 && crescent::sync::PlanPublish(SnapshotKeeping(restored), record, "phsync01").released.size() == 20, "from the windows alone, the 20 pins not restored are lost, not removed");
  const std::vector<RetainedPin> whole = crescent::WithCarriedPins(restored, crescent::DecodeKeptPins(saved), {});
  Check(whole.size() == 100 && trashed(whole) == 0 && crescent::sync::PlanPublish(SnapshotKeeping(whole), record, "phsync01").commands.empty(), "with the saved list, nothing is sent");

  // None restored at all, and some gone from the middle: the same, and the order stands (no move is sent).
  Check(crescent::sync::PlanPublish(SnapshotKeeping(crescent::WithCarriedPins({}, crescent::DecodeKeptPins(saved), {})), record, "phsync01").commands.empty(), "nothing restored: nothing is sent");
  std::vector<RetainedPin> holed = all;
  holed.erase(holed.begin() + 10, holed.begin() + 30);
  holed.erase(holed.begin());  // and the first
  const std::vector<RetainedPin> filled = crescent::WithCarriedPins(holed, crescent::DecodeKeptPins(saved), {});
  Check(crescent::sync::PlanPublish(SnapshotKeeping(filled), record, "phsync01").commands.empty(), "pins missing from the front and the middle come back to their places");

  // A pin unpinned just before the restart is not in the saved list: its removal is sent, and only that.
  std::vector<RetainedPin> unpinned = all;
  unpinned.erase(unpinned.begin() + 90);
  const std::vector<RetainedPin> after = crescent::WithCarriedPins(restored, crescent::DecodeKeptPins(crescent::EncodeKeptPins(unpinned)), {});
  CollectedProfile noted = Keeping(after);
  noted.removed_pins = {"pin-90"};
  PublishSnapshot unpin;
  AppendProfile(noted, &unpin);
  Check(after.size() == 99 && crescent::sync::PlanPublish(unpin, record, "phsync01").ops == 1, "an unpin from before the restart is still sent");

  // One a window holds that the list has not taken is read from the window, not from what was saved.
  Check(crescent::WithCarriedPins(restored, all, {"pin-85"}).size() == 99, "a pin a window holds is not carried beside it");

  // The first start with the list kept at all: there is none, so the record is what says what the Profile had. The pins not restored are not trashed; the record lets go of them, and
  // the apply side brings them back (publisher_test: lost pins). One removed here is still sent.
  CollectedProfile started = Keeping(restored);
  started.removed_pins = {"pin-90"};
  PublishSnapshot first;
  AppendProfile(started, &first);
  const crescent::sync::PublishPlan lost = crescent::sync::PlanPublish(first, record, "phsync01");
  Check(first.pins_kept && first.removed_pins.size() == 1 && first.removed_pins.begin()->second.size() == 1 && lost.released.size() == 19 && lost.ops == 1,
        "with no list yet only the pin removed here is sent as removed: " + std::to_string(lost.released.size()) + " kept, " + std::to_string(lost.ops) + " sent");
  // A saved list with a damaged entry loses that pin, on any start: nothing says it was removed, so it is not trashed either.
  base::ListValue damaged = saved.Clone();
  damaged[95].GetDict().Remove("url");
  const std::vector<RetainedPin> read_damaged = crescent::WithCarriedPins(restored, crescent::DecodeKeptPins(damaged), {});
  const crescent::sync::PublishPlan one_lost = crescent::sync::PlanPublish(SnapshotKeeping(read_damaged), record, "phsync01");
  Check(read_damaged.size() == 99 && trashed(read_damaged) == 0 && one_lost.commands.empty() && one_lost.released.size() == 1, "a damaged entry of the saved list trashes nothing");

  // What the windows get back: the pins no tab shows, each in its Space and folder while those are there.
  std::vector<RetainedPin> kept(all.begin(), all.begin() + 5);
  kept[1].space = "gone";
  kept[1].folder = "gone-folder";
  kept[2].folder = "f";
  kept[3].folder = "elsewhere";
  kept[4].favorite = true;
  kept[4].folder = "f";
  const std::vector<RetainedPin> back = crescent::PinsToBringBack(kept, {"pin-0"}, {kHome, "other"}, {{"f", kHome}, {"elsewhere", "other"}});
  Check(back.size() == 4 && back[0].identity == "pin-1" && back[0].space == kHome && back[0].folder.empty(), "a pin whose Space is gone comes back in the first one");
  Check(back.size() == 4 && back[1].folder == "f" && back[2].folder.empty() && back[3].folder.empty() && back[3].favorite, "a folder is kept only where it is in the pin's Space");
  Check(crescent::PinsToBringBack(kept, {}, {}, {}).empty(), "with no Space there is nowhere to put one");

  // What is saved is read again as it was.
  RetainedPin full = all.front();
  full.folder = "folder";
  full.name = u"Mine";
  full.emoji = u"x";
  full.added_ms = 1'700'000'000'001;
  full.snooze_until_ms = 1'800'000'000'002;
  full.favorite = true;
  full.own_space = "own-space";  // (finding 14: the place the pin belongs while its tab stands elsewhere is kept with it, so that it survives a restart)
  full.own_folder = "own-folder";
  const std::vector<RetainedPin> read = crescent::DecodeKeptPins(crescent::EncodeKeptPins({full}));
  // Every member by name, so that a field added to RetainedPin stops this compiling until it is saved (or, as the split view, is not).
  const auto fields = [](const RetainedPin& pin) {
    const auto& [identity, space, folder, url, title, name, emoji, added_ms, split, favorite, snooze_until_ms, own_space, own_folder] = pin;
    (void)split;
    return std::make_tuple(identity, space, folder, url, title, name, emoji, added_ms, favorite, snooze_until_ms, own_space, own_folder);
  };
  Check(read.size() == 1 && fields(read[0]) == fields(full), "every field of a saved pin is read back");
}

}  // namespace

// What the person deleted here (crescent/removal_markers.h, docs/plans/removals-without-questions.md 7.1 and 7.2): the snapshot notes removals, a marker of this vault that is not finished names the thing's
// Hub id, and the others do nothing.
void DeletionsAreNoted() {
  using crescent::removals::Marker;
  using crescent::removals::Noted;
  const CollectedProfile full = Full();
  const auto marker = [](const std::string& id, const std::string& type, const std::string& thing, const std::string& vault = "", const std::string& hub = "") {
    Marker m;
    m.id = id;
    m.type = type;
    m.thing = thing;
    m.vault = vault;
    m.hub = hub;
    return m;
  };
  const std::string gone_pin = "pin-gone", gone_folder = "folder-gone";
  CollectedProfile read = full;
  read.markers = {marker("m1", "pin", gone_pin), marker("m2", "folder", gone_folder), marker("m3", "space", "aaaaaaaa-0000-4000-8000-000000000009", "other-vault", "x_y"), marker("m4", "pin", "pin-1")};
  const auto hub_id = [&](const std::string& raw) { return std::string(kProfile) + "_" + raw; };

  PublishSnapshot off;
  AppendProfile(read, &off);
  Check(!off.removals_noted && off.removals.empty(), "with no record of deletions the snapshot notes none (a missing thing is trashed as it always was)");

  Noted noted;
  noted.on = true;
  noted.vault = "vault-1";
  PublishSnapshot on;
  AppendProfile(read, &on, nullptr, true, &noted);
  Check(on.removals_noted, "with it, the snapshot notes removals");
  Check(on.removals.size() == 2 && on.removals.at(hub_id(gone_pin)).marker == "m1" && on.removals.at(hub_id(gone_folder)).marker == "m2" && on.removals.at(hub_id(gone_pin)).profile == kProfile, "a marker names the thing's Hub id, whatever its type, and the Profile it hangs on");
  Check(noted.use.other_vault.count("m3") == 1 && !on.removals.count("x_y"), "a marker made for another vault does nothing");
  Check(noted.withdrawn == std::set<std::string>({"m4"}) && noted.use.finished.empty(), "a marker of a pin that is in the list again ends: the person has it");
  Check(!on.removals.count(hub_id("pin-1")), "and names nothing");

  // A finished marker does nothing, and a missing file finishes nothing.
  Noted finished;
  finished.on = true;
  finished.vault = "vault-1";
  finished.file.vault = "vault-1";
  finished.file.finished = {"m1"};
  PublishSnapshot after;
  AppendProfile(read, &after, nullptr, true, &finished);
  Check(after.removals.size() == 1 && !after.removals.count(hub_id(gone_pin)) && finished.use.finished.count("m1") == 1, "a marker that is in removals.json as finished does nothing");

  // A marker whose Hub id the ids do not give now is never used: nothing is trashed for an id that changed.
  read.markers = {marker("m5", "pin", gone_pin, "vault-1", "phone-made-id")};
  Noted contradicted;
  contradicted.on = true;
  contradicted.vault = "vault-1";
  PublishSnapshot unused;
  AppendProfile(read, &unused, nullptr, true, &contradicted);
  Check(unused.removals.empty() && contradicted.use.contradicted.count("m5") == 1, "a marker whose stored Hub id the ids contradict trashes nothing");
  NodeIds ids;
  ids.Keep(kProfile, gone_pin, "phone-made-id");
  PublishSnapshot agreed;
  Noted agree;
  agree.on = true;
  agree.vault = "vault-1";
  AppendProfile(read, &agreed, &ids, true, &agree);
  Check(agreed.removals.count("phone-made-id") == 1 && agree.use.contradicted.empty(), "and one the ids agree with is used");

  // A Profile that is not read cannot say what is in its folders and pins: a marker for a thing the browser has not read is not withdrawn by their absence.
  read.markers = {marker("m6", "pin", "pin-1"), marker("m7", "space", kHome)};
  Noted unread;
  unread.on = true;
  unread.vault = "vault-1";
  PublishSnapshot listed;
  AppendProfile(read, &listed, nullptr, /*covered=*/false, &unread);
  Check(unread.withdrawn == std::set<std::string>({"m7"}), "a Profile that is only listed withdraws by its Spaces, not by its pins");

  // The Preferences file of a Profile with no window carries its markers.
  const std::string windowless = std::string("{\"crescent\":{\"profile_id\":\"") + kProfile + "\",\"removal_markers\":[{\"id\":\"a1\",\"thing\":\"" + kHome + "\",\"type\":\"space\",\"vault\":\"v\",\"hub\":\"h\"},{\"id\":\"bad id\",\"thing\":\"x\",\"type\":\"pin\"}]}}";
  const std::optional<CollectedProfile> parsed = ParseWindowlessProfile(windowless, "Work");
  Check(parsed && parsed->markers.size() == 1 && parsed->markers[0].id == "a1" && parsed->markers[0].hub == "h", "a Profile with no window gives its markers, an unfit one left out");

  // A new marker is something to send though no node changed; and so is its absence.
  PublishSnapshot a = on, b = on;
  b.removals.clear();
  Check(SnapshotKey(a) != SnapshotKey(b), "a new marker changes what is sent");
  b = on;
  Check(SnapshotKey(a) == SnapshotKey(b), "the same markers do not");
}

// The Profile's sync id in a file of its folder (profile_id_file.h): what it holds, when it is taken back, and when a copy of a folder does not take it.
void ProfileIdFile() {
  const std::string id = kProfile;
  Check(crescent::ParseProfileId(crescent::SerializeProfileId(id)) == id, "the id is written as a line and read back");
  Check(!crescent::ParseProfileId("not an id\n") && !crescent::ParseProfileId("") && !crescent::ParseProfileId(std::string(kProfile) + " x"), "text that is not one id alone is no id");
  Check(!crescent::ParseProfileId("11111111-1111-4111-8111-11111111111G"), "and not a damaged one");
  { crescent::IdFacts own; own.from_file = id; Check(crescent::ChooseProfileId(own) == crescent::IdChoice::kTakeFile, "a Profile that lost its id takes the file's when nobody else has it");
    own.used_by_others = {id}; Check(crescent::ChooseProfileId(own) == crescent::IdChoice::kMake, "not when another Profile of this browser holds it (a folder that was copied has the same file)");
    crescent::IdFacts none; Check(crescent::ChooseProfileId(none) == crescent::IdChoice::kMake, "and nothing from a file that is missing or unreadable"); }
  Check(crescent::ProfileIdFileNeedsWriting(std::nullopt, id) && crescent::ProfileIdFileNeedsWriting(std::string("other"), id) && !crescent::ProfileIdFileNeedsWriting(id, id), "the file is written when it is missing or says another id, not when it agrees");

  // What a Profile with no id gets (ChooseProfileId): the file's, the link's, or a new one, in that order; and when to wait for the links.
  const std::string hub = "22222222-2222-4222-8222-222222222222";
  crescent::IdFacts facts;
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kMake, "a Profile with no id, no file and no pairing gets a new one");
  facts.new_profile = true;
  facts.pairing_on_disk = true;
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kMake, "a Profile made a moment ago gets one at once, also on a computer that joined: it never had an id to lose");
  facts.new_profile = false;
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kWait, "a Profile that is not new, on a computer that joined, with no id and no file waits for the links");
  facts.links_known = true;
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kMake, "and gets a new one when its folder is not linked");
  facts.linked_id = hub;
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kTakeLink, "the Hub Profile's id when its folder is linked");
  facts.used_by_others = {hub};
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kMake, "unless another Profile here holds it");
  facts.used_by_others.clear();
  facts.linked_id = "not an id";
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kMake, "and never an id that is none");
  facts.linked_id = hub;
  facts.from_file = id;
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kTakeFile, "the file comes before the link");
  facts.used_by_others = {id};
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kTakeLink, "a copied folder (the file's id is held by the original) takes its own link, if it has one");
  facts.pairing_on_disk = false;
  Check(crescent::ChooseProfileId(facts) == crescent::IdChoice::kMake, "or else gets a new id");

  // Review 2, point 5: of two loaded Profiles with one id, the linked one keeps it, else the older folder; each answers the opposite of the other.
  Check(crescent::YieldsItsId(false, true, 5, 9, "Profile 1", "Default") && !crescent::YieldsItsId(true, false, 9, 5, "Default", "Profile 1"), "the Profile linked to a Hub Profile keeps the id, whatever the folders' ages");
  Check(crescent::YieldsItsId(false, false, 9, 5, "Default", "Profile 1") && !crescent::YieldsItsId(false, false, 5, 9, "Profile 1", "Default"), "else the older folder keeps it");
  Check(crescent::YieldsItsId(false, false, 0, 0, "Profile 2", "Profile 1") != crescent::YieldsItsId(false, false, 0, 0, "Profile 1", "Profile 2"), "ages unknown or equal: the folder names decide, and the two never both give way (nor both keep it)");

  // Finding 12: the reservation marker says "reserved" only until the link is made; and what cannot be read of the other folders counts as "may hold it".
  crescent::IdFacts reserved;
  reserved.marker = true;
  reserved.pairing_on_disk = true;
  reserved.from_file = id;
  Check(crescent::ChooseProfileId(reserved) == crescent::IdChoice::kWait, "a folder reserved for a join waits while the links are not read");
  reserved.links_known = true;
  Check(crescent::ChooseProfileId(reserved) == crescent::IdChoice::kWait, "and while the links do not name it");
  reserved.linked_id = hub;
  Check(crescent::ChooseProfileId(reserved) == crescent::IdChoice::kTakeFile, "once the link is made the marker reserves nothing: the Profile that lost its id takes it back from its file");
  reserved.from_file = std::nullopt;
  Check(crescent::ChooseProfileId(reserved) == crescent::IdChoice::kTakeLink, "or from the link");
  crescent::IdFacts no_join = reserved;
  no_join.pairing_on_disk = false;
  no_join.linked_id = std::nullopt;
  no_join.links_known = false;
  Check(crescent::ChooseProfileId(no_join) == crescent::IdChoice::kMake, "a marker with no pairing on this computer reserves nothing (the join is gone)");
  crescent::IdFacts unread;
  unread.from_file = id;
  unread.others_unreadable = true;
  Check(crescent::ChooseProfileId(unread) == crescent::IdChoice::kRetry, "a folder that cannot be read may hold the id: it is not taken, and the Profile looks again");
  unread.others_unreadable = false;
  Check(crescent::ChooseProfileId(unread) == crescent::IdChoice::kTakeFile, "and is taken once every folder can be read");
}

// ids.json is kept twice, and the ids are read from the second copy when the first is missing, empty or not whole (phone_sync_collect.h: ChooseIdsText).
void IdsAreKeptTwice() {
  NodeIds ids;
  ids.Keep(kProfile, "pin-a", "phone-made-id");
  const std::string whole = ids.Serialize();
  Check(ChooseIdsText(whole, std::nullopt) == whole, "the first copy is used when it is whole");
  Check(ChooseIdsText(std::string(), whole) == whole, "the second when the first is not there");
  Check(ChooseIdsText(std::nullopt, whole) == whole, "or cannot be read");
  Check(ChooseIdsText(std::string("{not ids"), whole) == whole, "or is damaged");
  Check(ChooseIdsText(whole, std::string("{not ids")) == whole, "and a damaged second copy is never taken over a whole first");
  Check(ChooseIdsText(std::string(), std::string()) == std::string(), "with neither there, nothing is kept yet");
  Check(ChooseIdsText(std::string(), std::string("{not ids")) == std::nullopt && ChooseIdsText(std::string(), std::nullopt) == std::nullopt, "a first copy that is not there with a second that is damaged or cannot be read is lost, not 'nothing yet'");
  Check(ChooseIdsText(std::string("{not ids"), std::string("{also not")) == std::string("{not ids"), "with neither whole, the first as it was read");
  Check(ChooseIdsText(std::nullopt, std::nullopt) == std::nullopt, "and an unreadable one stays unreadable");
}

// Finding 16: ids.json is read and written through its two copies only, in a move of a Space while phone sync is off, and removals.json goes with the Hub when it moves.
void TheTwoCopiesAndTheCarriedFile() {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a folder to work in");
  const base::FilePath file = dir.GetPath().AppendASCII("ids.json");
  const std::string from = "11111111-1111-4111-8111-111111111111", to = "22222222-2222-4222-8222-222222222222";
  NodeIds unrelated;
  unrelated.Keep(kProfile, "pin-x", "phone-made-x");
  Check(WriteIdsFile(file, unrelated.Serialize()) && base::PathExists(file.AddExtensionASCII("backup")), "both copies are written");
  MovedSpace moved;
  moved.from_profile = from;
  moved.to_profile = to;
  moved.space_from = kHome;
  moved.space_to = kHome;
  moved.pins = {"pin-1"};
  const std::vector<MovedSpace> moves = {moved};
  // The first copy is gone, the second holds what the Hub knows: the move starts from that, and does not overwrite unrelated mappings with an empty start.
  Check(base::DeleteFile(file), "the first copy is lost");
  Check(KeepMovedSpacesInFile(file, moves), "a move with phone sync off is put into the ids");
  const std::optional<std::string> text = ReadIdsFile(file);
  const std::optional<NodeIds> after = text ? NodeIds::Read(*text) : std::nullopt;
  Check(after && after->HubId(kProfile, "pin-x") == "phone-made-x" && after->HubId(to, "pin-1") == from + "_pin-1", "what the second copy held is kept, and the move is in");
  Check(base::PathExists(file) && base::PathExists(file.AddExtensionASCII("backup")) && IdsFileHolds(file, moves), "both copies are there again and hold the move");
  // The first copy is damaged afterwards: the read-back still finds the move (in the second), and a later write puts both right.
  Check(base::WriteFile(file, "{not ids"), "the first copy is damaged");
  Check(IdsFileHolds(file, moves), "the second copy answers");
  Check(KeepMovedSpacesInFile(file, moves) && ChooseIdsText(ReadSyncFile(file), ReadSyncFile(file.AddExtensionASCII("backup"))) == ReadSyncFile(file), "writing the same move again makes the first copy whole");
  // Neither copy can be read: left as it is, the entry stays.
  const base::FilePath none = dir.GetPath().AppendASCII("none").AppendASCII("ids.json");
  Check(base::CreateDirectory(none.DirName()) && base::WriteFile(none, "{not ids") && base::WriteFile(none.AddExtensionASCII("backup"), "{nor this") && !KeepMovedSpacesInFile(none, moves), "ids that cannot be read are left as they are");
  // removals.json goes with the Hub: none is nothing to carry, one is carried whole.
  const base::FilePath old_hub = dir.GetPath().AppendASCII("old"), new_hub = dir.GetPath().AppendASCII("new");
  Check(base::CreateDirectory(old_hub) && CarrySyncFile(old_hub, new_hub, "removals.json") && !base::PathExists(new_hub.AppendASCII("removals.json")), "no removals.json: nothing is carried");
  const std::string ledger = "{\"v\":1,\"vault\":\"v1\",\"finished\":[\"m1\"]}";
  Check(base::WriteFile(old_hub.AppendASCII("removals.json"), ledger) && CarrySyncFile(old_hub, new_hub, "removals.json"), "removals.json is carried");
  std::string carried;
  Check(base::ReadFileToString(new_hub.AppendASCII("removals.json"), &carried) && carried == ledger, "whole, as it was");
  Check(base::WriteFile(old_hub.AppendASCII("removals.json"), "") && !CarrySyncFile(old_hub, new_hub, "removals.json"), "one that is there and empty is not carried as nothing: the move waits");
}

// What the publisher is told for 7.6 and 7.9: the pins and folders put in the first Space only because their own place is missing here, and the untouched stand-in Homes (Hub ids).
void DisplacedAndStandIn() {
  CollectedProfile p = Full();
  p.pins.push_back({"pin-lost", "https://example.com/l", "Lost", "", "aaaaaaaa-0000-4000-8000-0000000000ff", "", false});   // its Space is not here
  p.pins.push_back({"pin-in-folder", "https://example.com/m", "M", "", "aaaaaaaa-0000-4000-8000-0000000000ff", "f1", false});  // its Space is not here, its folder is
  p.folders.push_back({"f-lost", "Lost folder", "aaaaaaaa-0000-4000-8000-0000000000ff", "", std::nullopt, std::nullopt});
  // Finding 14: its Space is here but its folder is gone: it is shown at the top of the Space, which is not its place either (a send would move it there).
  p.pins.push_back({"pin-folder-lost", "https://example.com/n", "N", "", "aaaaaaaa-0000-4000-8000-000000000001", "f-gone", false});
  p.folders.push_back({"f-sub", "Sub", "aaaaaaaa-0000-4000-8000-000000000001", "f-gone", std::nullopt, std::nullopt});
  // Finding 14: a pin the start put back at the top of its Space (its folder was gone) stands where it was put, in a folder and a Space that are here: not where the Hub has it, so displaced.
  p.pins.push_back({"pin-put-back", "https://example.com/o", "O", "", kHome, "", false});
  p.pins.back().put_elsewhere = true;
  crescent::removals::Noted noted;
  PublishSnapshot s;
  AppendProfile(p, &s, nullptr, true, &noted);
  const auto hub = [&](const std::string& raw) { return std::string(kProfile) + "_" + raw; };
  Check(s.displaced == std::set<std::string>({hub("pin-lost"), hub("f-lost"), hub("pin-folder-lost"), hub("f-sub"), hub("pin-put-back")}), "a pin or folder whose Space or folder is missing, or that the start put elsewhere, is displaced; one whose folder and Space are here is not");
  Check(s.stand_in_spaces.empty(), "no stand-in, none told");
  p.spaces.push_back({"aaaaaaaa-0000-4000-8000-0000000000aa", "Home", "", /*stand_in=*/true});
  crescent::removals::Noted with_stand_in;
  PublishSnapshot t;
  AppendProfile(p, &t, nullptr, true, &with_stand_in);
  Check(t.stand_in_spaces == std::set<std::string>({hub("aaaaaaaa-0000-4000-8000-0000000000aa")}), "an untouched stand-in Home is told, by its Hub id");
  Check(Find(t, hub("aaaaaaaa-0000-4000-8000-0000000000aa")) != nullptr, "and is a node of the snapshot, which the publisher never sends");
  // Finding 11: the stand-in counts as no real Space wherever the question is asked, the Profile's own Spaces do.
  Check(!IsRealSpace(t, *Find(t, hub("aaaaaaaa-0000-4000-8000-0000000000aa"))), "a stand-in is no real Space");
  size_t real = 0;
  for (const PublishNode& node : t.nodes) real += IsRealSpace(t, node);
  Check(real == p.spaces.size() - 1 && real >= 1, "every other Space of the Profile is one, and the Profile node and pins are not");
  PublishSnapshot only_stand_in;
  CollectedProfile alone = p;
  alone.pins.clear();
  alone.folders.clear();
  alone.spaces = {{"aaaaaaaa-0000-4000-8000-0000000000aa", "Home", "", /*stand_in=*/true}};
  AppendProfile(alone, &only_stand_in, nullptr, true, &with_stand_in);
  Check(std::none_of(only_stand_in.nodes.begin(), only_stand_in.nodes.end(), [&](const PublishNode& node) { return IsRealSpace(only_stand_in, node); }), "a Profile with only its stand-in has no real Space");
  PublishSnapshot off;
  AppendProfile(p, &off);
  Check(Find(off, hub("pin-lost")) != nullptr, "with no record asked for, the snapshot is what it was");
}

// Finding 5 of the browser-side review: lost ids are recovered by the id the browser adopted the Hub's thing with, and by nothing else. A name, an address or being the only Space left says nothing about
// a thing the person made since, and two different things are never joined into one.
void LostIdsAreMatchedByIdAlone() {
  const std::string hub_space = "hub-space-0001", hub_pin = "hub-pin-0001";
  crescent::sync::Published record;
  {
    crescent::sync::Published::Entry space;
    space.type = "space";
    space.parent = kProfile;
    space.owner = kProfile;
    space.pos = "a1";  // (a record entry with no valid position is left out when the text is read)
    space.meta = "{\"name\":\"Reading\"}";
    record.entries[hub_space] = space;
    crescent::sync::Published::Entry pin;
    pin.type = "pin";
    pin.parent = hub_space;
    pin.owner = kProfile;
    pin.pos = "a1";
    pin.content = "{\"url\":\"https://example.com/a\"}";
    record.entries[hub_pin] = pin;
  }
  const std::string record_text = record.Serialize();
  Check(crescent::sync::Published::Parse(record_text).entries.size() == 2, "the record the test makes reads back whole (else every check below would hold for nothing)");
  std::map<std::string, crescent::sync::HubNode> hub;
  crescent::sync::HubNode hub_space_node, hub_pin_node;
  hub_space_node.type = "space";
  hub_space_node.parent = kProfile;
  hub_pin_node.type = "pin";
  hub_pin_node.parent = hub_space;
  hub[hub_space] = hub_space_node;
  hub[hub_pin] = hub_pin_node;
  const std::set<std::string> profiles = {kProfile};
  const auto trace = [](base::DictValue) {};
  const auto snapshot_with = [&](std::vector<PublishNode> nodes) {
    PublishSnapshot s;
    s.covered.insert(kProfile);
    PublishNode profile;
    profile.id = kProfile;
    profile.type = "profile";
    profile.parent = "root";
    profile.name = "Personal";
    s.nodes.push_back(profile);
    for (PublishNode& node : nodes) s.nodes.push_back(std::move(node));
    return s;
  };
  const auto node = [&](const std::string& raw, const std::string& type, const std::string& parent, const std::string& name, const std::string& url) {
    PublishNode n;
    n.id = std::string(kProfile) + "_" + raw;
    n.type = type;
    n.parent = parent;
    n.name = name;
    n.url = url;
    return n;
  };
  // The files that say what is known (docs/plans/all-profiles-sync.md, section 10): ids that are an older copy than the record are as good as none, and a Profile's marks are read from its preferences, loaded or not.
  {
    crescent::sync::Published written = record;
    written.ids_number = 3;
    NodeIds ids;
    ids.Keep(kProfile, "a", "b");
    ids.Keep(kProfile, "c", "d");
    const std::string old_text = ids.Serialize();
    ids.Keep(kProfile, "e", "f");
    Check(ids.number() == 3 && NodeIds::Read(ids.Serialize())->number() == 3 && NodeIds::Read(old_text)->number() == 2, "every change of the ids has a number, which is kept with them");
    const NodeIds old = *NodeIds::Read(old_text), none;
    Check(!IdsAreLost(&ids, false, written.Serialize(), true) && IdsAreLost(&old, false, written.Serialize(), true), "ids with a lower number than the record was written with are an old copy");
    Check(!IdsAreLost(&none, false, record_text, true) && IdsAreLost(&none, true, record_text, false) && IdsAreLost(nullptr, false, record_text, false), "a file of an earlier build has none and is taken as it is; one that is missing or cannot be read is lost");
    Check(IdsAreLost(&none, true, "", true) && !IdsAreLost(&none, true, "", false), "also with the record gone, when a Profile is linked; the very first time there is nothing to lose");
    crescent::sync::ProfileStamp stamp;
    stamp.Change("one");
    stamp.Written("one.1");
    stamp.Change("two");
    const std::optional<base::DictValue> pref = base::JSONReader::ReadDict(base::WriteJson(StampToPref(stamp)).value(), base::JSON_PARSE_RFC);
    Check(pref && StampFromPref(*pref).recorded == "one.1" && StampFromPref(*pref).since == std::vector<std::string>{"two.1"} && StampFromPref(base::DictValue()).Now().empty(), "the marks are kept as they are");
    crescent::sync::Published marked = record;
    marked.entries[kProfile].type = "profile";
    marked.entries[kProfile].parent = "root";
    marked.entries[kProfile].pos = "m";
    marked.entries[kProfile].made_with = "two.1";
    Check(RecordMarks(marked.Serialize()) == std::map<std::string, std::string>{{kProfile, "two.1"}}, "and read from the record");
  }
  // One number for each Profile's library: what Settings calls "sent" rests on it.
  {
    PublishSnapshot s = snapshot_with({node("s1", "space", kProfile, "Home", ""), node("p1", "pin", std::string(kProfile) + "_s1", "", "https://example.com/a")});
    const auto sent = LibraryKeys(s);
    Check(sent.size() == 1 && UnsentLibraries(sent, sent).empty() && UnsentLibraries(sent, {}).count(kProfile) == 1, "a library that was sent is not waiting; one that never was is");
    s.nodes.back().title = "Another title of the page";
    PublishNode tab = node("t1", "tab", "today:" + std::string(kProfile) + "_s1", "", "https://example.com/t");
    s.nodes.push_back(tab);
    Check(UnsentLibraries(LibraryKeys(s), sent).empty(), "a page's title and the open tabs are nothing a person waits for");
    s.nodes[2].parent = "fav:" + std::string(kProfile);
    Check(UnsentLibraries(LibraryKeys(s), sent).count(kProfile) == 1, "a pin that moved is");
  }
  // The ids and the record both lost: what the Hub has of the Profile is what is looked for.
  {
    NodeIds ids;
    ids.set_lost(true);
    const PublishSnapshot s = snapshot_with({node(hub_space, "space", kProfile, "Reading", ""), node(hub_pin, "pin", std::string(kProfile) + "_" + hub_space, "A", "https://example.com/a")});
    std::map<std::string, crescent::sync::HubNode> whole = hub;
    whole[kProfile].type = "profile";
    whole[kProfile].parent = "root";
    Check(RecoverLostIds(s, profiles, ids, whole, "", {}, trace) && ids.HubId(kProfile, hub_space) == hub_space && ids.HubId(kProfile, hub_pin) == hub_pin, "with the record gone too, the ids are made again from the Hub");
    Check(!RecoverLostIds(s, profiles, ids, whole, "", {}, trace), "and once they are, nothing changes any more");
  }
  // A pin that a merge bound to the Hub's by its address, and the ids lost: the same page in the same place under an id nobody knows is that pin. With the ids there it is another one.
  {
    std::map<std::string, crescent::sync::HubNode> with_address = hub;
    with_address[hub_pin].content = "{\"title\":\"A\",\"url\":\"https://example.com/a\"}";
    NodeIds ids;
    ids.Keep(kProfile, hub_space, hub_space);
    PublishSnapshot s = snapshot_with({node(hub_space, "space", kProfile, "Reading", ""), node("11111111-1111-4111-8111-111111111111", "pin", hub_space, "A", "https://example.com/a")});
    s.nodes[1].id = hub_space;
    Check(!RecoverLostIds(s, profiles, ids, with_address, record_text, {}, trace), "with the ids there, the same address is another pin");
    ids.set_lost(true);
    Check(RecoverLostIds(s, profiles, ids, with_address, record_text, {}, trace) && ids.HubId(kProfile, "11111111-1111-4111-8111-111111111111") == hub_pin, "with the ids lost it is the one the record has here");
  }
  // The thing of a marker that is bound already changes nothing, so that a round does not end for it again and again.
  {
    NodeIds ids;
    const std::map<std::string, std::set<std::string>> marked = {{kProfile, {hub_pin}}};
    const PublishSnapshot s = snapshot_with({node(hub_space, "space", kProfile, "Reading", "")});
    ids.Keep(kProfile, hub_space, hub_space);
    Check(RecoverLostIds(s, profiles, ids, hub, record_text, marked, trace) && !RecoverLostIds(s, profiles, ids, hub, record_text, marked, trace), "a deleted thing is bound once");
  }
  // The browser has the thing under the id it adopted it with: its raw id is the Hub's id. It is bound.
  {
    NodeIds ids;
    const PublishSnapshot s = snapshot_with({node(hub_space, "space", kProfile, "Reading", ""), node(hub_pin, "pin", std::string(kProfile) + "_" + hub_space, "A", "https://example.com/a")});
    Check(RecoverLostIds(s, profiles, ids, hub, record_text, {}, trace) && ids.HubId(kProfile, hub_space) == hub_space && ids.HubId(kProfile, hub_pin) == hub_pin, "the thing the browser adopted from the Hub is bound to it by its id");
  }
  // Review 2: a pin the person deleted has no node to match, but an open marker names its browser id: the id recovery binds it, so that the marker is sent under the pin's real Hub id and not under a guess.
  {
    NodeIds ids;
    const PublishSnapshot s = snapshot_with({node(hub_space, "space", kProfile, "Reading", "")});
    const std::map<std::string, std::set<std::string>> marked = {{kProfile, {hub_pin}}};
    Check(RecoverLostIds(s, profiles, ids, hub, record_text, marked, trace) && ids.HubId(kProfile, hub_pin) == hub_pin, "a deleted pin is bound to its Hub id by the marker that names it");
    NodeIds none;
    {
      // A Profile that cannot be read when the ids are lost is remembered, and recovered when a window reads it; until then nothing of it is sent from a read with no window.
      NodeIds lost;
      lost.set_lost(true);
      const std::set<std::string> two = {kProfile, "99999999-9999-4999-8999-999999999999"};
      crescent::sync::PublishSnapshot all = s;
      Check(RecoverIdsByProfile(all, all.covered, two, lost, hub, record_text, {}, trace) && lost.unrecovered() == std::set<std::string>{"99999999-9999-4999-8999-999999999999"}, "the unread Profile is left to recover");
      const std::optional<NodeIds> kept = NodeIds::Read(lost.Serialize());
      Check(kept && kept->unrecovered() == lost.unrecovered(), "and is kept with the ids");
      // An old copy that lacks nothing: made again once, and newer than the record from then on.
      crescent::sync::Published later = crescent::sync::Published::Parse(record_text);
      later.ids_number = 40;
      const std::string later_text = later.Serialize();
      NodeIds behind = *NodeIds::Read(lost.Serialize());
      Check(IdsAreLost(&behind, false, later_text, true), "a number below the record's is an old copy");
      behind.set_lost(true);
      const bool made_again = RecoverIdsByProfile(all, all.covered, two, behind, hub, later_text, {}, trace);
      const NodeIds saved = *NodeIds::Read(behind.Serialize());
      Check(made_again && !IdsAreLost(&saved, false, later_text, true), "which is made again, saved, and not taken for lost at the next read");
      Check(!RecoverIdsByProfile(all, all.covered, two, behind, hub, later_text, {}, trace), "so that it is over");
      lost.set_lost(false);
      Check(!RecoverIdsByProfile(all, {}, two, lost, hub, record_text, {}, trace) && !lost.unrecovered().empty(), "a read with no window of it recovers nothing");
      // Read with no window, and something the record has is not found again (here the pin): what is unknown may be the same thing under another id, so the Profile waits for its window.
      NodeIds closed;
      closed.set_lost(true);
      RecoverIdsByProfile(all, {}, {kProfile}, closed, hub, record_text, {}, trace);
      Check(closed.unrecovered().empty() && closed.HubId(kProfile, hub_space) == hub_space, "one read with no window that only lacks something goes on, with what was found bound: there is nothing in it that could be that thing");
      const PublishSnapshot other_pin = snapshot_with({node(hub_space, "space", kProfile, "Reading", ""), node("pin-since", "pin", std::string(kProfile) + "_" + hub_space, "B", "https://example.com/b")});
      NodeIds unsure;
      unsure.set_lost(true);
      RecoverIdsByProfile(other_pin, {}, {kProfile}, unsure, hub, record_text, {}, trace);
      Check(unsure.unrecovered() == std::set<std::string>{kProfile} && unsure.HubId(kProfile, hub_space) == hub_space, "one that has an unknown pin too waits: that may be the same pin under another id");
      NodeIds deletion;
      deletion.set_lost(true);
      RecoverIdsByProfile(all, {}, {kProfile}, deletion, hub, record_text, {{kProfile, {"another-thing"}}}, trace);
      Check(deletion.unrecovered() == std::set<std::string>{kProfile}, "and so does one with a deletion of something unknown");
      // ids.json a day old (put back from a copy): it is there, and does not know what was adopted since. Found again in a Profile with a window and in one with none; of one that is only listed, the Spaces.
      for (const bool window : {true, false}) {
        NodeIds old;
        const std::set<std::string> windowed = window ? std::set<std::string>{kProfile} : std::set<std::string>();
        const PublishSnapshot both = snapshot_with({node(hub_space, "space", kProfile, "Reading", ""), node(hub_pin, "pin", std::string(kProfile) + "_" + hub_space, "A", "https://example.com/a")});
        Check(RecoverIdsByProfile(both, windowed, {kProfile}, old, hub, record_text, {}, trace) && old.HubId(kProfile, hub_space) == hub_space && old.HubId(kProfile, hub_pin) == hub_pin && old.unrecovered().empty(),
              window ? "ids a day old: what the browser adopted since is bound again" : "ids a day old, and no window: the same");
      }
      NodeIds old;
      PublishSnapshot only_listed = snapshot_with({node(hub_space, "space", kProfile, "Reading", "")});
      only_listed.covered = {"99999999-9999-4999-8999-999999999999"};
      Check(RecoverIdsByProfile(only_listed, only_listed.covered, {kProfile}, old, hub, record_text, {}, trace) && old.HubId(kProfile, hub_space) == hub_space && old.unrecovered().empty(), "ids a day old, a Profile that is only listed: its Space is bound again");
      NodeIds unknown;
      PublishSnapshot unknown_space = snapshot_with({node("made-since", "space", kProfile, "Reading", "")});
      unknown_space.covered = {"99999999-9999-4999-8999-999999999999"};
      Check(RecoverIdsByProfile(unknown_space, unknown_space.covered, {kProfile}, unknown, hub, record_text, {}, trace) && unknown.unrecovered() == std::set<std::string>{kProfile}, "and one that lacks a Space and has an unknown one waits for its window");
      Check(!RecoverIdsByProfile(unknown_space, unknown_space.covered, {kProfile}, unknown, hub, record_text, {}, trace), "which is said once: the next round changes nothing");
      // A page of this browser's own making that is gone with no note is gone: what is new beside it does not wait. With the whole file lost it might be the same page, and waits.
      const std::string own = std::string(kProfile) + "_77777777-7777-4777-8777-777777777777";
      crescent::sync::Published own_record = crescent::sync::Published::Parse(record_text);
      own_record.entries[own] = own_record.entries[hub_pin];
      auto own_hub = hub;
      own_hub[own] = own_hub[hub_pin];
      const PublishSnapshot beside = snapshot_with({node(hub_space, "space", kProfile, "Reading", ""), node(hub_pin, "pin", std::string(kProfile) + "_" + hub_space, "A", "https://example.com/a"), node("pin-since", "pin", std::string(kProfile) + "_" + hub_space, "B", "https://example.com/b")});
      for (const bool lost_whole : {false, true}) {
        NodeIds some;
        some.set_lost(lost_whole);
        RecoverIdsByProfile(beside, {}, {kProfile}, some, own_hub, own_record.Serialize(), {}, trace);
        Check(some.unrecovered().empty() != lost_whole, lost_whole ? "with the file lost, one page gone and one new: the Profile waits" : "with the ids there, a page of its own that is gone and a new one: it goes on");
      }
      NodeIds whole;
      whole.set_lost(true);
      RecoverIdsByProfile(all, {}, {kProfile}, whole, hub, record_text, marked, trace);
      Check(whole.unrecovered().empty(), "and one of which everything was found (the pin by its marker) does not");
    }
    Check(!RecoverLostIds(snapshot_with({}), profiles, none, hub, record_text, {{kProfile, {"another-thing"}}}, trace) && none.empty(), "a marker that names something else binds nothing");  // (a snapshot with no node of its own: the Space `s` has is bound by its id, which is another check)
  }
  // The same name and the only Space on either side, but another id: a Space the person made since. Not bound; nor is a pin with the same address.
  {
    NodeIds ids;
    const PublishSnapshot s = snapshot_with({node("made-since", "space", kProfile, "Reading", ""), node("pin-since", "pin", std::string(kProfile) + "_made-since", "A", "https://example.com/a")});
    Check(!RecoverLostIds(s, profiles, ids, hub, record_text, {}, trace), "a Space with the same name that is the only one left is not taken for the lost one; nor is a pin with the same address");
    Check(!ids.IsBound(kProfile, "made-since") && !ids.IsBound(kProfile, "pin-since") && ids.empty(), "and nothing is bound");
  }
  // A pin with the same address in another folder of the Profile: the same.
  {
    NodeIds ids;
    const PublishSnapshot s = snapshot_with({node("other-folder-pin", "pin", kProfile, "A", "https://example.com/a")});
    Check(!RecoverLostIds(s, profiles, ids, hub, record_text, {}, trace) && ids.empty(), "a new pin with a lost pin's address, elsewhere, stays a new pin");
  }
  // A stand-in is no Space of the person's: even under the adopted id it is matched with nothing.
  {
    NodeIds ids;
    PublishSnapshot s = snapshot_with({node(hub_space, "space", kProfile, "Home", "")});
    s.stand_in_spaces.insert(std::string(kProfile) + "_" + hub_space);
    Check(!RecoverLostIds(s, profiles, ids, hub, record_text, {}, trace) && ids.empty(), "a stand-in is matched with nothing");
  }
  // What the person deleted (a marker) is not looked for, and a Profile that is not read is not either.
  {
    NodeIds ids;
    PublishSnapshot s = snapshot_with({node(hub_space, "space", kProfile, "Reading", "")});
    s.removals[hub_space] = {.marker = "m1", .profile = kProfile};
    Check(!RecoverLostIds(s, profiles, ids, hub, record_text, {}, trace), "a Space the person deleted is not recovered");
    PublishSnapshot unread = snapshot_with({node(hub_space, "space", kProfile, "Reading", "")});
    unread.covered.clear();
    unread.nodes.push_back(node(hub_pin, "pin", std::string(kProfile) + "_" + hub_space, "A", "https://example.com/a"));
    Check(RecoverLostIds(unread, profiles, ids, hub, record_text, {}, trace) && ids.HubId(kProfile, hub_space) == hub_space && !ids.IsBound(kProfile, hub_pin), "of a Profile that was not read only the Spaces are looked at");
  }
}

// What is noted of a move into a Profile (moving_in.h), and what a later start does about a note that says "not arrived".
void WhatIsMovingIn() {
  using crescent::MovedInPage;
  using crescent::MovingIn;
  using crescent::OldProfileOnDisk;
  using crescent::RetainedPin;
  MovingIn move{"move-1", "Profile 1", false, {{"new-a", "old-a"}, {"new-b", "old-b"}}, {{"new-f", "old-f"}}};
  MovingIn done{"move-2", "Default", true, {{"new-c", "old-c"}}, {}};
  const std::vector<MovingIn> read = crescent::ReadMovingIn(crescent::WriteMovingIn({move, done}));
  Check(read.size() == 2 && read[0].id == "move-1" && read[0].from == "Profile 1" && !read[0].arrived && read[0].pages == move.pages && read[0].folders == move.folders && read[1].arrived, "two notes are read as they were written");
  Check(crescent::NotArrived(read) == std::set<std::string>({"new-a", "new-b", "new-f"}), "what has not arrived does not count, and what has does");

  // Damaged notes, in every way: dropped, and nothing is taken away for them. The others stand.
  for (const char* damaged : {R"([1,"x",null,[],{}])", R"([{"id":"m","from":"Default","pages":{"n":"o"}}])", R"([{"id":"","from":"Default","arrived":false,"pages":{"n":"o"}}])", R"([{"id":"m","arrived":false,"pages":{"n":"o"}}])",
                              R"([{"id":"m","from":"Default","arrived":false}])", R"([{"id":"m","from":"Default","arrived":false,"pages":["n"]}])", R"([{"id":"m","from":"Default","arrived":false,"pages":{"n":7}}])",
                              R"([{"id":"m","from":"Default","arrived":false,"pages":{"n":"n"}}])", R"([{"id":"m","from":"Default","arrived":"no","pages":{"n":"o"}}])", R"([{"id":"m","from":"Default","arrived":false,"pages":{"n":"o"},"folders":"f"}])"}) {
    base::ListValue list = *base::JSONReader::ReadList(damaged, base::JSON_PARSE_RFC);
    Check(crescent::ReadMovingIn(list).empty(), std::string("a note that is not whole is dropped: ") + damaged);
    for (base::Value& good : crescent::WriteMovingIn({done})) list.Append(good.Clone());
    Check(crescent::ReadMovingIn(list).size() == 1, "and the one beside it stands");
  }
  // Bounds: neither a very large folder nor many notes grow without end, and none stops a move.
  MovingIn large{"large", "Default", false, {}, {{"f", "of"}}};
  for (int i = 0; i < 5000; ++i) large.pages["n" + std::to_string(i)] = "o" + std::to_string(i);
  const std::vector<MovingIn> cut = crescent::ReadMovingIn(crescent::WriteMovingIn({large}));
  Check(cut.size() == 1 && cut[0].pages.size() + cut[0].folders.size() == crescent::kMaxMovingInIds && cut[0].folders.size() == 1, "a very large folder is noted up to the bound, its folders first");
  std::vector<MovingIn> many;
  for (int i = 0; i < 40; ++i) many.push_back({"m" + std::to_string(i), "Default", false, {{"n" + std::to_string(i), "o"}}, {}});
  const std::vector<MovingIn> kept = crescent::ReadMovingIn(crescent::WriteMovingIn(many));
  Check(kept.size() == crescent::kMaxMovingIn && kept.back().id == "m39", "the newest notes are kept");

  // The old Profile's own file.
  const auto pin = [](const std::string& id, const std::string& url) {
    RetainedPin p;
    p.identity = id;
    p.url = url;
    p.space = "s";
    p.name = u"Mine";
    return p;
  };
  base::DictValue crescent_dict, whole;
  crescent_dict.Set("kept_pins", crescent::EncodeKeptPins({pin("old-a", "https://example.com/a"), pin("old-b", "https://example.com/b")}));
  crescent_dict.Set("sidebar_folders", *base::JSONReader::ReadDict(R"({"version":1,"folders":[{"id":"old-f","name":"Trips","space_id":"s","parent_id":""}]})", base::JSON_PARSE_RFC));
  whole.Set("crescent", std::move(crescent_dict));
  const std::optional<OldProfileOnDisk> old = crescent::ReadOldProfile(*base::WriteJson(whole));
  Check(old && old->pins.size() == 2 && old->folders == std::map<std::string, std::string>({{"old-f", "Trips"}}), "its pins and folders are read");
  Check(!crescent::ReadOldProfile("") && !crescent::ReadOldProfile("{\"crescent\":") && !crescent::ReadOldProfile("[]"), "a file that is gone or damaged says nothing");
  const std::map<std::string, MovedInPage> here = {{"new-a", {"https://example.com/a", "Mine", "", false}}, {"new-b", {"https://example.com/b", "Mine", "", false}}};
  const std::map<std::string, std::string> folders_here = {{"new-f", "Trips"}};
  const auto goes = [&](const MovingIn& of, const std::optional<OldProfileOnDisk>& from, const std::map<std::string, MovedInPage>& pages, const std::map<std::string, std::string>& folders) { return crescent::WhatGoesAgain(of, from, pages, folders); };
  Check(goes(move, old, here, folders_here).pages == std::set<std::string>({"new-a", "new-b"}) && goes(move, old, here, folders_here).folders.size() == 1, "a move that did not arrive is taken away again: the old Profile has everything");
  Check(goes(move, old, {}, {}).pages.size() == 2, "also a page that only a closed window still has");
  Check(goes(move, std::nullopt, here, folders_here).pages.empty() && goes(move, std::nullopt, here, folders_here).folders.empty(), "nothing goes when the old Profile is gone, or cannot be read");
  Check(goes(done, old, here, folders_here).pages.empty(), "nor for one that has arrived");
  // These preferences are from before the end of the move: the old Profile is rid of them.
  OldProfileOnDisk rid = *old;
  rid.pins.erase("old-a");
  rid.folders.clear();
  Check(goes(move, rid, here, folders_here).pages == std::set<std::string>({"new-b"}) && goes(move, rid, here, folders_here).folders.empty(), "a page the old Profile does not have stays, and so does its folder");
  // Somebody has used what is here, or changed what is there.
  for (const MovedInPage& used : {MovedInPage{"https://example.com/a", "Mine", "", true}, MovedInPage{"https://example.com/other", "Mine", "", false}, MovedInPage{"https://example.com/a", "Named here", "", false}, MovedInPage{"https://example.com/a", "Mine", "*", false}}) {
    auto pages = here;
    pages["new-a"] = used;
    Check(goes(move, old, pages, folders_here).pages == std::set<std::string>({"new-b"}), "a page that was used here stays");
  }
  Check(goes(move, old, here, {{"new-f", "Named here"}}).folders.empty(), "and so does a folder that was renamed");

  // A closed Profile's file: what has not arrived is not told to anybody, a pin, a folder or an open tab.
  CollectedProfile p = Full();
  p.arriving = {p.pins.front().identity, p.folders.front().id};
  p.tabs = {{"tab-1", "https://example.com/t", "T", p.spaces.front().id, 1}, {"tab-2", "https://example.com/u", "U", p.spaces.front().id, 1}};
  p.arriving.insert("tab-1");
  PublishSnapshot all, without;
  CollectedProfile q = p;
  q.arriving.clear();
  AppendProfile(q, &all);
  AppendProfile(p, &without);
  const auto has = [](const PublishSnapshot& s, const std::string& raw) { return std::any_of(s.nodes.begin(), s.nodes.end(), [&](const auto& n) { return n.id.size() >= raw.size() && n.id.substr(n.id.size() - raw.size()) == raw; }); };
  for (const std::string& id : p.arriving) Check(has(all, id) && !has(without, id), "it is not in the snapshot: " + id);
  Check(has(without, "tab-2"), "the others are");
}

// A deletion that says where the thing went (removal_markers.h: Marker::to) gets to the publisher with the Hub's ids, from the preferences of an open Profile and of a closed one.
void AMovedThingSaysWhereItWent() {
  using crescent::removals::Marker;
  CollectedProfile p = Full();
  Marker marker;
  marker.id = "AB12";
  marker.type = crescent::removals::kPin;
  marker.thing = "gone";
  crescent::removals::SetMovedTo(&marker, "copy", "bbbbbbbb-2222-4222-8222-bbbbbbbbbbbb");
  p.markers = {marker};
  crescent::removals::Noted noted;
  noted.on = true;
  noted.vault = "v";
  NodeIds ids;
  ids.Keep("bbbbbbbb-2222-4222-8222-bbbbbbbbbbbb", "copy", "a-phone's-own");
  PublishSnapshot s;
  AppendProfile(p, &s, &ids, true, &noted);
  const auto removal = s.removals.find(p.id + "_gone");
  Check(removal != s.removals.end() && removal->second.marker == "AB12" && removal->second.to == "a-phone's-own" && removal->second.to_profile == "bbbbbbbb-2222-4222-8222-bbbbbbbbbbbb", "with the id the Hub has for it");
  s.library = {"bbbbbbbb-2222-4222-8222-bbbbbbbbbbbb"};
  PublishSnapshot out_of_it = s;
  out_of_it.library.clear();
  Check(SnapshotKey(s, true, true) != SnapshotKey(out_of_it, true, true), "a Profile that leaves the library is something to send: nothing is waited for any more");
  Marker half = marker;
  half.to = half.to_profile = "";
  crescent::removals::SetMovedTo(&half, "copy", "");
  crescent::removals::SetMovedTo(&half, "gone", "bbbbbbbb-2222-4222-8222-bbbbbbbbbbbb");
  Check(half.to.empty() && half.to_profile.empty(), "half of it, or the thing itself, says nothing");
  const auto closed = ParseWindowlessProfile(R"({"crescent":{"profile_id":"aaaaaaaa-1111-4111-8111-aaaaaaaaaaaa","removal_markers":[{"id":"AB12","thing":"gone","type":"pin","to":"copy","to_profile":"p"},{"id":"AB13","thing":"other","type":"pin"}],
      "moving_in":[{"id":"m","from":"Default","arrived":false,"pages":{"n":"o"}}]}})", "Closed");
  Check(closed && closed->markers.size() == 2 && closed->markers[0].to == "copy" && closed->markers[0].to_profile == "p" && closed->markers[1].to.empty() && closed->arriving == std::set<std::string>({"n"}), "a closed Profile's file says it too");
}

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  Mapping();
  WhatIsMovingIn();
  AMovedThingSaysWhereItWent();
  LostIdsAreMatchedByIdAlone();
  LocalWelcome();
  Fallbacks();
  ImportedPins();
  UnknownTitles();
  NoSpacesYet();
  AnEmptiedProfileHasNoHome();
  BoundHomesAreNoted();
  AStandInSpaceIsNotPublishedUntilClaimed();
  HeldFoldersAreNotCollected();
  WindowlessProfiles();
  WindowlessProfilesThatKeepPins();
  ReadsOfAProfileThatLoads();
  AnUrgedGate();
  TabsDoNotHoldBackTheLibrary();
  MovedSpaces();
  DeletedCover();
  TwoProfiles();
  TheSameIdsInTwoProfiles();
  TheOrderOfAList();
  ReorderedSpaces();
  Keys();
  OpenTabs();
  Sharing();
  ShareChoice();
  Compaction();
  FileSweepSchedule();
  CompactionFileCases();
  OwnTabsCleanup();
  Gate();
  Coverage();
  DeletedProfiles();
  PhoneIds();
  StripOrder();
  OwnFiles();
  APartialRestoreIsNotAnUnpin();
  DeletionsAreNoted();
  ProfileIdFile();
  IdsAreKeptTwice();
  TheTwoCopiesAndTheCarriedFile();
  DisplacedAndStandIn();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
