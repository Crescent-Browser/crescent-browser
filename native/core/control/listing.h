// Copyright 2026 Crescent Authors. MIT License.
// What the read verbs answer (docs/plans/v0.2/cli-and-agents.md, sections 2.7, 3.2 and 3.3): `tabs list`, `spaces list`, `pins list`, `folders list` and
// `log`. The browser says what it holds (BrowsingFacts below); the rules are here: which windows count, how a Space or folder is named, what is left out
// without tabs.read, and how a long list is cut. No Chromium: chromium/crescent/control_*.cc calls these, and ctest (crescent_control) tests them.
//
// C++20, standard library and the other cores only; POSIX for the time. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/protocol.h"

namespace crescent::control {

// ---- What the browser holds, of one Profile ----

struct SpaceFacts {
  std::string id;
  std::string name;
  std::string icon;    // the person's emoji; may be empty
  std::string color;   // may be empty
  std::string color2;  // may be empty
};

struct FolderFacts {
  std::string id;
  std::string name;
  std::string space;
  std::string parent;  // empty at the top of its Space
  // The name is a page's text: a Live Folder still called what its feed's title was. Without tabs.read it is shown as kHiddenFolderName.
  bool name_from_page = false;
};

inline constexpr char kHiddenFolderName[] = "Live Folder";

// url, title and name come from a page: a reply holds them only with tabs.read. The browser gives an address without a user name or password.
struct TabFacts {
  std::string id;
  // This tab for as long as it exists: never used again in this launch, the same after a move between windows or an unload, and another for each copy of a
  // pin. What a page session holds (page_session.h).
  std::string live{};
  std::string space;   // empty for a Favorite, which is in every Space
  std::string folder;  // empty outside a folder
  std::string split;   // one id for the panes of one split; empty outside a split
  std::string url;
  std::string title;
  std::string name;  // the pin's name, when it has one
  bool pinned = false;
  bool favorite = false;
  bool loaded = false;
  bool muted = false;
  bool on_screen = false;  // the window's active tab, or a pane of its split
  bool active = false;     // the window's active tab
  std::string group;       // one id for the tabs of one tab group; empty outside a group
  size_t group_tabs = 0;   // how many tabs that group has; 0 outside a group
  bool live_row = false;   // an item of a Live Folder: the feed or script puts it there
  // When it was last in front, in milliseconds since 1970. 0: never. Nothing: not known. Neither is ever "older than" anything.
  std::optional<int64_t> viewed_ms;
};

struct WindowTabs {
  std::string id;  // the window's number, as --window takes it
  std::string profile_dir;
  bool normal = false;
  bool private_or_guest = false;
  std::string active_space;
  std::vector<TabFacts> tabs;  // in strip order
};

struct PinFacts {
  std::string id;
  std::string space;  // empty for a Favorite
  std::string folder;
  std::string split;
  std::string url;  // the pin's saved address
  std::string title;
  std::string name;
  bool favorite = false;
  bool loaded = false;
};

struct BrowsingFacts {
  std::vector<SpaceFacts> spaces;    // in the sidebar's order
  std::vector<FolderFacts> folders;  // siblings in the sidebar's order
  std::vector<WindowTabs> windows;   // the most recently used first
  std::vector<PinFacts> pins;        // in the sidebar's order
  // A private or Guest window of any Profile is open and not minimized (PrivateWindowOpen). Neither kind is in `windows`.
  bool private_window_open = false;
};

// ---- Arguments ----

// "7d", "12h" or "30m" in milliseconds: a whole number from 1, of at most nine digits, and one of d, h and m. Nothing for anything else.
std::optional<int64_t> ParseAge(std::string_view text);
// What is wrong with the arguments of a read verb beyond their types (bad_args); nothing for any other verb. Looked at before any grant.
std::optional<Error> CheckListArgs(const Request& request);
// Whether the request asks for addresses and titles (--urls), which makes it need tabs.read.
bool AsksForAddresses(const Request& request);

// ---- Names ----

// Folds a name for the comparison without case. The browser passes Unicode's folding; the default folds ASCII alone.
using FoldCase = std::string (*)(const std::string&);
std::string FoldAscii(const std::string& text);

// The windows of the Profile a script sees and acts in, the most recently used first: its normal windows that are neither private nor Guest.
std::vector<const WindowTabs*> ScriptWindows(const BrowsingFacts& facts, const std::string& profile_dir);
// The Space of `facts` with that id, or null.
const SpaceFacts* FindSpace(const BrowsingFacts& facts, const std::string& id);
// What a name or id names: the id, or why there is none.
struct Match {
  std::string id;
  std::optional<Error> error;
};
// The Space `wanted` names: by its id, as "active" (the one the first of `windows` shows), by its name, or by its name without case. Two of one name are
// `ambiguous`, with candidates. Every verb that takes a Space finds it here.
Match MatchSpace(const std::string& wanted, const BrowsingFacts& facts, const std::vector<const WindowTabs*>& windows, FoldCase fold);

// ---- Folders, as a caller sees them ----

struct ShownFolder {
  std::string id;
  std::string name;
  std::string space;
  std::string parent;  // the folder it is shown in; empty at the top of its Space
  std::string path;    // "Code/Reviews"
  int depth = 0;
};

struct ShownFolders {
  // Space by Space, each folder before what it holds. A folder whose parent is not there, or that is its own ancestor, is shown at the top of its Space.
  std::vector<ShownFolder> tree;
  // The folders whose name or path holds kHiddenFolderName in place of a feed's title, by id.
  std::set<std::string> hidden;
};

// The folders of `facts` for a caller. Without `may_read`, a name that came from a page is replaced before anything is made of it, so that paths, matching and
// candidates use only what may be told.
ShownFolders ShowFolders(const BrowsingFacts& facts, bool may_read);
// The folder of `folders` with that id, or null.
const ShownFolder* FindFolder(const ShownFolders& folders, const std::string& id);
// The folder `wanted` names, within the Space `space` when that is not empty: by its id, by its path of names (the name of a folder at the top of its Space),
// or by its path without case. Two of one path are `ambiguous`, with candidates. Every verb that takes a folder finds it here.
Match MatchFolder(const std::string& wanted, const std::string& space, const BrowsingFacts& facts, const ShownFolders& folders, FoldCase fold);

// ---- The replies ----

struct ListContext {
  std::string profile_dir;  // the target; empty when the request named none and there is no window
  bool may_read = false;    // the caller holds tabs.read
  int64_t now_ms = 0;       // since 1970
  size_t limit = kMaxReplyLine;  // of the reply's line
  FoldCase fold = &FoldAscii;
};

// The reply of `tabs.list`, `spaces.list`, `pins.list` or `folders.list`, with the request's id. A reply that would be longer than the limit holds the first
// items that fit, "truncated": true and "omitted": the number left out. Without may_read, tabs and pins carry no url, title or name, and the reply says
// "redacted": ["url", "title"]. A folder whose name came from a page is named kHiddenFolderName in every name, path and candidate, is not found by its real
// name, and a reply that holds it lists "folderName" in "redacted" too.
Reply AnswerList(const Request& request, const ListContext& context, const BrowsingFacts& facts);

// The reply of `log`: `lines` of the script log, the oldest first. Only the log's own fields are passed on. With a Profile named in the request, only its lines.
// Without may_read, no "site". A cut keeps the newest lines.
Reply AnswerLog(const Request& request, const ListContext& context, std::span<const std::string> lines);

}  // namespace crescent::control
