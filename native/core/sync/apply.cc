// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/apply.h"

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <utility>

#include "native/core/sync/json.h"

namespace crescent::sync {
namespace {

const char kFavPrefix[] = "fav:";
const char kMadeUpHomePrefix[] = "home-";  // the id of the Space the collector makes up for a Profile with none (crescent/phone_sync_collect.h): the browser has nothing to put in it

bool IsFav(const std::string& key) { return key.compare(0, sizeof(kFavPrefix) - 1, kFavPrefix) == 0; }
std::string StripFav(const std::string& key) { return IsFav(key) ? key.substr(sizeof(kFavPrefix) - 1) : key; }
// The node a parent key belongs to: a Favorites list is its profile's, a Today or archive list its Space's.
std::string Owner(const std::string& key) {
  for (const char* prefix : {"fav:", "today:", "archive:"}) {
    const std::string p(prefix);
    if (key.compare(0, p.size(), p) == 0) return key.substr(p.size());
  }
  return key;
}
// The form of the Hub's id of a made-up Home. Only the form: whether the BROWSER's node with such an id is a made-up one is the snapshot's to say (PublishSnapshot::made_up_spaces), because a real
// Space the browser has bound to the Hub's "home-<profile>" has the same id.
bool IsMadeUpHome(const std::string& id) { return id.compare(0, sizeof(kMadeUpHomePrefix) - 1, kMadeUpHomePrefix) == 0; }
bool IsGroupType(const std::string& type) { return type == "profile" || type == "space" || type == "folder"; }

// SPEC 6.2, for what the browser holds: a profile holds Spaces, a Space or folder holds folders and pins, a Favorites list holds pins.
bool MayHold(const std::string& parent_type, const std::string& child_type) {
  if (parent_type == "profile") return child_type == "space";
  if (parent_type == "space" || parent_type == "folder") return child_type == "folder" || child_type == "pin";
  if (parent_type == "fav") return child_type == "pin";
  return false;
}

bool HasControls(const std::string& s) {
  return std::any_of(s.begin(), s.end(), [](char c) { const unsigned char u = static_cast<unsigned char>(c); return u < 0x20 || u == 0x7f; });
}
bool Blank(const std::string& s) { return std::all_of(s.begin(), s.end(), [](char c) { return c == ' ' || c == '\t'; }); }

bool IsWebUrl(const std::string& url) {
  if (url.size() > 8192 || HasControls(url) || url.find(' ') != std::string::npos) return false;
  auto starts = [&url](const char* prefix) {
    size_t i = 0;
    for (; prefix[i]; ++i) {
      if (i >= url.size()) return false;
      char c = url[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != prefix[i]) return false;
    }
    return url.size() > i;
  };
  return starts("http://") || starts("https://");
}

std::string StrOf(const Json& o, const char* key) {
  const Json* v = o.Get(key);
  return v && v->is_string() ? v->as_string() : std::string();
}

// A pin's snooze in a content group (SPEC 6.1): 0 when it has none, or what it has is not a time.
int64_t SnoozeOf(const Json& content) {
  const Json* v = content.Get("snooze");
  return v && v->is_int() && v->as_int() > 0 && v->as_int() < kSnoozeLimitMs ? v->as_int() : 0;
}
// A content group (canonical JSON) without its snooze: the text as it is when it has none.
std::string WithoutSnooze(const std::string& content) {
  try {
    const Json parsed = ParseJson(content);
    if (!parsed.is_object() || !parsed.Get("snooze")) return content;
    Json out = Json::MakeObject();
    for (const auto& [key, value] : parsed.members()) {
      if (key != "snooze") out.Set(key, value);
    }
    return CanonicalJson(out);
  } catch (const ProtocolError&) {
    return content;
  }
}

// `content` with the snooze `from` has (or none): the text as it is when it cannot be read.
std::string WithSnoozeOf(const std::string& content, const std::string& from) {
  try {
    const Json parsed = ParseJson(WithoutSnooze(content)), source = ParseJson(from);
    const Json* snooze = source.is_object() ? source.Get("snooze") : nullptr;
    if (!parsed.is_object() || !snooze) return WithoutSnooze(content);
    Json out = Json::MakeObject();
    for (const auto& [key, value] : parsed.members()) out.Set(key, value);
    out.Set("snooze", *snooze);
    return CanonicalJson(out);
  } catch (const ProtocolError&) {
    return content;
  }
}

// A group as canonical JSON text: its fields, or an empty object when the text is not one.
Json GroupOf(const std::string& text) {
  if (text.empty()) return Json::MakeObject();
  try {
    Json parsed = ParseJson(text);
    return parsed.is_object() ? parsed : Json::MakeObject();
  } catch (const ProtocolError&) {
    return Json::MakeObject();
  }
}

// One pass of the plan. `restored`: nodes the browser keeps that a phone deleted, which the publisher will move out of the Trash: what is under them is live as far as this pass goes,
// so that what a phone made or moved in there before deleting them is taken as it comes back. `restoring` gets the nodes this pass finds the publisher will move back.
ApplyPlan Pass(const PublishSnapshot& now, const Published& record, const std::map<std::string, HubNode>& hub, const std::set<std::string>& restored,
               std::set<std::string>* restoring, const ApplyOptions& options) {
  ApplyPlan plan;
  if (hub.empty()) return plan;  // a tree that could not be read

  // 1. What the browser has, in the record's terms: the publisher's own reading of the snapshot (the place, name, address and title it would give each node now). A group of a node
  // that differs from the record is one the browser changed and has not sent yet.
  const PublishPlan diff = PlanPublish(now, record, "apply0", nullptr);
  std::set<std::string> type_changed;
  for (const PublishSkip& s : diff.skipped) if (s.reason == "TYPE_CHANGED") type_changed.insert(s.id);
  std::map<std::string, const Published::Entry*> browser;   // the nodes of `now` that are published
  std::vector<std::string> browser_order;                     // those, in the snapshot's order
  std::map<std::string, size_t> unpublished_under;            // what the browser has under each parent that cannot be published (a folder holding one is not removed)
  std::set<std::string> seen;
  for (const PublishNode& n : now.nodes) {
    if (!seen.insert(n.id).second) continue;  // a duplicate: the first one is the node
    const auto e = diff.after.entries.find(n.id);
    if (e != diff.after.entries.end() && !e->second.gone_at && !type_changed.count(n.id)) {
      browser[n.id] = &e->second;
      browser_order.push_back(n.id);
    } else {
      ++unpublished_under[n.parent];
    }
  }
  // What the host placed elsewhere because its own place is missing here (PublishSnapshot::displaced): the entry is the record's, with the place the browser really shows, so that the browser's place is not read as the
  // person's change; once their own place is back, they are moved there by an ordinary action.
  std::map<std::string, Published::Entry> shown_elsewhere;
  for (const std::string& id : now.displaced) {
    const auto b = browser.find(id);
    const auto rec_entry = record.entries.find(id);
    const auto at = std::find_if(now.nodes.begin(), now.nodes.end(), [&id](const PublishNode& n) { return n.id == id; });
    if (b == browser.end() || rec_entry == record.entries.end() || rec_entry->second.gone_at || at == now.nodes.end()) continue;
    Published::Entry shown = *b->second;
    shown.parent = at->parent;
    browser[id] = &(shown_elsewhere[id] = std::move(shown));
  }
  std::set<std::string> open_tab_ids;  // this browser's open tabs (a snapshot with `open_tabs`)
  if (now.open_tabs) for (const PublishNode& n : now.nodes) if (n.type == "tab") open_tab_ids.insert(n.id);
  std::vector<std::string> unpin;      // the Hub's ids of what another computer made its open tab
  auto rec_live = [&record](const std::string& id) -> const Published::Entry* {
    const auto e = record.entries.find(id);
    return e != record.entries.end() && !e->second.gone_at ? &e->second : nullptr;
  };
  auto hub_at = [&hub](const std::string& id) -> const HubNode* {
    const auto n = hub.find(id);
    return n != hub.end() ? &n->second : nullptr;
  };
  // The host has opted in to removals without questions (it reads the evidence of the confirmed state): what depends on a mark in the Trash, and on evidence, is done only then. A host that
  // passes none gets what it always got.
  const bool opted_in = options.evidence && options.evidence->known;

  // The Profiles looked at: the ones the snapshot speaks for that it has, less any the record has as deleted (publisher.h: ForgetDeletedProfile): nothing is brought into those.
  std::set<std::string> profiles;
  for (const std::string& id : browser_order) {
    const auto told = record.entries.find(id);
    if (told != record.entries.end() && told->second.deleted_profile) continue;
    if (browser.at(id)->type == "profile" && (now.covered.empty() || now.covered.count(id))) profiles.insert(id);
  }
  // What was looked at is what the snapshot NAMES as covered: an empty `covered` reads as "all" for what the plan does (publisher.h), and is what a host with no window open has (it can
  // read none of the Profiles it lists), so it reaches nothing. A host that read every Profile says so by naming them all.
  if (!now.covered.empty()) plan.reached = profiles;
  if (profiles.empty()) return plan;

  // Where each node is in the Hub: its Profile (walking up through Favorites lists) and whether it is in the Trash or under something that is.
  const size_t limit = hub.size() + 2;
  std::function<std::string(const std::string&)> browser_profile;
  auto hub_profile = [&](const std::string& id) -> std::string {
    std::string at = id;
    for (size_t step = 0; step <= limit; ++step) {
      if (restored.count(at)) return browser_profile(at);  // in the Trash now, back where the browser has it soon
      const HubNode* n = hub_at(at);
      if (!n) return std::string();
      if (n->type == "profile") return n->parent == "root" ? at : std::string();
      at = Owner(n->parent);
    }
    return std::string();
  };
  auto hub_hidden = [&](const std::string& id) -> bool {
    std::string at = id;
    for (size_t step = 0; step <= limit; ++step) {
      if (restored.count(at)) {
        return false;
      }
      const HubNode* n = hub_at(at);
      if (!n) return false;
      if (n->parent == "trash") return true;
      if (n->parent == "root") return false;
      at = Owner(n->parent);
    }
    return false;
  };

  // With the host opted in (removals-own-mark.md): a thing the Hub has directly in the Trash with a mark is the person's own deletion of it; what is still under a container that is there is an orphan, which
  // nobody deleted (another computer moves it out), and is neither removed nor brought back here.
  const auto own_marked = [&](const std::string& id) {
    const HubNode* h = opted_in ? hub_at(id) : nullptr;
    return h && h->parent == "trash" && IsRemovalPos(h->pos);
  };
  // A container the Hub deleted: its own mark, or inside one that is.
  const auto deleted_container = [&](const std::string& id) {
    if (!opted_in || !hub_at(id)) return false;
    if (own_marked(id)) return true;
    if (!hub_hidden(id)) return false;
    for (std::string at = id;;) {
      const HubNode* n = hub_at(at);
      if (!n) return false;
      if (n->parent == "trash") return IsRemovalPos(n->pos);
      at = Owner(n->parent);
    }
  };
  // 2. The browser's tree as it will be: its own places, then the Hub's for what is taken from it.
  std::map<std::string, std::pair<std::string, std::string>> target;  // id -> (parent, pos)
  std::map<std::string, std::string> type_of;
  auto type_at = [&type_of](const std::string& id) -> std::string {
    const auto t = type_of.find(id);
    return t != type_of.end() ? t->second : std::string();
  };
  const size_t browser_limit = browser.size() + hub.size() + 2;
  browser_profile = [&](const std::string& id) -> std::string {
    std::string at = id;
    for (size_t step = 0; step <= browser_limit; ++step) {
      const auto b = browser.find(at);
      if (b == browser.end()) return std::string();
      if (b->second->type == "profile") return at;
      at = StripFav(b->second->parent);
    }
    return std::string();
  };
  for (const std::string& id : browser_order) {
    if (!profiles.count(browser_profile(id))) continue;
    target[id] = {browser.at(id)->parent, browser.at(id)->pos};
    type_of[id] = browser.at(id)->type;
  }
  const size_t target_limit = browser_limit;
  auto target_profile = [&](const std::string& key) -> std::string {
    std::string at = StripFav(key);
    for (size_t step = 0; step <= target_limit; ++step) {
      const auto t = target.find(at);
      if (t == target.end()) return std::string();
      if (type_at(at) == "profile") return at;
      at = StripFav(t->second.first);
    }
    return std::string();
  };
  auto target_space = [&](const std::string& key) -> std::string {  // the Space a list is in ("" for a Favorites list or a profile)
    std::string at = key;
    for (size_t step = 0; step <= target_limit && !IsFav(at); ++step) {
      const auto t = target.find(at);
      if (t == target.end()) return std::string();
      if (type_at(at) == "space") return at;
      if (type_at(at) != "folder") return std::string();
      at = t->second.first;
    }
    return std::string();
  };
  auto target_inside = [&](const std::string& node, const std::string& ancestor) {  // `node` is `ancestor` or inside it
    std::string at = StripFav(node);
    for (size_t step = 0; step <= target_limit; ++step) {
      if (at == ancestor) return true;
      const auto t = target.find(at);
      if (t == target.end()) return false;
      at = StripFav(t->second.first);
    }
    return false;
  };
  // What kind of list `key` is in the browser ("" for one it does not have or cannot put anything in).
  // Whether the browser has no Space of its own in `profile` (a Profile whose last Space the person deleted, or a new one: the collector lists a made-up Home for it only while it holds something).
  // Such a Profile cannot take a Space or a Favorite from the Hub: its registry has nowhere to put one, and a Profile with no Space stays with none until the person makes one.
  auto lacks_a_space = [&](const std::string& profile) {
    for (const auto& [id, place] : target) {
      if (type_at(id) == "space" && !now.made_up_spaces.count(id) && target_profile(id) == profile) return false;
    }
    for (const PublishNode& n : now.nodes) {
      if (n.type == "space" && now.stand_in_spaces.count(n.id) && n.parent == profile) return false;  // (a stand-in: the Hub's Spaces are made all the same)
    }
    return true;
  };
  // A key that is a made-up Home as far as this plan goes: the browser's own made-up one, or one only the Hub has (no node of the browser stands behind it: nothing can be put in it).
  // (A Hub Home that is not pristine is made as a real Space in this very pass, `homes_made`: what is under it is placed in it.)
  std::set<std::string> homes_made;
  auto made_up_key = [&](const std::string& key) { return now.made_up_spaces.count(key) > 0 || (IsMadeUpHome(key) && !browser.count(key) && !homes_made.count(key)); };
  auto holder_type = [&](const std::string& key) -> std::string {
    if (IsFav(key)) {
      const std::string profile = StripFav(key);
      return target.count(profile) && type_at(profile) == "profile" && !lacks_a_space(profile) ? "fav" : std::string();
    }
    if (made_up_key(key) || !target.count(key)) return std::string();
    return type_at(key);
  };
  // Why `id` (a `type`) cannot go under `parent` in the browser: "" when it can. `moving`: it is already there, elsewhere.
  auto why_not = [&](const std::string& id, const std::string& type, const std::string& parent, bool moving) -> std::string {
    const std::string held_by = holder_type(parent);
    if (held_by.empty()) {
      const HubNode* p = hub_at(StripFav(parent));
      return p && IsGroupType(p->type) && !IsFav(parent) ? "NO_PARENT" : "NOT_REPRESENTED";
    }
    if (!MayHold(held_by, type)) return "NOT_REPRESENTED";
    const std::string profile = held_by == "profile" ? parent : target_profile(parent);
    if (type == "space" && lacks_a_space(profile)) return "NOT_REPRESENTED";  // a Profile with no Space of its own yet
    if (!moving) return std::string();
    if (profile != target_profile(id)) return "OTHER_PROFILE";
    if (type == "folder" && target_space(parent) != target_space(target.at(id).first)) return "NOT_REPRESENTED";  // a folder stays in its Space
    if (target_inside(parent, id)) return "CYCLE";
    return std::string();
  };
  auto skip = [&plan](const std::string& id, const char* reason) { plan.skipped.push_back({id, reason}); };

  struct Taken {
    bool create = false, place = false, meta = false, content = false;
    bool record_only = false;  // with `meta`: a Profile group that changes in the record alone (nothing the browser holds differs)
    bool name_synced = false;  // with `meta`: a Profile's name is the browser's from now on (ApplyOptions::adopt_profile_names)
    bool keep_name = false;    // alone: the same, for a Profile the browser renamed since it was linked; its name stands and nothing is taken
    std::string name, icon, url, title;
    bool url_changed = false, title_changed = false;
    int64_t snooze = 0;
    bool snooze_changed = false;
  };
  std::map<std::string, Taken> taken;

  // The Hub's live tree, parents first.
  std::map<std::string, std::vector<std::pair<std::string, std::string>>> hub_kids;  // parent -> (pos, id)
  for (const auto& [id, n] : hub) hub_kids[n.parent].push_back({n.pos, id});
  for (auto& [parent, kids] : hub_kids) std::sort(kids.begin(), kids.end());
  auto pristine_home = [&](const std::string& id) { return IsPristineHome(id, hub); };
  std::set<std::string> deleted_here;  // Hub Spaces the person deleted here as the Profile's last, and what the Hub still has under them
  std::vector<std::string> visible;
  {
    std::deque<std::string> queue = {"root"};
    std::set<std::string> visited = restored;  // what comes back keeps the browser's place (its name and address are looked at, and what is under it)
    for (const std::string& id : restored) {
      if (!hub_at(id)) continue;
      visible.push_back(id);
      queue.push_back(id);
      const HubNode* n = hub_at(id);
      if (n && n->type == "profile") queue.push_back(kFavPrefix + id);
      if (n && n->type == "space") {
        queue.push_back("today:" + id);
        queue.push_back("archive:" + id);
      }
    }
    while (!queue.empty()) {
      const std::string key = queue.front();
      queue.pop_front();
      const auto kids = hub_kids.find(key);
      if (kids == hub_kids.end()) continue;
      for (const auto& [pos, id] : kids->second) {
        if (!visited.insert(id).second) continue;
        visible.push_back(id);
        queue.push_back(id);
        if (hub.at(id).type == "profile") queue.push_back(kFavPrefix + id);
        if (hub.at(id).type == "space") {  // what a phone keeps in a Space's Today and archive: the browser has no home for it, and says so
          queue.push_back("today:" + id);
          queue.push_back("archive:" + id);
        }
      }
    }
  }

  // Whether the snapshot lists `id` in another Profile than the one the Hub has it in, published or not.
  std::map<std::string, std::string> listed_under;
  for (const PublishNode& n : now.nodes) listed_under.emplace(n.id, n.type == "profile" ? std::string() : StripFav(n.parent));
  const auto listed_elsewhere = [&](const std::string& id) {
    std::string at = id;
    for (size_t step = 0; step <= listed_under.size(); ++step) {
      const auto up = listed_under.find(at);
      if (up == listed_under.end()) return false;
      if (up->second.empty()) return at != hub_profile(id);
      at = up->second.rfind("today:", 0) == 0 ? up->second.substr(6) : up->second;
    }
    return false;
  };
  // `id` must leave the deleted container it is in, for its place on the Hub, and the person has put here what it is in there into it (two folders moved into each other's place): that goes back to its own
  // place on the Hub first, from the top down. Without this both would stay where nothing can be sent or deleted.
  const auto make_way = [&](const std::string& id) {
    std::vector<std::string> in_the_way;
    for (std::string at = StripFav(hub.at(id).parent); hub_at(at) && at != id && target_inside(at, id) && in_the_way.size() <= hub.size(); at = StripFav(hub.at(at).parent)) in_the_way.push_back(at);
    for (auto at = in_the_way.rbegin(); at != in_the_way.rend(); ++at) {
      const HubNode& place = hub.at(*at);
      if (target.at(*at).first == place.parent || !why_not(*at, type_at(*at), place.parent, /*moving=*/true).empty()) continue;
      target[*at] = {place.parent, place.pos};
      taken[*at].place = true;
    }
  };
  for (const std::string& id : visible) {
    const HubNode& h = hub.at(id);
    if (!profiles.count(hub_profile(id))) continue;
    const Published::Entry* rec = rec_live(id);
    const bool in_browser = browser.count(id) > 0;
    const Published::Entry* b = in_browser && target.count(id) ? browser.at(id) : nullptr;
    if (in_browser && !b) {
      skip(id, "OTHER_PROFILE");  // the browser has it in a Profile this snapshot does not speak for
      continue;
    }
    if (!in_browser && listed_elsewhere(id)) {
      skip(id, "OTHER_PROFILE");  // the same, for one the record has nothing of: made here, it would be here twice
      continue;
    }
    if (h.type == "tab" && !h.held_device.empty()) {
      // A device's open tab (SPEC 6.10): never made here, never moved or closed. This device's own rows are the browser's own tabs coming back, and say nothing. Another device's row that has
      // the id of a pin the browser holds, or of a page it has open, means that device unpinned it: the page stays open here as this computer's own tab, no longer a pin (kUnpin).
      if (!options.device.empty() && h.held_device != options.device && ((rec && b && b->type == "pin" && rec->type == "pin") || open_tab_ids.count(id))) unpin.push_back(id);
      continue;
    }
    if (h.type == "profile") {
      if (!rec || !b || h.meta.empty()) continue;
      if (!options.profile_names) {
        if (h.meta != rec->meta) skip(id, "NOT_REPRESENTED");  // a Profile's name and emoji are the browser's (v1)
        continue;
      }
      const Json meta = GroupOf(h.meta);
      const std::string name = StrOf(meta, "name");
      // Under the rule as soon as it is the browser's own name that stands in the record. A joined Mac's Profile that is not yet (linked, or linked by an earlier build): the Hub's name is made the
      // browser's whatever it has, and the record says so; nothing the browser has under that name was a rename.
      const bool adopting = options.adopt_profile_names && !rec->name_synced;
      if (adopting) {
        // Unless the browser renamed it since the link (an import into the Profile before the first round, or the person): that is this Mac's own rename, and is sent.
        // (MatchProfileText leaves such a Profile its own name, and gives any other the Hub's. Read from the snapshot: the publisher's reading of a joined Mac's Profile is the record's.)
        const auto node = std::find_if(now.nodes.begin(), now.nodes.end(), [&id](const PublishNode& n) { return n.id == id && n.type == "profile"; });
        const std::string own = node != now.nodes.end() ? node->name : std::string();
        if (!rec->linked_name.empty() && !own.empty() && !Blank(own) && own != rec->linked_name && own != name) {
          taken[id].keep_name = true;
          skip(id, "BROWSER_CHANGED");
          continue;
        }
        if (name.empty() || Blank(name)) skip(id, "NO_NAME");
        else if (HasControls(name)) skip(id, "BAD_TEXT");
        else {
          Taken& t = taken[id];
          t.meta = true;
          t.name = name;
          t.name_synced = true;
        }
        continue;
      }
      if (h.meta == rec->meta) continue;
      if (b->meta != rec->meta) {
        skip(id, "BROWSER_CHANGED");  // the browser's own name stands, and is sent
      } else if (name != StrOf(GroupOf(rec->meta), "name")) {
        if (name.empty() || Blank(name)) skip(id, "NO_NAME");
        else if (HasControls(name)) skip(id, "BAD_TEXT");
        else {
          Taken& t = taken[id];
          t.meta = true;
          t.name = name;
        }
      } else {
        // Only its emoji or colour differ: the browser keeps its own, and the record says what the Hub has, so that a later rename is sent over that.
        Taken& t = taken[id];
        t.meta = true;
        t.record_only = true;
      }
      continue;
    }
    if (b && rec) {
      // A thing the browser has in a container the Hub deleted, which the Hub put elsewhere (a move, or a page sent at the live place): it follows the Hub's place and is not sent back (removals-own-mark.md, point 6).
      const bool leaving = opted_in && b->parent != h.parent && !hub_hidden(id) && [&] {
        std::string up = StripFav(b->parent);
        for (size_t step = 0; step <= target.size() && !hub_at(up); ++step) {
          if (options.evidence->purged.count(up)) return true;  // a purged container: the Hub put it at a live place
          if (!target.count(up)) break;
          up = StripFav(target.at(up).first);
        }
        return deleted_container(up);
      }();
      const bool displaced_here = now.displaced.count(id) > 0;
      if (!restored.count(id) && (leaving || (displaced_here && b->parent != h.parent) || h.parent != rec->parent || h.pos != rec->pos)) {
        if (!leaving && !displaced_here && (b->parent != rec->parent || (b->pos != rec->pos && h.parent == rec->parent))) {  // (another place in the same list gives way to a move out of it)
          skip(id, "BROWSER_CHANGED");
        } else if (const std::string why = (leaving ? make_way(id) : void(), why_not(id, b->type, h.parent, /*moving=*/true)); !why.empty()) {
          skip(id, why.c_str());
        } else {
          target[id] = {h.parent, h.pos};
          taken[id].place = true;
        }
      }
      if (IsGroupType(b->type) && !h.meta.empty() && h.meta != rec->meta) {
        const Json meta = GroupOf(h.meta);
        const std::string name = StrOf(meta, "name");
        if (b->meta != rec->meta) skip(id, "BROWSER_CHANGED");
        else if (now.made_up_spaces.count(id)) skip(id, "NOT_REPRESENTED");
        else if (name.empty() || Blank(name)) skip(id, "NO_NAME");
        else if (HasControls(name)) skip(id, "BAD_TEXT");
        else {
          Taken& t = taken[id];
          t.meta = true;
          t.name = name;
          t.icon = b->type == "space" ? StrOf(meta, "icon") : std::string();
        }
      }
      if (b->type == "pin" && h.type == "pin" && !h.content.empty() && h.content != rec->content) {
        const Json content = GroupOf(h.content), was = GroupOf(rec->content);
        const std::string url = StrOf(content, "url");
        if (b->content != rec->content) skip(id, "BROWSER_CHANGED");
        else if (!IsWebUrl(url)) skip(id, "BAD_URL");
        else if (HasControls(StrOf(content, "title"))) skip(id, "BAD_TEXT");
        else {
          Taken& t = taken[id];
          t.content = true;
          t.url = url;
          t.title = StrOf(content, "title");
          t.url_changed = url != StrOf(was, "url");
          t.title_changed = t.title != StrOf(was, "title");
          if (!IsFav(target.at(id).first)) {  // where it will be: a Favorite never snoozes
            t.snooze = SnoozeOf(content);
            t.snooze_changed = t.snooze != SnoozeOf(was) || (IsFav(rec->parent) && t.snooze);  // as a Favorite the browser held none
          }
        }
      }
      // A pin taken into or out of Favorites with a snooze the phone left as it was: a Favorite is woken by the browser, whatever is in it (its content is read in the browser's form,
      // awake, and nothing is sent back), and one that leaves Favorites takes on the snooze it carries, which the browser did not hold while it was one.
      if (const auto t = taken.find(id); b->type == "pin" && h.type == "pin" && t != taken.end() && t->second.place && !t->second.content && IsFav(h.parent) != IsFav(rec->parent) &&
                                         b->content == rec->content) {
        const Json content = GroupOf(h.content);
        if (SnoozeOf(content)) {
          t->second.content = true;
          t->second.url = StrOf(content, "url");
          t->second.title = StrOf(content, "title");
          if (!IsFav(h.parent)) {
            t->second.snooze = SnoozeOf(content);
            t->second.snooze_changed = true;
          }
        }
      }
    } else if (!b && !rec) {
      // A phone made it, or brought back from the Trash one the browser had dropped: the browser makes it, under a parent it has (or makes first: this walk is parents first).
      if (h.type != "space" && h.type != "folder" && h.type != "pin") {
        skip(id, "NOT_REPRESENTED");
        continue;
      }
      // A thing the person removed here whose removal is not carried out yet (its marker is outstanding): never made again, whatever the record says (a lost outbox or a record that lost its entry), nor what
      // is under it. The publisher sends the deletion again.
      if (now.removals_noted && now.removals.count(id)) {
        deleted_here.insert(id);
        skip(id, "REMOVED_HERE");
        continue;
      }
      // Under a Space the person deleted here (below): not made either, and said by the same reason (not as a page this browser has no place for).
      if (h.type != "space" && deleted_here.count(Owner(h.parent))) {
        deleted_here.insert(id);
        skip(id, "DELETED_HERE");
        continue;
      }
      if (h.type == "space") {
        // A Space the person deleted here as the Profile's last stays deleted: another computer kept it (it was its own last Space) and the Hub has it back.
        // (named for the Profile it was deleted from: a deletion in one Profile says nothing of a Space of another that has the same id)
        if (const auto named = now.removed_spaces.find(id); named != now.removed_spaces.end() && named->second == h.parent) {
          deleted_here.insert(id);
          skip(id, "DELETED_HERE");
          continue;
        }
        // The Hub's pristine Home is a place an older build made up for a Profile with no Space, not a Space: never made here (a Profile whose last Space was deleted on another computer would otherwise
        // get a new Space: real run, 2026-12-14). One that was renamed, restyled or filled is somebody's Space and is made like any other.
        if (id == kMadeUpHomePrefix + h.parent && pristine_home(id)) {
          skip(id, "EMPTY_MADE_UP_HOME");
          continue;
        }
      }
      const std::string why = why_not(id, h.type, h.parent, /*moving=*/false);
      if (!why.empty()) {
        skip(id, why.c_str());
        continue;
      }
      Taken t;
      t.create = true;
      if (h.type == "pin") {
        const Json content = GroupOf(h.content);
        t.url = StrOf(content, "url");
        t.title = StrOf(content, "title");
        if (!IsWebUrl(t.url)) { skip(id, "BAD_URL"); continue; }
        if (HasControls(t.title)) { skip(id, "BAD_TEXT"); continue; }
        if (!IsFav(h.parent)) t.snooze = SnoozeOf(content);
      } else {
        const Json meta = GroupOf(h.meta);
        t.name = StrOf(meta, "name");
        t.icon = h.type == "space" ? StrOf(meta, "icon") : std::string();
        if (t.name.empty() || Blank(t.name)) { skip(id, "NO_NAME"); continue; }
        if (HasControls(t.name)) { skip(id, "BAD_TEXT"); continue; }
      }
      target[id] = {h.parent, h.pos};
      type_of[id] = h.type;
      if (h.type == "space" && id == kMadeUpHomePrefix + h.parent) homes_made.insert(id);
      taken[id] = std::move(t);
    }
    // In the browser and not in the record: the browser's own, not sent yet. In the record and not in the browser: the browser dropped it, and the publisher trashes it.
  }

  // 3. What a phone removed (it is in the Trash, or gone): removed in the browser too, unless the browser has moved it since, it is a Space or Profile (kept, v1), it is a folder that
  // still holds something that stays, or it went with something of those that stays (what the browser keeps, it keeps whole).
  std::set<std::string> last_removals;
  // The Hub has `profile` (live, at the top) with no Space under it, none in the Trash being the only thing that says so.
  auto hub_has_no_live_space = [&](const std::string& profile) {
    const HubNode* p = hub_at(profile);
    if (!p || p->type != "profile" || p->parent != "root") return false;
    const auto kids = hub_kids.find(profile);
    // (a pristine Home is not a Space that is live: no computer makes it one, so it does not say the Profile still has a Space)
    return kids == hub_kids.end() || std::none_of(kids->second.begin(), kids->second.end(), [&](const auto& kid) {
      return hub.at(kid.second).type == "space" && !(kid.second == kMadeUpHomePrefix + profile && pristine_home(kid.second));
    });
  };
  // The Hub's own Trash has this Space: the one thing that says the person deleted it (a tree that merely lacks it, or that could not be read whole, says nothing of the sort: a Profile's last Space
  // is never removed on that).
  auto deleted_on_hub = [&](const std::string& id) {
    const HubNode* h = hub_at(id);
    return h && h->type == "space" && hub_hidden(id);
  };
  // With the evidence of removals (7.7) the Hub's removal is what its CONFIRMED state shows: a node in the Trash there, a purged id, or an id an operation of another device removed. A node that is
  // only absent from the tree is kept (`absent`): the record lets go of it and the publisher sends it again.
  const bool by_evidence = opted_in;
  const auto confirmed_removal = [&](const std::string& id) {
    if (!by_evidence) return true;
    return hub_at(id) ? options.evidence->hidden.count(id) > 0 : options.evidence->purged.count(id) > 0 || options.evidence->ClosedElsewhere(id);
  };
  std::vector<std::string> deleted, absent;
  std::set<std::string> owned;
  for (const std::string& id : browser_order) {
    if (!target.count(id)) continue;
    const HubNode* h = hub_at(id);
    // A thing the Hub has directly in the Trash with a mark is removed here also when the record has no entry for it at all (a lost record): the mark is the person's deletion. (An entry that says it was
    // dropped is another matter: the person brought it back here.)
    if (own_marked(id) && options.evidence->hidden.count(id)) {
      // The mark on the node is the person's deletion of it. The record says this computer's own deletion of it was another one (a different marker id): the thing was brought back and deleted again elsewhere,
      // and this browser has the old state: that deletion stands too. The same mark as this computer's own is the person's undo here, and is left.
      const auto entry = record.entries.find(id);
      const bool another_deletion = entry != record.entries.end() && entry->second.gone_at && !entry->second.mark.empty() && ReadRemovalPos(h->pos) != entry->second.mark;
      if (rec_live(id) || entry == record.entries.end() || another_deletion) {
        owned.insert(id);
        continue;
      }
    }
    if (!rec_live(id)) continue;
    // (A Profile the Hub lacks, on the computer that makes Profiles: the record lets go of it too, so that the publisher makes it first. A joined computer never makes one.)
    if (!h && !confirmed_removal(id) && (type_at(id) == "pin" || type_at(id) == "folder" || type_at(id) == "space" || (type_at(id) == "profile" && !now.keep_profile_places))) {
      absent.push_back(id);
      continue;
    }
    if (opted_in && h && hub_hidden(id)) {  // (under a container with a mark: an orphan, nobody's deletion)
      std::string at = id;
      bool orphan = false;
      for (size_t step = 0; step <= limit && !orphan; ++step) {
        const HubNode* n = hub_at(at);
        if (!n || n->parent == "trash") { orphan = n && IsRemovalPos(n->pos) && at != id; break; }
        at = Owner(n->parent);
      }
      if (orphan) continue;
    }
    if (!h || hub_hidden(id)) deleted.push_back(id);
  }
  // A node in the Trash because it was put inside something the computer threw away (the record has it as dropped, or as a deleted Profile), or inside another Profile that is there:
  // no phone threw this page away, and it may belong to a Profile that stays, so the browser keeps it.
  auto put_in_the_discarded = [&](const std::string& id) {
    const HubNode* n = hub_at(id);
    for (size_t step = 0; n && step <= limit && n->parent != "trash" && n->parent != "root"; ++step) {
      const std::string up = Owner(n->parent);
      const auto told = record.entries.find(up);
      if (told != record.entries.end() && (told->second.gone_at || told->second.deleted_profile)) return true;
      n = hub_at(up);
      if (n && n->type == "profile" && up != browser_profile(id)) return true;
    }
    return false;
  };
  // The node whose removal took this one with it: the one in the Trash above it in the Hub, or, for one the Hub no longer has (purged), the highest of its parents in the browser that the
  // Hub no longer has either.
  auto removed_with = [&](const std::string& id) -> std::string {
    std::string at = id;
    if (hub_at(id)) {
      for (size_t step = 0; step <= limit; ++step) {
        const HubNode* n = hub_at(at);
        if (!n || n->parent == "trash") return at;
        at = Owner(n->parent);
      }
      return id;
    }
    for (size_t step = 0; step <= target_limit; ++step) {
      const auto t = target.find(at);
      if (t == target.end()) return at;
      const std::string up = StripFav(t->second.first);
      if (!target.count(up) || hub_at(up)) return at;
      at = up;
    }
    return id;
  };
  // The deletion this one went with was marked (7.10): the person made it, and the node that is the Trash's own carries the mark in its position.
  auto marked_removal = [&](const std::string& id) {
    return own_marked(id);
  };
  std::set<std::string> removing;
  // A thing trashed with its own mark is removed here, also when it was moved or renamed here and not sent (point 6).
  for (const std::string& id : owned) {
    const Published::Entry* b = browser.at(id);
    if (b->type == "pin" || b->type == "folder" || (options.spaces_follow_trash && b->type == "space")) removing.insert(id);
  }
  for (const std::string& id : deleted) {
    const Published::Entry* b = browser.at(id);
    const Published::Entry* rec = rec_live(id);
    const bool removable = (b->type == "pin" || b->type == "folder" || (options.spaces_follow_trash && b->type == "space")) && confirmed_removal(id);
    // A Space the person renamed here since the Hub was last told is theirs to keep, as a Space they moved is.
    const bool changed_here = b->type == "space" && b->meta != rec->meta;
    // (A Space under a Profile that is in the Trash is never removed here: it "went with something that stays", the Profile, which the stabilising pass below keeps whole.)
    // (Another place in the same list is no reason to keep it: one pin put between two can number the whole list again.)
    if (removable && !changed_here && b->parent == rec->parent && (by_evidence || b->pos == rec->pos) && !put_in_the_discarded(id)) removing.insert(id);
  }
  std::set<std::string> empty_unsent;
  if (opted_in) {
    std::map<std::string, std::vector<std::string>> in;  // what the browser has directly in each place, as the plan leaves it
    for (const auto& [id, place] : target) in[StripFav(place.first)].push_back(id);
    for (bool grew = true; grew;) {  // an unsent folder is empty when everything in it is an unsent folder that is empty
      grew = false;
      for (const std::string& id : browser_order) {
        if (!target.count(id) || rec_live(id) || hub_at(id) || type_at(id) != "folder" || empty_unsent.count(id)) continue;
        const std::vector<std::string>& kids = in[id];
        if (!std::all_of(kids.begin(), kids.end(), [&](const std::string& kid) { return empty_unsent.count(kid) > 0; })) continue;
        std::string up = StripFav(target.at(id).first);
        for (size_t step = 0; step <= target.size() && !hub_at(up) && target.count(up); ++step) up = StripFav(target.at(up).first);
        if (deleted_container(up) && (removing.count(up) || own_marked(up) || !rec_live(up))) { empty_unsent.insert(id); grew = true; }
      }
    }
    for (const std::string& id : empty_unsent) removing.insert(id);
  }
  // A host that notes removals but cannot show the evidence plans no deletion of a container: it says so, and keeps them.
  // No removal of any kind rests on absence without evidence: a pin the Hub lacks is not removed either. (What the Hub shows in its Trash is as it ever was for a pin.)
  if (now.removals_noted && !opted_in) {
    for (auto it = removing.begin(); it != removing.end();) {
      if (type_at(*it) == "folder" || type_at(*it) == "space" || !hub_at(*it)) { skip(*it, "NO_EVIDENCE"); it = removing.erase(it); }
      else ++it;
    }
  }
  std::map<std::string, std::vector<std::string>> target_kids;
  for (const auto& [id, place] : target) target_kids[place.first].push_back(id);
  // What stays is worked out again whenever something is taken out of `removing`: a folder whose pins are held or kept stays with them, and a Profile's last Space is looked at again.
  auto stabilise = [&]() {
  last_removals.clear();
  for (bool changed = true; changed;) {
    changed = false;
    for (auto it = removing.begin(); it != removing.end();) {
      bool keep = unpublished_under.count(*it) > 0;
      for (const std::string& kid : target_kids[*it]) keep = keep || !removing.count(kid);
      const std::string root = removed_with(*it);
      // What went with something that stays is kept whole, while the Hub has it in the Trash to be brought back from. What the Hub has purged does not come back because of what was put beside it here.
      keep = keep || (root != *it && target.count(root) && !removing.count(root) && (!by_evidence || hub_at(*it)));
      // A Profile always keeps one Space: of those that would all go, the first (by id) stays, and the Hub gets it back.
      // That guards against losing a Space by accident (a Space the Hub just does not show). It does not stand in the way of a deletion the person made: when the Hub has the Profile with no live Space
      // at all, every Space of it is in the Trash or gone (a Profile's last Space deleted with Delete Space on another computer), and the browser's go too, the Profile being left with none
      // (ApplyOptions::last_space_follows_trash). The Hub never shows a Profile with no Space for any other reason: the collector no longer makes a Home up for an empty one.
      if (!keep && type_at(*it) == "space") {
        const std::string profile = target_profile(*it);
        bool another = false;
        for (const auto& [other, place] : target) another = another || (other != *it && type_at(other) == "space" && !removing.count(other) && target_profile(other) == profile);
        if (!another && options.last_space_follows_trash && deleted_on_hub(*it) && hub_has_no_live_space(profile)) last_removals.insert(*it);
        else keep = !another;
      }
      if (keep) {
        it = removing.erase(it);
        changed = true;
      } else {
        ++it;
      }
    }
  }
  };
  stabilise();
  // A mass removal waits for the person: held nodes are neither removed nor sent back; "keep" makes them kept (the Hub gets them back, as with any removal the browser refuses).
  std::set<std::string> held_ids;
  bool taken_out = false;
  if (options.hold_mass_removals) {
    std::map<std::string, std::vector<std::string>> removing_by_profile;
    std::map<std::string, size_t> total_by_profile;
    for (const auto& [id, place] : target) {
      if (type_at(id) == "profile") continue;
      ++total_by_profile[target_profile(id)];
    }
    for (const std::string& id : removing) removing_by_profile[target_profile(id)].push_back(id);
    for (auto& [profile, all_ids] : removing_by_profile) {
      const size_t total = total_by_profile[profile];
      // A removal with a mark is the person's, made at any size: it is not counted, and not held (7.10).
      std::vector<std::string> ids;
      for (const std::string& id : all_ids) {
        if (!marked_removal(id)) ids.push_back(id);
      }
      if (!IsMassRemoval(ids.size(), total) || RemovalApproved(options.confirmed_removals, profile, ids)) continue;
      for (const std::string& id : ids) removing.erase(id);
      taken_out = true;
      if (options.keep_profiles.count(profile)) continue;  // the person keeps them: they fall to the kept path below
      held_ids.insert(ids.begin(), ids.end());
      ApplyPlan::Held held{profile, ids.size(), total};
      held.ids.insert(ids.begin(), ids.end());
      for (const std::string& id : ids) {
        if (type_at(id) == "space") held.spaces.push_back(id);
      }
      plan.held.push_back(std::move(held));
    }
  }
  if (taken_out) stabilise();
  // Absent with nothing to say it was removed: kept, the record lets go of it, and the publisher sends it again.
  for (const std::string& id : absent) {
    skip(id, "ABSENT");
    ApplyRecordChange change;
    change.id = id;
    change.forget = true;
    plan.record.push_back(std::move(change));
    plan.publish_owed = true;
  }
  std::vector<std::string> kept = deleted;
  kept.insert(kept.end(), restored.begin(), restored.end());
  for (const std::string& id : owned) {
    if (!removing.count(id) && !held_ids.count(id)) skip(id, "WAITING");  // its own deletion stands; it goes when what is in it is gone (never brought back)
  }
  for (const std::string& id : kept) {
    if (now.removals_noted && !opted_in && browser.count(id) && (type_at(id) == "folder" || type_at(id) == "space" || !hub_at(id))) {  // no old behaviour: nothing is brought back, nothing is removed, and the plan says why
      skip(id, "NO_EVIDENCE");
      continue;
    }
    if (removing.count(id) || held_ids.count(id) || !browser.count(id) || !rec_live(id)) continue;
    const Published::Entry* b = browser.at(id);
    const Published::Entry* rec = rec_live(id);
    const HubNode* h = hub_at(id);
    const bool moved = b->parent != rec->parent || (!by_evidence && b->pos != rec->pos);
    if (!h) {
      skip(id, moved ? "BROWSER_CHANGED" : "KEPT_PURGED");  // it cannot be moved back, and what the browser keeps of it is not on the phone
      // What the person has moved since, and a pin that stays, are the person's to keep: the record lets go of it, and it is sent as a new thing. (A folder or Space that is only here for what is in it goes when that has.)
      if (opted_in && (moved || b->type == "pin")) {
        ApplyRecordChange change;
        change.id = id;
        change.forget = true;
        plan.record.push_back(std::move(change));
        plan.publish_owed = true;
      }
      continue;
    }
    skip(id, moved ? "BROWSER_CHANGED" : "KEPT");
    // The browser keeps it: the record says where the Hub has it, so the publisher moves it back to where the browser has it (out of the Trash, with what is under it).
    if (h->parent != b->parent || h->pos != b->pos) {
      restoring->insert(id);
      ApplyRecordChange change;
      change.id = id;
      change.place = std::make_pair(h->parent, h->pos);
      change.claim_snooze = b->type == "pin" && IsFav(rec->parent) && !IsFav(b->parent);  // the record will no longer say it was a Favorite
      plan.record.push_back(std::move(change));
      plan.publish_owed = true;
    }
  }

  // 4. The lists whose members or order change.
  std::map<std::string, std::vector<std::string>> current;  // as the browser shows them, without what goes
  for (const std::string& id : browser_order) {
    const auto t = target.find(id);
    if (t == target.end() || removing.count(id) || t->second.first != browser.at(id)->parent || t->second.first == "root") continue;
    current[t->second.first].push_back(id);
  }
  std::map<std::string, std::vector<std::pair<std::string, std::string>>> wanted;  // (pos, id): the reducer's order
  for (const auto& [id, place] : target) {
    if (!removing.count(id) && place.first != "root") wanted[place.first].push_back({place.second, id});
  }

  auto order_wanted = [&wanted](const std::string& key) {
    std::vector<std::pair<std::string, std::string>> sorted = wanted[key];
    std::sort(sorted.begin(), sorted.end());
    std::vector<std::string> order;
    for (const auto& [pos, id] : sorted) order.push_back(id);
    return order;
  };
  // Whether this plan puts the list `key` in an order (a kOrder): its members or their order differ from what stays of what the browser shows.
  auto reorders = [&](const std::string& key) { return !made_up_key(key) && order_wanted(key) != current[key]; };
  for (ApplyPlan::Held& held : plan.held) held.reorders_spaces = reorders(held.profile);

  // 5. The actions, parents first.
  std::map<std::string, size_t> create_at, move_at, meta_at, content_at, order_at;
  auto add = [&plan](ApplyAction action) {
    plan.actions.push_back(std::move(action));
    return plan.actions.size() - 1;
  };
  auto profile_of = [&](const std::string& id) { return target_profile(id); };
  std::optional<std::set<std::pair<std::string, std::string>>> names;  // the addresses of the pins that have a name here, each with it
  const auto names_here = [&]() -> const std::set<std::pair<std::string, std::string>>& {
    if (names) return *names;
    names.emplace();
    for (const auto& [id, entry] : record.entries) {
      if (entry.type != "pin" || !entry.named || entry.content.empty()) continue;
      const Json content = ParseJson(entry.content);
      names->emplace(StrOf(content, "url"), StrOf(content, "title"));
    }
    return *names;
  };
  for (const char* type : {"profile", "space", "folder", "pin"}) {
    for (const std::string& id : visible) {
      const auto t = taken.find(id);
      if (t == taken.end() || type_at(id) != type) continue;
      const Taken& k = t->second;
      ApplyAction action;
      action.id = id;
      action.type = type;
      action.profile = profile_of(id);
      action.parent = target.at(id).first;
      if (k.create) {
        action.kind = ApplyAction::Kind::kCreate;
        action.name = k.name;
        action.icon = k.icon;
        action.url = k.url;
        action.title = k.title;
        action.named = std::string(type) == "pin" && names_here().count({k.url, k.title}) > 0;
        action.snooze = k.snooze;
        create_at[id] = add(std::move(action));
        continue;
      }
      if (k.place && target.at(id).first != browser.at(id)->parent) {
        ApplyAction move = action;
        move.kind = ApplyAction::Kind::kMove;
        move_at[id] = add(std::move(move));
      }
      if (k.meta && !k.record_only) {
        ApplyAction meta = action;
        meta.kind = ApplyAction::Kind::kSetMeta;
        meta.name = k.name;
        meta.icon = k.icon;
        meta_at[id] = add(std::move(meta));
      }
      if (k.content) {
        ApplyAction content = action;
        content.kind = ApplyAction::Kind::kSetContent;
        content.url = k.url;
        content.title = k.title;
        content.url_changed = k.url_changed;
        content.title_changed = k.title_changed;
        content.snooze = k.snooze;
        content.snooze_changed = k.snooze_changed;
        content_at[id] = add(std::move(content));
      }
    }
  }
  // What goes, contents first. A thing with its own mark goes on its own, and a container with it only when the host finds it empty (kRemoveEmpty); anything else goes with the one above it.
  for (const char* type : {"pin", "folder", "space"}) {
    std::vector<std::string> ids;
    for (const std::string& id : browser_order) if (removing.count(id) && type_at(id) == type) ids.push_back(id);
    if (std::string(type) == "folder") {  // deepest first
      std::map<std::string, size_t> depth;
      for (const std::string& id : ids) { size_t d = 0; for (std::string at = id; target.count(at) && d <= target.size(); ++d) at = StripFav(target.at(at).first); depth[id] = d; }
      std::stable_sort(ids.begin(), ids.end(), [&](const std::string& x, const std::string& y) { return depth[x] > depth[y]; });
    }
    for (const std::string& id : ids) {
      const bool own = opted_in && (own_marked(id) || empty_unsent.count(id));
      // What is in a folder or Space that goes, goes with it: unless that one goes by kRemoveEmpty (its own mark), which takes nothing with it, so what is in it that the Hub has in the Trash (marked or not:
      // the deletion of that thing itself) is removed on its own first.
      const std::string above = StripFav(target.at(id).first);
      const bool above_goes_empty = opted_in && (own_marked(above) || empty_unsent.count(above)) && type_at(above) != "pin";
      if (!own && removing.count(above) && !above_goes_empty) continue;
      ApplyAction action;
      action.kind = own && std::string(type) != "pin" ? ApplyAction::Kind::kRemoveEmpty : ApplyAction::Kind::kRemove;
      action.id = id;
      action.type = type;
      action.profile = profile_of(id);
      action.parent = target.at(id).first;
      if (action.type == "space" && reorders(action.parent)) action.order = order_wanted(action.parent);
      action.may_be_last = last_removals.count(id) > 0;
      if (action.may_be_last) {
        // The Space's name and icon as the browser has them, untruncated: the record's form is the publisher's (cut to 256 bytes), which a long registry name would never equal.
        const auto local = std::find_if(now.nodes.begin(), now.nodes.end(), [&](const PublishNode& n) { return n.id == id; });
        if (local != now.nodes.end()) {
          action.name = local->name;
          action.icon = local->icon;
        }
        for (const auto& [other, place] : target) {
          if ((type_at(other) == "pin" || type_at(other) == "folder") && target_inside(other, id)) action.covers.push_back(other);
        }
      }
      add(std::move(action));
    }
  }
  std::map<std::string, size_t> unpin_at;
  for (const std::string& id : unpin) {
    ApplyAction action;
    action.kind = ApplyAction::Kind::kUnpin;
    action.id = id;
    action.type = "pin";
    action.profile = hub_profile(id);
    action.parent = hub.at(id).parent;
    unpin_at[id] = add(std::move(action));
  }
  std::vector<std::string> keys;
  for (const auto& [key, kids] : wanted) keys.push_back(key);
  for (const auto& [key, kids] : current) if (!wanted.count(key)) keys.push_back(key);
  std::stable_sort(keys.begin(), keys.end(), [&](const std::string& a, const std::string& b) {
    const bool pa = !IsFav(a) && type_at(a) == "profile", pb = !IsFav(b) && type_at(b) == "profile";
    return pa > pb;  // the Spaces of a profile first: what goes in them is in their own lists
  });
  for (const std::string& key : keys) {
    if (!reorders(key)) continue;
    ApplyAction action;
    action.kind = ApplyAction::Kind::kOrder;
    action.parent = key;
    action.type = IsFav(key) ? "fav" : type_at(key);
    action.profile = IsFav(key) ? StripFav(key) : action.type == "profile" ? key : profile_of(key);
    action.order = order_wanted(key);
    order_at[key] = add(std::move(action));
  }

  // 6. What the record says once they are made.
  for (const std::string& id : visible) {
    const auto t = taken.find(id);
    if (t == taken.end()) continue;
    const Taken& k = t->second;
    const HubNode& h = hub.at(id);
    const std::string& parent = target.at(id).first;
    auto in_order = [&](std::vector<size_t>* needs) {
      if (const auto o = order_at.find(parent); o != order_at.end()) needs->push_back(o->second);
    };
    if (k.create) {
      ApplyRecordChange change;
      change.id = id;
      change.type = h.type;
      change.owner = profile_of(id);
      change.place = std::make_pair(h.parent, h.pos);
      if (IsGroupType(h.type)) change.meta = h.meta;
      if (h.type == "pin") change.content = h.content;
      change.needs.push_back(create_at.at(id));
      in_order(&change.needs);
      plan.record.push_back(std::move(change));
      continue;
    }
    if (k.place) {
      ApplyRecordChange change;
      change.id = id;
      change.place = std::make_pair(h.parent, h.pos);
      if (const auto m = move_at.find(id); m != move_at.end()) change.needs.push_back(m->second);
      in_order(&change.needs);
      // A pin that leaves Favorites: the browser held no snooze while it was one. Once it has moved the record says so too, so that a snooze it carries is brought in, by this plan
      // (the content change below) or by a later one.
      const Published::Entry* before = rec_live(id);
      change.drop_snooze = before && h.type == "pin" && IsFav(before->parent) && !IsFav(parent);
      plan.record.push_back(std::move(change));
    }
    if (k.keep_name) {
      ApplyRecordChange change;
      change.id = id;
      change.name_synced = true;
      plan.record.push_back(std::move(change));
    }
    if (k.meta) {
      ApplyRecordChange change;
      change.id = id;
      change.meta = h.meta;
      change.name_synced = k.name_synced;
      if (!k.record_only) change.needs.push_back(meta_at.at(id));
      plan.record.push_back(std::move(change));
    }
    if (k.content) {
      ApplyRecordChange change;
      change.id = id;
      change.content = h.content;
      change.needs.push_back(content_at.at(id));
      plan.record.push_back(std::move(change));
    }
  }
  for (const std::string& id : unpin) {
    if (!rec_live(id)) continue;  // a page that was only open here: nothing in the record
    ApplyRecordChange change;
    change.id = id;
    change.forget = true;
    change.needs.push_back(unpin_at.at(id));
    plan.record.push_back(std::move(change));
  }
  return plan;
}

}  // namespace

bool IsPristineHome(const std::string& id, const std::map<std::string, HubNode>& hub) {
  const auto found = hub.find(id);
  if (found == hub.end() || found->second.type != "space") return false;
  const Json meta = GroupOf(found->second.meta);
  if (StrOf(meta, "name") != "Home" || !StrOf(meta, "icon").empty() || !StrOf(meta, "theme").empty()) return false;
  for (const auto& [other, node] : hub) {
    if (node.parent == id || node.parent == "today:" + id || node.parent == "archive:" + id) return false;
  }
  return true;
}

std::string FirstLiveSpaceOf(const std::string& profile, const std::map<std::string, HubNode>& hub) {
  std::vector<std::pair<std::string, std::string>> spaces;  // (pos, id)
  for (const auto& [id, node] : hub) {
    if (node.type == "space" && node.parent == profile && IsHubSpaceOf(id, profile, hub)) spaces.push_back({node.pos, id});
  }
  return spaces.empty() ? std::string() : std::min_element(spaces.begin(), spaces.end())->second;
}

bool IsHubSpaceOf(const std::string& id, const std::string& profile, const std::map<std::string, HubNode>& hub) {
  const auto found = hub.find(id);
  return found != hub.end() && found->second.type == "space" && found->second.parent == profile && !(id == kMadeUpHomePrefix + profile && IsPristineHome(id, hub));
}

bool SpaceHoldsOnlyWhatThePlanKnew(const PublishSnapshot& now, const std::string& profile, const std::string& space, const std::string& name, const std::string& icon,
                                   const std::set<std::string>& known) {
  if (!now.covered.count(profile)) return false;  // not read now: nothing is known of it
  const auto here = std::find_if(now.nodes.begin(), now.nodes.end(), [&](const PublishNode& n) { return n.id == space && n.type == "space"; });
  if (here == now.nodes.end() || here->name != name || here->icon != icon) return false;
  std::map<std::string, std::string> parent_of;
  for (const PublishNode& n : now.nodes) parent_of.emplace(n.id, StripFav(n.parent));
  for (const PublishNode& n : now.nodes) {
    if (n.type != "pin" && n.type != "folder") continue;
    std::string at = n.id;
    bool inside = false;
    for (size_t step = 0; step <= now.nodes.size() && !inside; ++step) {
      const auto up = parent_of.find(at);
      if (up == parent_of.end()) break;
      at = up->second;
      inside = at == space;
    }
    if (inside && !known.count(n.id)) return false;
  }
  return true;
}

ApplyPlan PlanApply(const PublishSnapshot& given, const Published& given_record, const std::map<std::string, HubNode>& hub, const ApplyOptions& options) {
  try {
    // The Profiles a window shows that are to be settled first (publisher.h: UnsettledProfiles): the round is planned with the record that joins them to the Hub again.
    std::set<std::string> shown = given.removals_noted && !hub.empty() ? given.covered : std::set<std::string>(), settling;
    std::erase_if(shown, [&](const std::string& id) { return given.windowless.count(id) > 0; });
    for (const std::string& id : UnsettledProfiles(given, given_record, hub)) if (shown.count(id)) settling.insert(id);
    const Published record = SettledRecord(given, given_record, hub, shown, settling, options.evidence ? &*options.evidence : nullptr);
    PublishSnapshot now = given;
    EndDoneMarkers(&now, record, nullptr);
    // What comes back out of the Trash brings back what is in it: the plan is made again until nothing more comes back (one more pass, nearly always; each pass only adds).
    std::set<std::string> restored;
    for (size_t pass = 0;; ++pass) {
      std::set<std::string> restoring;
      ApplyPlan plan = Pass(now, record, hub, restored, &restoring, options);
      restoring.insert(restored.begin(), restored.end());
      if (restoring == restored || pass >= 8) {
        plan.settled = settling;
        if (record.entries.size() != given_record.entries.size() || !settling.empty()) plan.base = record;
        return plan;
      }
      restored = std::move(restoring);
    }
  } catch (...) {
    ApplyPlan failed;
    failed.error = "INTERNAL";
    return failed;
  }
}

Published RecordAfterApply(const ApplyPlan& plan, const Published& before, const std::vector<bool>& done) {
  try {
    Published out = plan.base ? *plan.base : before;
    for (const ApplyRecordChange& change : plan.record) {
      const bool made = std::all_of(change.needs.begin(), change.needs.end(), [&done](size_t i) { return i < done.size() && done[i]; });
      if (!made) continue;
      if (change.forget) {
        out.entries.erase(change.id);
        continue;
      }
      auto entry = out.entries.find(change.id);
      if (!change.type.empty()) {
        Published::Entry fresh = entry != out.entries.end() ? entry->second : Published::Entry();
        fresh.type = change.type;
        fresh.gone_at = 0;
        fresh.owner = change.owner;
        entry = out.entries.insert_or_assign(change.id, std::move(fresh)).first;
      } else if (entry == out.entries.end()) {
        continue;
      }
      if (change.place) {
        entry->second.parent = change.place->first;
        entry->second.pos = change.place->second;
      }
      if (change.drop_snooze) {
        entry->second.content = WithoutSnooze(entry->second.content);
        entry->second.seen_content = WithoutSnooze(entry->second.seen_content);
      }
      if (change.claim_snooze && !entry->second.seen_content.empty()) entry->second.seen_content = WithSnoozeOf(entry->second.seen_content, entry->second.content);
      // A group taken from the Hub: the browser's form of it is read at the publisher's next look (Published::Entry::adopt), so what the browser cannot hold of it is not sent back.
      if (change.meta) {
        entry->second.meta = *change.meta;
        entry->second.seen_meta.clear();
        entry->second.adopt |= 1;
      }
      if (change.name_synced && entry->second.type == "profile") entry->second.name_synced = true;
      if (change.content) {
        entry->second.content = *change.content;
        entry->second.seen_content.clear();
        entry->second.adopt |= 2;
      }
    }
    if (plan.error.empty()) {  // the round looked at these Profiles: what a purge moved into them out of a deleted one has been looked at
      for (const std::string& profile : plan.reached) out.owed.erase(profile);
      if (!plan.reached.empty()) out.owed.erase("*");
    }
    return out;
  } catch (...) {
    return before;
  }
}

std::map<std::string, HubNode> HubNodesOfAnswer(const std::string& tree_answer) {
  try {
    const Json answer = ParseJson(tree_answer);  // kept in a variable: a member of a temporary is freed with it
    const Json* ok = answer.is_object() ? answer.Get("ok") : nullptr;
    if (!ok || !ok->is_bool() || !ok->as_bool()) return {};
    return HubNodes(answer);
  } catch (...) {
    return {};
  }
}

std::map<std::string, HubNode> HubNodesOfAnswer(const std::string& tree_answer, const std::string& self_device, std::vector<OtherSpaceTabs>* other) {
  if (other) other->clear();
  try {
    const Json answer = ParseJson(tree_answer);
    const Json* ok = answer.is_object() ? answer.Get("ok") : nullptr;
    if (!ok || !ok->is_bool() || !ok->as_bool()) return {};
    if (other) *other = OtherDevicesTabs(answer, self_device);
    return HubNodes(answer);
  } catch (...) {
    if (other) other->clear();
    return {};
  }
}

std::vector<OtherSpaceTabs> OtherTabsOfAnswer(const std::string& tree_answer, const std::string& self_device) {
  try {
    const Json answer = ParseJson(tree_answer);
    const Json* ok = answer.is_object() ? answer.Get("ok") : nullptr;
    if (!ok || !ok->is_bool() || !ok->as_bool()) return {};
    return OtherDevicesTabs(answer, self_device);
  } catch (...) {
    return {};
  }
}

std::optional<std::set<std::string>> OtherWritersOfStatus(const std::string& status_answer, std::string* self_device) {
  if (self_device) self_device->clear();
  try {
    const Json answer = ParseJson(status_answer);
    const Json* ok = answer.is_object() ? answer.Get("ok") : nullptr;
    if (!ok || !ok->is_bool() || !ok->as_bool()) return std::nullopt;
    const auto text = [](const Json& object, const char* key) -> std::string {
      const Json* value = object.Get(key);
      return value && value->is_string() ? value->as_string() : std::string();
    };
    const std::string self = text(answer, "device");
    if (self_device) *self_device = self;
    const Json* members = answer.Get("members");
    if (!members || !members->is_array()) return std::nullopt;
    std::set<std::string> out;
    for (const Json& member : members->items()) {
      if (!member.is_object()) continue;
      const std::string device = text(member, "device"), role = text(member, "role");
      // The founder is an ordinary member too; the Recovery Kit's key never writes a tab.
      if (!device.empty() && device != self && (role == "member" || role == "founder")) out.insert(device);
    }
    return out;
  } catch (...) {
    return std::nullopt;
  }
}

std::string RecordTextAfterApply(const ApplyPlan& plan, const std::string& record_text, const std::vector<bool>& done, const PublishSnapshot& browser) {
  try {
    const Published before = Published::Parse(record_text);
    Published made = AdoptBrowserForms(browser, RecordAfterApply(plan, before, done));
    // (With nothing changed in the browser its preferences may have a mark that is not on the disk yet: the record keeps the one it had.)
    if (!plan.settled.empty() || std::find(done.begin(), done.end(), true) != done.end()) NoteStamps(browser, plan.reached, &made);
    const std::string after = made.Serialize();
    return after == before.Serialize() ? record_text : after;
  } catch (...) {
    return record_text;
  }
}

}  // namespace crescent::sync
