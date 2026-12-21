// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/actions.h"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <utility>

#include "native/core/control/verbs.h"
#include "native/core/fs/fs.h"

namespace crescent::control {

namespace {

constexpr auto kActions = std::to_array<std::string_view>({"tabs.open", "tabs.close", "tabs.archive", "tabs.mute", "tabs.move", "spaces.new",
                                                           "spaces.switch", "pins.add", "pin", "pins.move", "folders.new", "folders.move"});
constexpr size_t kMaxIdLength = 36;  // a UUID in its usual form

const std::string* StringArg(const Request& request, const char* key) {
  if (!request.args.is_object()) return nullptr;
  const Json* value = request.args.Get(key);
  return value && value->is_string() ? &value->as_string() : nullptr;
}

bool BoolArg(const Request& request, const char* key) {
  if (!request.args.is_object()) return false;
  const Json* value = request.args.Get(key);
  return value && value->is_bool() && value->as_bool();
}

Reply Refusal(const std::string& id, Error error) {
  Reply reply;
  reply.id = id;
  reply.error = std::move(error);
  return reply;
}

Reply Done(const std::string& id, Json data) {
  Reply reply;
  reply.id = id;
  reply.ok = true;
  reply.data = std::move(data);
  return reply;
}

Error NoSuchWindow() { return MakeError(ErrorCode::kNoWindow, "The window closed before this could be done."); }

bool Holds(const std::vector<const WindowTabs*>& windows, const std::string& number) {
  return std::ranges::any_of(windows, [&number](const WindowTabs* window) { return window->id == number; });
}

// The tabs of `windows` by their identity without case, each with its copies, the most recently used window first. Built once for a request.
std::map<std::string, NamedTab> ById(const std::vector<const WindowTabs*>& windows) {
  std::map<std::string, NamedTab> tabs;
  for (size_t window_at = 0; window_at < windows.size(); ++window_at) {
    const WindowTabs* window = windows[window_at];
    for (size_t tab_at = 0; tab_at < window->tabs.size(); ++tab_at) {
      const TabFacts& tab = window->tabs[tab_at];
      if (tab.id.empty()) continue;
      NamedTab& named = tabs[FoldAscii(tab.id)];
      if (named.id.empty()) named.id = tab.id;
      named.copies.push_back(
          {window->id, tab.pinned, tab.favorite, tab.split, tab.group, tab.group_tabs, tab.space, tab.folder, tab.live_row, window_at, tab_at, tab.live});
    }
  }
  return tabs;
}

std::string Numbered(size_t count, std::string_view what) { return std::to_string(count) + " " + std::string(what); }

// Closes each copy of each tab: none is in a split view (CheckNotInSplit).
void CloseEach(const std::vector<NamedTab>& tabs, ActionHost& host, ActionLog* log) {
  for (const NamedTab& tab : tabs) {
    for (const TabCopy& copy : tab.copies) {
      const CloseOutcome outcome = host.CloseTab(copy.window, TabRef{tab.id, copy.live});
      log->closes.push_back(CloseCall{tab.id, copy.window, copy.live, std::string(), outcome});
    }
  }
}

Json Muted(const NamedTab& tab, bool muted, ActionHost& host) {
  Json windows = Json::MakeArray();
  for (const TabCopy& copy : tab.copies) {
    if (host.MuteTab(copy.window, TabRef{tab.id, copy.live}, muted)) windows.Push(copy.window);
  }
  Json item = Json::MakeObject();
  item.Set("id", tab.id);
  if (windows.items().empty()) {
    item.Set("result", "refused");
    item.Set("why", "It was closed before this could be done.");
  } else {
    item.Set("result", muted ? "muted" : "unmuted");
  }
  item.Set("windows", std::move(windows));
  return item;
}

// `tabs close`, `tabs archive` and `tabs mute`: every id is found, and found fit, before anything is done.
Reply OnTabs(const Request& request, const ListContext& context, const std::vector<const WindowTabs*>& windows, ActionHost& host, ActionLog* log,
             const std::map<std::string, std::string>& held) {
  if (windows.empty()) return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "That Profile has no window, so it has no tab to act on."));
  std::vector<std::string> wanted;
  for (const Json& id : request.args.Get("ids")->items()) wanted.push_back(id.as_string());
  const NamedTabs named = FindTabs(wanted, windows, held);
  if (named.error) return Refusal(request.id, *named.error);
  for (const NamedTab& tab : named.tabs) log->ids.push_back(tab.id);
  const bool archive = request.verb == "tabs.archive";
  // A script never closes a tab of a split view, and archiving one is closing it.
  if (request.verb != "tabs.mute") {
    if (std::optional<Error> refused = CheckNotInSplit(named.tabs)) return Refusal(request.id, std::move(*refused));
  }
  // Nor does a script close a pin that its session holds, by the session's word for it (`tabs archive` has its own refusal of every pin).
  if (request.verb == "tabs.close") {
    if (std::optional<Error> refused = CheckHeldNotPinned(named.tabs, held)) return Refusal(request.id, std::move(*refused));
  }
  if (archive) {
    if (std::optional<Error> refused = CheckArchivable(named.tabs)) return Refusal(request.id, std::move(*refused));
  }
  if (request.verb != "tabs.mute") {
    if (std::optional<Error> refused = CheckGroupsKept(named.tabs)) return Refusal(request.id, std::move(*refused));
  }
  Json items = Json::MakeArray();
  if (request.verb == "tabs.mute") {
    for (const NamedTab& tab : named.tabs) items.Push(Muted(tab, !BoolArg(request, "off"), host));
  } else {
    CloseEach(named.tabs, host, log);
    items = ClosedTabs(log->closes, archive);
  }
  Json data = Json::MakeObject();
  data.Set("profile", context.profile_dir);
  data.Set("tabs", std::move(items));
  if (Json left = LeftOpenTabs(log->closes); !left.items().empty()) data.Set("tabsLeft", std::move(left));
  return Done(request.id, std::move(data));
}

Reply OpenATab(const Request& request, const ListContext& context, const std::string& window, const BrowsingFacts& facts,
               const std::vector<const WindowTabs*>& windows, ActionHost& host, ActionLog* log) {
  const std::string* asked = StringArg(request, "window");
  // An empty window makes a new one: only when that was asked for.
  if (window.empty() ? !asked || *asked != "new" : !Holds(windows, window)) return Refusal(request.id, NoSuchWindow());
  std::string space;
  if (const std::string* wanted = StringArg(request, "space")) {
    Match match = MatchSpace(*wanted, facts, windows, context.fold);
    if (match.error) return Refusal(request.id, std::move(*match.error));
    space = std::move(match.id);
  }
  // A new window shows what the front one shows.
  if (space.empty() && window.empty() && !windows.empty()) space = windows.front()->active_space;
  const OpenedTab opened = host.OpenTab(context.profile_dir, window, space, *StringArg(request, "url"), BoolArg(request, "background"));
  switch (opened.result) {
    case OpenResult::kOpened:
      break;
    case OpenResult::kNoWindow:
      return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "Crescent could not open a tab there: the window closed, or that Profile takes no window now."));
    case OpenResult::kNotLoaded:
      return Refusal(request.id, MakeError(ErrorCode::kNavigationFailed, "Crescent could not start loading that address, so no tab was opened."));
    case OpenResult::kBusy:
      return Refusal(request.id, SplitPickerBusy("tabs open"));
  }
  log->tab = opened.id;
  log->ids.push_back(opened.id);
  Json data = Json::MakeObject();
  data.Set("id", opened.id);
  data.Set("window", opened.window);
  data.Set("profile", context.profile_dir);
  if (context.may_read) {
    data.Set("url", opened.url);
  } else {
    Json redacted = Json::MakeArray();
    redacted.Push("url");
    data.Set("redacted", std::move(redacted));
  }
  return Done(request.id, std::move(data));
}

Reply NewSpace(const Request& request, const ListContext& context, const std::vector<const WindowTabs*>& windows, ActionHost& host, ActionLog* log) {
  const bool show = BoolArg(request, "switch");
  if (show && windows.empty()) {
    return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "There is no window to switch: open one, or leave out --switch. Nothing was made."));
  }
  const SpaceMade made = host.CreateSpace(context.profile_dir, *StringArg(request, "name"));
  switch (made.result) {
    case SpaceResult::kMade:
      break;
    case SpaceResult::kBadName:
      return Refusal(request.id, MakeError(ErrorCode::kInvalidName, "A Space's name is 1 to 256 characters, with no control character."));
    case SpaceResult::kLimit:
      return Refusal(request.id, MakeError(ErrorCode::kLimitReached, "This Profile has as many Spaces as it can hold."));
    case SpaceResult::kNotWritable:
      return Refusal(request.id, MakeError(ErrorCode::kInternal, "Crescent cannot change this Profile's Spaces now."));
  }
  log->ids.push_back(made.id);
  Json data = Json::MakeObject();
  data.Set("id", made.id);
  data.Set("profile", context.profile_dir);
  if (!show) {
    data.Set("switched", false);
  } else if (host.SwitchSpace(windows.front()->id, made.id)) {
    data.Set("switched", true);
    data.Set("window", windows.front()->id);
  } else {
    // The Space is made, so this is no refusal.
    data.Set("switched", false);
    data.Set("why", "The Space was made, but the window cannot change Spaces now.");
  }
  return Done(request.id, std::move(data));
}

Reply Switch(const Request& request, const ListContext& context, const std::string& window, const BrowsingFacts& facts,
             const std::vector<const WindowTabs*>& windows, ActionHost& host, ActionLog* log) {
  const Match match = MatchSpace(*StringArg(request, "space"), facts, windows, context.fold);
  if (match.error) return Refusal(request.id, *match.error);
  if (!Holds(windows, window)) return Refusal(request.id, NoSuchWindow());
  log->ids.push_back(match.id);
  if (!host.SwitchSpace(window, match.id)) {
    return Refusal(request.id, MakeError(ErrorCode::kCommandDisabled, "That window cannot change Spaces now."));
  }
  Json data = Json::MakeObject();
  data.Set("id", match.id);
  data.Set("name", FindSpace(facts, match.id)->name);
  data.Set("window", window);
  data.Set("profile", context.profile_dir);
  return Done(request.id, std::move(data));
}

// ---- Moves ----

Error BadRequest(std::string message) { return MakeError(ErrorCode::kBadArgs, std::move(message)); }

// Where a tab is to be: in the Space `space`; with `pin` as a pin in `folder` (empty: the top of the Space).
struct Place {
  std::string space;
  std::string folder;
  bool pin = false;
};

// Whether the tab, as the window that was used last holds it, is there already. A pin stays a pin.
bool IsThere(const TabCopy& copy, const Place& place) {
  if (copy.pinned) return copy.space == place.space && copy.folder == place.folder;
  return !place.pin && copy.space == place.space;
}

// What moving these came to, one item a tab, in the order asked. Each tab is asked of one window, the one used last that holds it: a pin's copies in the others
// follow as after the person's own move. A pin goes into `place.folder`; a Today tab too with `place.pin`, else it stays in Today.
Json Moved(const std::vector<NamedTab>& tabs, const Place& place, ActionHost& host) {
  // One call for each window, the one used last first, with its tabs in the order its strip holds them: what the window then shows is Move To's rule for that
  // selection, and neither depends on the order of the ids. A tab that no window holds is not asked for.
  std::vector<const NamedTab*> moving;
  for (const NamedTab& tab : tabs) {
    const TabCopy& copy = tab.copies.front();
    if (!copy.window.empty() && !IsThere(copy, place)) moving.push_back(&tab);
  }
  std::ranges::sort(moving, {}, [](const NamedTab* tab) { return std::pair(tab->copies.front().window_at, tab->copies.front().tab_at); });
  std::set<std::string> done;
  for (size_t first = 0; first < moving.size();) {
    const std::string& window = moving[first]->copies.front().window;
    std::vector<TabRef> tabs_there;
    for (; first < moving.size() && moving[first]->copies.front().window == window; ++first) {
      tabs_there.push_back({moving[first]->id, moving[first]->copies.front().live});
    }
    for (std::string& id : host.MoveTabs(window, tabs_there, place.space, place.folder, place.pin)) done.insert(std::move(id));
  }
  Json items = Json::MakeArray();
  for (const NamedTab& tab : tabs) {
    const TabCopy& copy = tab.copies.front();
    Json item = Json::MakeObject();
    item.Set("id", tab.id);
    if (IsThere(copy, place)) {
      item.Set("result", "unchanged");
      item.Set("why", "It is there already.");
    } else if (copy.window.empty()) {
      item.Set("result", "refused");
      item.Set("why", "It is not open in any window yet, so it was not moved. Show its Space in Crescent, then run this again.");
    } else if (done.contains(tab.id)) {
      item.Set("result", !copy.pinned && place.pin ? "pinned" : "moved");
      item.Set("window", copy.window);
    } else {
      item.Set("result", "refused");
      item.Set("why", "Crescent could not move it: it closed, or that window cannot change its sidebar now.");
    }
    items.Push(std::move(item));
  }
  return items;
}

// The reply of a move: where to, and what became of each tab under `key`.
Reply MoveReply(const Request& request, const ListContext& context, const Place& place, const char* key, Json items) {
  Json data = Json::MakeObject();
  data.Set("profile", context.profile_dir);
  // A Favorite has none.
  if (!place.space.empty()) data.Set("space", place.space);
  if (!place.folder.empty()) data.Set("folder", place.folder);
  data.Set(key, std::move(items));
  return Done(request.id, std::move(data));
}

// The folder a word names, as the caller sees folders, within `space` when that is not empty.
Match FolderAsked(const std::string& wanted, const std::string& space, const ListContext& context, const BrowsingFacts& facts) {
  return MatchFolder(wanted, space, facts, ShowFolders(facts, context.may_read), context.fold);
}

Reply MoveTheTabs(const Request& request, const ListContext& context, const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows,
                  ActionHost& host, ActionLog* log, const std::map<std::string, std::string>& held) {
  if (windows.empty()) return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "That Profile has no window, so it has no tab to move."));
  std::vector<std::string> wanted;
  for (const Json& id : request.args.Get("ids")->items()) wanted.push_back(id.as_string());
  const NamedTabs named = FindTabs(wanted, windows, held);
  if (named.error) return Refusal(request.id, *named.error);
  for (const NamedTab& tab : named.tabs) log->ids.push_back(tab.id);
  // A pin is one thing in every window, and moving it moves every copy. A session's "t2" is one copy of one, so it does not name the pin here.
  for (const std::string& word : wanted) {
    const auto live = held.find(FoldAscii(word));
    if (live == held.end()) continue;
    for (const NamedTab& tab : named.tabs) {
      if (std::ranges::none_of(tab.copies, [&live](const TabCopy& copy) { return copy.live == live->second && copy.pinned; })) continue;
      return Refusal(request.id, BadRequest(word + " is a pin, which is the same in every window. `crescent tabs move` takes its id, " + tab.id + ", not " + word +
                                            ". Nothing was done."));
    }
  }
  Match space = MatchSpace(*StringArg(request, "space"), facts, windows, context.fold);
  if (space.error) return Refusal(request.id, std::move(*space.error));
  Place place{space.id, std::string(), BoolArg(request, "pin")};
  if (const std::string* folder = StringArg(request, "folder")) {
    // A folder holds pins. An empty one is the top of the Space, as a pin.
    place.pin = true;
    if (!folder->empty()) {
      Match match = FolderAsked(*folder, place.space, context, facts);
      if (match.error) return Refusal(request.id, std::move(*match.error));
      place.folder = std::move(match.id);
    }
  }
  if (std::optional<Error> refused = CheckMovable(named.tabs)) return Refusal(request.id, std::move(*refused));
  return MoveReply(request, context, place, "tabs", Moved(named.tabs, place, host));
}

Reply MoveAPin(const Request& request, const ListContext& context, const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows, ActionHost& host,
               ActionLog* log) {
  if (windows.empty()) return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "That Profile has no window, so no pin of it can be moved."));
  // A pin that `pins list` has and no window holds (the Profile keeps it, or an import brought it and no window has made it yet) is found too, and is answered as
  // one that is not open: there is no tab of it to move.
  WindowTabs unopened;  // no window: its id is empty. Searched last, so a window's copy of a pin comes before this one.
  for (const PinFacts& kept : facts.pins) {
    TabFacts tab;
    tab.id = kept.id;
    tab.space = kept.space;
    tab.folder = kept.folder;
    tab.split = kept.split;
    tab.pinned = true;
    tab.favorite = kept.favorite;
    unopened.tabs.push_back(std::move(tab));
  }
  std::vector<const WindowTabs*> searched = windows;
  searched.push_back(&unopened);
  const NamedTabs named = FindTabs({*StringArg(request, "id")}, searched);
  if (named.error) return Refusal(request.id, *named.error);
  const NamedTab& pin = named.tabs.front();
  log->ids.push_back(pin.id);
  if (!pin.copies.front().pinned) {
    return Refusal(request.id, BadRequest(pin.id + " is not a pin. Nothing was done. `crescent tabs move` moves a tab, and `crescent pin` pins one."));
  }
  if (std::optional<Error> refused = CheckMovable(named.tabs)) return Refusal(request.id, std::move(*refused));
  Place place{pin.copies.front().space, std::string(), true};
  if (const std::string* wanted = StringArg(request, "space")) {
    Match space = MatchSpace(*wanted, facts, windows, context.fold);
    if (space.error) return Refusal(request.id, std::move(*space.error));
    place.space = std::move(space.id);
  }
  // Without --folder it goes to the top of the Space, as the panel's "Pin at top level" does.
  if (const std::string* folder = StringArg(request, "folder"); folder && !folder->empty()) {
    Match match = FolderAsked(*folder, place.space, context, facts);
    if (match.error) return Refusal(request.id, std::move(*match.error));
    place.folder = std::move(match.id);
  }
  return MoveReply(request, context, place, "pins", Moved(named.tabs, place, host));
}

Reply PinATab(const Request& request, const ListContext& context, const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows, ActionHost& host,
              ActionLog* log, const std::map<std::string, std::string>& held) {
  if (windows.empty()) return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "That Profile has no window, so it has no tab to pin."));
  const NamedTabs named = FindTabs({*StringArg(request, "tab")}, windows, held);
  if (named.error) return Refusal(request.id, *named.error);
  const NamedTab& tab = named.tabs.front();
  log->ids.push_back(tab.id);
  const TabCopy& copy = tab.copies.front();
  const std::string* wanted = StringArg(request, "folder");
  const bool into = wanted && !wanted->empty();
  // A pin is left where it is: this verb does not unpin, as Cmd+D would.
  if (copy.favorite && into) return Refusal(request.id, BadRequest(tab.id + " is a Favorite, which is in no folder. Nothing was done."));
  if (!copy.pinned) {
    if (std::optional<Error> refused = CheckMovable(named.tabs)) return Refusal(request.id, std::move(*refused));
  }
  Place place{copy.space, std::string(), true};
  if (into) {
    Match match = FolderAsked(*wanted, place.space, context, facts);
    if (match.error) return Refusal(request.id, std::move(*match.error));
    place.folder = std::move(match.id);
  }
  Json items = Json::MakeArray();
  if (copy.pinned) {
    if (into && copy.folder != place.folder) {
      return Refusal(request.id, BadRequest(tab.id + " is a pin already. Nothing was done. `crescent pins move` moves a pin."));
    }
    Json item = Json::MakeObject();
    item.Set("id", tab.id);
    item.Set("result", "unchanged");
    item.Set("why", "It is a pin already.");
    items.Push(std::move(item));
    place.folder = copy.folder;
  } else {
    items = Moved(named.tabs, place, host);
  }
  return MoveReply(request, context, place, "tabs", std::move(items));
}

// ---- Pins and folders that are new ----

Error BadName() { return MakeError(ErrorCode::kInvalidName, "A name is 1 to 256 characters, with no control character."); }

// The Space a new pin or folder goes in, and the folder asked for under `key`. With --space the folder is looked for there; without it, in every Space, and it
// says the Space; with neither, the Space the front window shows.
std::optional<Error> NewPlace(const Request& request, const char* key, const ListContext& context, const BrowsingFacts& facts,
                              const std::vector<const WindowTabs*>& windows, std::string* space, std::string* folder) {
  if (const std::string* wanted = StringArg(request, "space")) {
    Match match = MatchSpace(*wanted, facts, windows, context.fold);
    if (match.error) return std::move(match.error);
    *space = std::move(match.id);
  }
  if (const std::string* wanted = StringArg(request, key); wanted && !wanted->empty()) {
    const ShownFolders folders = ShowFolders(facts, context.may_read);
    Match match = MatchFolder(*wanted, *space, facts, folders, context.fold);
    if (match.error) return std::move(match.error);
    *folder = std::move(match.id);
    *space = FindFolder(folders, *folder)->space;
  }
  if (space->empty() && !windows.empty()) *space = windows.front()->active_space;
  if (space->empty()) return MakeError(ErrorCode::kNoWindow, "No window shows a Space, so name one with --space.");
  return std::nullopt;
}

Reply AddAPin(const Request& request, const ListContext& context, const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows, ActionHost& host,
              ActionLog* log) {
  const Error no_window =
      MakeError(ErrorCode::kNoWindow, "That Profile has no window that shows its pins: open one in Crescent, then run it again. Nothing was added.");
  if (windows.empty()) return Refusal(request.id, no_window);
  NewPin pin;
  pin.url = *StringArg(request, "url");
  pin.favorite = BoolArg(request, "favorite");
  if (const std::string* name = StringArg(request, "name")) pin.name = *name;
  if (std::optional<Error> error = NewPlace(request, "folder", context, facts, windows, &pin.space, &pin.folder)) {
    return Refusal(request.id, std::move(*error));
  }
  const PinMade made = host.AddPin(context.profile_dir, pin);
  switch (made.result) {
    case PinResult::kMade:
      break;
    case PinResult::kNoWindow:
      return Refusal(request.id, no_window);
    case PinResult::kBadName:
      return Refusal(request.id, BadName());
    case PinResult::kNotWritable:
      return Refusal(request.id, MakeError(ErrorCode::kInternal, "Crescent cannot change this Profile's pins now."));
  }
  log->ids.push_back(made.id);
  Json data = Json::MakeObject();
  data.Set("id", made.id);
  data.Set("profile", context.profile_dir);
  // A Favorite is in every Space.
  if (!pin.favorite) data.Set("space", pin.space);
  if (!pin.folder.empty()) data.Set("folder", pin.folder);
  data.Set("favorite", pin.favorite);
  if (context.may_read) {
    data.Set("url", made.url);
  } else {
    Json redacted = Json::MakeArray();
    redacted.Push("url");
    data.Set("redacted", std::move(redacted));
  }
  return Done(request.id, std::move(data));
}

Error TooDeep() {
  return MakeError(ErrorCode::kLimitReached, "Folders go at most " + std::to_string(kMaxFolderDepth) + " deep inside one another. Nothing was changed.");
}

Reply NewFolder(const Request& request, const ListContext& context, const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows, ActionHost& host,
                ActionLog* log) {
  std::string space, parent;
  if (std::optional<Error> error = NewPlace(request, "parent", context, facts, windows, &space, &parent)) return Refusal(request.id, std::move(*error));
  if (!parent.empty()) {
    log->ids.push_back(parent);
    const ShownFolders folders = ShowFolders(facts, context.may_read);
    if (FindFolder(folders, parent)->depth >= kMaxFolderDepth) return Refusal(request.id, TooDeep());
  }
  const FolderMade made = host.CreateFolder(context.profile_dir, space, parent, *StringArg(request, "name"));
  switch (made.result) {
    case FolderResult::kMade:
      break;
    case FolderResult::kBadName:
      return Refusal(request.id, BadName());
    case FolderResult::kLimit:
      return Refusal(request.id, MakeError(ErrorCode::kLimitReached, "This Profile has as many folders as it can hold. Nothing was made."));
    case FolderResult::kNotWritable:
      return Refusal(request.id, MakeError(ErrorCode::kInternal, "Crescent cannot change this Profile's folders now."));
  }
  log->ids.insert(log->ids.begin(), made.id);
  Json data = Json::MakeObject();
  data.Set("id", made.id);
  data.Set("profile", context.profile_dir);
  data.Set("space", space);
  if (!parent.empty()) data.Set("parent", parent);
  return Done(request.id, std::move(data));
}

Reply MoveAFolder(const Request& request, const ListContext& context, const BrowsingFacts& facts, ActionHost& host, ActionLog* log) {
  const ShownFolders folders = ShowFolders(facts, context.may_read);
  Match moving = MatchFolder(*StringArg(request, "folder"), std::string(), facts, folders, context.fold);
  if (moving.error) return Refusal(request.id, std::move(*moving.error));
  log->ids.push_back(moving.id);
  const ShownFolder& folder = *FindFolder(folders, moving.id);
  std::string parent;
  if (const std::string& wanted = *StringArg(request, "parent"); !wanted.empty()) {
    Match target = MatchFolder(wanted, folder.space, facts, folders, context.fold);
    if (target.error && target.error->code == ErrorCodeName(ErrorCode::kNotFound)) {
      // Said apart, when it names a folder somewhere else: a folder is moved within its Space.
      const Match anywhere = MatchFolder(wanted, std::string(), facts, folders, context.fold);
      if (!anywhere.error || anywhere.error->code == ErrorCodeName(ErrorCode::kAmbiguous)) {
        return Refusal(request.id, BadRequest("That folder is in another Space, and folders move keeps a folder in its Space. Nothing was changed."));
      }
    }
    if (target.error) return Refusal(request.id, std::move(*target.error));
    parent = std::move(target.id);
    log->ids.push_back(parent);
  }
  // Not into itself, nor into what it holds: up from the new parent, the folder must not be met.
  int depth = 0;
  for (const ShownFolder* up = parent.empty() ? nullptr : FindFolder(folders, parent); up; up = FindFolder(folders, up->parent)) {
    if (up->id == folder.id) return Refusal(request.id, BadRequest("A folder cannot go inside itself or a folder it holds. Nothing was changed."));
    ++depth;
  }
  const bool there = folder.parent == parent;
  if (!there) {
    // How far down the folder's own folders go: they follow it in the tree, deeper than it is.
    int height = 0;
    bool within = false;
    for (const ShownFolder& one : folders.tree) {
      if (within && one.depth <= folder.depth) break;
      if (within) height = std::max(height, one.depth - folder.depth);
      within = within || one.id == folder.id;
    }
    if (depth + height > kMaxFolderDepth) return Refusal(request.id, TooDeep());
    if (!host.MoveFolder(context.profile_dir, folder.id, parent)) {
      return Refusal(request.id, MakeError(ErrorCode::kInternal, "Crescent cannot change this Profile's folders now."));
    }
  }
  Json data = Json::MakeObject();
  data.Set("id", folder.id);
  data.Set("result", there ? "unchanged" : "moved");
  data.Set("profile", context.profile_dir);
  data.Set("space", folder.space);
  data.Set("parent", parent);
  return Done(request.id, std::move(data));
}

}  // namespace

bool IsOpenableAddress(std::string_view url) {
  for (const char c : url) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte == 0x7f) return false;
  }
  const std::string head = FoldAscii(std::string(url.substr(0, 8)));
  size_t host_at = 0;
  if (head.starts_with("http://")) {
    host_at = 7;
  } else if (head.starts_with("https://")) {
    host_at = 8;
  } else {
    return false;
  }
  const std::string_view rest = url.substr(host_at);
  const std::string_view authority = rest.substr(0, rest.find_first_of("/?#\\"));
  const std::string_view host = authority.substr(authority.rfind('@') + 1);  // all of it when there is no '@'
  return !host.empty() && host.front() != ':';
}

Error LongPinAddress() {
  return MakeError(ErrorCode::kBadArgs, "pins add takes an address of at most " + std::to_string(kMaxPinAddressBytes) +
                                            " bytes written out: a longer one would be lost when Crescent restarts.");
}

// The address is the caller's own, and is not repeated: a reply holds one only with tabs.read.
Error BadAddress(std::string_view words) {
  return MakeError(ErrorCode::kBadArgs, std::string(words) + " takes an http or https address written in full, such as https://example.com/.");
}

std::optional<Error> CheckActionArgs(const Request& request) {
  if (request.verb == "tabs.open" || request.verb == "pins.add") {
    const std::string* url = StringArg(request, "url");
    if (!url || !IsOpenableAddress(*url)) return BadAddress(request.verb == "tabs.open" ? "tabs open" : "pins add");
  }
  if (request.verb == "pins.add" && BoolArg(request, "favorite") && (StringArg(request, "space") || StringArg(request, "folder"))) {
    return BadRequest("A Favorite is in every Space and in no folder: leave out --space and --folder, or --favorite.");
  }
  if (request.verb == "pins.move" && !StringArg(request, "space") && !StringArg(request, "folder")) {
    return BadRequest("pins move needs --space, --folder or both.");
  }
  return std::nullopt;
}

std::optional<WindowChoice> ChooseRequestWindow(const Request& request,
                                                const std::string& profile_dir,
                                                std::span<const WindowFacts> by_activation) {
  const bool opens = request.verb == "tabs.open";
  if (!opens && request.verb != "commands.run" && request.verb != "spaces.switch") return std::nullopt;
  const std::string* wanted = StringArg(request, "window");
  if (opens && wanted && *wanted == "new") return std::nullopt;
  std::optional<std::string> number;
  if (wanted) number = *wanted;
  WindowChoice choice = ChooseWindow(number, request.profile.has_value(), profile_dir, by_activation);
  if (opens && !wanted && choice.error) choice.error->message = "There is no window to open it in: use --window new, or open one in Crescent.";
  return choice;
}

Json ClosedTabs(const std::vector<CloseCall>& closes, bool archive) {
  std::vector<std::string> order;
  std::map<std::string, std::vector<const CloseCall*>> of;
  for (const CloseCall& close : closes) {
    if (!of.contains(close.id)) order.push_back(close.id);
    of[close.id].push_back(&close);
  }
  Json items = Json::MakeArray();
  for (const std::string& id : order) {
    Json windows = Json::MakeArray();
    size_t closed = 0, left_open = 0;
    for (const CloseCall* close : of.at(id)) {
      switch (close->outcome) {
        case CloseOutcome::kInSplit:
        case CloseOutcome::kPinned:
        case CloseOutcome::kWouldAsk: ++left_open; continue;
        case CloseOutcome::kClosed: ++closed; break;
        case CloseOutcome::kGone: continue;
      }
      windows.Push(close->window);
    }
    // A tab that was left open says so under `tabsLeft` (LeftOpenTabs), not here.
    if (left_open && !closed) continue;
    Json item = Json::MakeObject();
    item.Set("id", id);
    // The one a person has to know of comes first.
    if (closed) {
      item.Set("result", archive ? "archived" : "closed");
    } else {
      item.Set("result", "refused");
      item.Set("why", "It was closed before this could be done.");
    }
    item.Set("windows", std::move(windows));
    items.Push(std::move(item));
  }
  return items;
}

Json LeftOpenTabs(const std::vector<CloseCall>& closes) {
  Json items = Json::MakeArray();
  std::set<std::string> said;
  for (const CloseCall& close : closes) {
    const bool left = close.outcome == CloseOutcome::kInSplit || close.outcome == CloseOutcome::kPinned || close.outcome == CloseOutcome::kWouldAsk;
    if (!left || !said.insert(close.id).second) continue;
    Json item = Json::MakeObject();
    item.Set("id", close.id);
    item.Set("reason", close.outcome == CloseOutcome::kPinned ? "pinned" : close.outcome == CloseOutcome::kWouldAsk ? "would_ask" : "split_view");
    items.Push(std::move(item));
  }
  return items;
}

NamedTabs FindTabs(const std::vector<std::string>& wanted, const std::vector<const WindowTabs*>& windows, const std::map<std::string, std::string>& held) {
  NamedTabs out;
  const auto fail = [&out](Error error) {
    out.tabs.clear();
    out.error = std::move(error);
    return out;
  };
  const std::map<std::string, NamedTab> tabs = ById(windows);
  std::string active;
  if (!windows.empty()) {
    for (const TabFacts& tab : windows.front()->tabs) {
      if (tab.active && !tab.id.empty()) active = FoldAscii(tab.id);
    }
  }
  std::set<std::string> asked;  // a word given again is not looked for again
  std::map<std::string, size_t> taken;  // nor a tab named two ways taken twice: its place in out.tabs
  std::set<std::string> whole_tabs;      // those taken with every copy
  for (const std::string& one : wanted) {
    const std::string lower = FoldAscii(one);
    if (!asked.insert(lower).second) continue;
    if (const auto live = held.find(lower); live != held.end()) {
      std::optional<std::pair<std::string, NamedTab>> found;
      for (const auto& [folded, named] : tabs) {
        for (const TabCopy& copy : named.copies) {
          if (copy.live == live->second) found = {folded, NamedTab{named.id, {copy}}};
        }
      }
      if (!found) {
        return fail(MakeError(ErrorCode::kTabGone,
                              "\"" + crescent::fs::DisplayName(one) + "\" is not in a window now: it closed, or is being moved. Nothing was done."));
      }
      const auto [at, added] = taken.try_emplace(found->first, out.tabs.size());
      if (added) {
        out.tabs.push_back(std::move(found->second));
      } else if (!whole_tabs.contains(found->first)) {
        std::vector<TabCopy>& copies = out.tabs[at->second].copies;
        copies.push_back(std::move(found->second.copies.front()));
        std::ranges::sort(copies, {}, [](const TabCopy& copy) { return std::pair(copy.window_at, copy.tab_at); });
      }
      continue;
    }
    std::vector<std::map<std::string, NamedTab>::const_iterator> found;
    if (lower == "active") {
      if (const auto tab = tabs.find(active); tab != tabs.end()) found.push_back(tab);
      if (found.empty()) return fail(MakeError(ErrorCode::kNotFound, "The front window has no active tab to act on. Nothing was done."));
    } else if (const auto whole = tabs.find(lower); whole != tabs.end()) {
      // The whole id first: it names its tab even when it begins another's.
      found.push_back(whole);
    } else if (lower.size() >= kMinIdPrefix) {
      for (auto tab = tabs.lower_bound(lower); tab != tabs.end() && tab->first.starts_with(lower); ++tab) found.push_back(tab);
    }
    const std::string shown = "\"" + crescent::fs::DisplayName(one) + "\"";
    if (found.empty()) {
      const std::string short_one =
          lower.size() < kMinIdPrefix ? " A shortened id needs at least " + Numbered(kMinIdPrefix, "characters.") : std::string();
      return fail(MakeError(ErrorCode::kNotFound, "No tab of this Profile has the id " + shown + ". Nothing was done." + short_one));
    }
    if (found.size() > 1) {
      Error error = MakeError(ErrorCode::kAmbiguous, "More than one tab's id begins with " + shown + ": give more of it. Nothing was done.");
      error.candidates = Json::MakeArray();
      for (const auto& tab : found) {
        Json candidate = Json::MakeObject();
        candidate.Set("id", tab->second.id);
        error.candidates.Push(std::move(candidate));
      }
      return fail(std::move(error));
    }
    // Every copy of it, though one was named by itself before.
    const auto [at, added] = taken.try_emplace(found.front()->first, out.tabs.size());
    if (added) {
      out.tabs.push_back(found.front()->second);
    } else {
      out.tabs[at->second] = found.front()->second;
    }
    whole_tabs.insert(found.front()->first);
  }
  return out;
}

Error WouldAskError() {
  return MakeError(ErrorCode::kTabWouldAsk, "This tab's page asks before it is left, and a script does not answer that. Close the tab in Crescent yourself.");
}

Error PinnedError() {
  return MakeError(ErrorCode::kTabPinned, "This tab is a pin. A script does not close a pin: close it in Crescent, or take it out of the pins first.");
}

Error InSplitError() {
  return MakeError(ErrorCode::kTabInSplit, "This tab is in a split view. Take it out of the split view, or close the split view yourself.");
}

std::optional<Error> CheckHeldNotPinned(const std::vector<NamedTab>& tabs, const std::map<std::string, std::string>& held) {
  std::set<std::string_view> lives;
  for (const auto& [word, live] : held) lives.insert(live);
  for (const NamedTab& tab : tabs) {
    if (std::ranges::any_of(tab.copies, [&](const TabCopy& copy) { return copy.pinned && lives.contains(copy.live); })) return PinnedError();
  }
  return std::nullopt;
}

std::optional<Error> CheckNotInSplit(const std::vector<NamedTab>& tabs) {
  for (const NamedTab& tab : tabs) {
    if (std::ranges::any_of(tab.copies, [](const TabCopy& copy) { return !copy.split.empty(); })) return InSplitError();
  }
  return std::nullopt;
}

std::optional<Error> CheckGroupsKept(const std::vector<NamedTab>& tabs) {
  // How many of each window's groups the request takes.
  std::map<std::pair<std::string, std::string>, size_t> taken;
  for (const NamedTab& tab : tabs) {
    for (const TabCopy& copy : tab.copies) {
      if (!copy.group.empty()) ++taken[{copy.window, copy.group}];
    }
  }
  for (const NamedTab& tab : tabs) {
    for (const TabCopy& copy : tab.copies) {
      if (copy.group.empty() || taken[{copy.window, copy.group}] < copy.group_tabs) continue;
      return MakeError(ErrorCode::kNotArchivable, tab.id +
                                                      " is in a tab group that this would leave with no tab, which deletes the group. Nothing was done. "
                                                      "Close it in Crescent, which asks you first.");
    }
  }
  return std::nullopt;
}

std::optional<Error> CheckGroupsKept(const std::vector<std::string>& lives, const std::vector<const WindowTabs*>& windows) {
  std::vector<NamedTab> tabs;
  for (const auto& [folded, named] : ById(windows)) {
    for (const TabCopy& copy : named.copies) {
      if (std::ranges::find(lives, copy.live) != lives.end()) tabs.push_back({named.id, {copy}});
    }
  }
  return CheckGroupsKept(tabs);
}

std::optional<Error> CheckArchivable(const std::vector<NamedTab>& tabs) {
  for (const NamedTab& tab : tabs) {
    for (const TabCopy& copy : tab.copies) {
      const char* what = copy.favorite ? "a Favorite" : copy.pinned ? "a pin" : !copy.split.empty() ? "a pane of a split view" : nullptr;
      if (!what) continue;
      return MakeError(ErrorCode::kNotArchivable, tab.id + " is " + what +
                                                      ". tabs archive takes only Today tabs that are in no split view. Nothing was done. "
                                                      "`crescent tabs close` does what Cmd+W does.");
    }
  }
  return std::nullopt;
}

std::optional<Error> CheckMovable(const std::vector<NamedTab>& tabs) {
  for (const NamedTab& tab : tabs) {
    for (const TabCopy& copy : tab.copies) {
      const char* what = copy.favorite        ? "a Favorite"
                         : !copy.split.empty() ? "a pane of a split view"
                         : !copy.group.empty() ? "in a tab group"
                         : copy.live_row      ? "an item of a Live Folder"
                                              : nullptr;
      if (!what) continue;
      return BadRequest(tab.id + " is " + what + ", which Crescent's Move To does not move. Nothing was done.");
    }
  }
  return std::nullopt;
}

bool IsIdShaped(std::string_view text) {
  if (text == "active") return true;
  if (text.size() < kMinIdPrefix || text.size() > kMaxIdLength) return false;
  return std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == '-'; });
}

bool IsAction(std::string_view verb) { return std::ranges::find(kActions, verb) != kActions.end(); }

Reply RunAction(const Request& request,
                const ListContext& context,
                const std::string& window,
                const BrowsingFacts& facts,
                ActionHost& host,
                ActionLog* log,
                const std::map<std::string, std::string>& held) {
  if (std::optional<Error> error = CheckArgs(request.verb, request.args)) return Refusal(request.id, std::move(*error));
  if (std::optional<Error> error = CheckActionArgs(request)) return Refusal(request.id, std::move(*error));
  if (context.profile_dir.empty()) {
    return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "Crescent has no window, so name a Profile with --profile."));
  }
  // Only the normal windows of this Profile: a private window and another Profile are never acted in.
  const std::vector<const WindowTabs*> windows = ScriptWindows(facts, context.profile_dir);
  if (request.verb == "tabs.close" || request.verb == "tabs.archive" || request.verb == "tabs.mute") {
    return OnTabs(request, context, windows, host, log, held);
  }
  if (request.verb == "tabs.open") return OpenATab(request, context, window, facts, windows, host, log);
  if (request.verb == "tabs.move") return MoveTheTabs(request, context, facts, windows, host, log, held);
  if (request.verb == "pins.add") return AddAPin(request, context, facts, windows, host, log);
  if (request.verb == "pin") return PinATab(request, context, facts, windows, host, log, held);
  if (request.verb == "pins.move") return MoveAPin(request, context, facts, windows, host, log);
  if (request.verb == "folders.new") return NewFolder(request, context, facts, windows, host, log);
  if (request.verb == "folders.move") return MoveAFolder(request, context, facts, host, log);
  if (request.verb == "spaces.new") return NewSpace(request, context, windows, host, log);
  if (request.verb == "spaces.switch") return Switch(request, context, window, facts, windows, host, log);
  return Refusal(request.id, MakeError(ErrorCode::kUnknownVerb, "No such action."));
}

}  // namespace crescent::control
