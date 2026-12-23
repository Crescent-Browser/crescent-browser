// Copyright 2026 Crescent Authors. MIT License.
// Visual import review, part 1 (port plan later backlog; the Crest study's
// spaces-look scan, 5.2). Before an import is saved, the import sheet lists
// each source Space as the person can untick it, beside the Crescent sidebar
// it becomes, and says in words what stays behind. What is left out is not
// stored: the saved library holds only what came, and lists what was left
// out so the next import from the same source leaves it out again by
// default. Pure (no Profile or UI); tested in browser_import_smoke
// (--review, IMPORT_REVIEW_PASS).
#pragma once

#include <array>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"

namespace crescent {

// The stored library's record of what the person left out, by id:
// {"spaces": [...], "nodes": [...], "bookmarks": bool}.
inline constexpr char kImportLeftOutKey[] = "left_out";

// The key two pages are the same page by, as history matches them: the URL
// without its fragment (scheme and host in lower case, as URLs are read).
// Empty for an address that doesn't parse.
std::string ImportUrlKey(std::string_view url);

enum class ImportRowKind { kFolder, kSplit, kPage };

enum class ImportRowState {
  kNew,             // comes; can be unticked
  kDuplicate,       // the same page is already there: unticked
  kLeftOutBefore,   // left out at the last import from this source: unticked
  kImported,        // brought by an earlier import: stays, can't be unticked
  kHoldsImported,   // a folder or split now holding pages an earlier import brought: stays
  kRemovedEarlier,  // brought earlier and removed in Crescent since: stays removed
};

struct ImportReviewRow {
  std::string id, parent_id;
  size_t depth = 0;  // under the Space (or Favorites) top level
  ImportRowKind kind = ImportRowKind::kPage;
  std::string title, url, emoji;
  // A page Crescent can't open (an internal page, a container tab) doesn't
  // become a pin or a tab: a pinned one is a greyed row.
  bool openable = true;
  ImportRowState state = ImportRowState::kNew;
};

struct ImportReviewSpace {
  std::string id, name, icon, color, color2;
  // The source's own look (a Crescent export's), when it has one: what "as it came" is.
  base::DictValue look;
  bool imported = false;         // made by an earlier import: always kept
  bool left_out_before = false;  // left out at the last import: unticked
  std::vector<ImportReviewRow> pinned;  // pins, folders and split views
  std::vector<ImportReviewRow> today;   // open tabs
};

struct ImportReview {
  std::vector<ImportReviewRow> favorites;
  std::vector<ImportReviewSpace> spaces;
  size_t bookmarks = 0;  // bookmarked pages
  bool bookmarks_left_out_before = false;
  // What stays behind whatever the person ticks, in sentences.
  std::vector<std::string> left_out;
};

// The review of `library` (one source Profile, as parsed) going into
// `stored` (the library an earlier import from the same source saved, or
// empty for a new Profile). Rows keep the source's order.
ImportReview BuildImportReview(const base::DictValue& library, const base::DictValue& stored);

// The colours the review offers a Space that comes: Afterglow's presets (the same
// ids as themes.h; settings_actions_smoke checks they match).
inline constexpr std::array<std::string_view, 6> kImportLookPresets = {"sage", "dusk", "tide", "rose", "graphite", "aurora"};
inline bool IsImportLookPreset(std::string_view id) {
  for (const auto preset : kImportLookPresets)
    if (preset == id) return true;
  return false;
}

// What the person leaves out, and the look each Space comes with.
struct ImportChoices {
  std::set<std::string> spaces;  // Space ids
  std::set<std::string> nodes;   // node ids; a folder or split takes what it holds
  bool bookmarks = true;         // false: no bookmarks come
  // Space id -> a colour (kImportLookPresets) the Space is made with, in
  // place of the one it came with. Missing: as it came. A Space an earlier
  // import made keeps what it has.
  std::map<std::string, std::string> looks;
};

// Unticked to begin with: duplicates and what was left out last time.
ImportChoices DefaultImportChoices(const ImportReview& review);

// The rows that come with `choices`: not left out, and neither is the folder
// or split holding them (nor, for a Space's rows, their Space). Rows brought
// earlier always stay, with the folders now holding them; rows removed in
// Crescent since stay removed, and so does what is new inside them.
std::set<std::string> ImportRowsThatCome(const ImportReview& review, const ImportChoices& choices);

// `library` without what `choices` leave out (only what isn't already in
// `stored` can be left out), recording the choices under kImportLeftOutKey:
// the ids, and what the items are (a page's address, a folder's name) for
// sources whose ids change from one reading to the next, as a browser's
// session ids do. What an earlier record held that this reading doesn't have
// is kept in it. Exactly the rows ImportRowsThatCome says come are kept, with
// the bookmarks when they're ticked and what `stored` holds.
// Favorites and bookmarks are kept in the first Space for storage; when that
// Space is left out they move to the first Space that comes. Empty when no
// Space would come, or the result isn't a valid library.
base::DictValue ApplyImportChoices(const base::DictValue& library, const base::DictValue& stored,
                                   const ImportChoices& choices);

// Whether what `applied` (from ApplyImportChoices) leaves out differs from
// the record the stored library keeps: a left-out folder ticked this time, or
// an item unticked. A stored library without a record left nothing out.
bool ImportLeftOutChanged(const base::DictValue& stored, const base::DictValue& applied);

// A Profile's issues as sentences, one per kind with its count, in a fixed
// order. Issues other notes already cover (encrypted files) are left out.
std::vector<std::string> ImportLeftOutSentences(const base::ListValue& issues);
// Whether some of the source's files weren't read because the running browser
// held them (Windows): quitting it and reading again brings more.
bool ImportSourceHeldFiles(const base::ListValue& issues);

}  // namespace crescent
