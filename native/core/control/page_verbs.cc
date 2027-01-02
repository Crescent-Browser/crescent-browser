// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/page_verbs.h"

#include <algorithm>
#include <array>
#include <utility>

#include "native/core/control/capabilities.h"
#include "native/core/control/page_act.h"
#include "native/core/control/record.h"
#include "native/core/control/verbs.h"

namespace crescent::control {

namespace {

constexpr auto kPageVerbs = std::to_array<std::string_view>(
    {"open", "back", "forward", "reload", "close", "tab.list", "tab.new", "tab.select", "tab.close", "tab.adopt"});
constexpr std::string_view kBlankPage = "about:blank";
constexpr std::string_view kIsolatedCapability = "page.isolated";

const std::string* StringArg(const Request& request, const char* key) {
  if (!request.args.is_object()) return nullptr;
  const Json* value = request.args.Get(key);
  return value && value->is_string() ? &value->as_string() : nullptr;
}
bool Flag(const Request& request, const char* key) {
  if (!request.args.is_object()) return false;
  const Json* value = request.args.Get(key);
  return value && value->is_bool() && value->as_bool();
}

Error BadArgs(std::string message) { return MakeError(ErrorCode::kBadArgs, std::move(message)); }
Error NoTab() { return MakeError(ErrorCode::kNotFound, "The session has no tab. `crescent open <url>` opens one."); }
Error NoWindow() { return MakeError(ErrorCode::kNoWindow, "That Profile has no window open for a script's tab."); }
Error Full() {
  return MakeError(ErrorCode::kLimitReached,
                   "A Profile has at most " + std::to_string(kMaxSessionsPerProfile) + " script sessions. `crescent close --session <name>` ends one.");
}

// A tab of the windows a script may use.
struct Seen {
  const WindowTabs* window = nullptr;
  const TabFacts* tab = nullptr;
};
std::optional<Seen> Where(const std::vector<const WindowTabs*>& windows, std::string_view live) {
  for (const WindowTabs* window : windows) {
    for (const TabFacts& tab : window->tabs) {
      if (tab.live == live) return Seen{window, &tab};
    }
  }
  return std::nullopt;
}

// Which tab `adopt` takes for an id of Crescent's, or "active". A pin has a copy in each window: the one the session has, else a loaded one of the window used
// most recently.
std::optional<Seen> Adopted(const std::vector<const WindowTabs*>& windows, const std::string& identity, bool active, const PageSession* session) {
  std::optional<Seen> found;
  for (const WindowTabs* window : windows) {
    for (const TabFacts& tab : window->tabs) {
      if (tab.id != identity || tab.live.empty()) continue;
      const Seen seen{window, &tab};
      // The front window is looked at first, and "active" is its own active tab.
      if (active) {
        if (tab.active) return seen;
        continue;
      }
      if (session && session->ByLive(tab.live)) return seen;
      if (!found || (!found->tab->loaded && tab.loaded)) found = seen;
    }
  }
  return found;
}

// Whether the tab is a pane of a split view: a script never closes one (InSplitError).
bool InSplit(const std::vector<const WindowTabs*>& windows, const std::string& live) {
  const std::optional<Seen> seen = Where(windows, live);
  return seen && !seen->tab->split.empty();
}

// Whether the tab is a pin: a script never closes one that a session holds (PinnedError).
bool IsPin(const std::vector<const WindowTabs*>& windows, const std::string& live) {
  const std::optional<Seen> seen = Where(windows, live);
  return seen && seen->tab->pinned;
}

// The session's tab a word names, or why none.
struct Named {
  const SessionTab* tab = nullptr;
  std::optional<Error> error;
};
Named SessionTabNamed(const PageSession* session, const std::string& word) {
  if (session) {
    if (const SessionTab* tab = session->Find(word)) return {tab, std::nullopt};
    // A number that was given and is not held any more. It closed, unless the session kept why it did not.
    if (const std::optional<uint64_t> number = ParseTabNumber(word); number && *number < session->next) {
      const auto why = session->let_go.find(*number);
      std::string said = word + " was closed.";
      if (why != session->let_go.end()) {
        said = why->second == LetGo::kTakenBack ? "You took " + word + " back from this session."
                                                : word + " was not closed, but the session no longer holds it.";
      }
      return {nullptr, MakeError(ErrorCode::kTabGone, std::move(said))};
    }
  }
  return {nullptr, MakeError(ErrorCode::kNotFound, "The session has no such tab. `crescent tab` lists them.")};
}

Reply Refused(const Request& request, Error error) {
  Reply reply;
  reply.id = request.id;
  reply.error = std::move(error);
  return reply;
}
Reply Done(const Request& request, Json data) {
  Reply reply;
  reply.id = request.id;
  reply.ok = true;
  reply.data = std::move(data);
  return reply;
}

// Adds the tab's address and title to `item`, where the caller may see them.
void Describe(Json& item, const std::optional<PageTabFacts>& facts, const PageReads& reads) {
  if (!facts || !reads.Allows(facts->site)) return;
  item.Set("url", facts->url);
  item.Set("title", facts->title);
}

}  // namespace

bool IsPageVerb(std::string_view verb) { return IsReadVerb(verb) || IsActVerb(verb) || std::find(kPageVerbs.begin(), kPageVerbs.end(), verb) != kPageVerbs.end(); }

std::optional<Error> CheckPageArgs(const Request& request) {
  if (!IsPageVerb(request.verb)) return std::nullopt;
  if (!IsSessionName(request.session)) return BadArgs("A session's name is 1 to 64 letters, digits, \".\", \"-\" and \"_\".");
  if (std::optional<Error> error = CheckReadArgs(request)) return error;
  if (std::optional<Error> error = CheckActArgs(request)) return error;
  // `wait --url` takes a pattern of addresses, which CheckReadArgs looks at.
  if (const std::string* url = StringArg(request, "url"); url && !IsReadVerb(request.verb) && *url != kBlankPage && !IsOpenableAddress(*url)) return BadAddress(FindVerb(request.verb)->words);
  if (const std::string* label = StringArg(request, "label"); label && !IsTabLabel(*label)) {
    return BadArgs("A tab's label starts with a letter, holds letters, digits, \"-\" and \"_\", and is not like a tab's id (t1).");
  }
  return std::nullopt;
}

std::optional<Error> CheckSameTarget(const PageTarget& asked, const PageTarget& now) {
  if (asked.session != now.session) {
    return MakeError(ErrorCode::kTabGone, asked.session == 0 ? "A session of this name was started while you were asked. Nothing was done."
                                                             : "The session this was asked for has ended. Nothing was done.");
  }
  if (asked.live != now.live) {
    return MakeError(ErrorCode::kTabGone, "The call would act on another tab than the one you were asked about. Nothing was done.");
  }
  if (asked.site != now.site) {
    return MakeError(ErrorCode::kTabGone, "The tab shows another site than when you were asked. Nothing was done.");
  }
  return std::nullopt;
}

std::optional<Error> CheckAsked(const PageTarget& asked, const PagePlan& now) {
  // A plan that failed before it found a tab has none to compare.
  if (!now.error || !now.target.live.empty()) {
    if (std::optional<Error> other = CheckSameTarget(asked, now.target)) return other;
  }
  // The person was asked about a tab, and now none is found by what named it.
  if (now.error && !asked.live.empty() && now.target.live.empty() && now.error->code == ErrorCodeName(ErrorCode::kNotFound)) {
    return MakeError(ErrorCode::kTabGone, "The tab you were asked about is gone. Nothing was done.");
  }
  return now.error;
}

Error PrivateWindowError() {
  return MakeError(ErrorCode::kPrivateWindow,
                   "A private or Guest window is open, so a script cannot adopt a tab now. Close it or minimize it, then try again.");
}

std::optional<Error> CheckWaited(const PageTarget& asked, const PagePlan& now) {
  if (asked.session != 0) {
    if (asked.session != now.target.session) return MakeError(ErrorCode::kTabGone, "The session this was asked for has ended. Nothing was done.");
    if ((!now.error || !now.target.live.empty()) && asked.live != now.target.live) {
      return MakeError(ErrorCode::kTabGone, "The session's tab changed while the call waited. Nothing was done.");
    }
  }
  return now.error;
}

LoadWatch::LoadWatch() = default;
LoadWatch::~LoadWatch() = default;

std::optional<NavigationOutcome> LoadWatch::Expect(int64_t id, bool started) {
  id_ = id;
  started_ = started || early_started_.contains(id);
  const auto early = early_.find(id);
  if (early == early_.end()) return std::nullopt;
  return Settle(early->second);
}

void LoadWatch::ExpectReload() { reload_ = true; }

std::optional<NavigationOutcome> LoadWatch::AsksFirst() {
  // With ours there, it is another reload that asks.
  if (committed_) return std::nullopt;
  return NavigationOutcome::kAsked;
}

std::optional<NavigationOutcome> LoadWatch::Stayed() {
  if (started_) return std::nullopt;
  return NavigationOutcome::kReplaced;
}

std::optional<NavigationOutcome> LoadWatch::Started(int64_t id, bool by_page, bool reload) {
  if (!id_) {
    if (reload_ && reload && !by_page) {
      id_ = id;
      started_ = true;
    } else {
      early_started_.insert(id);
    }
    return std::nullopt;
  }
  if (*id_ == 0) return std::nullopt;
  if (id == *id_) {
    started_ = true;
    return std::nullopt;
  }
  // The browser began another. Ours is over if it had not started (the browser keeps one such). Once ours is there, one that only begins ends nothing: it may
  // never commit.
  if (!by_page && !started_) return NavigationOutcome::kReplaced;
  return std::nullopt;
}

std::optional<NavigationOutcome> LoadWatch::Finished(int64_t id, bool ok, bool at_once, bool stopped, bool new_document) {
  if (!id_) {
    early_[id] = {ok, at_once, stopped};
    return std::nullopt;
  }
  if (id == *id_) return Settle({ok, at_once, stopped});
  // Another document has taken the place of the one asked for before that one had loaded. However it went for the other, the call is not about it.
  if (!(committed_ || frame_) || !new_document) return std::nullopt;
  replaced_ = true;
  return NavigationOutcome::kStillLoading;
}

std::optional<NavigationOutcome> LoadWatch::DocumentLoaded() {
  // Once ours is there, the document that loads is it: another would have ended the call.
  if (!committed_) return std::nullopt;
  return NavigationOutcome::kLoaded;
}

std::optional<NavigationOutcome> LoadWatch::Settle(const Ended& ended) {
  if (!ended.ok) {
    if (!ended.stopped) return NavigationOutcome::kFailed;
    if (!history_) return NavigationOutcome::kReplaced;
    // Given up, which may be a step that began again: what follows is not followed, and the page is not said to have loaded.
    id_ = 0;
    frame_ = true;
    return std::nullopt;
  }
  committed_ = true;
  if (ended.at_once) return NavigationOutcome::kLoaded;
  return std::nullopt;
}

std::optional<NavigationOutcome> LoadWatch::Stopped() {
  // A frame's step, or one that did not start: nothing says what came of it, so the page is not said to have loaded.
  if (frame_) return NavigationOutcome::kStillLoading;
  // The end of another load is not the end of this one.
  if (committed_ || (id_ && *id_ == 0)) return NavigationOutcome::kLoaded;
  return std::nullopt;
}

PagePlace ChoosePlace(const Request& request, const std::string& profile_dir, const PageSessions& sessions) {
  const auto refuse = [&profile_dir](ErrorCode code, std::string message) { return PagePlace{profile_dir, MakeError(code, std::move(message))}; };
  const std::string place = sessions.IsolatedPlaceOf(profile_dir, request.session);
  if (!place.empty()) {
    if (request.verb == "tab.adopt") return refuse(ErrorCode::kBadArgs, "A throwaway session takes no tab of yours. Use another --session to adopt one.");
    return {place, std::nullopt};
  }
  const bool ordinary = sessions.Find(profile_dir, request.session) != nullptr;
  if (Flag(request, "isolated")) {
    if (ordinary) return refuse(ErrorCode::kBadArgs, "That session is one in your Profile. Give --isolated another --session, or `crescent close` it first.");
    if (profile_dir.empty()) return {profile_dir, NoWindow()};
    return {sessions.NextIsolatedPlace(profile_dir), std::nullopt};
  }
  if (!ordinary && request.verb != "close" && sessions.EndedIsolated(profile_dir, request.session)) {
    return refuse(ErrorCode::kTabGone,
                  "The throwaway session of that name has ended. `crescent open --isolated <url>` starts another; after `crescent close`, the name is free for one in your "
                  "Profile.");
  }
  if (request.verb == "eval") return {profile_dir, EvalNotAllowed()};
  return {profile_dir, std::nullopt};
}

namespace {

PagePlan PlanIn(const Request& request,
                const std::string& profile_dir,
                const BrowsingFacts& facts,
                const PageSessions& sessions,
                PageHost& pages) {
  const bool isolated = IsIsolatedPlace(profile_dir);
  PagePlan plan;
  plan.capability = "open";
  const std::vector<const WindowTabs*> windows = ScriptWindows(facts, profile_dir);
  const PageSession* session = sessions.Find(profile_dir, request.session);
  if (session && TokenMatches(session->key, request.session_key)) plan.holder = session->holder();
  if (session) plan.about = session->holder();
  const auto refuse = [&plan](Error error) {
    plan.error = std::move(error);
    return std::move(plan);
  };
  if (session) plan.target.session = session->serial;
  if (request.verb == "eval" && !isolated) return refuse(EvalNotAllowed());
  if (request.verb == "tab.adopt" && isolated) return refuse(BadArgs("A throwaway session takes no tab of yours."));
  // The tab the call is about, and what it shows now.
  std::optional<PageTabFacts> shown;
  const auto look = [&](const std::string& live) {
    const std::optional<Seen> seen = Where(windows, live);
    if (!seen) return false;
    plan.target.live = live;
    plan.identity = seen->tab->id;
    plan.window = seen->window->id;
    shown = pages.PageTab(profile_dir, live);
    if (!shown) return false;
    plan.target.site = shown->site;
    plan.address = shown->url;
    plan.title = shown->title;
    return true;
  };
  // A new tab goes to the window used most recently.
  const auto new_tab = [&]() -> std::optional<Error> {
    if (!session && sessions.CountOf(profile_dir) >= kMaxSessionsPerProfile) return Full();
    // The first tab of a throwaway session makes its window, with its context.
    if (isolated && !session) return std::nullopt;
    if (windows.empty()) return NoWindow();
    plan.window = windows.front()->id;
    return std::nullopt;
  };
  const SessionTab* active = session ? session->Active() : nullptr;
  const std::string* word = StringArg(request, "tab");
  // Why a tab of the session cannot be looked at.
  const auto unseen = [&](const std::string& live) {
    return MakeError(ErrorCode::kTabGone, pages.TabAway(profile_dir, live) ? "That tab is being moved between windows. Try again." : "That tab is gone.");
  };

  // A ref is one of the active tab's last snapshot, and of the document that is there. Said before anything is asked of the person.
  const auto take_ref = [&]() -> std::optional<Error> {
    const std::string* selector = StringArg(request, "selector");
    if (!selector) return std::nullopt;
    const std::optional<Selector> parsed = ParseSelector(*selector);
    if (!parsed || parsed->kind != Selector::Kind::kRef) return std::nullopt;
    const auto found = std::find_if(active->refs.begin(), active->refs.end(), [&parsed](const SnapshotRef& ref) { return ref.number == parsed->ref; });
    if (found == active->refs.end()) return UnknownRefError(parsed->ref);
    plan.ref = *found;
    plan.document = active->document;
    return std::nullopt;
  };

  if (request.verb == "open") {
    if (!active) {
      if (std::optional<Error> error = new_tab()) return refuse(std::move(*error));
      return plan;
    }
    if (!look(active->live)) return refuse(unseen(active->live));
    plan.tab = TabIdOf(active->number);
    // A tab the person handed over is left as they had it unless the script may control its site: going elsewhere ends what they saw there.
    if (!active->opened) plan.capability = shown->site.empty() ? std::string(FindVerb("tabs.close")->capability) : "page.act:" + shown->site;
  } else if (request.verb == "back" || request.verb == "forward" || request.verb == "reload") {
    if (!active) return refuse(NoTab());
    if (!look(active->live)) return refuse(unseen(active->live));
    plan.tab = TabIdOf(active->number);
    if (shown->site.empty() || !shown->attachable) return refuse(MakeError(ErrorCode::kUnsupported, "That tab does not show a web page a script may use."));
    plan.capability = "page.act:" + shown->site;
  } else if (IsActVerb(request.verb)) {
    if (!active) return refuse(NoTab());
    if (!look(active->live)) return refuse(unseen(active->live));
    plan.tab = TabIdOf(active->number);
    if (shown->site.empty() || !shown->attachable) return refuse(MakeError(ErrorCode::kUnsupported, "That tab does not show a web page a script may use."));
    if (!shown->loaded) return refuse(MakeError(ErrorCode::kNavigationFailed, "The tab is not loaded. `crescent open` it first."));
    if (std::optional<Error> error = take_ref()) return refuse(std::move(*error));
    plan.capability = "page.act:" + shown->site;
  } else if (IsReadVerb(request.verb)) {
    // Not in this version: said before anything is looked at or asked.
    if (request.verb == "get.html") return refuse(MakeError(ErrorCode::kUnsupported, "get html is not in this version of Crescent."));
    // A pause names no page.
    if (request.verb == "wait" && request.args.is_object() && request.args.Has("ms")) return plan;
    if (!active) return refuse(NoTab());
    if (!look(active->live)) return refuse(unseen(active->live));
    plan.tab = TabIdOf(active->number);
    if (shown->site.empty() || !shown->attachable) return refuse(MakeError(ErrorCode::kUnsupported, "That tab does not show a web page a script may use."));
    if (!shown->loaded && request.verb != "get.url" && request.verb != "get.title") {
      return refuse(MakeError(ErrorCode::kNavigationFailed, "The tab is not loaded. `crescent open` it first."));
    }
    if (std::optional<Error> error = take_ref()) return refuse(std::move(*error));
    plan.capability = "page.read:" + shown->site;
  } else if (request.verb == "tab.new") {
    if (std::optional<Error> error = new_tab()) return refuse(std::move(*error));
    if (const std::string* label = StringArg(request, "label"); label && session && session->Find(*label)) {
      return refuse(BadArgs("The session has a tab with that label already."));
    }
  } else if (request.verb == "tab.select" || request.verb == "tab.close") {
    const SessionTab* tab = active;
    if (word) {
      const Named named = SessionTabNamed(session, *word);
      if (named.error) return refuse(*named.error);
      tab = named.tab;
    }
    if (!tab) return refuse(NoTab());
    if (!look(tab->live)) return refuse(unseen(tab->live));
    plan.tab = TabIdOf(tab->number);
    if (request.verb == "tab.close") {
      if (InSplit(windows, tab->live)) return refuse(InSplitError());
      if (IsPin(windows, tab->live)) return refuse(PinnedError());
      if (std::optional<Error> error = CheckGroupsKept({tab->live}, windows)) return refuse(std::move(*error));
      plan.capability = std::string(CapabilityToCloseSessionTab(tab->opened));
    }
  } else if (request.verb == "tab.adopt") {
    const std::string asked = word ? *word : std::string();
    const bool front = asked.size() == 6 && std::ranges::equal(asked, std::string_view("active"), [](char a, char b) { return (a | 0x20) == b; });
    // Whatever the target, held or not: while a private or Guest window is on screen, in any Profile, nothing is adopted. Before the target is looked for, so it says
    // nothing of a tab a script has no business knowing.
    if (facts.private_window_open) return refuse(PrivateWindowError());
    if (windows.empty()) return refuse(NoWindow());
    const NamedTabs named = FindTabs({asked}, windows);
    if (named.error) return refuse(*named.error);
    const std::optional<Seen> seen = Adopted(windows, named.tabs.front().id, front, session);
    if (!seen) return refuse(MakeError(ErrorCode::kTabGone, "That tab is gone."));
    const std::string live = seen->tab->live;
    // Looked at before who holds it: a call that was asked about another tab is told of that first (CheckAsked).
    if (!look(live)) return refuse(MakeError(ErrorCode::kTabGone, "That tab is gone."));
    if (const PageSession* holder = sessions.HolderOf(live)) {
      if (holder != session) return refuse(MakeError(ErrorCode::kTabLocked, "Another script session uses that tab."));
      // The session has it: nothing is asked.
      plan.tab = TabIdOf(session->ByLive(live)->number);
      return plan;
    }
    if (!session && sessions.CountOf(profile_dir) >= kMaxSessionsPerProfile) return refuse(Full());
    if (!shown->attachable || shown->site.empty()) {
      return refuse(MakeError(ErrorCode::kNeverAllowed,
                              "Only a web page can be handed to a script: not the browser's own pages, an extension's, a file or Crescent's account pages."));
    }
    plan.capability = std::string(kAdoptCapability) + ":" + live;
  }
  return plan;
}

}  // namespace

PagePlan PlanPageVerb(const Request& request,
                      const std::string& profile_dir,
                      const BrowsingFacts& facts,
                      const PageSessions& sessions,
                      PageHost& pages) {
  PagePlan plan = PlanIn(request, profile_dir, facts, sessions, pages);
  // Nothing in it is the person's, so one grant covers all of it, and none of theirs does.
  if (IsIsolatedPlace(profile_dir)) plan.capability = std::string(kIsolatedCapability);
  return plan;
}

PageResult RunPageVerb(const Request& request,
                       const PagePlan& plan,
                       const std::string& profile_dir,
                       const BrowsingFacts& facts,
                       PageSessions& sessions,
                       ActionHost& host,
                       PageHost& pages,
                       const PageReads& reads,
                       int64_t now_ms,
                       ActionLog* log) {
  PageResult result;
  const std::vector<const WindowTabs*> windows = ScriptWindows(facts, profile_dir);
  PageSession* session = sessions.Find(profile_dir, request.session);
  if (session) session->used_ms = now_ms;
  log->tab = plan.tab;
  log->page_address = plan.address;
  // The key of a session this call starts: it goes in this one reply.
  std::string key;
  const auto start = [&]() {
    if (session) return true;
    key = pages.NewSessionKey();
    session = sessions.Start(profile_dir, request.session, key, now_ms);
    return session != nullptr;
  };
  const auto done = [&](Json data) {
    if (!key.empty()) data.Set("sessionKey", key);
    if (!key.empty() && IsIsolatedPlace(profile_dir)) data.Set("isolated", true);
    result.reply = Done(request, std::move(data));
    return std::move(result);
  };
  const auto refuse = [&](Error error) {
    result.reply = Refused(request, std::move(error));
    return std::move(result);
  };
  // A new tab of the session, at `url`; null error when it is there.
  const auto open = [&](const std::string& url, const std::string& label, uint64_t* number) -> std::optional<Error> {
    const bool focus = Flag(request, "focus");
    if (!session && sessions.CountOf(profile_dir) >= kMaxSessionsPerProfile) return Full();
    const OpenedTab opened = host.OpenTab(profile_dir, plan.window, std::string(), url, /*background=*/!focus);
    if (opened.result == OpenResult::kNoWindow) return NoWindow();
    if (opened.result == OpenResult::kBusy) return SplitPickerBusy(FindVerb(request.verb)->words);
    if (opened.result != OpenResult::kOpened) return MakeError(ErrorCode::kNavigationFailed, "The browser would not start loading that address.");
    if (!start()) return Full();
    *number = sessions.Add(*session, opened.live, opened.id, label, /*opened=*/true);
    sessions.Activate(*session, opened.live);
    log->tab = TabIdOf(*number);
    log->page_address = url;
    if (focus) pages.ShowTab(opened.live);
    result.navigate = PageNavigation{PageNavigation::Kind::kWait, opened.live, std::string(), profile_dir};
    return std::nullopt;
  };

  if (request.verb == "open") {
    const std::string url = *StringArg(request, "url");
    if (plan.target.live.empty()) {
      uint64_t number = 0;
      if (std::optional<Error> error = open(url, std::string(), &number)) return refuse(std::move(*error));
      Json data = Json::MakeObject();
      data.Set("tab", TabIdOf(number));
      return done(std::move(data));
    }
    log->page_address = url;
    if (Flag(request, "focus")) pages.ShowTab(plan.target.live);
    result.navigate = PageNavigation{PageNavigation::Kind::kLoad, plan.target.live, url, profile_dir};
    Json data = Json::MakeObject();
    data.Set("tab", plan.tab);
    return done(std::move(data));
  }
  if (request.verb == "back" || request.verb == "forward" || request.verb == "reload") {
    const PageNavigation::Kind kind = request.verb == "back"      ? PageNavigation::Kind::kBack
                                      : request.verb == "forward" ? PageNavigation::Kind::kForward
                                                                  : PageNavigation::Kind::kReload;
    result.navigate = PageNavigation{kind, plan.target.live, std::string(), profile_dir};
    Json data = Json::MakeObject();
    data.Set("tab", plan.tab);
    return done(std::move(data));
  }
  if (IsReadVerb(request.verb) || IsActVerb(request.verb)) {
    ReadJob job;
    job.verb = request.verb;
    job.profile_dir = profile_dir;
    job.live = plan.target.live;
    job.session = session ? session->serial : 0;
    if (!IsIsolatedPlace(profile_dir)) job.site = plan.target.site;
    const SessionTab* tab = job.live.empty() ? nullptr : sessions.TabOf(job.live);
    // A ref was found in the document the call was planned in, and the person may have been asked since.
    job.document = plan.ref ? plan.document : (tab ? tab->document : 0);
    job.interactive = Flag(request, "interactive");
    if (const std::string* word = StringArg(request, "selector")) {
      if (std::optional<Selector> parsed = ParseSelector(*word)) job.selector = std::move(*parsed);
    }
    job.ref = plan.ref;
    if (const std::string* name = StringArg(request, "name")) job.name = *name;
    if (const std::string* text = StringArg(request, "text")) job.text = *text;
    if (const std::string* url = StringArg(request, "url")) job.url = *url;
    if (const std::string* load = StringArg(request, "load")) job.load = *load;
    if (const std::string* script = StringArg(request, "script")) job.script = *script;
    job.full = Flag(request, "full");
    if (request.args.is_object()) {
      if (const Json* ms = request.args.Get("ms"); ms && ms->is_int()) job.ms = ms->as_int();
      if (const Json* timeout = request.args.Get("timeout"); timeout && timeout->is_int()) job.timeout_ms = timeout->as_int();
    }
    Json data = Json::MakeObject();
    if (IsActVerb(request.verb)) {
      // `fill` and `type` call their text "text", `select` and `find` "value".
      if (const std::string* value = StringArg(request, request.verb == "fill" || request.verb == "type" ? "text" : "value")) job.value = *value;
      if (const std::string* pressed = StringArg(request, "key")) job.key = *pressed;
      if (const std::string* direction = StringArg(request, "direction")) job.direction = *direction;
      if (const std::string* query = StringArg(request, "query")) job.query = *query;
      if (const std::string* action = StringArg(request, "action")) job.action = *action;
      job.exact = Flag(request, "exact");
      job.px = kScrollDefaultPx;
      if (const Json* px = request.args.is_object() ? request.args.Get("px") : nullptr; px && px->is_int()) job.px = px->as_int();
      data.Set("tab", plan.tab);
    }
    result.read = std::move(job);
    return done(std::move(data));
  }
  if (request.verb == "close") {
    Json data = Json::MakeObject();
    // A throwaway session goes whole, with its context: nothing in it is kept, and no page of it is asked.
    if (session && session->isolated()) {
      const int64_t tabs = static_cast<int64_t>(session->tabs.size());
      result.ended.push_back(sessions.End(profile_dir, request.session));
      sessions.Forget(OwnerOf(profile_dir), request.session);
      data.Set("closed", true);
      data.Set("tabsClosed", tabs);
      return done(std::move(data));
    }
    sessions.Forget(profile_dir, request.session);
    bool closes_tabs = false;
    if (session && Flag(request, "tabs")) {
      std::vector<const SessionTab*> opened;    // to close
      std::vector<std::pair<const SessionTab*, const char*>> left_open;  // a script never closes a tab of a split view, or a pin: these stay open, and the session lets them go
      std::vector<std::string> lives;
      for (const SessionTab& tab : session->tabs) {
        const bool seen = Where(windows, tab.live).has_value();
        // A pane or a pin is named whoever opened it: a tab handed over is let go of anyway, and the reply says why it was left.
        if (seen && InSplit(windows, tab.live)) {
          left_open.emplace_back(&tab, "split_view");
          continue;
        }
        if (seen && IsPin(windows, tab.live)) {
          left_open.emplace_back(&tab, "pinned");
          continue;
        }
        if (!tab.opened) continue;
        if (seen) {
          opened.push_back(&tab);
          lives.push_back(tab.live);
        } else if (pages.TabAway(profile_dir, tab.live)) {
          return refuse(MakeError(ErrorCode::kTabLocked, "A tab of the session is being moved between windows. Nothing was closed: try again."));
        }
      }
      // Before anything is closed: a tab group goes with its last tab.
      if (std::optional<Error> error = CheckGroupsKept(lives, windows)) return refuse(std::move(*error));
      for (const SessionTab* tab : opened) {
        const std::optional<Seen> seen = Where(windows, tab->live);
        const CloseOutcome outcome = pages.ClosePageTab(tab->live);
        // Looked at again as the close ran, it is a pane, a pin or a page that would ask: it is left as the ones that were, and the session lets it go.
        if (outcome == CloseOutcome::kInSplit || outcome == CloseOutcome::kPinned || outcome == CloseOutcome::kWouldAsk) {
          log->left.push_back({tab->live, TabIdOf(tab->number), outcome == CloseOutcome::kPinned ? "pinned" : outcome == CloseOutcome::kWouldAsk ? "would_ask" : "split_view"});
          continue;
        }
        log->closes.push_back({tab->identity, seen->window->id, tab->live, TabIdOf(tab->number), outcome});
      }
      for (const auto& [tab, reason] : left_open) log->left.push_back({tab->live, TabIdOf(tab->number), reason});
      closes_tabs = !log->closes.empty() || !log->left.empty();
    }
    if (closes_tabs) {
      // What was handed over is let go of at once; what the session opened goes as its close does, and the session with the last.
      session->ending = true;
      std::vector<std::string> handed_over;
      for (const SessionTab& tab : session->tabs) {
        if (!tab.opened) handed_over.push_back(tab.live);
      }
      // Released, not removed: the session that has none left ends with the last of them, whichever of these it was.
      for (const std::string& live : handed_over) {
        if (std::string holder = sessions.Release(live, LetGo::kStayed); !holder.empty()) result.ended.push_back(std::move(holder));
      }
      for (std::string& holder : NoteCloses(sessions, *log)) result.ended.push_back(std::move(holder));
      result.reply = Done(request, std::move(data));
      FillCloses(request, log->closes, sessions, profile_dir, result.reply, log->left);
      return result;
    }
    if (session) result.ended.push_back(sessions.End(profile_dir, request.session));
    data.Set("closed", session != nullptr);
    data.Set("tabsClosed", int64_t{0});
    return done(std::move(data));
  }
  if (request.verb == "tab.list") {
    Json items = Json::MakeArray();
    if (session) {
      for (const SessionTab& tab : session->tabs) {
        Json item = Json::MakeObject();
        item.Set("tab", TabIdOf(tab.number));
        if (!tab.label.empty()) item.Set("label", tab.label);
        item.Set("active", tab.live == session->active);
        item.Set("opened", tab.opened);
        if (Where(windows, tab.live)) Describe(item, pages.PageTab(profile_dir, tab.live), reads);
        items.Push(std::move(item));
      }
    }
    Json data = Json::MakeObject();
    data.Set("tabs", std::move(items));
    return done(std::move(data));
  }
  if (request.verb == "tab.new") {
    const std::string* url = StringArg(request, "url");
    const std::string* label = StringArg(request, "label");
    uint64_t number = 0;
    if (std::optional<Error> error = open(url ? *url : std::string(kBlankPage), label ? *label : std::string(), &number)) return refuse(std::move(*error));
    if (!url) result.navigate.reset();
    Json data = Json::MakeObject();
    data.Set("tab", TabIdOf(number));
    if (label) data.Set("label", *label);
    data.Set("total", static_cast<int64_t>(session->tabs.size()));
    return done(std::move(data));
  }
  if (request.verb == "tab.select") {
    if (!session || !sessions.Activate(*session, plan.target.live)) return refuse(NoTab());
    Json data = Json::MakeObject();
    data.Set("tab", plan.tab);
    Describe(data, pages.PageTab(profile_dir, plan.target.live), reads);
    return done(std::move(data));
  }
  if (request.verb == "tab.close") {
    if (!session) return refuse(NoTab());
    const SessionTab* held = session->ByLive(plan.target.live);
    if (!held) return refuse(NoTab());
    const std::string identity = held->identity;
    const CloseOutcome outcome = pages.ClosePageTab(plan.target.live);
    log->closes.push_back({identity, plan.window, plan.target.live, plan.tab, outcome});
    result.ended = NoteCloses(sessions, *log);
    result.reply = Done(request, Json::MakeObject());
    FillCloses(request, log->closes, sessions, profile_dir, result.reply);
    return result;
  }
  if (request.verb == "tab.adopt") {
    if (!start()) return refuse(Full());
    const SessionTab* held = session->ByLive(plan.target.live);
    const uint64_t number = held ? held->number : sessions.Add(*session, plan.target.live, plan.identity, std::string(), /*opened=*/false);
    if (number == 0) return refuse(MakeError(ErrorCode::kTabLocked, "Another script session uses that tab."));
    sessions.Activate(*session, plan.target.live);
    log->tab = TabIdOf(number);
    Json data = Json::MakeObject();
    data.Set("tab", TabIdOf(number));
    Describe(data, pages.PageTab(profile_dir, plan.target.live), reads);
    return done(std::move(data));
  }
  return refuse(MakeError(ErrorCode::kUnknownVerb, "No such page verb."));
}

Reply FinishNavigation(Reply reply, const NavigationResult& result, const PageReads& reads, ActionLog* log) {
  if (result.page) log->page_address = result.page->url;
  if (!reply.ok) return reply;
  // The secret of a session this call started is not lost with a page that did not load.
  const Json* given = reply.data.Get("sessionKey");
  const std::string key = given && given->is_string() ? given->as_string() : std::string();
  const auto failed = [&](ErrorCode code, std::string message) {
    Reply refused;
    refused.id = reply.id;
    refused.error = MakeError(code, std::move(message));
    refused.error.session_key = key;
    return refused;
  };
  switch (result.outcome) {
    case NavigationOutcome::kLoaded:
    case NavigationOutcome::kStillLoading:
      reply.data.Set("loaded", result.outcome == NavigationOutcome::kLoaded);
      Describe(reply.data, result.page, reads);
      return reply;
    case NavigationOutcome::kFailed:
      return failed(ErrorCode::kNavigationFailed, "The page did not load" + (result.error.empty() ? std::string(".") : ": " + result.error + "."));
    case NavigationOutcome::kReplaced:
      return failed(ErrorCode::kNavigationFailed, "The navigation ended before a page loaded: another took its place, or it was stopped.");
    case NavigationOutcome::kNoHistory:
      return failed(ErrorCode::kNavigationFailed, "There is no page to go to in that direction.");
    case NavigationOutcome::kStopped:
      return failed(ErrorCode::kTabGone, "You pressed Stop: the script no longer has the tab.");
    case NavigationOutcome::kGone:
      return failed(ErrorCode::kTabGone, "The tab was closed while the page loaded.");
    case NavigationOutcome::kAsked:
      return failed(ErrorCode::kNavigationFailed, "Crescent asks you before it sends the page's form again. The script does not wait for your answer.");
    case NavigationOutcome::kReleased:
      return failed(ErrorCode::kTabGone, "The session no longer has the tab.");
  }
  return reply;
}

std::vector<std::string> SweepSessions(PageSessions& sessions, const std::string& profile_dir, const BrowsingFacts& facts, PageHost& pages, int64_t now_ms) {
  std::vector<std::string> ended = sessions.Expire(now_ms);
  std::map<std::string, std::string> present;
  for (const WindowTabs* window : ScriptWindows(facts, profile_dir)) {
    for (const TabFacts& tab : window->tabs) present.emplace(tab.live, tab.id);
  }
  // A tab the person is dragging is in no window until they let it go.
  for (const HeldTab& held : sessions.Controlled()) {
    if (held.profile_dir != profile_dir || present.contains(held.live) || !pages.TabAway(profile_dir, held.live)) continue;
    present.emplace(held.live, sessions.HolderOf(held.live)->ByLive(held.live)->identity);
  }
  if (PageSession* const session = sessions.InPlace(profile_dir)) {
    // In the order their windows have them. One a session holds already is not added again.
    for (const WindowTabs* window : ScriptWindows(facts, profile_dir)) {
      for (const TabFacts& tab : window->tabs) sessions.Add(*session, tab.live, tab.id, std::string(), /*opened=*/true);
    }
  }
  for (std::string& holder : sessions.Prune(profile_dir, present)) ended.push_back(std::move(holder));
  return ended;
}

std::vector<std::string> NoteCloses(PageSessions& sessions, ActionLog& log) {
  std::vector<std::string> ended;
  const auto release = [&](const std::string& live, bool stayed) {
    const LetGo why = stayed ? LetGo::kStayed : LetGo::kClosed;
    if (std::string holder = sessions.Release(live, why); !holder.empty()) ended.push_back(std::move(holder));
  };
  for (const CloseCall& close : log.closes) {
    switch (close.outcome) {
      case CloseOutcome::kClosed:
      case CloseOutcome::kGone:
        release(close.live, /*stayed=*/false);
        break;
      case CloseOutcome::kInSplit:
      case CloseOutcome::kPinned:
      case CloseOutcome::kWouldAsk:
        // Looked at again as the close ran, and nothing was done to it: the session keeps it, as it did before.
        break;
    }
  }
  // A tab of a split view or a pin was not closed, and the session lets it go.
  for (const LeftOpen& left : log.left) release(left.live, /*stayed=*/true);
  return ended;
}

void FillCloses(const Request& request, const std::vector<CloseCall>& closes, const PageSessions& sessions, const std::string& profile_dir, Reply& reply,
                const std::vector<LeftOpen>& left) {
  if (!reply.ok) return;
  if (request.verb == "tabs.close" || request.verb == "tabs.archive") {
    Json data = Json::MakeObject();
    data.Set("profile", profile_dir);
    data.Set("tabs", ClosedTabs(closes, request.verb == "tabs.archive"));
    reply.data = std::move(data);
    return;
  }
  Json data = Json::MakeObject();
  if (request.verb == "tab.close") {
    if (closes.empty()) return;
    const CloseCall& close = closes.front();
    if (close.outcome == CloseOutcome::kInSplit || close.outcome == CloseOutcome::kPinned || close.outcome == CloseOutcome::kWouldAsk) {
      // Looked at again as the close ran, it is a pane, a pin or a page that would ask: nothing was closed, and the session still holds it.
      reply.ok = false;
      reply.data = Json();
      reply.error = close.outcome == CloseOutcome::kPinned ? PinnedError() : close.outcome == CloseOutcome::kWouldAsk ? WouldAskError() : InSplitError();
      return;
    }
    if (close.outcome == CloseOutcome::kGone) {
      reply.ok = false;
      reply.data = Json();
      reply.error = MakeError(ErrorCode::kTabGone, close.tab + " was closed before this close was done.");
      return;
    }
    data.Set("closed", close.tab);
    const PageSession* session = sessions.Find(profile_dir, request.session);
    data.Set("total", static_cast<int64_t>(session ? session->tabs.size() : 0));
    reply.data = std::move(data);
    return;
  }
  int64_t closed = 0;
  for (const CloseCall& close : closes) {
    switch (close.outcome) {
      case CloseOutcome::kClosed: ++closed; break;
      case CloseOutcome::kGone:
      case CloseOutcome::kInSplit:
      case CloseOutcome::kPinned:
      case CloseOutcome::kWouldAsk: break;
    }
  }
  data.Set("closed", true);
  data.Set("tabsClosed", closed);
  if (!left.empty()) {
    // Not closed, and the session no longer holds them: each says why.
    Json tabs = Json::MakeArray();
    for (const LeftOpen& one : left) {
      Json item = Json::MakeObject();
      item.Set("tab", one.tab);
      item.Set("reason", one.reason);
      tabs.Push(std::move(item));
    }
    data.Set("tabsLeft", std::move(tabs));
  }
  reply.data = std::move(data);
}

std::optional<Error> UseSessionTabs(Request& request, const std::string& profile_dir, const PageSessions& sessions, bool* opened,
                                    std::vector<SessionWord>* taken) {
  *opened = false;
  taken->clear();
  const bool pin = request.verb == "pin";
  const bool many = request.verb == "tabs.close" || request.verb == "tabs.archive" || request.verb == "tabs.mute" || request.verb == "tabs.move";
  if (request.verb == "pins.move") {
    // A pin is one thing in every window: a session's tab is one copy of it.
    const std::string* id = StringArg(request, "id");
    if (id && ParseTabNumber(*id)) return BadArgs("pins move takes a pin's id (crescent pins list), not a session's " + *id + ". Nothing was done.");
    return std::nullopt;
  }
  if (!pin && !many) return std::nullopt;
  const PageSession* session = sessions.Find(profile_dir, request.session);
  const auto take = [&](const std::string& word, const SessionTab& tab) { taken->push_back({word, session->serial, tab.live}); };
  if (pin) {
    const std::string* word = StringArg(request, "tab");
    if (!word) {
      const SessionTab* tab = session ? session->Active() : nullptr;
      if (!tab) return BadArgs("pin needs the tab: its id, `active`, or a script session with a tab.");
      *opened = tab->opened;
      take(TabIdOf(tab->number), *tab);
      request.args.Set("tab", TabIdOf(tab->number));
    } else if (ParseTabNumber(*word)) {
      const Named named = SessionTabNamed(session, *word);
      if (named.error) return named.error;
      *opened = named.tab->opened;
      take(*word, *named.tab);
    }
    return std::nullopt;
  }
  const Json* ids = request.args.Get("ids");
  if (!ids || !ids->is_array()) return std::nullopt;
  for (const Json& id : ids->items()) {
    if (!id.is_string() || !ParseTabNumber(id.as_string())) continue;
    const Named named = SessionTabNamed(session, id.as_string());
    if (named.error) return named.error;
    take(id.as_string(), *named.tab);
  }
  return std::nullopt;
}

std::optional<Error> CheckSessionTabs(const std::vector<SessionWord>& taken, const std::string& profile_dir, const std::string& name,
                                      const PageSessions& sessions) {
  const PageSession* session = sessions.Find(profile_dir, name);
  for (const SessionWord& word : taken) {
    if (!session || session->serial != word.session) return MakeError(ErrorCode::kTabGone, "The session this was asked for has ended. Nothing was done.");
    // A number is one tab for as long as its session lives.
    if (!session->Find(word.word)) return MakeError(ErrorCode::kTabGone, word.word + " is no longer the session's tab. Nothing was done.");
  }
  return std::nullopt;
}

std::map<std::string, std::string> HeldWords(const std::vector<SessionWord>& taken) {
  std::map<std::string, std::string> held;
  for (const SessionWord& word : taken) held.emplace(FoldAscii(word.word), word.live);
  return held;
}

}  // namespace crescent::control
