// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/listing.h"

#include <time.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <set>
#include <utility>

namespace crescent::control {

namespace {

constexpr size_t kMaxAgeDigits = 9;

const std::string* StringArg(const Request& request, const char* key) {
  const Json* value = request.args.is_object() ? request.args.Get(key) : nullptr;
  return value && value->is_string() ? &value->as_string() : nullptr;
}

bool BoolArg(const Request& request, const char* key) {
  const Json* value = request.args.is_object() ? request.args.Get(key) : nullptr;
  return value && value->is_bool() && value->as_bool();
}

void SetText(Json* item, const char* key, const std::string& value) {
  if (!value.empty()) item->Set(key, value);
}

Reply Refusal(const std::string& id, Error error) {
  Reply reply;
  reply.id = id;
  reply.error = std::move(error);
  return reply;
}

// "2026-12-13T09:20:14Z"; empty for a time the calendar cannot hold.
std::string Time(int64_t ms) {
  const time_t seconds = static_cast<time_t>(ms / 1000);
  struct tm parts = {};
  if (!gmtime_r(&seconds, &parts)) return std::string();
  std::array<char, 32> text = {};
  const size_t length = strftime(text.data(), text.size(), "%Y-%m-%dT%H:%M:%SZ", &parts);
  return std::string(text.data(), length);
}

// ---- The size of a reply ----

// The reply that holds `items` under `key`, cut to what fits in `limit` bytes: the first of them, or the last with `keep_newest`.
Reply Fit(const std::string& id, const char* key, std::vector<Json> items, const std::vector<const char*>& redacted, size_t limit, bool keep_newest) {
  Reply reply;
  reply.id = id;
  reply.ok = true;
  reply.data = Json::MakeObject();
  reply.data.Set(key, Json::MakeArray());
  if (!redacted.empty()) {
    Json names = Json::MakeArray();
    for (const char* name : redacted) names.Push(name);
    reply.data.Set("redacted", std::move(names));
  }

  // What each item adds to the line. One that cannot be written takes more than any limit, so it is left out and counted.
  std::vector<size_t> sizes;
  size_t all = 0;
  for (const Json& item : items) {
    std::string text;
    sizes.push_back(WriteJson(item, &text) ? text.size() : limit + 1);
    all += sizes.back();
  }
  if (!items.empty()) all += items.size() - 1;  // the commas
  std::string line;
  const size_t whole = Serialize(reply, &line) ? line.size() : 0;

  size_t first = 0;
  size_t count = items.size();
  if (whole + all > limit) {
    // "omitted" is at most the number of items, so the line it is measured with is no shorter than the one sent.
    Reply cut = reply;
    cut.data.Set("truncated", true);
    cut.data.Set("omitted", items.size());
    const size_t empty = Serialize(cut, &line) ? line.size() : 0;
    size_t used = empty;
    for (count = 0; count < items.size(); ++count) {
      const size_t add = sizes[keep_newest ? items.size() - 1 - count : count] + (count ? 1 : 0);
      if (used + add > limit) break;
      used += add;
    }
    if (keep_newest) first = items.size() - count;
    reply.data.Set("truncated", true);
    reply.data.Set("omitted", items.size() - count);
  }
  Json* list = reply.data.Get(key);
  for (size_t i = first; i < first + count; ++i) list->Push(std::move(items[i]));
  return reply;
}

// ---- Folders ----

struct Placed {
  const FolderFacts* folder = nullptr;
  std::string parent;  // the id of the folder it is shown in; empty at the top
  std::string path;    // "Code/Reviews"
  int depth = 0;
};

// The folders as a tree read from the top: Space by Space, each folder before what it holds. A folder whose parent is not there, or that is its own ancestor,
// is shown at the top of its Space.
std::vector<Placed> PlaceFolders(const std::vector<SpaceFacts>& spaces, const std::vector<FolderFacts>& folders) {
  std::vector<Placed> out;
  std::vector<bool> placed(folders.size(), false);
  const auto has_parent = [&folders](const FolderFacts& folder) {
    return std::ranges::any_of(folders, [&folder](const FolderFacts& other) { return other.id == folder.parent && other.space == folder.space; });
  };
  // A stack and not recursion: the depth is the person's.
  const auto place = [&](size_t top) {
    struct Next {
      size_t index;
      std::string parent, path;
      int depth;
    };
    std::vector<Next> stack{{top, std::string(), folders[top].name, 0}};
    while (!stack.empty()) {
      const Next next = std::move(stack.back());
      stack.pop_back();
      if (placed[next.index]) continue;
      placed[next.index] = true;
      const FolderFacts& folder = folders[next.index];
      out.push_back({&folder, next.parent, next.path, next.depth});
      // The last child goes on first, so that the first comes off first.
      for (size_t child = folders.size(); child > 0; --child) {
        const FolderFacts& held = folders[child - 1];
        if (placed[child - 1] || held.parent != folder.id || held.space != folder.space) continue;
        stack.push_back({child - 1, folder.id, next.path + "/" + held.name, next.depth + 1});
      }
    }
  };
  for (const SpaceFacts& space : spaces) {
    for (size_t i = 0; i < folders.size(); ++i) {
      const FolderFacts& folder = folders[i];
      if (folder.space == space.id && (folder.parent.empty() || !has_parent(folder))) place(i);
    }
    // What is left is in a ring of parents.
    for (size_t i = 0; i < folders.size(); ++i) {
      if (folders[i].space == space.id && !placed[i]) place(i);
    }
  }
  return out;
}

const Placed* FindPlaced(const std::vector<Placed>& placed, const std::string& id) {
  for (const Placed& one : placed) {
    if (one.folder->id == id) return &one;
  }
  return nullptr;
}

// The "space", "spaceName", "folder" and "folderPath" of an item, for the ids that are still there.
void AddPlace(const BrowsingFacts& facts, const std::vector<Placed>& placed, const std::string& space, const std::string& folder, Json* item) {
  if (const SpaceFacts* found = FindSpace(facts, space)) {
    item->Set("space", found->id);
    item->Set("spaceName", found->name);
  }
  if (const Placed* found = folder.empty() ? nullptr : FindPlaced(placed, folder)) {
    item->Set("folder", found->folder->id);
    item->Set("folderPath", found->path);
  }
}

// The one place where what comes from a page is put into an item.
void AddPageFields(bool may_read, const std::string& url, const std::string& title, const std::string& name, Json* item) {
  if (!may_read) return;
  item->Set("url", url);
  item->Set("title", title);
  SetText(item, "name", name);
}

// ---- Names ----

// The places in `names` that `wanted` names: those equal to it or, when there is none, those equal to it without case.
std::vector<size_t> Named(const std::string& wanted, const std::vector<std::string>& names, FoldCase fold) {
  std::vector<size_t> found;
  for (size_t i = 0; i < names.size(); ++i) {
    if (names[i] == wanted) found.push_back(i);
  }
  if (!found.empty()) return found;
  const std::string folded = fold(wanted);
  for (size_t i = 0; i < names.size(); ++i) {
    if (fold(names[i]) == folded) found.push_back(i);
  }
  return found;
}

// A folder by its id or its path of names, within `space` when that is not empty.
Match MatchFolder(const std::string& wanted, const std::string& space, const BrowsingFacts& facts, const std::vector<Placed>& placed, FoldCase fold) {
  Match match;
  std::vector<const Placed*> in_space;
  for (const Placed& one : placed) {
    if (space.empty() || one.folder->space == space) in_space.push_back(&one);
  }
  std::vector<std::string> paths;
  for (const Placed* one : in_space) {
    if (one->folder->id == wanted) {
      match.id = wanted;
      return match;
    }
    paths.push_back(one->path);
  }
  const std::vector<size_t> found = Named(wanted, paths, fold);
  if (found.size() == 1) {
    match.id = in_space[found.front()]->folder->id;
  } else if (found.empty()) {
    match.error = MakeError(ErrorCode::kNotFound, "No folder has that path or id. `crescent folders list` lists them.");
  } else {
    match.error = MakeError(ErrorCode::kAmbiguous, "More than one folder has that path: give the id.");
    match.error->candidates = Json::MakeArray();
    for (const size_t i : found) {
      Json candidate = Json::MakeObject();
      candidate.Set("id", in_space[i]->folder->id);
      candidate.Set("name", in_space[i]->path);
      if (const SpaceFacts* in = FindSpace(facts, in_space[i]->folder->space)) candidate.Set("space", in->name);
      match.error->candidates.Push(std::move(candidate));
    }
  }
  return match;
}

// ---- The lists ----

std::vector<Json> Tabs(const Request& request, const ListContext& context, const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows,
                       const std::vector<Placed>& placed, const std::string& space) {
  const bool today = BoolArg(request, "today");
  const bool pinned = BoolArg(request, "pinned");
  const std::string* older = StringArg(request, "older-than");
  const std::optional<int64_t> age = older ? ParseAge(*older) : std::nullopt;
  std::vector<Json> items;
  for (const WindowTabs* window : windows) {
    for (const TabFacts& tab : window->tabs) {
      // A Favorite is in every Space.
      if (!space.empty() && !tab.favorite && tab.space != space) continue;
      if ((today && tab.pinned) || (pinned && !tab.pinned)) continue;
      if (age && (tab.on_screen || !tab.viewed_ms || *tab.viewed_ms <= 0 || context.now_ms - *tab.viewed_ms <= *age)) continue;
      Json item = Json::MakeObject();
      item.Set("id", tab.id);
      item.Set("window", window->id);
      AddPlace(facts, placed, tab.space, tab.folder, &item);
      SetText(&item, "split", tab.split);
      item.Set("pinned", tab.pinned);
      item.Set("favorite", tab.favorite);
      item.Set("loaded", tab.loaded);
      item.Set("muted", tab.muted);
      if (tab.viewed_ms && *tab.viewed_ms > 0) SetText(&item, "lastViewed", Time(*tab.viewed_ms));
      AddPageFields(context.may_read, tab.url, tab.title, tab.name, &item);
      items.push_back(std::move(item));
    }
  }
  return items;
}

std::vector<Json> Spaces(const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows) {
  std::vector<Json> items;
  for (const SpaceFacts& space : facts.spaces) {
    Json item = Json::MakeObject();
    item.Set("id", space.id);
    item.Set("name", space.name);
    SetText(&item, "icon", space.icon);
    SetText(&item, "color", space.color);
    SetText(&item, "color2", space.color2);
    Json active = Json::MakeArray();
    for (const WindowTabs* window : windows) {
      if (window->active_space == space.id) active.Push(window->id);
    }
    item.Set("activeIn", std::move(active));
    items.push_back(std::move(item));
  }
  return items;
}

std::vector<Json> Pins(const ListContext& context, const BrowsingFacts& facts, const std::vector<Placed>& placed, const std::string& space,
                       const std::string& folder) {
  // The folder asked for and what it holds: in the tree they follow it, deeper than it is.
  std::vector<std::string> folders;
  for (size_t top = 0; top < placed.size(); ++top) {
    if (placed[top].folder->id != folder) continue;
    folders.push_back(folder);
    for (size_t i = top + 1; i < placed.size() && placed[i].depth > placed[top].depth; ++i) folders.push_back(placed[i].folder->id);
  }
  std::vector<Json> items;
  // Favorites first, as the sidebar shows them.
  for (const bool favorites : {true, false}) {
    for (const PinFacts& pin : facts.pins) {
      if (pin.favorite != favorites) continue;
      if (!space.empty() && !pin.favorite && pin.space != space) continue;
      if (!folder.empty() && (pin.favorite || std::ranges::find(folders, pin.folder) == folders.end())) continue;
      Json item = Json::MakeObject();
      item.Set("id", pin.id);
      AddPlace(facts, placed, pin.space, pin.folder, &item);
      SetText(&item, "split", pin.split);
      item.Set("favorite", pin.favorite);
      item.Set("loaded", pin.loaded);
      AddPageFields(context.may_read, pin.url, pin.title, pin.name, &item);
      items.push_back(std::move(item));
    }
  }
  return items;
}

std::vector<Json> Folders(const BrowsingFacts& facts, const std::vector<Placed>& placed, const std::string& space) {
  std::vector<Json> items;
  for (const Placed& one : placed) {
    if (!space.empty() && one.folder->space != space) continue;
    Json item = Json::MakeObject();
    item.Set("id", one.folder->id);
    item.Set("name", one.folder->name);
    AddPlace(facts, placed, one.folder->space, std::string(), &item);
    SetText(&item, "parent", one.parent);
    item.Set("depth", one.depth);
    item.Set("path", one.path);
    items.push_back(std::move(item));
  }
  return items;
}

}  // namespace

std::optional<int64_t> ParseAge(std::string_view text) {
  if (text.size() < 2 || text.size() > kMaxAgeDigits + 1) return std::nullopt;
  int64_t unit = 0;
  switch (text.back()) {
    case 'd': unit = int64_t{24} * 60 * 60 * 1000; break;
    case 'h': unit = int64_t{60} * 60 * 1000; break;
    case 'm': unit = int64_t{60} * 1000; break;
    default: return std::nullopt;
  }
  int64_t count = 0;
  for (const char digit : text.substr(0, text.size() - 1)) {
    if (digit < '0' || digit > '9') return std::nullopt;
    count = count * 10 + (digit - '0');
  }
  if (count == 0) return std::nullopt;
  return count * unit;
}

std::optional<Error> CheckListArgs(const Request& request) {
  if (request.verb != "tabs.list") return std::nullopt;
  const std::string* older = StringArg(request, "older-than");
  if (older && !ParseAge(*older)) return MakeError(ErrorCode::kBadArgs, "older-than is a number and d, h or m: 7d, 12h, 30m.");
  if (BoolArg(request, "today") && BoolArg(request, "pinned")) return MakeError(ErrorCode::kBadArgs, "No tab is both a Today tab and pinned.");
  return std::nullopt;
}

bool AsksForAddresses(const Request& request) { return (request.verb == "tabs.list" || request.verb == "pins.list") && BoolArg(request, "urls"); }

std::string FoldAscii(const std::string& text) {
  std::string out = text;
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::vector<const WindowTabs*> ScriptWindows(const BrowsingFacts& facts, const std::string& profile_dir) {
  // Never a private or Guest one, a pop-up or an app's, whatever the browser handed over.
  std::vector<const WindowTabs*> windows;
  for (const WindowTabs& window : facts.windows) {
    if (window.normal && !window.private_or_guest && window.profile_dir == profile_dir) windows.push_back(&window);
  }
  return windows;
}

const SpaceFacts* FindSpace(const BrowsingFacts& facts, const std::string& id) {
  for (const SpaceFacts& space : facts.spaces) {
    if (space.id == id) return &space;
  }
  return nullptr;
}

Match MatchSpace(const std::string& wanted, const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows, FoldCase fold) {
  Match match;
  if (const SpaceFacts* space = FindSpace(facts, wanted)) {
    match.id = space->id;
    return match;
  }
  if (wanted == "active") {
    if (windows.empty()) {
      match.error = MakeError(ErrorCode::kNoWindow, "That Profile has no window, so it shows no Space.");
    } else if (const SpaceFacts* space = FindSpace(facts, windows.front()->active_space)) {
      match.id = space->id;
    } else {
      match.error = MakeError(ErrorCode::kNotFound, "The front window shows no Space.");
    }
    return match;
  }
  std::vector<std::string> names;
  for (const SpaceFacts& space : facts.spaces) names.push_back(space.name);
  const std::vector<size_t> found = Named(wanted, names, fold);
  if (found.size() == 1) {
    match.id = facts.spaces[found.front()].id;
  } else if (found.empty()) {
    match.error = MakeError(ErrorCode::kNotFound, "No Space has that name or id. `crescent spaces list` lists them.");
  } else {
    match.error = MakeError(ErrorCode::kAmbiguous, "More than one Space has that name: give the id.");
    match.error->candidates = Json::MakeArray();
    for (const size_t i : found) {
      Json candidate = Json::MakeObject();
      candidate.Set("id", facts.spaces[i].id);
      candidate.Set("name", facts.spaces[i].name);
      match.error->candidates.Push(std::move(candidate));
    }
  }
  return match;
}

Reply AnswerList(const Request& request, const ListContext& context, const BrowsingFacts& facts) {
  if (std::optional<Error> error = CheckListArgs(request)) return Refusal(request.id, std::move(*error));
  if (context.profile_dir.empty()) {
    return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "Crescent has no window, so name a Profile with --profile."));
  }
  // Only the normal windows of this Profile.
  const std::vector<const WindowTabs*> windows = ScriptWindows(facts, context.profile_dir);
  // What a page named is replaced before anything is made of the names: the paths, the matching and the candidates all use what may be told.
  std::vector<FolderFacts> folders = facts.folders;
  std::set<std::string> hidden;
  if (!context.may_read) {
    for (FolderFacts& one : folders) {
      if (!one.name_from_page) continue;
      one.name = kHiddenFolderName;
      hidden.insert(one.id);
    }
  }
  const std::vector<Placed> placed = PlaceFolders(facts.spaces, folders);
  // A folder inside one of them has its name in its path.
  for (const Placed& one : placed) {
    if (!one.parent.empty() && hidden.contains(one.parent)) hidden.insert(one.folder->id);
  }

  std::string space;
  if (const std::string* wanted = StringArg(request, "space")) {
    Match match = MatchSpace(*wanted, facts, windows, context.fold);
    if (match.error) return Refusal(request.id, std::move(*match.error));
    space = std::move(match.id);
  }
  std::string folder;
  if (const std::string* wanted = StringArg(request, "folder")) {
    Match match = MatchFolder(*wanted, space, facts, placed, context.fold);
    if (match.error) return Refusal(request.id, std::move(*match.error));
    folder = std::move(match.id);
  }

  std::vector<const char*> redacted;
  if (!context.may_read && (request.verb == "tabs.list" || request.verb == "pins.list")) redacted = {"url", "title"};
  const auto fit = [&](const char* key, std::vector<Json> items) {
    // A folder is an item of its own list and a member of the others' items.
    const char* member = request.verb == "folders.list" ? "id" : "folder";
    const bool names = std::ranges::any_of(items, [&hidden, member](const Json& item) {
      const Json* entry = item.Get(member);
      return entry && entry->is_string() && hidden.contains(entry->as_string());
    });
    if (names) redacted.push_back("folderName");
    return Fit(request.id, key, std::move(items), redacted, context.limit, false);
  };
  if (request.verb == "tabs.list") return fit("tabs", Tabs(request, context, facts, windows, placed, space));
  if (request.verb == "spaces.list") return fit("spaces", Spaces(facts, windows));
  if (request.verb == "pins.list") return fit("pins", Pins(context, facts, placed, space, folder));
  if (request.verb == "folders.list") return fit("folders", Folders(facts, placed, space));
  return Refusal(request.id, MakeError(ErrorCode::kUnknownVerb, "No such list."));
}

Reply AnswerLog(const Request& request, const ListContext& context, std::span<const std::string> lines) {
  struct Field {
    const char* key;
    Json::Type type;
  };
  // What LogLine writes (script_log.cc), in its order. Another program can write into the file: nothing else of a line is passed on.
  static constexpr auto kFields = std::to_array<Field>({
      {"seq", Json::Type::kInt},       {"at", Json::Type::kString},       {"actor", Json::Type::kString},   {"client", Json::Type::kString},
      {"pid", Json::Type::kInt},       {"exe", Json::Type::kString},      {"from", Json::Type::kString},    {"from_pid", Json::Type::kInt},
      {"chat", Json::Type::kString},   {"cause", Json::Type::kString},    {"verb", Json::Type::kString},    {"profile", Json::Type::kString},
      {"tab", Json::Type::kString},    {"site", Json::Type::kString},     {"command", Json::Type::kString}, {"length", Json::Type::kInt},
      {"sha256", Json::Type::kString}, {"verdict", Json::Type::kString},  {"code", Json::Type::kString},    {"ms", Json::Type::kInt},
      {"ids", Json::Type::kArray},     {"moreIds", Json::Type::kInt},
  });
  std::vector<Json> items;
  for (const std::string& text : lines) {
    Json line;
    try {
      crescent::sync::ParseOptions options;
      options.strict_keys = false;
      line = crescent::sync::ParseJson(text, options);
    } catch (const std::exception&) {
      continue;
    }
    if (!line.is_object()) continue;
    const Json* verb = line.Get("verb");
    if (!verb || !verb->is_string() || verb->as_string().empty()) continue;
    if (request.profile) {
      const Json* profile = line.Get("profile");
      if (!profile || !profile->is_string() || profile->as_string() != context.profile_dir) continue;
    }
    Json item = Json::MakeObject();
    for (const Field& field : kFields) {
      // A site is where a page is.
      if (!context.may_read && std::string_view(field.key) == "site") continue;
      const Json* value = line.Get(field.key);
      // "chat" is null on the lines of a caller outside a chat.
      if (!value || (value->type() != field.type && !(value->is_null() && std::string_view(field.key) == "chat"))) continue;
      // "ids" is the one list: of words alone.
      if (value->is_array() && !std::ranges::all_of(value->items(), [](const Json& entry) { return entry.is_string(); })) continue;
      item.Set(field.key, *value);
    }
    items.push_back(std::move(item));
  }
  std::vector<const char*> redacted;
  if (!context.may_read) redacted = {"site"};
  return Fit(request.id, "lines", std::move(items), redacted, context.limit, true);
}

}  // namespace crescent::control
