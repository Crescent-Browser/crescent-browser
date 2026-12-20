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

constexpr auto kActions =
    std::to_array<std::string_view>({"tabs.open", "tabs.close", "tabs.archive", "tabs.mute", "spaces.new", "spaces.switch"});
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
  for (const WindowTabs* window : windows) {
    for (const TabFacts& tab : window->tabs) {
      if (tab.id.empty()) continue;
      NamedTab& named = tabs[FoldAscii(tab.id)];
      if (named.id.empty()) named.id = tab.id;
      named.copies.push_back({window->id, tab.pinned, tab.favorite, !tab.split.empty(), tab.group, tab.group_tabs});
    }
  }
  return tabs;
}

std::string Numbered(size_t count, std::string_view what) { return std::to_string(count) + " " + std::string(what); }

// What `tabs close` or `tabs archive` came to for one tab, from what became of each of its copies.
Json Closed(const NamedTab& tab, bool archive, ActionHost& host) {
  Json windows = Json::MakeArray();
  size_t closed = 0, unloaded = 0, kept = 0, waiting = 0;
  for (const TabCopy& copy : tab.copies) {
    switch (host.CloseTab(copy.window, tab.id)) {
      case CloseOutcome::kClosed: ++closed; break;
      case CloseOutcome::kUnloaded: ++unloaded; break;
      case CloseOutcome::kKeptLoaded: ++kept; break;
      case CloseOutcome::kWaiting: ++waiting; break;
      case CloseOutcome::kGone: continue;
    }
    windows.Push(copy.window);
  }
  Json item = Json::MakeObject();
  item.Set("id", tab.id);
  // The one a person has to know of comes first.
  if (waiting) {
    item.Set("result", "waiting");
    // Said so that it is true of a page that only has something to run first, too.
    item.Set("why", "The page, or one it shares a split view with, is being asked before it is left. If you are asked, agree in Crescent for the close to go on.");
  } else if (closed) {
    item.Set("result", archive ? "archived" : "closed");
  } else if (unloaded) {
    item.Set("result", "unloaded");
  } else if (kept) {
    item.Set("result", "kept_loaded");
    item.Set("why", "It is a pin that stays loaded, such as one you keep loaded, so it was only left.");
  } else {
    item.Set("result", "refused");
    item.Set("why", "It was closed before this could be done.");
  }
  item.Set("windows", std::move(windows));
  return item;
}

Json Muted(const NamedTab& tab, bool muted, ActionHost& host) {
  Json windows = Json::MakeArray();
  for (const TabCopy& copy : tab.copies) {
    if (host.MuteTab(copy.window, tab.id, muted)) windows.Push(copy.window);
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
Reply OnTabs(const Request& request, const ListContext& context, const std::vector<const WindowTabs*>& windows, ActionHost& host, ActionLog* log) {
  if (windows.empty()) return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "That Profile has no window, so it has no tab to act on."));
  std::vector<std::string> wanted;
  for (const Json& id : request.args.Get("ids")->items()) wanted.push_back(id.as_string());
  const NamedTabs named = FindTabs(wanted, windows);
  if (named.error) return Refusal(request.id, *named.error);
  for (const NamedTab& tab : named.tabs) log->ids.push_back(tab.id);
  const bool archive = request.verb == "tabs.archive";
  if (archive) {
    if (std::optional<Error> refused = CheckArchivable(named.tabs)) return Refusal(request.id, std::move(*refused));
  }
  if (request.verb != "tabs.mute") {
    if (std::optional<Error> refused = CheckGroupsKept(named.tabs)) return Refusal(request.id, std::move(*refused));
  }
  Json items = Json::MakeArray();
  for (const NamedTab& tab : named.tabs) {
    items.Push(request.verb == "tabs.mute" ? Muted(tab, !BoolArg(request, "off"), host) : Closed(tab, archive, host));
  }
  Json data = Json::MakeObject();
  data.Set("profile", context.profile_dir);
  data.Set("tabs", std::move(items));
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

// The address is the caller's own, and is not repeated: a reply holds one only with tabs.read.
Error BadAddress() { return MakeError(ErrorCode::kBadArgs, "tabs open takes an http or https address written in full, such as https://example.com/."); }

std::optional<Error> CheckActionArgs(const Request& request) {
  if (request.verb != "tabs.open") return std::nullopt;
  const std::string* url = StringArg(request, "url");
  if (!url || !IsOpenableAddress(*url)) return BadAddress();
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

NamedTabs FindTabs(const std::vector<std::string>& wanted, const std::vector<const WindowTabs*>& windows) {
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
  std::set<std::string> taken;  // nor a tab named two ways taken twice
  for (const std::string& one : wanted) {
    const std::string lower = FoldAscii(one);
    if (!asked.insert(lower).second) continue;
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
    if (taken.insert(found.front()->first).second) out.tabs.push_back(found.front()->second);
  }
  return out;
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

std::optional<Error> CheckArchivable(const std::vector<NamedTab>& tabs) {
  for (const NamedTab& tab : tabs) {
    for (const TabCopy& copy : tab.copies) {
      const char* what = copy.favorite ? "a Favorite" : copy.pinned ? "a pin" : copy.split ? "a pane of a split view" : nullptr;
      if (!what) continue;
      return MakeError(ErrorCode::kNotArchivable, tab.id + " is " + what +
                                                      ". tabs archive takes only Today tabs that are in no split view. Nothing was done. "
                                                      "`crescent tabs close` does what Cmd+W does.");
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
                ActionLog* log) {
  if (std::optional<Error> error = CheckArgs(request.verb, request.args)) return Refusal(request.id, std::move(*error));
  if (std::optional<Error> error = CheckActionArgs(request)) return Refusal(request.id, std::move(*error));
  if (context.profile_dir.empty()) {
    return Refusal(request.id, MakeError(ErrorCode::kNoWindow, "Crescent has no window, so name a Profile with --profile."));
  }
  // Only the normal windows of this Profile: a private window and another Profile are never acted in.
  const std::vector<const WindowTabs*> windows = ScriptWindows(facts, context.profile_dir);
  if (request.verb == "tabs.close" || request.verb == "tabs.archive" || request.verb == "tabs.mute") {
    return OnTabs(request, context, windows, host, log);
  }
  if (request.verb == "tabs.open") return OpenATab(request, context, window, facts, windows, host, log);
  if (request.verb == "spaces.new") return NewSpace(request, context, windows, host, log);
  if (request.verb == "spaces.switch") return Switch(request, context, window, facts, windows, host, log);
  return Refusal(request.id, MakeError(ErrorCode::kUnknownVerb, "No such action."));
}

}  // namespace crescent::control
