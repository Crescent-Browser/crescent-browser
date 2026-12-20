// Copyright 2026 Crescent Authors. MIT License.
// What the tab and Space actions do (docs/plans/v0.2/cli-and-agents.md, sections 3.2 and 3.3): `tabs open`, `close`, `archive` and `mute`, `spaces new` and
// `switch`. The rules are here: which tab an id names, what is refused, what is done to each copy of a pin, and what the reply says. The browser does what it is
// told through ActionHost. No Chromium: chromium/crescent/control_*.cc calls these, and ctest (crescent_control) tests them.
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/listing.h"
#include "native/core/control/protocol.h"
#include "native/core/control/server.h"

namespace crescent::control {

// The fewest characters of an id that name a tab, when they are not the whole of it.
inline constexpr size_t kMinIdPrefix = 8;

// ---- What the browser does ----

enum class OpenResult {
  kOpened,
  kNoWindow,   // the window went, or the Profile takes no new one
  kNotLoaded,  // the browser would not start loading the address: no tab is left
};
struct OpenedTab {
  OpenResult result = OpenResult::kNoWindow;
  std::string id;  // kOpened, as are the two below
  std::string window;
  std::string url;  // as the browser holds it, without a user name or password
};

// What became of one copy of a tab that was closed.
enum class CloseOutcome {
  kClosed,      // gone, to the Archive
  kUnloaded,    // a pin: it stays, without its page
  kKeptLoaded,  // a pin the person keeps loaded: it was only left
  kWaiting,     // the page, or one of its split view, is asked before it is left
  kGone,        // there was no such tab any more
};

enum class SpaceResult { kMade, kBadName, kLimit, kNotWritable };
struct SpaceMade {
  SpaceResult result = SpaceResult::kNotWritable;
  std::string id;  // kMade
};

// The windows, ids and Spaces each call names were chosen here, among the Profile's normal windows: a private window and another Profile are never named.
class ActionHost {
 public:
  virtual ~ActionHost() = default;
  // A new Today tab at `url` (http or https) in the window numbered `window`; an empty `window` makes a window of the Profile. An empty `space` is the window's
  // own. With `background`, the tab is not selected and a new window is not brought forward.
  virtual OpenedTab OpenTab(const std::string& profile_dir,
                            const std::string& window,
                            const std::string& space,
                            const std::string& url,
                            bool background) = 0;
  // What Cmd+W does to the tab `id` of `window`.
  virtual CloseOutcome CloseTab(const std::string& window, const std::string& id) = 0;
  // False when there was no such tab any more.
  virtual bool MuteTab(const std::string& window, const std::string& id, bool muted) = 0;
  // A new Space, shown by every window of the Profile. The window keeps the Space it shows.
  virtual SpaceMade CreateSpace(const std::string& profile_dir, const std::string& name) = 0;
  // False when that window cannot show that Space now.
  virtual bool SwitchSpace(const std::string& window, const std::string& space) = 0;
};

// ---- Before anything is asked of the person ----

// Whether `url` is an address a script may open: http or https, written in full, with a host, and with no space or control character.
bool IsOpenableAddress(std::string_view url);
// The refusal of an address `tabs open` does not take.
Error BadAddress();
// What is wrong with the arguments of an action beyond their types (bad_args); nothing for any other verb.
std::optional<Error> CheckActionArgs(const Request& request);
// The window a request acts in, chosen before any grant: `commands run`, `spaces switch`, and `tabs open` unless it asks for a new window. Nothing for any other.
std::optional<WindowChoice> ChooseRequestWindow(const Request& request,
                                                const std::string& profile_dir,
                                                std::span<const WindowFacts> by_activation);

// ---- Ids ----

struct TabCopy {
  std::string window;
  bool pinned = false;
  bool favorite = false;
  bool split = false;
  std::string group;  // its tab group; empty outside one
  size_t group_tabs = 0;
};
// One tab a request names: a pin has a copy in each window that holds it.
struct NamedTab {
  std::string id;               // the whole identity
  std::vector<TabCopy> copies;  // the most recently used window first
};
struct NamedTabs {
  std::vector<NamedTab> tabs;  // each once, in the order the request first names them
  std::optional<Error> error;  // of the first id that names no single tab; then there are no tabs
};
// Each of `wanted` is a tab's identity, a beginning of it of kMinIdPrefix characters or more that names one tab, or "active": the active tab of the first of
// `windows`. Letters are compared without case.
NamedTabs FindTabs(const std::vector<std::string>& wanted, const std::vector<const WindowTabs*>& windows);
// Why `tabs close` and `tabs archive` refuse these: together they are every tab of a tab group. Closing them would delete the group, which ⌘W asks the person
// about and this way of closing does not.
std::optional<Error> CheckGroupsKept(const std::vector<NamedTab>& tabs);
// Why `tabs archive` refuses these, for the first that is a pin, a Favorite or a pane of a split view (the rule of CanBulkArchiveTab, bulk_tabs.h).
std::optional<Error> CheckArchivable(const std::vector<NamedTab>& tabs);
// Whether `text` has the form of a tab's id or of its beginning, or is "active". Only such words of a caller's reach the script log.
bool IsIdShaped(std::string_view text);

// ---- Doing it ----

// What the script log records beside the request: the whole ids of what was acted on, and the tab that was opened.
struct ActionLog {
  std::vector<std::string> ids;
  std::string tab;
};

bool IsAction(std::string_view verb);
// Does an action and answers it. `window` is the one ChooseRequestWindow chose, or empty. `context` is that of the lists: its Profile, whether the caller holds
// tabs.read (only then does a reply hold an address) and how names are folded. `facts` are read as the action starts.
Reply RunAction(const Request& request,
                const ListContext& context,
                const std::string& window,
                const BrowsingFacts& facts,
                ActionHost& host,
                ActionLog* log);

}  // namespace crescent::control
