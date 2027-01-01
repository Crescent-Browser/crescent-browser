// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/import_review.h"

#include <array>
#include <functional>
#include <map>
#include <utility>

#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "crescent/browser_import.h"
#include "url/gurl.h"

namespace crescent {
namespace {

std::string Text(const base::DictValue& d, std::string_view key) {
  const auto* value = d.FindString(key);
  return value ? *value : std::string();
}

bool Flag(const base::DictValue& d, std::string_view key) {
  return d.FindBool(key).value_or(false);
}

// What an earlier import from the same source saved.
struct Before {
  std::map<std::string, bool> nodes;              // id -> removed in Crescent since
  std::map<std::string, std::string> node_space;  // id -> its Space
  std::set<std::string> spaces;
  // Page keys by Space id: pinned pages, and open tabs.
  std::map<std::string, std::set<std::string>> pinned, today;
  std::set<std::string> favorites;  // page keys
  std::set<std::string> left_spaces, left_nodes, left_keys;
  bool left_bookmarks = false;
};

// A row by what it is rather than by its id, for sources whose ids change
// from one reading to the next (a browser's session ids): "p|Space|page key"
// or "f|Space|folder name". Empty when there is nothing to match it by.
std::string RowKey(const base::DictValue& n) {
  const std::string kind = Text(n, "kind");
  const std::string space = Text(n, "category") == "favorite" ? "*" : Text(n, "space_id");
  if (kind == "tab") {
    const std::string key = ImportUrlKey(Text(n, "url"));
    return key.empty() ? std::string() : "p|" + space + "|" + key;
  }
  const std::string title = Text(n, "title");
  return title.empty() ? std::string() : "f|" + space + "|" + title;
}

Before ReadBefore(const base::DictValue& stored) {
  Before before;
  if (stored.empty() || !IsValidImportedLibrary(stored)) return before;
  for (const auto& value : *stored.FindList("spaces")) before.spaces.insert(Text(value.GetDict(), "id"));
  for (const auto& value : *stored.FindList("nodes")) {
    const auto& n = value.GetDict();
    const bool removed = Flag(n, "removed");
    before.nodes.emplace(Text(n, "id"), removed);
    before.node_space.emplace(Text(n, "id"), Text(n, "space_id"));
    if (removed || Text(n, "kind") != "tab") continue;
    const std::string key = ImportUrlKey(Text(n, "url"));
    if (key.empty()) continue;
    const std::string category = Text(n, "category");
    if (category == "favorite") {
      before.favorites.insert(key);
    } else if (category == "today") {
      before.today[Text(n, "space_id")].insert(key);
    } else if (category != "bookmark") {
      before.pinned[Text(n, "space_id")].insert(key);
    }
  }
  if (const auto* left = stored.FindDict(kImportLeftOutKey)) {
    for (const auto& [key, out] : std::array<std::pair<const char*, std::set<std::string>*>, 3>{
             {{"spaces", &before.left_spaces}, {"nodes", &before.left_nodes}, {"keys", &before.left_keys}}}) {
      if (const auto* list = left->FindList(key))
        for (const auto& value : *list)
          if (value.is_string()) out->insert(value.GetString());
    }
    before.left_bookmarks = left->FindBool("bookmarks").value_or(false);
  }
  return before;
}

// Sentences for the issues the parser reports, in the order they're shown.
// A group without a count says it once.
struct IssueGroup {
  std::vector<std::string_view> reasons;
  const char* one;   // with a count of 1, or the only sentence
  const char* many;  // "$1" is the count; null: no count
};

const std::vector<IssueGroup>& IssueGroups() {
  static const base::NoDestructor<std::vector<IssueGroup>> groups(std::vector<IssueGroup>{
      {{"arc-easel-not-supported"}, "1 Easel stays behind: Crescent has no Easels.",
       "$1 Easels stay behind: Crescent has no Easels."},
      {{"split-view-first-two-kept"},
       "1 pinned split view of more than two pages keeps its first two as a split view; the other pages become pins beside it.",
       "$1 pinned split views of more than two pages keep their first two as a split view; the other pages become pins beside them."},
      {{"split-view-imported-as-folder"},
       "1 pinned split view becomes a folder holding its pages: it has fewer than two pages Crescent can open.",
       "$1 pinned split views become folders holding their pages: each has fewer than two pages Crescent can open."},
      {{"unsupported-url-retained-inert"},
       "1 page with an address Crescent doesn’t open (such as a browser’s own page) comes greyed out if it was "
       "pinned, and stays behind if it was only open.",
       "$1 pages with addresses Crescent doesn’t open (such as a browser’s own pages) come greyed out if they "
       "were pinned, and stay behind if they were only open."},
      {{"container-isolation-choice-required"},
       "1 page from a container comes greyed out and doesn’t open: Crescent has no containers, "
       "so it would lose its separate sign-in.",
       "$1 pages from containers come greyed out and don’t open: Crescent has no containers, "
       "so they would lose their separate sign-ins."},
      {{"gecko-layout-adapter-required"}, "Tab groups and split views come as separate tabs.", nullptr},
      {{"missing-session", "session-truncated-tail", "session-commands-skipped", "invalid-session-tab"},
       "Some open tabs from the browser’s last session couldn’t be read and stay behind.", nullptr},
      {{"trash-not-imported"}, "Bookmarks in the browser’s trash stay behind.", nullptr},
      // Windows: what the running browser held open (ImportSourceHeldFiles).
      {{"source-session-locked"},
       "The browser is using the file with its open tabs, so they weren’t read. Quit it, then preview the import "
       "again to bring them.",
       nullptr},
      {{"source-sidebar-locked"},
       "The browser is using its sidebar file, so its Spaces, folders, pins and tabs weren’t read. Quit it, then "
       "preview the import again to bring them.",
       nullptr},
      {{"source-bookmarks-locked"},
       "The browser is using a bookmarks file, so some bookmarks weren’t read. Quit it, then preview the import again "
       "to bring them.",
       nullptr},
      {{"source-settings-locked"},
       "The browser is using its settings file, so extensions to review may be missing. Quit it, then preview the "
       "import again.",
       nullptr},
      {{"source-names-locked"},
       "The browser is using the file that names its Profiles, so they keep their folder names.", nullptr},
      {{"capacity-exceeded", "depth-or-capacity-exceeded"},
       "The source holds more than one import brings, or folders nested too deep: the rest stays behind.",
       nullptr},
      {{"oversized-field-not-imported"}, "1 item with an address or name too long to keep stays behind.",
       "$1 items with an address or name too long to keep stay behind."},
      {{"title-shortened"}, "1 very long name was shortened.", "$1 very long names were shortened."},
      {{"arc-space-profile-missing"}, "1 Space of a Profile the browser no longer has stays behind.",
       "$1 Spaces of a Profile the browser no longer has stay behind."},
      {{"unsupported-arc-schema", "unsupported-crescent-export-schema", "missing-arc-sidebar",
        "missing-crescent-export", "missing-root", "invalid-root", "invalid-space-roots"},
       "Part of the sidebar is saved in a form Crescent doesn’t read and stays behind.", nullptr},
      {{"extension-inventory-exceeds-budget", "invalid-extension-record"},
       "1 extension’s record couldn’t be read; it stays behind.",
       "$1 extensions’ records couldn’t be read; they stay behind."},
  });
  return *groups;
}

}  // namespace

std::string ImportUrlKey(std::string_view url) {
  const GURL gurl{url};
  if (!gurl.is_valid()) return std::string();
  GURL::Replacements replacements;
  replacements.ClearRef();
  return gurl.ReplaceComponents(replacements).spec();
}

ImportReview BuildImportReview(const base::DictValue& library, const base::DictValue& stored) {
  ImportReview review;
  if (library.empty() || !IsValidImportedLibrary(library)) return review;
  const Before before = ReadBefore(stored);
  const auto& nodes = *library.FindList("nodes");
  std::map<std::string, std::vector<size_t>> children;
  for (size_t i = 0; i < nodes.size(); ++i) children[Text(nodes[i].GetDict(), "parent_id")].push_back(i);
  // The folders and splits now holding pages an earlier import brought stay.
  std::map<std::string, std::string> parent_of;
  for (const auto& value : nodes) parent_of.emplace(Text(value.GetDict(), "id"), Text(value.GetDict(), "parent_id"));
  std::set<std::string> holders;
  for (const auto& [id, removed] : before.nodes) {
    if (!parent_of.contains(id)) continue;
    std::string current = parent_of[id];
    for (size_t guard = 0; !current.empty() && guard <= kImportMaxDepth + 1; ++guard) {
      if (!holders.insert(current).second) break;
      const auto up = parent_of.find(current);
      if (up == parent_of.end()) break;
      current = up->second;
    }
  }
  std::map<std::string, size_t> space_at;
  for (const auto& value : *library.FindList("spaces")) {
    const auto& s = value.GetDict();
    ImportReviewSpace space;
    space.id = Text(s, "id");
    space.name = Text(s, "name");
    space.icon = Text(s, "icon");
    space.color = Text(s, "color");
    space.color2 = Text(s, "color2");
    if (const auto* look = s.FindDict("look")) space.look = look->Clone();
    space.imported = before.spaces.contains(space.id);
    space.left_out_before = !space.imported && before.left_spaces.contains(space.id);
    space_at.emplace(space.id, review.spaces.size());
    review.spaces.push_back(std::move(space));
  }
  auto row_for = [&](const base::DictValue& n, size_t depth, bool favorite) {
    ImportReviewRow row;
    row.id = Text(n, "id");
    row.parent_id = Text(n, "parent_id");
    row.depth = depth;
    const std::string kind = Text(n, "kind");
    row.kind = kind == "folder" ? ImportRowKind::kFolder : kind == "split" ? ImportRowKind::kSplit
                                                                             : ImportRowKind::kPage;
    row.title = Text(n, "title");
    row.url = Text(n, "url");
    row.emoji = Text(n, "emoji");
    row.openable = kind != "tab" || Flag(n, "openable");
    if (const auto it = before.nodes.find(row.id); it != before.nodes.end()) {
      row.state = it->second ? ImportRowState::kRemovedEarlier : ImportRowState::kImported;
    } else if (holders.contains(row.id)) {
      row.state = ImportRowState::kHoldsImported;
    } else if (before.left_nodes.contains(row.id)) {
      row.state = ImportRowState::kLeftOutBefore;
    } else {
      if (kind == "tab") {
        // A pinned page matches pinned pages; an open tab matches either.
        const std::string key = ImportUrlKey(row.url);
        const std::string space = Text(n, "space_id");
        const bool today = Text(n, "category") == "today";
        const auto in = [&](const std::map<std::string, std::set<std::string>>& pages) {
          const auto it = pages.find(space);
          return it != pages.end() && it->second.contains(key);
        };
        if (!key.empty() && (favorite ? before.favorites.contains(key) : in(before.pinned) || (today && in(before.today))))
          row.state = ImportRowState::kDuplicate;
      }
      // Left out last time, in a reading whose ids have changed since.
      if (row.state == ImportRowState::kNew) {
        const std::string key = RowKey(n);
        if (!key.empty() && before.left_keys.contains(key)) row.state = ImportRowState::kLeftOutBefore;
      }
    }
    return row;
  };
  // A top-level item's section is its category; what it holds goes with it.
  std::function<void(const std::string&, size_t, std::vector<ImportReviewRow>&, bool)> walk =
      [&](const std::string& parent, size_t depth, std::vector<ImportReviewRow>& out, bool favorite) {
        const auto it = children.find(parent);
        if (depth > kImportMaxDepth || it == children.end()) return;
        for (const size_t index : it->second) {
          const auto& n = nodes[index].GetDict();
          out.push_back(row_for(n, depth, favorite));
          if (Text(n, "kind") != "tab") walk(Text(n, "id"), depth + 1, out, favorite);
        }
      };
  std::function<size_t(const std::string&, size_t)> pages_under = [&](const std::string& parent, size_t depth) {
    size_t count = 0;
    const auto it = children.find(parent);
    if (depth > kImportMaxDepth || it == children.end()) return count;
    for (const size_t index : it->second) {
      const auto& n = nodes[index].GetDict();
      count += Text(n, "kind") == "tab" ? 1 : pages_under(Text(n, "id"), depth + 1);
    }
    return count;
  };
  if (const auto top = children.find(std::string()); top != children.end()) {
    for (const size_t index : top->second) {
      const auto& n = nodes[index].GetDict();
      const std::string category = Text(n, "category");
      const auto space = space_at.find(Text(n, "space_id"));
      if (category == "bookmark") {
        review.bookmarks += Text(n, "kind") == "tab" ? 1 : pages_under(Text(n, "id"), 1);
        continue;
      }
      std::vector<ImportReviewRow>* out = category == "favorite" ? &review.favorites
                                          : space == space_at.end() ? nullptr
                                          : category == "today"     ? &review.spaces[space->second].today
                                                                    : &review.spaces[space->second].pinned;
      if (!out) continue;
      out->push_back(row_for(n, 0, category == "favorite"));
      if (Text(n, "kind") != "tab") walk(Text(n, "id"), 1, *out, category == "favorite");
    }
  }
  // Said by the record alone: a reading with no bookmarks in it (a locked
  // file) doesn't forget that they were left out.
  review.bookmarks_left_out_before = before.left_bookmarks;
  if (const auto* issues = library.FindList("issues")) review.left_out = ImportLeftOutSentences(*issues);
  return review;
}

ImportChoices DefaultImportChoices(const ImportReview& review) {
  ImportChoices choices;
  auto rows = [&](const std::vector<ImportReviewRow>& list) {
    for (const auto& row : list)
      if (row.state == ImportRowState::kDuplicate || row.state == ImportRowState::kLeftOutBefore)
        choices.nodes.insert(row.id);
  };
  rows(review.favorites);
  for (const auto& space : review.spaces) {
    if (space.left_out_before) choices.spaces.insert(space.id);
    rows(space.pinned);
    rows(space.today);
  }
  choices.bookmarks = !review.bookmarks_left_out_before;
  return choices;
}

std::set<std::string> ImportRowsThatCome(const ImportReview& review, const ImportChoices& choices) {
  std::set<std::string> come;
  auto rows = [&](const std::vector<ImportReviewRow>& list, bool space_left_out) {
    std::set<std::string> gone;  // left-out folders and splits, by id
    for (const auto& row : list) {
      if (row.state == ImportRowState::kImported || row.state == ImportRowState::kHoldsImported) {
        come.insert(row.id);
        continue;
      }
      if (row.state == ImportRowState::kRemovedEarlier || space_left_out || choices.nodes.contains(row.id) ||
          gone.contains(row.parent_id)) {
        gone.insert(row.id);
        continue;
      }
      come.insert(row.id);
    }
  };
  rows(review.favorites, false);
  for (const auto& space : review.spaces) {
    const bool left_out = !space.imported && choices.spaces.contains(space.id);
    rows(space.pinned, left_out);
    rows(space.today, left_out);
  }
  return come;
}

base::DictValue ApplyImportChoices(const base::DictValue& library, const base::DictValue& stored,
                                   const ImportChoices& choices) {
  if (library.empty() || !IsValidImportedLibrary(library)) return {};
  const Before before = ReadBefore(stored);
  const auto& nodes = *library.FindList("nodes");
  std::map<std::string, std::vector<std::string>> children;
  std::map<std::string, std::string> parent_of;
  std::map<std::string, const base::DictValue*> by_id;
  for (const auto& value : nodes) {
    const auto& n = value.GetDict();
    children[Text(n, "parent_id")].push_back(Text(n, "id"));
    parent_of.emplace(Text(n, "id"), Text(n, "parent_id"));
    by_id.emplace(Text(n, "id"), &n);
  }
  // Spaces that stay behind: left out, and not made by an earlier import.
  std::set<std::string> gone_spaces;
  std::vector<std::string> kept_spaces;
  for (const auto& value : *library.FindList("spaces")) {
    const std::string id = Text(value.GetDict(), "id");
    if (choices.spaces.contains(id) && !before.spaces.contains(id)) {
      gone_spaces.insert(id);
    } else {
      kept_spaces.push_back(id);
    }
  }
  if (kept_spaces.empty()) return {};
  // What an earlier import brought stays, and so do the folders now holding
  // it: they can't be left out, with or without their own box ticked.
  std::set<std::string> stays;
  std::set<std::string> removed_ids;
  for (const auto& [id, removed] : before.nodes) {
    if (!parent_of.contains(id)) continue;
    if (removed) removed_ids.insert(id);
    std::string current = id;
    for (size_t guard = 0; !current.empty() && guard <= kImportMaxDepth + 1; ++guard) {
      if (!stays.insert(current).second) break;
      const auto up = parent_of.find(current);
      if (up == parent_of.end()) break;
      current = up->second;
    }
  }
  auto inside_removed = [&](const std::string& id) {
    std::string current = parent_of[id];
    for (size_t guard = 0; !current.empty() && guard <= kImportMaxDepth + 1; ++guard) {
      if (removed_ids.contains(current)) return true;
      const auto up = parent_of.find(current);
      if (up == parent_of.end()) break;
      current = up->second;
    }
    return false;
  };
  // What stays behind: the person's picks, and what goes with a left-out
  // Space, a left-out bookmark list, or a folder removed in Crescent.
  std::vector<std::string> picked_seeds, other_seeds;
  std::set<std::string> picked;  // left out by the person, recorded for next time
  for (const auto& value : nodes) {
    const auto& n = value.GetDict();
    const std::string id = Text(n, "id"), category = Text(n, "category");
    if (stays.contains(id)) continue;
    if (choices.nodes.contains(id)) {
      picked.insert(id);
      picked_seeds.push_back(id);
    } else if ((category == "bookmark" && !choices.bookmarks) ||
               (category != "favorite" && category != "bookmark" && gone_spaces.contains(Text(n, "space_id"))) ||
               inside_removed(id)) {
      other_seeds.push_back(id);
    }
  }
  auto expand = [&](std::vector<std::string> pending) {
    std::set<std::string> out;
    while (!pending.empty()) {
      std::string id = std::move(pending.back());
      pending.pop_back();
      if (stays.contains(id) || !out.insert(id).second) continue;
      if (const auto it = children.find(id); it != children.end())
        pending.insert(pending.end(), it->second.begin(), it->second.end());
    }
    return out;
  };
  const std::set<std::string> gone_picked = expand(std::move(picked_seeds));
  std::set<std::string> gone = expand(std::move(other_seeds));
  gone.insert(gone_picked.begin(), gone_picked.end());
  base::DictValue out = library.Clone();
  base::ListValue kept_nodes;
  for (const auto& value : nodes) {
    const auto& n = value.GetDict();
    if (gone.contains(Text(n, "id"))) continue;
    base::DictValue copy = n.Clone();
    // Favorites and bookmarks are stored in the first Space; when it stays
    // behind they go to the first Space that comes. What an earlier import
    // brought keeps its Space there.
    if (gone_spaces.contains(Text(n, "space_id"))) {
      std::string space = kept_spaces.front();
      if (const auto it = before.node_space.find(Text(n, "id"));
          it != before.node_space.end() && !gone_spaces.contains(it->second) && before.spaces.contains(it->second))
        space = it->second;
      copy.Set("space_id", space);
    }
    kept_nodes.Append(std::move(copy));
  }
  base::ListValue spaces;
  std::set<std::string> library_spaces;
  for (const auto& value : *library.FindList("spaces")) {
    const std::string space_id = Text(value.GetDict(), "id");
    library_spaces.insert(space_id);
    if (gone_spaces.contains(space_id)) continue;
    base::DictValue copy = value.GetDict().Clone();
    // The look the person picked, as the Space's own (an Afterglow colour). A
    // Space an earlier import made is already in Crescent, which keeps its look.
    if (const auto look = choices.looks.find(space_id);
        look != choices.looks.end() && IsImportLookPreset(look->second) && !before.spaces.contains(space_id)) {
      base::DictValue dict;
      dict.Set("theme", "afterglow");
      dict.Set("preset", look->second);
      copy.Set("look", std::move(dict));
    }
    spaces.Append(std::move(copy));
  }
  out.Set("nodes", std::move(kept_nodes));
  out.Set("spaces", std::move(spaces));
  // The record: what is left out now, and what an earlier record held that
  // this reading doesn't have (a Space the browser skipped, a session it
  // couldn't read), so a gap in one reading doesn't forget a choice.
  std::set<std::string> left_spaces = gone_spaces, left_nodes, left_keys;
  for (const auto& id : before.left_spaces)
    if (!library_spaces.contains(id)) left_spaces.insert(id);
  for (const auto& id : picked)
    if (gone_picked.contains(id)) left_nodes.insert(id);
  for (const auto& id : before.left_nodes)
    if (!by_id.contains(id)) left_nodes.insert(id);
  std::set<std::string> current_keys;
  for (const auto& value : nodes) {
    const std::string key = RowKey(value.GetDict());
    if (!key.empty()) current_keys.insert(key);
  }
  constexpr size_t kMaxLeftOutKeys = 4000;
  for (const auto& id : gone_picked) {
    if (left_keys.size() >= kMaxLeftOutKeys) break;
    const std::string key = RowKey(*by_id.at(id));
    if (!key.empty()) left_keys.insert(key);
  }
  for (const auto& key : before.left_keys)
    if (!current_keys.contains(key) && left_keys.size() < kMaxLeftOutKeys) left_keys.insert(key);
  auto list = [](const std::set<std::string>& ids) {
    base::ListValue values;
    for (const auto& id : ids) values.Append(id);
    return values;
  };
  base::DictValue left_out;
  left_out.Set("spaces", list(left_spaces));
  left_out.Set("nodes", list(left_nodes));
  left_out.Set("keys", list(left_keys));
  left_out.Set("bookmarks", !choices.bookmarks);
  out.Set(kImportLeftOutKey, std::move(left_out));
  if (!IsValidImportedLibrary(out)) return {};
  return out;
}

bool ImportLeftOutChanged(const base::DictValue& stored, const base::DictValue& applied) {
  const Before before = ReadBefore(stored);
  const Before now = ReadBefore(applied);
  return before.left_spaces != now.left_spaces || before.left_nodes != now.left_nodes ||
         before.left_keys != now.left_keys || before.left_bookmarks != now.left_bookmarks;
}

bool ImportSourceHeldFiles(const base::ListValue& issues) {
  for (const auto& value : issues) {
    const auto* issue = value.GetIfDict();
    const auto* reason = issue ? issue->FindString("reason") : nullptr;
    if (reason && (*reason == "source-session-locked" || *reason == "source-sidebar-locked" ||
                   *reason == "source-bookmarks-locked" || *reason == "source-settings-locked"))
      return true;
  }
  return false;
}

std::vector<std::string> ImportLeftOutSentences(const base::ListValue& issues) {
  const auto& groups = IssueGroups();
  std::vector<size_t> counts(groups.size() + 1, 0);  // the last: anything else
  for (const auto& value : issues) {
    const auto* issue = value.GetIfDict();
    const auto* reason = issue ? issue->FindString("reason") : nullptr;
    if (!reason || reason->starts_with("encrypted-")) continue;
    size_t group = groups.size();
    for (size_t i = 0; i < groups.size() && group == groups.size(); ++i)
      for (const auto known : groups[i].reasons)
        if (*reason == known) group = i;
    if (group == groups.size() && reason->ends_with("-native-tab-store-unverified-total-unknown")) {
      // Said with the session's open tabs.
      for (size_t i = 0; i < groups.size(); ++i)
        if (groups[i].reasons.front() == "missing-session") group = i;
    }
    ++counts[group];
  }
  std::vector<std::string> sentences;
  for (size_t i = 0; i < groups.size(); ++i) {
    if (!counts[i]) continue;
    if (counts[i] == 1 || !groups[i].many) {
      sentences.emplace_back(groups[i].one);
    } else {
      std::string text = groups[i].many;
      base::ReplaceFirstSubstringAfterOffset(&text, 0, "$1", base::NumberToString(counts[i]));
      sentences.push_back(std::move(text));
    }
  }
  if (const size_t other = counts.back()) {
    sentences.push_back(other == 1 ? std::string("1 item is saved in a form Crescent doesn’t read and stays behind.")
                                   : base::NumberToString(other) +
                                         " items are saved in a form Crescent doesn’t read and stay behind.");
  }
  return sentences;
}

}  // namespace crescent
