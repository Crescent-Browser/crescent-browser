// Copyright 2026 Crescent Authors. MIT License.
// When a snapshot file nothing uses goes (crescent/snapshot_cleanup_policy.h), checked without a browser. Prints
// "SNAPSHOT_CLEANUP_PASS <n>" and exits 0 when every check holds.
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/snapshot_cleanup_policy.h"

namespace {

int g_checks = 0, g_failures = 0;
#define EXPECT(x)                                                    \
  do {                                                               \
    ++g_checks;                                                      \
    if (!(x)) {                                                      \
      ++g_failures;                                                  \
      std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n';   \
    }                                                                \
  } while (0)

using crescent::SnapshotCleanupNote;
using crescent::SnapshotCleanupStep;
using crescent::SnapshotFileFact;

constexpr int64_t kDay = crescent::kMillisecondsPerDay;
constexpr int64_t kHour = kDay / 24;
constexpr int64_t kStart = 1796860800000;  // 2026-12-10

const std::string& kA = *new std::string("0123456789abcdef0123456789abcdef");  // never destroyed: no exit-time destructor
const std::string& kB = *new std::string("fedcba9876543210fedcba9876543210");  // never destroyed: no exit-time destructor
const std::string& kC = *new std::string("00000000000000000000000000000001");  // never destroyed: no exit-time destructor

SnapshotFileFact File(const std::string& id, int64_t written_ms) { return {id, written_ms}; }
bool Has(const std::vector<std::string>& ids, const std::string& id) {
  for (const auto& one : ids)
    if (one == id) return true;
  return false;
}

// Checks once a day for `days` days from `from`, with `referenced` the whole time; the ids that went, with the day each went on.
// A file that goes is gone from the folder from then on.
std::vector<std::pair<std::string, int>> RunDaily(SnapshotCleanupNote& note, std::vector<SnapshotFileFact> files,
                                                  const std::set<std::string>& referenced, int64_t from, int days) {
  std::vector<std::pair<std::string, int>> gone;
  for (int day = 0; day <= days; ++day) {
    for (const auto& id : SnapshotCleanupStep(note, files, referenced, from + day * kDay)) {
      gone.emplace_back(id, day);
      std::erase_if(files, [&](const SnapshotFileFact& file) { return file.id == id; });
    }
  }
  return gone;
}

void Constants() {
  EXPECT(crescent::kSnapshotUnusedGraceDays == 30);
  EXPECT(crescent::kSnapshotUnusedGraceMs == 30 * kDay);
  EXPECT(crescent::kSnapshotCheckPeriodMs == kDay);
  EXPECT(crescent::kSnapshotMaxCreditMs == 2 * kDay);
  EXPECT(crescent::kMaxSnapshotNotes == 5000);
  EXPECT(crescent::kSnapshotMaxObservedMs == 120 * kDay);
}

void Credit() {
  using crescent::SnapshotObservedCredit;
  EXPECT(SnapshotObservedCredit(0, kStart) == 0);                 // the first check watched nothing yet
  EXPECT(SnapshotObservedCredit(kStart, kStart + kHour) == kHour);  // a short stay counts as it was
  EXPECT(SnapshotObservedCredit(kStart, kStart + kDay) == kDay);
  EXPECT(SnapshotObservedCredit(kStart, kStart + 2 * kDay) == 2 * kDay);
  EXPECT(SnapshotObservedCredit(kStart, kStart + 3 * kDay) == 2 * kDay);       // at most two periods
  EXPECT(SnapshotObservedCredit(kStart, kStart + 400 * kDay) == 2 * kDay);     // the clock jumped forward
  EXPECT(SnapshotObservedCredit(kStart, kStart) == 0);
  EXPECT(SnapshotObservedCredit(kStart, kStart - kDay) == 0);                  // the clock went back
  EXPECT(SnapshotObservedCredit(kStart, kStart - 400 * kDay) == 0);
}

void NeverReferenced() {
  // A file written long ago that nothing ever refers to: found on day 0, goes on day 30 and not before.
  SnapshotCleanupNote note;
  const std::vector<SnapshotFileFact> files = {File(kA, kStart - 200 * kDay)};
  EXPECT(SnapshotCleanupStep(note, files, {}, kStart).empty());
  EXPECT(note.unused.size() == 1 && note.unused.at(kA).first_found_ms == kStart && note.unused.at(kA).observed_ms == 0);
  for (int day = 1; day <= 29; ++day) EXPECT(SnapshotCleanupStep(note, files, {}, kStart + day * kDay).empty());
  EXPECT(note.unused.at(kA).observed_ms == 29 * kDay);
  EXPECT(note.unused.at(kA).first_found_ms == kStart);  // kept from the first finding
  const auto gone = SnapshotCleanupStep(note, files, {}, kStart + 30 * kDay);
  EXPECT(gone.size() == 1 && gone[0] == kA);
  EXPECT(note.unused.empty());  // gone from the note too
  // The folder no longer has it: nothing more to say.
  EXPECT(SnapshotCleanupStep(note, {}, {}, kStart + 31 * kDay).empty());
}

void ReferencedAgain() {
  // 20 days unreferenced, then a tab shows it for a day, then nothing: the 30 days start over.
  SnapshotCleanupNote note;
  const std::vector<SnapshotFileFact> files = {File(kA, kStart - 200 * kDay)};
  for (int day = 0; day <= 20; ++day) EXPECT(SnapshotCleanupStep(note, files, {}, kStart + day * kDay).empty());
  EXPECT(note.unused.at(kA).observed_ms == 20 * kDay);
  EXPECT(SnapshotCleanupStep(note, files, {kA}, kStart + 21 * kDay).empty());
  EXPECT(note.unused.empty());  // the note is gone while it is referenced
  // Unreferenced again from day 22: found anew then; not deleted at day 30 or 50, deleted 30 days after day 22.
  for (int day = 22; day < 52; ++day) EXPECT(SnapshotCleanupStep(note, files, {}, kStart + day * kDay).empty());
  EXPECT(note.unused.at(kA).first_found_ms == kStart + 22 * kDay);
  EXPECT(note.unused.at(kA).observed_ms == 29 * kDay);
  const auto gone = SnapshotCleanupStep(note, files, {}, kStart + 52 * kDay);
  EXPECT(gone.size() == 1 && gone[0] == kA);
}

void InUseByAPinAndAnArchiveEntry() {
  // Three files: A shown by a pin, B shown by an Archive entry, C by nothing; all written long ago. C goes at 30 days,
  // A and B never, for as long as those things refer to them.
  SnapshotCleanupNote note;
  const std::vector<SnapshotFileFact> files = {File(kA, kStart - 300 * kDay), File(kB, kStart - 300 * kDay),
                                               File(kC, kStart - 300 * kDay)};
  std::set<std::string> referenced;
  crescent::AddSnapshotReference(referenced, "chrome://crescent-snapshot-viewer/" + kA + "?live=https%3A%2F%2Fexample.com%2Fa");  // a pin's address
  crescent::AddSnapshotReference(referenced, "chrome://crescent-snapshot-viewer/" + kB);  // an Archive entry's page
  crescent::AddSnapshotReference(referenced, "https://example.com/");                       // not a saved page
  EXPECT(referenced == std::set<std::string>({kA, kB}));
  const auto gone = RunDaily(note, files, referenced, kStart, 400);
  EXPECT(gone.size() == 1 && gone[0].first == kC && gone[0].second == 30);
  EXPECT(note.unused.empty());
  // The Archive entry expires on day 400 and nothing else refers to B: B goes 30 days later, A (the pin) stays.
  referenced = {kA};
  const std::vector<SnapshotFileFact> left = {File(kA, kStart - 300 * kDay), File(kB, kStart - 300 * kDay)};
  const auto later = RunDaily(note, left, referenced, kStart + 401 * kDay, 40);
  EXPECT(later.size() == 1 && later[0].first == kB && later[0].second == 30);
}

void WrittenRecently() {
  // A file written 5 days before the first check: unreferenced for 30 days it still waits for being 30 days old
  // (a clock set back and forward again can make observed time exceed real time; the file's own time does not lie).
  SnapshotCleanupNote note;
  const std::vector<SnapshotFileFact> fresh = {File(kA, kStart - 5 * kDay)};
  const auto gone = RunDaily(note, fresh, {}, kStart, 40);
  EXPECT(gone.size() == 1 && gone[0].first == kA);
  EXPECT(gone[0].second == 30);  // 5 + 30 days old by then: both rules hold
  // Written the very day it is found: not a day earlier than 30 days after.
  SnapshotCleanupNote note2;
  const std::vector<SnapshotFileFact> today = {File(kA, kStart)};
  EXPECT(RunDaily(note2, today, {}, kStart, 29).empty());
  EXPECT(Has(SnapshotCleanupStep(note2, today, {}, kStart + 30 * kDay), kA));
  // A file written 29 days and 23 hours before a check that has watched it 40 days: kept at that check.
  SnapshotCleanupNote note3;
  note3.last_check_ms = kStart;
  note3.unused[kA] = {kStart - 40 * kDay, 40 * kDay};
  EXPECT(SnapshotCleanupStep(note3, {File(kA, kStart + kDay - (29 * kDay + 23 * kHour))}, {}, kStart + kDay).empty());
  EXPECT(note3.unused.contains(kA));
  // ... and a file written exactly 30 days before goes.
  SnapshotCleanupNote note4;
  note4.last_check_ms = kStart;
  note4.unused[kA] = {kStart - 40 * kDay, 40 * kDay};
  EXPECT(Has(SnapshotCleanupStep(note4, {File(kA, kStart + kDay - 30 * kDay)}, {}, kStart + kDay), kA));
  // A file with no time, or written in the future, is never deleted.
  SnapshotCleanupNote note5;
  note5.last_check_ms = kStart;
  note5.unused[kA] = {kStart - 40 * kDay, 40 * kDay};
  note5.unused[kB] = {kStart - 40 * kDay, 40 * kDay};
  note5.unused[kC] = {kStart - 40 * kDay, 40 * kDay};
  EXPECT(SnapshotCleanupStep(note5, {File(kA, 0), File(kB, kStart + 10 * kDay), File(kC, kStart + 400 * kDay)}, {}, kStart + kDay).empty());
  EXPECT(note5.unused.size() == 3);
}

void TheClockMovedBack() {
  // 10 days watched; the clock then goes back 100 days: that check counts nothing and the note carries on from there.
  SnapshotCleanupNote note;
  const std::vector<SnapshotFileFact> files = {File(kA, kStart - 300 * kDay)};
  for (int day = 0; day <= 10; ++day) SnapshotCleanupStep(note, files, {}, kStart + day * kDay);
  EXPECT(note.unused.at(kA).observed_ms == 10 * kDay);
  const int64_t back = kStart - 100 * kDay;
  EXPECT(SnapshotCleanupStep(note, files, {}, back).empty());
  EXPECT(note.unused.at(kA).observed_ms == 10 * kDay);   // nothing lost, nothing gained
  EXPECT(note.unused.at(kA).first_found_ms == back);     // never a finding "in the future"
  EXPECT(note.last_check_ms == back);
  // From there, days count as they come: 19 more days is 29, the 20th makes 30.
  for (int day = 1; day <= 19; ++day) EXPECT(SnapshotCleanupStep(note, files, {}, back + day * kDay).empty());
  EXPECT(Has(SnapshotCleanupStep(note, files, {}, back + 20 * kDay), kA));
  // A clock that is wrong and back does not delete a file that was never watched.
  SnapshotCleanupNote fresh;
  EXPECT(SnapshotCleanupStep(fresh, files, {}, back).empty() && fresh.unused.size() == 1);
  EXPECT(SnapshotCleanupStep(fresh, files, {}, back - 3 * kDay).empty() && fresh.unused.at(kA).observed_ms == 0);
}

void TheClockJumpedForward() {
  // A year passes in one step (the clock was set forward, or the computer slept): it counts two days, not 365.
  SnapshotCleanupNote note;
  const std::vector<SnapshotFileFact> files = {File(kA, kStart - 300 * kDay)};
  SnapshotCleanupStep(note, files, {}, kStart);
  EXPECT(SnapshotCleanupStep(note, files, {}, kStart + 365 * kDay).empty());
  EXPECT(note.unused.at(kA).observed_ms == 2 * kDay);
  // A computer used one hour every three days is watched two days of every three: 15 checks to reach 30 days.
  SnapshotCleanupNote rare;
  int64_t at = kStart;
  SnapshotCleanupStep(rare, files, {}, at);
  int checks = 0;
  while (true) {
    at += 3 * kDay;
    ++checks;
    if (!SnapshotCleanupStep(rare, files, {}, at).empty() || checks > 100) break;
  }
  EXPECT(checks == 15);
  // Checks closer than a day count the time between them and no more: 48 checks of 30 minutes make one day.
  SnapshotCleanupNote often;
  SnapshotCleanupStep(often, files, {}, kStart);
  for (int i = 1; i <= 48; ++i) SnapshotCleanupStep(often, files, {}, kStart + i * (kHour / 2));
  EXPECT(often.unused.at(kA).observed_ms == kDay);
  // An unreadable clock watches nothing and changes nothing.
  SnapshotCleanupNote before = often;
  EXPECT(SnapshotCleanupStep(often, files, {}, 0).empty());
  EXPECT(often == before);
}

void NotesTidy() {
  // A file that is gone from the folder leaves the note; one that is referenced is never noted; others are untouched.
  SnapshotCleanupNote note;
  note.last_check_ms = kStart;
  note.unused[kA] = {kStart - 5 * kDay, 5 * kDay};
  note.unused[kB] = {kStart - 5 * kDay, 5 * kDay};
  EXPECT(SnapshotCleanupStep(note, {File(kB, kStart - 100 * kDay), File(kC, kStart - 100 * kDay)}, {kC}, kStart + kDay).empty());
  EXPECT(!note.unused.contains(kA));
  EXPECT(note.unused.contains(kB) && note.unused.at(kB).observed_ms == 6 * kDay);
  EXPECT(!note.unused.contains(kC));
}

void Addresses() {
  using crescent::SnapshotIdInAddress;
  const std::string viewer = "chrome://crescent-snapshot-viewer/";
  EXPECT(SnapshotIdInAddress(viewer + kA) == kA);
  EXPECT(SnapshotIdInAddress(viewer + kA + "?live=https%3A%2F%2Fexample.com%2F") == kA);
  EXPECT(SnapshotIdInAddress(viewer + kA + "#x") == kA);
  EXPECT(SnapshotIdInAddress(viewer + kA + "/") == kA);
  EXPECT(SnapshotIdInAddress(viewer + kA.substr(1)).empty());                   // 31 digits
  EXPECT(SnapshotIdInAddress(viewer + kA + "0").empty());                       // 33 digits
  EXPECT(SnapshotIdInAddress(viewer + "0123456789ABCDEF0123456789abcdef").empty());  // upper case is no id
  EXPECT(SnapshotIdInAddress(viewer + "0123456789abcdef0123456789abcdeg").empty());
  EXPECT(SnapshotIdInAddress(viewer).empty());
  EXPECT(SnapshotIdInAddress("").empty());
  EXPECT(SnapshotIdInAddress("https://example.com/" + kA).empty());
  EXPECT(SnapshotIdInAddress("chrome-untrusted://crescent-snapshot/" + kA).empty());  // the framed file, not a tab
  EXPECT(SnapshotIdInAddress("chrome://crescent-start/" + kA).empty());
  EXPECT(SnapshotIdInAddress("https://example.com/?u=chrome://crescent-snapshot-viewer/" + kA).empty());
}

// A 32-digit lower-case hex id made from a number, as the snapshot store makes ids (random, here counted).
std::string IdOf(int n) {
  constexpr std::string_view digits = "0123456789abcdef";
  std::string id(32, '0');
  for (int i = 31; i >= 20 && n > 0; --i, n /= 16) id[i] = digits[n % 16];
  id[0] = 'e';  // never the all-zero id
  return id;
}

void TheNoteIsFull() {
  // 5000 files are noted and watched; a 5001st, ancient and unused too, is not noted and so never goes while the note is full.
  SnapshotCleanupNote note;
  std::vector<SnapshotFileFact> files;
  for (size_t i = 0; i < crescent::kMaxSnapshotNotes; ++i) files.push_back(File(IdOf(static_cast<int>(i)), kStart - 300 * kDay));
  const std::string extra = IdOf(70000);
  files.push_back(File(extra, kStart - 300 * kDay));
  EXPECT(SnapshotCleanupStep(note, files, {}, kStart).empty());
  EXPECT(note.unused.size() == crescent::kMaxSnapshotNotes);
  EXPECT(!note.unused.contains(extra));  // not watched
  // Day by day: the extra file is never deleted before it was watched for its 30 days, and a full note never grows.
  std::vector<std::string> gone_at_30;
  for (int day = 1; day <= 29; ++day) {
    EXPECT(SnapshotCleanupStep(note, files, {}, kStart + day * kDay).empty());
    EXPECT(note.unused.size() == crescent::kMaxSnapshotNotes && !note.unused.contains(extra));
  }
  gone_at_30 = SnapshotCleanupStep(note, files, {}, kStart + 30 * kDay);
  EXPECT(gone_at_30.size() == crescent::kMaxSnapshotNotes);  // the 5000 watched files, not the extra one
  EXPECT(!Has(gone_at_30, extra));
  // The room that made is taken up at once (the extra file is later in the folder than the ones that went): watched from
  // then on, so it goes 30 days later and not before.
  EXPECT(note.unused.contains(extra) && note.unused.at(extra).first_found_ms == kStart + 30 * kDay);
  const std::vector<SnapshotFileFact> left = {File(extra, kStart - 300 * kDay)};
  for (int day = 31; day <= 59; ++day) EXPECT(SnapshotCleanupStep(note, left, {}, kStart + day * kDay).empty());
  EXPECT(Has(SnapshotCleanupStep(note, left, {}, kStart + 60 * kDay), extra));
  // A note that is full of files still in the folder, all referenced, makes room: referenced files leave the note.
  SnapshotCleanupNote full;
  std::set<std::string> referenced;
  std::vector<SnapshotFileFact> many;
  for (size_t i = 0; i < crescent::kMaxSnapshotNotes + 10; ++i) many.push_back(File(IdOf(static_cast<int>(i)), kStart - 300 * kDay));
  SnapshotCleanupStep(full, many, {}, kStart);
  EXPECT(full.unused.size() == crescent::kMaxSnapshotNotes);
  for (const auto& file : many) referenced.insert(file.id);
  EXPECT(SnapshotCleanupStep(full, many, referenced, kStart + kDay).empty() && full.unused.empty());
}

// --- What counts as use: each source on its own ---

std::string Viewer(const std::string& id, const std::string& live = "") {
  return "chrome://crescent-snapshot-viewer/" + id + (live.empty() ? "" : "?live=" + live);
}

void EachSourceAlone() {
  using crescent::SnapshotReferenceSources;
  using Member = std::vector<std::string> SnapshotReferenceSources::*;
  const std::vector<std::pair<const char*, Member>> kinds = {
      {"open_pages", &SnapshotReferenceSources::open_pages},     {"closed_pages", &SnapshotReferenceSources::closed_pages},
      {"archive_at", &SnapshotReferenceSources::archive_at},     {"saved_urls", &SnapshotReferenceSources::saved_urls},
      {"kept_pins", &SnapshotReferenceSources::kept_pins},       {"bookmarks", &SnapshotReferenceSources::bookmarks}};
  EXPECT(kinds.size() == 6);  // the struct's every member: a new kind is added here with its test
  EXPECT(crescent::ReferencedSnapshotIds({}).empty());
  for (const auto& [name, member] : kinds) {
    SnapshotReferenceSources only;
    (only.*member).push_back(Viewer(kA));
    EXPECT(crescent::ReferencedSnapshotIds(only) == std::set<std::string>({kA}));
    // With a query, and next to addresses that are no saved page.
    SnapshotReferenceSources mixed;
    (mixed.*member).push_back("https://example.com/");
    (mixed.*member).push_back(Viewer(kB, "https%3A%2F%2Fexample.com%2F"));
    (mixed.*member).push_back("chrome://newtab/");
    (mixed.*member).push_back("");
    EXPECT(crescent::ReferencedSnapshotIds(mixed) == std::set<std::string>({kB}));
    // Not another kind's: a source puts its ids in, and the others stay out.
    SnapshotReferenceSources none;
    (none.*member).push_back("https://example.com/");
    EXPECT(crescent::ReferencedSnapshotIds(none).empty());
    (void)name;
  }
  // All together: each id once.
  SnapshotReferenceSources all;
  all.open_pages = {Viewer(kA)};
  all.closed_pages = {Viewer(kB)};
  all.bookmarks = {Viewer(kC), Viewer(kA)};
  EXPECT(crescent::ReferencedSnapshotIds(all) == std::set<std::string>({kA, kB, kC}));
}

// The address of a kept pin's text as the browser reads it (ReadKeptPin): a stand-in that reads {"url":"..."}.
std::string FakeKeptAddress(const std::string& text) {
  const std::string key = "{\"url\":\"";
  if (!text.starts_with(key) || !text.ends_with("\"}")) return std::string();
  return text.substr(key.size(), text.size() - key.size() - 2);
}

void TabData() {
  using crescent::AddTabDataSources;
  using crescent::SnapshotReferenceSources;
  const std::string at_key = "crescent.archive_at.v1", saved_key = "crescent.saved_url.v1", kept_key = "crescent.kept_pin.v1";
  const auto read = [&](const std::map<std::string, std::string>& data) {
    SnapshotReferenceSources sources;
    AddTabDataSources(sources, data, saved_key, kept_key, at_key, FakeKeptAddress);
    return sources;
  };
  // Each key of a tab's data alone.
  EXPECT(crescent::ReferencedSnapshotIds(read({{saved_key, Viewer(kA)}})) == std::set<std::string>({kA}));
  EXPECT(crescent::ReferencedSnapshotIds(read({{kept_key, "{\"url\":\"" + Viewer(kB) + "\"}"}})) == std::set<std::string>({kB}));
  EXPECT(crescent::ReferencedSnapshotIds(read({{at_key, Viewer(kC)}})) == std::set<std::string>({kC}));
  // And in the lists the sources have.
  EXPECT(read({{saved_key, Viewer(kA)}}).saved_urls == std::vector<std::string>({Viewer(kA)}));
  EXPECT(read({{kept_key, "{\"url\":\"" + Viewer(kB) + "\"}"}}).kept_pins == std::vector<std::string>({Viewer(kB)}));
  EXPECT(read({{at_key, Viewer(kC)}}).archive_at == std::vector<std::string>({Viewer(kC)}));
  // All three on one tab; other keys count for nothing; a missing key adds nothing.
  const auto three = read({{saved_key, Viewer(kA)}, {kept_key, "{\"url\":\"" + Viewer(kB) + "\"}"}, {at_key, Viewer(kC)},
                           {"crescent.space_id.v1", Viewer(kA.substr(0, 31) + "e")}, {"crescent.pin_name.v1", Viewer(kB.substr(0, 31) + "e")}});
  EXPECT(crescent::ReferencedSnapshotIds(three) == std::set<std::string>({kA, kB, kC}));
  EXPECT(crescent::ReferencedSnapshotIds(read({})).empty());
  EXPECT(crescent::ReferencedSnapshotIds(read({{"crescent.space_id.v1", Viewer(kA)}})).empty());
  // A kept pin with a page that is no saved page, or text that is no pin: nothing.
  EXPECT(crescent::ReferencedSnapshotIds(read({{kept_key, "{\"url\":\"https://example.com/\"}"}})).empty());
  EXPECT(crescent::ReferencedSnapshotIds(read({{kept_key, ""}})).empty());
  EXPECT(crescent::ReferencedSnapshotIds(read({{kept_key, "not json"}})).empty());
  // No reader for the kept pin: nothing is read from it, the other two are.
  SnapshotReferenceSources unread;
  AddTabDataSources(unread, {{kept_key, "{\"url\":\"" + Viewer(kB) + "\"}"}, {saved_key, Viewer(kA)}}, saved_key, kept_key, at_key, {});
  EXPECT(crescent::ReferencedSnapshotIds(unread) == std::set<std::string>({kA}));
  // Several tabs add up.
  SnapshotReferenceSources tabs;
  AddTabDataSources(tabs, {{saved_key, Viewer(kA)}}, saved_key, kept_key, at_key, FakeKeptAddress);
  AddTabDataSources(tabs, {{saved_key, Viewer(kB)}}, saved_key, kept_key, at_key, FakeKeptAddress);
  EXPECT(crescent::ReferencedSnapshotIds(tabs) == std::set<std::string>({kA, kB}));
}

void Incognito() {
  using crescent::WindowCountsForProfile;
  int profile = 0, incognito_one = 0, incognito_two = 0, other = 0;
  const std::vector<const void*> both = {&incognito_one, &incognito_two};
  EXPECT(WindowCountsForProfile(&profile, &profile, both));      // its own windows
  EXPECT(WindowCountsForProfile(&profile, &profile, {}));
  EXPECT(WindowCountsForProfile(&incognito_one, &profile, both));  // an Incognito window of it
  EXPECT(WindowCountsForProfile(&incognito_two, &profile, both));
  EXPECT(!WindowCountsForProfile(&other, &profile, both));         // another Profile's
  EXPECT(!WindowCountsForProfile(&incognito_one, &profile, {}));   // an Incognito window of nobody it knows
  EXPECT(!WindowCountsForProfile(&incognito_one, &profile, {&incognito_two}));
  EXPECT(!WindowCountsForProfile(nullptr, &profile, both));
  EXPECT(!WindowCountsForProfile(&profile, nullptr, both));
  EXPECT(!WindowCountsForProfile(nullptr, nullptr, {}));
  // An Incognito window that shows a snapshot keeps it: its pages, read as open pages, are in use.
  crescent::SnapshotReferenceSources sources;
  if (WindowCountsForProfile(&incognito_one, &profile, both)) sources.open_pages.push_back(Viewer(kA));
  EXPECT(crescent::ReferencedSnapshotIds(sources) == std::set<std::string>({kA}));
}

void NoteRoundTrip() {
  using crescent::NoteFromPlain;
  using crescent::NoteToPlain;
  using crescent::PlainNote;
  using crescent::PlainNoteItem;
  // What is written reads back as it was.
  SnapshotCleanupNote note;
  note.last_check_ms = kStart;
  note.unused[kA] = {kStart - 5 * kDay, 5 * kDay};
  note.unused[kB] = {kStart - 40 * kDay, 0};
  note.unused[kC] = {kStart - 100 * kDay, crescent::kSnapshotMaxObservedMs};
  EXPECT(NoteFromPlain(NoteToPlain(note)) == note);
  EXPECT(NoteFromPlain(NoteToPlain(SnapshotCleanupNote{})) == SnapshotCleanupNote{});
  const PlainNote written = NoteToPlain(note);
  EXPECT(written.last_check == static_cast<double>(kStart) && written.items.size() == 3);
  // Through the doubles a JSON file keeps (a time in milliseconds is exact in a double).
  EXPECT(NoteFromPlain(NoteToPlain(note)).unused.at(kA).first_found_ms == kStart - 5 * kDay);

  const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
  const double limit = crescent::kNoteTimeLimit;
  const double time = static_cast<double>(kStart);
  // The last check: missing, zero, negative, not a number, infinite, past 2100: none.
  for (const std::optional<double> bad : {std::optional<double>(), std::optional<double>(0), std::optional<double>(-1),
                                          std::optional<double>(nan), std::optional<double>(inf), std::optional<double>(-inf),
                                          std::optional<double>(limit), std::optional<double>(limit * 2)}) {
    EXPECT(NoteFromPlain({bad, {}}).last_check_ms == 0);
  }
  EXPECT(NoteFromPlain({std::optional<double>(1), {}}).last_check_ms == 1);
  EXPECT(NoteFromPlain({std::optional<double>(limit - 1), {}}).last_check_ms == static_cast<int64_t>(limit - 1));
  // An item is read only when it is whole and its numbers are sane.
  const auto read = [&](PlainNoteItem item) { return NoteFromPlain({time, {item}}).unused.size(); };
  EXPECT(read({kA, time, 5.0}) == 1);
  EXPECT(read({kA, time, 0.0}) == 1);                                  // watched for no time yet
  EXPECT(read({kA, time, static_cast<double>(crescent::kSnapshotMaxObservedMs)}) == 1);
  EXPECT(read({kA, time, static_cast<double>(crescent::kSnapshotMaxObservedMs) + 1}) == 0);  // more than a count can reach
  EXPECT(read({kA, time, -1.0}) == 0);
  EXPECT(read({kA, time, nan}) == 0);
  EXPECT(read({kA, time, inf}) == 0);
  EXPECT(read({kA, time, limit}) == 0);
  EXPECT(read({kA, std::nullopt, 5.0}) == 0);
  EXPECT(read({kA, time, std::nullopt}) == 0);
  EXPECT(read({kA, 0.0, 5.0}) == 0);                                   // found "at the start of 1970"
  EXPECT(read({kA, -1.0, 5.0}) == 0);
  EXPECT(read({kA, nan, 5.0}) == 0);
  EXPECT(read({kA, inf, 5.0}) == 0);
  EXPECT(read({kA, limit, 5.0}) == 0);
  EXPECT(read({kA, limit - 1, 5.0}) == 1);
  EXPECT(read({kA.substr(1), time, 5.0}) == 0);                       // 31 digits
  EXPECT(read({kA + "0", time, 5.0}) == 0);                           // 33 digits
  EXPECT(read({"0123456789ABCDEF0123456789abcdef", time, 5.0}) == 0);  // upper case
  EXPECT(read({"0123456789abcdef0123456789abcdeg", time, 5.0}) == 0);
  EXPECT(read({"", time, 5.0}) == 0);
  EXPECT(read({"../../../../etc/passwd../../../../", time, 5.0}) == 0);
  // Bad items do not take good ones with them, nor each other's place.
  const auto mixed = NoteFromPlain({time, {{kA.substr(1), time, 1.0}, {kB, time, 2.0}, {kC, nan, 1.0}, {kA, time, 3.0}}});
  EXPECT(mixed.unused.size() == 2 && mixed.unused.at(kB).observed_ms == 2 && mixed.unused.at(kA).observed_ms == 3);
  // More items than a note holds: the first kMaxSnapshotNotes good ones are read, no more.
  PlainNote big;
  big.last_check = time;
  for (size_t i = 0; i < 3 * crescent::kMaxSnapshotNotes; ++i) big.items.push_back({IdOf(static_cast<int>(i)), time, 1.0});
  const auto capped = NoteFromPlain(big);
  EXPECT(capped.unused.size() == crescent::kMaxSnapshotNotes);
  EXPECT(capped.unused.contains(IdOf(0)) && capped.unused.contains(IdOf(static_cast<int>(crescent::kMaxSnapshotNotes) - 1)));
  EXPECT(!capped.unused.contains(IdOf(static_cast<int>(crescent::kMaxSnapshotNotes))));
  // Bad items in front do not use up the room.
  PlainNote leading;
  for (size_t i = 0; i < 100; ++i) leading.items.push_back({"bad", time, 1.0});
  for (size_t i = 0; i < crescent::kMaxSnapshotNotes + 5; ++i) leading.items.push_back({IdOf(static_cast<int>(i)), time, 1.0});
  EXPECT(NoteFromPlain(leading).unused.size() == crescent::kMaxSnapshotNotes);
  // A rejected value only makes a file watched from the start again: it never makes a file go sooner.
  SnapshotCleanupNote damaged = NoteFromPlain({time, {{kA, nan, 5.0 * kDay}}});
  EXPECT(damaged.unused.empty());
  EXPECT(SnapshotCleanupStep(damaged, {File(kA, kStart - 300 * kDay)}, {}, kStart + kDay).empty());
  EXPECT(damaged.unused.at(kA).observed_ms == 0);
}

}  // namespace

int main() {
  Constants();
  Credit();
  NeverReferenced();
  ReferencedAgain();
  InUseByAPinAndAnArchiveEntry();
  WrittenRecently();
  TheClockMovedBack();
  TheClockJumpedForward();
  NotesTidy();
  Addresses();
  TheNoteIsFull();
  EachSourceAlone();
  TabData();
  Incognito();
  NoteRoundTrip();
  if (g_failures) {
    std::cerr << g_failures << " of " << g_checks << " checks failed\n";
    return 1;
  }
  std::cout << "SNAPSHOT_CLEANUP_PASS " << g_checks << '\n';
  return 0;
}
