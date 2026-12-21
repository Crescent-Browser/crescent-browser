// Copyright 2026 Crescent Authors. MIT License.
// What the actions do (docs/plans/v0.2/cli-and-agents.md, sections 3.2 and 3.3): `tabs open`, `close`, `archive`, `mute` and `move`, `spaces new` and `switch`,
// `pins add` and `move`, `pin`, `folders new` and `move`. The rules are here: which tab or folder a word names, what is refused, what is done to each copy of a
// pin, and what the reply says. The browser does what it is told through ActionHost. No Chromium: chromium/crescent/control_*.cc calls these, and ctest (crescent_control) tests them.
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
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
// The sidebar's limit on folders inside one another: a folder has at most this many above it (kMaxSidebarFolderDepth, folder_registry.h).
inline constexpr int kMaxFolderDepth = 32;

// ---- What the browser does ----

enum class OpenResult {
  kOpened,
  kNoWindow,   // the window went, or the Profile takes no new one
  kNotLoaded,  // the browser would not start loading the address: no tab is left
  kBusy,       // a blank split picker shows in a window: opening a tab or a window would discard its pane
};
struct OpenedTab {
  OpenResult result = OpenResult::kNoWindow;
  std::string id;  // kOpened, as are the two below
  std::string window;
  std::string url;  // as the browser holds it, without a user name or password
  std::string live{};  // TabFacts::live of the new tab
};

// What became of one copy of a tab that was closed.
enum class CloseOutcome {
  kClosed,      // gone, to the Archive
  kGone,        // there was no such tab any more
  kInSplit,     // it is a pane of a split view: a script never closes one, so nothing was done and the tab stays as it was
  kPinned,      // it is a pin, open or waiting unloaded: a script never closes one, so nothing was done
  kWouldAsk,    // its page asks before it is left (or has something to run first): a script does not wait for that, so nothing was done
};

// A tab of a window, as the browser is asked for it: by its archive id, and exactly the live tab of that id.
struct TabRef {
  std::string id;
  std::string live;  // TabFacts::live; empty: whichever tab of the window has the id
};

enum class SpaceResult { kMade, kBadName, kLimit, kNotWritable };
struct SpaceMade {
  SpaceResult result = SpaceResult::kNotWritable;
  std::string id;  // kMade
};

struct NewPin {
  std::string url;     // http or https, as IsOpenableAddress takes it
  std::string space;
  std::string folder;  // empty at the top of the Space, and always for a Favorite
  std::string name;    // empty: the page's own title
  bool favorite = false;
};
enum class PinResult { kMade, kNoWindow, kBadName, kNotWritable };
struct PinMade {
  PinResult result = PinResult::kNotWritable;
  std::string id;   // kMade, as is the next
  std::string url;  // as the pin keeps it, without a user name or password
};

enum class FolderResult { kMade, kBadName, kLimit, kNotWritable };
struct FolderMade {
  FolderResult result = FolderResult::kNotWritable;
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
  // What Cmd+W does to the tab of `window`. A script never closes a tab of a split view (CheckNotInSplit), so this is not asked of one.
  virtual CloseOutcome CloseTab(const std::string& window, const TabRef& tab) = 0;
  // False when there was no such tab any more.
  virtual bool MuteTab(const std::string& window, const TabRef& tab, bool muted) = 0;
  // A new Space, shown by every window of the Profile. The window keeps the Space it shows.
  virtual SpaceMade CreateSpace(const std::string& profile_dir, const std::string& name) = 0;
  // False when that window cannot show that Space now.
  virtual bool SwitchSpace(const std::string& window, const std::string& space) = 0;
  // Puts the tabs `tabs` of `window`, given in the order its strip holds them, in the Space `space`, as one move. A pin stays a pin and goes into `folder` (empty:
  // the top of the Space). A Today tab is pinned there too with `pin`, else it stays in Today (`folder` is then empty). None is a Favorite, a pane of a split
  // view, in a tab group or a Live Folder's item, and none is there already. Every window of the Profile shows it. Returns the ids now there.
  virtual std::vector<std::string> MoveTabs(const std::string& window,
                                            const std::vector<TabRef>& tabs,
                                            const std::string& space,
                                            const std::string& folder,
                                            bool pin) = 0;
  // A new pin that is not loaded, in every window of the Profile.
  virtual PinMade AddPin(const std::string& profile_dir, const NewPin& pin) = 0;
  // A new folder in the Space `space`, inside `parent` (empty: the top of the Space).
  virtual FolderMade CreateFolder(const std::string& profile_dir, const std::string& space, const std::string& parent, const std::string& name) = 0;
  // Puts `folder` inside `parent` (empty: the top of its Space). False when the browser would not.
  virtual bool MoveFolder(const std::string& profile_dir, const std::string& folder, const std::string& parent) = 0;
};

// ---- Before anything is asked of the person ----

// Whether `url` is an address a script may open: http or https, written in full, with a host, and with no space or control character.
bool IsOpenableAddress(std::string_view url);
// The refusal of an address a verb does not take. `words` is the verb as typed: "tabs open" or "pins add".
Error BadAddress(std::string_view words);
// The longest address a pin keeps across a restart, in bytes of the address as the browser writes it out. The session writer gives one saved tab field 65535 -
// 1024 bytes, its key counted in, and writes an empty string for more (components/sessions/core/base_session_service_commands.cc,
// CreateAddExtraDataCommand: the largest SessionCommand::size_type less 1024, and WriteStringToPickle takes less than that). A pin's saved address is under the
// key "crescent.saved_url.v1", 21 bytes.
inline constexpr size_t kMaxPinAddressBytes = 65535 - 1024 - 21 - 1;
// The refusal of `pins add` for a longer one.
Error LongPinAddress();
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
  std::string split;  // its split view; empty outside one
  std::string group;  // its tab group; empty outside one
  size_t group_tabs = 0;
  std::string space;   // empty for a Favorite
  std::string folder;  // empty outside a folder
  bool live_row = false;
  size_t window_at = 0;  // the window's place among those searched
  size_t tab_at = 0;     // the tab's place in that window's strip
  std::string live{};    // TabFacts::live; empty for a pin that no window holds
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
// `windows`. Letters are compared without case. A word that `held` has, keyed by the word without case, is exactly the live tab it gives (a page session's "t2"):
// that one copy, however many the tab has.
NamedTabs FindTabs(const std::vector<std::string>& wanted, const std::vector<const WindowTabs*>& windows, const std::map<std::string, std::string>& held = {});
// Why `tabs close` and `tabs archive` refuse these: together they are every tab of a tab group. Closing them would delete the group, which ⌘W asks the person
// about and this way of closing does not.
std::optional<Error> CheckGroupsKept(const std::vector<NamedTab>& tabs);
// A script never closes a tab that is in a split view: `tab_in_split`.
Error InSplitError();
// Nor a pin that a session holds: `tab_pinned`.
Error PinnedError();
// Nor one whose page asks before it is left, which a script does not wait for: `tab_would_ask`.
Error WouldAskError();
// Why `tabs close` and `tabs archive` refuse these: one is a pane of a split view, whichever window holds the copy.
std::optional<Error> CheckNotInSplit(const std::vector<NamedTab>& tabs);
// `tabs close` of a pin by the word a session gives it (`held`, as FindTabs has it): `tab_pinned`. A pin named by its id is closed as before.
std::optional<Error> CheckHeldNotPinned(const std::vector<NamedTab>& tabs, const std::map<std::string, std::string>& held);
// CheckGroupsKept for exactly the live tabs `lives` of `windows`.
std::optional<Error> CheckGroupsKept(const std::vector<std::string>& lives, const std::vector<const WindowTabs*>& windows);
// Why `tabs archive` refuses these, for the first that is a pin, a Favorite or a pane of a split view (the rule of CanBulkArchiveTab, bulk_tabs.h).
std::optional<Error> CheckArchivable(const std::vector<NamedTab>& tabs);
// Why the moves (`tabs move`, `pins move`, `pin`) refuse these, for the first the sidebar's Move To panel would not move: a Favorite, a pane of a split view, a
// tab of a tab group or an item of a Live Folder.
std::optional<Error> CheckMovable(const std::vector<NamedTab>& tabs);
// Whether `text` has the form of a tab's id or of its beginning, or is "active". Only such words of a caller's reach the script log.
bool IsIdShaped(std::string_view text);

// ---- Doing it ----

// What the script log records beside the request: the whole ids of what was acted on, the tab that was opened (an id, or a page session's "t2") and, for a page
// session, the address its tab shows or was sent to, of which the log keeps the site.
// One close the browser was asked for, and what has come of it.
struct CloseCall {
  std::string id;      // the tab's archive id
  std::string window;
  std::string live;
  std::string tab;     // a page session's "t2", for a page verb
  CloseOutcome outcome = CloseOutcome::kGone;
};
// A tab of a session that `close --tabs` left open because it is in a split view, is a pin, or has a page that asks before it is left.
struct LeftOpen {
  std::string live;
  std::string tab;     // a page session's "t2"
  std::string reason;  // "split_view", "pinned" or "would_ask"
};
struct ActionLog {
  std::vector<std::string> ids;
  std::string tab;
  std::string page_address;
  std::vector<CloseCall> closes;  // for what comes after
  std::vector<LeftOpen> left;     // `close --tabs`: tabs in a split view, pins and tabs that would ask, not closed
};
// The items of the reply of `tabs close` and `tabs archive`, one a tab, from what became of each of its copies.
Json ClosedTabs(const std::vector<CloseCall>& closes, bool archive);
// The tabs of `closes` that were left open, each with the reason "split_view", "pinned" or "would_ask"; an empty array when none.
Json LeftOpenTabs(const std::vector<CloseCall>& closes);

bool IsAction(std::string_view verb);
// Does an action and answers it. `window` is the one ChooseRequestWindow chose, or empty. `context` is that of the lists: its Profile, whether the caller holds
// tabs.read (only then does a reply hold an address) and how names are folded. `facts` are read as the action starts. `held` are the words that name a page
// session's tabs (FindTabs).
Reply RunAction(const Request& request,
                const ListContext& context,
                const std::string& window,
                const BrowsingFacts& facts,
                ActionHost& host,
                ActionLog* log,
                const std::map<std::string, std::string>& held = {});

}  // namespace crescent::control
