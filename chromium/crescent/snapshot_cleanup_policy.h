// Copyright 2026 Crescent Authors. MIT License.
// When a snapshot file nothing uses goes (issue #345, part 2; docs/page-snapshots.md section 6). Pure, with no Chromium
// types, so that snapshot_cleanup_smoke checks it without a browser.
//
// The rule: a file in a Profile's "Crescent Snapshots/" folder goes only when
//   - nothing refers to it (no tab, pin, Favorite, imported pin, bookmark, closed tab or Archive entry shows its viewer
//     address),
//   - nothing has referred to it for 30 days, counted only over time the browser actually watched, and
//   - the file itself was written at least 30 days ago.
// A file that something refers to again starts its 30 days over. Settings › Advanced › Snapshots' Delete and Delete All
// are not this: they act at once, on what the person chooses.
//
// The "durable note" is the SnapshotCleanupNote below, kept in the Profile's preferences: when each unreferenced file
// was first found so, and how long it has been watched so since. It holds snapshot ids only (random 32-digit hex), no
// address and no title.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/archive_expiry_policy.h"

namespace crescent {

// The grace: unreferenced and unwritten this long before a file goes. The same 30 days the owner chose for the Hub.
inline constexpr int kSnapshotUnusedGraceDays = 30;
inline constexpr int64_t kSnapshotUnusedGraceMs = kSnapshotUnusedGraceDays * kMillisecondsPerDay;

// The browser looks every day it runs (and once at its start).
inline constexpr int64_t kSnapshotCheckPeriodMs = kMillisecondsPerDay;

// A check counts at most this much time since the last one: a computer that slept, or whose clock jumped forward, does
// not make a file look unreferenced for longer than it was watched. About two periods, so that a check a little late
// still counts the whole day.
inline constexpr int64_t kSnapshotMaxCreditMs = 2 * kSnapshotCheckPeriodMs;

// The most watched time a note keeps for one file: a count above it is no count the rule can have made.
inline constexpr int64_t kSnapshotMaxObservedMs = 4 * kSnapshotUnusedGraceMs;

// The Profile preference that holds the note (a dictionary; crescent/archive_views.cc reads and writes it).
inline constexpr char kSnapshotCleanupNotePref[] = "crescent.snapshots.cleanup_note";

// At most this many files are noted, so that the note (kept in the Profile's preferences, which are read whole at startup
// and written whole at each change) stays small: about 100 bytes each, half a megabyte at most. A file that is not noted
// is never deleted (SnapshotCleanupStep), so a Profile with more unused files than this has the first ones this many
// watched, deleted in turn, and the rest taken up as room is made: slower, never unsafe.
inline constexpr size_t kMaxSnapshotNotes = 5000;

struct SnapshotUnusedNote {
  int64_t first_found_ms = 0;  // when a check first found the file unreferenced (never later than that check's time)
  int64_t observed_ms = 0;     // how long the browser has watched it unreferenced since, as the credit rule counts it
  bool operator==(const SnapshotUnusedNote&) const = default;
};

struct SnapshotCleanupNote {
  int64_t last_check_ms = 0;  // 0: none yet
  std::map<std::string, SnapshotUnusedNote> unused;
  bool operator==(const SnapshotCleanupNote&) const = default;
};

// A snapshot file as the folder has it: its id, and when it was last written (milliseconds since the Unix epoch).
struct SnapshotFileFact {
  std::string id;
  int64_t written_ms = 0;
};

// How much time a check at `now_ms` counts as watched, the last having been at `last_check_ms` (0 for none): none at
// the first check, none when the clock went back, otherwise the time since, but at most kSnapshotMaxCreditMs.
inline int64_t SnapshotObservedCredit(int64_t last_check_ms, int64_t now_ms) {
  if (last_check_ms <= 0 || now_ms <= last_check_ms) return 0;
  return std::min(now_ms - last_check_ms, kSnapshotMaxCreditMs);
}

// Whether a file written at `written_ms` is old enough to go at `now_ms`. A file with no time, or written in the
// future, is not.
inline bool SnapshotFileIsOld(int64_t written_ms, int64_t now_ms) {
  return written_ms > 0 && written_ms <= now_ms && now_ms - written_ms >= kSnapshotUnusedGraceMs;
}

// One check at `now_ms`: `files` are the snapshot files the folder holds, `referenced` the ids anything refers to.
// Updates `note` and returns the ids of the files to delete now (each also leaves the note).
//
// The caller must have looked at everything that can refer to a snapshot (see archive_views.cc, ReferencedSnapshots);
// when it could not tell (a window still restoring, the closed-tab history not read), it makes no check at all.
inline std::vector<std::string> SnapshotCleanupStep(SnapshotCleanupNote& note, const std::vector<SnapshotFileFact>& files,
                                                    const std::set<std::string>& referenced, int64_t now_ms) {
  std::vector<std::string> to_delete;
  if (now_ms <= 0) return to_delete;  // an unreadable clock watches nothing
  const int64_t credit = SnapshotObservedCredit(note.last_check_ms, now_ms);
  note.last_check_ms = now_ms;  // also when the clock went back: time counts from here on
  std::set<std::string> present;
  for (const SnapshotFileFact& file : files) present.insert(file.id);
  std::erase_if(note.unused, [&](const auto& item) { return !present.contains(item.first); });
  for (const SnapshotFileFact& file : files) {
    if (referenced.contains(file.id)) {
      note.unused.erase(file.id);
      continue;
    }
    auto found = note.unused.find(file.id);
    if (found == note.unused.end()) {
      if (note.unused.size() >= kMaxSnapshotNotes) continue;  // not watched: never deleted
      note.unused.emplace(file.id, SnapshotUnusedNote{now_ms, 0});
      continue;
    }
    SnapshotUnusedNote& unused = found->second;
    unused.first_found_ms = std::min(unused.first_found_ms, now_ms);
    unused.observed_ms = std::min(unused.observed_ms + credit, kSnapshotMaxObservedMs);
    if (unused.observed_ms >= kSnapshotUnusedGraceMs && SnapshotFileIsOld(file.written_ms, now_ms)) {
      to_delete.push_back(file.id);
      note.unused.erase(found);
    }
  }
  return to_delete;
}

// The id a viewer address shows ("chrome://crescent-snapshot-viewer/<id>", with or without a query or fragment), or
// nothing for any other text. As snapshot_policy.h SnapshotIdOf reads a GURL, and a little wider: a reference counts
// whenever its address looks like one.
inline std::string SnapshotIdInAddress(std::string_view address) {
  constexpr std::string_view kPrefix = "chrome://crescent-snapshot-viewer/";
  if (!address.starts_with(kPrefix)) return std::string();
  address.remove_prefix(kPrefix.size());
  if (address.size() < 32) return std::string();
  for (size_t i = 0; i < 32; ++i) {
    const char c = address[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return std::string();
  }
  if (address.size() > 32 && address[32] != '?' && address[32] != '#' && address[32] != '/') return std::string();
  return std::string(address.substr(0, 32));
}

// Adds the id `address` shows, if it shows one, to `referenced`.
inline void AddSnapshotReference(std::set<std::string>& referenced, std::string_view address) {
  std::string id = SnapshotIdInAddress(address);
  if (!id.empty()) referenced.insert(std::move(id));
}

// ------------------------------------------------------------ What counts as use --

// Where a snapshot's viewer address can be held, by kind. Each list holds addresses as text; the ones that are not a
// viewer address count for nothing. The browser (archive_views.cc ReferencedSnapshots) fills each from where it lives, and
// ReferencedSnapshotIds reads them all: a kind left out of that function is a kind whose files can be deleted while in use.
struct SnapshotReferenceSources {
  std::vector<std::string> open_pages;    // each page the back button of an open tab reaches, in any window of the Profile or of its Incognito windows
  std::vector<std::string> closed_pages;  // each page of every tab the closed-tab history holds (Archive entries, closed windows, groups, splits)
  std::vector<std::string> archive_at;    // the address a pin given to the Archive is recorded at (a tab's data)
  std::vector<std::string> saved_urls;    // a pin's saved address (a tab's data, closed or open)
  std::vector<std::string> kept_pins;     // the saved address a tab that left the pins waits with (a tab's data, closed or open)
  std::vector<std::string> bookmarks;
};

// The ids of every snapshot the sources show.
inline std::set<std::string> ReferencedSnapshotIds(const SnapshotReferenceSources& sources) {
  std::set<std::string> ids;
  for (const auto* kind : {&sources.open_pages, &sources.closed_pages, &sources.archive_at, &sources.saved_urls,
                           &sources.kept_pins, &sources.bookmarks}) {
    for (const std::string& address : *kind) AddSnapshotReference(ids, address);
  }
  return ids;
}

// A tab's session data (a closed tab's `extra_data`, or what the browser writes for an open one) as the three kinds
// of address it can hold. `kept_address` reads the saved address out of the kept pin's own text ("" for none).
inline void AddTabDataSources(SnapshotReferenceSources& sources, const std::map<std::string, std::string>& data,
                              std::string_view saved_url_key, std::string_view kept_pin_key, std::string_view archive_at_key,
                              const std::function<std::string(const std::string&)>& kept_address) {
  if (const auto found = data.find(std::string(archive_at_key)); found != data.end()) sources.archive_at.push_back(found->second);
  if (const auto found = data.find(std::string(saved_url_key)); found != data.end()) sources.saved_urls.push_back(found->second);
  if (const auto found = data.find(std::string(kept_pin_key)); found != data.end() && kept_address)
    sources.kept_pins.push_back(kept_address(found->second));
}

// Whether a window of `window_profile` counts for `profile`: its own windows, and those of its Incognito Profiles (an
// Incognito window reads the folder of the Profile it was opened from, so a snapshot it shows is in use). Compared as
// identities; nothing is dereferenced.
inline bool WindowCountsForProfile(const void* window_profile, const void* profile, const std::vector<const void*>& incognito) {
  if (!window_profile || !profile) return false;
  if (window_profile == profile) return true;
  return std::find(incognito.begin(), incognito.end(), window_profile) != incognito.end();
}

// ------------------------------------------------------------ The durable note --

// The note as plain values, which is what the preference holds (a dictionary of numbers: crescent/archive_views.cc turns a
// dictionary into this and back). Times are numbers as JSON has them; a number may be missing or wrong.
struct PlainNoteItem {
  std::string id;
  std::optional<double> first, seen;
};
struct PlainNote {
  std::optional<double> last_check;
  std::vector<PlainNoteItem> items;
};

inline constexpr double kNoteTimeLimit = 4102444800000.0;  // the year 2100: a later time is no time

// What a preference holds, read back under rules: a first-found time must be a moment after 1970 and before
// 2100, the watched time at most kSnapshotMaxObservedMs (and may be 0); an item needs a snapshot id and both times; there are at most kMaxSnapshotNotes items. Anything
// else is dropped: a dropped item is only a file watched again from the start, never one deleted early.
inline SnapshotCleanupNote NoteFromPlain(const PlainNote& plain) {
  SnapshotCleanupNote note;
  if (plain.last_check && *plain.last_check > 0 && *plain.last_check < kNoteTimeLimit)
    note.last_check_ms = static_cast<int64_t>(*plain.last_check);
  for (const PlainNoteItem& item : plain.items) {
    if (note.unused.size() >= kMaxSnapshotNotes) break;
    if (item.id.size() != 32 || !item.first || !item.seen) continue;
    bool hex = true;
    for (const char c : item.id) hex = hex && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    if (!hex) continue;
    if (!(*item.first > 0) || *item.first >= kNoteTimeLimit || !(*item.seen >= 0) ||
        *item.seen > static_cast<double>(kSnapshotMaxObservedMs))
      continue;
    note.unused[item.id] = {static_cast<int64_t>(*item.first), static_cast<int64_t>(*item.seen)};
  }
  return note;
}

inline PlainNote NoteToPlain(const SnapshotCleanupNote& note) {
  PlainNote plain;
  plain.last_check = static_cast<double>(note.last_check_ms);
  for (const auto& [id, one] : note.unused)
    plain.items.push_back({id, static_cast<double>(one.first_found_ms), static_cast<double>(one.observed_ms)});
  return plain;
}

}  // namespace crescent
