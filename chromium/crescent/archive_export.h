// Copyright 2026 Crescent Authors. MIT License.
// The Archive in Crescent's export and its import back (port plan later
// backlog: round-trip export/import, "the Archive"). The Archive is Chromium's
// Recently Closed list (crescent/archive_policy.h), which can't be written to,
// so an import keeps the pages it reads in a list of its own
// (kImportedArchivePref) that the Archive panel shows with the live entries
// and restores the same way: into its Space, as a new tab. Pure; tested in
// settings_actions_smoke (ARCHIVE_EXPORT_PASS).
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/strings/string_util.h"
#include "base/uuid.h"
#include "base/values.h"
#include "url/gurl.h"
#include "crescent/url_display.h"

namespace crescent {

// A list of records (below). Registered with the Profile's prefs.
inline constexpr char kImportedArchivePref[] = "crescent.imported_archive";
// An export of a heavy user stays far below this; the cap keeps a hostile file
// from filling the Profile's preferences.
inline constexpr size_t kMaxArchiveRecords = 5000;
// Each record is small, and the whole list is capped, since it lives in the Profile's preferences, which are
// rewritten whenever any preference changes: an address over 8 KiB is no real page; a title over 1 KiB is cut.
// The same limit holds for the whole life of a page address: what the importer takes (browser_import.cc), what a
// pin may keep when it is sent to a phone (native/core/sync kMaxUrl) and what the Archive holds, so that a page the
// import brought can always be given to the Archive when its folder is deleted.
inline constexpr size_t kMaxPageURLBytes = 8192;
inline constexpr size_t kMaxArchiveURLBytes = kMaxPageURLBytes;
inline constexpr size_t kMaxArchiveTitleBytes = 1024;
inline constexpr size_t kMaxArchiveListBytes = 2 * 1024 * 1024;
// How many rows the Archive panel draws at once.
inline constexpr size_t kMaxArchivePanelRows = 200;

// One closed page. `id` is the closed tab's identity (a UUID), so exporting
// and importing again meets the same record; `space` is a Space id (the
// export's own until an import maps it to the Profile's); `reason` is "auto",
// "manual" or empty (an entry that predates the record of it). `quick_window` is true for a page a Quick Window
// closed on its own (crescent/quick_window.cc); records from before that was written, and every page Chromium's own
// closed-tab history holds, are false.
struct ArchiveRecord {
  std::string id, url, title, space, reason;
  int64_t closed_ms = 0;  // milliseconds since the Unix epoch; 0 when unknown
  bool quick_window = false;
  std::string archived_on;  // the other computer the page was open on when it was archived from here (crescent/archive_elsewhere.h); "" for any other

  bool operator==(const ArchiveRecord&) const = default;
};

// Whether an imported page, never opened, is nothing worth keeping when its folder goes: a blank page. Every other
// page is forgotten by the import only once the Archive has it.
// The imported Archive's records of Space `from` go to Space `into` (a deleted Space's, an exported Space's): true when any did.
inline bool RepointArchiveRecords(std::vector<ArchiveRecord>& records, std::string_view from, const std::string& into) {
  bool changed = false;
  for (ArchiveRecord& record : records) {
    if (record.space != from) continue;
    record.space = into;
    changed = true;
  }
  return changed;
}
inline bool IsBlankImportedPage(std::string_view url) { return url.empty() || GURL(url).IsAboutBlank(); }

inline std::optional<ArchiveRecord> ArchiveRecordFromDict(const base::DictValue& dict) {
  const auto text = [&](const char* key) {
    const auto* value = dict.FindString(key);
    return value ? *value : std::string();
  };
  ArchiveRecord record;
  record.id = text("id");
  record.url = text("url");
  record.title = text("title");
  record.space = text("space");
  record.reason = text("reason");
  record.quick_window = dict.FindBool("quickWindow").value_or(false);
  if (std::string on = text("archivedOn"); on.size() <= 64) record.archived_on = std::move(on);
  GURL url(record.url);
  const auto closed = dict.FindDouble("closedMs");
  if (!base::Uuid::ParseLowercase(record.id).is_valid() || record.url.size() > kMaxArchiveURLBytes ||
      !url.is_valid() || (!url.SchemeIsHTTPOrHTTPS() && !url.SchemeIsFile()) || record.space.empty() ||
      record.space.size() > 1024 || (!record.reason.empty() && record.reason != "auto" && record.reason != "manual")) {
    return std::nullopt;
  }
  // A page's address never carries a sign-in: an export made elsewhere may, and it would be shown, opened and
  // exported again as written.
  if (url.has_username() || url.has_password()) {
    url = WithoutUserInfo(url);
    record.url = url.spec();
  }
  // A long title is cut, not a reason to lose the page (the page importer does the same).
  if (record.title.size() > kMaxArchiveTitleBytes)
    record.title = std::string(base::TruncateUTF8ToByteSize(record.title, kMaxArchiveTitleBytes));
  // A time from the future or before 1970 is no time at all.
  if (closed && *closed >= 0 && *closed < 4102444800000.0) record.closed_ms = static_cast<int64_t>(*closed);
  return record;
}

inline base::DictValue ArchiveRecordToDict(const ArchiveRecord& record) {
  base::DictValue dict;
  dict.Set("id", record.id);
  dict.Set("url", record.url);
  dict.Set("title", record.title);
  dict.Set("space", record.space);
  dict.Set("reason", record.reason);
  dict.Set("closedMs", static_cast<double>(record.closed_ms));
  // Written only when true, so an export of pages that no Quick Window closed reads as it always did.
  if (record.quick_window) dict.Set("quickWindow", true);
  if (!record.archived_on.empty()) dict.Set("archivedOn", record.archived_on);
  return dict;
}

// Newest first (records without a time last), equal times in the order given.
inline void SortArchive(std::vector<ArchiveRecord>& records) {
  std::stable_sort(records.begin(), records.end(),
                   [](const ArchiveRecord& a, const ArchiveRecord& b) { return a.closed_ms > b.closed_ms; });
}

// The valid records of a list, each id once (the first), at most the cap.
inline std::vector<ArchiveRecord> ParseArchiveList(const base::ListValue* list) {
  std::vector<ArchiveRecord> records;
  if (!list) return records;
  std::set<std::string> seen;
  size_t bytes = 0;
  for (const auto& value : *list) {
    const auto* dict = value.GetIfDict();
    if (!dict) continue;
    auto record = ArchiveRecordFromDict(*dict);
    if (!record || !seen.insert(record->id).second) continue;
    const size_t size = record->url.size() + record->title.size() + record->space.size() + 128;
    if (records.size() >= kMaxArchiveRecords || bytes + size > kMaxArchiveListBytes) break;
    bytes += size;
    records.push_back(std::move(*record));
  }
  return records;
}

inline base::ListValue ArchiveListToValue(const std::vector<ArchiveRecord>& records) {
  base::ListValue list;
  for (const auto& record : records) list.Append(ArchiveRecordToDict(record));
  return list;
}

// What a list holds once `incoming` joins it: each id once, the record already
// there kept (it may have been edited or its tab restored and closed again
// since), newest first, at most the cap (the oldest go).
inline std::vector<ArchiveRecord> MergeArchive(std::vector<ArchiveRecord> existing,
                                               const std::vector<ArchiveRecord>& incoming) {
  std::set<std::string> have;
  for (const auto& record : existing) have.insert(record.id);
  for (const auto& record : incoming)
    if (have.insert(record.id).second) existing.push_back(record);
  SortArchive(existing);
  if (existing.size() > kMaxArchiveRecords) existing.resize(kMaxArchiveRecords);
  size_t bytes = 0;
  for (size_t i = 0; i < existing.size(); ++i) {
    bytes += existing[i].url.size() + existing[i].title.size() + existing[i].space.size() + 128;
    if (bytes > kMaxArchiveListBytes) {
      existing.resize(i);  // the oldest go
      break;
    }
  }
  return existing;
}

// A list without the record `id`; whether it held one.
inline bool RemoveArchiveRecord(std::vector<ArchiveRecord>& records, std::string_view id) {
  const size_t before = records.size();
  std::erase_if(records, [&](const ArchiveRecord& record) { return record.id == id; });
  return records.size() != before;
}

}  // namespace crescent
