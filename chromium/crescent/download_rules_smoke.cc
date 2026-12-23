// Copyright 2026 Crescent Authors. MIT License.
// The download rules on a real file system (crescent/download_rules_files.h, download_cleanup.h): the folder and name at the target, each folder that is not used, the
// second look, what a finished file has to show before it is recorded, and the sweep. Every file is in a temporary folder of this run. POSIX only.
#include <iostream>
#include <string>
#include <utility>

#include "base/at_exit.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "build/build_config.h"
#include "crescent/download_cleanup.h"
#include "crescent/download_rules_files.h"
#include "crypto/hash.h"
#include <native/core/config/downloads_map.h>
#include <native/core/config/toml.h>

#if BUILDFLAG(IS_POSIX)
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
#endif

namespace {

int g_failures = 0;

#if BUILDFLAG(IS_POSIX)
void Check(bool ok, const char* what) {
  if (ok) return;
  std::cerr << "FAIL " << what << "\n";
  ++g_failures;
}

using crescent::DecideDownloadTarget;
using crescent::DownloadTarget;
using crescent::DownloadTargetRequest;
namespace config = crescent::config;

struct World {
  World();
  World(const World&);
  ~World();
  base::FilePath root, home, outside, downloads;
};
World::World() = default;
World::World(const World&) = default;
World::~World() = default;

World MakeWorld() {
  World world;
  base::FilePath temp;
  base::GetTempDir(&temp);
  // Not a ScopedTempDir: its name starts with a dot on macOS, which the folder rules refuse.
  base::CreateTemporaryDirInDir(temp, "download-rules-smoke", &world.root);
  world.root = base::MakeAbsoluteFilePath(world.root);
  world.home = world.root.Append("home");
  world.outside = world.root.Append("outside");
  world.downloads = world.home.Append("Downloads");
  base::CreateDirectory(world.downloads);
  base::CreateDirectory(world.outside);
  return world;
}

// A request for "report.pdf" from example.com with one rule.
DownloadTargetRequest Request(const World& world, const std::string& rule, const std::string& file = "report.pdf") {
  DownloadTargetRequest request;
  const config::ParseResult parsed = config::Parse("[download.one]\nsite = \"example.com\"\n" + rule);
  Check(parsed.ok, "the rule parses");
  request.rules = config::ResolveDownloads(parsed.value);
  Check(request.rules.rules.size() == 1, "the rule is read");
  const base::FilePath name(file);
  request.subject.page_host = "example.com";
  request.subject.file_host = "example.com";
  request.subject.file_stem = name.RemoveExtension().value();
  request.subject.file_extension = name.Extension();
  request.subject.date = "2026-01-02";
  request.subject.time = "030405";
  request.subject.off_the_record = false;
  request.places.os = config::Os::kMac;
#if !BUILDFLAG(IS_APPLE)
  request.places.os = config::Os::kLinux;
#endif
  request.places.home = world.home.value();
  request.places.downloads = world.downloads.value();
  request.folder_inputs.os = request.places.os;
  request.folder_inputs.home = world.home.value();
  request.directory = world.downloads;
  request.file_name = name;
  return request;
}

bool Unchanged(const World& world, const DownloadTarget& target, const std::string& file = "report.pdf") {
  return !target.folder_set && target.directory == world.downloads && target.file_name.value() == file;
}

void TargetTests() {
  const World world = MakeWorld();
  DownloadTarget target = DecideDownloadTarget(Request(world, "folder = \"~/Bills/In\"\nname = \"{date}-{name}\"\n"));
  Check(target.folder_set && target.directory == world.home.Append("Bills").Append("In"), "the rule's folder");
  Check(target.name_set && target.file_name.value() == "2026-01-02-report.pdf", "the rule's name keeps the extension");
  Check(base::DirectoryExists(world.home.Append("Bills").Append("In")), "a missing folder is made");
  Check(target.plan && target.plan->destination.identity.Known(), "the folder has an identity");

  target = DecideDownloadTarget(Request(world, "name = \"new\"\n", "a.cpio.gz"));
  Check(!target.folder_set && target.file_name.value() == "new.cpio.gz", "a double extension stays whole");

  DownloadTargetRequest request = Request(world, "folder = \"~/Bills\"\n");
  request.subject.off_the_record = true;
  target = DecideDownloadTarget(std::move(request));
  Check(!target.plan && Unchanged(world, target), "a private window gets nothing");

  request = Request(world, "folder = \"~/Bills\"\n");
  request.subject.page_host = "other.test";
  request.subject.file_host = "other.test";
  target = DecideDownloadTarget(std::move(request));
  Check(!target.plan && Unchanged(world, target) && target.notice.empty(), "no rule matches: nothing changes");

  Check(symlink(world.outside.value().c_str(), world.home.Append("Away").value().c_str()) == 0, "a link out of home");
  target = DecideDownloadTarget(Request(world, "folder = \"~/Away/Deep\"\n"));
  Check(Unchanged(world, target) && !target.name_set && !target.plan && !target.notice.empty(), "a link out of home is not used");
  Check(!base::PathExists(world.outside.Append("Deep")), "nothing is made through a refused link");

  Check(symlink(world.root.Append("nowhere").value().c_str(), world.home.Append("Dangling").value().c_str()) == 0, "a dangling link");
  target = DecideDownloadTarget(Request(world, "folder = \"~/Dangling/x\"\n"));
  Check(Unchanged(world, target) && !target.notice.empty(), "a dangling link is not used");
  Check(!base::PathExists(world.root.Append("nowhere")), "a dangling link's target is not made");

  base::WriteFile(world.home.Append("plain"), "x");
  target = DecideDownloadTarget(Request(world, "folder = \"~/plain\"\n"));
  Check(Unchanged(world, target) && !target.notice.empty(), "a file is not a folder");

  Check(symlink(world.home.Append("Bills").value().c_str(), world.home.Append("Short").value().c_str()) == 0, "a link inside home");
  target = DecideDownloadTarget(Request(world, "folder = \"~/Short\"\n"));
  Check(target.folder_set && target.directory == world.home.Append("Bills"), "a link inside home is followed to the real folder");

  base::CreateDirectory(world.home.Append(".hidden"));
  Check(symlink(world.home.Append(".hidden").value().c_str(), world.home.Append("Shown").value().c_str()) == 0, "a link to a hidden folder");
  target = DecideDownloadTarget(Request(world, "folder = \"~/Shown\"\n"));
  Check(Unchanged(world, target) && !target.notice.empty(), "a hidden folder is not used, behind a link too");

  request = Request(world, "folder = \"~/Managed\"\nname = \"n\"\n");
  request.folder_managed = true;
  target = DecideDownloadTarget(std::move(request));
  Check(!target.folder_set && target.directory == world.downloads && target.file_name.value() == "n.pdf", "a policy's folder stays");
  Check(!base::PathExists(world.home.Append("Managed")), "no folder is made under a policy");
  base::DeletePathRecursively(world.root);
}

void SecondLookTests() {
  const World world = MakeWorld();
  const DownloadTarget target = DecideDownloadTarget(Request(world, "folder = \"~/Bills\"\n"));
  Check(target.plan.has_value(), "a plan");
  if (!target.plan) return;
  std::string notice;
  Check(crescent::RecheckDownloadFolder(*target.plan, &notice) && notice.empty(), "the same folder passes the second look");
  const base::FilePath bills = world.home.Append("Bills");
  base::Move(bills, world.home.Append("Old"));
  Check(symlink(world.outside.value().c_str(), bills.value().c_str()) == 0, "the folder swapped for a link");
  Check(!crescent::RecheckDownloadFolder(*target.plan, &notice) && !notice.empty(), "a swapped folder fails the second look");
  base::DeletePathRecursively(world.root);
}

// The download of `content` that a rule put at `file`, as the browser knows it.
crescent::FinishedDownload Downloaded(const base::FilePath& file, const base::FilePath& folder, const std::string& content) {
  crescent::FinishedDownload download;
  download.file = file;
  download.folder = folder;
  const std::array<uint8_t, crypto::hash::kSha256Size> digest = crypto::hash::Sha256(content);
  download.sha256.assign(digest.begin(), digest.end());
  download.size = static_cast<int64_t>(content.size());
  return download;
}

void FinishedTests() {
  const World world = MakeWorld();
  const DownloadTarget target = DecideDownloadTarget(Request(world, "folder = \"~/Bills\"\nclean_after_days = 1\n"));
  if (!target.plan) {
    Check(false, "a plan");
    return;
  }
  const config::DownloadPlan& plan = *target.plan;
  const base::FilePath file = target.directory.Append("report.pdf");
  base::WriteFile(file, "one");
  const crescent::FinishedDownload download = Downloaded(file, target.directory, "one");
  crescent::DownloadRecordLook look = crescent::LookAtFinishedDownload(plan, download);
  Check(look.record && look.record->path == file.value() && look.record->size == 3 && look.record->file.Known() && look.notice.empty(), "the downloaded file");
  Check(look.record && crescent::IsRecordedDownloadFile(*look.record), "and it is the recorded one");
  if (look.record) {
    config::CleanupRecord elsewhere_now = *look.record;
    ++elsewhere_now.folder.identity.low;
    Check(!crescent::IsRecordedDownloadFile(elsewhere_now), "not in another folder than the recorded one");
  }

  base::WriteFile(file, "two");
  Check(!crescent::LookAtFinishedDownload(plan, download).record, "other bytes at the path: no record");
  base::WriteFile(file, "one");

  crescent::FinishedDownload other = download;
  other.size = 4;
  Check(!crescent::LookAtFinishedDownload(plan, other).record, "another size: no record");
  other = download;
  other.sha256.clear();
  Check(!crescent::LookAtFinishedDownload(plan, other).record, "a download with no hash: no record");
  other = download;
  other.size = crescent::kMaxRecordedDownloadBytes + 1;
  look = crescent::LookAtFinishedDownload(plan, other);
  Check(!look.record && !look.notice.empty(), "too large to be read: no record, with a word");

  config::DownloadPlan keeps = plan;
  keeps.clean_after_days = 0;
  Check(!crescent::LookAtFinishedDownload(keeps, download).record, "a rule that does not clean up: no record");

  const base::FilePath elsewhere = world.downloads.Append("report.pdf");
  base::WriteFile(elsewhere, "one");
  look = crescent::LookAtFinishedDownload(plan, Downloaded(elsewhere, target.directory, "one"));
  Check(!look.record && look.notice.empty(), "a place someone else chose: no record, without a word");

  const base::FilePath link = target.directory.Append("link.pdf");
  Check(symlink(elsewhere.value().c_str(), link.value().c_str()) == 0, "a link in the folder");
  Check(!crescent::LookAtFinishedDownload(plan, Downloaded(link, target.directory, "one")).record, "a link is not recorded");

  // A rule that gave only a name: the folder is Chromium's, and the file has to be in it.
  const DownloadTarget named = DecideDownloadTarget(Request(world, "name = \"n\"\nclean_after_days = 1\n"));
  if (named.plan) {
    const base::FilePath in_downloads = world.downloads.Append("n.pdf");
    base::WriteFile(in_downloads, "one");
    Check(crescent::LookAtFinishedDownload(*named.plan, Downloaded(in_downloads, world.downloads, "one")).record.has_value(), "a name alone is recorded");
    Check(!crescent::LookAtFinishedDownload(*named.plan, Downloaded(file, world.downloads, "one")).record, "not in another folder");
  }

  base::Move(target.directory, world.home.Append("Old"));
  base::CreateDirectory(target.directory);
  base::WriteFile(file, "one");
  look = crescent::LookAtFinishedDownload(plan, download);
  Check(!look.record && !look.notice.empty(), "another folder at the same path: no record, with a word");
  base::DeletePathRecursively(world.root);
}

// ---- Clean-up ----

constexpr int64_t kHour = 60LL * 60 * 1000;
constexpr int64_t kDay = 24 * kHour;
constexpr int64_t kStart = 1000 * kDay;

int g_moves = 0;
crescent::TrashResult g_answer = crescent::TrashResult::kMoved;  // anything else: the mover gives it and moves nothing
void (*g_during_move)() = nullptr;                               // run once, from inside the next move

crescent::TrashResult FakeTrash(const base::FilePath& trash_folder, const config::CleanupRecord& record) {
  if (void (*during)() = std::exchange(g_during_move, nullptr)) during();
  if (g_answer != crescent::TrashResult::kMoved) return g_answer;
  if (!crescent::IsRecordedDownloadFile(record)) return crescent::TrashResult::kNotTheFile;
  ++g_moves;
  const base::FilePath file = base::FilePath::FromUTF8Unsafe(record.path);
  return base::Move(file, trash_folder.Append(file.BaseName())) ? crescent::TrashResult::kMoved : crescent::TrashResult::kFailed;
}

struct Clean {
  World world = MakeWorld();
  base::FilePath store = world.home.Append("records");
  base::FilePath trash = world.root.Append("trash");
  base::FilePath file;  // the first one added
  config::DownloadsResolved rules;

  int days;

  // A downloaded file of a rule with `clean_days` days, recorded as completed at kStart.
  explicit Clean(const std::string& name = "setup.dmg", int clean_days = 1);
  ~Clean();
  base::FilePath Add(const std::string& name);
  crescent::CleanupOutcome Sweep(int64_t now) {
    crescent::SetDownloadCleanupRules(rules);
    return crescent::SweepDownloadCleanup(store, now, base::BindRepeating(&FakeTrash, trash));
  }
  // The sweeps a due file takes: a first one that only starts the clock, then one that sees the file and one a day later.
  crescent::CleanupOutcome UntilDue() {
    Sweep(kStart);
    Sweep(kStart + kDay / 2);
    Sweep(kStart + kDay);
    return Sweep(kStart + 2 * kDay);
  }
  // As UntilDue, short of the sweep that moves.
  void AlmostDue() {
    Sweep(kStart);
    Sweep(kStart + kDay / 2);
    Sweep(kStart + kDay);
  }
};

Clean::Clean(const std::string& name, int clean_days) : days(clean_days) {
  base::CreateDirectory(trash);
  file = Add(name);
}

Clean::~Clean() {
  base::DeletePathRecursively(world.root);
}

base::FilePath Clean::Add(const std::string& name) {
  DownloadTargetRequest request = Request(world, "folder = \"~/In\"\nclean_after_days = " + base::NumberToString(days) + "\n", name);
  rules = request.rules;
  const DownloadTarget target = DecideDownloadTarget(std::move(request));
  Check(target.plan.has_value(), "a plan that cleans up");
  if (!target.plan) return base::FilePath();
  const base::FilePath path = target.directory.Append(name);
  base::WriteFile(path, "body");
  crescent::DownloadRecordLook look = crescent::LookAtFinishedDownload(*target.plan, Downloaded(path, target.directory, "body"));
  if (!look.record) {
    Check(false, "a record");
    return path;
  }
  look.record->completed_ms = kStart;
  Check(crescent::RecordDownloadForCleanup(store, std::move(*look.record), "guid-" + name), "the record is kept");
  return path;
}

Clean* g_clean = nullptr;
std::string* g_store_at_move = nullptr;
std::thread* g_second = nullptr;
std::atomic<bool> g_second_done{false};
bool g_second_waited = false;

void SweepTests() {
  {
    Clean clean;
    g_moves = 0;
    const crescent::CleanupOutcome first = clean.Sweep(kStart + 10 * kDay);
    Check(first.moved.empty() && base::PathExists(clean.file), "the first sweep moves nothing");
    clean.Sweep(kStart + 10 * kDay + kDay / 2);
    const crescent::CleanupOutcome done = clean.Sweep(kStart + 11 * kDay + kDay / 2);
    Check(done.moved.size() == 1 && !base::PathExists(clean.file) && base::PathExists(clean.trash.Append("setup.dmg")), "a due file goes to the Trash");
    Check(done.trashed.size() == 1 && done.trashed[0].guid == "guid-setup.dmg" && done.trashed[0].rule_id == "one", "and is remembered for the Library");
    Check(crescent::ReadTrashedDownloads(clean.store).size() == 1, "after a restart too");
  }
  {
    // A gap makes that one sweep move nothing; what was seen stays seen.
    Clean clean;
    g_moves = 0;
    clean.Sweep(kStart);
    clean.Sweep(kStart + kDay / 2);
    clean.Sweep(kStart + 10 * kDay);
    Check(g_moves == 0 && base::PathExists(clean.file), "the sweep that meets a gap moves nothing");
    clean.Sweep(kStart + 10 * kDay + kHour);
    Check(g_moves == 1, "and the next one does: the file was seen before the gap");
  }
  {
    // A clock that went back starts the count again.
    Clean clean;
    g_moves = 0;
    clean.Sweep(kStart);
    clean.Sweep(kStart + kDay / 2);
    clean.Sweep(kStart - 5 * kDay);
    clean.Sweep(kStart - 5 * kDay + kHour);
    clean.Sweep(kStart + 3 * kDay);
    clean.Sweep(kStart + 3 * kDay + kHour);
    Check(g_moves == 0 && base::PathExists(clean.file), "after a clock that went back, what was seen counts no more");
    clean.Sweep(kStart + 4 * kDay + kHour);
    Check(g_moves == 1, "and a day after it is seen again, it goes");
  }
  {
    // Seven days, on a computer that is off from Friday 18:00 to Monday 09:00 every week. The download completes at the start of a Monday.
    Clean clean("weekly.dmg", 7);
    g_moves = 0;
    int64_t moved_at = 0;
    for (int week = 0; week < 3; ++week) {
      for (int64_t at = 9 * kHour; at <= 4 * kDay + 18 * kHour; at += 6 * kHour) {
        clean.Sweep(kStart + week * 7 * kDay + at);
        if (g_moves && !moved_at) moved_at = week * 7 * kDay + at;
      }
    }
    Check(g_moves == 1 && moved_at == 7 * kDay + 15 * kHour, "a seven day rule reaches its day across weekends");
  }
  // Each reason to leave a file.
  const auto left = [](const char* what, auto&& change) {
    Clean clean;
    clean.Sweep(kStart);
    change(clean);
    g_moves = 0;
    clean.UntilDue();
    Check(g_moves == 0, what);
  };
  left("edited", [](Clean& clean) { base::WriteFile(clean.file, "other body"); });
  left("replaced", [](Clean& clean) {
    base::Move(clean.file, clean.world.root.Append("old"));
    base::WriteFile(clean.file, "body");
  });
  left("renamed", [](Clean& clean) { base::Move(clean.file, clean.file.DirName().Append("kept.dmg")); });
  left("a link at its place", [](Clean& clean) {
    const base::FilePath other = clean.world.root.Append("moved.dmg");
    base::Move(clean.file, other);
    Check(symlink(other.value().c_str(), clean.file.value().c_str()) == 0, "link");
  });
  left("its folder replaced", [](Clean& clean) {
    const base::FilePath folder = clean.file.DirName();
    base::Move(folder, clean.world.home.Append("Old"));
    base::CreateDirectory(folder);
    base::Move(clean.world.home.Append("Old").Append("setup.dmg"), clean.file);
  });
  left("the rule is gone", [](Clean& clean) { clean.rules.rules.clear(); });
  {
    Clean clean;
    g_answer = crescent::TrashResult::kFailed;
    clean.UntilDue();
    g_answer = crescent::TrashResult::kMoved;
    Check(base::PathExists(clean.file), "a move that failed leaves the file");
    g_moves = 0;
    clean.Sweep(kStart + 3 * kDay);
    clean.Sweep(kStart + 4 * kDay);
    Check(g_moves == 1 && !base::PathExists(clean.file), "and is tried again a day later");
  }
  {
    Clean clean;
    g_answer = crescent::TrashResult::kNotTheFile;
    clean.UntilDue();
    g_answer = crescent::TrashResult::kMoved;
    g_moves = 0;
    clean.Sweep(kStart + 3 * kDay);
    clean.Sweep(kStart + 4 * kDay);
    Check(g_moves == 0, "what the mover finds to be another file is not tried again");
  }
  {
    // The rules change while a pass runs: it ends before the next file.
    Clean clean;
    const base::FilePath second = clean.Add("second.dmg");
    clean.AlmostDue();
    g_during_move = [] { crescent::SetDownloadCleanupRules(config::DownloadsResolved()); };
    g_moves = 0;
    clean.Sweep(kStart + 2 * kDay);
    Check(g_moves == 1 && base::PathExists(second), "a pass ends when the rules change");
    clean.Sweep(kStart + 2 * kDay + kHour);
    Check(g_moves == 2, "and the next one goes on under the rules as they are");
  }
  // The browser stops in the middle of a move: the store is as it was written before the move.
  for (const bool was_moved : {true, false}) {
    Clean clean;
    clean.AlmostDue();
    std::string before_move;
    g_clean = &clean;
    g_store_at_move = &before_move;
    g_during_move = [] { base::ReadFileToString(g_clean->store, g_store_at_move); };
    if (!was_moved) g_answer = crescent::TrashResult::kFailed;
    clean.Sweep(kStart + 2 * kDay);
    g_answer = crescent::TrashResult::kMoved;
    base::WriteFile(clean.store, before_move);
    g_moves = 0;
    const crescent::CleanupOutcome after = clean.Sweep(kStart + 2 * kDay + kHour);
    clean.Sweep(kStart + 4 * kDay);
    Check(g_moves == 0, "a move that was begun is never made again");
    Check(after.trashed.size() == (was_moved ? 1u : 0u), "the mark is there when the file is gone, and only then");
    Check(base::PathExists(clean.file) == !was_moved, "the file is as the crash left it");
  }
  {
    // Two sweeps at once take turns: the second does not end while the first is inside a move.
    Clean clean;
    clean.AlmostDue();
    g_clean = &clean;
    g_second_done = false;
    g_second_waited = false;
    g_during_move = [] {
      g_second = new std::thread([] {
        g_clean->Sweep(kStart + 2 * kDay);
        g_second_done = true;
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      g_second_waited = !g_second_done;
    };
    g_moves = 0;
    clean.Sweep(kStart + 2 * kDay);
    if (g_second) g_second->join();
    delete std::exchange(g_second, nullptr);
    Check(g_second_waited, "a second sweep waits for the first");
    Check(g_moves == 1 && !base::PathExists(clean.file), "two sweeps at once move it once");
  }
  // A store that does not read whole is not used, and is kept aside: one without its end mark, and one with something after it.
  for (const bool longer : {false, true}) {
    Clean clean;
    std::string bad;
    base::ReadFileToString(clean.store, &bad);
    if (longer) {
      bad.append("x");
      bad.push_back('\0');
    } else {
      bad.resize(bad.size() - 2);
    }
    base::WriteFile(clean.store, bad);
    g_moves = 0;
    clean.UntilDue();
    std::string aside;
    Check(g_moves == 0 && base::PathExists(clean.file), "a store that does not read whole moves nothing");
    Check(base::ReadFileToString(clean.store.AddExtensionASCII("damaged"), &aside) && aside == bad, "and is kept as it was");
    base::DeleteFile(clean.store);
    const crescent::CleanupOutcome none = clean.Sweep(kStart);
    Check(none.moved.empty() && !base::PathExists(clean.store), "no store: nothing is written");
  }
}
#endif

}  // namespace

int main() {
  base::AtExitManager exit_manager;
#if BUILDFLAG(IS_POSIX)
  TargetTests();
  SecondLookTests();
  FinishedTests();
  SweepTests();
#endif
  if (g_failures) {
    std::cerr << "DOWNLOAD_RULES_SMOKE " << g_failures << " failures\n";
    return 1;
  }
  std::cout << "DOWNLOAD_RULES_SMOKE_PASS\n";
  return 0;
}
