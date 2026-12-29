// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/phone_sync_collect.h"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>

#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/hash/hash.h"
#include "crescent/phone_sync_files.h"
#include "base/hash/sha1.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/uuid.h"
#include "build/build_config.h"
#include "base/values.h"
#include "crescent/onboarding.h"
#include "crescent/workspace_registry.h"
#include "crescent/sidebar_outline.h"
#include "crescent/folder_registry.h"
#include "crescent/browser_import.h"
#include "crescent/imported_state.h"

namespace crescent::phone_sync {
namespace {

using crescent::sync::PublishNode;

bool Blank(const std::string& s) { return BlankName(s); }

PublishNode Group(const std::string& id, const char* type, const std::string& parent, const std::string& name, const std::string& icon) {
  PublishNode node;
  node.id = id;
  node.type = type;
  node.parent = parent;
  node.name = name;
  node.icon = icon;
  return node;
}

// Whether `title` is only the address shown as a title: a page that has not loaded has no title of its own, and the browser then shows its address without the scheme (and without a
// trailing slash). That is not a title, and must not replace a real one.
bool LooksLikeTheAddress(const std::string& title, const std::string& url) {
  auto plain = [](std::string text) {
    for (const char* scheme : {"https://", "http://"}) {
      if (text.rfind(scheme, 0) == 0) {
        text = text.substr(std::string(scheme).size());
        break;
      }
    }
    if (text.rfind("www.", 0) == 0) text = text.substr(4);
    while (!text.empty() && text.back() == '/') text.pop_back();
    return text;
  };
  return !title.empty() && plain(title) == plain(url);
}

// What is under one parent: indexes into the Profile's folders and pins, each in its own order.
struct Under {
  std::vector<size_t> folders, pins;
};

}  // namespace

void MarkImportedPins(const base::DictValue& library, CollectedProfile* profile) {
  const base::ListValue* nodes = library.FindList("nodes");
  if (!nodes) {
    return;
  }
  std::set<std::string> brought;
  for (const base::Value& value : *nodes) {
    const base::DictValue* node = value.GetIfDict();
    if (!node) {
      continue;
    }
    const std::string* id = node->FindString("id");
    const std::string* kind = node->FindString("kind");
    // What the import brought it as, which is not what it is now once the person has pinned or unpinned it.
    const std::string* category = node->FindString("imported_category");
    if (!category) {
      category = node->FindString("category");
    }
    if (id && kind && *kind == "tab" && category && (*category == "saved" || *category == "favorite")) {
      brought.insert(*id);
    }
  }
  for (CollectedPin& pin : profile->pins) {
    pin.imported = brought.contains(pin.identity);
  }
}

std::string MadeUpHomeId(const std::string& profile_id) {
  return "home-" + profile_id;
}

NodeIds::NodeIds() = default;
NodeIds::NodeIds(const NodeIds&) = default;
NodeIds::NodeIds(NodeIds&&) = default;
NodeIds& NodeIds::operator=(const NodeIds&) = default;
NodeIds& NodeIds::operator=(NodeIds&&) = default;
NodeIds::~NodeIds() = default;

NodeIds NodeIds::Parse(const std::string& text) {
  NodeIds out;
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  const base::DictValue* ids = parsed && parsed->FindInt("v") == 1 ? parsed->FindDict("ids") : nullptr;
  if (!ids) {
    return out;
  }
  for (const auto [key, hub_id] : *ids) {
    if (hub_id.is_string() && !hub_id.GetString().empty() && hub_id.GetString() != key) {
      out.Bind(key, hub_id.GetString());
    }
  }
  if (const base::ListValue* unrecovered = parsed->FindList("unrecovered")) {
    for (const base::Value& one : *unrecovered) {
      if (one.is_string()) out.unrecovered_.insert(one.GetString());
    }
  }
  out.number_ = static_cast<uint64_t>(std::max(0.0, parsed->FindDouble("n").value_or(0)));
  return out;
}

std::optional<NodeIds> NodeIds::Read(const std::string& text) {
  if (text.empty()) {
    return NodeIds();
  }
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  const base::DictValue* ids = parsed && parsed->FindInt("v") == 1 ? parsed->FindDict("ids") : nullptr;
  if (!ids) {
    return std::nullopt;
  }
  for (const auto [key, hub_id] : *ids) {
    if (!hub_id.is_string() || hub_id.GetString().empty()) {
      return std::nullopt;
    }
  }
  return Parse(text);
}

std::string NodeIds::Serialize() const {
  base::DictValue ids;
  for (const auto& [key, hub_id] : hub_of_) {
    ids.Set(key, hub_id);
  }
  base::DictValue out = base::DictValue().Set("v", 1).Set("ids", std::move(ids));
  if (number_) out.Set("n", static_cast<double>(number_));
  if (!unrecovered_.empty()) {
    base::ListValue unrecovered;
    for (const std::string& profile : unrecovered_) unrecovered.Append(profile);
    out.Set("unrecovered", std::move(unrecovered));
  }
  return base::WriteJson(out).value_or(std::string());
}

void NodeIds::Bind(const std::string& key, const std::string& hub_id) {
  if (const auto now = hub_of_.find(key); now != hub_of_.end() && now->second == hub_id) {
    return;  // already so: nothing is added, the text is not kept again
  }
  if (const auto old = key_of_.find(hub_id); old != key_of_.end()) {
    hub_of_.erase(old->second);  // one Hub id, one node
  }
  if (const auto old = hub_of_.find(key); old != hub_of_.end()) {
    key_of_.erase(old->second);
  }
  hub_of_[key] = hub_id;
  key_of_[hub_id] = key;
  Changed();
}

void NodeIds::Keep(const std::string& profile, const std::string& raw, const std::string& hub_id) {
  const std::string key = profile + "_" + raw;
  if (key == hub_id) {
    // The id the browser would make is the Hub's: no entry is needed, and any the key had is let go. One Hub id, one node: whichever other node was bound to it lets go too (a Space that went
    // to another Profile and is back: the id it has there is this one again, and the other Profile's binding is not a node of its any more).
    if (const auto other = key_of_.find(hub_id); other != key_of_.end()) {
      hub_of_.erase(other->second);
      key_of_.erase(other);
      Changed();
    }
    if (const auto old = hub_of_.find(key); old != hub_of_.end()) {
      key_of_.erase(old->second);
      hub_of_.erase(old);
      Changed();
    }
    return;
  }
  Bind(key, hub_id);
}

bool KeepMovedSpace(const MovedSpace& moved, NodeIds* ids) {
  if (moved.from_profile.empty() || moved.to_profile.empty() || moved.from_profile == moved.to_profile) {
    return false;
  }
  const std::string made_up = MadeUpHomeId(moved.from_profile);
  bool bound = false;
  auto keep = [&](const std::string& from_raw, const std::string& to_raw) {
    if (from_raw.empty() || to_raw.empty() || from_raw == made_up) {
      return;
    }
    // With the Hub ids resolved when the move began the transfer is an assignment, the same however often it is applied. Without them (a move whose ids could not be read then) a node of the
    // receiving Profile that already has an id of its own is a replay's: the old Profile's binding went with the first transfer, so what it has now is a fallback, never the answer.
    const auto resolved = moved.hubs.find(from_raw);
    if (resolved == moved.hubs.end() && ids->IsBound(moved.to_profile, to_raw)) {
      return;
    }
    const uint64_t before = ids->revision();
    ids->Keep(moved.to_profile, to_raw, resolved != moved.hubs.end() ? resolved->second : ids->HubId(moved.from_profile, from_raw));
    bound = bound || ids->revision() != before;
  };
  keep(moved.space_from, moved.space_to);
  for (const auto& [from_raw, to_raw] : moved.folders) {
    keep(from_raw, to_raw);
  }
  for (const std::string& pin : moved.pins) {
    keep(pin, pin);
  }
  return bound;
}

std::string NodeIds::HubId(const std::string& profile, const std::string& raw) const {
  const std::string key = profile + "_" + raw;
  const auto found = hub_of_.find(key);
  return found != hub_of_.end() ? found->second : key;
}

std::optional<std::string> NodeIds::RawId(const std::string& profile, const std::string& hub_id) const {
  const std::string prefix = profile + "_";
  std::string key = hub_id;
  if (const auto found = key_of_.find(hub_id); found != key_of_.end()) {
    key = found->second;
  } else if (hub_of_.contains(hub_id)) {
    return std::nullopt;  // the browser's id of the form, published under another (a phone's): this text names no node of the Hub's
  }
  if (key.size() <= prefix.size() || key.compare(0, prefix.size(), prefix) != 0) {
    return std::nullopt;
  }
  return key.substr(prefix.size());
}

// A SHA-1 of the text shaped as a UUID (as crescent/browser_import.cc's ImportUUID does): a made-up local id, not a security digest.
std::string AdoptedRawId(const std::string& profile, const std::string& hub_id, int salt) {
  std::string hex = base::ToLowerASCII(base::HexEncode(base::SHA1HashString("crescent/phone-sync/" + profile + "/" + hub_id + "#" + base::NumberToString(salt))));
  hex[12] = '5';
  hex[16] = '8';
  return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" + hex.substr(20, 12);
}

std::string NodeIds::Adopt(const std::string& profile, const std::string& hub_id, const std::function<bool(const std::string& raw)>& taken) {
  if (std::optional<std::string> raw = RawId(profile, hub_id); raw && base::Uuid::ParseLowercase(*raw).is_valid()) {
    return *raw;  // one the browser had (it comes back with its id), or one already made
  }
  std::string raw;
  if (const base::Uuid uuid = base::Uuid::ParseCaseInsensitive(hub_id); uuid.is_valid()) {
    raw = uuid.AsLowercaseString();
  }
  // Anything else (or a UUID the Profile already uses for something else) gets one made from it: the same text always gives the same id, unless that one is taken too.
  for (int salt = 0; raw.empty() || taken(raw) || hub_of_.contains(profile + "_" + raw); ++salt) raw = AdoptedRawId(profile, hub_id, salt);
  if (profile + "_" + raw != hub_id) {
    Bind(profile + "_" + raw, hub_id);
  }
  return raw;
}

CollectedSpace CollectedSpaceOf(const base::DictValue& record) {
  const auto text = [&record](const char* key) {
    const std::string* found = record.FindString(key);
    return found ? *found : std::string();
  };
  return {text("id"), text("name"), text("icon"), record.FindBool(kSpaceStandInKey).value_or(false), StandInInheritedPins(record), text(kSpaceHubIdKey)};
}

bool StandInIsClaimed(const CollectedProfile& profile, const CollectedSpace& space) {
  const bool pin = std::any_of(profile.pins.begin(), profile.pins.end(), [&](const CollectedPin& one) {
    const std::string_view url = one.url;
    return !one.favorite && one.space == space.id && !space.inherited_pins.contains(one.identity) && !one.put_elsewhere && url.substr(0, url.find_first_of("?#")) != kGuideURL;
  });
  return pin || std::any_of(profile.folders.begin(), profile.folders.end(), [&](const CollectedFolder& folder) { return !folder.local_welcome && folder.space == space.id; });
}

std::optional<CollectedProfile> ProfileFromRegistry(const std::string& id, const std::string& name, const std::string& emoji, const base::DictValue* registry) {
  if (!base::Uuid::ParseLowercase(id).is_valid()) {
    return std::nullopt;
  }
  CollectedProfile out;
  out.id = id;
  out.name = name;
  out.emoji = emoji;
  if (registry && !registry->empty()) {
    if (registry->FindInt("version") != 1 || !registry->FindList("spaces") || registry->FindList("spaces")->empty()) {
      return std::nullopt;
    }
    std::set<std::string> seen;
    for (const base::Value& value : *registry->FindList("spaces")) {
      const base::DictValue* space = value.GetIfDict();
      const std::string* space_id = space ? space->FindString("id") : nullptr;
      const std::string* space_name = space ? space->FindString("name") : nullptr;
      if (!space_id || !space_name || !base::Uuid::ParseLowercase(*space_id).is_valid() || !seen.insert(*space_id).second || space_name->empty()) {
        return std::nullopt;
      }
      if (space->FindBool("draft").value_or(false)) {
        out.unfinished_first = out.unfinished_first || out.spaces.empty();
        continue;  // a Space the person has not finished making
      }
      out.spaces.push_back(CollectedSpaceOf(*space));
    }
  }
  return out;
}

std::optional<CollectedProfile> ParseWindowlessProfile(std::string_view preferences, const std::string& name) {
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(preferences, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  const base::DictValue* crescent = parsed ? parsed->FindDict("crescent") : nullptr;
  if (!crescent) {
    return std::nullopt;
  }
  const std::string* id = crescent->FindString("profile_id");
  if (!id) {
    return std::nullopt;
  }
  // A registry that is there and is not a dictionary cannot be read.
  const base::Value* registry = crescent->Find("workspace_registry");
  if (registry && !registry->is_dict()) {
    return std::nullopt;
  }
  const std::string* emoji = crescent->FindString("profile_emoji");
  std::optional<CollectedProfile> out = ProfileFromRegistry(*id, name, emoji ? *emoji : std::string(), registry ? &registry->GetDict() : nullptr);
  if (out) {
    out->emptied_on_purpose = crescent->FindBool("spaces_removed").value_or(false);
    if (const base::DictValue* marks = crescent->FindDict("sync_marks")) out->stamp = StampFromPref(*marks);
    if (const std::string* trashed = crescent->FindString("trashed_space")) out->removed_space = *trashed;
    if (const base::ListValue* removed = crescent->FindList("removed_pins")) {
      for (const base::Value& entry : *removed)
        if (entry.is_string()) out->removed_pins.insert(entry.GetString());
    }
    if (const base::ListValue* markers = crescent->FindList("removal_markers")) {
      for (const base::Value& entry : *markers) {
        const base::DictValue* dict = entry.GetIfDict();
        if (!dict) continue;
        const auto text = [dict](const char* key) {
          const std::string* field = dict->FindString(key);
          return field ? *field : std::string();
        };
        crescent::removals::Marker marker;
        marker.id = text("id");
        marker.thing = text("thing");
        marker.type = text("type");
        marker.vault = text("vault");
        marker.hub = text("hub");
        crescent::removals::SetMovedTo(&marker, text("to"), text("to_profile"));
        if (crescent::removals::MarkerIsWhole(marker)) out->markers.push_back(std::move(marker));
      }
    }
  }
  // The folders and the kept pins, for a send that speaks for a Profile with no window. Only when everything needed to say what the Profile has is there and valid: a Space, a registry and folder list that
  // read, and a kept list (a Profile that never kept one says nothing of its pins). A Profile whose last Space was deleted on purpose is listed as before.
  if (out && !out->emptied_on_purpose && !out->spaces.empty() && !out->unfinished_first) {
    const base::ListValue* kept = crescent->FindList("kept_pins");
    const base::DictValue* registry_dict = registry && registry->is_dict() ? &registry->GetDict() : nullptr;
    const base::Value* folders_value = crescent->Find("sidebar_folders");
    const bool folders_ok = !folders_value || (folders_value->is_dict() && (folders_value->GetDict().empty() || (registry_dict && IsValidSidebarFolders(folders_value->GetDict(), *registry_dict))));
    if (kept && registry_dict && IsValidWorkspaceRegistry(*registry_dict) && folders_ok) {
      const auto text = [](const base::DictValue& record, const char* key) {
        const std::string* field = record.FindString(key);
        return field ? *field : std::string();
      };
      if (folders_value && !folders_value->GetDict().empty()) {
        for (const base::Value& value : *folders_value->GetDict().FindList("folders")) {
          if (const base::DictValue* folder = value.GetIfDict()) {
            const OutlinePlacement placement = ReadOutlinePlacement(*folder);
            out->folders.push_back({text(*folder, "id"), text(*folder, "name"), text(*folder, "space_id"), text(*folder, "parent_id"), placement.before_pin, placement.slot,
                                    folder->FindBool(kLocalWelcomeFolderKey).value_or(false)});
          }
        }
      }
      std::set<std::string> seen;
      for (const base::Value& entry : *kept) {
        const base::DictValue* record = entry.GetIfDict();
        if (!record) continue;
        KeptPinRead pin;
        pin.identity = text(*record, "id");
        pin.url = text(*record, "url");
        if (pin.identity.empty() || pin.url.empty() || !seen.insert(pin.identity).second) continue;  // (as DecodeKeptPins reads the list)
        pin.title = text(*record, "title");
        pin.name = text(*record, "name");
        pin.space = text(*record, "space");
        pin.folder = text(*record, "folder");
        pin.put_elsewhere = !text(*record, "own_space").empty() || !text(*record, "own_folder").empty();
        pin.favorite = record->FindBool("favorite").value_or(false);
        int64_t snooze = 0;
        if (!base::StringToInt64(text(*record, "snooze"), &snooze)) snooze = 0;
        pin.snooze_until_ms = snooze;
        out->kept_read.push_back(std::move(pin));
      }
      // An import's library stays in the preferences for good. Its pages that are not pins yet are the Profile's too, and only a window makes them: until then the Profile is not read without one.
      const base::Value* imported = crescent->Find("imported_library");
      out->windowless_read = !imported || (imported->is_dict() && (imported->GetDict().empty() || (IsValidImportedLibrary(imported->GetDict()) && PendingImportedPins(imported->GetDict(), {}, seen).empty())));
    }
  }
  return out;
}

std::optional<std::string> ReadProfileIdClaim(std::string_view preferences) {
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(preferences, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  if (!parsed) {
    return std::nullopt;
  }
  const base::DictValue* crescent = parsed->FindDict("crescent");
  const std::string* id = crescent ? crescent->FindString("profile_id") : nullptr;
  return id ? *id : std::string();
}

std::string ParseProfileIdClaim(std::string_view preferences) {
  return ReadProfileIdClaim(preferences).value_or(std::string());
}

void SetAside(const crescent::removals::Marker& marker, const std::string& profile, const NodeIds* ids, crescent::sync::PublishSnapshot* snapshot) {
  const auto node_id = [&](const std::string& of, const std::string& raw) { return ids ? ids->HubId(of, raw) : of + "_" + raw; };
  snapshot->set_aside.insert(node_id(profile, marker.thing));
  if (!marker.to.empty()) snapshot->awaited.insert(node_id(marker.to_profile, marker.to));
}

void AppendProfile(const CollectedProfile& read, crescent::sync::PublishSnapshot* snapshot, const NodeIds* ids, bool covered, crescent::removals::Noted* noted) {
  if (read.id.empty()) {
    return;
  }
  CollectedProfile trimmed;  // a Profile that is not read: its node and Spaces, no folders and no pins
  if (covered && read.windowless_read) {
    snapshot->covered.insert(read.id);
    snapshot->windowless.insert(read.id);  // (read from its preferences: nothing is said of its open tabs, unless its last window was closed in this run)
    if (read.closed_all_windows) snapshot->no_open_tabs.insert(read.id);
  } else if (!covered) {
    trimmed.id = read.id;
    trimmed.name = read.name;
    trimmed.emoji = read.emoji;
    trimmed.spaces = read.spaces;
    trimmed.unfinished_first = read.unfinished_first;
    if (read.closed_all_windows) {
      snapshot->no_open_tabs.insert(read.id);
    }
    if (EmptiedOnPurpose(read)) snapshot->emptied.insert(read.id);  // its Spaces go to the Trash, its Favorites and anything else outside a Space stay as the Hub has them
  } else {
    snapshot->covered.insert(read.id);
  }
  const CollectedProfile& profile = covered ? read : trimmed;
  snapshot->nodes.push_back(Group(profile.id, "profile", "root", ProfileNodeName(profile.name), profile.emoji));
  if (profile.unfinished_first) {
    snapshot->unfinished_first.insert(profile.id);
  }

  const std::string made_up = MadeUpHomeId(profile.id);
  // The node id of a Space, folder or pin of this Profile.
  auto node_id = [&](const std::string& raw) { return raw == made_up ? raw : ids ? ids->HubId(profile.id, raw) : profile.id + "_" + raw; };
  // A Space the person deleted as the Profile's last: spoken for whatever the Profile is now (it may have a window, or a new Home).
  // (kProfileTrashedSpacePref: every such Space, comma-separated; each is the Profile's own, so the record's places under it are this Profile's to speak for.)
  for (size_t start = 0; start <= read.removed_space.size();) {
    const size_t comma = read.removed_space.find(',', start);
    const std::string one = read.removed_space.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    if (!one.empty()) snapshot->removed_spaces.emplace(node_id(one), profile.id);
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  // The browser keeps its pins across restarts and notes those removed (crescent/kept_pins.h), so that a pin lost at a start is told from one the person removed.
  snapshot->pins_kept = true;
  for (const std::string& identity : profile.removed_pins) snapshot->removed_pins[profile.id].insert(node_id(identity));
  // The deletions the person made here (docs/plans/removals-without-questions.md, 7.1): a thing the browser lacks with no marker was lost, and is brought back. A Profile that is not read cannot say what
  // is in its folders and pins, only its Spaces.
  if (noted && noted->on) {
    snapshot->removals_noted = true;
    std::vector<crescent::removals::Marker> markers = read.markers;
    crescent::removals::Present present;
    for (const CollectedSpace& space : profile.spaces) present.spaces.insert(space.id);
    for (const CollectedFolder& folder : profile.folders) present.folders.insert(folder.id);
    for (const CollectedPin& pin : profile.pins) present.pins.insert(pin.identity);
    crescent::removals::DropPresent(&markers, present, covered, covered, true, &noted->withdrawn);
    const crescent::removals::Use use = crescent::removals::UseMarkers(markers, noted->vault, noted->file, [&](const std::string&, const std::string& thing) { return node_id(thing); });
    for (const auto& [hub, marker] : use.removals) snapshot->removals[hub] = {.marker = marker, .profile = profile.id};  // (the Profile whose preferences hold the marker: the mark names it)
    for (const auto& [hub, there] : use.moved) {
      crescent::sync::PublishSnapshot::Removal& removal = snapshot->removals[hub];
      removal.to = ids ? ids->HubId(there.second, there.first) : there.second + "_" + there.first;
      removal.to_profile = there.second;
    }
    for (const crescent::removals::Marker& marker : markers)
      if (use.contradicted.contains(marker.id)) SetAside(marker, profile.id, ids, snapshot);
    noted->use.finished.insert(use.finished.begin(), use.finished.end());
    noted->use.other_vault.insert(use.other_vault.begin(), use.other_vault.end());
    noted->use.contradicted.insert(use.contradicted.begin(), use.contradicted.end());
  }

  std::set<std::string> space_ids;
  std::set<std::string> unclaimed_stand_ins;  // Spaces kept only as a place to open pages in: nothing of theirs is published, their open tabs included (a web tab opened there does not claim one)
  std::vector<std::string> space_order;
  for (const CollectedSpace& space : profile.spaces) {
    if (space.id.empty()) {
      continue;
    }
    // A stand-in (a Space only for opening pages in, while the Hub's Profile has none) is not published until something of the person's is in it (StandInIsClaimed); a rename or an icon takes the flag off.
    // One that stands for a Space of the Hub (mac_sync.cc: BindStandIns, once the Hub's Profile got its first) is that Space.
    if (space.stand_in && !(ids && ids->IsBound(profile.id, space.id)) && !StandInIsClaimed(profile, space)) {
      unclaimed_stand_ins.insert(space.id);
      snapshot->stand_in_spaces.insert(node_id(space.id));  // a node of the snapshot the publisher never sends (PublishSnapshot::stand_in_spaces); the Hub's Spaces are made all the same
    }
    if (!space_ids.insert(space.id).second) {
      continue;
    }
    space_order.push_back(space.id);
    snapshot->nodes.push_back(Group(node_id(space.id), "space", profile.id, space.name, space.icon));
  }
  // A Profile with no Space of its own is the Profile node and its Favorites, and nothing else: no Home is made up for it (it was, once, and a second computer made it a real Space of its own in a Profile the
  // person had emptied: 2026-12-14). What is not in a Space (pins, folders, open tabs: a Profile with no Space has no window and holds none in normal use) is not published.
  const bool no_space = space_order.empty();
  // Whether a real Space of the browser is bound to this Profile's "home-<profile>" (the id binding): if it goes, the person deleted it, and the Hub's node goes with it (PublishSnapshot::bound_homes).
  if (ids && ids->RawId(profile.id, made_up)) snapshot->bound_homes.insert(made_up);
  const std::string default_space = no_space ? std::string() : space_order.front();

  // Where each folder and pin is: a folder under the folder it says if there is one, else at the top of its Space (the first Space when that is not one the Profile has); a pin in its
  // folder, or its Space, or the first one; a Favorite under the Profile's Favorites.
  std::set<std::string> folder_ids;
  std::map<std::string, std::string> local_folders;
  for (const CollectedFolder& folder : profile.folders) {
    if (folder.local_welcome) {
      local_folders.emplace(folder.id, folder.parent);
    } else if (!folder.id.empty()) {
      folder_ids.insert(folder.id);
    }
  }
  // The local welcome folder keeps its identity across renames and moves.
  // Any web pages or folders the person puts in it sync under the nearest
  // shared parent, without publishing the built-in folder itself.
  auto shared_parent = [&](std::string folder, const std::string& space) {
    for (size_t depth = 0; depth < local_folders.size(); ++depth) {
      auto local = local_folders.find(folder);
      if (local == local_folders.end()) break;
      folder = local->second;
    }
    return folder_ids.contains(folder) ? folder : space_ids.contains(space) ? space : default_space;
  };
  // Whether the place a pin or folder says it has is not here, so that it is shown somewhere else: the folder it names is gone (it shows at the top of its Space), or it names no folder and its Space is gone (it is put in the first
  // Space). Either is not its place, and sending where it is shown would be a move the person never made. (The local welcome folder is a place: it syncs under its nearest shared parent.)
  auto OwnPlaceMissing = [&](const std::string& folder, const std::string& space) {
    if (default_space.empty()) return false;
    if (!folder.empty()) return !folder_ids.contains(folder) && !local_folders.contains(folder);
    return !space_ids.contains(space);
  };
  const std::string favorites = "fav:" + profile.id;
  std::map<std::string, Under> under;  // by the parent's raw id (or the Favorites list's)
  std::set<std::string> seen_folders;
  for (size_t i = 0; i < profile.folders.size() && !no_space; ++i) {
    const CollectedFolder& folder = profile.folders[i];
    if (folder.id.empty() || folder.local_welcome || !seen_folders.insert(folder.id).second) {
      continue;
    }
    const std::string parent = shared_parent(folder.parent, folder.space);
    if (noted && OwnPlaceMissing(folder.parent, folder.space)) snapshot->displaced.insert(node_id(folder.id));
    under[parent].folders.push_back(i);
  }
  std::set<std::string> pin_ids;
  for (size_t i = 0; i < profile.pins.size(); ++i) {
    const CollectedPin& pin = profile.pins[i];
    const std::string_view url = pin.url;
    if (url.substr(0, url.find_first_of("?#")) == kGuideURL) continue;
    if (pin.identity.empty() || !pin_ids.insert(pin.identity).second || (no_space && !pin.favorite)) {
      continue;
    }
    const std::string parent = pin.favorite ? favorites : shared_parent(pin.folder, pin.space);
    // (a pin in a stand-in that is not the person's is one the browser put there because its own Space was lost)
    if (noted && !pin.favorite && (OwnPlaceMissing(pin.folder, pin.space) || pin.put_elsewhere || unclaimed_stand_ins.contains(pin.space))) snapshot->displaced.insert(node_id(pin.identity));
    under[parent].pins.push_back(i);
  }

  // One list at a time, in the order the sidebar shows it: before each pin the folders placed there, a folder with no place at the top of a Space and after the pins of a folder.
  std::vector<std::string> lists = space_order;
  for (const CollectedFolder& folder : profile.folders) {
    if (!folder.id.empty() && !folder.local_welcome) {
      lists.push_back(folder.id);
    }
  }
  lists.push_back(favorites);
  std::set<std::string> done;
  for (const std::string& list : lists) {
    const auto found = under.find(list);
    if (found == under.end() || !done.insert(list).second) {
      continue;
    }
    std::vector<std::string> pins;
    for (size_t i : found->second.pins) {
      pins.push_back(profile.pins[i].identity);
    }
    std::vector<OutlinePlacement> placements;
    for (size_t i : found->second.folders) {
      OutlinePlacement placement;
      placement.before_pin = profile.folders[i].before_pin;
      placement.slot = profile.folders[i].slot;
      placements.push_back(std::move(placement));
    }
    const bool at_top_of_a_space = space_ids.count(list) > 0;
    const std::string parent_node = list == favorites ? favorites : node_id(list);
    for (const OutlineItem& item : OrderOutlineList(pins, placements, /*unplaced_first=*/at_top_of_a_space)) {
      if (item.folder) {
        const CollectedFolder& folder = profile.folders[found->second.folders[item.index]];
        snapshot->nodes.push_back(Group(node_id(folder.id), "folder", parent_node, folder.name, std::string()));
      } else {
        const CollectedPin& pin = profile.pins[found->second.pins[item.index]];
        PublishNode node;
        node.id = node_id(pin.identity);
        node.type = "pin";
        node.parent = parent_node;
        node.url = pin.url;
        node.imported = pin.imported;
        node.snooze = pin.snooze;
        node.page_title = Blank(pin.name);
        node.title = !node.page_title ? pin.name : !Blank(pin.title) && !LooksLikeTheAddress(pin.title, pin.url) ? pin.title : std::string();  // not known: the planner keeps the one the Hub has, or uses the address
        snapshot->nodes.push_back(std::move(node));
      }
    }
  }

  // The open Today tabs, each under its Space's Today. Under the Space it says, or the first one when it says none the Profile has; with the id a pin of the same page would have (so that Cmd+D
  // is a move on the Hub and not a close and a new node). A pin of the same identity is the pin: never a second node, nor two tabs of one identity.
  std::set<std::string> tab_ids;
  for (const CollectedTab& tab : profile.tabs) {
    if (no_space || unclaimed_stand_ins.contains(tab.space) || tab.identity.empty() || pin_ids.contains(tab.identity) || !tab_ids.insert(tab.identity).second) {
      continue;
    }
    PublishNode node;
    node.id = node_id(tab.identity);
    node.type = "tab";
    node.parent = "today:" + node_id(space_ids.contains(tab.space) ? tab.space : default_space);
    node.url = tab.url;
    node.title = !Blank(tab.title) && !LooksLikeTheAddress(tab.title, tab.url) ? tab.title : std::string();
    node.viewed_ms = tab.viewed_ms;
    snapshot->nodes.push_back(std::move(node));
  }
}

std::optional<ShareSettings> ParseShareSettings(std::string_view text) {
  ShareSettings out;
  if (base::TrimWhitespaceASCII(text, base::TRIM_ALL).empty()) {
    return out;  // no file: the defaults
  }
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!parsed) {
    return std::nullopt;
  }
  const std::optional<bool> open_tabs = parsed->FindBool("open_tabs");
  const base::Value* name = parsed->Find("name");
  if ((parsed->Find("open_tabs") && !open_tabs) || (name && !name->is_string())) {
    return std::nullopt;
  }
  out.open_tabs = open_tabs.value_or(true);
  out.name = name ? name->GetString() : std::string();
  return out;
}

std::string SerializeShareSettings(const ShareSettings& settings) {
  std::string out;
  base::JSONWriter::Write(base::DictValue().Set("open_tabs", settings.open_tabs).Set("name", settings.name), &out);
  return out;
}

std::string ShownComputerName(std::string_view typed, std::string_view system_name) {
  const std::string_view name_to_use = base::TrimWhitespaceASCII(typed, base::TRIM_ALL).empty() ? system_name : typed;
  // The publisher cuts, cleans and defaults the name by one rule (native/core/sync/publisher.h: DeviceLabelJson); this is that rule's answer.
  const std::optional<base::DictValue> label = base::JSONReader::ReadDict(crescent::sync::DeviceLabelJson(std::string(name_to_use), std::string()), base::JSON_PARSE_RFC);
  const std::string* name = label ? label->FindString("name") : nullptr;
  return name ? *name : std::string("Computer");
}

std::string ThisPlatform() {
#if BUILDFLAG(IS_MAC)
  return "macos";
#elif BUILDFLAG(IS_WIN)
  return "windows";
#else
  return "linux";
#endif
}

void SetOpenTabFields(const ShareSettings& settings, crescent::sync::PublishSnapshot* snapshot, const std::map<std::string, crescent::sync::OpenTabSaved>* saved) {
  snapshot->open_tabs = settings.open_tabs;
  if (saved && settings.open_tabs) snapshot->open_tab_saved = *saved;  // (not copied while the tabs are not shared: nothing reads it then)
  snapshot->device_name = ShownComputerName(settings.name, settings.system_name);
  snapshot->device_platform = ThisPlatform();
}

std::map<std::string, uint64_t> LibraryKeys(const crescent::sync::PublishSnapshot& snapshot) {
  const std::map<std::string, std::string> profile_of = ProfilesOfNodes(snapshot);
  std::map<std::string, std::string> texts;
  for (const std::string& id : snapshot.covered) texts[id];
  for (const crescent::sync::PublishNode& n : snapshot.nodes) {
    if (n.type == "tab") continue;
    const auto owner = profile_of.find(n.id);
    const auto text = owner != profile_of.end() ? texts.find(owner->second) : texts.end();
    if (text == texts.end()) continue;
    for (const std::string* field : {&n.id, &n.type, &n.parent, &n.name, &n.icon, &n.url}) text->second += *field + "\x1f";
    text->second += base::NumberToString(n.snooze.value_or(0)) + "\n";
  }
  for (const auto& [thing, removal] : snapshot.removals) {
    if (const auto text = texts.find(removal.profile); text != texts.end()) text->second += "-" + thing + "\n";
  }
  std::map<std::string, uint64_t> out;
  for (const auto& [id, text] : texts) out[id] = base::FastHash(text);
  return out;
}

std::set<std::string> UnsentLibraries(const std::map<std::string, uint64_t>& now, const std::map<std::string, uint64_t>& sent) {
  std::set<std::string> out;
  for (const auto& [id, key] : now) {
    const auto told = sent.find(id);
    if (told == sent.end() || told->second != key) out.insert(id);
  }
  return out;
}

uint64_t SnapshotKey(const crescent::sync::PublishSnapshot& snapshot, bool with_pin_titles, bool with_open_tabs) {
  const bool tabs = with_open_tabs && snapshot.open_tabs;
  std::string text;
  for (const std::string& id : snapshot.covered) {
    text += "C" + id + "\n";
  }
  for (const std::string& id : snapshot.emptied) {
    text += "E" + id + "\n";
  }
  for (const auto& [id, owner] : snapshot.removed_spaces) {
    text += "R" + id + "\t" + owner + "\n";
  }
  // A new marker is something to send, though no node changed.
  if (snapshot.removals_noted) {
    text += "M\n";
    for (const auto& [id, removal] : snapshot.removals) {
      text += "M" + id + "\t" + removal.marker + "\t" + removal.profile + (removal.to_profile.empty() || snapshot.library.contains(removal.to_profile) ? "\n" : "\tgone\n");
    }
  }
  for (const crescent::sync::PublishNode& n : snapshot.nodes) {
    if (n.type == "tab" && !tabs) {
      continue;  // not shared: the open tabs are no part of what is sent, and the churn of a person browsing must not start a send that has nothing to send
    }
    // The snooze is in both keys: it is part of what a pin is, and a snooze changed on its own (the person's, or a phone's brought in) must be sent without waiting for something else to
    // change. "-" for a pin whose snooze is not known, which is not the same as awake.
    text += n.id + "\t" + n.type + "\t" + n.parent + "\t" + n.name + "\t" + n.icon + "\t" + n.theme + "\t" + n.url + "\t" +
            ((n.type == "pin" || n.type == "tab") && !with_pin_titles ? std::string() : n.title) + "\t" + (n.snooze ? base::NumberToString(*n.snooze) : std::string("-")) + "\n";
  }
  // Whether this computer shares its open tabs, and under what name, are part of what is sent.
  if (tabs) {
    text += "O\t" + snapshot.device_name + "\t" + snapshot.device_platform + "\n";
    for (const std::string& id : snapshot.no_open_tabs) {
      text += "N" + id + "\n";
    }
    // Which tabs a send would publish: past the limits (200 in a Space, 500 in all) the most recently used are the ones, so a tab that was left out and is brought to the front is a change of
    // what is sent, though no node of the snapshot changed. Which are in is part of the key; how recently each was used is not.
    for (const std::string& id : crescent::sync::PublishedOpenTabIds(snapshot)) {
      text += "K" + id + "\n";
    }
  }
  return base::PersistentHash(std::string_view(text));
}

std::optional<std::string> ParseProfileSyncId(std::string_view preferences) {
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(preferences, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  if (!parsed) {
    return std::nullopt;
  }
  const base::DictValue* crescent = parsed->FindDict("crescent");
  const std::string* id = crescent ? crescent->FindString("profile_id") : nullptr;
  return id ? *id : std::string();
}

std::set<std::string> DeletedToCover(const std::vector<std::string>& deleted, const crescent::sync::PublishSnapshot& snapshot) {
  std::set<std::string> listed;
  for (const crescent::sync::PublishNode& node : snapshot.nodes) {
    if (node.type == "profile") listed.insert(node.id);
  }
  std::set<std::string> cover;
  for (const std::string& id : deleted) {
    if (!listed.contains(id)) cover.insert(id);
  }
  return cover;
}

bool NoteProfileFolders(std::map<std::string, std::string>* known, const std::map<std::string, std::string>& seen) {
  bool changed = false;
  for (const auto& [id, folder] : seen) {
    auto [it, added] = known->emplace(id, folder);
    if (!added && it->second != folder) {
      it->second = folder;
      added = true;
    }
    changed = changed || added;
  }
  return changed;
}

std::set<std::string> GoneProfiles(const std::map<std::string, std::string>& known, const std::map<std::string, std::string>& seen,
                                   const std::function<bool(const std::string& folder)>& exists) {
  std::map<std::string, std::string> holder;  // folder -> the id read in it now
  for (const auto& [id, folder] : seen) {
    holder[folder] = id;
  }
  std::set<std::string> gone;
  for (const auto& [id, folder] : known) {
    if (seen.contains(id)) {
      continue;
    }
    const auto now = holder.find(folder);
    if (now != holder.end() || folder.empty() || !exists(folder)) {
      gone.insert(id);
    }
  }
  return gone;
}

std::map<std::string, std::string> ProfilesOfNodes(const crescent::sync::PublishSnapshot& snapshot) {
  std::map<std::string, const crescent::sync::PublishNode*> by_id;
  for (const crescent::sync::PublishNode& n : snapshot.nodes) {
    by_id[n.id] = &n;
  }
  std::map<std::string, std::string> out;
  for (const crescent::sync::PublishNode& n : snapshot.nodes) {
    const crescent::sync::PublishNode* at = &n;
    for (int step = 0; at && at->type != "profile" && step < 64; ++step) {
      std::string parent = at->parent.rfind("fav:", 0) == 0 ? at->parent.substr(4) : at->parent;
      const auto found = by_id.find(parent);
      at = found != by_id.end() ? found->second : nullptr;
    }
    if (at && at->type == "profile") {
      out[n.id] = at->id;
    }
  }
  return out;
}

PurgedReissue ReissuePurged(const std::vector<std::string>& purged_profiles, const std::vector<std::string>& purged_ids, const std::map<std::string, std::string>& profile_of, NodeIds* ids,
                            const std::function<std::string()>& new_id) {
  PurgedReissue out;
  out.profiles.insert(purged_profiles.begin(), purged_profiles.end());
  for (const std::string& id : purged_ids) {
    if (out.profiles.count(id)) {
      continue;  // a Profile: new id as a whole
    }
    std::string owner;
    if (const auto found = profile_of.find(id); found != profile_of.end()) {
      owner = found->second;
    } else if (const size_t cut = id.find('_'); cut != std::string::npos && base::Uuid::ParseLowercase(id.substr(0, cut)).is_valid()) {
      owner = id.substr(0, cut);
    }
    if (owner.empty()) {
      ++out.unplaced;
      continue;
    }
    // The browser's own id of the node: the one the ids say a phone's (or a moved Space's) stands for, else the id the browser would have made from it.
    std::optional<std::string> raw = ids->RawId(owner, id);
    if (!raw && id.rfind(owner + "_", 0) == 0) {
      raw = id.substr(owner.size() + 1);
    }
    if (!raw || raw->empty() || *raw == MadeUpHomeId(owner)) {
      ++out.unplaced;
      continue;
    }
    ids->Keep(owner, *raw, owner + "_" + new_id());
    ++out.nodes;
  }
  return out;
}

PinCounts CountPins(const std::vector<CollectedPin>& pins) {
  PinCounts counts;
  for (const CollectedPin& pin : pins) {
    ++(pin.favorite ? counts.favorites : counts.pins);
    if (!pin.favorite) counts.pin_ids.insert(pin.identity);
  }
  return counts;
}

void ResolveMovedHubs(MovedSpace* moved, const NodeIds& ids) {
  moved->hubs.clear();
  const std::string made_up = MadeUpHomeId(moved->from_profile);
  const auto resolve = [&](const std::string& from_raw) {
    if (!from_raw.empty() && from_raw != made_up) moved->hubs[from_raw] = ids.HubId(moved->from_profile, from_raw);
  };
  resolve(moved->space_from);
  for (const auto& [from_raw, to_raw] : moved->folders) resolve(from_raw);
  for (const std::string& pin : moved->pins) resolve(pin);
}

MovedSpace ReversedMove(const MovedSpace& moved) {
  MovedSpace back;
  back.from_profile = moved.to_profile;
  back.to_profile = moved.from_profile;
  back.space_from = moved.space_to;
  back.space_to = moved.space_from;
  back.pins = moved.pins;
  back.pairing = moved.pairing;
  back.pairing_hub = moved.pairing_hub;
  const auto hub = [&](const std::string& was, const std::string& now) {
    if (const auto found = moved.hubs.find(was); found != moved.hubs.end()) back.hubs[now] = found->second;
  };
  hub(moved.space_from, moved.space_to);
  for (const auto& [was, now] : moved.folders) {
    back.folders.emplace_back(now, was);
    hub(was, now);
  }
  for (const std::string& pin : moved.pins) hub(pin, pin);
  return back;
}

bool MovedSpaceHolds(const MovedSpace& moved, const NodeIds& ids) {
  NodeIds copy = ids;
  const uint64_t before = copy.revision();
  KeepMovedSpace(moved, &copy);
  return copy.revision() == before;
}

std::set<std::string> RecordProfileIds(const std::string& record_text) {
  std::set<std::string> ids;
  if (record_text.empty()) return ids;
  for (const auto& [id, entry] : crescent::sync::Published::Parse(record_text).entries) {
    // Live at the last send: not marked for the purge, not dropped (`gone_at`), not in the Trash. One the record already shows dropped was deleted before this feature and stays in the Trash.
    if (entry.type == "profile" && !entry.deleted_profile && entry.gone_at == 0 && entry.parent != "trash") ids.insert(id);
  }
  return ids;
}

bool ProfileMayBePublished(bool regular, bool restoring, bool marked_for_deletion, bool ephemeral) {
  return regular && !restoring && !marked_for_deletion && !ephemeral;
}

bool SomethingWasRead(const crescent::sync::PublishSnapshot& as_read) {
  return !as_read.covered.empty();
}

std::string MovedSpaceToJson(const MovedSpace& moved) {
  base::ListValue folders;
  for (const auto& [was, now] : moved.folders) folders.Append(base::ListValue().Append(was).Append(now));
  base::ListValue pins;
  for (const std::string& pin : moved.pins) pins.Append(pin);
  base::DictValue hubs;
  for (const auto& [raw, hub] : moved.hubs) hubs.Set(raw, hub);
  base::DictValue dict = base::DictValue()
                             .Set("from", moved.from_profile)
                             .Set("to", moved.to_profile)
                             .Set("space_from", moved.space_from)
                             .Set("space_to", moved.space_to)
                             .Set("folders", std::move(folders))
                             .Set("pins", std::move(pins))
                             .Set("hubs", std::move(hubs));
  if (!moved.pairing.empty()) dict.Set("pairing", moved.pairing);
  if (!moved.pairing_hub.empty()) dict.Set("pairing_hub", moved.pairing_hub);
  std::string out;
  base::JSONWriter::Write(dict, &out);
  return out;
}

std::optional<MovedSpace> MovedSpaceFromJson(std::string_view text) {
  const std::optional<base::DictValue> dict = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!dict) return std::nullopt;
  const std::string* from = dict->FindString("from");
  const std::string* to = dict->FindString("to");
  const std::string* space_from = dict->FindString("space_from");
  const std::string* space_to = dict->FindString("space_to");
  const base::ListValue* folders = dict->FindList("folders");
  const base::ListValue* pins = dict->FindList("pins");
  if (!from || !to || !space_from || !space_to || !folders || !pins) return std::nullopt;
  MovedSpace moved;
  moved.from_profile = *from;
  moved.to_profile = *to;
  moved.space_from = *space_from;
  moved.space_to = *space_to;
  for (const base::Value& value : *folders) {
    const base::ListValue* pair = value.GetIfList();
    if (!pair || pair->size() != 2 || !(*pair)[0].is_string() || !(*pair)[1].is_string()) return std::nullopt;
    moved.folders.emplace_back((*pair)[0].GetString(), (*pair)[1].GetString());
  }
  for (const base::Value& value : *pins) {
    if (!value.is_string()) return std::nullopt;
    moved.pins.push_back(value.GetString());
  }
  if (const base::Value* hubs = dict->Find("hubs")) {
    const base::DictValue* list = hubs->GetIfDict();
    if (!list) return std::nullopt;
    for (const auto [raw, hub] : *list) {
      if (!hub.is_string()) return std::nullopt;
      moved.hubs[raw] = hub.GetString();
    }
  }
  for (auto [key, out] : {std::pair("pairing", &moved.pairing), std::pair("pairing_hub", &moved.pairing_hub)}) {
    const base::Value* value = dict->Find(key);
    if (value && !value->is_string()) return std::nullopt;
    if (value) *out = value->GetString();
  }
  return moved;
}

bool ApplyRoundMayRun(const crescent::sync::PublishSnapshot& snapshot) {
  return !snapshot.covered.empty();
}

std::vector<bool> RunApplyActions(const crescent::sync::ApplyPlan& plan, const crescent::sync::PublishSnapshot& snapshot,
                                  const std::function<bool(const crescent::sync::ApplyAction&)>& run, size_t* refused, size_t limit) {
  std::vector<bool> done;
  const bool may_run = ApplyRoundMayRun(snapshot);
  size_t made = 0;
  for (const crescent::sync::ApplyAction& action : plan.actions) {
    if (made >= limit) {
      done.push_back(false);  // left for the next round
      continue;
    }
    ++made;
    if (!may_run || !snapshot.covered.count(action.profile)) {
      done.push_back(false);
      if (refused) ++*refused;
      continue;
    }
    done.push_back(run(action));
  }
  return done;
}

}  // namespace crescent::phone_sync

namespace crescent::phone_sync {

crescent::sync::ProfileStamp StampFromPref(const base::DictValue& marks) {
  crescent::sync::ProfileStamp out;
  if (const std::string* recorded = marks.FindString("recorded")) out.recorded = *recorded;
  if (const base::ListValue* since = marks.FindList("since")) {
    for (const base::Value& mark : *since) if (mark.is_string()) out.since.push_back(mark.GetString());
  }
  return out;
}

base::DictValue StampToPref(const crescent::sync::ProfileStamp& stamp) {
  base::ListValue since;
  for (const std::string& mark : stamp.since) since.Append(mark);
  return base::DictValue().Set("recorded", stamp.recorded).Set("since", std::move(since));
}

std::map<std::string, std::string> RecordMarks(const std::string& record) {
  std::map<std::string, std::string> out;
  for (const auto& [id, entry] : crescent::sync::Published::Parse(record).entries)
    if (entry.type == "profile" && !entry.gone_at && !entry.made_with.empty()) out[id] = entry.made_with;
  return out;
}

bool IdsAreLost(const NodeIds* ids, bool missing, const std::string& record, bool linked) {
  const crescent::sync::Published published = crescent::sync::Published::Parse(record);
  if (ids && !missing) return ids->number() < published.ids_number;
  return linked || std::ranges::any_of(published.entries, [](const auto& entry) { return entry.second.gone_at == 0 && (entry.second.type == "space" || entry.second.type == "folder" || entry.second.type == "pin"); });
}

namespace {
// What the Hub has live in `profile`, in the record's terms.
std::map<std::string, crescent::sync::Published::Entry> HubEntriesOf(const std::string& profile, const std::map<std::string, crescent::sync::HubNode>& hub) {
  std::map<std::string, crescent::sync::Published::Entry> out;
  for (const auto& [id, node] : hub) {
    std::string at = node.parent;
    for (size_t step = 0; step <= hub.size() && at != profile; ++step) {
      const auto up = hub.find(at.starts_with("fav:") ? at.substr(4) : at);
      if (up == hub.end()) break;
      at = up->first == profile ? profile : up->second.parent;
    }
    if (at != profile) continue;
    crescent::sync::Published::Entry entry;
    entry.type = node.type;
    entry.parent = node.parent;
    entry.owner = profile;
    out.emplace(id, std::move(entry));
  }
  return out;
}
}  // namespace

bool RecoverLostIds(const crescent::sync::PublishSnapshot& snapshot, const std::set<std::string>& profiles, NodeIds& ids, const std::map<std::string, crescent::sync::HubNode>& hub, const std::string& record_text,
                    const std::map<std::string, std::set<std::string>>& marked_things, base::FunctionRef<void(base::DictValue)> trace, std::set<std::string>* unsure) {
  const crescent::sync::Published record = crescent::sync::Published::Parse(record_text);
  const std::map<std::string, std::string> profile_of = ProfilesOfNodes(snapshot);
  std::set<std::string> have;
  for (const crescent::sync::PublishNode& node : snapshot.nodes) have.insert(node.id);
  const auto kind = [](const std::string& type) { return type == "space" || type == "folder" || type == "pin"; };
  const uint64_t revision = ids.revision();
  std::set<std::string> listed;  // the Profiles that are here but not read: of those only the Spaces are known
  for (const crescent::sync::PublishNode& node : snapshot.nodes) if (node.type == "profile" && !snapshot.covered.contains(node.id)) listed.insert(node.id);
  for (const std::string& profile : profiles) {
    if (!snapshot.covered.contains(profile) && !listed.contains(profile)) continue;
    // The record's things the browser has no node for, that the Hub has live and nobody deleted. With nothing of the Profile in the record (it was lost with the ids) the Hub's own word is taken for what this computer had.
    const std::map<std::string, crescent::sync::Published::Entry> on_hub_now = record.entries.contains(profile) ? std::map<std::string, crescent::sync::Published::Entry>() : HubEntriesOf(profile, hub);
    std::vector<std::pair<std::string, const crescent::sync::Published::Entry*>> lost;
    for (const auto& [id, entry] : record.entries.contains(profile) ? record.entries : on_hub_now) {
      if (entry.gone_at != 0 || entry.owner != profile || !kind(entry.type) || have.contains(id) || (listed.contains(profile) && entry.type != "space")) continue;
      const auto on_hub = hub.find(id);
      if (on_hub == hub.end() || on_hub->second.parent == "trash" || snapshot.removals.contains(id) || snapshot.removed_spaces.contains(id)) continue;
      const auto removed = snapshot.removed_pins.find(profile);
      if (removed != snapshot.removed_pins.end() && removed->second.contains(id)) continue;
      lost.emplace_back(id, &entry);
    }
    if (lost.empty()) continue;
    std::set<std::string> found, named_found;  // of those, the ones that were found again; the things of the markers that were
    // A thing the person deleted has no node here to match: an open marker names its browser id. Same rule as below, an id and nothing else.
    if (const auto named = marked_things.find(profile); named != marked_things.end()) {
      for (const auto& one : lost) {
        for (const std::string& thing : named->second) {
          bool same = thing == base::ToLowerASCII(one.first);
          for (int salt = 0; salt < 3 && !same; ++salt) same = thing == AdoptedRawId(profile, one.first, salt);
          if (!same) continue;
          ids.Keep(profile, thing, one.first);
          found.insert(one.first);
          named_found.insert(thing);
          trace(base::DictValue().Set("event", "ids-recovered").Set("how", "marker").Set("type", one.second->type).Set("space", one.first));
        }
      }
    }
    // The browser's nodes the Hub and the record have nothing of: new here, or the same thing under another id. A stand-in is no Space of the person's: nothing is matched with it.
    std::vector<std::pair<std::string, const crescent::sync::PublishNode*>> fresh;  // raw id, node
    for (const crescent::sync::PublishNode& node : snapshot.nodes) {
      if (!kind(node.type) || (node.type == "space" && !IsRealSpace(snapshot, node)) || record.entries.contains(node.id) || hub.contains(node.id)) continue;
      const auto owner = profile_of.find(node.id);
      if (owner == profile_of.end() || owner->second != profile) continue;
      if (const std::optional<std::string> raw = ids.RawId(profile, node.id)) fresh.emplace_back(*raw, &node);
    }
    // Only an id says it is the same thing: the id the browser gave it when it adopted the Hub's (the Hub's own id when that is a UUID, else the one made from it: AdoptedRawId). Never an address, a name,
    // or being the only one left: a thing the person made since, with the same name or address, or alone of its kind, is a new thing and stays separate; at worst it is a second copy (the record keeps the old
    // entry, so the Hub's own comes back here, as at a first join), never two different things taken for one (docs/plans/removals-without-questions.md, 7.8).
    std::set<std::string> taken;  // fresh nodes already matched
    for (const auto& one : lost) {
      for (size_t i = 0; i < fresh.size(); ++i) {
        if (taken.contains(fresh[i].first) || fresh[i].second->type != one.second->type) continue;
        bool same = fresh[i].first == base::ToLowerASCII(one.first);
        for (int salt = 0; salt < 3 && !same; ++salt) same = fresh[i].first == AdoptedRawId(profile, one.first, salt);
        if (!same) continue;
        ids.Keep(profile, fresh[i].first, one.first);
        taken.insert(fresh[i].first);
        found.insert(one.first);
        trace(base::DictValue().Set("event", "ids-recovered").Set("how", "id").Set("type", fresh[i].second->type).Set("space", one.first));
        break;
      }
    }
    // The ids are gone, and with them what a merge bound by hand (hub_link_policy.h: a pin that was here under an id of its own and is the Hub's by its address). The record says that this computer has the pin, nothing
    // here has its id, and the same page is pinned in the same place under an id nobody knows: that is the pin. (Only then: with the ids there, the same address is another pin.)
    if (ids.lost()) {
      for (const auto& one : lost) {
        if (one.second->type != "pin" || found.contains(one.first)) continue;
        const std::string* url = nullptr;
        const std::optional<base::DictValue> content = base::JSONReader::ReadDict(hub.at(one.first).content, base::JSON_PARSE_RFC);
        if (content) url = content->FindString("url");
        for (size_t i = 0; url && i < fresh.size(); ++i) {
          if (taken.contains(fresh[i].first) || fresh[i].second->type != "pin" || fresh[i].second->url != *url || fresh[i].second->parent != one.second->parent) continue;
          ids.Keep(profile, fresh[i].first, one.first);
          taken.insert(fresh[i].first);
          found.insert(one.first);
          trace(base::DictValue().Set("event", "ids-recovered").Set("how", "address").Set("type", "pin").Set("space", one.first));
          break;
        }
      }
    }
    if (!unsure) continue;
    // Something the record has was not found, and there is something here of that kind that nobody knows, or a deletion of a thing nobody knows: they may be the same. Not so, while the ids are there, for a
    // thing with an id of this browser's own making ("<Profile>_<its id here>"): it would be here under that id, so it is simply gone.
    const auto made_here = [&](const std::string& id) { return id.starts_with(profile + "_") && base::Uuid::ParseLowercase(id.substr(profile.size() + 1)).is_valid(); };
    const auto marked = marked_things.find(profile);
    const bool unknown_deletion = marked != marked_things.end() && marked->second.size() > named_found.size();
    for (const auto& one : lost) {
      if (found.contains(one.first) || (!ids.lost() && made_here(one.first))) continue;
      if (unknown_deletion || std::ranges::any_of(fresh, [&](const auto& here) { return here.second->type == one.second->type && !taken.contains(here.first); })) unsure->insert(profile);
    }
  }
  return ids.revision() != revision;
}

bool RecoverIdsByProfile(const crescent::sync::PublishSnapshot& all, const std::set<std::string>& windowed, const std::set<std::string>& profiles, NodeIds& ids,
                         const std::map<std::string, crescent::sync::HubNode>& hub, const std::string& record_text, const std::map<std::string, std::set<std::string>>& marked_things,
                         base::FunctionRef<void(base::DictValue)> trace) {
  std::set<std::string> unsure;
  bool changed = RecoverLostIds(all, profiles, ids, hub, record_text, marked_things, trace, &unsure);
  if (ids.lost()) changed = ids.Outgrow(crescent::sync::Published::Parse(record_text).ids_number) || changed;
  std::set<std::string> left = ids.lost() ? profiles : ids.unrecovered();
  for (const std::string& profile : profiles) {
    if (windowed.contains(profile)) left.erase(profile);
    else if (unsure.contains(profile)) left.insert(profile);
    else if (all.covered.contains(profile)) left.erase(profile);
  }
  return ids.SetUnrecovered(std::move(left)) || changed;
}

std::optional<std::string> ChooseIdsText(const std::optional<std::string>& first, const std::optional<std::string>& second) {
  const auto whole = [](const std::optional<std::string>& text) { return text && !text->empty() && NodeIds::Read(*text).has_value(); };
  if (whole(first)) return first;
  if (whole(second)) return second;
  // A first copy that is not there, with a second that is there and is not whole (or cannot be read): the ids are not "none yet", they are lost and the evidence of them is damaged. Unreadable, so that the
  // caller (with the record that has things) treats them as lost and sends nothing until they are made again.
  if (first && first->empty() && (!second || !second->empty())) return std::nullopt;
  return first;
}

bool IdsFileHolds(const base::FilePath& file, const std::vector<MovedSpace>& moves) {
  const std::optional<std::string> text = ReadIdsFile(file);
  const std::optional<NodeIds> ids = text ? NodeIds::Read(*text) : std::nullopt;
  if (!ids) return false;
  for (const MovedSpace& moved : moves) {
    if (!MovedSpaceHolds(moved, *ids)) return false;
  }
  return true;
}

bool KeepMovedSpacesInFile(const base::FilePath& file, const std::vector<MovedSpace>& moves) {
  const std::optional<std::string> text = ReadIdsFile(file);
  std::optional<NodeIds> ids = text ? NodeIds::Read(*text) : std::nullopt;
  if (!ids) return false;  // unreadable ids are left as they are, and the move's entry stays
  bool bound = false;
  for (const MovedSpace& moved : moves) bound = KeepMovedSpace(moved, &*ids) || bound;
  // Written when something was bound, and also when one copy is damaged or gone while the other holds the ids, so that both are whole again (a later failure of one must not bring back the other, older).
  const auto whole = [](const std::optional<std::string>& copy) { return copy && !copy->empty() && NodeIds::Read(*copy).has_value(); };
  const bool one_copy_lost = !text->empty() && !(whole(ReadSyncFile(file)) && whole(ReadSyncFile(file.AddExtensionASCII("backup"))));
  if ((bound || one_copy_lost) && !WriteIdsFile(file, ids->Serialize())) return false;
  return IdsFileHolds(file, moves);
}

namespace {
// What the ids on disk are: kKept when they can be used as they are.
KeptMoves IdsOnDisk(const std::optional<std::string>& text, const base::FilePath& record_file) {
  const std::optional<NodeIds> ids = text ? NodeIds::Read(*text) : std::nullopt;
  const bool missing = text && text->empty();
  const std::optional<std::string> record = ReadSyncFile(record_file);
  const bool record_read = record && crescent::sync::Published::Readable(*record);
  if (ids && !missing) return record_read && IdsAreLost(&*ids, false, *record, /*linked=*/false) ? KeptMoves::kLost : KeptMoves::kKept;  // (an older copy than the record's is no better than none)
  if (!record_read || IdsAreLost(ids ? &*ids : nullptr, missing, *record, /*linked=*/false)) return KeptMoves::kLost;
  return ids ? KeptMoves::kKept : KeptMoves::kUnreadable;
}
}  // namespace

void ResolveMovedHubsIn(const base::FilePath& ids_file, const base::FilePath& record_file, MovedSpace* moved) {
  const std::optional<std::string> text = ReadIdsFile(ids_file);  // (both copies)
  if (IdsOnDisk(text, record_file) == KeptMoves::kKept) ResolveMovedHubs(moved, *NodeIds::Read(*text));
}

std::optional<std::string> PairingOfAMove(const std::string& recorded, bool recorded_there, const std::optional<std::string>& in_use, bool signed_in, const std::vector<std::string>& with_ids) {
  if (!recorded.empty()) return recorded_there ? recorded : std::string();  // (set aside since: its ids are nobody's to keep)
  if (in_use) return in_use;
  if (signed_in || with_ids.size() > 1) return std::nullopt;  // (what is here may be another account's)
  return with_ids.empty() ? std::string() : with_ids.front();
}

KeptMoves KeepMovedSpacesIn(const base::FilePath& ids_file, const base::FilePath& record_file, const std::vector<MovedSpace>& moves) {
  if (const KeptMoves ids = IdsOnDisk(ReadIdsFile(ids_file), record_file); ids != KeptMoves::kKept) return ids;
  return KeepMovedSpacesInFile(ids_file, moves) ? KeptMoves::kKept : KeptMoves::kNotKept;
}

WrittenMoves WriteMovedSpaces(const base::FilePath& file, const std::string& text, const std::vector<MovedSpace>& moves, const std::vector<std::shared_ptr<MoveClaim>>& claims) {
  WrittenMoves out;
  std::optional<NodeIds> ids = NodeIds::Read(text);
  std::vector<MovedSpace> written;
  for (size_t i = 0; i < moves.size(); ++i) {
    out.begun.push_back(!claims[i] || claims[i]->begun() || claims[i]->Begin());
    if (!out.begun.back() || !ids) continue;
    KeepMovedSpace(moves[i], &*ids);
    written.push_back(moves[i]);
  }
  out.saved = ids && !written.empty() && base::DirectoryExists(file.DirName()) && WriteIdsFile(file, ids->Serialize()) && IdsFileHolds(file, written);
  return out;
}

bool CarrySyncFile(const base::FilePath& from_folder, const base::FilePath& to_folder, const char* name) {
  const base::FilePath from = from_folder.AppendASCII(name);
  if (!base::PathExists(from)) return true;
  std::string text;
  if (!base::ReadFileToString(from, &text) || text.empty()) return false;
  const base::FilePath to = to_folder.AppendASCII(name);
  base::CreateDirectory(to_folder);
  std::string back;
  return base::ImportantFileWriter::WriteFileAtomically(to, text, "CrescentSyncCarried") && base::ReadFileToString(to, &back) && back == text;
}

std::optional<std::string> ReadIdsFile(const base::FilePath& file) {
  return ChooseIdsText(ReadSyncFile(file), ReadSyncFile(file.AddExtensionASCII("backup")));
}

bool WriteIdsFile(const base::FilePath& file, const std::string& text) {
  base::CreateDirectory(file.DirName());
  return base::ImportantFileWriter::WriteFileAtomically(file.AddExtensionASCII("backup"), text, "CrescentSyncIdsBackup") &&
         base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentSyncIds");
}

}  // namespace crescent::phone_sync
