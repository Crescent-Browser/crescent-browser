// Copyright 2026 Crescent Authors. MIT License.
// "Move to": the rules behind the tab menu's Move To submenu and the folder
// finder that moves a tab to a Space, a folder or a nested folder
// (crescent/move_to_panel.cc). A Space's folders are a tree; the finder shows
// them with the path to the tab's own folder open, filters them by name as you
// type, and offers the last few folders used; the submenu nests them all.
// Pure, so it is tested without views (sidebar_policy_smoke).
#pragma once

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/i18n/case_conversion.h"
#include "base/strings/string_util.h"

namespace crescent {

// One folder of the Space the panel shows. `parent` is "" at the top level.
struct MoveFolder {
  std::string id, parent;
  std::u16string name;
};

// One row of the tree: what the panel draws for a folder.
struct MoveRow {
  std::string id;
  std::u16string name;
  size_t depth = 0;
  bool has_children = false;
  bool open = false;
  bool current = false;  // The folder the tab is in: shown, not pickable.
  bool operator==(const MoveRow&) const = default;
};

// A folder found by typing: its name and where it is.
struct MoveMatch {
  std::string id;
  std::u16string name, path;
  bool current = false;
  bool operator==(const MoveMatch&) const = default;
};

// What the tabs being moved are now: the Profile (its directory name) and the Space of the
// first and, when they are all pinned in one place, that place (`folder` "" is the top level;
// "" too when they are not all pinned in one place, see `uniform` and `all_pinned`). A Space
// or a folder is always matched together with its Profile: a restored or imported Profile may
// hold the same id as another.
struct MoveFacts {
  std::string profile, space, folder;
  bool uniform = true, any_pinned = false, all_pinned = false;
};

// "Pin at top level" of a Space: pickable unless the tabs are already pinned at
// the top level of it (a reminder is still a reason to pick it).
inline bool MoveHere(const MoveFacts& facts, std::string_view profile, std::string_view space) {
  return facts.profile == profile && facts.space == space;
}

inline bool MovePinTopEnabled(const MoveFacts& facts, std::string_view profile, std::string_view space, bool remind) {
  const bool here = MoveHere(facts, profile, space);
  return remind || !(here && facts.all_pinned && facts.uniform && facts.folder.empty());
}

// "Keep in Today": only for Today tabs, in another Space, with no reminder
// (a reminder pins).
inline bool MoveKeepTodayShown(const MoveFacts& facts, std::string_view profile, std::string_view space, bool remind) {
  return !facts.any_pinned && !MoveHere(facts, profile, space) && !remind;
}

// The folder the tabs are in as seen from `space`: only their own Space has one.
inline std::string MoveCurrentFolder(const MoveFacts& facts, std::string_view profile, std::string_view space) {
  return MoveHere(facts, profile, space) && facts.uniform && facts.all_pinned ? facts.folder : std::string();
}

// One Space of the list the menu and the panel show.
struct MoveRowEntry {
  std::string profile, space;
  bool operator==(const MoveRowEntry&) const = default;
};

// The Spaces to list: those of the sidebar footer's row (`row`, in its order; an entry with no Space
// is a Profile whose Spaces are not known, and is left out), each once. When the row has none of the
// tab's own Profile (`own`), its Spaces (`own_spaces`) come first, so the menu never lacks them. A
// person with one Profile sees the list the menu always had.
inline std::vector<MoveRowEntry> MoveListedSpaces(const std::vector<MoveRowEntry>& row, std::string_view own,
                                                  const std::vector<std::string>& own_spaces) {
  std::vector<MoveRowEntry> out;
  const auto add = [&out](const MoveRowEntry& entry) {
    if (!entry.space.empty() && std::ranges::find(out, entry) == out.end()) out.push_back(entry);
  };
  if (std::ranges::none_of(row, [&](const MoveRowEntry& entry) { return entry.profile == own && !entry.space.empty(); }))
    for (const std::string& space : own_spaces) add({std::string(own), space});
  for (const MoveRowEntry& entry : row) add(entry);
  return out;
}

// Whether a Space is a place to move to: not one still being made, and (of another Profile) only
// when that Profile is loaded, since its Spaces are not known otherwise, and is an ordinary one
// (not a guest or private window's).
inline bool MoveSpaceListed(bool draft, bool own_profile, bool loaded, bool ordinary) {
  return !draft && (own_profile || (loaded && ordinary));
}

// A Space of another Profile can be chosen only while a window of that Profile is open: the pages are
// made in it, and there is no honest way to make one that nobody sees.
inline bool MoveSpacePickable(bool own_profile, bool profile_has_window) { return own_profile || profile_has_window; }
inline constexpr char16_t kMoveNoWindowNote[] = u"no window open";

// "Work  —  Home" for a Space of another Profile; a Space of the tab's own Profile is just its name.
inline std::u16string MoveSpaceTitle(std::u16string_view name, std::u16string_view profile_name, bool other_profile) {
  std::u16string title(name);
  if (other_profile && !profile_name.empty()) title += u"  —  " + std::u16string(profile_name);
  return title;
}

// After a move to another Profile the window goes to that Space and shows the moved page, unless the pages
// were put there to sleep (a reminder): then it stays where it is.
inline bool MoveWindowFollows(bool other_profile, bool remind) { return other_profile && !remind; }

// One moved page, as it was in its window.
struct MovedPage {
  bool active = false, asleep = false;
};
// The page the other Profile's window opens on: the one that was in front, else the first that is awake;
// none when all sleep.
inline std::optional<size_t> MovePageToShow(const std::vector<MovedPage>& pages) {
  for (size_t i = 0; i < pages.size(); ++i)
    if (pages[i].active && !pages[i].asleep) return i;
  for (size_t i = 0; i < pages.size(); ++i)
    if (!pages[i].asleep) return i;
  return std::nullopt;
}

// What a row move to another Profile copied, as it was in the old Profile, so that it can be looked at again in the task that removes it: for each page (by identity) the distinct states
// its open copies are in (a pin is open in every window of its Profile, and a window opened meanwhile holds one more copy in the same state), and for a folder each folder's record.
struct RowContent {
  std::map<std::string, std::set<std::string>> pages;
  std::map<std::string, std::string> folders;
  bool operator==(const RowContent&) const = default;
};

// One page's state: the address that is carried, whether it is a pin or a Favorite, its Space and folder, its name, emoji and reminder. Not its title, which changes by itself.
inline std::string RowPageState(std::string_view url, bool pinned, std::string_view space, std::string_view folder, std::string_view name,
                                std::string_view emoji, int64_t snooze_until_ms, bool favorite = false) {
  std::string out;
  const std::string snooze = std::to_string(snooze_until_ms);  // (a local: a range-for over a braced list does not keep a temporary alive)
  for (const std::string_view part : {url, std::string_view(favorite ? "favorite" : pinned ? "pin" : "today"), space, folder, name, emoji, std::string_view(snooze)}) {
    out += part;
    out += '\x1f';
  }
  return out;
}

// A copied row that is not as it was copied (a page navigated, renamed, pinned or unpinned, moved, put to sleep, closed or added; a folder changed) is not removed: it is taken back.
inline bool RowChangedSinceCopy(const RowContent& copied, const RowContent& now) { return !(copied == now); }

// One open tab that holds a page of a move, in the old Profile or in the new one, as a person sees it: its state (RowPageState), the page it shows (which for a pin need not be its own address), and the tabs it stands
// between in its list (their identities; "" at the end of it). `entry`: the navigation the tab shows, another one also when the page went on to the same address. `more`: its tab group, its split view, whether it is
// kept loaded, and what was typed into it; empty for an ordinary page. `going`: it is on its way to another page, and still shows the old address (somebody pressed a link or Back, and the answer has not come).
struct HeldPage {
  int tab = 0;  // the tab's own handle
  std::string identity, state, saved, shown, before, after;
  int entry = 0;
  std::string more = std::string();
  bool going = false;
  bool operator==(const HeldPage&) const = default;
};

// The old Profile, before anything leaves it: whether every tab that held the row is as it was when it was copied. `then`: those of the copy that are still open; `now`: every tab that holds one of the pages. One that has
// gone on to another page, was put elsewhere or is no longer among them stops the move, and so does a tab that was not there (a window opened meanwhile) unless it is an ordinary one and shows just the pin's own address.
inline bool HoldersAsTheyWere(const std::vector<HeldPage>& then, const std::vector<HeldPage>& now) {
  if (std::ranges::any_of(now, &HeldPage::going)) return false;
  for (const HeldPage& was : then)
    if (std::ranges::find(now, was) == now.end()) return false;
  return std::ranges::all_of(now, [&](const HeldPage& is) { return std::ranges::find(then, is.tab, &HeldPage::tab) != then.end() || (is.shown == is.saved && is.more.empty()); });
}

// The new Profile: the pages a move made there that nobody has touched. `made`: each as it was once it had its place; `now`: every tab there that holds one of them (a pin is in each window of its Profile). A page is
// untouched when the tab that was made is there exactly as it was made, and every other tab of it has the same state and shows its own address. Any other page is somebody's by now: it is never taken away.
inline std::set<std::string> UntouchedCopies(const std::vector<HeldPage>& made, const std::vector<HeldPage>& now) {
  std::set<std::string> out;
  for (const HeldPage& page : made) {
    const bool same = std::ranges::find(now, page) != now.end() && std::ranges::all_of(now, [&](const HeldPage& other) {
      return other.identity != page.identity || (!other.going && (other.tab == page.tab || (other.state == page.state && other.more == page.more && other.shown == other.saved)));
    });
    if (same) out.insert(page.identity);
  }
  return out;
}

// Asked before a move to another Profile that would lose what somebody typed (the page is opened anew there). `what`: the name of the page or folder; "" for several tabs, `tabs` of them. `pages`: how many move in all;
// `typed`: how many of them may have such text.
struct TypedTextQuestion {
  std::u16string title, text;
};
inline TypedTextQuestion AskAboutTypedText(const std::u16string& what, size_t tabs, size_t pages, size_t typed, const std::u16string& profile) {
  const auto number = [](size_t n) {
    const std::string digits = std::to_string(n);
    return std::u16string(digits.begin(), digits.end());
  };
  const std::u16string text = u" may have text you typed that isn't sent or saved. ";
  const std::u16string anew = u" anew in " + profile + u", without that text.";
  return {u"Move " + (what.empty() ? number(tabs) + u" tabs" : u"“" + what + u"”") + u" to " + profile + u"?",
          pages == 1 ? u"It" + text + u"The page opens" + anew
          : typed == 1 ? u"One of these pages" + text + u"It opens" + anew
                       : number(typed) + u" of these pages" + text + u"They open" + anew};
}

// Asked before a Space goes to a Profile that does not sync, from one that does: it is then on this computer alone. `what`: the Space's name in quotes, or "the Space" or "the Spaces" of a Profile. `made`: the Profile is
// about to be made. `certain`: false while it cannot be told whether it syncs. `library`: what holds the library, "" when that is not known.
inline std::u16string LeavesTheLibrary(std::u16string what, const std::u16string& profile, bool made, bool certain, const std::u16string& library) {
  const std::u16string leaves = u" will leave " + (library.empty() ? std::u16string() : library + u", ") + u"your other computers and your phones.";
  if (!certain) return u"Crescent can’t tell right now whether “" + profile + u"” syncs. If it does not, " + what + leaves;
  if (what.starts_with(u't')) what[0] = u'T';
  return u"“" + profile + (made ? u"” will only be on this computer. " : u"” is only on this computer. ") + what + leaves;
}

// The pages that may have such text (each by a number of its own: a tab's page, or a Peek's), with the keys that were pressed in it so far. Nothing was typed since `agreed` when every page that may have some now was among them, with as many keys.
using TypedPages = std::map<int, int>;
inline bool TypedOnlyAsAgreed(const TypedPages& agreed, const TypedPages& now) { return std::ranges::includes(agreed, now); }

// Command ids of the Move To menu: every Space's row and the two fixed items keep theirs, and the rest is shared, half to the Spaces of the tab's own Profile when there are
// other Profiles' (so that a Profile with thousands of folders cannot use up what the others and Find Folder… need).
struct MoveIdBudget {
  size_t per_own = 0, per_other = 0;
};
inline MoveIdBudget MoveSpaceIdBudget(size_t total, size_t own_spaces, size_t other_spaces, size_t fixed_items = 2) {
  MoveIdBudget out;
  const size_t reserved = fixed_items + own_spaces + other_spaces;
  const size_t rest = total > reserved ? total - reserved : 0;
  const size_t own_pool = other_spaces ? rest / 2 : rest;
  if (own_spaces) out.per_own = own_pool / own_spaces;
  if (other_spaces) out.per_other = (rest - own_pool) / other_spaces;
  return out;
}

// The last folders used (ids), newest first, in the Profile's preferences.
inline constexpr char kMoveRecentPref[] = "crescent.move_recent";
inline constexpr size_t kMoveMaxDepth = 32;
inline constexpr size_t kMoveRecentKept = 30;  // Remembered per Profile.
inline constexpr size_t kMoveRecentShown = 3;  // Shown per Space.
inline constexpr size_t kMoveMaxMatches = 40;
inline constexpr size_t kMoveMaxPathChars = 40;

using MoveChildren = std::map<std::string, std::vector<size_t>>;

// Folder indexes by parent, in the given (record) order. A folder whose
// parent isn't in the list is unreachable and is left out.
inline MoveChildren MoveChildrenOf(const std::vector<MoveFolder>& folders) {
  std::set<std::string> ids;
  for (const auto& folder : folders) ids.insert(folder.id);
  MoveChildren children;
  for (size_t i = 0; i < folders.size(); ++i)
    if (folders[i].parent.empty() || ids.contains(folders[i].parent)) children[folders[i].parent].push_back(i);
  return children;
}

// The folder's ancestors (not the folder itself): what starts open so the tab's
// own folder is in view.
inline std::set<std::string> MoveAncestors(const std::vector<MoveFolder>& folders, std::string_view folder) {
  std::map<std::string, std::string> parent;
  for (const auto& f : folders) parent[f.id] = f.parent;
  std::set<std::string> out;
  std::string at(folder);
  for (size_t guard = 0; guard <= kMoveMaxDepth; ++guard) {
    const auto it = parent.find(at);
    if (it == parent.end() || it->second.empty()) break;
    out.insert(it->second);
    at = it->second;
  }
  return out;
}

// The tree in display order: each folder, then (when open) its folders.
inline std::vector<MoveRow> MoveTreeRows(const std::vector<MoveFolder>& folders, const std::set<std::string>& open,
                                         std::string_view current) {
  const auto children = MoveChildrenOf(folders);
  std::vector<MoveRow> rows;
  struct Frame { std::string parent; size_t next; size_t depth; };
  if (!children.contains("")) return rows;
  std::vector<Frame> stack{{"", 0, 0}};
  std::set<std::string> seen;
  while (!stack.empty()) {
    Frame& frame = stack.back();
    const auto list = children.find(frame.parent);
    if (list == children.end() || frame.next >= list->second.size()) {
      stack.pop_back();
      continue;
    }
    const MoveFolder& folder = folders[list->second[frame.next++]];
    if (!seen.insert(folder.id).second) continue;
    const auto kids = children.find(folder.id);
    MoveRow row;
    row.id = folder.id;
    row.name = folder.name;
    row.depth = frame.depth;
    row.has_children = kids != children.end();
    row.open = row.has_children && open.contains(folder.id);
    row.current = folder.id == current;
    const size_t depth = frame.depth;
    const bool descend = row.open && depth < kMoveMaxDepth;
    rows.push_back(std::move(row));
    if (descend) stack.push_back({folder.id, 0, depth + 1});
  }
  return rows;
}

inline std::vector<std::u16string> MoveSegments(const std::vector<MoveFolder>& folders, std::string_view folder) {
  std::map<std::string, const MoveFolder*> by_id;
  for (const auto& f : folders) by_id[f.id] = &f;
  std::vector<std::u16string> segments;
  std::string at(folder);
  for (size_t guard = 0; guard <= kMoveMaxDepth && !at.empty(); ++guard) {
    const auto it = by_id.find(at);
    if (it == by_id.end()) break;
    segments.insert(segments.begin(), it->second->name);
    at = it->second->parent;
  }
  return segments;
}

// "Clients / Invoices"; a long path keeps its first and last names:
// "CB / … / Tools".
inline std::u16string MovePathText(const std::vector<std::u16string>& segments, size_t max_chars = kMoveMaxPathChars) {
  const auto join = [](const std::vector<std::u16string>& parts) {
    std::u16string out;
    for (size_t i = 0; i < parts.size(); ++i) out += (i ? u" / " : u"") + parts[i];
    return out;
  };
  std::u16string full = join(segments);
  if (full.size() <= max_chars || segments.size() < 3) return full;
  return segments.front() + u" / … / " + segments.back();
}

inline std::u16string MoveFold(std::u16string_view text) {
  std::u16string trimmed;
  base::TrimWhitespace(std::u16string(text), base::TRIM_ALL, &trimmed);
  return base::i18n::FoldCase(trimmed);
}

// Folders whose name holds `query` (as typed, case and accents as the user's
// locale folds them), or that sit inside a folder whose name does: names that
// start with it first, then names that hold it, then folders inside a match;
// shorter paths before longer, then in record order. Empty for no query.
inline std::vector<MoveMatch> FilterMoveFolders(const std::vector<MoveFolder>& folders, std::u16string_view query,
                                                std::string_view current = {}) {
  const std::u16string wanted = MoveFold(query);
  std::vector<MoveMatch> out;
  if (wanted.empty()) return out;
  std::map<std::string, const MoveFolder*> by_id;
  for (const auto& f : folders) by_id[f.id] = &f;
  struct Hit { int rank; size_t path_len; size_t order; MoveMatch match; };
  std::vector<Hit> hits;
  const auto children = MoveChildrenOf(folders);
  std::set<std::string> reachable;
  {
    std::vector<std::string> stack{""};
    while (!stack.empty()) {
      const std::string at = stack.back();
      stack.pop_back();
      const auto it = children.find(at);
      if (it == children.end()) continue;
      for (const size_t i : it->second)
        if (reachable.insert(folders[i].id).second) stack.push_back(folders[i].id);
    }
  }
  for (size_t i = 0; i < folders.size(); ++i) {
    const MoveFolder& folder = folders[i];
    if (!reachable.contains(folder.id)) continue;
    const std::u16string name = MoveFold(folder.name);
    int rank = -1;
    if (name.starts_with(wanted)) rank = 0;
    else if (name.find(wanted) != std::u16string::npos) rank = 1;
    else {
      std::string at = folder.parent;
      for (size_t guard = 0; guard <= kMoveMaxDepth && !at.empty() && rank < 0; ++guard) {
        const auto it = by_id.find(at);
        if (it == by_id.end()) break;
        if (MoveFold(it->second->name).find(wanted) != std::u16string::npos) rank = 2;
        at = it->second->parent;
      }
    }
    if (rank < 0) continue;
    std::vector<std::u16string> segments = MoveSegments(folders, folder.id);
    // The folders above it, which tell same-named folders apart.
    if (!segments.empty()) segments.pop_back();
    MoveMatch match{folder.id, folder.name, MovePathText(segments), folder.id == current};
    hits.push_back({rank, match.path.size(), i, std::move(match)});
  }
  std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
    if (a.rank != b.rank) return a.rank < b.rank;
    if (a.path_len != b.path_len) return a.path_len < b.path_len;
    return a.order < b.order;
  });
  for (auto& hit : hits) {
    if (out.size() >= kMoveMaxMatches) break;
    out.push_back(std::move(hit.match));
  }
  return out;
}

// The last folders used, newest first, each once, at most kMoveRecentKept.
inline void PushMoveRecent(std::vector<std::string>& recent, std::string_view folder) {
  if (folder.empty()) return;
  std::erase(recent, std::string(folder));
  recent.insert(recent.begin(), std::string(folder));
  if (recent.size() > kMoveRecentKept) recent.resize(kMoveRecentKept);
}

// What the panel lists as Recent for one Space: folders of that Space that
// still exist, newest first, not the tab's own folder, at most three.
inline std::vector<std::string> MoveRecentFor(const std::vector<std::string>& recent,
                                              const std::set<std::string>& live_in_space,
                                              std::string_view current = {}) {
  std::vector<std::string> out;
  for (const auto& id : recent) {
    if (out.size() >= kMoveRecentShown) break;
    if (id == current || !live_in_space.contains(id)) continue;
    if (std::ranges::find(out, id) == out.end()) out.push_back(id);
  }
  return out;
}

}  // namespace crescent
