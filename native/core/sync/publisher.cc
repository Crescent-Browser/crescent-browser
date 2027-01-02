// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/publisher.h"

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <utility>

#include "native/core/sync/envelope.h"
#include "native/core/sync/hub.h"  // kStaleDays
#include "native/core/sync/pos.h"

namespace crescent::sync {
namespace {

constexpr size_t kMaxName = 256, kMaxIcon = 64, kMaxTheme = 64, kMaxUrl = 8192, kMaxTitle = 2048;
const char kFavPrefix[] = "fav:";

bool IdChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

bool ValidId(const std::string& id) {
  if (id.empty() || id.size() > 128 || id == "root" || id == "trash") return false;
  return std::all_of(id.begin(), id.end(), IdChar);
}

// At most `max_bytes` bytes, never in the middle of a character (the text is valid UTF-8).
std::string CutUtf8(const std::string& s, size_t max_bytes) {
  if (s.size() <= max_bytes) return s;
  size_t n = max_bytes;
  while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
  return s.substr(0, n);
}

// A name or title is one line of text: a control character becomes a space.
std::string OneLine(std::string s) {
  for (char& c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) c = ' ';
  }
  return s;
}

bool Blank(const std::string& s) { return std::all_of(s.begin(), s.end(), [](char c) { return c == ' '; }); }

bool IsWebUrl(const std::string& url) {
  auto starts = [&url](const char* prefix) {
    size_t i = 0;
    for (; prefix[i]; ++i) {
      if (i >= url.size()) return false;
      char c = url[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != prefix[i]) return false;
    }
    return url.size() > i;  // something after the scheme
  };
  return starts("http://") || starts("https://");
}

// The address without a user name and password in it (`https://alice:secret@host/path` is `https://host/path`): a password is never sent to a phone (SPEC 1). Only the authority is
// looked at: an @ in the path, the query or the fragment stays. A browser treats a backslash like a slash in an http or https address, so it ends the authority too
// (`https://example.com\@other.test/` is the page `/@other.test/` of example.com, not credentials for other.test), and it skips any more slashes or backslashes after the scheme
// before the authority begins (`https:///alice:secret@host/` is host, with alice's password).
std::string WithoutCredentials(const std::string& url) {
  const size_t scheme_end = url.find("://");
  if (scheme_end == std::string::npos) return url;
  size_t start = url.find_first_not_of("/\\", scheme_end + 3);
  if (start == std::string::npos) start = url.size();
  const size_t authority_end = url.find_first_of("/\\?#", start);
  const size_t end = authority_end == std::string::npos ? url.size() : authority_end;
  const size_t at = url.rfind('@', end == 0 ? 0 : end - 1);
  if (at == std::string::npos || at < start || at >= end) return url;
  return url.substr(0, start) + url.substr(at + 1);
}

bool NoControls(const std::string& s) {
  return std::none_of(s.begin(), s.end(), [](char c) { const unsigned char u = static_cast<unsigned char>(c); return u <= 0x20 || u == 0x7f; });
}

bool ValidSuffix(const std::string& s) {
  if (s.size() < 4 || s.size() > 8) return false;
  return std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'); });
}

bool IsGroupType(const std::string& type) { return type == "profile" || type == "space" || type == "folder"; }

// SPEC 6.2: where a node may live.
bool MayHold(const std::string& parent_type, const std::string& child_type) {
  if (parent_type == "root") return child_type == "profile";
  if (parent_type == "profile") return child_type == "space";
  if (parent_type == "space" || parent_type == "folder") return child_type == "folder" || child_type == "pin";
  if (parent_type == "fav") return child_type == "pin";
  return false;
}

// What the Hub is given for a node, or what a node stands for in the plan: placement and the group, cleaned to the protocol's limits.
struct Item {
  PublishNode node;
  std::string meta, content;  // canonical JSON of the group
  bool named = false;         // for the record (Published::Entry::named)
};

Json MetaOf(const PublishNode& n) {
  Json meta = Json::MakeObject();
  meta.Set("name", n.name);
  if (!n.icon.empty()) meta.Set("icon", n.icon);
  if (!n.theme.empty()) meta.Set("theme", n.theme);
  return meta;
}

Json ContentOf(const PublishNode& n) {
  Json content = Json::MakeObject();
  content.Set("url", n.url);
  content.Set("title", n.title);
  if (!n.icon.empty()) content.Set("icon", n.icon);
  if (n.snooze && *n.snooze > 0) content.Set("snooze", *n.snooze);
  return content;
}

bool IsFavParent(const std::string& parent) { return parent.compare(0, sizeof(kFavPrefix) - 1, kFavPrefix) == 0; }

// Returns the reason the node cannot be published, or "" after cleaning it in place.
std::string Clean(PublishNode* n) {
  if (!ValidId(n->id)) return "BAD_ID";
  if (!IsGroupType(n->type) && n->type != "pin") return "BAD_TYPE";
  if (!ValidUtf8(n->name) || !ValidUtf8(n->title) || !ValidUtf8(n->icon) || !ValidUtf8(n->theme) || !ValidUtf8(n->url)) return "BAD_TEXT";
  if (n->icon.size() > kMaxIcon || !NoControls(n->icon)) n->icon.clear();
  if (n->snooze && (*n->snooze < 0 || *n->snooze >= kSnoozeLimitMs)) n->snooze.reset();  // not a time: nothing is said about the snooze
  if (n->type != "pin") n->snooze.reset();
  else if (IsFavParent(n->parent)) n->snooze = 0;  // a Favorite never snoozes (SPEC 6.1)
  if (n->type == "pin") {
    if (n->url.size() > kMaxUrl || !NoControls(n->url) || !IsWebUrl(n->url)) return "BAD_URL";
    n->url = WithoutCredentials(n->url);
    if (!IsWebUrl(n->url)) return "BAD_URL";  // nothing was left of it
    n->title = CutUtf8(OneLine(n->title), kMaxTitle);
    n->name.clear();
    n->theme.clear();
  } else {
    n->name = CutUtf8(OneLine(n->name), kMaxName);
    if (n->name.empty() || Blank(n->name)) return "NO_NAME";
    if (n->theme.size() > kMaxTheme || !NoControls(n->theme)) n->theme.clear();
    n->url.clear();
    n->title.clear();
  }
  return std::string();
}

std::string FavKey(const std::string& profile) { return std::string(kFavPrefix) + profile; }

// A group's canonical JSON as an object: an empty one when there is none, or it cannot be read.
Json ObjectOf(const std::string& group) {
  if (group.empty()) return Json::MakeObject();
  try {
    Json parsed = ParseJson(group);
    return parsed.is_object() ? parsed : Json::MakeObject();
  } catch (const ProtocolError&) {
    return Json::MakeObject();
  }
}
int64_t SnoozeIn(const std::string& content) {
  const Json object = ObjectOf(content);  // kept in a variable: a member of a temporary is freed with it
  const Json* v = object.Get("snooze");
  return v && v->is_int() && v->as_int() > 0 ? v->as_int() : 0;
}
// `content` with `snooze` as its snooze (0: none).
std::string WithSnooze(const std::string& content, int64_t snooze) {
  const Json object = ObjectOf(content);
  Json out = Json::MakeObject();
  for (const auto& [key, value] : object.members()) {
    if (key != "snooze") out.Set(key, value);
  }
  if (snooze > 0) out.Set("snooze", snooze);
  return CanonicalJson(out);
}

std::string StringOf(const Json& o, const char* key);  // (defined with the purge's helpers)
// Whether a title says no more than the address: what a pin is called while its page's title is not known, in any of the forms an address is shown in.
bool IsOnlyTheAddress(const std::string& title, const std::string& url) {
  const auto plain = [](std::string text) {
    for (const char* start : {"https://", "http://", "www."}) {
      if (text.compare(0, std::string(start).size(), start) == 0) text.erase(0, std::string(start).size());
    }
    if (!text.empty() && text.back() == '/') text.pop_back();
    return text;
  };
  return title == CutUtf8(url, kMaxTitle) || plain(title) == plain(url);
}

// The title the Hub was last given for this pin, while it is still the same page: one given for another address (an old address used as the title, or the old page's) is not this one's, and nothing is known then.
// From the record (`told`), or from the Hub (`there`) for a pin the record does not have; null when there is none.
std::optional<std::string> KnownTitle(const Published::Entry* told, const HubNode* there, const std::string& url) {
  if (!told) {
    const Json content = ObjectOf(there ? there->content : std::string());
    if (StringOf(content, "url") != url) return std::nullopt;
    return StringOf(content, "title");
  }
  const Json seen = ObjectOf(told->seen_content), content = ObjectOf(told->content);
  // The browser's own form of it first, when it has one (an address it writes another way than the phone did): its title is the one the browser last had for that address.
  const bool seen_here = StringOf(seen, "url") == url;
  if (const std::string title = seen_here ? StringOf(seen, "title") : std::string(); !Blank(title) && !IsOnlyTheAddress(title, url)) return title;
  if (!seen_here && StringOf(content, "url") != url) return std::nullopt;
  return StringOf(content, "title");
}

// A Favorites list is under its profile.
std::string StripFav(const std::string& parent) {
  return parent.compare(0, sizeof(kFavPrefix) - 1, kFavPrefix) == 0 ? parent.substr(sizeof(kFavPrefix) - 1) : parent;
}
// The node a parent key belongs to: a Favorites list is its Profile's, a Today or archive list its Space's.
std::string OwnerOf(const std::string& parent) {
  for (const char* prefix : {"fav:", "today:", "archive:"}) {
    const std::string p(prefix);
    if (parent.compare(0, p.size(), p) == 0) return parent.substr(p.size());
  }
  return parent;
}
// The Profile the record's places lead to from `id`, "" when they lead nowhere (a place the record has no entry for, or a circle).
std::string ProfileAbove(const Published& record, const std::string& id) {
  std::string at = id;
  for (size_t step = 0; step <= record.entries.size(); ++step) {
    const auto e = record.entries.find(at);
    if (e == record.entries.end()) return std::string();
    if (e->second.type == "profile") return at;
    at = OwnerOf(e->second.parent);
  }
  return std::string();
}

// Where the Hub has each node: the Hub's own parents (when the host has them), with the moves this plan makes applied as they are emitted. Every decision about what a move does
// to the tree (a cycle, what a trash hides, what a restored node brings back) asks this, not the record, which only says what the browser last told the Hub.
class HubView {
 public:
  explicit HubView(const std::map<std::string, std::string>* hub) : hub_(hub) {}
  bool known() const { return hub_ != nullptr && !hub_->empty(); }  // an empty tree is one that could not be read, not one with nothing in it
  bool Parent(const std::string& id, std::string* parent) const {
    const auto moved = moved_.find(id);
    if (moved != moved_.end()) { *parent = moved->second; return true; }
    if (hub_) {
      const auto at = hub_->find(id);
      if (at != hub_->end()) { *parent = at->second; return true; }
    }
    return false;
  }
  void Move(const std::string& id, const std::string& parent) { moved_[id] = parent; }
  // `node` is `ancestor` or inside it.
  bool Inside(const std::string& node, const std::string& ancestor) const {
    std::string at = node;
    for (size_t step = 0; step <= Limit(); ++step) {
      if (at == ancestor) return true;
      std::string up;
      if (!Parent(at, &up)) return false;
      at = StripFav(up);
    }
    return false;
  }
  // The Profile the Hub has `id` under, "" when it is in the Trash (or under something that is) or that cannot be told.
  std::string LiveProfile(const std::string& id) const {
    std::string at = id;
    for (size_t step = 0; step <= Limit(); ++step) {
      std::string up;
      if (!Parent(at, &up) || up == "trash") return std::string();
      if (up == "root") return at;
      at = OwnerOf(up);
    }
    return std::string();
  }
  // `node` is in the Trash, or inside a node of `going` (which this plan trashes or finds already hidden).
  bool HiddenUnder(const std::string& node, const std::set<std::string>& going) const {
    std::string at = node;
    for (size_t step = 0; step <= Limit(); ++step) {
      std::string up;
      if (!Parent(at, &up)) return false;
      if (up == "trash") return true;
      at = StripFav(up);
      if (going.count(at)) return true;
    }
    return false;
  }

 private:
  size_t Limit() const { return (hub_ ? hub_->size() : 0) + moved_.size() + 2; }
  const std::map<std::string, std::string>* hub_;
  std::map<std::string, std::string> moved_;
};

// Whether the pin was removed here, from the Profile the record has it in: the Profile it was moved out of notes a removal too, and the pin keeps its id in the other.
bool RemovedHere(const PublishSnapshot& now, const std::string& id, const Published::Entry& e) {
  const auto removed = now.removed_pins.find(e.owner);
  return removed != now.removed_pins.end() && removed->second.count(id) > 0;
}
// The marker the person's removal of `id` left (PublishSnapshot::removals), by the Hub id whatever Profile the record has it in: its id, or "" when there is none.
std::string MarkerOf(const PublishSnapshot& now, const std::string& id) {
  const auto found = now.removals.find(id);
  return found != now.removals.end() ? found->second.marker : std::string();
}
// Why a marker cannot be carried, "" when it can: its id (ValidMarkerId) or its Profile (a Hub id the Hub's tree has, when it is known).
std::string CheckMarker(const PublishSnapshot::Removal& removal, const std::map<std::string, HubNode>* hub) {
  if (!ValidMarkerId(removal.marker)) return "BAD_MARKER";
  if (removal.profile.empty() || (hub && !hub->empty() && !hub->count(removal.profile))) return "NO_PROFILE";
  return std::string();
}
// How a marker ended. Two functions decide it, and they do not mean the same: PlanPublish says what the plan MEANS TO DO (PublishPlan::carried_out, ::kept: the thing will be trashed by this plan, or is
// protected); ConfirmedEnd says what IS SO in the Hub's confirmed state (PublishResult::carried_out, ::kept: what a host may act on). A host drops a marker only for the second.
enum class MarkerEnd { kOpen, kCarriedOut, kKept };
// From the Hub's confirmed state (`confirmed`; `shown` is the optimistic view, which has what this computer sent that is still waiting): the thing is directly in the Trash with a mark, or purged, or closed
// as a tab, or this device's own open tab, or in the browser as a page again, or was never told and nothing of it waits: carried out. It is another device's open tab, or live in a Profile other than the one it
// was deleted from (somebody moved it there): kept. A thing that is only hidden inside somebody else's container stays open: it still gets its own trash.
MarkerEnd ConfirmedEnd(const PublishSnapshot::Removal& removal, const std::string& id, const std::map<std::string, HubNode>& confirmed, const std::map<std::string, HubNode>& shown,
                       const RemovalEvidence& evidence, const std::set<std::string>& in_browser, bool in_record, const std::string& device) {
  const auto c = confirmed.find(id);
  if (c != confirmed.end()) {
    if (!c->second.held_device.empty()) return c->second.held_device == device ? MarkerEnd::kCarriedOut : MarkerEnd::kKept;
    if (c->second.parent == "trash" && IsRemovalPos(c->second.pos)) return MarkerEnd::kCarriedOut;
  }
  if (evidence.purged.count(id) || evidence.closed.count(id) || in_browser.count(id)) return MarkerEnd::kCarriedOut;
  if (c != confirmed.end() && !evidence.hidden.count(id)) {  // live: in the Profile it was deleted from, or in another one now
    std::string at = id;
    for (size_t step = 0; step <= confirmed.size(); ++step) {
      const auto node = confirmed.find(at);
      if (node == confirmed.end()) break;
      if (node->second.type == "profile") return at == removal.profile ? MarkerEnd::kOpen : MarkerEnd::kKept;
      const std::string& up = node->second.parent;
      if (up == "root" || up == "trash") break;
      at = up.rfind("fav:", 0) == 0 ? up.substr(4) : up;
    }
  }
  if (c == confirmed.end() && !in_record && !shown.count(id) && !evidence.hidden.count(id)) return MarkerEnd::kCarriedOut;  // never told, and nothing in the outbox
  return MarkerEnd::kOpen;
}
// The Profile a removal was made from: the marker's own, else (an older note) the record's.
std::string RemovedFrom(const PublishSnapshot& now, const std::string& id, const Published::Entry& e) {
  const auto found = now.removals.find(id);
  return found != now.removals.end() ? found->second.profile : e.owner;
}
// What says the person removed `id` (an entry of the record, its type and Profile as the record has them): the marker's id, or "-" for an older note, or "" for nothing. The notes of a Profile whose
// last Space was deleted count (removed_spaces, and `emptied` for a Profile with no window); so does the older pin note.
// A host that notes removals leaves nothing unmarked: an older note (a pin in removed_pins, a Space in removed_spaces) gets a mark derived from the thing's id, so that every computer knows the person
// did it, and a Space or folder that still holds something is never trashed as if nobody had.
std::string LegacyMarker(const std::string& id) { return "l" + ProfileTag(id); }
std::string RemovalOf(const PublishSnapshot& now, const std::string& id, const Published::Entry& e) {
  if (now.removals_noted) {
    if (const std::string marker = MarkerOf(now, id); !marker.empty()) return marker;
  }
  const std::string note = now.removals_noted ? LegacyMarker(id) : std::string("-");
  if (e.type == "pin" && RemovedHere(now, id, e)) return note;
  if (e.type == "space") {
    const auto named = now.removed_spaces.find(id);
    if (named != now.removed_spaces.end() && named->second == e.owner) return note;
  }
  return std::string();
}
// The markers that have ended with a send are noted in the entries of their things (EndDoneMarkers reads it). One the record has let go of gets an entry as a dropped thing, when the Hub has it.
void NoteDoneMarkers(const PublishSnapshot& now, const std::set<std::string>& carried_out, const std::set<std::string>& kept, const std::map<std::string, HubNode>& hub, Published* record) {
  for (const auto& [id, removal] : now.removals) {
    if (!carried_out.count(removal.marker) && !kept.count(removal.marker)) continue;
    auto entry = record->entries.find(id);
    if (entry == record->entries.end()) {
      const auto there = hub.find(id);
      if (there == hub.end() || (!IsGroupType(there->second.type) && there->second.type != "pin")) continue;
      Published::Entry dropped;
      dropped.type = there->second.type;
      dropped.parent = there->second.parent;
      dropped.pos = there->second.pos;
      dropped.meta = there->second.meta;
      dropped.content = there->second.content;
      dropped.owner = removal.profile;
      dropped.gone_at = std::max<uint64_t>(1, record->generation);
      entry = record->entries.emplace(id, std::move(dropped)).first;
    } else if (entry->second.gone_at && !entry->second.mark.empty() && entry->second.mark != removal.marker) {
      continue;  // (dropped by another deletion of this computer's: that one's mark says who may bring it back)
    }
    entry->second.mark = removal.marker;
    entry->second.mark_done = true;
  }
}
// Whether the snapshot has `profile` as a window shows it. Any other Profile (read with no window, PublishSnapshot::windowless, or only listed) is as the disk has it, which may be behind the Hub.
// (A host that does not note removals takes what one listing lacks for closed, so the next listing must be able to bring it back: there a Profile that is only listed counts as read.)
bool FromAWindow(const PublishSnapshot& now, const std::string& profile) {
  if (now.covered.empty()) return true;
  return now.covered.count(profile) ? now.windowless.count(profile) == 0 : !now.removals_noted;
}
// Whether a thing of a Profile that is not read from a window (FromAWindow) waits for one: only what can be shown to be a change made here is sent, a thing that neither the record nor the Hub has (it is
// new), or a thing the Hub still shows exactly as the record says it was told (nobody else changed it since, so what differs in the browser was changed here). Anything else (no record entry for what the
// Hub has, one it dropped, a place or text the Hub has since changed) waits, and the apply side settles it when a window opens. `there`: the Hub's node, nullptr when it has none. What the Hub was given
// is compared (Entry::meta, ::content), never the browser's own form of it (seen_*). The list of Profiles is not read from any Profile's preferences and is never behind: a Profile the record says was deleted
// here and that is there again (a deletion called off) comes back at once, and with it what is in it, or it would be purged in time.
bool WaitsForAWindow(const Published::Entry* old, const HubNode* there, bool tree_known) {
  if (!tree_known) return true;
  if (!there) return old != nullptr;
  if (old && old->type == "profile" && old->gone_at) return false;
  if (!old || old->gone_at || there->parent != old->parent || there->meta != old->meta) return true;
  return old->type != "profile" && (there->pos != old->pos || there->content != old->content);  // (a Profile's place among the others is no change of anybody's to it)
}
// Whether the browser's lacking the record's entry `id` says nothing of the person having removed it (publisher.h: PublishSnapshot::pins_kept, ::removals_noted): a pin of a Profile that is read,
// and a folder or Space when the host notes every removal, that nothing says was removed here.
bool LostNode(const PublishSnapshot& now, const std::string& id, const Published::Entry& e) {
  if (e.type == "pin") {
    if (!(now.pins_kept || now.removals_noted) || !(now.covered.empty() || now.covered.count(e.owner))) return false;
    return RemovalOf(now, id, e).empty();
  }
  if (e.type != "folder" && e.type != "space") return false;
  if (!now.removals_noted) return false;
  return RemovalOf(now, id, e).empty();
}

}  // namespace

std::optional<Json> PublishPinContent(const std::string& url, const std::string& title) {
  PublishNode pin;
  pin.id = "pin";
  pin.type = "pin";
  pin.url = url;
  pin.title = title;
  if (!Clean(&pin).empty()) return std::nullopt;
  if (Blank(pin.title)) pin.title = CutUtf8(pin.url, kMaxTitle);
  return ContentOf(pin);
}

namespace {
// Reads `text` into `out`. False when it is not a whole record: not one at all (`out` is left empty), or one with an entry that is not whole (which is left out).
bool ReadRecord(const std::string& text, Published* out) {
  bool whole = true;
  try {
    const Json root = ParseJson(text);
    if (!root.is_object()) return false;
    const Json* v = root.Get("v");
    const Json* nodes = root.Get("nodes");
    if (!v || !v->is_int() || v->as_int() != 1 || !nodes || !nodes->is_array()) return false;
    if (const Json* g = root.Get("g"); g && g->is_int() && g->as_int() > 0) out->generation = static_cast<uint64_t>(g->as_int());
    if (const Json* in = root.Get("in"); in && in->is_int() && in->as_int() > 0) out->ids_number = static_cast<uint64_t>(in->as_int());
    if (const Json* dow = root.Get("dow"); dow && dow->is_array()) {
      for (const Json& id : dow->items()) {
        if (id.is_string() && (id.as_string() == "*" || ValidId(id.as_string()))) out->owed.insert(id.as_string());
      }
    }
    const Json* sz = root.Get("sz");
    const bool carries_snooze = sz && sz->is_int() && sz->as_int() == 1;
    auto str = [](const Json& o, const char* k) -> const std::string* {
      const Json* s = o.Get(k);
      return s && s->is_string() ? &s->as_string() : nullptr;
    };
    for (const Json& n : nodes->items()) {
      if (!n.is_object()) { whole = false; continue; }
      const std::string *id = str(n, "id"), *t = str(n, "t"), *p = str(n, "p"), *o = str(n, "o");
      if (!id || !t || !p || !o || !ValidId(*id)) { whole = false; continue; }
      Published::Entry e;
      e.type = *t;
      e.parent = *p;
      e.pos = *o;
      if (const std::string* m = str(n, "m")) e.meta = *m;
      if (const std::string* c = str(n, "c")) e.content = *c;
      if (const Json* x = n.Get("x"); x && x->is_int() && x->as_int() > 0) e.gone_at = static_cast<uint64_t>(x->as_int());
      if (const std::string* sm = str(n, "sm")) e.seen_meta = *sm;
      if (const std::string* sc = str(n, "sc")) e.seen_content = *sc;
      if (const Json* nm = n.Get("nm"); nm && nm->is_int() && nm->as_int() == 1 && e.type == "pin") e.named = true;
      if (const Json* a = n.Get("a"); a && a->is_int() && a->as_int() > 0 && a->as_int() < 4) e.adopt = static_cast<int>(a->as_int());
      if (const Json* d = n.Get("d"); d && d->is_int() && d->as_int() == 1) e.deleted_profile = true;
      if (const Json* un = n.Get("un"); un && un->is_int() && un->as_int() == 1) e.unsent = true;
      if (const Json* ns = n.Get("ns"); ns && ns->is_int() && ns->as_int() == 1 && e.type == "profile") e.name_synced = true;
      if (const std::string* ln = str(n, "ln"); ln && e.type == "profile") e.linked_name = *ln;
      if (const Json* tm = n.Get("tm"); tm && tm->is_int() && tm->as_int() > 0) e.trashed_ms = tm->as_int();
      if (const Json* ts = n.Get("ts"); ts && ts->is_int() && ts->as_int() > 0) e.trashed_seq = ts->as_int();
      if (const Json* om = n.Get("om"); om && om->is_int() && om->as_int() > 0) e.observed_ms = om->as_int();
      if (const Json* rm = n.Get("rm"); rm && rm->is_int() && rm->as_int() > 0) e.ready_ms = rm->as_int();
      if (const Json* ps = n.Get("ps"); ps && ps->is_int() && ps->as_int() > 0) e.purged_seq = ps->as_int();
      if (const std::string* pr = str(n, "pr")) e.owner = *pr;
      if (const Json* md = n.Get("md"); md && md->is_int() && md->as_int() == 1) e.mark_done = true;
      if (const std::string* mk = str(n, "mk"); mk && (e.gone_at || e.mark_done)) e.mark = *mk;
      if (const std::string* mw = str(n, "mw"); mw && e.type == "profile") e.made_with = *mw;
      if ((!IsGroupType(e.type) && e.type != "pin") || !ValidPos(e.pos)) { whole = false; continue; }
      if (!carries_snooze && e.type == "pin") {
        // Written by a build that never sent a snooze nor brought one in: the browser has none of what is here, which came from a phone. Left out, the next apply brings it in.
        if (SnoozeIn(e.content)) e.content = WithSnooze(e.content, 0);
        if (SnoozeIn(e.seen_content)) e.seen_content = WithSnooze(e.seen_content, 0);
      }
      out->entries[*id] = std::move(e);
    }
    // An earlier build's record does not say which Profile an entry is in: its places do, where they lead to one.
    for (auto& [id, e] : out->entries) {
      if (e.owner.empty()) e.owner = ProfileAbove(*out, id);
    }
    // This device's open tabs (SPEC 6.10): a record of a build that never shared them has none of these keys.
    if (const Json* tb = root.Get("tb"); tb && tb->is_array()) {
      for (const Json& n : tb->items()) {
        const std::string *id = n.is_object() ? str(n, "id") : nullptr, *p = n.is_object() ? str(n, "p") : nullptr, *o = n.is_object() ? str(n, "o") : nullptr;
        if (!id || !p || !o || !ValidId(*id) || p->compare(0, 6, "today:") != 0 || !ValidPos(*o)) { whole = false; continue; }
        Published::Tab tab;
        tab.parent = *p;
        tab.pos = *o;
        if (const std::string* c = str(n, "c")) tab.content = *c;
        // (A "cp" field, written by an earlier build, is ignored: the record never holds a saved page's key.)
        if (const std::string* pr = str(n, "pr")) tab.owner = *pr;
        out->tabs[*id] = std::move(tab);
      }
    }
    if (const std::string* lb = str(root, "lb")) out->label = *lb;
    if (const Json* sh = root.Get("sh"); sh && sh->is_int() && sh->as_int() == 1) out->shared = true;
  } catch (const ProtocolError&) {
    *out = Published();  // not one of ours
    return false;
  }
  return whole;
}
}  // namespace

Published Published::Parse(const std::string& text) {
  Published out;
  if (!text.empty()) ReadRecord(text, &out);
  return out;
}

bool Published::Readable(const std::string& text) {
  try {
    Published out;
    return text.empty() || ReadRecord(text, &out);
  } catch (...) {
    return false;
  }
}

std::string Published::Serialize() const {
  Json nodes = Json::MakeArray();
  for (const auto& [id, e] : entries) {
    Json n = Json::MakeObject();
    n.Set("id", id);
    n.Set("t", e.type);
    n.Set("p", e.parent);
    n.Set("o", e.pos);
    if (!e.meta.empty()) n.Set("m", e.meta);
    if (!e.content.empty()) n.Set("c", e.content);
    if (e.gone_at) n.Set("x", static_cast<int64_t>(e.gone_at));
    if (!e.seen_meta.empty()) n.Set("sm", e.seen_meta);
    if (!e.seen_content.empty()) n.Set("sc", e.seen_content);
    if (e.named && e.type == "pin") n.Set("nm", 1);
    if (e.adopt) n.Set("a", static_cast<int64_t>(e.adopt));
    if (e.deleted_profile) n.Set("d", 1);
    if (e.unsent) n.Set("un", 1);
    if (e.name_synced) n.Set("ns", 1);
    if (!e.linked_name.empty() && e.type == "profile") n.Set("ln", e.linked_name);
    if (e.trashed_ms) n.Set("tm", e.trashed_ms);
    if (e.trashed_seq) n.Set("ts", e.trashed_seq);
    if (e.observed_ms) n.Set("om", e.observed_ms);
    if (e.ready_ms) n.Set("rm", e.ready_ms);
    if (e.purged_seq) n.Set("ps", e.purged_seq);
    if (!e.owner.empty() && e.type != "profile") n.Set("pr", e.owner);
    if (!e.mark.empty() && (e.gone_at || e.mark_done)) n.Set("mk", e.mark);
    if (!e.mark.empty() && e.mark_done) n.Set("md", 1);
    if (!e.made_with.empty() && e.type == "profile") n.Set("mw", e.made_with);
    nodes.Push(std::move(n));
  }
  Json deleted = Json::MakeArray();
  for (const auto& [id, e] : entries) {
    if (e.type == "profile" && e.deleted_profile) deleted.Push(id);
  }
  Json root = Json::MakeObject();
  // The deleted Profiles once more, under the key that canonical JSON puts first: what is left of a text cut short still names them (ForgetDeletedProfile).
  root.Set("del", std::move(deleted));
  root.Set("v", 1);
  root.Set("sz", 1);  // this record's contents carry what the browser told of a snooze (ReadRecord)
  if (generation) root.Set("g", static_cast<int64_t>(generation));
  if (ids_number) root.Set("in", static_cast<int64_t>(ids_number));
  if (!owed.empty()) {  // (after "del", before the rest: what is left of a text cut short still names them; ForgetDeletedProfile)
    Json list = Json::MakeArray();
    for (const std::string& id : owed) list.Push(id);
    root.Set("dow", std::move(list));
  }
  root.Set("nodes", std::move(nodes));
  if (!tabs.empty()) {  // (only a record that shared open tabs has these: every other record is written as it always was)
    Json list = Json::MakeArray();
    for (const auto& [id, t] : tabs) {
      Json n = Json::MakeObject();
      n.Set("id", id);
      n.Set("p", t.parent);
      n.Set("o", t.pos);
      if (!t.content.empty()) n.Set("c", t.content);
      if (!t.owner.empty()) n.Set("pr", t.owner);
      list.Push(std::move(n));
    }
    root.Set("tb", std::move(list));
  }
  if (!label.empty()) root.Set("lb", label);
  if (shared) root.Set("sh", 1);
  return CanonicalJson(root, 64);
}

Json ForgetDeviceCommand(const std::string& device, int64_t at_ms) {
  if (!ValidId(device) || device.size() > 64) return Json();
  Json forget = Json::MakeObject();
  forget.Set("op", "tab.forget");
  forget.Set("device", device);
  Json label = Json::MakeObject();
  label.Set("op", "collection.delete");
  label.Set("collection", "devices");
  label.Set("key", device);
  Json ops = Json::MakeArray();
  ops.Push(std::move(forget));
  ops.Push(std::move(label));
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", "browser");
  Json command = Json::MakeObject();
  if (at_ms > 0) command.Set("at", at_ms);
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(ops));
  return command;
}

std::string DeviceLabelJson(const std::string& name, const std::string& platform) {
  std::string shown = ValidUtf8(name) ? CutUtf8(OneLine(name), 64) : std::string();
  if (Blank(shown)) shown = "Computer";
  Json label = Json::MakeObject();
  label.Set("name", shown);
  const bool plain = !platform.empty() && platform.size() <= 32 && std::all_of(platform.begin(), platform.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); });
  if (plain) label.Set("platform", platform);
  return CanonicalJson(label);
}

std::map<std::string, std::string> HubParents(const Json& tree) {
  std::map<std::string, std::string> out;
  const Json* state = tree.Get("state");
  const Json* nodes = state ? state->Get("nodes") : nullptr;
  if (!nodes || !nodes->is_array()) return out;
  for (const Json& n : nodes->items()) {
    const Json* id = n.Get("id");
    const Json* parent = n.Get("parent");
    if (id && id->is_string() && parent && parent->is_string()) out[id->as_string()] = parent->as_string();
  }
  return out;
}

std::map<std::string, HubNode> HubNodes(const Json& tree) {
  std::map<std::string, HubNode> out;
  const Json* state = tree.Get("state");
  const Json* nodes = state ? state->Get("nodes") : nullptr;
  if (!nodes || !nodes->is_array()) return out;
  for (const Json& n : nodes->items()) {
    const Json* id = n.Get("id");
    const Json* parent = n.Get("parent");
    const Json* pos = n.Get("pos");
    if (!id || !id->is_string() || !parent || !parent->is_string()) continue;
    HubNode node;
    if (const Json* type = n.Get("type"); type && type->is_string()) node.type = type->as_string();
    node.parent = parent->as_string();
    if (pos && pos->is_string()) node.pos = pos->as_string();
    if (const Json* meta = n.Get("meta"); meta && meta->is_object()) node.meta = CanonicalJson(*meta);
    if (const Json* content = n.Get("content"); content && content->is_object()) node.content = CanonicalJson(*content);
    if (const Json* capture = n.Get("capture"); capture && capture->is_object()) node.capture = CanonicalJson(*capture);
    if (const Json* held = n.Get("held"); held && held->is_object()) {
      if (const Json* device = held->Get("device"); device && device->is_string()) node.held_device = device->as_string();
      if (const Json* at = held->Get("at"); at && at->is_int()) node.held_at = at->as_int();
    }
    out[id->as_string()] = std::move(node);
  }
  return out;
}

std::map<std::string, size_t> OpenTabCaptureSizes(const std::map<std::string, HubNode>& hub, const std::string& device) {
  std::map<std::string, size_t> out;
  if (device.empty()) return out;
  for (const auto& [id, node] : hub) {
    if ((node.type != "tab" && node.type != "pin") || node.capture.empty()) continue;
    if (!node.held_device.empty() && node.held_device != device) continue;  // another device's row: the plan skips it (HELD_BY_OTHER), so its page is no part of this device's size
    out[id] = node.capture.size();
  }
  return out;
}

std::map<std::string, OpenTabSaved> OpenTabSavedRows(const Published& before, const std::map<std::string, HubNode>& hub, const std::string& device) {
  std::map<std::string, OpenTabSaved> out;
  if (device.empty()) return out;
  for (const auto& [id, tab] : before.tabs) out[id].record_content = tab.content;
  const std::map<std::string, size_t> pages = OpenTabCaptureSizes(hub, device);
  for (const auto& [id, node] : hub) {
    if ((node.type != "tab" && node.type != "pin") || (!node.held_device.empty() && node.held_device != device)) continue;  // (the rows the plan reads: not another device's, not another type)
    OpenTabSaved& row = out[id];
    row.hub_content = node.content;
    if (const auto page = pages.find(id); page != pages.end()) row.capture_bytes = page->second;
  }
  return out;
}

std::string HubDeviceLabel(const Json& tree, const std::string& device) {
  const Json* state = tree.Get("state");
  const Json* collections = state ? state->Get("collections") : nullptr;
  const Json* labels = collections && collections->is_object() ? collections->Get("devices") : nullptr;
  const Json* row = labels && labels->is_object() && !device.empty() ? labels->Get(device) : nullptr;
  const Json* value = row ? row->Get("value") : nullptr;
  return value && value->is_object() ? CanonicalJson(*value) : std::string();
}

std::vector<OtherSpaceTabs> OtherDevicesTabs(const Json& tree, const std::string& self_device) {
  std::vector<OtherSpaceTabs> out;
  const Json* state = tree.is_object() ? tree.Get("state") : nullptr;
  const Json* nodes = state ? state->Get("nodes") : nullptr;
  if (!nodes || !nodes->is_array()) return out;
  const auto text = [](const Json& object, const char* key) -> std::string {
    const Json* value = object.Get(key);
    return value && value->is_string() ? value->as_string() : std::string();
  };
  // Where each Space is (the Profile it is in), and how long each device has been silent: the newest `held.at` it has anywhere.
  std::map<std::string, std::string> profile_of_space;
  std::map<std::string, std::string> profile_ids;
  std::map<std::string, int64_t> newest;
  for (const Json& n : nodes->items()) {
    if (!n.is_object()) continue;
    const std::string id = text(n, "id"), type = text(n, "type"), parent = text(n, "parent");
    if (id.empty()) continue;
    if (type == "profile" && parent == "root") profile_ids[id] = id;
    if (type == "space") profile_of_space[id] = parent;
    const Json* held = n.Get("held");
    if (held && held->is_object()) {
      const std::string device = text(*held, "device");
      const Json* at = held->Get("at");
      if (!device.empty() && at && at->is_int()) newest[device] = std::max(newest[device], at->as_int());
    }
  }
  struct Row {
    std::string id, url, title, pos;
  };
  // space -> device -> rows
  std::map<std::string, std::map<std::string, std::vector<Row>>> rows;
  for (const Json& n : nodes->items()) {
    if (!n.is_object() || text(n, "type") != "tab") continue;
    const std::string parent = text(n, "parent");
    if (parent.compare(0, 6, "today:") != 0) continue;
    const Json* held = n.Get("held");
    if (!held || !held->is_object()) continue;
    const std::string device = text(*held, "device");
    if (device.empty() || device == self_device) continue;
    const std::string space = parent.substr(6);
    const auto in = profile_of_space.find(space);
    if (in == profile_of_space.end() || !profile_ids.count(in->second)) continue;  // a Space that is gone or in the Trash
    const Json* content = n.Get("content");
    if (!content || !content->is_object()) continue;
    Row row{text(n, "id"), text(*content, "url"), text(*content, "title"), text(n, "pos")};
    if (row.id.empty() || row.url.empty()) continue;
    rows[space][device].push_back(std::move(row));
  }
  // The label each device wrote for itself.
  std::map<std::string, std::pair<std::string, std::string>> labels;
  const Json* collections = state->Get("collections");
  const Json* devices = collections && collections->is_object() ? collections->Get("devices") : nullptr;
  if (devices && devices->is_object()) {
    for (const auto& member : devices->members()) {
      const Json* value = member.second.is_object() ? member.second.Get("value") : nullptr;
      if (!value || !value->is_object()) continue;
      labels[member.first] = {text(*value, "name"), text(*value, "platform")};
    }
  }
  for (auto& [space, by_device] : rows) {
    OtherSpaceTabs one;
    one.space = space;
    one.profile = profile_of_space[space];
    for (auto& [device, list] : by_device) {  // std::map: by device id
      std::sort(list.begin(), list.end(), [](const Row& a, const Row& b) { return a.pos != b.pos ? a.pos < b.pos : a.id < b.id; });
      OtherDevice d;
      d.device = device;
      if (const auto label = labels.find(device); label != labels.end()) {
        d.name = label->second.first;
        d.platform = label->second.second;
      }
      if (const auto at = newest.find(device); at != newest.end()) d.newest_at = at->second;
      for (Row& row : list) d.tabs.push_back({std::move(row.id), std::move(row.url), std::move(row.title)});
      one.devices.push_back(std::move(d));
    }
    out.push_back(std::move(one));
  }
  return out;
}

namespace {
bool SameEntry(const Published::Entry& a, const Published::Entry& b) {
  return a.type == b.type && a.parent == b.parent && a.pos == b.pos && a.meta == b.meta && a.content == b.content && a.gone_at == b.gone_at && a.seen_meta == b.seen_meta &&
         a.seen_content == b.seen_content && a.adopt == b.adopt && a.owner == b.owner && a.mark == b.mark && a.mark_done == b.mark_done && a.made_with == b.made_with && a.deleted_profile == b.deleted_profile && a.unsent == b.unsent && a.name_synced == b.name_synced && a.linked_name == b.linked_name && a.trashed_ms == b.trashed_ms &&
         a.trashed_seq == b.trashed_seq && a.observed_ms == b.observed_ms && a.ready_ms == b.ready_ms && a.purged_seq == b.purged_seq;
}
// An owed apply round for a Profile that is gone is let go of: there is nothing to bring into it. Only evidence says so, never a gap in the record (a record replaced after damage has no
// entry for the Profiles that stay: a missing entry is no proof):
//  - the Hub's own tree (`hub_parents`, when it could be read) does not have the Profile; or
//  - (only a send, which has `browser`, the snapshot it sends) the Hub's tree has it in the Trash and the browser's snapshot does not list it: both sides say it is gone. That is a
//    Profile the browser dropped with no mark (GoneProfiles: covered, with nothing in it), which the Hub keeps in its Trash for ever. One the snapshot lists is never let go of this way,
//    nor one the record marks as deleted (UnmarkDeletedProfile may call the deletion off), nor one the Hub has live.
// A Profile that is purged is let go of by ForgetPurged. The hourly look has no snapshot, so it cannot tell the second case: the next send does.
void LetGoOfOwed(Published* record, const std::map<std::string, std::string>* hub_parents, const PublishSnapshot* browser = nullptr) {
  if (!hub_parents) return;
  std::set<std::string> listed;
  if (browser) for (const PublishNode& n : browser->nodes) listed.insert(n.id);
  for (auto it = record->owed.begin(); it != record->owed.end();) {
    bool gone = false;
    if (*it != "*") {
      const auto at = hub_parents->find(*it);
      const auto known = record->entries.find(*it);
      const bool marked = known != record->entries.end() && known->second.deleted_profile;
      gone = at == hub_parents->end() || (browser && at->second == "trash" && !marked && !listed.count(*it));
    }
    it = gone ? record->owed.erase(it) : std::next(it);
  }
}
// Whether the browser is owed an apply round: some Profile is owed one, and it is not marked as deleted (the apply side looks at no such Profile; its owed entry waits for the deletion
// to be called off, or for the purge).
bool OwesARound(const Published& record) {
  for (const std::string& id : record.owed) {
    const auto known = record.entries.find(id);
    if (known == record.entries.end() || !known->second.deleted_profile) return true;  // ("*" has no entry: it is always owed)
  }
  return false;
}
// Whether the entry `id` is `profile`'s. One the browser dropped is the Profile's it was dropped from, wherever its places lead now: its folder may have gone to another Profile since
// ("Move its Spaces" keeps the ids). Any other by its places, else (they lead nowhere: apply.h can leave an entry pointing into the Trash) by the Profile it was last in. `unknown`:
// neither says.
bool UnderProfile(const Published& record, const std::string& id, const std::string& profile, bool* unknown = nullptr) {
  if (const auto e = record.entries.find(id); e != record.entries.end() && e->second.gone_at && !e->second.owner.empty()) return e->second.owner == profile;
  std::string at = id;
  for (size_t step = 0; step <= record.entries.size(); ++step) {
    if (at == profile) return true;
    const auto e = record.entries.find(at);
    if (e == record.entries.end()) break;
    if (e->second.type == "profile") return false;
    at = OwnerOf(e->second.parent);
  }
  const auto own = record.entries.find(id);
  if (own == record.entries.end() || own->second.owner.empty()) {
    if (unknown) *unknown = true;
    return false;
  }
  return own->second.owner == profile;
}
// A deleted Profile's entries keep nothing a person could read: the id, the type, the place and when it was dropped stay. A dropped entry whose places lead nowhere may have been its
// too, and loses its text the same way. `spare`: nodes the browser still has elsewhere. `dropped_only`: only what the browser has dropped.
void EraseProfile(Published* record, const std::string& profile, const std::set<std::string>& spare, bool dropped_only) {
  for (auto& [id, e] : record->entries) {
    if (spare.count(id) || (dropped_only && !e.gone_at)) continue;
    bool unknown = false;
    if (!UnderProfile(*record, id, profile, &unknown) && !(unknown && e.gone_at)) continue;
    e.meta.clear();
    e.content.clear();
    e.seen_meta.clear();
    e.seen_content.clear();
    e.adopt = 0;
  }
}
// A Profile the publisher has dropped keeps no text in the record, however it came to be gone (should it come back, the browser's own text is sent again).
void EraseDroppedProfiles(Published* record) {
  std::vector<std::string> dropped;
  for (const auto& [id, e] : record->entries) {
    if (e.type == "profile" && e.gone_at) dropped.push_back(id);
  }
  for (const std::string& id : dropped) EraseProfile(record, id, {}, /*dropped_only=*/true);
}
// In the Trash, or under something that is.
bool HiddenIn(const std::map<std::string, HubNode>& hub, const std::string& id) {
  std::string at = id;
  for (size_t step = 0; step <= hub.size(); ++step) {
    const auto node = hub.find(at);
    if (node == hub.end()) return false;
    if (node->second.parent == "trash") return true;
    at = StripFav(node->second.parent);
  }
  return false;
}
// Whether somebody has changed a thing on the Hub since this computer told it, so that the person's work there would go with it when it is trashed because it was moved here. A pin: its address, its snooze, its place. Not its
// title: a page gives itself another one at any time (an inbox's count), every computer that shows it sends that, and the Hub's text cannot say whether it is a name somebody gave. Its place is the one a browser can
// show: a split view that only the Hub has is no place, what holds the split is; and when what held it is gone, nobody need have put it into `brought_out` (where RescueOrphans takes what was in it). A folder: its name and looks; where it is says nothing about the pages in it, which are looked at one by one.
// A Space: only that it is in another Profile by now. There is one Space after a move, and a name or color that it got meanwhile does not make two of it.
bool ChangedElsewhere(const Published::Entry& told, const HubNode& there, const std::map<std::string, HubNode>& hub, const std::string& brought_out) {
  if (told.type == "space") return there.parent != told.parent;
  if (told.type != "pin") return there.meta != told.meta;
  std::string parent = there.parent;
  for (auto up = hub.find(parent); up != hub.end() && up->second.type == "split"; up = hub.find(parent)) parent = up->second.parent;
  const auto without_title = [](const std::string& content) {
    Json out = Json::MakeObject();
    const Json all = ObjectOf(content);
    for (const auto& [key, value] : all.members()) if (key != "title") out.Set(key, value);
    return CanonicalJson(out);
  };
  const auto held = hub.find(StripFav(told.parent));
  const bool gone = held == hub.end() || HiddenIn(hub, held->first);
  return (parent != told.parent && !(gone && parent == brought_out)) || without_title(there.content) != without_title(told.content);
}
}  // namespace

namespace {
// What the Hub shows of this device's open tabs against what the plan meant (SPEC 6.10): each row the plan made or changed must be there, where and as it was put and held; a row it
// closed must be gone; and the rows it forgot must all be gone. What the Hub did not take is put back as the record had it, so that the next plan tries again.
void ConfirmOpenTabs(const PublishPlan& plan, const Published& before, const std::map<std::string, HubNode>& hub, const std::string* hub_label, Published* result) {
  // A row is this device's when the Hub's holder is exactly the device the plan was made for (a plan with no verified device confirms nothing).
  auto mine = [&plan](const HubNode& n) { return n.type == "tab" && !plan.device.empty() && n.held_device == plan.device; };
  for (const auto& [id, t] : plan.after.tabs) {
    const auto old = before.tabs.find(id);
    if (old != before.tabs.end() && old->second.parent == t.parent && old->second.pos == t.pos && old->second.content == t.content) continue;  // not this plan's doing
    const auto at = hub.find(id);
    if (at != hub.end() && mine(at->second) && at->second.parent == t.parent && at->second.pos == t.pos && at->second.content == t.content) continue;
    if (old != before.tabs.end()) result->tabs[id] = old->second; else result->tabs.erase(id);
  }
  for (const std::string& id : plan.closed) {
    const auto old = before.tabs.find(id);
    const auto at = hub.find(id);
    if (old != before.tabs.end() && at != hub.end() && mine(at->second)) result->tabs[id] = old->second;  // still there: tried again
  }
  // A pin that was moved to be an open tab of this device and that the Hub still has as a pin: the record keeps it as the browser's pin, or the next plan would find no pin of its own under
  // that id and give up on it (ID_TAKEN).
  for (const std::string& id : plan.opened) {
    const auto at = hub.find(id);
    const auto old = before.entries.find(id);
    if (old != before.entries.end() && (at == hub.end() || !mine(at->second))) result->entries[id] = old->second;
  }
  // The label (SPEC 6.10): what the Hub shows under devices/<this device> is what counts, not that a put was sent.
  if (hub_label && plan.forgot.empty() && !plan.after.label.empty() && *hub_label != plan.after.label) result->label = before.label;
  if (!plan.forgot.empty()) {
    bool left = hub_label && !hub_label->empty();  // the label was not deleted
    for (const auto& [id, node] : hub) {
      if (node.held_device == plan.forgot) left = true;
    }
    if (left) {
      result->tabs = before.tabs;
      result->label = before.label;
      result->shared = before.shared;
    }
  }
}
}  // namespace

Published Confirm(const PublishPlan& plan, const Published& before, const std::map<std::string, HubNode>& hub, const std::string* hub_label) {
  if (hub.empty() && (!plan.after.entries.empty() || !plan.after.tabs.empty() || !before.tabs.empty() || before.shared)) return before;
  Published result = plan.after;
  ConfirmOpenTabs(plan, before, hub, hub_label, &result);
  for (const auto& [id, e] : plan.after.entries) {
    const auto old = before.entries.find(id);
    if (old != before.entries.end() && SameEntry(old->second, e)) continue;  // not this plan's doing
    const auto at = hub.find(id);
    const auto sent = plan.sent_content.find(id);
    const std::string& content = sent != plan.sent_content.end() ? sent->second : e.content;  // what the Hub is to show of it
    const auto sent_meta = plan.sent_meta.find(id);
    const std::string& meta = sent_meta != plan.sent_meta.end() ? sent_meta->second : e.meta;
    if (e.gone_at) {
      if (at != hub.end() && !HiddenIn(hub, id)) {  // still live (a node the Hub no longer has needs nothing)
        if (old != before.entries.end()) result.entries[id] = old->second; else result.entries.erase(id);
      }
      continue;
    }
    if (old == before.entries.end()) {  // a node the plan made: all of it was written
      if (at == hub.end() || at->second.parent != e.parent || at->second.pos != e.pos || (!meta.empty() && at->second.meta != meta) || (!content.empty() && at->second.content != content)) result.entries.erase(id);
      continue;
    }
    // A node the Hub had: each group is put back as it was if the Hub does not show what the plan gave it. A group the plan did not write is the same as it was, so putting it back
    // changes nothing: a place a phone has since changed does not hold up the confirmation of a retitle.
    const Published::Entry& o = old->second;
    Published::Entry fixed = e;
    if (at == hub.end() || at->second.parent != e.parent || at->second.pos != e.pos) {
      fixed.parent = o.parent;
      fixed.pos = o.pos;
      fixed.unsent = o.unsent;  // a create the Hub did not take leaves the Profile as unknown to it as it was
    }
    // A Profile the browser has that the Hub shows live is back, wherever it stands among the Profiles (a phone may order them otherwise): only its place is as it was.
    const bool profile_back = e.type == "profile" && at != hub.end() && at->second.parent == e.parent;
    if (!profile_back && (at == hub.end() || at->second.parent != e.parent || at->second.pos != e.pos)) {
      fixed.gone_at = o.gone_at;
      fixed.owner = o.owner;
      fixed.deleted_profile = o.deleted_profile;  // a Profile that did not come back out of the Trash is still the deleted one it was
      fixed.trashed_ms = o.trashed_ms;
      fixed.trashed_seq = o.trashed_seq;
      fixed.observed_ms = o.observed_ms;
      fixed.ready_ms = o.ready_ms;
      fixed.purged_seq = o.purged_seq;
    }
    if (!meta.empty() && (at == hub.end() || at->second.meta != meta)) {
      fixed.meta = o.meta;
      fixed.seen_meta = o.seen_meta;
      fixed.adopt = (fixed.adopt & ~1) | (o.adopt & 1);
    }
    if (!content.empty() && (at == hub.end() || at->second.content != content)) {
      fixed.content = o.content;
      fixed.seen_content = o.seen_content;
      fixed.named = o.named;
      fixed.adopt = (fixed.adopt & ~2) | (o.adopt & 2);
    }
    result.entries[id] = std::move(fixed);
  }
  // What was trashed again so that a node coming back would not bring it back: if it is not hidden, it is live as far as the record goes, and the next plan trashes it as any dropped node.
  for (const std::string& id : plan.cleaned) {
    const auto at = hub.find(id);
    const auto entry = result.entries.find(id);
    if (at != hub.end() && entry != result.entries.end() && !HiddenIn(hub, id)) entry->second.gone_at = 0;
  }
  EraseDroppedProfiles(&result);  // an entry put back as it was must not bring a deleted Profile's text back with it
  result.generation = before.generation;  // as far as the newest drop that is still in the record
  for (const auto& [id, e] : result.entries) result.generation = std::max(result.generation, e.gone_at);
  {  // Only so many are remembered: the oldest dropped is forgotten first (it can no longer be moved out of the Trash if it comes back).
    std::vector<std::pair<uint64_t, std::string>> gone;
    for (const auto& [id, e] : result.entries) if (e.gone_at && !e.deleted_profile) gone.push_back({e.gone_at, id});  // a deleted Profile is remembered until it is purged
    if (gone.size() > kMaxGoneKept) {
      std::sort(gone.begin(), gone.end());
      for (size_t i = 0; i < gone.size() - kMaxGoneKept; ++i) result.entries.erase(gone[i].second);
    }
  }
  return result;
}

namespace {
// One group of a node the Hub has, settled against what the browser has now (`browser`, canonical JSON): what the record keeps (`*kept`, and `*kept_seen`, the browser's form when
// that differs) and whether that is to be sent. `recorded` is what the Hub was given, `seen` the browser's form of it ("" when the same), `adopt` that the browser has just taken it.
bool SettleGroup(const std::string& browser, const std::string& recorded, const std::string& seen, bool adopt, std::string* kept, std::string* kept_seen) {
  *kept = recorded;
  *kept_seen = std::string();
  if (browser.empty()) return false;  // a type that has no such group
  if (adopt) {  // the first look after taking it: whatever the browser made of it is its form
    if (browser != recorded) *kept_seen = browser;
    return false;
  }
  const std::string& base = seen.empty() ? recorded : seen;
  if (browser == base) {
    *kept_seen = seen;
    return false;
  }
  if (recorded.empty() || base == recorded) {  // nothing kept besides what the browser has: its group as it is
    *kept = browser;
    return *kept != recorded;
  }
  // The fields the browser changed from its form, over what the Hub has: the rest (what the browser cannot hold) stays as the Hub has it.
  const Json now = ParseJson(browser), was = ParseJson(base), hub = ParseJson(recorded);
  std::map<std::string, Json> merged;
  for (const auto& [key, value] : hub.members()) merged[key] = value;
  std::set<std::string> keys;
  for (const auto& [key, value] : now.members()) keys.insert(key);
  for (const auto& [key, value] : was.members()) keys.insert(key);
  for (const std::string& key : keys) {
    const Json* a = now.Get(key);
    const Json* b = was.Get(key);
    const bool changed = !a || !b || CanonicalJson(*a) != CanonicalJson(*b);
    if (!changed) continue;
    if (a) merged[key] = *a; else merged.erase(key);
  }
  Json out = Json::MakeObject();
  for (const auto& [key, value] : merged) out.Set(key, value);
  *kept = CanonicalJson(out);
  if (browser != *kept) *kept_seen = browser;
  return *kept != recorded;
}

struct SettledContent {
  std::string kept, kept_seen;  // for the record, as SettleGroup gives them
  std::string sent;             // what the Hub is to be given, when `send`
  bool send = false;
};
// A pin's content. What the record keeps is settled as any group is (SettleGroup). What is sent is another matter, because the content is replaced whole and holds two things that the
// person changes apart, the page (address, title, icon) and the snooze (SPEC 6.1): whichever of the two the browser did not change goes as the Hub has it now (`hub`, "" when that is
// not known: the record's), so that a rename on the computer does not wake what a phone snoozed, nor a snooze on the computer undo a phone's rename. `browser` is the browser's content,
// `snooze_known` whether the browser said anything about the snooze. `favorite`: the pin is a Favorite on the Hub once this plan's moves are made, which never snoozes. `crossed`:
// this plan takes it into or out of Favorites: a snooze the browser did not set itself is taken off (SPEC 6.1: the client that makes a pin a Favorite sends its content without it;
// and one left on a Favorite meant nothing, so it does not put the pin to sleep on the way out).
SettledContent SettleContent(std::string browser, bool snooze_known, const Published::Entry& e, const std::string& hub, bool favorite, bool crossed) {
  SettledContent out;
  const bool adopt = (e.adopt & 2) != 0;
  const std::string base = e.seen_content.empty() ? e.content : e.seen_content;  // the browser's own form of what it last told
  if (!snooze_known) browser = WithSnooze(browser, SnoozeIn(base));  // nothing said: not a change
  out.send = SettleGroup(browser, e.content, e.seen_content, adopt, &out.kept, &out.kept_seen);
  const std::string there = hub.empty() ? e.content : hub;
  const bool strip = crossed && !(snooze_known && SnoozeIn(browser) > 0) && (SnoozeIn(there) > 0 || SnoozeIn(e.content) > 0);
  if (strip) out.send = true;
  if (!out.send) return out;
  const bool page_changed = !adopt && (base.empty() || WithSnooze(browser, 0) != WithSnooze(base, 0));
  const bool snooze_changed = !adopt && (base.empty() ? SnoozeIn(browser) > 0 : SnoozeIn(browser) != SnoozeIn(base));
  out.sent = there.empty() ? out.kept : there;
  if (page_changed) out.sent = WithSnooze(out.kept, SnoozeIn(out.sent));
  if (snooze_changed) out.sent = WithSnooze(out.sent, SnoozeIn(out.kept));
  if (favorite || strip) {
    out.sent = WithSnooze(out.sent, 0);
    out.kept = WithSnooze(out.kept, 0);
    out.kept_seen = browser == out.kept ? std::string() : browser;
  }
  return out;
}

// Whether something of a thing that waits for a window (WaitsForAWindow) looks changed here: what Settings tells the person. In the browser's own form of what was last told (`told`); with no entry, against
// what the Hub shows (`there`). `key` and `pos`: where the browser has it; `displaced`: that says nothing (PublishSnapshot::displaced).
bool ChangedHere(const Item& item, const Published::Entry* told, const HubNode* there, const std::string& key, const std::string& pos, bool displaced) {
  if (!there) return true;  // the record knows it and the Hub does not
  Published::Entry base;
  if (told && !told->gone_at) {
    base = *told;
  } else {
    base.parent = there->parent;
    base.pos = pos;
    base.meta = there->meta;
    base.content = there->content;
  }
  std::string kept, kept_seen;
  if (SettleGroup(item.meta, base.meta, base.seen_meta, base.adopt & 1, &kept, &kept_seen)) return true;
  if (item.node.type == "profile") return false;
  return (!displaced && (base.parent != key || base.pos != pos)) || (!item.content.empty() && SettleContent(item.content, item.node.snooze.has_value(), base, there->content, IsFavParent(key), false).send);
}

// ---- This device's open tabs (SPEC 6.10, docs/device-open-tabs.md) ----

// "today:<space>" -> the Space's id.
bool TodayParent(const std::string& parent, std::string* space) {
  if (parent.compare(0, 6, "today:") != 0) return false;
  *space = parent.substr(6);
  return ValidId(*space);
}

// What of the address a tab's row keeps, cut as a pin's is. Returns the reason the tab cannot be published, or "".
std::string CleanOpenTab(PublishNode* n, std::string* space) {
  if (!ValidId(n->id)) return "BAD_ID";
  if (!TodayParent(n->parent, space)) return "BAD_PARENT";
  if (!ValidUtf8(n->title) || !ValidUtf8(n->icon) || !ValidUtf8(n->url)) return "BAD_TEXT";
  if (n->icon.size() > kMaxIcon || !NoControls(n->icon)) n->icon.clear();
  if (n->url.size() > kMaxUrl || !NoControls(n->url) || !IsWebUrl(n->url)) return "BAD_URL";
  n->url = WithoutCredentials(n->url);
  if (!IsWebUrl(n->url)) return "BAD_URL";  // nothing was left of it
  n->title = CutUtf8(OneLine(n->title), kMaxTitle);
  n->name.clear();
  n->theme.clear();
  n->snooze.reset();
  return std::string();
}

// The title the Hub was last given for this tab while it is still the same address ("" when unknown).
std::string KnownTabTitle(const std::string& content, const std::string& url) {
  if (content.empty()) return std::string();
  const Json object = ObjectOf(content);
  const Json* was = object.Get("url");
  const Json* title = object.Get("title");
  if (!was || !was->is_string() || was->as_string() != url || !title || !title->is_string()) return std::string();
  // A blank saved title (spaces only) is no title that was known: the next step of the fallback takes its place (record, then the Hub, then the address).
  return Blank(title->as_string()) ? std::string() : title->as_string();
}

// Where each of `n` rows of one list goes, as the main walk does for pins: a row already in the list keeps its position when it can (the longest run still in order stays put), the rest
// are put between their kept neighbours. `old_pos[k]` is the position the Hub has row k at in this list ("" for a row that is not in it yet). Positions come from this device's own rows
// only (SPEC 5), so another device's rows in the same Today never matter. `moved[k]` says the row needs a move. When there is no room between two neighbours, every row gets a new one.
std::vector<std::string> PlaceOwnRows(const std::vector<std::string>& ids, const std::vector<std::string>& old_pos, const std::string& pos_suffix, std::vector<bool>* moved) {
  const size_t n = ids.size();
  std::vector<size_t> candidates;
  for (size_t k = 0; k < n; ++k) if (!old_pos[k].empty()) candidates.push_back(k);
  auto order_key = [&](size_t k) { return std::make_pair(old_pos[k], ids[k]); };
  std::vector<bool> kept(n, false);
  {
    std::vector<size_t> tails;
    std::vector<long> prev(candidates.size(), -1);
    for (size_t c = 0; c < candidates.size(); ++c) {
      size_t lo = 0, hi = tails.size();
      while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (order_key(candidates[tails[mid]]) < order_key(candidates[c])) lo = mid + 1; else hi = mid;
      }
      if (lo > 0) prev[c] = static_cast<long>(tails[lo - 1]);
      if (lo == tails.size()) tails.push_back(c); else tails[lo] = c;
    }
    for (long c = tails.empty() ? -1 : static_cast<long>(tails.back()); c >= 0; c = prev[static_cast<size_t>(c)]) kept[candidates[static_cast<size_t>(c)]] = true;
  }
  std::vector<std::string> pos(n);
  bool respread = false;
  {
    std::vector<const std::string*> next_kept(n + 1, nullptr);
    for (size_t k = n; k-- > 0;) next_kept[k] = kept[k] ? &old_pos[k] : next_kept[k + 1];
    for (size_t k = 0; k < n && !respread; ++k) {
      if (kept[k]) {
        pos[k] = old_pos[k];
        continue;
      }
      try {
        pos[k] = PosBetween(k > 0 ? &pos[k - 1] : nullptr, next_kept[k + 1], pos_suffix);
      } catch (const ProtocolError& e) {
        if (e.code() != "POS_EXHAUSTED") throw;
        respread = true;
      }
    }
  }
  if (respread) {
    pos = Spread(n);
    std::fill(kept.begin(), kept.end(), false);
  }
  moved->assign(n, false);
  for (size_t k = 0; k < n; ++k) (*moved)[k] = !kept[k] || pos[k] != old_pos[k];
  return pos;
}

struct OpenTab {
  std::string id, parent, space, owner, url, title, icon, content;
  int64_t viewed = 0;
  size_t order = 0;
  size_t capture_bytes = 0;  // the canonical length of the saved page the Hub shows on the row (0 for a row it has none of, and for a new one): the reducer counts it in the row's size
};

// A tab as a send would publish it, from the snapshot's tab `n` (cleaned) and what is saved for its id (`saved`: the record's and the Hub's content, and the saved page on the Hub's row). This is
// the one rule for what a row is and so for its size (the title, which a blank one takes from what was saved for the same address and else from the address; the saved page): the plan (PlanOpenTabs)
// and the look's choice of tabs (CleanedOpenTabs) both build their rows here, so that they can never count a row differently. The caller sets `space`, `owner` and `order`.
OpenTab MakeOpenTab(const PublishNode& n, const std::map<std::string, OpenTabSaved>& saved) {
  OpenTab tab;
  tab.id = n.id;
  tab.parent = n.parent;
  tab.url = n.url;
  tab.icon = n.icon;
  tab.title = n.title;
  const auto at = saved.find(n.id);
  const OpenTabSaved* known = at != saved.end() ? &at->second : nullptr;
  if (Blank(tab.title)) {
    // A tab with no title is one whose title is not known: it keeps the one the Hub was last given for the same address, and is called by its address when there is none. A blank title (spaces only) is
    // cleared first, so that it falls back like an empty one does and is never published as it was.
    tab.title.clear();
    if (known) tab.title = KnownTabTitle(known->record_content, tab.url);
    if (tab.title.empty() && known) tab.title = KnownTabTitle(known->hub_content, tab.url);
    if (tab.title.empty()) tab.title = CutUtf8(tab.url, kMaxTitle);
  }
  Json content = Json::MakeObject();
  content.Set("url", tab.url);
  content.Set("title", tab.title);
  if (!tab.icon.empty()) content.Set("icon", tab.icon);
  tab.content = CanonicalJson(content);
  tab.viewed = n.viewed_ms;
  if (known) tab.capture_bytes = known->capture_bytes;
  return tab;
}

Json CloseOp(const std::string& id) {
  Json op = Json::MakeObject();
  op.Set("op", "tab.close");
  op.Set("id", id);
  return op;
}


// The tabs (indexes into `wanted`) that stay within the limits of one device's open tabs (SPEC 6.10): at most kOpenTabsPerSpace in a Space, kOpenTabsPerDevice in all and
// kOpenTabBytesPerDevice of node sizes, the most recently used first (a tab that was never in front has 0). `device_bytes`: the length of the device's id, which is part of every row's size.
std::vector<size_t> WithinOpenTabLimits(const std::vector<OpenTab>& wanted, size_t device_bytes) {
  std::vector<size_t> by_use(wanted.size());
  for (size_t i = 0; i < by_use.size(); ++i) by_use[i] = i;
  std::stable_sort(by_use.begin(), by_use.end(), [&](size_t a, size_t b) { return wanted[a].viewed > wanted[b].viewed; });
  std::map<std::string, size_t> per_space;
  size_t total = 0;
  int64_t bytes = 0;
  std::vector<size_t> kept;
  for (size_t i : by_use) {
    const OpenTab& t = wanted[i];
    // A node's size as the reducer counts it (SPEC 6.8), the held group (device and time) with room to spare.
    // The saved page of a row the Hub already shows (a new row has none) is part of its size too.
    const int64_t size = static_cast<int64_t>(t.id.size() + t.parent.size() + 3 + 8 + t.content.size() + t.capture_bytes) + 64 + 40 + static_cast<int64_t>(device_bytes);
    if (per_space[t.parent] >= kOpenTabsPerSpace || total >= kOpenTabsPerDevice || bytes + size > static_cast<int64_t>(kOpenTabBytesPerDevice)) continue;
    ++per_space[t.parent];
    ++total;
    bytes += size;
    kept.push_back(i);
  }
  std::sort(kept.begin(), kept.end());
  return kept;
}

// The tabs of `now` that a send would publish, as PlanOpenTabs works them out from the snapshot alone: cleaned (an address that cannot be shared, a bad id, a second of one id and a tab in no
// Space are out) and cut to the limits.
std::vector<OpenTab> CleanedOpenTabs(const PublishSnapshot& now, const std::set<std::string>& live_spaces, const std::map<std::string, OpenTabSaved>& saved) {
  std::vector<OpenTab> out;
  std::set<std::string> seen;
  size_t order = 0;
  for (const PublishNode& given : now.nodes) {
    if (given.type != "tab") continue;
    PublishNode n = given;
    std::string space;
    std::string reason = CleanOpenTab(&n, &space);
    if (reason.empty() && !seen.insert(n.id).second) reason = "DUPLICATE_ID";
    if (reason.empty() && !live_spaces.count(space)) reason = "BAD_PARENT";
    ++order;
    if (!reason.empty()) continue;
    OpenTab tab = MakeOpenTab(n, saved);
    tab.space = space;
    tab.order = order;
    out.push_back(std::move(tab));
  }
  return out;
}

// The plan for this device's open tabs and its label: appends its ops (closes first) to `ops`, and settles `after->tabs`, `label` and `shared`. `plan->opened` gets the pins that become open
// tabs (a move, same id: Cmd+D), which the main plan must not trash. `pin_ids`: the pins the snapshot has (a tab that became one is not closed here: `release` holds the ops that move it to
// its place among the pins, which the walk of the pins worked out). Returns whether anything was added to `ops`.
bool PlanOpenTabs(const PublishSnapshot& now, const Published& before, const std::string& pos_suffix, const std::map<std::string, HubNode>* hub, const std::vector<PublishNode>& given,
                  const std::set<std::string>& pin_ids, const std::map<std::string, std::vector<Json>>& release, const std::string* hub_label, Published* after, PublishPlan* plan,
                  std::vector<Json>* ops) {
  const size_t first_op = ops->size();
  const std::string& self = now.device;
  // Without a verified device id of this computer nothing here can be told from another device's: no op names an open tab, no label is written, and the record is left as it was.
  if (self.empty()) {
    after->tabs = before.tabs;
    after->label = before.label;
    after->shared = before.shared;
    return false;
  }
  // The open tabs the person pinned (Cmd+D): the move that makes each a pin, worked out by the walk of the pins (where it goes among them), sent here with the rest of this device's rows. First,
  // so that a sharing switch turned off in the same plan forgets only what is still held.
  for (const auto& [id, list] : release) {
    for (const Json& op : list) ops->push_back(op);
  }
  auto hub_at = [&](const std::string& id) -> const HubNode* {
    if (!hub) return nullptr;
    const auto at = hub->find(id);
    return at != hub->end() ? &at->second : nullptr;
  };
  auto covered = [&](const std::string& profile) { return now.covered.empty() || now.covered.count(profile) > 0; };
  // (For the open tabs only: a Profile whose last window was closed has none open.)
  auto tabs_covered = [&](const std::string& profile) { return (covered(profile) && now.windowless.count(profile) == 0) || now.no_open_tabs.count(profile) > 0; };
  // The Space `space` as this plan has it: its Profile when it is a live Space of the snapshot.
  auto space_owner = [&](const std::string& space) -> std::string {
    const auto in_plan = after->entries.find(space);
    if (in_plan == after->entries.end() || in_plan->second.type != "space" || in_plan->second.gone_at) return std::string();
    return in_plan->second.owner;
  };

  if (!now.open_tabs) {
    // The person turned sharing off: what this device left on the Hub goes, once. What the Hub shows decides (a row of this device's, or its label), not only what the record says: a send
    // that reached the Hub before its record was saved leaves the record knowing nothing of its rows.
    bool on_hub = hub_label && !hub_label->empty();
    if (hub) {
      for (const auto& [id, h] : *hub) {
        if (h.type == "tab" && h.held_device == self) {
          on_hub = true;
          break;
        }
      }
    }
    if (before.shared || !before.tabs.empty() || !before.label.empty() || on_hub) {
      const Json forget = ForgetDeviceCommand(self, 0);
      for (const Json& op : forget.Get("ops")->items()) ops->push_back(op);
      after->tabs.clear();
      after->label.clear();
      after->shared = false;
      plan->forgot = self;
    }
    return ops->size() > first_op;
  }

  // 1. The tabs the snapshot has, cleaned, one of each id, each in a live Space of this plan. A row is made by MakeOpenTab, the rule the look's choice of tabs (PublishedOpenTabIds) builds its
  // rows by too, from the same saved titles and pages (OpenTabSavedRows), so that a look and a send pick the same tabs.
  const std::map<std::string, OpenTabSaved> saved = OpenTabSavedRows(before, hub ? *hub : std::map<std::string, HubNode>(), self);
  std::vector<OpenTab> wanted;
  std::set<std::string> seen;
  for (size_t i = 0; i < given.size(); ++i) {
    PublishNode n = given[i];
    std::string space;
    std::string reason = CleanOpenTab(&n, &space);
    if (reason.empty() && !seen.insert(n.id).second) reason = "DUPLICATE_ID";
    std::string owner;
    if (reason.empty()) {
      owner = space_owner(space);
      // (Nor one in a Space that is in the Trash, deleted elsewhere and still here: no row can be put there, and one that is refused would hold back all that is sent with it.)
      if (owner.empty() || (hub && HiddenIn(*hub, space))) reason = "BAD_PARENT";
    }
    const HubNode* there = reason.empty() ? hub_at(n.id) : nullptr;
    if (reason.empty() && there) {
      const bool mine = before.tabs.count(n.id) > 0;
      const bool was_pin = before.entries.count(n.id) > 0 && !before.entries.at(n.id).gone_at && before.entries.at(n.id).type == "pin";
      const bool held_by_other = !there->held_device.empty() && there->held_device != self;
      if (held_by_other) {
        reason = "HELD_BY_OTHER";  // another computer's open tab has this id (a pin that computer unpinned): the apply side gives this one its own (apply.h kUnpin)
      } else if (there->held_device.empty() && !mine && !was_pin) {
        reason = "ID_TAKEN";  // a page the Hub has under this id that this device never published
      } else if (there->type != "tab" && there->type != "pin") {
        reason = "ID_TAKEN";
      }
    }
    if (!reason.empty()) {
      plan->skipped.push_back({n.id, reason});
      continue;
    }
    OpenTab tab = MakeOpenTab(n, saved);
    tab.space = space;
    tab.owner = owner;
    tab.order = i;
    wanted.push_back(std::move(tab));
  }

  // 2. The limits (SPEC 6.10): at most 200 in a Space, 500 in all and 256 KiB of node sizes; the most recently used are kept, the rest are as good as closed.
  {
    std::vector<size_t> keep_at = WithinOpenTabLimits(wanted, self.size());
    std::set<size_t> kept(keep_at.begin(), keep_at.end());
    if (kept.size() != wanted.size()) {
      std::vector<OpenTab> keep;
      for (size_t i = 0; i < wanted.size(); ++i) {
        if (!kept.count(i)) plan->skipped.push_back({wanted[i].id, "OPEN_TABS_FULL"});
        else keep.push_back(std::move(wanted[i]));
      }
      wanted = std::move(keep);
    }
  }
  std::map<std::string, size_t> want_at;
  for (size_t i = 0; i < wanted.size(); ++i) want_at[wanted[i].id] = i;

  // 3. The rows this device has on the Hub: the record's, kept only while the Hub still shows them as its own, and any the Hub shows as its own that the record lost (a record lost whole).
  std::map<std::string, Published::Tab> known;
  std::set<std::string> from_record;
  for (const auto& [id, t] : before.tabs) {
    const HubNode* there = hub_at(id);
    if (hub && !hub->empty() && (!there || there->type != "tab" || there->held_device != self)) continue;  // gone from the Hub, or no longer this device's
    known[id] = t;
    from_record.insert(id);
  }
  if (hub) {
    for (const auto& [id, h] : *hub) {
      if (h.type != "tab" || h.held_device != self || known.count(id) || pin_ids.count(id)) continue;
      std::string space;
      if (!TodayParent(h.parent, &space)) continue;
      const auto sp = hub->find(space);
      if (sp == hub->end() || sp->second.type != "space") continue;
      Published::Tab t;
      t.parent = h.parent;
      t.pos = h.pos;
      t.content = h.content;
      t.owner = sp->second.parent;
      known[id] = std::move(t);
    }
  }

  // 4. A row this device has that the browser no longer has open: closed (tab.close; no tombstone). A Profile the snapshot does not speak for keeps its rows. A tab that became a pin is
  // not closed: the main plan moves it (the same node, no longer held).
  std::set<std::string> closing;
  for (const auto& [id, t] : known) {
    if (want_at.count(id)) continue;
    if (pin_ids.count(id)) continue;  // (its row goes with the move to the pin's place)
    if (!tabs_covered(t.owner)) {
      if (from_record.count(id)) after->tabs[id] = t;
      continue;
    }
    closing.insert(id);
  }
  for (const std::string& id : closing) {
    ops->push_back(CloseOp(id));
    plan->closed.insert(id);
  }

  // 5. The label, then each Space's rows in the browser's order. The label is written when the record's differs from the one meant, and also when the Hub's does (a put it refused, a label
  // deleted by someone: Confirm trusts the Hub's word).
  {
    const std::string label = DeviceLabelJson(now.device_name, now.device_platform);
    after->label = label;
    if (label != before.label || (hub_label && *hub_label != label)) {
      Json op = Json::MakeObject();
      op.Set("op", "collection.put");
      op.Set("collection", "devices");
      op.Set("key", self);
      op.Set("value", ParseJson(label));
      ops->push_back(std::move(op));
    }
  }

  std::map<std::string, std::vector<size_t>> by_space;  // parent -> wanted indexes, in the snapshot's order
  {
    std::vector<size_t> order(wanted.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return wanted[a].order < wanted[b].order; });
    for (size_t i : order) by_space[wanted[i].parent].push_back(i);
  }
  // What a row needs, as ops. `src` is the Today the row is in now ("" for one that enters: made, or a node of this device's moved into Today), `dst` the one it goes to. A row that stays in
  // its Today changes no count. The reducer checks the limit of one device's rows in a Space (SPEC 6.10) against the state the ops before left, so the rows that change Space are
  // ordered against that state below.
  struct RowOp {
    std::string id, src, dst, pos, content, capture;  // `capture`: what a row that is made (again) is made with
    std::vector<Json> ops;
    bool rested = false;  // was moved to a Space with room to wait there
  };
  auto create_op = [](const std::string& id, const std::string& parent, const std::string& pos, const std::string& content, const std::string& capture) {
    Json op = Json::MakeObject();
    op.Set("op", "node.create");
    op.Set("id", id);
    op.Set("type", "tab");
    op.Set("parent", parent);
    op.Set("pos", pos);
    op.Set("content", ParseJson(content));
    if (!capture.empty()) op.Set("capture", ParseJson(capture));
    op.Set("hold", true);
    return op;
  };
  auto move_op = [](const std::string& id, const std::string& parent, const std::string& pos) {
    Json op = Json::MakeObject();
    op.Set("op", "node.move");
    op.Set("id", id);
    op.Set("parent", parent);
    op.Set("pos", pos);
    return op;
  };
  std::vector<RowOp> rows;
  for (const auto& [parent, list] : by_space) {
    std::vector<std::string> ids, old_pos;
    for (size_t i : list) {
      ids.push_back(wanted[i].id);
      const auto k = known.find(wanted[i].id);
      old_pos.push_back(k != known.end() && k->second.parent == parent ? k->second.pos : std::string());
    }
    std::vector<bool> moved;
    const std::vector<std::string> pos = PlaceOwnRows(ids, old_pos, pos_suffix, &moved);
    for (size_t k = 0; k < list.size(); ++k) {
      const OpenTab& t = wanted[list[k]];
      const auto have = known.find(t.id);
      Published::Tab entry;
      entry.parent = parent;
      entry.pos = pos[k];
      entry.content = t.content;
      entry.owner = t.owner;
      RowOp row;
      row.id = t.id;
      row.dst = parent;
      row.pos = pos[k];
      row.content = t.content;
      if (have != known.end()) {
        row.src = have->second.parent;
        // (what the Hub shows of the row's saved page now; carried in memory only, see the close-and-make-again below)
        if (const HubNode* on_hub = hub_at(t.id); on_hub && on_hub->held_device == self) row.capture = on_hub->capture;
        if (have->second.parent != parent || moved[k]) row.ops.push_back(move_op(t.id, parent, pos[k]));
        if (have->second.content != t.content) {
          Json op = Json::MakeObject();
          op.Set("op", "node.setContent");
          op.Set("id", t.id);
          op.Set("content", ParseJson(t.content));
          row.ops.push_back(std::move(op));
        }
      } else {
        const HubNode* there = hub_at(t.id);
        const auto pin = before.entries.find(t.id);
        const bool was_pin = pin != before.entries.end() && !pin->second.gone_at && pin->second.type == "pin";
        if (there || was_pin) {
          // The page is already a node of this device's own making (a pin it unpinned, Cmd+D; or a row of the Hub it lost the record of): moved, keeping its id, never made twice.
          Json op = move_op(t.id, parent, pos[k]);
          op.Set("hold", true);
          row.ops.push_back(std::move(op));
          const std::string on_hub = there ? there->content : (was_pin ? pin->second.content : std::string());
          if (on_hub != t.content) {
            Json set = Json::MakeObject();
            set.Set("op", "node.setContent");
            set.Set("id", t.id);
            set.Set("content", ParseJson(t.content));
            row.ops.push_back(std::move(set));
          }
          if (was_pin) plan->opened.insert(t.id);
        } else {
          row.ops.push_back(create_op(t.id, parent, pos[k], t.content, std::string()));
        }
      }
      after->tabs[t.id] = std::move(entry);
      if (!row.ops.empty()) rows.push_back(std::move(row));
    }
  }
  // The rows in order, each only when its Space has room for it at that point; one that has none waits for a row that leaves that Space (two full Spaces that exchange a tab each: one goes
  // first, once the other has left). A ring of rows that wait for each other (every Space of it full) rests one of them in a Space with room, and then finishes it; with no such Space it is
  // closed and made again under its id at the end of the ring (nothing is lost but the row's history on the Hub).
  std::map<std::string, size_t> count;  // this device's rows per Today, as the reducer will have them at that point
  for (const auto& [id, t] : known) {
    if (!pin_ids.count(id) && !closing.count(id)) ++count[t.parent];
  }
  auto fits = [&](const RowOp& r) { return r.src == r.dst || count[r.dst] < kOpenTabsPerSpace; };
  auto emit = [&](RowOp& r) {
    for (Json& op : r.ops) ops->push_back(std::move(op));
    if (r.src != r.dst) {
      if (!r.src.empty() && count[r.src] > 0) --count[r.src];
      if (!r.dst.empty()) ++count[r.dst];
    }
  };
  std::vector<RowOp> waiting;
  auto drain = [&]() {
    for (bool progress = true; progress;) {
      progress = false;
      for (size_t i = 0; i < waiting.size();) {
        if (!fits(waiting[i])) {
          ++i;
          continue;
        }
        emit(waiting[i]);
        waiting.erase(waiting.begin() + static_cast<long>(i));
        progress = true;
      }
    }
  };
  for (RowOp& r : rows) {
    if (fits(r)) {
      emit(r);
      drain();
    } else {
      waiting.push_back(std::move(r));
    }
  }
  drain();
  while (!waiting.empty()) {
    size_t pick = waiting.size();
    for (size_t i = 0; i < waiting.size() && pick == waiting.size(); ++i) {
      if (!waiting[i].src.empty() && !waiting[i].rested) pick = i;
    }
    if (pick == waiting.size()) {
      for (size_t i = 0; i < waiting.size() && pick == waiting.size(); ++i) {
        if (!waiting[i].src.empty()) pick = i;
      }
    }
    if (pick == waiting.size()) {  // rows that enter a Space that nothing leaves: the Space is full of rows that stay (another Profile's, or past the limit)
      for (const RowOp& r : waiting) {
        plan->skipped.push_back({r.id, "OPEN_TABS_FULL"});
        after->tabs.erase(r.id);
      }
      break;
    }
    RowOp r = std::move(waiting[pick]);
    waiting.erase(waiting.begin() + static_cast<long>(pick));
    std::string rest;
    if (!r.rested) {
      for (const auto& [id, e] : after->entries) {
        const std::string today = "today:" + id;
        if (e.type == "space" && !e.gone_at && today != r.src && today != r.dst && count[today] < kOpenTabsPerSpace) {
          rest = today;
          break;
        }
      }
    }
    if (!rest.empty()) {
      RowOp step;
      step.id = r.id;
      step.src = r.src;
      step.dst = rest;
      step.ops.push_back(move_op(r.id, rest, PosBetween(nullptr, nullptr, pos_suffix)));
      emit(step);
      r.src = rest;
      r.rested = true;
    } else {
      RowOp close;
      close.id = r.id;
      close.src = r.src;
      close.dst = std::string();
      // The row is made again with the saved page the Hub showed of it when this plan was made, held in memory only (the record never holds a page's key). LIMIT: the close and the making are
      // two commands of this one plan; if the browser quits between them, or the Hub refuses the making and a later plan makes the row, the row comes back without its saved page (never with
      // a wrong or old one). The page's file stays on the Hub (it is in the held-file set), so nothing is lost for good, only the row's link to it.
      close.ops.push_back(CloseOp(r.id));
      emit(close);  // (its Space gets the row's place back)
      r.ops.clear();
      r.ops.push_back(create_op(r.id, r.dst, r.pos, r.content, r.capture));
      r.src.clear();
    }
    waiting.insert(waiting.begin() + static_cast<long>(pick), std::move(r));
    drain();
  }
  after->shared = before.shared || !after->tabs.empty() || !after->label.empty() || ops->size() > first_op;
  return ops->size() > first_op;
}

}  // namespace


std::vector<std::string> PublishedOpenTabIds(const PublishSnapshot& now) {
  std::vector<std::string> out;
  if (!now.open_tabs) return out;
  std::set<std::string> spaces;
  for (const PublishNode& n : now.nodes) if (n.type == "space" && ValidId(n.id)) spaces.insert(n.id);
  const std::vector<OpenTab> wanted = CleanedOpenTabs(now, spaces, now.open_tab_saved);
  for (size_t i : WithinOpenTabLimits(wanted, now.device.empty() ? 36 : now.device.size())) out.push_back(wanted[i].id);
  return out;
}

PublishPlan PlanPublish(const PublishSnapshot& now_given, const Published& record, const std::string& pos_suffix, const std::map<std::string, std::string>* hub_parents,
                        const std::map<std::string, HubNode>* hub, const std::set<std::string>* purged, const std::string* hub_label) {
  if (!ValidSuffix(pos_suffix)) throw ProtocolError("BAD_ARGS", "the position suffix is 4-8 characters of 0-9a-z");
  PublishPlan plan;
  plan.device = now_given.device;
  // Every marker is looked at once, here, by one function (CheckMarker), before anything else: a bad one takes part in nothing from here on, and is in `refused`.
  PublishSnapshot now = now_given;
  for (auto it = now.removals.begin(); it != now.removals.end();) {
    const std::string why = now.removals_noted ? CheckMarker(it->second, hub) : std::string();
    if (why.empty()) {
      ++it;
      continue;
    }
    plan.refused[it->second.marker] = why;
    it = now.removals.erase(it);
  }
  EndDoneMarkers(&now, record, &plan.carried_out);
  // A Profile the record learnt of from a deletion and the Hub never had (marked, or unsent), that the browser has after all: the deletion did not happen and there is nothing there to
  // bring up to date, so it is made like any other, as if the record had never heard of it.
  Published without;
  bool never_sent = false;
  for (const PublishNode& n : now.nodes) {
    const auto old = record.entries.find(n.id);
    if (!hub_parents || n.type != "profile" || old == record.entries.end() || !(old->second.deleted_profile || old->second.unsent) || hub_parents->count(n.id) ||
        (purged && purged->count(n.id))) continue;
    if (!never_sent) without = record;
    without.entries.erase(n.id);
    never_sent = true;
  }
  const Published& base = never_sent ? without : record;
  // A removal the person made whose marker is outstanding, when the Hub's own state still has the thing live (a lost outbox, a record saved after the send): it is sent again, also when the record has
  // the thing as dropped or not at all. The marker is bound to the Hub id, which is evidence enough for a thing in a Profile this plan speaks for.
  Published repeated;
  bool any_repeated = false;
  std::vector<std::pair<std::string, std::string>> splits_to_trash;  // (Hub id, mark): a split whose pages were deleted is trashed with a mark too (splits are not in the record)
  if (now.removals_noted && hub_parents && hub && !hub_parents->empty() && !now.removals.empty()) {
    std::set<std::string> have;
    for (const PublishNode& n : now.nodes) have.insert(n.id);
    for (const auto& [id, removal] : now.removals) {
      // A thing that was moved goes only as it was last told, so the record must know it: one it does not know stays (below: the marker ends as kept).
      if (const auto told = base.entries.find(id); !removal.to.empty() && (told == base.entries.end() || (told->second.gone_at && told->second.mark_done))) continue;
      const std::string& marker = removal.marker;
      const std::string& profile = removal.profile;  // the Profile it was deleted from, whatever the record says and wherever it is now
      const auto node = hub->find(id);
      if (have.count(id) || node == hub->end() || !node->second.held_device.empty() || (node->second.type != "pin" && node->second.type != "folder" && node->second.type != "space" && node->second.type != "split")) continue;
      if (!(now.covered.empty() || now.covered.count(profile))) continue;
      if (node->second.type == "split") {
        if (node->second.parent == "trash" && IsRemovalPos(node->second.pos)) continue;  // (already trashed with its mark)
        if (const std::string mark = MakeRemovalPos(marker, profile); !mark.empty()) splits_to_trash.push_back({id, mark});
        continue;
      }
      const auto known = base.entries.find(id);
      if (known != base.entries.end() && !known->second.gone_at) continue;  // live in the record: the usual plan trashes it
      if (!any_repeated) { repeated = base; any_repeated = true; }
      Published::Entry& e = repeated.entries[id];
      if (!removal.to.empty()) {
        e.gone_at = 0;
        e.owner = profile;
        continue;
      }
      e.type = node->second.type;
      e.parent = node->second.parent;
      e.pos = node->second.pos;
      e.meta = node->second.meta;
      e.content = node->second.content;
      e.gone_at = 0;
      e.owner = profile;
    }
  }
  const Published& before = any_repeated ? repeated : base;

  // 1. What can be published at all: clean, one of each id, the same type as before.
  std::vector<Item> items;
  std::unordered_map<std::string, size_t> index;
  std::set<std::string> retained;  // before-entries that stay as they are (the id came back as another type)
  std::vector<PublishNode> open_tab_nodes;  // this device's open tabs (publisher.h: PublishSnapshot::open_tabs): planned apart from the pins, folders and Spaces
  std::set<std::string> pin_ids;            // the pins the snapshot has
  std::set<std::string> still_pinned;       // the pins an ordinary tab of the browser has the id of, without having been unpinned here
  std::set<std::string> refused;            // what the browser has and the Hub cannot be given as it is
  std::set<std::string> unsendable;         // of those, what can never be sent as it is (its address, its text)
  for (const PublishNode& given : now.nodes) {
    if (now.open_tabs && given.type == "tab") {
      // An ordinary tab with a pin's id is the pin unpinned (SPEC 6.10) only when it was unpinned here; else it is a tab of an older session, and the pin stays as the Hub has it.
      const auto pin = before.entries.find(given.id);
      // Nor does it unpin one of a Profile this snapshot does not speak for (one left out of the send).
      const bool a_pin = pin != before.entries.end() && !pin->second.gone_at && pin->second.type == "pin";
      const bool spoken_for = a_pin && (now.covered.empty() || now.covered.count(pin->second.owner));
      if (a_pin && (!spoken_for || (now.pins_kept && RemovalOf(now, given.id, pin->second).empty()))) {
        plan.skipped.push_back({given.id, "STILL_PINNED"});
        still_pinned.insert(given.id);
        continue;
      }
      open_tab_nodes.push_back(given);
      continue;
    }
    if (given.type == "pin") pin_ids.insert(given.id);
    if (given.type == "space" && now.stand_in_spaces.count(given.id)) {  // a stand-in is never published
      plan.skipped.push_back({given.id, "STAND_IN"});
      refused.insert(given.id);
      continue;
    }
    Item item;
    item.node = given;
    std::string reason = Clean(&item.node);
    if (!reason.empty() && given.type != "tab") unsendable.insert(given.id);
    if (reason.empty() && index.count(item.node.id)) reason = "DUPLICATE_ID";
    if (reason.empty()) {
      const auto old = before.entries.find(item.node.id);
      if (old != before.entries.end() && old->second.type != item.node.type) {
        reason = "TYPE_CHANGED";  // an id cannot be made again once the Hub has it: it stays what it was
        retained.insert(item.node.id);
      }
    }
    if (!reason.empty()) {
      plan.skipped.push_back({given.id, reason});
      if (given.type != "tab") refused.insert(given.id);  // (with sharing off an open tab is always refused, and a pin that became one was unpinned)
      continue;
    }
    // A pin with no title is one whose title is not known (an unloaded pin has not got its page's yet): it keeps the one the Hub was last given for the same address, and is called by its
    // address when there is none. An unknown title must not overwrite a known one.
    // Nor does a page's own title (PublishNode::page_title), unless the known one is no more than the address, or was a name that was taken away here; and only while the Hub still has what the record says. Somebody
    // has given it another title since, else, which an apply round takes; and without the Hub's tree there is no telling, so it waits.
    if (item.node.type == "pin") {
      const bool unknown = Blank(item.node.title);
      const auto at = before.entries.find(item.node.id);
      const Published::Entry* old = at != before.entries.end() ? &at->second : nullptr;
      const auto node = hub ? hub->find(item.node.id) : std::map<std::string, HubNode>::const_iterator();
      const HubNode* there = hub && node != hub->end() && node->second.type == "pin" ? &node->second : nullptr;
      const Json on_hub = ObjectOf(there ? there->content : std::string()), told = ObjectOf(old ? old->content : std::string());
      const bool as_told = !old || (there && StringOf(on_hub, "title") == StringOf(told, "title") && StringOf(on_hub, "url") == StringOf(told, "url"));
      const bool was_named = old && old->named && !(old->adopt & 2) && (as_told || !hub);  // (a title just taken from the Hub, or changed there since, is not the name that was taken away)
      item.named = item.node.page_title ? was_named : !unknown;
      if (unknown || item.node.page_title) {
        const std::optional<std::string> known = KnownTitle(old, there, item.node.url);
        if (!unknown && (!known || (as_told && (was_named || Blank(*known) || IsOnlyTheAddress(*known, item.node.url))))) {
          item.named = false;
        } else {
          item.node.title = known.value_or(std::string());
        }
        if (Blank(item.node.title)) item.node.title = CutUtf8(item.node.url, kMaxTitle);
      }
    }
    item.meta = IsGroupType(item.node.type) ? CanonicalJson(MetaOf(item.node)) : std::string();
    item.content = item.node.type == "pin" ? CanonicalJson(ContentOf(item.node)) : std::string();
    index[item.node.id] = items.size();
    items.push_back(std::move(item));
  }
  // What the Hub has purged cannot be sent under its id: those stay exactly as the record has them (not dropped: the browser has them). What is in a purged container and the Hub never had (a page made here
  // and not sent) is not purged with it: it is sent the ordinary way, at a live place (below), and the container stays here until it is done.
  std::vector<Item> purged_containers;
  if (purged && !purged->empty()) {
    std::vector<Item> sendable;
    for (const Item& item : items) {
      if (!purged->count(item.node.id)) {
        sendable.push_back(item);
        continue;
      }
      // One the record still has as told was deleted elsewhere: it goes from here too (a window's apply round takes it out, or lets the record go of what the person has changed since). Only what this
      // computer has put back itself after that gets a new id, and is sent as a new thing.
      const auto told = before.entries.find(item.node.id);
      plan.skipped.push_back({item.node.id, now.removals_noted && told != before.entries.end() && !told->second.gone_at && item.node.type != "profile" ? "REMOVED_ELSEWHERE" : "PURGED"});
      if (before.entries.count(item.node.id)) retained.insert(item.node.id);
      if (now.removals_noted && (item.node.type == "folder" || item.node.type == "space")) purged_containers.push_back(item);
    }
    items = std::move(sendable);
    index.clear();
    for (size_t i = 0; i < items.size(); ++i) index[items[i].node.id] = i;
  }

  // 2. Who is under whom, in the order the snapshot gives.
  std::map<std::string, std::vector<size_t>> by_parent;
  for (size_t i = 0; i < items.size(); ++i) by_parent[items[i].node.parent].push_back(i);

  // 3. Walk the tree from the profiles, parents first: each level is placed and emitted before the next, which is also an order the Hub accepts (a node is never made or
  // moved before the node it goes under, and never into its own subtree).
  std::vector<bool> reached(items.size(), false);
  std::vector<Json> ops;
  std::set<size_t> imports;  // the indexes in `ops` that create a pin an import made
  Published after;
  after.generation = before.generation;
  after.ids_number = before.ids_number;
  after.owed = before.owed;
  std::set<std::string> listed_profiles;
  for (const PublishNode& n : now.nodes) if (n.type == "profile") listed_profiles.insert(n.id);
  std::map<std::string, std::vector<std::string>> record_kids;  // what the Hub was told is under each parent
  for (const auto& [id, e] : before.entries) record_kids[e.parent].push_back(id);
  for (const std::string& id : retained) after.entries[id] = before.entries.at(id);

  HubView view(hub_parents);
  std::map<std::string, std::vector<std::string>> hub_kids;  // the Hub's children of each parent, as the Hub says
  if (view.known()) for (const auto& [id, parent] : *hub_parents) hub_kids[parent].push_back(id);
  std::string ignored;
  std::map<std::string, std::pair<std::string, std::string>> planned;  // where each node reached goes: (parent, pos)
  // An open tab (SPEC 6.10; a tab directly under today:<space>, and a pin a phone has unpinned is one) is written by its device alone: a move, a text, a trash of another device's is
  // NOT_OWNER whatever the browser has of the node. No op below names such a node, in any path; its entry in the record stays as it was (the next plan sees the same and sends the same:
  // nothing), and what is under it (nothing can be) is not looked at. With no device named in the snapshot every held tab counts as another's (and PlanOpenTabs writes nothing at all).
  // Who owns which op on a held row (publisher.h: PublishSnapshot::device says the same):
  //   held      another device's open tabs: no op of this planner or of PlanOpenTabs names one.
  //   own_held  this device's own: PlanOpenTabs sends every op that names one (create, text, place, close, and the move that makes it a pin). This planner never sends, trashes or drops
  //             one. The one thing it works out for such a row is where a pin goes when the person pins the open tab (Cmd+D): the place among its siblings is the pin's. It only
  //             computes those ops (`release`); PlanOpenTabs sends them, so that the move out of Today and the row's own close are never both in a plan.
  std::set<std::string> held, own_held;
  if (hub) {
    for (const auto& [id, node] : *hub) {
      if (node.held_device.empty()) continue;
      if (!now.device.empty() && node.held_device == now.device) own_held.insert(id);
      else held.insert(id);
    }
  }
  std::set<std::string> made_homes;        // the Homes this plan makes for what is sent at the live place (PlaceFinder::Home)
  std::map<std::string, std::pair<std::string, bool>> home_of;  // by Profile: the Home and whether it is to be made
  const std::set<std::string> no_purged;
  std::unique_ptr<PlaceFinder> places;     // the Hub's tree as an index, built once for every place this plan looks up
  if (hub && !hub->empty()) places = std::make_unique<PlaceFinder>(*hub, purged ? *purged : no_purged);
  std::vector<Json> release_ops;           // what the walk works out for the item it is on, when that is this device's own open tab (see `own_held`)
  std::vector<Json>* sink = &ops;          // where an op goes: `ops`, or `release_ops` while the walk is on such an item
  std::map<std::string, std::vector<Json>> release;  // this device's open tabs that the browser has as pins now (Cmd+D): the ops that put each in its place, for PlanOpenTabs to send
  auto blocked = [&held, &own_held, &release_ops, &sink](const std::string& id) { return held.count(id) > 0 || (own_held.count(id) > 0 && sink != &release_ops); };

  auto push_move = [&sink, &view, &blocked](const std::string& id, const std::string& parent, const std::string& pos) {
    if (blocked(id)) return;
    Json op = Json::MakeObject();
    op.Set("op", "node.move");
    op.Set("id", id);
    op.Set("parent", parent);
    op.Set("pos", pos);
    sink->push_back(std::move(op));
    view.Move(id, parent);
  };
  // A move into `parent` is refused as a cycle (and silently: the plan would call it done) when `parent` is inside the node in the Hub, which a phone can have arranged. Each
  // node on the way up from `parent` that is inside it is first put back where the browser has it, the browser's own change winning over the phone's in that conflict.
  // The node that is put back may itself be in the way of where it goes (its own parent is inside it in the Hub too), so that is a move to be made safe first: the planned tree has
  // no cycle, so each step goes up it and ends.
  std::function<void(const std::string&, const std::string&, const std::string&, size_t)> move_safely;
  move_safely = [&](const std::string& id, const std::string& parent, const std::string& pos, size_t depth) {
    if (view.known() && depth <= items.size()) {
      std::string cur = StripFav(parent);
      for (size_t guard = 0; guard <= items.size() && cur != "root"; ++guard) {
        const auto place = planned.find(cur);
        if (place == planned.end()) break;  // not one of ours
        std::string actual;
        if (view.Inside(cur, id) && (!view.Parent(cur, &actual) || actual != place->second.first)) move_safely(cur, place->second.first, place->second.second, depth + 1);  // not a move that changes nothing
        cur = StripFav(place->second.first);
      }
    }
    push_move(id, parent, pos);
  };
  auto move_to = [&move_safely](const std::string& id, const std::string& parent, const std::string& pos) { move_safely(id, parent, pos, 0); };
  auto set_meta = [&sink, &blocked](const std::string& id, const std::string& meta) {
    if (blocked(id)) return;
    Json op = Json::MakeObject();
    op.Set("op", "node.setMeta");
    op.Set("id", id);
    op.Set("meta", ParseJson(meta));
    sink->push_back(std::move(op));
  };
  auto set_content = [&sink, &blocked](const std::string& id, const std::string& content) {
    if (blocked(id)) return;
    Json op = Json::MakeObject();
    op.Set("op", "node.setContent");
    op.Set("id", id);
    op.Set("content", ParseJson(content));
    sink->push_back(std::move(op));
  };
  // `pos`: the mark of a deletion that has a marker (removals.h: MakeRemovalPos), so that every other computer knows the person made it; "" for the usual position.
  auto trash_now = [&sink, &view, &blocked](const std::string& id, const std::string& pos = std::string()) {
    if (blocked(id)) return;
    Json op = Json::MakeObject();
    op.Set("op", "node.trash");
    op.Set("id", id);
    if (!pos.empty()) op.Set("pos", pos);
    sink->push_back(std::move(op));
    view.Move(id, "trash");
  };
  // The mark of a deletion, for the Profile `owner` (its Hub id): "" for none (an older note has no marker, and is trashed as it always was).
  const auto mark_of = [](const std::string& marker, const std::string& profile) { return marker.empty() ? std::string() : MakeRemovalPos(marker, profile); };  // ("": an unmarked deletion, only for a host that does not note removals)

  // The nodes the walk below will reach: only those get a place, so only those are not cleaned up when a node comes back (one that will be skipped stays hidden).
  std::set<std::string> will_reach;
  {
    std::deque<std::pair<std::string, std::string>> walk;
    walk.push_back({"root", "root"});
    while (!walk.empty()) {
      const std::pair<std::string, std::string> level = walk.front();
      walk.pop_front();
      const auto found = by_parent.find(level.first);
      if (found == by_parent.end()) continue;
      for (size_t i : found->second) {
        if (!MayHold(level.second, items[i].node.type)) continue;
        will_reach.insert(items[i].node.id);
        walk.push_back({items[i].node.id, items[i].node.type});
        if (items[i].node.type == "profile") walk.push_back({FavKey(items[i].node.id), "fav"});
      }
    }
  }

  // What the browser dropped earlier and does not list now, still under a node that is coming back in the Hub (found by walking the Hub's subtree, through the phone's folders and
  // through live ones), is trashed first, or the move that brings the node back would bring that back too.
  // `revive`: the generation the node came back from (not 0 when the Profile it lands in, `landing`, is not covered): what was dropped at the same time as the node, below it, was dropped
  // with it, not closed, and a snapshot that cannot read that Profile cannot say it was closed: it comes back with the node (plan.revived), whatever its place. What was dropped at another
  // time was closed on its own, and stays so.
  auto clean_below = [&](const Item& item, uint64_t revive = 0, const std::string& landing = std::string()) {
    if (now.removals_noted) return;  // (each thing deleted has its own mark and is in the Trash on its own: nothing is hidden under what comes back)
    std::vector<std::string> keys = {item.node.id};
    if (item.node.type == "profile") keys.push_back(FavKey(item.node.id));
    if (view.known()) {
      std::vector<std::string> stack = keys;  // down through the nodes a phone made: what is under those comes back with them
      std::set<std::string> seen(keys.begin(), keys.end());
      while (!stack.empty()) {
        const std::string key = stack.back();
        stack.pop_back();
        const auto under = hub_kids.find(key);
        if (under == hub_kids.end()) continue;
        for (const std::string& kid : under->second) {
          std::string actual;
          if (!view.Parent(kid, &actual) || actual != key) continue;  // moved elsewhere since (by a phone, or by this plan)
          const auto known = before.entries.find(kid);
          if (known != before.entries.end() && known->second.gone_at) {
            if (revive && known->second.gone_at == revive && !will_reach.count(kid)) {
              plan.revived[kid] = landing;  // comes back with it; what is under it, dropped at the same time, with it
              if (seen.insert(kid).second) stack.push_back(kid);
            } else if (!will_reach.count(kid) && !blocked(kid)) {
              trash_now(kid);  // hidden again; what is under it goes with it
              plan.cleaned.insert(kid);
            }
          } else if (seen.insert(kid).second) {
            stack.push_back(kid);  // a phone's node, or one of ours that is live: what is under it comes back with it all the same
          }
        }
      }
    } else {
      std::vector<std::string> stack = keys;  // by what the record says, down through the nodes that are live in it (a record can have a cycle: each is visited once)
      std::set<std::string> seen(keys.begin(), keys.end());
      while (!stack.empty()) {
        const std::string key = stack.back();
        stack.pop_back();
        const auto kids_found = record_kids.find(key);
        if (kids_found == record_kids.end()) continue;
        for (const std::string& kid : kids_found->second) {
          const uint64_t dropped_at = before.entries.at(kid).gone_at;
          if (!dropped_at) { if (seen.insert(kid).second) stack.push_back(kid); }
          else if (revive && dropped_at == revive && !will_reach.count(kid)) {
            plan.revived[kid] = landing;
            if (seen.insert(kid).second) stack.push_back(kid);
          } else if (!will_reach.count(kid)) {
            trash_now(kid);
            plan.cleaned.insert(kid);
          }
        }
      }
    }
  };

  // Where what was never sent in `container` goes: there, or the live place above it when it is deleted on the Hub (removals-own-mark.md, point 6).
  const auto place_for_new = [&](const std::string& container, const std::string& owner) {
    return now.removals_noted && hub && HiddenIn(*hub, container) ? places->Above(before, container, owner) : container;
  };
  struct Level { std::string key, parent_type, owner, eff; };  // `owner`: the Profile this list is in; `eff`: where what was never sent goes (the key, or the live place when the key is deleted on the Hub)
  std::deque<Level> queue;
  queue.push_back({"root", "root", "", "root"});
  // A purged container that something unsent is in: what is in it is placed at the live place, as for any deleted container.
  for (const Item& container : purged_containers) {
    if (!hub || !by_parent.count(container.node.id)) continue;
    std::string owner;  // the Profile the browser has it in
    std::map<std::string, std::string> up;
    for (const PublishNode& n : now.nodes) up[n.id] = n.parent;
    for (std::string at = container.node.id; owner.empty();) {
      const auto step = up.find(at);
      if (step == up.end()) break;
      at = step->second.rfind("fav:", 0) == 0 ? step->second.substr(4) : step->second;
      const auto node = std::find_if(now.nodes.begin(), now.nodes.end(), [&at](const PublishNode& n) { return n.id == at; });
      if (node != now.nodes.end() && node->type == "profile") owner = at;
    }
    if (owner.empty()) continue;
    queue.push_back({container.node.id, container.node.type, owner, places->Above(before, container.node.id, owner)});
  }
  while (!queue.empty()) {
    const Level level = queue.front();
    queue.pop_front();
    const auto found = by_parent.find(level.key);
    if (found == by_parent.end()) continue;
    std::vector<size_t> kids;
    for (size_t i : found->second) {
      if (MayHold(level.parent_type, items[i].node.type)) kids.push_back(i);
    }
    if (kids.empty()) continue;

    // Where each child goes. A child the Hub already has under this parent keeps its position when it can: the longest run of them that is still in order stays put, so one
    // pin moved across a long list is one move, not one for every pin after it.
    const size_t n = kids.size();
    std::vector<std::string> old_pos(n);
    std::vector<size_t> candidates;
    for (size_t k = 0; k < n; ++k) {
      const auto old = before.entries.find(items[kids[k]].node.id);
      if (old != before.entries.end() && !old->second.gone_at && old->second.parent == level.key) {
        old_pos[k] = old->second.pos;
        candidates.push_back(k);
      }
    }
    auto order_key = [&](size_t k) { return std::make_pair(old_pos[k], items[kids[k]].node.id); };
    std::vector<bool> kept(n, false);
    {
      std::vector<size_t> tails;  // candidates[tails[j]]: the end of the best run of length j + 1
      std::vector<long> prev(candidates.size(), -1);
      for (size_t c = 0; c < candidates.size(); ++c) {
        size_t lo = 0, hi = tails.size();
        while (lo < hi) {
          const size_t mid = (lo + hi) / 2;
          if (order_key(candidates[tails[mid]]) < order_key(candidates[c])) lo = mid + 1; else hi = mid;
        }
        if (lo > 0) prev[c] = static_cast<long>(tails[lo - 1]);
        if (lo == tails.size()) tails.push_back(c); else tails[lo] = c;
      }
      for (long c = tails.empty() ? -1 : static_cast<long>(tails.back()); c >= 0; c = prev[static_cast<size_t>(c)]) kept[candidates[static_cast<size_t>(c)]] = true;
    }
    std::vector<std::string> pos(n);
    bool respread = false;
    {
      std::vector<const std::string*> next_kept(n + 1, nullptr);  // the position of the first kept child at or after this index
      for (size_t k = n; k-- > 0;) next_kept[k] = kept[k] ? &old_pos[k] : next_kept[k + 1];
      for (size_t k = 0; k < n && !respread; ++k) {
        if (kept[k]) {
          pos[k] = old_pos[k];
          continue;
        }
        try {
          pos[k] = PosBetween(k > 0 ? &pos[k - 1] : nullptr, next_kept[k + 1], pos_suffix);
        } catch (const ProtocolError& e) {
          if (e.code() != "POS_EXHAUSTED") throw;
          respread = true;  // no room between two neighbours: all of these siblings get new, evenly spaced positions
        }
      }
    }
    if (respread) {
      pos = Spread(n);
      std::fill(kept.begin(), kept.end(), false);
    }

    for (size_t k = 0; k < n; ++k) {
      const Item& item = items[kids[k]];
      reached[kids[k]] = true;
      // A joined computer never makes a Profile: when the Hub does not have it (a vault restored to before it existed), nothing of it is sent until the Hub does.
      if (now.keep_profile_places && item.node.type == "profile" && hub && !hub->empty() && !hub->count(item.node.id)) {
        if (const auto kept = before.entries.find(item.node.id); kept != before.entries.end()) after.entries[item.node.id] = kept->second;
        continue;
      }
      // Another device's open tab (see `held`), or this device's own under an id the browser lists as anything but a pin: nothing is written, the record keeps what it had.
      if (held.count(item.node.id) || (own_held.count(item.node.id) && item.node.type != "pin")) {
        if (const auto kept = before.entries.find(item.node.id); kept != before.entries.end()) after.entries[item.node.id] = kept->second;
        continue;
      }
      // A thing of a Profile that is not read from a window, and that may be behind the Hub (WaitsForAWindow): nothing is written and the record keeps what it had. What is new in it is still sent, when the
      // Hub has it.
      if (const std::string& owner = item.node.type == "profile" ? item.node.id : level.owner; !FromAWindow(now, owner)) {
        const auto known = before.entries.find(item.node.id);
        const Published::Entry* told = known != before.entries.end() ? &known->second : nullptr;
        const HubNode* there = nullptr;
        if (hub) {
          if (const auto found_there = hub->find(item.node.id); found_there != hub->end()) there = &found_there->second;
        }
        // (An open tab of this computer's own that is a pin here was pinned here: nobody else writes it. Its row is not sent for with no window, but the pin is.)
        const bool pinned_here = item.node.type == "pin" && own_held.count(item.node.id) > 0;
        // (Nor is a thing moved into a place that the Hub has inside it by now: which of the two moves stands is the window's to settle, and a move that makes a circle is refused with everything sent beside it.)
        if ((!pinned_here && WaitsForAWindow(told, there, view.known())) || view.Inside(StripFav(level.key), item.node.id)) {
          if (told) after.entries[item.node.id] = *told;
          if (now.windowless.count(owner) && ChangedHere(item, told, there, level.key, pos[k], now.displaced.count(item.node.id) > 0)) plan.waiting.insert(owner);
          if (there && item.node.type != "pin" && !(item.node.type == "profile" && there->parent == "trash")) {
            queue.push_back({item.node.id, item.node.type, owner, place_for_new(item.node.id, owner)});
            if (item.node.type == "profile") queue.push_back({FavKey(item.node.id), "fav", owner, FavKey(item.node.id)});
          }
          continue;
        }
      }
      // With a window it is the same for a thing the Hub has and the record has never heard of (a crash between a send and its record): the apply round takes the Hub's word for it (SettledRecord), its place and
      // name, or that it is in the Trash, and then this goes on.
      if (now.removals_noted && now.covered.count(level.owner) && hub && !before.entries.count(item.node.id)) {
        if (const auto there = hub->find(item.node.id); there != hub->end() && there->second.type == item.node.type && (item.node.type != "profile" || !HiddenIn(*hub, item.node.id))) {
          plan.apply_owed = true;
          if (item.node.type != "pin") queue.push_back({item.node.id, item.node.type, level.owner, place_for_new(item.node.id, level.owner)});
          continue;
        }
      }
      // This device's own open tab that the browser has as a pin now (Cmd+D): its place is worked out as any pin's, and the ops are the open-tab planner's to send (see `own_held`).
      const bool releasing = own_held.count(item.node.id) > 0 && item.node.type == "pin";
      if (own_held.count(item.node.id) && !releasing) continue;  // (a folder or Space with a row of this device's id: nothing here writes it)
      if (releasing) {
        release_ops.clear();
        sink = &release_ops;
        plan.pinned.insert(item.node.id);
      }
      bool settled = false;  // a node the Hub has: its groups are settled against the record (SettleGroup)
      std::string settled_meta, settled_seen_meta, settled_content, settled_seen_content;
      const auto old = before.entries.find(item.node.id);
      // Something added here and not sent, in a container that is deleted on the Hub, is sent at the live place at once (removals-own-mark.md, point 6); what was sent already is an orphan like any other and
      // is left where the record has it. A folder that would have to change its Space is not sent: what is in it is, and the folder goes with its container when it is empty.
      std::string key = level.key;
      bool displaced_here = now.displaced.count(item.node.id) > 0 && old != before.entries.end() && !old->second.gone_at;  // (its place is missing here: nothing is written about it)
      // A new place in the same list (the person's, or one that a list gets when it is numbered again for room between two) gives way to a move out of that list somewhere else meanwhile: the apply side takes that one.
      if (hub && old != before.entries.end() && !old->second.gone_at && old->second.parent == level.key) {
        if (const auto there = hub->find(item.node.id); there != hub->end() && there->second.parent != old->second.parent && !HiddenIn(*hub, item.node.id)) displaced_here = true;
      }
      if (now.removals_noted && level.eff != level.key) {
        const bool orphan = old != before.entries.end() && !old->second.gone_at && old->second.parent == level.key;
        if (!orphan) key = level.eff;
        // What the Hub has under the deleted container is an orphan: no move is written for it, not even for its position (a move into a place that is in the Trash is refused by the guard, or brings the container's
        // contents out of it); it stays where the record has it, for the rescue to move.
        if (orphan) displaced_here = true;
        // Where the Hub has it already (live): that is its place, and it is not sent back to the container (the Hub put it elsewhere because the container was deleted).
        if (!orphan && hub) {
          if (const auto there = hub->find(item.node.id); there != hub->end() && !HiddenIn(*hub, item.node.id) && there->second.parent != "trash" && there->second.parent.rfind("today:", 0) != 0 && there->second.parent.rfind("archive:", 0) != 0) key = there->second.parent;
        }
        if (key.empty() && hub && !hub->empty() && !level.owner.empty()) {  // no Space of the Profile can take it: its Home (made here when it is not there), as RescueOrphans does
          auto home = home_of.find(level.owner);
          if (home == home_of.end()) {
            bool made = false;
            const std::string id = places->Home(level.owner, &made);
            home = home_of.emplace(level.owner, std::make_pair(id, made)).first;
          }
          key = home->second.first;
          if (home->second.second && made_homes.insert(key).second) {
            std::string last;
            for (const auto& [id, node] : *hub) {
              if (node.parent == level.owner && node.pos > last) last = node.pos;
            }
            std::string home_pos;
            try {
              home_pos = PosBetween(last.empty() ? nullptr : &last, nullptr, pos_suffix);
            } catch (const ProtocolError&) {
              home_pos = PosBetween(nullptr, nullptr, pos_suffix);
            }
            Json op = Json::MakeObject();
            op.Set("op", "node.create");
            op.Set("id", key);
            op.Set("type", "space");
            op.Set("parent", level.owner);
            op.Set("pos", home_pos);
            op.Set("meta", ParseJson("{\"name\":\"Home\"}"));
            ops.push_back(std::move(op));
          }
        }
        if (key.empty()) {  // (no place: nothing is sent, and the record keeps what it had)
          if (old != before.entries.end()) after.entries[item.node.id] = old->second;
          continue;
        }
        if (key != level.key && item.node.type == "folder") {
          // The Space the container is in, and the Space the place is in: a folder cannot change its Space, so it is not sent, and what is in it goes to the place.
          const auto space_of = [&](std::string at) {
            for (size_t step = 0; step <= items.size() + (hub ? hub->size() : 0) + 2 && !at.empty(); ++step) {
              if (hub) {
                if (const auto node = hub->find(at); node != hub->end()) {
                  if (node->second.type == "space") return at;
                  at = StripFav(node->second.parent);
                  continue;
                }
              }
              const auto up = index.find(at);
              if (up == index.end()) return std::string();
              if (items[up->second].node.type == "space") return at;
              at = StripFav(items[up->second].node.parent);
            }
            return std::string();
          };
          if (space_of(level.key) != space_of(key)) {
            if (old != before.entries.end()) after.entries[item.node.id] = old->second;  // (one the Hub has already stays where the record has it: a folder cannot change its Space)
            queue.push_back({item.node.id, item.node.type, level.owner, key});
            continue;
          }
        }
      }
      planned[item.node.id] = {key, pos[k]};
      std::string on_hub, meta_on_hub;  // the groups the Hub has for it now, when they are known
      if (hub) {
        if (const auto there = hub->find(item.node.id); there != hub->end()) {
          on_hub = there->second.content;
          meta_on_hub = there->second.meta;
        }
      }
      // A thing the Hub has in the Trash with a mark is brought out only by the computer whose own marker put it there and that has it again (the person's undo); any other never brings it back: the deletion stands.
      if (now.removals_noted && hub) {
        const auto there = hub->find(item.node.id);
        if (there != hub->end() && there->second.parent == "trash" && IsRemovalPos(there->second.pos) && !(old != before.entries.end() && old->second.gone_at && !old->second.mark.empty() && ReadRemovalPos(there->second.pos) == old->second.mark)) {
          if (old != before.entries.end()) after.entries[item.node.id] = old->second;
          if (item.node.type != "pin") queue.push_back({item.node.id, item.node.type, level.owner, places->Above(before, item.node.id, level.owner)});  // (what is added in it is sent at the live place; a pin holds nothing)
          continue;
        }
      }
      // A joined Mac never writes a Profile (publisher.h: keep_profile_places): not its place among the Profiles, nor its text. Its entry stays as the record has it, or is seeded from the Hub's.
      std::string kept_pos, kept_parent;
      const bool keep_place = now.keep_profile_places && item.node.type == "profile" && [&] {
        if (old != before.entries.end() && !old->second.gone_at) {
          kept_pos = old->second.pos;
          kept_parent = old->second.parent;
          return true;
        }
        if (hub) {
          const auto there = hub->find(item.node.id);
          if (there != hub->end() && there->second.type == "profile" && there->second.parent == "root") {
            kept_pos = there->second.pos;
            kept_parent = "root";
            return true;
          }
        }
        return false;
      }();
      // The name (and icon, theme) of a node the Hub has.
      auto settle_meta = [&](const Published::Entry& e) {
        if (!item.meta.empty() && e.meta.empty() && !meta_on_hub.empty()) {
          // The record forgot its text and the browser has it again: neither side can be told to have changed, so the Hub's is not written over, and apply.h brings it in. A
          // Profile's name is the browser's, so that one goes, with what else the Hub has of it.
          settled_meta = item.meta;
          if (item.node.type != "profile") {
            plan.sent_meta[item.node.id] = meta_on_hub;
            return;
          }
          Json merged = ObjectOf(meta_on_hub);
          const Json mine = ObjectOf(item.meta);  // kept in a variable: a range-for over a temporary's member would read freed memory
          for (const auto& [key, value] : mine.members()) merged.Set(key, value);
          const std::string sent = CanonicalJson(merged);
          set_meta(item.node.id, sent);
          if (sent != item.meta) plan.sent_meta[item.node.id] = sent;
          return;
        }
        if (SettleGroup(item.meta, e.meta, e.seen_meta, e.adopt & 1, &settled_meta, &settled_seen_meta)) set_meta(item.node.id, settled_meta);
      };
      // The content of a node the Hub has (a pin's: nothing else has one), after its move: SettleContent.
      auto settle_content = [&](const Published::Entry& e) {
        if (item.content.empty()) {
          settled_content = e.content;
          return;
        }
        std::string actual;
        const bool favorite = IsFavParent(view.Parent(item.node.id, &actual) ? actual : key);
        if (e.content.empty() && !on_hub.empty()) {  // as for a name (settle_meta): the Hub's stays, less a snooze on what is now a Favorite
          settled_content = item.content;
          const std::string stays = favorite ? WithSnooze(on_hub, 0) : on_hub;
          if (stays != on_hub) set_content(item.node.id, stays);
          if (stays != item.content) plan.sent_content[item.node.id] = stays;
          return;
        }
        const bool crossed = IsFavParent(key) != IsFavParent(e.parent);
        const SettledContent content = SettleContent(item.content, item.node.snooze.has_value(), e, on_hub, favorite, crossed);
        settled_content = content.kept;
        settled_seen_content = content.kept_seen;
        if (!content.send) return;
        set_content(item.node.id, content.sent);
        if (content.sent != content.kept) plan.sent_content[item.node.id] = content.sent;
      };
      if (keep_place) {
        // No op for the place of a Profile of a joined Mac, nor for its text: what the record had (or the Hub has) is kept, so that the next plan sees the same. Except its name, when the
        // record says the browser's own is the Profile's (name_synced): that is settled like any synced name, and only a changed name is sent (its emoji and theme are the record's).
        settled = true;
        if (old != before.entries.end() && !old->second.gone_at) {
          settled_meta = old->second.meta;
          settled_seen_meta = old->second.seen_meta;
          settled_content = old->second.content;
          settled_seen_content = old->second.seen_content;
          if (old->second.name_synced) settle_meta(old->second);
        } else {
          settled_meta = !meta_on_hub.empty() ? meta_on_hub : item.meta;
        }
      } else if (old == before.entries.end() && (releasing || view.Parent(item.node.id, &ignored))) {
        // The record does not have it but the Hub does (the record was lost, or a create went through and the record was not saved): a create would be refused as it exists, so
        // its place and text are set, what the Hub holds being unknown. If it was dropped and forgotten (or never recorded) it may be in the Trash with dropped pins still under it.
        clean_below(item);
        move_to(item.node.id, key, pos[k]);
        if (!item.meta.empty()) set_meta(item.node.id, item.meta);
        if (!item.content.empty()) {
          // A snooze the Hub has stays where the browser has none to say: with no record there is no telling that the browser woke it, and a phone may have just set it.
          const bool keep = !IsFavParent(key) && SnoozeIn(item.content) == 0 && SnoozeIn(on_hub) > 0;
          const std::string sent = keep ? WithSnooze(item.content, SnoozeIn(on_hub)) : item.content;
          set_content(item.node.id, sent);
          if (sent != item.content) plan.sent_content[item.node.id] = sent;
        }
      } else if (old == before.entries.end()) {
        Json op = Json::MakeObject();
        op.Set("op", "node.create");
        op.Set("id", item.node.id);
        op.Set("type", item.node.type);
        op.Set("parent", key);
        op.Set("pos", pos[k]);
        if (!item.meta.empty()) op.Set("meta", ParseJson(item.meta));
        if (!item.content.empty()) op.Set("content", ParseJson(item.content));
        if (item.node.imported && item.node.type == "pin") imports.insert(ops.size());
        ops.push_back(std::move(op));
        view.Move(item.node.id, key);
      } else if (old->second.gone_at) {
        // It is back (the same id): a node in the Trash is not made again (the reducer refuses: it still exists), it is moved out, and its text is set if it changed. Whatever the
        // browser dropped earlier that is still under it in the Hub and that it does not list now is trashed first, or the move would bring it back too.
        const Published::Entry& e = old->second;
        const std::string landing = item.node.type == "profile" ? item.node.id : level.owner;  // the Profile it comes back into
        clean_below(item, !now.covered.empty() && !now.covered.count(landing) ? e.gone_at : 0, landing);
        move_to(item.node.id, key, pos[k]);
        // Its groups as the Hub kept them in the Trash, settled like a live node's: what the browser cannot hold of a phone's change stays.
        settle_meta(e);
        settle_content(e);
        settled = true;
      } else {
        const Published::Entry& e = old->second;
        // A Profile marked as deleted that the browser has all the same (the delete did not happen) goes back when the Hub has it elsewhere, whatever the record last said: thrown away
        // on a phone since, and not taken by the computer, which looks at no marked Profile (apply.h).
        std::string at;
        const bool strayed = e.deleted_profile && view.Parent(item.node.id, &at) && at != key;
        if ((!displaced_here && (e.parent != key || e.pos != pos[k])) || strayed || releasing) {
          // A phone may have put it in the Trash: moving it out then brings back what the browser dropped under it since, which is trashed first. Without the Hub's tree there is no
          // telling, so what the record says was dropped under it is trashed again to be sure.
          if (!view.known() || view.HiddenUnder(item.node.id, std::set<std::string>())) clean_below(item);
          move_to(item.node.id, key, pos[k]);
        }
        settle_meta(e);
        settle_content(e);
        settled = true;
      }
      Published::Entry entry;
      entry.type = item.node.type;
      entry.parent = keep_place ? kept_parent : displaced_here ? old->second.parent : key;
      entry.pos = keep_place ? kept_pos : displaced_here ? old->second.pos : pos[k];
      entry.meta = settled ? settled_meta : item.meta;
      entry.content = settled ? settled_content : item.content;
      entry.owner = item.node.type == "profile" ? item.node.id : level.owner;
      if (old != before.entries.end() && !old->second.gone_at && item.node.type == "profile") {
        entry.name_synced = old->second.name_synced;
        entry.linked_name = old->second.linked_name;
        entry.made_with = old->second.made_with;
      }
      if (old != before.entries.end() && old->second.mark_done) {  // (a deletion that is over stays over)
        entry.mark = old->second.mark;
        entry.mark_done = true;
      }
      if (settled) {
        entry.seen_meta = settled_seen_meta;
        entry.seen_content = settled_seen_content;
      }
      entry.named = item.named;
      const std::string owner = entry.owner;
      after.entries[item.node.id] = std::move(entry);
      if (releasing) {
        release[item.node.id] = std::move(release_ops);
        release_ops.clear();
        sink = &ops;
      }

      queue.push_back({item.node.id, item.node.type, owner, item.node.type == "pin" ? item.node.id : place_for_new(item.node.id, owner)});
      if (item.node.type == "profile") queue.push_back({FavKey(item.node.id), "fav", owner, FavKey(item.node.id)});
    }
  }

  // 4. Why each node that was not reached is not under anything.
  for (size_t i = 0; i < items.size(); ++i) {
    if (reached[i]) continue;
    std::string reason = "BAD_PARENT";
    std::string at = items[i].node.parent;
    for (size_t step = 0; step <= items.size(); ++step) {
      const auto up = index.find(at);
      if (up == index.end()) break;
      if (up->second == i) {
        reason = "CYCLE";
        break;
      }
      at = items[up->second].node.parent;
    }
    plan.skipped.push_back({items[i].node.id, reason});
    refused.insert(items[i].node.id);
  }

  // 4b. This device's open tabs and its label (publisher.h: PublishSnapshot::open_tabs), after the Spaces they are in, and before the pins the browser dropped are trashed: a pin that became
  // an open tab is moved (same id), not trashed. Nothing here when sharing was never on: the plan is what it was before open tabs existed.
  // (Also when the Hub shows a row or the label of this device's that the record does not know of: sharing turned off still forgets them.)
  const bool tab_ops = (now.open_tabs || before.shared || !before.tabs.empty() || !before.label.empty() || !release.empty() || !own_held.empty() || (hub_label && !hub_label->empty())) &&
                       PlanOpenTabs(now, before, pos_suffix, hub, open_tab_nodes, pin_ids, release, hub_label, &after, &plan, &ops);

  // 5. What the Hub was told that the browser no longer has goes to the Trash (a move: nothing is purged), and the record keeps it, so that the same id coming back is moved out
  // again. With the Hub's own parents a node that sits under another one going to the Trash is not trashed on its own: the Trash keeps the subtree, one op hides it all.
  // A profile that the snapshot does not speak for keeps everything under it as the record has it. Which profile a node is under is read from where this plan puts its ancestors (a Space
  // moved into another profile takes the pins the snapshot leaves out with it), and from the record for what the snapshot does not list. A node whose profile cannot be found (a
  // broken chain) is kept too.
  auto in_scope = [&](const std::string& id) {
    if (now.covered.empty()) return true;
    if (now.removals_noted && now.removals.count(id)) return true;  // a marker is honoured for a Profile that is not covered too (its last window closed after its last Space was deleted)
    std::string at = id;
    bool in_a_space = false;  // the places lead through a Space (a Space itself, or what is in one)
    bool in_removed = false;  // ... through a Space the person deleted as their Profile's last (PublishSnapshot::removed_spaces): that deletion is the Profile's to make, covered or not
    for (size_t step = 0; step <= before.entries.size() + after.entries.size(); ++step) {
      const auto placed = after.entries.find(at);
      const auto known = before.entries.find(at);
      const Published::Entry* entry = placed != after.entries.end() ? &placed->second : known != before.entries.end() ? &known->second : nullptr;
      if (!entry) break;
      if (entry->type == "space") {
        in_a_space = true;
        const auto named = now.removed_spaces.find(at);
        in_removed = in_removed || (named != now.removed_spaces.end() && named->second == OwnerOf(entry->parent));  // (named for the Profile it was deleted from)
      }
      // A Profile whose last Space the person deleted speaks for its Spaces and what is in them, and for nothing else (its Favorites are the Profile's).
      if (entry->type == "profile") return now.covered.count(at) > 0 || in_removed || (in_a_space && now.emptied.count(at) > 0);
      at = OwnerOf(entry->parent);
    }
    // Its places lead nowhere (apply.h can leave an entry pointing into the Trash): by the Profile it was last in.
    const auto known = before.entries.find(id);
    return known != before.entries.end() && !known->second.owner.empty() && now.covered.count(known->second.owner) > 0;
  };
  // What has come of the copy of a thing that was moved to another Profile (PublishSnapshot::Removal::to), followed when the copy was moved on:
  //   kThere: the Hub has it or is given it by this plan, or it is the person's own doing that it does not (deleted, unpinned, an address that is not sent, a Profile that is not in this library): the old thing may go.
  //   kComes: it is here and not told yet, or in a Profile of the library that this plan cannot read: the old thing waits.
  //   kLost: the Profile it was put in is read, and has neither it nor a marker of it (preferences from before the move): the old thing stays, and comes back here.
  enum class Copy { kThere, kComes, kLost };
  std::map<std::string, bool> in_nodes;  // whether as an open tab
  if (std::any_of(now.removals.begin(), now.removals.end(), [](const auto& removal) { return !removal.second.to.empty(); }))
    for (const PublishNode& n : now.nodes) in_nodes.emplace(n.id, n.type == "tab");
  std::set<std::string> making;  // what this plan makes on the Hub
  for (const Json& op : ops) if (op.Get("op")->as_string() == "node.create") making.insert(op.Get("id")->as_string());
  const auto copy_of = [&](const std::string& moved, std::string* made = nullptr) {
    auto removal = now.removals.find(moved);
    for (size_t step = 0; step <= now.removals.size(); ++step) {
      if (removal == now.removals.end() || removal->second.to.empty()) return Copy::kThere;  // (deleted where it was last)
      const std::string& to = removal->second.to;
      if (unsendable.count(to) || (purged && purged->count(to))) return Copy::kThere;
      if (making.count(to)) {
        if (made) *made = to;
        return Copy::kThere;
      }
      // Told: the Hub has it (the record may not say so: it was not written), or it was deleted since. One that the record has and the Hub does not was lost on its way, and is told again.
      if (hub && !hub->empty() ? hub->count(to) > 0 : after.entries.count(to) || before.entries.count(to)) {
        if (made) *made = to;  // (in this computer's view, which on a joined computer also shows what an earlier send left in its queue: the Hub is looked at)
        return Copy::kThere;
      }
      if (const auto told = before.entries.find(to); told != before.entries.end() && told->second.gone_at) return Copy::kThere;
      if (const auto here = in_nodes.find(to); here != in_nodes.end()) return here->second ? Copy::kThere : Copy::kComes;
      if (const auto next = now.removals.find(to); next != now.removals.end()) {
        removal = next;
        continue;
      }
      if (now.set_aside.count(to)) return Copy::kComes;
      if (!listed_profiles.count(removal->second.to_profile)) return now.library.count(removal->second.to_profile) ? Copy::kComes : Copy::kThere;
      return now.covered.empty() || now.covered.count(removal->second.to_profile) ? Copy::kLost : Copy::kComes;
    }
    return Copy::kLost;  // (a circle: nothing makes one)
  };
  std::set<std::string> waits;  // the things that wait for their copy, and what holds them on the Hub: gone, it would hide them
  if (now.removals_noted) {
    for (const auto& [id, removal] : now.removals) {
      if (removal.to.empty() || copy_of(id) != Copy::kComes) continue;
      std::string at = id;
      for (size_t step = 0; at != "root" && at != "trash" && step <= before.entries.size() + (hub_parents ? hub_parents->size() : 0) + 1; ++step) {
        waits.insert(at);
        if (const auto marked = now.removals.find(at); marked != now.removals.end()) plan.held_back.insert(marked->second.marker);
        std::string up;
        if (!view.Parent(at, &up)) break;
        at = StripFav(up);
      }
    }
  }
  std::vector<std::string> dropped_now;
  std::vector<std::string> in_place;  // what the browser does not have there and nobody removed: it stays where the Hub has it
  std::set<std::string> dropped_set;
  std::set<std::string> with_copies;  // the moved things whose copy is looked for on the Hub before they go (PublishNow: `copies`), and what holds them there
  for (const auto& [id, e] : before.entries) {
    if (after.entries.count(id) || e.gone_at) continue;
    if (plan.opened.count(id)) continue;  // a pin that became this device's open tab: moved, the same node (PlanOpenTabs), and no longer the record's pin
    // A pin that another computer unpinned (it is that computer's open tab now: SPEC 6.10) is not this device's to throw away, and the browser has lost it: the record lets go of it with no op,
    // and the apply side brings the Hub's row in as it does anything of another computer's.
    if (held.count(id) && in_scope(id)) {
      plan.released.insert(id);
      if (const std::string marker = now.removals_noted ? MarkerOf(now, id) : std::string(); !marker.empty()) plan.carried_out.insert(marker);  // (unpinned: it is the other computer's open tab now)
      continue;
    }
    if (held.count(id) || own_held.count(id) || !in_scope(id)) {  // (an open tab, another computer's or this one's, is not the browser's to drop or trash)
      after.entries[id] = e;
      continue;
    }
    if (waits.count(id)) {
      after.entries[id] = e;
      continue;
    }
    if (const auto moved = now.removals.find(id); now.removals_noted && moved != now.removals.end() && !moved->second.to.empty()) {
      // The old thing goes only as this computer last told it: what somebody has changed there since (a name, another place) is not in the copy. It stays then, beside the copy, and comes back here.
      const auto there = hub ? hub->find(id) : std::map<std::string, HubNode>::const_iterator();
      const bool changed = hub && there != hub->end() && !view.HiddenUnder(id, std::set<std::string>()) && ChangedElsewhere(e, there->second, *hub, places ? places->Above(before, StripFav(e.parent), e.owner) : std::string());
      std::string made;
      if (changed || copy_of(id, &made) == Copy::kLost) {
        plan.released.insert(id);
        continue;
      }
      if (!made.empty()) {
        plan.copies.emplace(id, made);
        // The page that a phone saved for the old pin goes to the new one, when it is still a pin of the same page and has none of its own. Before the old one goes: that is always in a later command.
        const auto copy_there = hub ? hub->find(made) : std::map<std::string, HubNode>::const_iterator();
        if (const auto copy = after.entries.find(made); hub && there != hub->end() && !there->second.capture.empty() && copy != after.entries.end() && copy->second.type == "pin" &&
            (copy_there == hub->end() || copy_there->second.capture.empty()) && StringOf(ObjectOf(there->second.content), "url") == StringOf(ObjectOf(copy->second.content), "url")) {
          Json op = Json::MakeObject();
          op.Set("op", "node.setCapture");
          op.Set("id", made);
          op.Set("capture", ParseJson(there->second.capture));
          ops.push_back(std::move(op));
        }
        std::string at = id;
        while (with_copies.insert(at).second && view.Parent(at, &at)) at = StripFav(at);
      }
    }
    // A Profile with no window says nothing of what it merely lacks (its read may be behind): only a removal with its own note goes, and the record keeps everything else exactly as it was.
    // Nor does one that is only listed, or left out of this send altogether, wherever the record has the thing (a page that was in a Space that has gone to another Profile since). A deleted Profile is covered, with nothing in it.
    const bool not_read = now.windowless.count(e.owner) || (now.removals_noted && !e.owner.empty() && !now.covered.empty() && !now.covered.count(e.owner) && !now.emptied.count(e.owner));
    if (not_read && RemovalOf(now, id, e).empty()) {
      after.entries[id] = e;
      continue;
    }
    // The browser has it (an address the Hub does not take, a folder that is not there): it was not removed, and the Hub keeps what it was last given.
    if (refused.count(id) || still_pinned.count(id)) {
      after.entries[id] = e;
      in_place.push_back(id);
      continue;
    }
    // (What the Hub already has in the Trash, or no longer has, is the Hub's removal that the browser took: nothing to bring back, and it is dropped here as ever.)
    const bool the_hubs_removal = now.removals_noted && view.known() && (!view.Parent(id, &ignored) || view.HiddenUnder(id, std::set<std::string>()));
    bool lost = LostNode(now, id, e);
    // A Profile whose last Space the person deleted and that has no window only lets the snapshot speak for it: each Space needs evidence of its own (a marker, or the note of the deleted last Space),
    // and what is in a Space that has it goes with it. A Space the record has and nothing names was lost, and so is what is in it.
    if (now.removals_noted && !lost && now.emptied.count(e.owner) && !now.covered.count(e.owner) && (e.type == "pin" || e.type == "folder" || e.type == "space") && RemovalOf(now, id, e).empty()) {
      bool evidence = false;
      std::string at = id;
      for (size_t step = 0; step <= before.entries.size() && !evidence; ++step) {
        const auto up = before.entries.find(at);
        if (up == before.entries.end() || up->second.type == "profile") break;
        evidence = !RemovalOf(now, at, up->second).empty();
        at = OwnerOf(up->second.parent);
      }
      lost = !evidence;
    }
    if (listed_profiles.count(e.owner) && lost && !the_hubs_removal) {  // (a Profile that is not listed any more was deleted: it takes its pins)
      plan.released.insert(id);
      in_place.push_back(id);
      continue;
    }
    // A removal that cannot be carried is refused before anything is planned, and its marker stays: a container without the Hub's tree (nothing is then known of what is in it), an id that cannot be a mark,
    // a Profile whose Hub id is not certain.
    if (now.removals_noted) {
      if (const std::string marker = MarkerOf(now, id); !marker.empty()) {
        std::string why;
        if ((e.type == "space" || e.type == "folder") && (!hub || hub->empty() || !view.known())) why = "NO_HUB_TREE";
        if (!why.empty()) {
          plan.refused[marker] = why;
          after.entries[id] = e;
          continue;
        }
      }
    }
    dropped_now.push_back(id);
    dropped_set.insert(id);
  }
  // A Profile whose last Space the person deleted (PublishSnapshot::emptied, not covered; or any Profile, for what the record holds in a Space of removed_spaces) speaks only for what is, on the Hub NOW, in a Space that goes with it. The record's place for an item is where the browser last
  // told the Hub it was: a phone may have moved it since (a pin promoted to the Profile's Favorites, or into another Space or Profile), and an item that now lives outside the removed Space is never trashed. With the
  // Hub's tree unknown nothing of such a Profile is trashed or let go (the record keeps it for the next look).
  {
    const auto emptied_only = [&](const std::string& owner) { return now.emptied.count(owner) > 0 && now.covered.count(owner) == 0; };
    // The record puts the item in (or is) a Space the person deleted as their Profile's last.
    const auto recorded_in_removed = [&](const std::string& id) {
      std::string at = id;
      for (size_t step = 0; step <= before.entries.size(); ++step) {
        const auto known = before.entries.find(at);
        if (known == before.entries.end() || known->second.type == "profile") return false;
        if (known->second.type == "space") {
          const auto named = now.removed_spaces.find(at);
          return named != now.removed_spaces.end() && named->second == OwnerOf(known->second.parent);
        }
        at = OwnerOf(known->second.parent);
      }
      return false;
    };
    const auto in_dropped_space = [&](const std::string& id) {
      std::string at = id;
      for (size_t step = 0; step <= before.entries.size() + after.entries.size() + 2; ++step) {
        const auto known = before.entries.find(at);
        if (known != before.entries.end() && known->second.type == "space") return dropped_set.count(at) > 0;
        if (known != before.entries.end() && known->second.type == "profile") return false;
        std::string up;
        if (!view.Parent(at, &up) || up == "trash" || up == "root") return false;
        at = StripFav(up);
        if (up.rfind("fav:", 0) == 0) return false;  // in a Profile's Favorites: the Profile's, not a Space's
      }
      return false;
    };
    std::vector<std::string> outside, unknown;
    for (const std::string& id : dropped_now) {
      if (now.removals_noted && now.removals.count(id)) continue;  // an own marker decides: the older notes protect only what has none
      if (!emptied_only(before.entries.at(id).owner) && !recorded_in_removed(id)) continue;
      if (!view.known()) unknown.push_back(id);
      else if (!in_dropped_space(id)) outside.push_back(id);
    }
    for (const std::string& id : unknown) {
      dropped_set.erase(id);
      after.entries[id] = before.entries.at(id);  // as the record has it: looked at again next time
    }
    for (const std::string& id : outside) {
      dropped_set.erase(id);
      plan.released.insert(id);  // not this deletion's to throw away: it is outside the removed Space now
    }
    std::erase_if(dropped_now, [&](const std::string& id) { return !dropped_set.count(id); });
  }
  // A "home-<profile>" the browser stops listing is not trashed on the browser's own initiative: an older build made it up for a Profile with no Space, and it stopped claiming it (an upgrade, a first real Space of
  // its own). Whatever another device put in or on it stays live on the Hub, and the record lets go of it. Only a Space of the browser's that is BOUND to that id (PublishSnapshot::bound_homes: the host's id
  // binding) and that the person deleted goes to the Trash, by the ordinary rules; so does one named in `removed_spaces` for this Profile (the last Space deleted).
  {
    std::vector<std::string> stopped;
    for (const std::string& id : dropped_now) {
      const Published::Entry& e = before.entries.at(id);
      if (e.type != "space" || id != "home-" + e.parent || now.bound_homes.count(id)) continue;
      const auto named = now.removed_spaces.find(id);
      if (named != now.removed_spaces.end() && named->second == e.parent) continue;
      stopped.push_back(id);
    }
    // The whole of what the record has under such a Home is let go with it: a folder of the older build's, and a pin in the folder, may have had a phone's pin put in since, which would go to the Trash with them.
    std::set<std::string> homes(stopped.begin(), stopped.end());
    for (const std::string& id : dropped_now) {
      std::string at = id;
      for (size_t step = 0; step <= before.entries.size() && !homes.count(id); ++step) {
        const auto known = before.entries.find(at);
        if (known == before.entries.end() || known->second.type == "profile") break;
        at = OwnerOf(known->second.parent);
        if (homes.count(at)) {
          stopped.push_back(id);
          break;
        }
      }
    }
    for (const std::string& id : stopped) {
      dropped_set.erase(id);
      plan.released.insert(id);
    }
    std::erase_if(dropped_now, [&](const std::string& id) { return !dropped_set.count(id); });
  }
  // A folder the browser dropped may hold, on the Hub, what the browser never had in it: a page a phone added while this computer was offline (apply.cc does not make it: its folder is
  // gone here), or one moved in there. To trash the folder would take that with it, unseen, and no answer to a question about a removal covered it. So such a folder stays, with the
  // dropped folders above it, and apply.h brings it back with what is left in it: what the person did remove still goes, each on its own. A folder with no page in it keeps nothing, and a
  // Space or a Profile the person deletes takes everything it has on the Hub (apply_test: a Profile's last Space deleted with a phone's pin).
  if (view.known()) {
    std::set<std::string> folders, staying;
    // What holds one of those on the Hub stays too, a Space as well as a folder: to trash it would take the pin along. (The person's own deletion of a Space or folder names its pins as removed.)
    for (const std::string& id : in_place) {
      std::vector<std::string> above;
      std::string at = id;
      for (size_t step = 0; step <= hub_parents->size() + 1; ++step) {
        std::string up;
        if (!view.Parent(at, &up) || up == "trash") break;
        if (up == "root") {
          staying.insert(above.begin(), above.end());
          break;
        }
        at = StripFav(up);
        if (dropped_set.count(at)) above.push_back(at);
      }
    }
    for (const std::string& id : dropped_now) {
      // (A host that notes removals does not leave a folder or Space for what it holds that was never here: that is moved out of it, below.)
      if (!now.removals_noted && before.entries.at(id).type == "folder") folders.insert(id);
    }
    if (!folders.empty()) {
      for (const auto& [id, parent] : *hub_parents) {
        if (dropped_set.count(id) || plan.opened.count(id)) continue;  // the person's own removal, or a pin that is this device's open tab now
        if (hub) {
          if (const auto node = hub->find(id); node != hub->end() && node->second.type == "folder") continue;
        }
        std::vector<std::string> above;  // the dropped folders it is in
        std::string at = id;
        for (size_t step = 0; step <= hub_parents->size() + 1; ++step) {
          std::string up;
          if (!view.Parent(at, &up) || up == "trash") break;
          if (up == "root") {  // live
            staying.insert(above.begin(), above.end());
            break;
          }
          at = StripFav(up);
          if (folders.count(at)) above.push_back(at);
          else if (dropped_set.count(at)) break;  // in a Space or Profile that goes
        }
      }
    }
    for (const std::string& id : staying) {
      if (now.removals_noted && now.removals.count(id)) continue;  // (a marked container is trashed all the same: what is still in it is an orphan, and is moved out)
      dropped_set.erase(id);
      plan.released.insert(id);
    }
    std::erase_if(dropped_now, [&](const std::string& id) { return !dropped_set.count(id); });
  }
  // Each thing the person deletes is trashed on its own, with its own mark, contents first and the container last (removals-own-mark.md, point 1): nothing is deleted by being inside something.
  if (now.removals_noted) {
    const auto depth = [&](std::string id) {
      size_t d = 0;
      for (; d <= before.entries.size() && before.entries.count(id); ++d) id = before.entries.at(id).parent;
      return d;
    };
    std::stable_sort(dropped_now.begin(), dropped_now.end(), [&](const std::string& x, const std::string& y) { return depth(x) > depth(y); });
  }
  const uint64_t generation = before.generation + (dropped_now.empty() ? 0 : 1);
  after.generation = generation;
  for (const auto& [id, e] : before.entries) {
    if (after.entries.count(id) || !e.gone_at) continue;
    after.entries[id] = e;  // dropped before, still there
    if (const auto back = plan.revived.find(id); back != plan.revived.end()) {  // or brought back with what it was dropped with
      after.entries[id].gone_at = 0;
      after.entries[id].owner = back->second;
    }
  }
  std::set<std::string> carried;  // the nodes whose removal this plan carries out (or finds carried out)
  for (const std::string& id : dropped_now) {
    Published::Entry kept = before.entries.at(id);
    kept.gone_at = generation;
    const std::string removal = now.removals_noted ? RemovalOf(now, id, kept) : std::string();
    kept.mark = removal;
    kept.mark_done = false;
    const std::string from = RemovedFrom(now, id, kept);  // the Profile the deletion was made from
    const std::string mark = mark_of(removal, from);
    carried.insert(id);
    if (view.known()) {
      std::string actual;
      if (!view.Parent(id, &actual)) {  // the Hub does not have it any more (purged), or never did: nothing to trash, nothing to move out later
        if (kept.deleted_profile) after.entries[id] = std::move(kept);  // a Profile the person deleted is still PurgeNow's to see to the end: the journal may hold some of it yet
        continue;
      }
      // Nothing that belongs to another Profile is thrown away: what a phone has moved under a Profile that stays is that Profile's now.
      const std::string there = view.LiveProfile(id);
      if (!there.empty() && there != from && !dropped_set.count(there)) {
        plan.released.insert(id);
        carried.erase(id);  // (protected: its marker is reported as kept)
        continue;
      }
      // Hidden already when its chain in the Hub (after this plan's moves) reaches the Trash or a node dropped in this very plan, which this plan trashes or finds hidden: not by what
      // the record says was dropped earlier, since a phone may have brought that back.
      // A marked thing is trashed on its own, whatever it is inside; an unmarked one only when nothing above it goes already.
      // (One that is directly in the Trash without a mark, because an older version trashed it again, is given its own mark: the person's deletion of it, and the end of its marker.)
      const bool wiped = !mark.empty() && actual == "trash" && hub && hub->count(id) && !IsRemovalPos(hub->at(id).pos);
      if (!mark.empty() ? (actual != "trash" || wiped) : !view.HiddenUnder(id, dropped_set)) {
        trash_now(id, mark);
      }
    } else {
      trash_now(id, mark);
    }
    after.entries[id] = std::move(kept);
  }
  for (const auto& [id, mark] : splits_to_trash) {
    trash_now(id, mark);
    carried.insert(id);
  }
  // What each marker came to (PublishPlan::carried_out, ::kept): the thing is in the Trash or gone, or it stays.
  if (now.removals_noted) {
    std::set<std::string> in_browser_as_page;  // (a node of the snapshot that is not an open tab: a pin that was unpinned is a tab under its own id)
    for (const PublishNode& n : now.nodes) if (n.type != "tab") in_browser_as_page.insert(n.id);
    for (const auto& [id, removal] : now.removals) {
      const std::string& marker = removal.marker;
      if (plan.held_back.count(marker)) continue;  // (also of a copy that was never told and has moved on: what it was made from asks for it)
      if (carried.count(id)) {
        plan.carried_out.insert(marker);
      } else if (plan.released.count(id)) {
        plan.kept.insert(marker);
      } else if (const auto known = before.entries.find(id); known != before.entries.end() && known->second.gone_at && !index.count(id)) {
        plan.carried_out.insert(marker);  // dropped by an earlier plan
      } else if (!removal.to.empty() && known == before.entries.end() && view.known() && view.Parent(id, &ignored) && !view.HiddenUnder(id, std::set<std::string>())) {
        plan.kept.insert(marker);  // (moved, and there though the record does not know it: it stays)
      } else if (view.known() && !in_browser_as_page.count(id) && (!view.Parent(id, &ignored) || view.HiddenUnder(id, std::set<std::string>()) || held.count(id) || own_held.count(id) || plan.opened.count(id))) {
        plan.carried_out.insert(marker);  // the thing is in the Trash or gone, or is a device's open tab (an unpinned pin): also when the record has no entry for it
      }
    }
    for (const std::string& marker : plan.carried_out) plan.kept.erase(marker);
  }
  EraseDroppedProfiles(&after);

  // 6. Commands, each at most 256 ops and (with what the core adds to a command) under the 128 KiB a command may be. A command has one actor, so the pins an import made are
  // created last, in commands of their own: nothing goes under a pin and each carries its position, so the rest keeps its order and a large import is not cut at every
  // folder.
  std::vector<size_t> order;
  order.reserve(ops.size());
  for (size_t i = 0; i < ops.size(); ++i) {
    if (!imports.count(i)) order.push_back(i);
  }
  order.insert(order.end(), imports.begin(), imports.end());
  // What waits for a look at the Hub goes last, with the containers it is in, so that nothing else waits with it.
  std::stable_partition(order.begin(), order.end(), [&](size_t i) { return StringOf(ops[i], "op") != "node.trash" || !with_copies.count(StringOf(ops[i], "id")); });
  plan.ops = ops.size();
  const size_t budget = kMaxCommandBytes - 4096;
  Json list = Json::MakeArray();
  size_t bytes = 0;
  bool importing = false;  // who the command being filled is by
  const bool stamp = (tab_ops || !plan.forgot.empty()) && now.now_ms > 0;  // open tabs show when their device last changed them (SPEC 6.10): the commands that carry them say when
  // A command never closes (tab.close) a node and then makes a node under that id again (REMOVED_IN_COMMAND, SPEC 6.10: the reducer refuses it, and a reader of the tree before and after a
  // command could not tell a removed and a made node from one that stayed): the op that would is the first of a new command. (The close-and-make-again of a row in a ring of full Spaces lands
  // here.) `removed`: the ids a tab.close in the command being filled took. (A tab.forget is the plan's only op when it is there: it makes nothing after it.)
  std::set<std::string> removed;
  auto flush = [&plan, &list, &bytes, &importing, &removed, stamp, &now]() {
    removed.clear();
    if (list.items().empty()) return;
    Json actor = Json::MakeObject();
    actor.Set("type", importing ? "import" : "user");
    actor.Set("name", "browser");
    Json command = Json::MakeObject();
    if (stamp) command.Set("at", now.now_ms);
    command.Set("actor", std::move(actor));
    command.Set("ops", std::move(list));
    plan.commands.push_back(std::move(command));
    list = Json::MakeArray();
    bytes = 0;
  };
  bool copies_apart = plan.copies.empty();
  for (const size_t i : order) {
    const size_t size = CanonicalJson(ops[i]).size() + 1;
    const bool from_import = imports.count(i) > 0;
    const std::string name = ops[i].Get("op") && ops[i].Get("op")->is_string() ? ops[i].Get("op")->as_string() : std::string();
    const Json* id = ops[i].Get("id");
    const bool makes_again = name == "node.create" && id && id->is_string() && removed.count(id->as_string()) > 0;
    if (!copies_apart && name == "node.trash" && id && id->is_string() && plan.copies.count(id->as_string())) {
      flush();
      copies_apart = true;
    }
    if (!list.items().empty() && (from_import != importing || list.items().size() >= kMaxPublishOps || bytes + size > budget || makes_again)) flush();
    importing = from_import;
    if (name == "tab.close" && id && id->is_string()) removed.insert(id->as_string());
    list.Push(std::move(ops[i]));
    bytes += size;
  }
  flush();
  LetGoOfOwed(&after, hub_parents, &now);
  plan.after = std::move(after);
  return plan;
}

Published AdoptBrowserForms(const PublishSnapshot& now, const Published& record) {
  try {
    if (std::none_of(record.entries.begin(), record.entries.end(), [](const auto& entry) { return entry.second.adopt != 0 && !entry.second.gone_at; })) return record;
    const PublishPlan plan = PlanPublish(now, record, "adopt0", nullptr);
    Published out = record;
    for (auto& [id, e] : out.entries) {
      if (!e.adopt || e.gone_at) continue;
      const auto settled = plan.after.entries.find(id);
      // Not in the browser now, or not looked at (a Profile this snapshot does not speak for: the plan copies its entries as they are, flag and all): left for later.
      if (settled == plan.after.entries.end() || settled->second.gone_at || settled->second.type != e.type || settled->second.adopt) continue;
      if (e.adopt & 1) e.seen_meta = settled->second.seen_meta;
      if (e.adopt & 2) {
        e.seen_content = settled->second.seen_content;
        e.named = settled->second.named;
      }
      e.adopt = 0;
    }
    return out;
  } catch (...) {
    return record;
  }
}

namespace {

// The answer as JSON, or null when it is not an object with "ok": true.
Json AnswerOf(const std::string& text) {
  try {
    Json answer = ParseJson(text);
    const Json* ok = answer.Get("ok");
    if (answer.is_object() && ok && ok->is_bool() && ok->as_bool()) return answer;
  } catch (const ProtocolError&) {
  }
  return Json();
}

// 6 characters of 0-9a-z from the device's id, the same for the same device: positions made here are told from another device's by it (SPEC 5).
std::string SuffixFromDevice(const std::string& device) {
  std::string out;
  for (char c : device) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')) out += c;
    if (out.size() == 6) break;
  }
  while (out.size() < 4) out += '0';
  return out;
}

// The ids the Hub's tree keeps as tombstones (SPEC 6.4).
std::set<std::string> Tombstones(const Json& tree) {
  std::set<std::string> out;
  const Json* state = tree.Get("state");
  const Json* list = state ? state->Get("tombstones") : nullptr;
  if (!list || !list->is_array()) return out;
  for (const Json& id : list->items()) {
    if (id.is_string()) out.insert(id.as_string());
  }
  return out;
}


// Where a command the Hub has accepted put things: the tree read for a send, with the send's own earlier commands on it.
void Follow(std::map<std::string, HubNode>* at, const Json& command) {
  for (const Json& op : command.Get("ops")->items()) {
    const std::string name = StringOf(op, "op"), id = StringOf(op, "id");
    if (name == "node.create") {
      (*at)[id].type = StringOf(op, "type");
      (*at)[id].parent = StringOf(op, "parent");
    } else if (name == "node.move") {
      (*at)[id].parent = StringOf(op, "parent");
    } else if (name == "node.trash") {
      (*at)[id].parent = "trash";
    } else if (name == "node.purge") {
      at->erase(id);
    }
  }
}

// What a send gives the Hub with a command that trashes folders (DesktopHub "command": "foldersHold"): the ids that may be in them when it does, which are what `read` shows
// there, the tree read for this send with its accepted commands followed. What the send has moved elsewhere is not among them: a phone may have moved it in since. Null when
// the command trashes no folder.
Json FoldersHold(const Json& command, const std::map<std::string, HubNode>& read) {
  std::set<std::string> folders;
  for (const Json& op : command.Get("ops")->items()) {
    if (StringOf(op, "op") != "node.trash") continue;
    if (const auto node = read.find(StringOf(op, "id")); node != read.end() && node->second.type == "folder") folders.insert(node->first);
  }
  if (folders.empty()) return Json();
  std::set<std::string> held;
  for (const auto& [id, node] : read) {
    std::string at = node.parent;
    for (size_t step = 0; step <= read.size(); ++step) {
      if (folders.count(at)) {
        held.insert(id);
        break;
      }
      const auto up = read.find(at);
      if (up == read.end()) break;
      at = up->second.parent;
    }
  }
  Json out = Json::MakeArray();
  for (const std::string& id : held) out.Push(Json(id));
  return out;
}

}  // namespace

// Why a "sync" did not do all of it ("" when it did). The Hub answers ok when it did what it could and says "complete": false when something is left (a send it did not accept, a journal entry it cannot read yet).
static std::string SyncFailure(const std::string& text) {
  const Json answer = AnswerOf(text);
  if (!answer.is_null()) {
    const Json* complete = answer.Get("complete");
    return complete && complete->is_bool() && !complete->as_bool() ? "SYNC_FAILED:INCOMPLETE" : std::string();
  }
  std::string code = "UNKNOWN";
  try {
    const Json refusal = ParseJson(text);  // kept in a variable: a member of a temporary is freed with it
    const Json* e = refusal.Get("error");
    if (e && e->is_string()) code = e->as_string();
  } catch (const ProtocolError&) {
  }
  return "SYNC_FAILED:" + code;
}

PublishResult PublishNow(const PublishSnapshot& given, const std::string& record_text, const std::string& pos_suffix, const HubCall& call, const PublishActor* actor, int64_t now_ms) {
  PublishSnapshot snapshot = given;  // (this send's own device id and clock go in the copy)
  PublishResult result;
  result.record = record_text;
  try {
    // Without the record the browser's whole state would be set over whatever a phone has changed since the last send.
    if (!Published::Readable(record_text)) {
      result.error = "RECORD_UNREADABLE";
      return result;
    }
    const Published before = Published::Parse(record_text);
    EndDoneMarkers(&snapshot, before, &result.carried_out);
    std::string suffix = pos_suffix;
    // The device's id is asked for when the position suffix is, and also whenever the snapshot has none: the Hub's rows are told apart by it (publisher.h: PublishSnapshot::device), and the
    // label is written under it.
    const bool tabs_in_play = snapshot.open_tabs || before.shared || !before.tabs.empty() || !before.label.empty();
    if (suffix.empty() || snapshot.device.empty()) {
      const Json status = AnswerOf(call("status", "{}"));
      const Json* device = status.Get("device");
      const std::string id = device && device->is_string() ? device->as_string() : std::string();
      if (suffix.empty()) suffix = SuffixFromDevice(id);
      if (snapshot.device.empty()) snapshot.device = id;
    }
    if (tabs_in_play && now_ms > 0) snapshot.now_ms = now_ms;
    const Json tree = AnswerOf(call("tree", "{}"));
    // Without the Hub's tree nothing that the Hub may have since changed can be sent over it: a rewrite would drop a snooze a phone set, and a trash would take a page a phone has moved
    // to another Profile. With nothing in the record there is nothing of the kind to do harm to (the creates the Hub has already are refused). What waits to be delivered still goes.
    if (tree.is_null() && (!before.entries.empty() || !before.tabs.empty() || before.shared)) {
      call("sync", "{}");
      result.error = "HUB_UNREADABLE_TREE";
      return result;
    }
    // A tree that cannot be read is no tree: the plan is made without it, and the record is not advanced afterwards.
    const std::map<std::string, std::string> parents = tree.is_null() ? std::map<std::string, std::string>() : HubParents(tree);
    const std::map<std::string, HubNode> nodes = tree.is_null() ? std::map<std::string, HubNode>() : HubNodes(tree);
    std::set<std::string> purged = tree.is_null() ? std::set<std::string>() : Tombstones(tree);
    // The id of an open tab of a computer that is no longer in the vault is as good as purged: nobody can write that row, so a pin that has the id here gets another.
    if (snapshot.removals_noted && !tree.is_null()) {
      const RemovalEvidence evidence = RemovalEvidenceOf(tree);
      for (const auto& [id, node] : nodes) if (evidence.LeftBehind(node.held_device)) purged.insert(id);
    }
    // What the Hub has under devices/<this device>: the label's delivery and an opt-out are decided by the Hub's word (publisher.h: PlanPublish).
    const std::string hub_label = tree.is_null() ? std::string() : HubDeviceLabel(tree, snapshot.device);
    // A Profile of which the record, the ids or the preferences are lost or old says nothing until a window has settled it (UnsettledProfiles): the apply round of one that has a window is asked for.
    const std::set<std::string> unsettled = UnsettledProfiles(snapshot, before, nodes);
    bool settle_owed = false;
    for (const std::string& profile : unsettled) settle_owed = settle_owed || (snapshot.covered.count(profile) && !snapshot.windowless.count(profile));
    PublishPlan plan;
    if (LeaveOut(&snapshot, unsettled)) {
      plan = PlanPublish(snapshot, before, suffix, tree.is_null() ? nullptr : &parents, nodes.empty() ? nullptr : &nodes, &purged, tree.is_null() ? nullptr : &hub_label);
    } else {
      plan.after = before;  // (there is nothing left to speak for: what waits in the outbox still goes)
    }
    result.skipped = plan.skipped.size();
    for (const PublishSkip& skip : plan.skipped) {
      if (skip.reason != "PURGED") continue;
      const bool profile = std::any_of(snapshot.nodes.begin(), snapshot.nodes.end(), [&skip](const PublishNode& n) { return n.id == skip.id && n.type == "profile"; });
      (profile ? result.purged_profiles : result.purged_ids).push_back(skip.id);
    }
    result.apply_owed = settle_owed || plan.apply_owed || !plan.sent_content.empty() || !plan.sent_meta.empty() || !plan.released.empty() || OwesARound(plan.after);
    // A phone's page that arrives in a folder between the reading of the tree and the Trash of the folder would go with it, unseen. So the Hub of this computer is told what
    // the folders held, and refuses the command ("CHANGED") when one holds more: the next send reads the tree again and keeps that folder (PlanPublish). A computer whose Hub
    // is elsewhere cannot ask this of it: the protocol has no such condition (docs/design/mac-to-mac-sync.md).
    std::map<std::string, HubNode> followed = nodes;
    bool copies_seen = plan.copies.empty();
    for (const Json& planned : plan.commands) {
      Json command = planned;
      // The first command that trashes something which was moved: its copy is on the Hub by now, or nothing of this command or a later one is sent. (The Hub can take a command and refuse an operation in it, when it is
      // full.) The next send tries again.
      const auto trashes_moved = [&](const Json& op) { return StringOf(op, "op") == "node.trash" && plan.copies.count(StringOf(op, "id")) > 0; };
      if (const auto& planned_ops = planned.Get("ops")->items(); !copies_seen && std::any_of(planned_ops.begin(), planned_ops.end(), trashes_moved)) {
        if (const std::string failed = SyncFailure(call("sync", "{}")); !failed.empty()) {
          result.error = failed;
          break;
        }
        const Json view_now = AnswerOf(call("confirmedTree", "{}"));  // (what the Hub has: on a joined computer the tree also shows what is still in its own queue)
        const std::map<std::string, HubNode> now_there = view_now.is_null() ? std::map<std::string, HubNode>() : HubNodes(view_now);
        copies_seen = std::all_of(plan.copies.begin(), plan.copies.end(), [&](const auto& copy) { return now_there.count(copy.second) > 0; });
        if (!copies_seen) {
          result.error = "COPY_NOT_TAKEN";
          break;
        }
      }
      if (actor) {
        Json named = Json::MakeObject();
        named.Set("type", actor->type);
        if (!actor->name.empty()) named.Set("name", actor->name);
        command.Set("actor", std::move(named));
      }
      Json args = Json::MakeObject();
      args.Set("command", command);
      if (Json held = FoldersHold(command, followed); !held.is_null()) args.Set("foldersHold", std::move(held));
      const std::string text = call("command", CanonicalJson(args));
      if (AnswerOf(text).is_null()) {
        std::string code = "UNKNOWN";
        try {
          const Json refusal = ParseJson(text);  // kept in a variable: a member of a temporary is freed with it
          const Json* e = refusal.Get("error");
          if (e && e->is_string()) code = e->as_string();
        } catch (const ProtocolError&) {
        }
        result.error = "COMMAND_REFUSED:" + code;
        break;
      }
      result.ops += command.Get("ops")->items().size();
      Follow(&followed, command);
    }
    // The Hub delivers each change as it is made, and when it cannot (its store refuses) the change waits in its outbox for the next write, which may not come: a phone reads what the Hub
    // delivered, not what it holds. So what is left is delivered here, every pass (a pass with no ops too, which is how an earlier failure is retried), and a pass that could not is an
    // error: the record is still kept, the changes being durable, and the next pass tries again.
    {
      const std::string failed = SyncFailure(call("sync", "{}"));
      if (result.error.empty()) result.error = failed;
    }
    // Whatever went through counts, so the commands that did are not sent again; the tree read now says what the Hub took.
    const Json after = AnswerOf(call("tree", "{}"));
    const std::string label_after = after.is_null() ? std::string() : HubDeviceLabel(after, snapshot.device);
    Published kept = Confirm(plan, before, after.is_null() ? std::map<std::string, HubNode>() : HubNodes(after), after.is_null() ? nullptr : &label_after);
    // What the markers came to (removals-own-mark.md, point 7), as the Hub's CONFIRMED state shows it: a marker ends when its own thing is directly in the Trash with a mark, or purged, or closed as a tab, or
    // this computer's own open tab; or when the thing is there again; or when it was never told to the Hub and nothing of it waits in the outbox (the view has none of it either). It is protected, and
    // ends as kept, when it is another device's open tab now, or in a Profile somebody else moved it to (plan.kept). A thing that is only hidden inside somebody else's container is not carried out: it still
    // gets its own trash. A refused marker stays.
    if (snapshot.removals_noted && !after.is_null()) {
      const std::map<std::string, HubNode> shown = HubNodes(after);
      const RemovalEvidence evidence = RemovalEvidenceOf(after);
      const std::map<std::string, HubNode> confirmed = evidence.known ? HubNodes(AnswerOf(call("confirmedTree", "{}"))) : shown;
      std::set<std::string> in_browser;  // (a node of the snapshot that is not an open tab: a pin that was unpinned is a tab under its own id)
      for (const PublishNode& n : snapshot.nodes) if (n.type != "tab") in_browser.insert(n.id);
      for (const auto& [id, removal] : snapshot.removals) {
        if (plan.refused.count(removal.marker) || plan.held_back.count(removal.marker)) continue;
        switch (ConfirmedEnd(removal, id, confirmed, shown, evidence, in_browser, before.entries.count(id) > 0, snapshot.device)) {
          case MarkerEnd::kCarriedOut: result.carried_out.insert(removal.marker); break;
          case MarkerEnd::kKept: result.kept.insert(removal.marker); break;
          case MarkerEnd::kOpen: break;
        }
      }
    }
    // What the plan itself found protected is kept too (the union: neither overwrites the other).
    result.kept.insert(plan.kept.begin(), plan.kept.end());
    // The marker of a copy that the Hub was never told of stays while another one that is not over still points to it (PublishSnapshot::Removal::to, ::awaited): it is what says that the person deleted the copy, or where
    // it went. Looked at until nothing changes: a page may have gone through many Profiles.
    std::set<std::string> held_for_others;
    if (std::any_of(snapshot.removals.begin(), snapshot.removals.end(), [&](const auto& removal) { return !removal.second.to.empty() || snapshot.awaited.count(removal.first); })) {
      const auto over = [&](const std::string& marker) { return result.carried_out.count(marker) || result.kept.count(marker); };
      for (bool more = true; more;) {
        more = false;
        std::set<std::string> pointed = snapshot.awaited;
        for (const auto& [id, removal] : snapshot.removals) if (!removal.to.empty() && !over(removal.marker)) pointed.insert(removal.to);
        for (const auto& [id, removal] : snapshot.removals) {
          if (!pointed.count(id) || !over(removal.marker) || before.entries.count(id) || nodes.count(id)) continue;
          result.carried_out.erase(removal.marker);
          result.kept.erase(removal.marker);
          held_for_others.insert(removal.marker);
          more = true;
        }
      }
    }
    if (!after.is_null()) {
      NoteDoneMarkers(snapshot, result.carried_out, result.kept, HubNodes(after), &kept);
      // Every Profile but those: a send may have said something of one that is only listed too (a Space deleted or renamed there).
      std::set<std::string> known;
      for (const PublishNode& n : snapshot.nodes) if (n.type == "profile" && !unsettled.count(n.id)) known.insert(n.id);
      NoteStamps(snapshot, known, &kept);
    }
    // Nothing learned (or nothing changed): the text that was given, byte for byte.
    result.record = kept.Serialize() == before.Serialize() ? record_text : kept.Serialize();
    result.changed = result.record != record_text;
    result.waiting = plan.waiting;
    result.waiting.insert(unsettled.begin(), unsettled.end());
    result.held_back = plan.held_back;
    result.held_back.insert(held_for_others.begin(), held_for_others.end());  // (they wait for something that no send can bring: nothing is owed for them)
    for (const auto& [id, removal] : snapshot.removals)
      if (!removal.to.empty() && !snapshot.removals.count(removal.to) && plan.held_back.count(removal.marker)) result.waiting.insert(removal.to_profile);  // (what is to be opened)
    for (const std::string& marker : result.carried_out) result.kept.erase(marker);
    result.refused = plan.refused;
  } catch (...) {
    result.error = "INTERNAL";
  }
  return result;
}

PublishSnapshot SnapshotOfProfiles(const PublishSnapshot& snapshot, const std::set<std::string>& profiles) {
  PublishSnapshot out;
  out.keep_profile_places = snapshot.keep_profile_places;
  out.pins_kept = snapshot.pins_kept;
  out.removed_pins = snapshot.removed_pins;  // (ids of pins: only those of the Profiles this publish speaks for are looked at)
  out.displaced = snapshot.displaced;
  out.stand_in_spaces = snapshot.stand_in_spaces;
  out.removals_noted = snapshot.removals_noted;
  out.removals = snapshot.removals;  // (by Hub id, whatever Profile the record names for it: a Space that was moved and then deleted is found by it; the planner reads only those of nodes it speaks for)
  out.open_tabs = snapshot.open_tabs;
  out.device_name = snapshot.device_name;
  out.device_platform = snapshot.device_platform;
  out.device = snapshot.device;
  out.now_ms = snapshot.now_ms;
  out.stamps = snapshot.stamps;
  out.ids_number = snapshot.ids_number;
  out.library = snapshot.library;
  out.awaited = snapshot.awaited;
  out.set_aside = snapshot.set_aside;
  for (const PublishNode& n : snapshot.nodes) if (n.type == "profile") out.library.insert(n.id);  // (one that is left out is still in the library: a copy that was put in it is not told yet)
  for (const std::string& id : snapshot.no_open_tabs) if (profiles.count(id)) out.no_open_tabs.insert(id);
  for (const std::string& id : snapshot.windowless) if (profiles.count(id)) out.windowless.insert(id);
  for (const std::string& id : snapshot.emptied) if (profiles.count(id)) out.emptied.insert(id);
  // Only the deletions of the Profiles this publish speaks for: another Profile's deletion is that Profile's to send (it may be held back), and the planner reads the whole record.
  for (const auto& [space, owner] : snapshot.removed_spaces)
    if (profiles.count(owner)) out.removed_spaces.emplace(space, owner);
  for (const std::string& id : snapshot.bound_homes) if (id.rfind("home-", 0) == 0 && profiles.count(id.substr(5))) out.bound_homes.insert(id);
  std::map<std::string, const PublishNode*> by_id;
  for (const PublishNode& n : snapshot.nodes) by_id.emplace(n.id, &n);
  for (const PublishNode& n : snapshot.nodes) {
    std::string at = n.id;
    for (size_t step = 0; step <= snapshot.nodes.size() && !at.empty(); ++step) {
      if (profiles.count(at)) {
        out.nodes.push_back(n);
        break;
      }
      const auto up = by_id.find(at);
      if (up == by_id.end() || up->second->type == "profile") break;
      at = OwnerOf(up->second->parent);
    }
  }
  if (snapshot.covered.empty()) {
    out.covered = profiles;  // a snapshot that names nobody speaks for every Profile it lists: these
  } else {
    for (const std::string& id : snapshot.covered) if (profiles.count(id)) out.covered.insert(id);
  }
  return out;
}

PublishResult PublishNowIsolated(const PublishSnapshot& snapshot, const std::string& record_text, const std::string& pos_suffix, const HubCall& call, const PublishActor* actor,
                                 std::vector<std::string>* refused, int64_t now_ms) {
  PublishResult all = PublishNow(snapshot, record_text, pos_suffix, call, actor, now_ms);
  if (all.error.rfind("COMMAND_REFUSED", 0) != 0) return all;
  try {
    // The Profiles the send speaks for: the ones named, or (none named) every one it lists.
    std::vector<std::string> profiles;
    if (!snapshot.covered.empty()) {
      profiles.assign(snapshot.covered.begin(), snapshot.covered.end());
    } else {
      for (const PublishNode& n : snapshot.nodes) if (n.type == "profile") profiles.push_back(n.id);
    }
    if (profiles.size() < 2) return all;
    PublishResult total = all;  // (what the first attempt carried out before a command was refused stays: the record already says it is dropped)
    total.error.clear();
    total.held_back.clear();  // (a copy may be told after the turn of the Profile that waits for it: the host asks again)
    std::string record = all.record;
    size_t refusals = 0;
    for (const std::string& profile : profiles) {
      // Only what is in this Profile: the others' changes are not this send's to make.
      PublishResult one = PublishNow(SnapshotOfProfiles(snapshot, {profile}), record, pos_suffix, call, actor, now_ms);
      record = one.record;
      total.ops += one.ops;
      total.skipped += one.skipped;
      total.apply_owed = total.apply_owed || one.apply_owed;
      total.carried_out.insert(one.carried_out.begin(), one.carried_out.end());
      total.kept.insert(one.kept.begin(), one.kept.end());
      total.waiting.insert(one.waiting.begin(), one.waiting.end());
      total.refused.insert(one.refused.begin(), one.refused.end());
      total.purged_profiles.insert(total.purged_profiles.end(), one.purged_profiles.begin(), one.purged_profiles.end());
      total.purged_ids.insert(total.purged_ids.end(), one.purged_ids.begin(), one.purged_ids.end());
      if (one.error.rfind("COMMAND_REFUSED", 0) == 0) {
        ++refusals;
        if (refused) refused->push_back(profile);
        continue;
      }
      if (!one.error.empty()) {
        total.error = one.error;  // the Hub is not answering, or the record: not a Profile's fault, and the next send is the same
        break;
      }
    }
    total.record = record;
    total.changed = record != record_text;
    if (refusals == profiles.size()) total.error = all.error;  // every one is refused: nothing was isolated, and the error stands
    return total;
  } catch (...) {
    return all;
  }
}

// ---- What is known of a Profile ----

namespace {
std::string StretchOf(const std::string& mark) { return mark.substr(0, mark.rfind('.')); }
uint64_t CountOf(const std::string& mark) {
  const size_t dot = mark.rfind('.');
  uint64_t count = 0;
  for (size_t i = dot == std::string::npos ? mark.size() : dot + 1; i < mark.size(); ++i) count = count * 10 + static_cast<uint64_t>(mark[i] - '0');
  return count;
}
constexpr size_t kMaxStretches = 200;  // (one more for each run that changed something and wrote no record: a computer that was offline all that time)
}  // namespace

bool ProfileStamp::Has(const std::string& made_with) const {
  if (made_with == recorded) return true;
  return std::any_of(since.begin(), since.end(), [&](const std::string& mark) { return StretchOf(mark) == StretchOf(made_with) && CountOf(mark) >= CountOf(made_with); });
}

void ProfileStamp::Change(const std::string& fresh) {
  if (!fresh.empty()) since.push_back(fresh + ".1");
  else if (!since.empty()) since.back() = StretchOf(since.back()) + "." + std::to_string(CountOf(since.back()) + 1);
  if (since.size() > kMaxStretches) since.erase(since.begin());
}

bool ProfileStamp::Written(const std::string& made_with) {
  if (made_with.empty() || made_with == recorded) return false;
  const auto at = std::find(since.begin(), since.end(), made_with);
  if (at == since.end()) return false;
  recorded = made_with;
  since.erase(since.begin(), at + 1);
  return true;
}

void EndDoneMarkers(PublishSnapshot* now, const Published& record, std::set<std::string>* ended) {
  std::erase_if(now->removals, [&](const auto& removal) {
    const auto entry = record.entries.find(removal.first);
    if (entry == record.entries.end() || !entry->second.mark_done || entry->second.mark != removal.second.marker) return false;
    if (ended) ended->insert(removal.second.marker);
    return true;
  });
}

void NoteStamps(const PublishSnapshot& now, const std::set<std::string>& profiles, Published* record) {
  for (const auto& [profile, stamp] : now.stamps) {
    const auto entry = profiles.count(profile) ? record->entries.find(profile) : record->entries.end();
    if (entry != record->entries.end() && !entry->second.gone_at) entry->second.made_with = stamp.Now();
  }
  record->ids_number = std::max(record->ids_number, now.ids_number);
}

std::set<std::string> UnsettledProfiles(const PublishSnapshot& now, const Published& record, const std::map<std::string, HubNode>& hub) {
  std::set<std::string> out;
  if (!now.removals_noted) return out;
  for (const PublishNode& n : now.nodes) {
    if (n.type != "profile") continue;
    const auto there = hub.find(n.id);
    if (there == hub.end() || there->second.type != "profile" || there->second.parent != "root") continue;  // (nothing of it is there to be behind)
    const auto told = record.entries.find(n.id);
    if (told == record.entries.end()) {
      out.insert(n.id);
      continue;
    }
    if (told->second.gone_at || told->second.deleted_profile) continue;
    const auto stamp = now.stamps.find(n.id);
    if (stamp != now.stamps.end() && !stamp->second.Has(told->second.made_with)) out.insert(n.id);
  }
  return out;
}

Published SettledRecord(const PublishSnapshot& now, const Published& record, const std::map<std::string, HubNode>& hub, const std::set<std::string>& profiles, const std::set<std::string>& settling,
                        const RemovalEvidence* evidence) {
  std::map<std::string, std::string> parent_of;
  const auto in_one_of_them = [&](std::string at) {
    if (parent_of.empty()) for (const PublishNode& n : now.nodes) parent_of.emplace(n.id, n.type == "profile" ? std::string() : OwnerOf(n.parent));
    for (size_t step = 0; step <= parent_of.size(); ++step) {
      const auto up = parent_of.find(at);
      if (up == parent_of.end()) return false;
      if (up->second.empty()) return profiles.count(at) > 0;
      at = up->second;
    }
    return false;
  };
  const bool unheard_of = std::any_of(now.nodes.begin(), now.nodes.end(), [&](const PublishNode& n) {
    const auto there = hub.find(n.id);
    return there != hub.end() && there->second.type == n.type && !record.entries.count(n.id) && (n.type != "profile" || !HiddenIn(hub, n.id)) && in_one_of_them(n.id);
  });
  if (settling.empty() && !unheard_of) return record;
  // (Of a single thing in a Profile that is known, only that it is in the Trash says that it was deleted: one the Hub has not at all may be the person's, let go of by the record to be sent as a new thing.)
  RemovalEvidence in_the_trash;
  if (evidence) { in_the_trash.known = evidence->known; in_the_trash.hidden = evidence->hidden; }
  std::string text = record.Serialize();
  for (const std::string& profile : profiles) {
    if (settling.count(profile)) text = ReleaseProfile(text, profile).record;
    text = LinkBaseline(text, profile, now, hub, nullptr, settling.count(profile) ? evidence : &in_the_trash).record;
  }
  Published out = Published::Parse(text);
  for (const PublishNode& n : now.nodes) {
    // (The computer that makes the Profiles has its own name for each: it is settled like any other name. A joined computer's takes the Hub's: ApplyOptions::adopt_profile_names.)
    if (n.type != "profile" || !settling.count(n.id) || now.keep_profile_places) continue;
    Item item;
    item.node = n;
    if (const auto entry = out.entries.find(n.id); entry != out.entries.end() && Clean(&item.node).empty()) entry->second.meta = CanonicalJson(MetaOf(item.node));
  }
  for (const auto& [id, removal] : now.removals) {
    const auto there = hub.find(id);
    if (!settling.count(removal.profile) || there == hub.end() || HiddenIn(hub, id) || out.entries.count(id)) continue;
    Published::Entry entry;
    entry.type = there->second.type;
    entry.parent = there->second.parent;
    entry.pos = there->second.pos;
    entry.meta = there->second.meta;
    entry.content = there->second.content;
    entry.owner = removal.profile;
    entry.gone_at = std::max<uint64_t>(1, out.generation);
    entry.mark = removal.marker;
    entry.mark_done = true;
    if (IsGroupType(entry.type) || entry.type == "pin") out.entries[id] = std::move(entry);
  }
  return out;
}

std::set<std::string> SpokenFor(const PublishSnapshot& snapshot) {
  if (!snapshot.covered.empty()) return snapshot.covered;
  std::set<std::string> listed;
  for (const PublishNode& node : snapshot.nodes) if (node.type == "profile") listed.insert(node.id);
  return listed;
}

void DropDeletionsOf(PublishSnapshot* snapshot, const std::set<std::string>& profiles) {
  for (const std::string& id : profiles) {
    snapshot->emptied.erase(id);  // (a deleted last Space is told whether the Profile is covered or not)
    snapshot->no_open_tabs.erase(id);
    snapshot->removed_pins.erase(id);
  }
  // Its open tabs go too, as those of a Profile that is not read: a pin that became one is unpinned by it, and what the Hub shows of its tabs stays as it is.
  std::set<std::string> spaces;
  for (const PublishNode& node : snapshot->nodes) if (node.type == "space" && profiles.count(node.parent)) spaces.insert("today:" + node.id);
  std::erase_if(snapshot->nodes, [&](const PublishNode& node) { return node.type == "tab" && spaces.count(node.parent) > 0; });
  std::erase_if(snapshot->removed_spaces, [&](const auto& removed) { return profiles.count(removed.second) > 0; });
  std::erase_if(snapshot->removals, [&](const auto& removal) {
    if (!profiles.count(removal.second.profile)) return false;
    if (!removal.second.to.empty()) snapshot->awaited.insert(removal.second.to);
    snapshot->set_aside.insert(removal.first);
    return true;
  });
}

bool LeaveOut(PublishSnapshot* snapshot, const std::set<std::string>& profiles) {
  if (profiles.empty()) return true;
  snapshot->covered = SpokenFor(*snapshot);
  std::set<std::string> stay;
  for (const PublishNode& node : snapshot->nodes) if (node.type == "profile" && !profiles.count(node.id)) stay.insert(node.id);
  for (const std::string& id : snapshot->covered) if (!profiles.count(id)) stay.insert(id);  // (a deleted Profile is covered with nothing in it)
  DropDeletionsOf(snapshot, profiles);
  if (std::none_of(snapshot->covered.begin(), snapshot->covered.end(), [&](const std::string& id) { return stay.count(id) > 0; })) return false;
  *snapshot = SnapshotOfProfiles(*snapshot, stay);
  return true;
}

// ---- Linking ----

namespace {
// Keys for `out[lo..hi)`, evenly between the two neighbours (null at an end): halved each time, so that a long run takes few characters. Throws POS_EXHAUSTED when there is no room.
void KeysBetween(std::vector<std::string>* out, size_t lo, size_t hi, const std::string* before, const std::string* after) {
  if (lo >= hi) return;
  const size_t mid = lo + (hi - lo) / 2;
  (*out)[mid] = KeyBetween(before, after);
  const std::string key = (*out)[mid];
  KeysBetween(out, lo, mid, before, &key);
  KeysBetween(out, mid + 1, hi, &key, after);
}

// Positions for the things of one list that the record does not know yet (`known[k]`: what it says of the k-th thing as the browser shows them, "" for a new one). Together with the ones it knows they must be in the
// browser's order: a new one that is out of it reads as moved by the person (PlanApply: BROWSER_CHANGED), and is sent. That is how the order of a library was lost that arrived in parts, each part's new things having
// been given positions of their own, with no regard to those of the part before (2027-01-02).
std::vector<std::string> KeysAmong(const std::vector<std::string>& ids, const std::vector<std::string>& known) {
  const size_t n = ids.size();
  // The longest run of the known ones that is still in the record's order: one the person moved since is not in it, and says nothing of where the others are.
  std::vector<size_t> tails;
  std::vector<long> prev(n, -1);
  const auto before = [&](size_t a, size_t b) { return std::make_pair(known[a], ids[a]) < std::make_pair(known[b], ids[b]); };
  for (size_t k = 0; k < n; ++k) {
    if (known[k].empty()) continue;
    const auto at = std::lower_bound(tails.begin(), tails.end(), k, before);
    if (at != tails.begin()) prev[k] = static_cast<long>(*(at - 1));
    if (at == tails.end()) tails.push_back(k); else *at = k;
  }
  std::vector<bool> kept(n, false);
  for (long k = tails.empty() ? -1 : static_cast<long>(tails.back()); k >= 0; k = prev[static_cast<size_t>(k)]) kept[static_cast<size_t>(k)] = true;
  std::vector<std::string> keys(n);
  std::vector<size_t> run;  // the new ones since the last kept one
  const std::string* from = nullptr;
  std::string from_key;
  const auto place = [&](const std::string* to) {
    std::vector<std::string> made(run.size());
    KeysBetween(&made, 0, made.size(), from, to);
    for (size_t i = 0; i < run.size(); ++i) keys[run[i]] = std::move(made[i]);
    run.clear();
  };
  for (size_t k = 0; k < n; ++k) {
    if (known[k].empty()) { run.push_back(k); continue; }
    if (!kept[k]) continue;
    const std::string to = KeyOf(known[k]);
    place(&to);
    from_key = to;
    from = &from_key;
  }
  place(nullptr);
  return keys;
}
}  // namespace

LinkResult LinkBaseline(const std::string& record_text, const std::string& profile, const PublishSnapshot& snapshot, const std::map<std::string, HubNode>& hub,
                        const std::string* own_name, const RemovalEvidence* evidence) {
  LinkResult result;
  result.record = record_text;
  try {
    if (!Published::Readable(record_text)) {
      result.error = "RECORD_UNREADABLE";
      return result;
    }
    Published record = Published::Parse(record_text);
    // The nodes of `profile` in the snapshot, cleaned the way the publisher cleans them, in the snapshot's order.
    std::map<std::string, std::string> parent_of, type_of;
    for (const PublishNode& n : snapshot.nodes) {
      parent_of.emplace(n.id, n.parent);
      type_of.emplace(n.id, n.type);
    }
    auto owner_of = [&](const std::string& id) {
      std::string at = id;
      for (size_t step = 0; step <= parent_of.size(); ++step) {
        const auto type = type_of.find(at);
        if (type == type_of.end()) return std::string();
        if (type->second == "profile") return at;
        at = OwnerOf(parent_of.at(at));
      }
      return std::string();
    };
    std::vector<Item> items;
    std::set<std::string> seen;
    for (const PublishNode& given : snapshot.nodes) {
      if (!seen.insert(given.id).second || owner_of(given.id) != profile) continue;
      Item item;
      item.node = given;
      if (!Clean(&item.node).empty()) continue;
      // A page's own title is not what the Hub has against it (it would come back as a name): the Hub's is this pin's, for the same address.
      if (const auto there = hub.find(item.node.id); item.node.type == "pin" && item.node.page_title && there != hub.end() && there->second.type == "pin") {
        const Json content = ObjectOf(there->second.content);
        if (IsOnlyTheAddress(StringOf(content, "url"), item.node.url)) item.node.title = StringOf(content, "title");
      }
      // A pin with no title yet is called by its address, as a plan does for a pin it has no title for.
      if (item.node.type == "pin" && Blank(item.node.title)) item.node.title = CutUtf8(item.node.url, kMaxTitle);
      item.meta = IsGroupType(item.node.type) ? CanonicalJson(MetaOf(item.node)) : std::string();
      item.content = item.node.type == "pin" ? CanonicalJson(ContentOf(item.node)) : std::string();
      items.push_back(std::move(item));
    }
    // Which of them the Hub has, live and of the same type; and, by the evidence, which it had: they were removed since.
    std::map<std::string, std::vector<const Item*>> by_parent;
    for (const Item& item : items) {
      const auto there = hub.find(item.node.id);
      const bool live = there != hub.end() && there->second.type == item.node.type && !HiddenIn(hub, item.node.id);
      const bool went = evidence && evidence->known && item.node.type != "profile" &&
                        (there == hub.end() ? evidence->Removed(item.node.id) : there->second.type == item.node.type ? evidence->hidden.count(item.node.id) > 0 : evidence->Unpinned(item.node.id, there->second.held_device));
      if (!(live || went) || record.entries.count(item.node.id)) continue;
      by_parent[item.node.type == "profile" ? "root" : item.node.parent].push_back(&item);
    }
    // (everything of each list that gets something new, as the browser shows it)
    std::map<std::string, std::vector<const Item*>> lists;
    for (const Item& item : items) {
      const std::string parent = item.node.type == "profile" ? "root" : item.node.parent;
      if (by_parent.count(parent)) lists[parent].push_back(&item);
    }
    for (const auto& [parent, kids] : by_parent) {
      std::vector<std::string> keys;
      try {
        std::vector<std::string> ids, known, among;
        const std::set<const Item*> fresh(kids.begin(), kids.end());
        bool any = false;
        for (const Item* item : lists[parent]) {
          const auto told = record.entries.find(item->node.id);
          const bool there = told != record.entries.end() && !told->second.gone_at && told->second.parent == parent && !told->second.pos.empty();
          if (!there && !fresh.count(item)) continue;  // (the person's own, never sent: it is given its place when it is)
          ids.push_back(item->node.id);
          known.push_back(there ? told->second.pos : std::string());
          any = any || there;
        }
        if (any) among = KeysAmong(ids, known);
        for (size_t k = 0; k < among.size(); ++k) if (known[k].empty()) keys.push_back(among[k]);
      } catch (const ProtocolError&) {
        keys.clear();  // no room between two of them
      }
      if (keys.size() != kids.size()) keys = Spread(kids.size());
      for (size_t k = 0; k < kids.size(); ++k) {
        const Item& item = *kids[k];
        Published::Entry entry;
        entry.type = item.node.type;
        entry.parent = parent;
        entry.pos = keys[k];
        entry.meta = item.meta;
        entry.content = item.content;
        // The Hub's text for the Profile: a joined Mac never writes it. What this Mac called it then is kept beside it (Published::Entry::linked_name).
        if (item.node.type == "profile" && own_name) entry.linked_name = CutUtf8(*own_name, kMaxName);
        if (item.node.type == "profile" && !hub.at(item.node.id).meta.empty()) entry.meta = hub.at(item.node.id).meta;
        // And the Hub's place for it among the Profiles: positions spread over the Profiles linked in this one call would tie with those of Profiles linked before.
        if (item.node.type == "profile" && !hub.at(item.node.id).pos.empty()) entry.pos = hub.at(item.node.id).pos;
        entry.owner = item.node.type == "profile" ? item.node.id : profile;
        if (const auto stamp = snapshot.stamps.find(item.node.id); stamp != snapshot.stamps.end() && item.node.type == "profile") entry.made_with = stamp->second.Now();
        record.entries[item.node.id] = std::move(entry);
        ++result.seeded;
      }
    }
    const std::string kept = record.Serialize();
    if (result.seeded == 0 && kept == Published::Parse(record_text).Serialize()) return result;
    result.record = kept;
    result.changed = kept != record_text;
  } catch (...) {
    result.error = "INTERNAL";
    result.record = record_text;
  }
  return result;
}

LinkResult NoteNewProfile(const std::string& record_text, const std::string& profile, const std::string& mark, const std::map<std::string, HubNode>& hub) {
  PublishSnapshot itself;
  PublishNode node;
  node.id = profile;
  node.type = "profile";
  node.parent = "root";
  if (const auto there = hub.find(profile); there != hub.end()) node.name = StringOf(ObjectOf(there->second.meta), "name");
  itself.nodes = {node};
  itself.stamps[profile].since = {mark};
  return LinkBaseline(record_text, profile, itself, hub, &node.name);
}

void MatchProfileText(PublishSnapshot* snapshot, const std::map<std::string, HubNode>& hub, const std::set<std::string>& linked, const Published* record) {
  try {
    for (PublishNode& n : snapshot->nodes) {
      if (n.type != "profile" || !linked.count(n.id)) continue;
      // A Profile whose name is the browser's own to send keeps it, and has the emoji and theme the record holds (what the Hub was last told or gave): nothing but the name is ever a change.
      if (record) {
        const auto own = record->entries.find(n.id);
        if (own != record->entries.end() && !own->second.gone_at && own->second.type == "profile" && own->second.name_synced) {
          const Json kept = ObjectOf(own->second.meta);
          const Json* icon = kept.Get("icon");
          const Json* theme = kept.Get("theme");
          n.icon = icon && icon->is_string() ? icon->as_string() : std::string();
          n.theme = theme && theme->is_string() ? theme->as_string() : std::string();
          continue;
        }
      }
      const auto there = hub.find(n.id);
      if (there == hub.end() || there->second.type != "profile" || there->second.meta.empty()) continue;
      const Json meta = ObjectOf(there->second.meta);
      const Json* name = meta.Get("name");
      if (!name || !name->is_string()) continue;
      const Json* icon = meta.Get("icon");
      const Json* theme = meta.Get("theme");
      // A Profile the browser renamed since it was linked (Published::Entry::linked_name) keeps that name: the first apply round sends it (apply.h: adopt_profile_names).
      const bool renamed_here = [&] {
        if (!record) return false;
        const auto at = record->entries.find(n.id);
        return at != record->entries.end() && !at->second.gone_at && at->second.type == "profile" && !at->second.linked_name.empty() && !Blank(n.name) &&
               n.name != at->second.linked_name;
      }();
      if (!renamed_here) n.name = name->as_string();
      n.icon = icon && icon->is_string() ? icon->as_string() : std::string();
      n.theme = theme && theme->is_string() ? theme->as_string() : std::string();
    }
  } catch (...) {
  }
}

namespace {
// This device's id as the Hub says it ("" when it does not), and the Hub's tree.
std::string DeviceOfHub(const HubCall& call) {
  const Json status = AnswerOf(call("status", "{}"));
  const Json* device = status.is_null() ? nullptr : status.Get("device");
  return device && device->is_string() ? device->as_string() : std::string();
}
// Sends `ops` as one command of this browser's own, then asks the Hub to deliver what it holds. "" or the error.
std::string SendOps(const HubCall& call, std::vector<Json> ops, int64_t now_ms) {
  Json list = Json::MakeArray();
  for (Json& op : ops) list.Push(std::move(op));
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", "browser");
  Json command = Json::MakeObject();
  if (now_ms > 0) command.Set("at", now_ms);
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(list));
  Json args = Json::MakeObject();
  args.Set("command", std::move(command));
  const std::string text = call("command", CanonicalJson(args));
  if (AnswerOf(text).is_null()) {
    std::string code = "UNKNOWN";
    try {
      const Json refusal = ParseJson(text);
      const Json* e = refusal.Get("error");
      if (e && e->is_string()) code = e->as_string();
    } catch (const ProtocolError&) {
    }
    return "COMMAND_REFUSED:" + code;
  }
  const std::string synced = call("sync", "{}");
  const Json answer = AnswerOf(synced);
  if (answer.is_null()) return "SYNC_FAILED";
  const Json* complete = answer.Get("complete");
  if (complete && complete->is_bool() && !complete->as_bool()) return "SYNC_FAILED:INCOMPLETE";
  return std::string();
}
}  // namespace

TabsResult CloseProfileTabs(const std::string& record_text, const std::string& profile, const HubCall& call, int64_t now_ms) {
  TabsResult result;
  result.record = record_text;
  try {
    if (!Published::Readable(record_text)) {
      result.error = "RECORD_UNREADABLE";
      return result;
    }
    const std::string device = DeviceOfHub(call);
    if (device.empty()) {
      result.error = "NO_DEVICE";
      return result;
    }
    auto rows_of = [&](const Json& tree, std::vector<std::string>* ids) {
      const std::map<std::string, HubNode> hub = HubNodes(tree);
      for (const auto& [id, n] : hub) {
        std::string space;
        if (n.type != "tab" || n.held_device != device || !TodayParent(n.parent, &space)) continue;
        const auto at = hub.find(space);
        if (at != hub.end() && at->second.type == "space" && at->second.parent == profile) ids->push_back(id);
      }
    };
    const Json tree = AnswerOf(call("tree", "{}"));
    if (tree.is_null()) {
      result.error = "HUB_UNREADABLE_TREE";
      return result;
    }
    std::vector<std::string> ids;
    rows_of(tree, &ids);
    if (ids.empty()) return result;  // (the record's own rows of it go with ReleaseProfile)
    for (size_t at = 0; at < ids.size(); at += 200) {
      std::vector<Json> ops;
      for (size_t i = at; i < ids.size() && i < at + 200; ++i) ops.push_back(CloseOp(ids[i]));
      result.error = SendOps(call, std::move(ops), now_ms);
      if (!result.error.empty()) return result;
    }
    std::vector<std::string> left;
    const Json after = AnswerOf(call("tree", "{}"));
    if (after.is_null()) {
      result.error = "HUB_UNREADABLE_TREE";
      return result;
    }
    rows_of(after, &left);
    if (!left.empty()) {
      result.error = "CLOSE_REFUSED";
      return result;
    }
    Published record = Published::Parse(record_text);
    for (const std::string& id : ids) record.tabs.erase(id);
    result.closed = ids.size();
    result.record = record.Serialize();
    result.changed = result.record != record_text;
  } catch (...) {
    result.error = "INTERNAL";
    result.record = record_text;
  }
  return result;
}

TabsResult ForgetThisDevice(const std::string& record_text, const HubCall& call, int64_t now_ms) {
  TabsResult result;
  result.record = record_text;
  try {
    if (!Published::Readable(record_text)) {
      result.error = "RECORD_UNREADABLE";
      return result;
    }
    const std::string device = DeviceOfHub(call);
    if (device.empty()) {
      result.error = "NO_DEVICE";
      return result;
    }
    auto left = [&](const Json& tree) {
      size_t n = HubDeviceLabel(tree, device).empty() ? 0 : 1;
      for (const auto& [id, node] : HubNodes(tree)) if (node.type == "tab" && node.held_device == device) ++n;
      return n;
    };
    const Json tree = AnswerOf(call("tree", "{}"));
    if (tree.is_null()) {
      result.error = "HUB_UNREADABLE_TREE";
      return result;
    }
    result.closed = left(tree);
    if (result.closed > 0) {
      const Json forget = ForgetDeviceCommand(device, now_ms);
      std::vector<Json> ops = forget.Get("ops")->items();
      result.error = SendOps(call, std::move(ops), now_ms);
      if (!result.error.empty()) return result;
      const Json after = AnswerOf(call("tree", "{}"));
      if (after.is_null()) {
        result.error = "HUB_UNREADABLE_TREE";
        return result;
      }
      if (left(after) > 0) {
        result.error = "FORGET_REFUSED";
        return result;
      }
    }
    Published record = Published::Parse(record_text);
    record.tabs.clear();
    record.label.clear();
    record.shared = false;
    result.record = record.Serialize();
    // (A record that was never written, and a Hub with nothing of this device's: there is nothing to keep, so no file is made.)
    result.changed = result.record != record_text && !(record_text.empty() && result.closed == 0);
    if (!result.changed) result.record = record_text;
  } catch (...) {
    result.error = "INTERNAL";
    result.record = record_text;
  }
  return result;
}

ReleaseResult ReleaseProfile(const std::string& record_text, const std::string& profile) {
  ReleaseResult result;
  result.record = record_text;
  try {
    if (!Published::Readable(record_text)) {
      result.error = "RECORD_UNREADABLE";
      return result;
    }
    Published record = Published::Parse(record_text);
    std::vector<std::string> doomed;
    for (const auto& [id, e] : record.entries) {
      bool unknown = false;
      if (id == profile || UnderProfile(record, id, profile, &unknown) || (unknown && e.owner == profile)) doomed.push_back(id);
    }
    bool changed = record.owed.erase(profile) > 0;
    for (const std::string& id : doomed) {
      record.entries.erase(id);
      changed = true;
    }
    for (auto it = record.tabs.begin(); it != record.tabs.end();) {  // its open tabs go from the record the same way (nothing is closed on the Hub)
      if (it->second.owner == profile) { it = record.tabs.erase(it); changed = true; } else { ++it; }
    }
    if (!changed) return result;
    result.record = record.Serialize();
    result.changed = result.record != record_text;
  } catch (...) {
    result.error = "INTERNAL";
    result.record = record_text;
  }
  return result;
}

std::vector<DroppedCount> CountDropped(const PublishSnapshot& now, const Published& record, const std::map<std::string, HubNode>* hub) {
  std::vector<DroppedCount> out;
  try {
    std::set<std::string> have;
    for (const PublishNode& n : now.nodes) have.insert(n.id);
    // Whether the Hub has `id` in the Trash, under something that is, or not at all (purged): then the browser's lacking it is the Hub's doing, not something a send would do.
    auto hub_hidden = [&](std::string id) {
      if (!hub || hub->empty()) return false;
      for (size_t step = 0; step <= hub->size() + 1; ++step) {
        const auto n = hub->find(id);
        if (n == hub->end()) return true;
        if (n->second.parent == "trash") return true;
        if (n->second.parent == "root") return false;
        id = n->second.parent.rfind("fav:", 0) == 0 ? n->second.parent.substr(4) : n->second.parent;
      }
      return false;
    };
    std::map<std::string, DroppedCount> by_profile;
    for (const auto& [id, e] : record.entries) {
      if (e.gone_at || e.type == "profile" || e.owner.empty()) continue;
      if (!now.covered.empty() && !now.covered.count(e.owner)) continue;
      DroppedCount& count = by_profile[e.owner];
      count.profile = e.owner;
      ++count.total;
      if (!have.count(id) && !hub_hidden(id) && !LostNode(now, id, e)) {  // (a lost pin, folder or Space is brought back, not sent: nothing to ask about)
        ++count.dropped;
        count.ids.insert(id);
      }
    }
    // A snapshot that names nobody covers every Profile it lists (publisher.h: covered): nothing it does not list is dropped.
    std::set<std::string> listed;
    for (const PublishNode& n : now.nodes) if (n.type == "profile") listed.insert(n.id);
    for (auto& [profile, count] : by_profile) {
      if (count.dropped == 0 || !listed.count(profile)) continue;
      out.push_back(count);
    }
  } catch (...) {
    out.clear();
  }
  return out;
}

ForgetDroppedResult ForgetDropped(const std::string& record_text, const PublishSnapshot& now, const std::set<std::string>& profiles) {
  ForgetDroppedResult result;
  result.record = record_text;
  try {
    if (!Published::Readable(record_text)) {
      result.error = "RECORD_UNREADABLE";
      return result;
    }
    Published record = Published::Parse(record_text);
    std::set<std::string> have;
    for (const PublishNode& n : now.nodes) have.insert(n.id);
    std::vector<std::string> doomed;
    for (const auto& [id, e] : record.entries) {
      if (e.gone_at || e.type == "profile" || !profiles.count(e.owner) || have.count(id)) continue;
      if (!now.covered.empty() && !now.covered.count(e.owner)) continue;
      doomed.push_back(id);
    }
    if (doomed.empty()) return result;
    for (const std::string& id : doomed) record.entries.erase(id);
    result.forgotten = doomed.size();
    result.record = record.Serialize();
    result.changed = result.record != record_text;
  } catch (...) {
    result.error = "INTERNAL";
    result.record = record_text;
  }
  return result;
}

std::vector<HubProfileInfo> LiveHubProfiles(const std::map<std::string, HubNode>& hub) {
  std::vector<std::pair<std::string, std::string>> order;  // (pos, id)
  for (const auto& [id, node] : hub) {
    if (node.type == "profile" && node.parent == "root") order.push_back({node.pos, id});
  }
  std::sort(order.begin(), order.end());
  std::vector<HubProfileInfo> out;
  for (const auto& [pos, id] : order) {
    HubProfileInfo info;
    info.id = id;
    try {
      const Json meta = ParseJson(hub.at(id).meta);
      const Json* name = meta.is_object() ? meta.Get("name") : nullptr;
      if (name && name->is_string()) info.name = name->as_string();
    } catch (...) {
    }
    out.push_back(std::move(info));
  }
  return out;
}

std::set<std::string> ProfilesGoneFromHub(const std::set<std::string>& linked, const std::map<std::string, HubNode>& hub, const RemovalEvidence* evidence) {
  std::set<std::string> gone;
  if (hub.empty()) return gone;
  const bool by_evidence = evidence && evidence->known;
  for (const std::string& id : linked) {
    const auto n = hub.find(id);
    if (n == hub.end()) {
      if (!by_evidence || evidence->purged.count(id) || evidence->closed.count(id)) gone.insert(id);  // (merely absent, with no word of a purge: a restored vault, a create the Hub refused)
    } else if (n->second.type != "profile" || n->second.parent != "root") {
      if (!by_evidence || n->second.type != "profile" || evidence->hidden.count(id)) gone.insert(id);
    }
  }
  return gone;
}

namespace {
// A deleted Profile as little as a record can hold of it: its id and the mark.
Published::Entry DeletedStub(const std::string& profile) {
  Published::Entry e;
  e.type = "profile";
  e.parent = "root";
  e.pos = "i";
  e.owner = profile;
  e.deleted_profile = true;
  e.unsent = true;  // (the Hub may know it, and then this changes nothing: the plan looks at the Hub's tree)
  return e;
}
// The two lists at the front of a record's text (Published::Serialize puts them first, in this order: canonical JSON sorts its keys), as far as the text still tells: the Profiles
// marked as deleted, and the Profiles that are owed an apply round.
struct Front {
  std::set<std::string> deleted, owed;
  bool deleted_whole = false;  // the list of marks was read whole
  bool owed_known = false;     // the list of owed Profiles was read whole, or the key that follows the lists shows there is none
};
Front ReadFront(const std::string& text) {
  Front front;
  static const std::string kDeleted = "{\"del\":[", kOwed = ",\"dow\":[";
  if (text.compare(0, kDeleted.size(), kDeleted) != 0) return front;
  auto list = [&text](std::set<std::string>* out, size_t* at) {  // up to the closing ]; false for a text cut short
    for (;;) {
      if (*at >= text.size()) return false;
      if (text[*at] == ']') { ++*at; return true; }
      if (text[*at] == ',') ++*at;
      if (*at >= text.size() || text[*at] != '"') return false;
      const size_t end = text.find('"', *at + 1);
      if (end == std::string::npos) return false;
      const std::string id = text.substr(*at + 1, end - *at - 1);
      if (id != "*" && !ValidId(id)) return false;
      out->insert(id);
      *at = end + 1;
    }
  };
  size_t at = kDeleted.size();
  front.deleted_whole = list(&front.deleted, &at);
  if (!front.deleted_whole) return front;
  if (text.compare(at, kOwed.size(), kOwed) == 0) {
    at += kOwed.size();
    front.owed_known = list(&front.owed, &at);
  } else if (text.compare(at, 2, ",\"") == 0) {
    front.owed_known = text.find('"', at + 2) != std::string::npos;  // another key follows: nothing is owed
  }
  return front;
}
}  // namespace

namespace {
// A record that cannot be read, as little as is worth keeping: the marks of deleted Profiles that can still be read (their entries, and the list at the front of the text), and what is
// owed an apply round (which, when the text cannot tell, is every Profile: "*"). `lost`: the list of marks could not be read whole, so a mark may be gone.
Published MarksOf(const std::string& record_text, bool* lost) {
  Published fresh;
  const Published parsed = Published::Parse(record_text);
  fresh.owed = parsed.owed;
  for (const auto& [id, e] : parsed.entries) {
    if (e.type != "profile" || !e.deleted_profile) continue;
    Published::Entry kept = e;
    kept.meta.clear();
    kept.content.clear();
    kept.seen_meta.clear();
    kept.seen_content.clear();
    kept.adopt = 0;
    fresh.entries[id] = std::move(kept);
  }
  const Front front = ReadFront(record_text);
  *lost = !front.deleted_whole;
  for (const std::string& id : front.deleted) fresh.entries.emplace(id, DeletedStub(id));
  fresh.owed.insert(front.owed.begin(), front.owed.end());
  if (!front.owed_known && parsed.owed.empty()) fresh.owed.insert("*");
  return fresh;
}
}  // namespace

ForgetResult UnmarkDeletedProfile(const std::string& record_text, const std::string& profile) {
  ForgetResult result;
  result.record = record_text;
  try {
    if (!ValidId(profile)) {
      result.error = "BAD_ARGS";
      return result;
    }
    if (record_text.empty()) return result;
    if (!Published::Readable(record_text)) {
      Published fresh = MarksOf(record_text, &result.marks_lost);
      fresh.entries.erase(profile);
      result.record = fresh.Serialize();
      result.changed = true;
      result.replaced = true;
      return result;
    }
    Published after = Published::Parse(record_text);
    const auto own = after.entries.find(profile);
    if (own == after.entries.end() || !own->second.deleted_profile) {
      if (own != after.entries.end() && own->second.type != "profile") result.error = "BAD_ARGS";
      return result;
    }
    if (own->second.type != "profile") {
      result.error = "BAD_ARGS";
      return result;
    }
    if (own->second.purged_seq) {  // its ids are tombstoned for good
      result.error = "PURGED";
      return result;
    }
    // What the browser dropped stays dropped: the next send that lists the Profile brings it back out of the Trash.
    Published::Entry& e = own->second;
    e.deleted_profile = false;
    e.trashed_ms = e.trashed_seq = e.observed_ms = e.ready_ms = 0;
    result.record = after.Serialize();
    result.changed = true;
  } catch (...) {
    result = ForgetResult{"INTERNAL", record_text, false, false, false};
  }
  return result;
}

ForgetResult ForgetDeletedProfile(const std::string& record_text, const std::string& profile, const PublishSnapshot& remaining) {
  ForgetResult result;
  result.record = record_text;
  try {
    if (!ValidId(profile)) {
      result.error = "BAD_ARGS";
      return result;
    }
    if (!record_text.empty() && !Published::Readable(record_text)) {
      // What it holds of the Profile cannot be told apart: all of it goes, but for the marks of deleted Profiles, without which they would stay on the Hub for good. Those of before
      // are taken from the entries that can still be read, and from the list at the front, which a text cut short keeps.
      Published fresh = MarksOf(record_text, &result.marks_lost);
      fresh.entries.emplace(profile, DeletedStub(profile)).first->second.deleted_profile = true;
      result.record = fresh.Serialize();
      result.changed = true;
      result.replaced = true;
      return result;
    }
    const Published before = Published::Parse(record_text);
    if (const auto own = before.entries.find(profile); own != before.entries.end() && own->second.type != "profile") {
      result.error = "BAD_ARGS";
      return result;
    }
    std::map<std::string, std::string> parents;  // what the browser has: node -> parent
    for (const PublishNode& n : remaining.nodes) parents.emplace(n.id, n.parent);
    std::set<std::string> elsewhere;
    for (const PublishNode& n : remaining.nodes) {
      std::string at = n.id;
      bool inside = false;
      for (size_t step = 0; step <= parents.size() && !inside; ++step) {
        inside = at == profile;
        const auto up = parents.find(at);
        if (up == parents.end()) break;
        at = StripFav(up->second);
      }
      if (!inside) elsewhere.insert(n.id);
    }
    Published after = before;
    // An earlier build's entry whose Profile nothing tells (its places lead nowhere) and that the browser no longer has: taken for this Profile's.
    for (auto& [id, e] : after.entries) {
      if (e.owner.empty() && !elsewhere.count(id) && ProfileAbove(after, id).empty()) e.owner = profile;
    }
    EraseProfile(&after, profile, elsewhere, /*dropped_only=*/false);
    // Marked, whether or not the record knew of it: the Hub may.
    after.entries.emplace(profile, DeletedStub(profile)).first->second.deleted_profile = true;
    if (after.Serialize() != before.Serialize()) {
      result.record = after.Serialize();
      result.changed = true;
    }
  } catch (...) {
    result = ForgetResult{"INTERNAL", record_text, false, false, false};
  }
  return result;
}

namespace {

// The code of a refusal ("UNKNOWN" for an answer that is none).
std::string ErrorOf(const std::string& answer) {
  try {
    const Json refusal = ParseJson(answer);  // kept in a variable: a member of a temporary is freed with it
    const Json* e = refusal.Get("error");
    if (e && e->is_string()) return e->as_string();
  } catch (const ProtocolError&) {
  }
  return "UNKNOWN";
}
// The Hub has everything this desktop has said, and the desktop has everything the Hub holds: "" when so, else why not.
std::string CatchUp(const HubCall& call) {
  const std::string text = call("sync", "{}");
  const Json answer = AnswerOf(text);
  if (answer.is_null()) return "SYNC_FAILED:" + ErrorOf(text);
  const Json* complete = answer.Get("complete");
  return complete && complete->is_bool() && !complete->as_bool() ? "SYNC_FAILED:INCOMPLETE" : std::string();
}
std::string StringOf(const Json& o, const char* key) {
  const Json* v = o.Get(key);
  return v && v->is_string() ? v->as_string() : std::string();
}

// The Hub as the desktop's "history" action tells it (desktop.h): the tree at a journal number and, for what is in the Trash, where its journal last saw each node live.
struct HistoryNode {
  std::string type, parent;
  std::string held;  // an open tab (SPEC 6.10): the device that has it open; only that device may write it ("" for anything else)
};
struct Origin {
  std::string profile, parent, pos;
};
struct History {
  int64_t head = 0;
  std::string self;  // this desktop's device id ("" from a desktop that does not say)
  std::map<std::string, HistoryNode> nodes;
  std::map<std::string, Origin> origins;
  std::map<std::string, std::set<std::string>> files;  // every saved page's file a node names, or has named as far as the journal tells
  std::set<std::string> held_files;                     // every file an open tab has ever named: no purge deletes one (SPEC 6.10); an older desktop that does not say has none
  bool keep_files = false;                              // a Hub made by a move deletes no file in a purge, for good (SPEC 6.10); an older desktop that does not say deletes as before
};
bool ReadHistory(const Json& answer, History* out) {
  const Json* head = answer.is_null() ? nullptr : answer.Get("head");
  const Json* nodes = answer.is_null() ? nullptr : answer.Get("nodes");
  const Json* origins = answer.is_null() ? nullptr : answer.Get("origins");
  const Json* files = answer.is_null() ? nullptr : answer.Get("files");
  if (!head || !head->is_int() || !nodes || !nodes->is_array() || !origins || !origins->is_array() || !files || !files->is_array()) return false;
  out->head = head->as_int();
  out->self = StringOf(answer, "self");
  for (const Json& n : nodes->items()) out->nodes[StringOf(n, "id")] = {StringOf(n, "type"), StringOf(n, "parent"), StringOf(n, "held")};
  for (const Json& o : origins->items()) out->origins[StringOf(o, "id")] = {StringOf(o, "profile"), StringOf(o, "parent"), StringOf(o, "pos")};
  for (const Json& item : files->items()) {
    const Json* list = item.Get("files");
    if (!list || !list->is_array()) continue;
    for (const Json& hash : list->items()) {
      if (hash.is_string()) out->files[StringOf(item, "id")].insert(hash.as_string());
    }
  }
  if (const Json* held = answer.Get("heldFiles"); held && held->is_array()) {
    for (const Json& hash : held->items()) {
      if (hash.is_string()) out->held_files.insert(hash.as_string());
    }
  }
  if (const Json* keep = answer.Get("keepFiles"); keep && keep->is_bool()) out->keep_files = keep->as_bool();
  return true;
}
// The Profile a live node is in; "" for one in the Trash (or under something that is), or that the tree does not have.
std::string LiveProfileOf(const History& hub, const std::string& id) {
  std::string at = id;
  for (size_t step = 0; step <= hub.nodes.size(); ++step) {
    const auto n = hub.nodes.find(at);
    if (n == hub.nodes.end() || n->second.parent == "trash") return std::string();
    if (n->second.parent == "root") return at;
    at = OwnerOf(n->second.parent);
  }
  return std::string();
}
bool InTrash(const History& hub, const std::string& id) {
  std::string at = id;
  for (size_t step = 0; step <= hub.nodes.size(); ++step) {
    const auto n = hub.nodes.find(at);
    if (n == hub.nodes.end()) return false;
    if (n->second.parent == "trash") return true;
    at = OwnerOf(n->second.parent);
  }
  return false;
}

// A Profile neither the record nor the Hub's tree has: purged before (its entry goes with the last of it), or never here. The journal and the record can still name it.
bool Gone(const History& hub, const Published& record, const std::string& profile) { return !record.entries.count(profile) && !hub.nodes.count(profile); }

// A Profile whose things may go: one that is gone, or one the person deleted that a send has seen the browser drop and that the Hub no longer has live. A mark alone does not do
// (a delete that did not happen and that no send has taken the mark off yet, whatever a phone has done to the Profile since; or one not sent yet): that is a kept Profile to every
// purge.
bool Deleted(const History& hub, const Published& record, const std::string& profile) {
  if (Gone(hub, record, profile)) return true;
  const auto e = record.entries.find(profile);
  return e != record.entries.end() && e->second.deleted_profile && e->second.gone_at && LiveProfileOf(hub, profile) != profile;
}

// Which Profile each node in the Trash belongs to, "" when nothing says. A kept Profile the record names comes first (the browser had it there: what may be a kept Profile's is never
// purged); then the Profile the Hub's journal last saw it live in (a phone may have moved it); the record; the Profile it sits inside; and last, for one with none of these, the ids
// this desktop makes from a Profile's ("<profile>_..." and "home-<profile>"). A Profile that is gone is no answer: a page that went from it to another is the other's, whichever of
// the journal and the record still names the first.
class Attribution {
 public:
  Attribution(const History& hub, const Published& record) : hub_(hub), record_(record) {
    for (const auto& [id, e] : record.entries) if (e.type == "profile") profiles_.insert(id);
    for (const auto& [id, n] : hub.nodes) if (n.type == "profile") profiles_.insert(id);
  }
  std::string Of(const std::string& id) {
    if (const auto done = known_.find(id); done != known_.end()) return done->second;
    known_[id] = std::string();  // a circle ends here
    return known_[id] = Find(id);
  }

 private:
  std::string Find(const std::string& id) {
    const auto told = record_.entries.find(id);
    // What the record has live is where its places say, whatever Profile it was made in or the journal saw it in: a Space that moved took it along.
    if (told != record_.entries.end() && !told->second.gone_at) {
      const std::string above = ProfileAbove(record_, id);
      if (!above.empty() && !Gone(hub_, record_, above) && !Deleted(hub_, record_, above)) return above;
    }
    std::string had = told == record_.entries.end() ? std::string() : told->second.owner;
    if (!had.empty() && Gone(hub_, record_, had)) had.clear();
    if (!had.empty() && !Deleted(hub_, record_, had)) return had;
    if (const auto seen = hub_.origins.find(id); seen != hub_.origins.end() && !seen->second.profile.empty() && !Gone(hub_, record_, seen->second.profile)) return seen->second.profile;
    if (!had.empty()) return had;
    const auto node = hub_.nodes.find(id);
    if (node != hub_.nodes.end()) {
      if (node->second.type == "profile") return id;
      const std::string up = OwnerOf(node->second.parent);
      if (node->second.parent != "trash" && hub_.nodes.count(up)) {
        if (const std::string inside = Of(up); !inside.empty()) return inside;
      }
    }
    for (const std::string& profile : profiles_) {
      if (id.compare(0, profile.size() + 1, profile + "_") == 0 || id == "home-" + profile) return profile;
    }
    return std::string();
  }
  const History& hub_;
  const Published& record_;
  std::set<std::string> profiles_;
  std::map<std::string, std::string> known_;
};

// SPEC 6.2: whether the list `key`, of a node of type `holder`, may hold a node of `type`.
bool ListMayHold(const std::string& key, const std::string& holder, const std::string& type) {
  if (IsFavParent(key)) return holder == "profile" && type == "pin";
  if (key.compare(0, 6, "today:") == 0) return holder == "space" && (type == "tab" || type == "split");
  if (key.compare(0, 8, "archive:") == 0) return holder == "space" && type != "space" && type != "profile";
  if (holder == "profile") return type == "space";
  if (holder == "space" || holder == "folder") return type == "folder" || type == "pin" || type == "split";
  return holder == "split" && (type == "pin" || type == "tab");
}
Json MoveOpOf(const std::string& id, const std::string& parent, const std::string& pos) {
  Json op = Json::MakeObject();
  op.Set("op", "node.move");
  op.Set("id", id);
  op.Set("parent", parent);
  op.Set("pos", ValidPos(pos) ? pos : std::string("i"));
  return op;
}
Json NodeOp(const char* name, const std::string& id) {
  Json op = Json::MakeObject();
  op.Set("op", name);
  op.Set("id", id);
  return op;
}
// Where a node of a Profile that stays goes back to, out of what is being purged: where the journal last saw it live, if that is still there; else the Profile's first Space; else
// the Trash, on its own.
Json Rescue(const History& hub, const std::string& id, const std::string& owner) {
  const std::string& type = hub.nodes.at(id).type;
  const auto seen = hub.origins.find(id);
  if (seen != hub.origins.end() && seen->second.profile == owner) {
    const std::string holder = OwnerOf(seen->second.parent);
    if (LiveProfileOf(hub, holder) == owner && ListMayHold(seen->second.parent, hub.nodes.at(holder).type, type)) return MoveOpOf(id, seen->second.parent, seen->second.pos);
  }
  if (LiveProfileOf(hub, owner) == owner) {
    if (type == "space") return MoveOpOf(id, owner, "i");
    for (const auto& [space, node] : hub.nodes) {
      if (node.type != "space" || node.parent != owner) continue;
      return MoveOpOf(id, type == "tab" ? "today:" + space : space, "i");
    }
  }
  return NodeOp("node.trash", id);
}

// A paired device as the "devices" action tells it.
struct Device {
  std::string id;
  bool member = false;  // not this desktop, and not the Recovery Kit
  int64_t acked = 0, seen = 0;
};
// The "devices" answer: the journal's head it was read at, this desktop's id, and the active devices. False when it is not one; throws ProtocolError("INTERNAL") for a device it cannot read.
bool ReadDevices(const Json& answer, int64_t* head, std::string* self, std::vector<Device>* out) {
  const Json* h = answer.is_null() ? nullptr : answer.Get("head");
  const Json* s = answer.is_null() ? nullptr : answer.Get("self");
  const Json* members = answer.is_null() ? nullptr : answer.Get("devices");
  if (!h || !h->is_int() || !s || !s->is_string() || !members || !members->is_array()) return false;
  *head = h->as_int();
  *self = s->as_string();
  out->clear();
  for (const Json& device : members->items()) {
    const Json* acked = device.Get("acked");
    const Json* seen = device.Get("seen");
    if (!acked || !acked->is_int() || !seen || !seen->is_int()) throw ProtocolError("INTERNAL", "devices");
    const std::string id = StringOf(device, "device");
    out->push_back({id, StringOf(device, "role") == "member" && id != *self, acked->as_int(), seen->as_int()});
  }
  return true;
}

// What it takes to remove a deleted Profile from the tree as it is.
struct PurgeSteps {
  std::vector<Json> rescues;        // first, if any: what belongs to a Profile that stays and sits inside, moved out
  std::set<std::string> rescued_into;  // the Profiles that stay which a move takes something into
  std::vector<Json> removal;        // then: the Profile's nodes into the Trash on their own where they are not yet, and purged
  std::set<std::string> removed;    // the Profile's nodes in the Trash
  std::set<std::string> files;      // the saved pages' files they name or have named (never another device's open tab's: those files stay, see PurgeNow)
  // Another device's open tabs (SPEC 6.10) under what is purged. Only its device may write one: no op here ever names it (a move or a trash of it is NOT_OWNER, and so is a closing).
  // `holders`: those a device that is an active member still has open (device -> its tabs): the purge waits (IN_USE, naming the device) until each is moved out or closed by its device,
  // since the purge of what it sits in would tombstone it and the device's next write of it would be refused (TOMBSTONED), losing the row, its id and its capture. A revoked device, or one
  // that is no member any more, holds nothing: its tabs go with the Space they sit in (an op of the purge names the container, not the tab). A tab under something that is rescued out
  // first (not purged) is not counted: it stays with it. Which devices are members is read at the same journal head as the tree (PurgeProfile).
  std::map<std::string, std::vector<std::string>> holders;
  // This computer's own open tabs inside what is purged: the first thing the purge does is close them (tab.close, no tombstone), as only this computer may, so that the purge never has to wait
  // for it and never tombstones a page this computer may yet write; `closing` are their ids. (Their files are no part of it: no purge deletes a file an open tab has named, desktop.h.)
  std::vector<Json> closes;
  std::vector<std::string> closing;
  std::vector<std::string> unattributed;  // in the Trash, and nothing says whose
  // What the browser still shows, under a Profile that stays, and the Hub has inside (apply.h moves it back). Never another device's open tab: the browser's own pin of that identity is
  // stale (the device that holds the node unpinned it elsewhere), nothing can move it, and who holds the purge up is the holder's membership (`holders`), not this.
  std::vector<std::string> shown;
};
PurgeSteps PlanPurge(const History& hub, const Published& record, const std::string& profile, const std::vector<Device>& devices) {
  PurgeSteps steps;
  Attribution whose(hub, record);
  auto deleted = [&hub, &record](const std::string& id) { return Deleted(hub, record, id); };
  // Whether another device has it open.
  auto elsewhere = [&hub](const std::string& id) {
    const auto n = hub.nodes.find(id);
    return n != hub.nodes.end() && !n->second.held.empty() && n->second.held != hub.self;
  };
  // Whether a device is an active member (the "devices" action lists active ones only), and not this desktop.
  auto active = [&devices](const std::string& id) {
    return std::any_of(devices.begin(), devices.end(), [&id](const Device& d) { return d.member && d.id == id; });
  };
  // Whether something it sits inside is a kept Profile's: it was put there since it was last seen live, and goes with that thing (back out of the Trash, if that is brought back).
  auto inside_kept = [&hub, &whose, &deleted, &profile](const std::string& id) {
    std::string at = id;
    for (size_t step = 0; step <= hub.nodes.size(); ++step) {
      const std::string& parent = hub.nodes.at(at).parent;
      at = OwnerOf(parent);
      if (parent == "trash" || !hub.nodes.count(at)) break;
      if (const std::string owner = whose.Of(at); !owner.empty() && owner != profile && !deleted(owner)) return true;
    }
    return false;
  };
  std::map<std::string, std::vector<std::string>> kids;
  for (const auto& [id, node] : hub.nodes) {
    kids[OwnerOf(node.parent)].push_back(id);
    if (!InTrash(hub, id) || inside_kept(id)) continue;
    if (elsewhere(id)) continue;  // another device's: never ours to move, trash or close; see `holders`
    const std::string owner = whose.Of(id);
    // One whose journal's word is all for a Profile that is gone stayed when that was purged (it was inside something kept): not this Profile's, and nothing to wait for.
    const auto seen = hub.origins.find(id);
    const bool left_behind = seen != hub.origins.end() && !seen->second.profile.empty() && Gone(hub, record, seen->second.profile);
    if (owner == profile) steps.removed.insert(id);
    else if (owner.empty() && !left_behind) steps.unattributed.push_back(id);
  }
  if (!hub.self.empty()) {
    for (const std::string& id : steps.removed) {
      const auto n = hub.nodes.find(id);
      if (n == hub.nodes.end() || n->second.type != "tab" || n->second.held != hub.self) continue;
      Json op = Json::MakeObject();
      op.Set("op", "tab.close");
      op.Set("id", id);
      steps.closes.push_back(std::move(op));
      steps.closing.push_back(id);
    }
  }
  std::vector<std::string> roots;  // the Profile's nodes with nothing of its own above them
  for (const std::string& id : steps.removed) {
    const std::string& parent = hub.nodes.at(id).parent;
    if (parent == "trash" || !steps.removed.count(OwnerOf(parent))) roots.push_back(id);
  }
  std::vector<std::string> strays;  // under the roots, and not the Profile's: they leave first, with what they hold
  std::set<std::string> under;
  std::vector<std::string> stack = roots;
  while (!stack.empty()) {
    const std::string id = stack.back();
    stack.pop_back();
    if (!under.insert(id).second) continue;
    for (const std::string& kid : kids[id]) {
      if (elsewhere(kid)) {
        // (one under something that is rescued goes with that, and is not purged; one of a device that is no active member goes with what it sits in)
        if (steps.removed.count(id) && active(hub.nodes.at(kid).held)) steps.holders[hub.nodes.at(kid).held].push_back(kid);
      } else if (steps.removed.count(id) && !steps.removed.count(kid)) strays.push_back(kid);
      stack.push_back(kid);
    }
  }
  for (const std::string& id : under) {
    if (elsewhere(id)) continue;  // another device's open tab: a stale pin of the browser's own with that id is no reason to wait (the holder's membership is)
    const auto told = record.entries.find(id);
    if (told == record.entries.end() || told->second.gone_at) continue;
    const std::string& owner = told->second.owner;
    if (!owner.empty() && owner != profile && !deleted(owner)) steps.shown.push_back(id);
  }
  std::sort(strays.begin(), strays.end());
  for (const std::string& id : strays) {
    const std::string owner = whose.Of(id);
    const auto told = record.entries.find(id);
    const bool closed = told != record.entries.end() && told->second.gone_at;
    // Another deleted Profile's goes to the Trash on its own, for that Profile's own purge; so does one the browser had closed, which stays closed.
    const Json op = owner.empty() || deleted(owner) || closed ? NodeOp("node.trash", id) : Rescue(hub, id, owner);
    steps.rescues.push_back(op);
    if (StringOf(op, "op") == "node.move") steps.rescued_into.insert(owner);
  }
  for (const std::string& id : roots) {
    if (hub.nodes.at(id).parent != "trash") steps.removal.push_back(NodeOp("node.trash", id));
  }
  for (const std::string& id : roots) steps.removal.push_back(NodeOp("node.purge", id));
  for (const std::string& id : steps.removed) {
    if (hub.keep_files) break;  // a Hub made by a move deletes no file (the desktop Hub enforces it too)
    if (!hub.nodes.at(id).held.empty()) continue;  // an open tab's file may be in a phone's Archive: it stays (SPEC 6.10)
    if (const auto named = hub.files.find(id); named != hub.files.end()) {
      for (const std::string& hash : named->second) {
        if (!hub.held_files.count(hash)) steps.files.insert(hash);  // (one an open tab has ever named is never deleted, whoever else names it: the desktop Hub filters them too)
      }
    }
  }
  return steps;
}

// The commands that carry `ops`, as the publisher's: at most kMaxPublishOps in each.
Json CommandsOf(const std::vector<Json>& ops) {
  Json commands = Json::MakeArray();
  for (size_t at = 0; at < ops.size(); at += kMaxPublishOps) {
    Json list = Json::MakeArray();
    for (size_t i = at; i < ops.size() && i < at + kMaxPublishOps; ++i) list.Push(ops[i]);
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    actor.Set("name", "browser");
    Json command = Json::MakeObject();
    command.Set("actor", std::move(actor));
    command.Set("ops", std::move(list));
    commands.Push(std::move(command));
  }
  return commands;
}

// The record without the purged Profile: its entry, and the others the tree no longer has that were its, or a Profile's that is gone.
void ForgetPurged(Published* record, const std::string& profile, const History& hub) {
  std::vector<std::string> gone;
  for (const auto& [id, e] : record->entries) {
    if (id == profile || (!hub.nodes.count(id) && (UnderProfile(*record, id, profile) || (!e.owner.empty() && Gone(hub, *record, e.owner))))) gone.push_back(id);
  }
  for (const std::string& id : gone) record->entries.erase(id);
  for (auto it = record->tabs.begin(); it != record->tabs.end();) {  // its open tabs (closed before the purge, so none is left on the Hub)
    if (it->second.owner == profile && !hub.nodes.count(it->first)) it = record->tabs.erase(it); else ++it;
  }
  record->owed.erase(profile);  // nothing is owed to a Profile that is gone
}

constexpr int64_t kDayInMs = 24LL * 60 * 60 * 1000;

// One deleted Profile whose time has come: what is left of it in the tree is removed, then its files and the journal's copies of it. Adds to `result` what it did or waits for. Who the devices are is read afresh with each look at the tree, and only a look whose two answers are
// of the same journal head counts (a phone paired between them would look like a non-member, and its open tab would be purged with the Space it is in).
void PurgeProfile(const HubCall& call, const std::string& profile, int64_t now_ms, Published* record, PurgeResult* result) {
  Published::Entry& entry = record->entries.at(profile);
  auto fail = [result](const std::string& error) {
    if (result->error.empty()) result->error = error;
  };
  auto wait = [result, &profile](const char* reason, std::vector<std::string> who = {}, std::vector<std::string> nodes = {}) {
    result->waiting.push_back({profile, reason, 0, std::move(who), std::move(nodes)});
  };
  // Before the purge, anything that turns up in the way (a change that has just arrived) starts the settling time again.
  auto not_ready = [&entry, &wait](const char* reason, std::vector<std::string> nodes = {}) {
    if (!entry.purged_seq) entry.ready_ms = 0;
    wait(reason, {}, std::move(nodes));
  };
  History hub;
  std::vector<Device> devices;
  auto read = [&call, &hub, &devices, &fail, &not_ready]() {
    hub = History();
    // The devices first, then the tree: both at one journal head, or neither (a pairing, a revocation or a phone's command between the two calls moves it).
    int64_t devices_head = 0;
    std::string self;
    if (!ReadDevices(AnswerOf(call("devices", "{}")), &devices_head, &self, &devices)) {
      fail("HUB_UNREADABLE");
      return false;
    }
    const std::string text = call("history", "{}");
    if (!ReadHistory(AnswerOf(text), &hub)) {
      fail("HISTORY_FAILED:" + ErrorOf(text));
      return false;
    }
    if (hub.head != devices_head) {
      not_ready("CHANGED");
      return false;
    }
    return true;
  };
  // Sends commands that hold only against the journal as it was looked at: the desktop refuses them (CHANGED) when anything has arrived since.
  bool refused = false;  // the desktop did nothing: the journal had moved on
  auto send = [&call, &hub, &fail, &not_ready, &profile, &refused](const std::vector<Json>& ops, const std::set<std::string>& nodes, const std::set<std::string>& files, int64_t* head) {
    auto list = [](const std::set<std::string>& values) {
      Json out = Json::MakeArray();
      for (const std::string& v : values) out.Push(v);
      return out;
    };
    Json args = Json::MakeObject();
    args.Set("profile", profile);
    args.Set("head", hub.head);
    args.Set("commands", CommandsOf(ops));
    args.Set("nodes", list(nodes));
    args.Set("files", list(files));
    const std::string text = call("purge", CanonicalJson(args));
    const Json answer = AnswerOf(text);
    const Json* at = answer.is_null() ? nullptr : answer.Get("head");
    if (at && at->is_int()) {
      if (head) *head = at->as_int();
      return true;
    }
    refused = ErrorOf(text) == "CHANGED";
    if (refused) not_ready("CHANGED"); else fail("PURGE_FAILED:" + ErrorOf(text));
    return false;
  };
  for (int round = 0;; ++round) {
    if (!read()) return;
    // A phone may have taken the Profile out of the Trash since the tree was read: what is looked at here is what the purge goes by.
    if (!entry.purged_seq && LiveProfileOf(hub, profile) == profile) {
      entry.trashed_ms = entry.trashed_seq = entry.observed_ms = entry.ready_ms = 0;
      return wait("NOT_TRASHED");
    }
    const PurgeSteps steps = PlanPurge(hub, *record, profile, devices);
    if (!steps.shown.empty()) return not_ready("IN_USE", steps.shown);
    if (!steps.holders.empty()) {  // a device that is still a member has open tabs in it: it moves or closes them, and nothing here writes them
      std::vector<std::string> who, tabs;
      for (const auto& [device, ids] : steps.holders) {
        who.push_back(device);
        tabs.insert(tabs.end(), ids.begin(), ids.end());
      }
      if (!entry.purged_seq) entry.ready_ms = 0;
      return wait("IN_USE", std::move(who), std::move(tabs));
    }
    if (!steps.closes.empty()) {  // this computer's own open tabs inside it: closed first, by this computer
      if (round > 0) return not_ready("IN_USE", steps.closing);  // (one that could not be closed is waited for)
      if (!send(steps.closes, {}, {}, nullptr)) return;
      continue;  // looked at again: only what really went is out of the way
    }
    if (!steps.rescues.empty()) {
      if (round > 0) {  // a move out that was refused is waited for as well
        std::vector<std::string> stuck;
        for (const Json& op : steps.rescues) stuck.push_back(StringOf(op, "id"));
        return not_ready("IN_USE", std::move(stuck));
      }
      // The commands may be made whatever comes back (the answer can be lost, or the sync after them fail): the browser is owed an apply round from here, until one has run.
      const std::set<std::string> was_owed = record->owed;
      record->owed.insert(steps.rescued_into.begin(), steps.rescued_into.end());
      if (!send(steps.rescues, {}, {}, nullptr)) {
        if (refused) record->owed = was_owed;  // nothing was done
        return;
      }
      continue;  // looked at again: only what really left is out of the way
    }
    if (steps.removal.empty() && entry.purged_seq) break;
    // (the purge takes along the open tabs inside them of a device that is no member any more)
    if (!send(steps.removal, steps.removed, steps.files, &entry.purged_seq)) return;
    break;
  }
  // The tree has none of it now. Its saved pages, and the journal's and the snapshot's copies of it.
  Json args = Json::MakeObject();
  args.Set("profile", profile);
  args.Set("through", entry.purged_seq);
  const std::string text = call("compact", CanonicalJson(args));
  const Json compacted = AnswerOf(text);
  const Json* through = compacted.is_null() ? nullptr : compacted.Get("compactedThrough");
  const Json* pending = compacted.is_null() ? nullptr : compacted.Get("pending");
  if (!through || !through->is_int() || !pending || !pending->is_int()) return fail("COMPACT_FAILED:" + ErrorOf(text));
  if (!read()) return;
  const PurgeSteps left = PlanPurge(hub, *record, profile, devices);
  if (through->as_int() < entry.purged_seq) {
    std::vector<std::string> behind;
    for (const Device& d : devices) {
      if (d.member && d.acked < entry.purged_seq && now_ms - d.seen <= kStaleDays * kDayInMs) behind.push_back(d.id);  // one not heard from for longer is compacted past
    }
    return wait("COMPACTING", std::move(behind));
  }
  if (pending->as_int() > 0) return wait("FILES");
  if (!left.removal.empty() || !left.rescues.empty()) return wait("CHANGED");
  if (!left.unattributed.empty()) return wait("UNATTRIBUTED", {}, left.unattributed);
  ForgetPurged(record, profile, hub);
  result->purged.push_back(profile);
}

}  // namespace

PurgeResult PurgeNow(const std::string& record_text, int64_t now_ms, const HubCall& call) {
  PurgeResult result;
  result.record = record_text;
  Published before, record;  // (outside the try: what a look that ends in an error has done is still told)
  try {
    if (!Published::Readable(record_text)) {
      result.error = "RECORD_UNREADABLE";
      return result;
    }
    before = Published::Parse(record_text);
    record = before;
    result.apply_owed = OwesARound(before);
    std::vector<std::string> deleted;
    for (const auto& [id, e] : record.entries) {
      if (e.type != "profile" || !e.deleted_profile) continue;
      if (e.gone_at) deleted.push_back(id);
      else result.waiting.push_back({id, "NOT_TRASHED", 0, {}, {}});
    }
    if (deleted.empty()) return result;
    // What is decided below holds for the journal as it is now: nothing of this desktop's waits to be sent, and nothing of the Hub's to be read.
    result.error = CatchUp(call);
    if (!result.error.empty()) return result;
    // The tree before the journal's head: a phone's change can arrive between two calls, and the head noted for a Profile seen in the Trash must not be older than what trashed it.
    const Json tree_answer = AnswerOf(call("tree", "{}"));
    int64_t head = 0;
    std::string self;
    std::vector<Device> devices;
    if (tree_answer.is_null() || !ReadDevices(AnswerOf(call("devices", "{}")), &head, &self, &devices)) {
      result.error = "HUB_UNREADABLE";
      return result;
    }
    const std::map<std::string, std::string> parents = HubParents(tree_answer);
    for (const std::string& profile : deleted) {
      if (!record.entries.count(profile)) continue;
      Published::Entry& entry = record.entries.at(profile);
      if (!entry.purged_seq) {  // not purged yet: whether its time has come
        if (const auto at = parents.find(profile); at != parents.end() && at->second != "trash") {
          // A phone took it out of the Trash: the count starts again when it is back there.
          entry.trashed_ms = entry.trashed_seq = entry.observed_ms = entry.ready_ms = 0;
          result.waiting.push_back({profile, "NOT_TRASHED", 0, {}, {}});
          continue;
        }
        if (!entry.trashed_ms) {
          entry.trashed_ms = now_ms;
          entry.trashed_seq = head;
        } else {
          // Only so much counts between two looks: a clock that was far off when first looked at, or is put forward, moves the start along with it.
          const int64_t gap = now_ms - entry.observed_ms;
          entry.trashed_ms += gap - std::clamp<int64_t>(gap, 0, kMaxLookGapMs);
        }
        entry.observed_ms = now_ms;
        entry.trashed_seq = std::min(entry.trashed_seq, head);  // a Hub that has gone back cannot be read further than it goes
        const int64_t due = entry.trashed_ms + kPurgeAfterMs;
        if (now_ms < due) {
          entry.ready_ms = 0;
          result.waiting.push_back({profile, "TOO_SOON", due, {}, {}});
          continue;
        }
        std::vector<std::string> behind;
        for (const Device& d : devices) {
          if (d.member && (d.acked < entry.trashed_seq || d.seen < due)) behind.push_back(d.id);
        }
        if (!behind.empty()) {
          entry.ready_ms = 0;
          result.waiting.push_back({profile, "DEVICE", due, std::move(behind), {}});
          continue;
        }
        if (!entry.ready_ms || now_ms < entry.ready_ms) entry.ready_ms = now_ms;
        if (now_ms < entry.ready_ms + kPurgeSettleMs) {
          result.waiting.push_back({profile, "SETTLING", entry.ready_ms + kPurgeSettleMs, {}, {}});
          continue;
        }
      }
      PurgeProfile(call, profile, now_ms, &record, &result);
    }
    LetGoOfOwed(&record, &parents);
    result.apply_owed = OwesARound(record);
    if (record.Serialize() != before.Serialize()) {
      result.record = record.Serialize();
      result.changed = true;
    }
  } catch (...) {
    // A rescue that went through is still to be brought in: that, and nothing else of what this look did, is kept.
    result = PurgeResult{"INTERNAL", record_text, false, {}, {}};
    result.apply_owed = OwesARound(record);
    if (record.owed != before.owed) {
      try {
        Published owed = before;
        owed.owed = record.owed;
        result.record = owed.Serialize();
        result.changed = true;
      } catch (...) {
      }
    }
  }
  return result;
}

}  // namespace crescent::sync
