// Copyright 2026 Crescent Authors. MIT License.
// Tests for the code trust path's core (v0.2 step 7, PR 9): the names and paths of quarantine, the limits (five versions, 64 MiB), origin.json, what an approval is kept as,
// what may be approved at all, an item built again from the files that are there, the words of the approval prompt, quarantine on a real disk (modes, links, leftovers, a
// version that is not what its name says), and the copy an approval makes into the config folder. Folders are made in a temporary folder, never in a home folder.
// Arguments: the control protocol's verb list and the command id list; none of them, and no chrome.crescent permission, may name an approval.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/code_quarantine.h"
#include "native/core/config/code_trust.h"
#include "native/core/config/migrations.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/mod_permissions.h"
#include "native/core/fs/fs.h"

using namespace crescent::config;
namespace fs = crescent::fs;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 80) std::fprintf(stderr, "FAIL %s\n", what.substr(0, 900).c_str());
  }
}
void Equal(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + "\n  got:  " + got + "\n  want: " + want); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
std::string Joined(const std::vector<std::string>& list) {
  std::string out;
  for (const std::string& item : list) out += "[" + item + "]";
  return out;
}

// ---- A temporary folder ----

std::string g_root;
int g_next = 0;

void MakeDirs(const std::string& path) {
  for (size_t at = path.find('/', 1); at != std::string::npos; at = path.find('/', at + 1)) mkdir(path.substr(0, at).c_str(), 0755);
  mkdir(path.c_str(), 0755);
}
void Write(const std::string& path, const std::string& text, mode_t mode = 0644) {
  MakeDirs(path.substr(0, path.find_last_of('/')));
  std::ofstream out(path, std::ios::binary);
  out << text;
  out.close();
  chmod(path.c_str(), mode);
}
std::string Read(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}
bool Exists(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0;
}
mode_t ModeOf(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0 ? (info.st_mode & 07777) : 0;
}
void Remove(const std::string& path) {
  const std::string command = "chmod -R u+rwx '" + path + "' 2>/dev/null; rm -rf '" + path + "'";
  if (std::system(command.c_str()) != 0) std::fprintf(stderr, "could not remove %s\n", path.c_str());
}
void ListInto(const std::string& base, const std::string& relative, std::vector<std::string>* out) {
  const fs::Listing listing = fs::ListEntries(relative.empty() ? base : base + "/" + relative);
  for (const std::string& name : listing.names) {
    const std::string next = relative.empty() ? name : relative + "/" + name;
    if (fs::KindOf(base + "/" + next) == fs::PathKind::kFolder) {
      out->push_back(next + "/");
      ListInto(base, next, out);
    } else {
      out->push_back(next);
    }
  }
}
std::vector<std::string> Tree(const std::string& path) {
  std::vector<std::string> out;
  ListInto(path, std::string(), &out);
  std::sort(out.begin(), out.end());
  return out;
}
// A fresh folder for one case: <root>/<n>/{data,config,source}.
struct Case {
  std::string data, config, source;
};
Case NewCase() {
  const std::string base = g_root + "/" + std::to_string(++g_next);
  Case c{base + "/data", base + "/config", base + "/source"};
  MakeDirs(c.data);
  MakeDirs(c.config);
  MakeDirs(c.source);
  return c;
}

std::string Hash(const std::string& text) { return Sha256Hex(text); }
const std::string kHashA(64, 'a'), kHashB(64, 'b'), kHashC(64, 'c');

CodeOrigin Folder(const std::string& path) {
  CodeOrigin origin;
  origin.from = OriginFrom::kFolder;
  origin.folder = path;
  return origin;
}

std::string ReplaceAll(std::string text, const std::string& from, const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
  return text;
}

// A mod made of the files `crescent mods new` writes (a reserved id is made by renaming a mod's: the skeleton makes none).
void MakeMod(const std::string& folder, const std::string& id) {
  for (const ModSkeletonFile& file : ModSkeleton("alex.pomodoro", ModKind::kPanel)) Write(folder + "/" + file.path, ReplaceAll(file.text, "alex.pomodoro", id));
}

const char kBoostToml[] = "name = \"Wide mail\"\nsites = [\"mail.example.test\"]\npermissions = [\"spaces.read\"]\n";

// ---- Names and paths ----

void NameTests() {
  Check(IsQuarantineHash(kHashA) && IsQuarantineHash(Hash("x")), "a hash is 64 lowercase hex digits");
  Check(!IsQuarantineHash(std::string(63, 'a')) && !IsQuarantineHash(std::string(65, 'a')) && !IsQuarantineHash(std::string(63, 'a') + "A") && !IsQuarantineHash(std::string(63, 'a') + "g") &&
            !IsQuarantineHash("") && !IsQuarantineHash(".." + std::string(62, 'a')),
        "and nothing else is");
  Equal(QuarantineItemName(CodeKind::kMod, "alex.pomodoro"), "mod.alex.pomodoro", "the name of a mod's folder");
  Equal(QuarantineItemName(CodeKind::kBoost, "mail.google.com"), "boost.mail.google.com", "a boost's");
  Equal(QuarantineItemName(CodeKind::kScript, "ci-status"), "script.ci-status", "a script's");
  Equal(QuarantineVersionPath(CodeKind::kMod, "alex.pomodoro", kHashA), "incoming/mod.alex.pomodoro/" + kHashA, "the folder of a version");
  Equal(QuarantineOriginPath(CodeKind::kMod, "alex.pomodoro", kHashA), "incoming/mod.alex.pomodoro/" + kHashA + ".origin.json", "origin.json beside it");
  Equal(QuarantineVersionPath(CodeKind::kMod, "alex.pomodoro", "../x"), "", "a hash that is a path has none");
  Equal(QuarantineVersionPath(CodeKind::kMod, "../alex", kHashA), "", "an id that is a path has none");
  Equal(QuarantineVersionPath(CodeKind::kMod, "Alex.Upper", kHashA), "", "an id with capitals has none");
  Equal(QuarantineVersionPath(CodeKind::kHook, "post-update", kHashA), "", "a hook has none");
  Equal(QuarantineVersionPath(CodeKind::kMod, "crescent.panel", kHashA), "incoming/mod.crescent.panel/" + kHashA, "a reserved id is a path (the refusal is ApprovalRefusal's)");

  const std::optional<QuarantineKey> mod = ParseQuarantineName("mod.alex.pomodoro");
  Check(mod && mod->kind == CodeKind::kMod && mod->id == "alex.pomodoro", "a mod's folder name reads back");
  const std::optional<QuarantineKey> boost = ParseQuarantineName("boost.mail.google.com");
  Check(boost && boost->kind == CodeKind::kBoost && boost->id == "mail.google.com", "a boost's reads back, dots in its id and all");
  const std::optional<QuarantineKey> script = ParseQuarantineName("script.ci-status");
  Check(script && script->kind == CodeKind::kScript && script->id == "ci-status", "a script's reads back");
  for (const char* bad : {"", "mod", "mod.", ".mod.alex.x", "hook.post-update", "thing.alex.x", "mod.Alex.x", "mod.alex.x/y", "mod.crescent.panel", "script..hidden", "script.Deploy.sh",
                          "mod.alex.pomodoro.partial/x", "mod.alex"}) {
    Check(!ParseQuarantineName(bad), std::string("not an item's folder: ") + bad);
  }

  Equal(ConfigDestination(CodeKind::kMod, "alex.pomodoro"), "mods/alex.pomodoro", "a mod goes to mods/<id>");
  Equal(ConfigDestination(CodeKind::kBoost, "mail.google.com"), "superboosts/mail.google.com", "a boost to superboosts/<id>");
  Equal(ConfigDestination(CodeKind::kScript, "ci-status"), "scripts/ci-status", "a script to scripts/<id>");
  Equal(ConfigDestination(CodeKind::kHook, "post-update"), "", "a hook goes nowhere");
  Equal(ConfigDestination(CodeKind::kMod, "../x"), "", "an id that is a path goes nowhere");
  Check(DestinationIsFolder(CodeKind::kMod) && DestinationIsFolder(CodeKind::kBoost) && !DestinationIsFolder(CodeKind::kScript), "a mod and a boost are folders, a script a file");
  Equal(kCodeSyncFolderName, "Crescent Sync", "the folder in the data folder");
  Check(kMaxQuarantineVersions == 5 && kMaxQuarantineBytes == 64u * 1024 * 1024 && kQuarantineFileMode == 0600 && kQuarantineFolderMode == 0700, "the limits and the modes");
}

void RefusalTests() {
  CodeItem hook;
  hook.kind = CodeKind::kHook;
  hook.id = "post-update";
  Check(Has(ApprovalRefusal(hook), "hook"), "a hook is refused");
  CodeItem mod;
  mod.id = "alex.pomodoro";
  Equal(ApprovalRefusal(mod), "", "a mod of someone is not");
  mod.id = "crescent.panel";
  Check(Has(ApprovalRefusal(mod), "crescent."), "a mod that ships with Crescent is refused");
  CodeItem script;
  script.kind = CodeKind::kScript;
  for (const char* good : {"ci-status", "deploy.sh", "a_b", "x"}) {
    script.id = good;
    Equal(ApprovalRefusal(script), "", std::string("a script named ") + good);
  }
  for (const char* bad : {".hidden", "", "Deploy", "dépôt", "a b", "a/b", "a\n"}) {
    script.id = bad;
    Check(!ApprovalRefusal(script).empty(), std::string("a script named ") + bad + " is refused");
  }
  CodeItem boost;
  boost.kind = CodeKind::kBoost;
  boost.id = "mail.google.com";
  Equal(ApprovalRefusal(boost), "", "a boost");
}

// ---- Origin and records ----

void OriginTests() {
  CodeOrigin folder = Folder("/work/pomodoro");
  folder.at = 1766400000;
  Equal(FormatOrigin(folder).value_or("-"), R"({"at":1766400000,"folder":"/work/pomodoro","from":"folder"})", "a folder origin, in canonical JSON");
  CodeOrigin git;
  git.from = OriginFrom::kGit;
  git.url = "https://github.com/alex/pomodoro.git";
  git.commit = "3f9c2ab1d4e5";
  git.at = 5;
  Equal(FormatOrigin(git).value_or("-"), R"({"at":5,"commit":"3f9c2ab1d4e5","from":"git","url":"https://github.com/alex/pomodoro.git"})", "a git origin");
  CodeOrigin bundle;
  bundle.from = OriginFrom::kBundle;
  bundle.file = "setup.crescent-bundle";
  Equal(FormatOrigin(bundle).value_or("-"), R"({"at":0,"file":"setup.crescent-bundle","from":"bundle"})", "a bundle origin");
  CodeOrigin sync;
  sync.from = OriginFrom::kSync;
  sync.device = "Mac mini";
  sync.n = 4;
  Equal(FormatOrigin(sync).value_or("-"), R"({"at":0,"device":"Mac mini","from":"sync","n":4})", "a sync origin");
  for (const CodeOrigin& origin : {folder, git, bundle, sync}) {
    const std::optional<CodeOrigin> back = ParseOrigin(FormatOrigin(origin).value_or(""));
    Check(back && *back == origin, "an origin reads back as it was written: " + std::string(OriginFromName(origin.from)));
  }
  Equal(std::string(OriginFromName(OriginFrom::kFolder)), "folder", "names");
  Equal(OriginLine(folder), "From the folder /work/pomodoro", "the line for a folder");
  Equal(OriginLine(git), "From github.com/alex/pomodoro at 3f9c2ab", "the line for git: the address without its scheme and .git, 7 digits of the commit");
  Equal(OriginLine(bundle), "From the file setup.crescent-bundle", "the line for a bundle");
  Equal(OriginLine(sync), "From Mac mini", "the line for sync");
  CodeOrigin tricky = Folder("/a\xE2\x80\xAE/b");  // a right-to-left override
  Equal(OriginLine(tricky), "From the folder /a\\u{202E}/b", "an invisible character is written out");
  Equal(SignatureLine(folder, false), "Not signed", "a folder is not signed");
  Equal(SignatureLine(git, true), "Not signed", "nor is git, whatever is said");
  Equal(SignatureLine(sync, false), "Not signed", "a sync record is not signed until its signature was checked");
  Equal(SignatureLine(sync, true), "Signed by Mac mini", "and is once it was");

  // What an origin may not be.
  CodeOrigin o = folder;
  o.folder.clear();
  Check(!FormatOrigin(o), "a folder origin without a folder");
  o = folder;
  o.url = "https://x";
  Check(!FormatOrigin(o), "a folder origin with an address");
  o = git;
  o.commit = "3f9c2a";
  Check(!FormatOrigin(o), "a commit of 6 digits");
  o.commit = std::string(65, 'a');
  Check(!FormatOrigin(o), "a commit of 65");
  o.commit = "3F9C2AB";
  Check(!FormatOrigin(o), "a commit in capitals");
  o = git;
  o.url.clear();
  Check(!FormatOrigin(o), "git without an address");
  o = sync;
  o.device.clear();
  Check(!FormatOrigin(o), "sync without a computer");
  o = sync;
  o.n = -1;
  Check(!FormatOrigin(o), "a negative counter");
  o = bundle;
  o.at = -1;
  Check(!FormatOrigin(o), "a negative time");
  o = folder;
  o.folder = std::string(513, 'a');
  Check(!FormatOrigin(o), "a text of 513 bytes");
  o.folder = std::string(512, 'a');
  Check(FormatOrigin(o).has_value(), "a text of 512 bytes");
  for (const std::string& bad : {std::string("a\nb"), std::string("a\x01"), std::string("a\x7f"), std::string("\xFF")}) {
    o = folder;
    o.folder = bad;
    Check(!FormatOrigin(o), "a folder text with a control character or bad UTF-8");
  }
  // And what is not read.
  for (const char* text : {"", "{}", "[]", "null", R"({"at":1,"folder":"/x","from":"folder","extra":1})", R"({"at":"1","folder":"/x","from":"folder"})",
                           R"({"at":1,"folder":"/x","from":"other"})", R"({"at":1,"folder":"/x"})", R"({"folder":"/x","from":"folder"})", R"({"at":1,"folder":"","from":"folder"})",
                           R"({"at":1,"folder":5,"from":"folder"})", R"({"at":1,"folder":"/x","from":"folder","from":"folder"})", R"({"at":1,"folder":"/x","from":"folder"} x)",
                           R"({"at":1.5,"folder":"/x","from":"folder"})", R"({"at":1,"folder":"/x","from":"folder",})", R"({"at":1,"folder":"/x","from":"folder","n":1})",
                           R"({"at":1,"folder":"/x","from":"folder","url":null})", "// c\n{\"at\":1,\"folder\":\"/x\",\"from\":\"folder\"}"}) {
    Check(!ParseOrigin(text), std::string("not an origin: ") + text);
  }
  Check(!ParseOrigin(std::string(kMaxOriginBytes + 1, ' ')), "an origin larger than the limit");
}

void RecordTests() {
  TrustRecord record;
  record.hash = kHashA;
  record.n = 3;
  record.author = "7Hq2";
  record.origin = Folder("/x");
  record.origin.at = 7;
  record.approved_at = 1733011200;
  Equal(FormatTrustRecord(record).value_or("-"), R"({"approvedAt":1733011200,"author":"7Hq2","hash":")" + kHashA + R"(","n":3,"origin":{"at":7,"folder":"/x","from":"folder"}})",
        "a record, in canonical JSON");
  const std::optional<TrustRecord> back = ParseTrustRecord(FormatTrustRecord(record).value_or(""));
  Check(back && *back == record, "it reads back");
  TrustRecord bad = record;
  bad.hash = "xyz";
  Check(!FormatTrustRecord(bad) && !CheckTrustRecord(bad).empty(), "a hash that is not a hash");
  bad = record;
  bad.n = -1;
  Check(!FormatTrustRecord(bad), "a negative counter");
  bad = record;
  bad.approved_at = -1;
  Check(!FormatTrustRecord(bad), "a negative time");
  bad = record;
  bad.origin.folder.clear();
  Check(!FormatTrustRecord(bad), "a record whose origin is not one");
  bad = record;
  bad.author = "a\nb";
  Check(!FormatTrustRecord(bad), "an author with a control character");
  for (const std::string& text : {std::string(), std::string("{}"), std::string(R"({"approvedAt":1,"author":"","hash":"abc","n":1,"origin":{"at":1,"folder":"/x","from":"folder"}})"),
                                  R"({"approvedAt":1,"author":"","hash":")" + kHashA + R"(","n":1})",
                                  R"({"approvedAt":1,"author":"","hash":")" + kHashA + R"(","n":1,"origin":{"at":1,"folder":"/x","from":"nowhere"}})",
                                  R"({"approvedAt":1,"author":"","hash":")" + kHashA + R"(","n":1,"origin":{"at":1,"folder":"/x","from":"folder"},"more":1})",
                                  R"({"approvedAt":1,"author":3,"hash":")" + kHashA + R"(","n":1,"origin":{"at":1,"folder":"/x","from":"folder"}})"}) {
    Check(!ParseTrustRecord(text), "not a record: " + text.substr(0, 60));
  }

  // The counter.
  CodeOrigin none = Folder("/x");
  CodeOrigin sent = none;
  sent.from = OriginFrom::kSync;
  sent.folder.clear();
  sent.device = "7Hq2";
  sent.n = 9;
  Check(NextApprovalCounter(nullptr, none) == 1, "the first approval is 1");
  Check(NextApprovalCounter(&record, none) == 4, "then one more than the last");
  Check(NextApprovalCounter(&record, sent) == 9 && NextApprovalCounter(nullptr, sent) == 9, "the sender's own counter, when there is one");
  sent.n = 2;
  Check(IsOlderVersion(&record, sent), "a lower counter from the same author is an older version");
  sent.n = 3;
  Check(!IsOlderVersion(&record, sent), "the same counter is not");
  sent.n = 2;
  sent.device = "other";
  Check(!IsOlderVersion(&record, sent), "nor is a lower one from another author");
  sent.device = "7Hq2";
  Check(!IsOlderVersion(nullptr, sent) && !IsOlderVersion(&record, none), "nor when nothing is approved, or the origin has no counter");
  TrustRecord unsigned_record = record;
  unsigned_record.author.clear();
  Check(!IsOlderVersion(&unsigned_record, sent), "nor against an approval with no author");
  Check(IsStillApproved(record, kHashA) && !IsStillApproved(record, kHashB) && !IsStillApproved(record, ""), "an approval holds for the hash it names and no other");
  Equal(ApprovalDayText(0), "1 Jan", "the first day");
  Equal(ApprovalDayText(1733011200), "1 Dec", "a day in December");
  Equal(ApprovalDayText(1733011200 - 1), "30 Nov", "a second before");
  Equal(ApprovalDayText(951782400), "29 Feb", "a leap day");
  Equal(ApprovalDayText(-1), "31 Dec", "before 1970");
}

// ---- Versions and size ----

QuarantinedVersion V(const std::string& item, const std::string& hash, int64_t at, uint64_t bytes = 100) {
  QuarantinedVersion v;
  v.item = item;
  v.hash = hash;
  v.at = at;
  v.bytes = bytes;
  return v;
}
std::string H(int n) { return std::string(60, '0') + std::string(4 - std::to_string(n).size(), '0') + std::to_string(n); }

void PlanTests() {
  const std::string item = "mod.alex.pomodoro";
  std::vector<QuarantinedVersion> there;
  QuarantineAddPlan plan = PlanQuarantineAdd(there, V(item, H(1), 10), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.empty(), "the first version is added");
  there = {V(item, H(1), 10)};
  plan = PlanQuarantineAdd(there, V(item, H(1), 99), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAlreadyThere && plan.evict.empty(), "a version that is there is there");
  for (int i = 2; i <= 4; ++i) there.push_back(V(item, H(i), 10 + i));
  plan = PlanQuarantineAdd(there, V(item, H(5), 50), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.empty(), "the fifth version is added with nothing removed");
  there.push_back(V(item, H(5), 15));
  plan = PlanQuarantineAdd(there, V(item, H(6), 60), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.size() == 1 && plan.evict[0].hash == H(1), "the sixth removes the oldest");
  plan = PlanQuarantineAdd(there, V(item, H(6), 60), {QuarantineApprovedKey(item, H(1))});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.size() == 1 && plan.evict[0].hash == H(2), "an approved version is never the one removed: the next oldest goes");
  plan = PlanQuarantineAdd(there, V(item, H(6), 60), {QuarantineApprovedKey("mod.other", H(1))});
  Check(plan.evict.size() == 1 && plan.evict[0].hash == H(1), "an approval of another item does not protect it");
  plan = PlanQuarantineAdd(there, V(item, H(6), 60), {QuarantineApprovedKey(item, H(1)), QuarantineApprovedKey(item, H(2))});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.size() == 1 && plan.evict[0].hash == H(3), "and so on");
  // The same time: by item and hash, so that the choice is not luck.
  std::vector<QuarantinedVersion> same;
  for (int i = 5; i >= 1; --i) same.push_back(V(item, H(i), 10));
  plan = PlanQuarantineAdd(same, V(item, H(6), 10), {});
  Check(plan.evict.size() == 1 && plan.evict[0].hash == H(1), "versions of one time: the lowest hash first");
  // Who may not push anything out is refused instead, and nothing is named to go.
  plan = PlanQuarantineAdd(there, V(item, H(6), 60), {}, false);
  Check(plan.outcome == QuarantineAddPlan::Outcome::kRefused && plan.evict.empty() && Has(plan.reason, "there is no room for it beside what waits"), "the sixth, when nothing may go");
  plan = PlanQuarantineAdd({V(item, H(1), 10)}, V(item, H(6), 60), {}, false);
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd, "and with room it is added");
  // Other items' versions do not count against five.
  std::vector<QuarantinedVersion> mixed = there;
  for (int i = 1; i <= 5; ++i) mixed.push_back(V("mod.alex.other", H(i), 1));
  plan = PlanQuarantineAdd(mixed, V("script.ci", H(1), 70), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.empty(), "a new item is added whatever the others hold");

  // 64 MiB.
  const uint64_t limit = kMaxQuarantineBytes;
  plan = PlanQuarantineAdd({}, V(item, H(1), 1, limit), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd, "exactly 64 MiB is kept");
  plan = PlanQuarantineAdd({}, V(item, H(1), 1, limit + 1), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kRefused && Has(plan.reason, "64 MB"), "one byte more is not");
  there = {V("mod.a.a", H(1), 1, limit / 2), V("mod.b.b", H(1), 2, limit / 4), V("mod.c.c", H(1), 3, limit / 4)};
  plan = PlanQuarantineAdd(there, V("mod.d.d", H(1), 9, 1), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kRefused && plan.evict.empty(), "over 64 MiB with only the newest of each item: refused, nothing is removed");
  there = {V("mod.a.a", H(1), 1, limit / 2), V("mod.a.a", H(2), 2, limit / 4), V("mod.b.b", H(1), 3, limit / 4)};
  plan = PlanQuarantineAdd(there, V("mod.a.a", H(3), 9, 1), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.size() == 1 && plan.evict[0].hash == H(1) && plan.evict[0].item == "mod.a.a",
        "over 64 MiB: the oldest version that is not the newest of its item goes");
  plan = PlanQuarantineAdd(there, V("mod.a.a", H(3), 9, 1), {QuarantineApprovedKey("mod.a.a", H(1))});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kRefused, "an approved one is not removed to make room");
  there = {V("mod.a.a", H(1), 1, limit / 2), V("mod.a.a", H(2), 2, 10), V("mod.b.b", H(1), 3, limit / 2 - 10), V("mod.b.b", H(2), 4, 10)};
  plan = PlanQuarantineAdd(there, V("script.s", H(1), 9, 40), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.size() == 1 && plan.evict[0].item == "mod.a.a" && plan.evict[0].hash == H(1),
        "any item's old version may go: the oldest overall");
  there = {V("mod.a.a", H(1), 1, limit / 2), V("mod.a.a", H(2), 2, 10), V("mod.b.b", H(1), 3, limit / 2 - 10), V("mod.b.b", H(2), 4, 10)};
  plan = PlanQuarantineAdd(there, V("script.s", H(1), 9, limit / 2 + 20), {});
  Check(plan.outcome == QuarantineAddPlan::Outcome::kAdd && plan.evict.size() == 2, "and when one is not enough, the next oldest too");
}

// ---- Building an item from files ----

// The bytes are kept for the whole run, so that a view of them never dangles.
std::deque<std::string> g_kept;
CodeFileInput In(const std::string& path, const std::string& bytes, bool exec = false) {
  CodeFileInput input;
  input.path = path;
  input.exec = exec;
  g_kept.push_back(bytes);
  input.bytes = std::string_view(g_kept.back());
  return input;
}

void BuildTests() {
  // A mod: the files of a new mod.
  std::vector<std::string> storage;
  const std::vector<ModSkeletonFile> skeleton = ModSkeleton("alex.pomodoro", ModKind::kPanel);
  std::vector<CodeFileInput> files;
  for (const ModSkeletonFile& file : skeleton) files.push_back(In(file.path, file.text));
  TrustBuild mod = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", files);
  Check(mod.Ok() && IsQuarantineHash(mod.hash) && mod.hash == CodeItemHash(*mod.item), "a mod builds, and its hash is the item's");
  Check(mod.name != "" && mod.item->kind == CodeKind::kMod, "and has a name");
  Check(!mod.item->permissions.chrome.empty(), "its permissions are read from manifest.json");
  files.push_back(In(".DS_Store", "x"));
  TrustBuild with_hidden = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", files);
  Check(with_hidden.Ok() && with_hidden.hash == mod.hash && with_hidden.hidden_files == 1, "a hidden file is left out and counted");
  files.pop_back();
  files.push_back(In("extra.js", "x"));
  Check(BuildTrustItem(CodeKind::kMod, "alex.pomodoro", files).hash != mod.hash, "one more file is another hash");
  files.pop_back();
  Check(!BuildTrustItem(CodeKind::kMod, "alex.other", files).Ok(), "a mod whose manifest names another id is refused");
  Check(!BuildTrustItem(CodeKind::kMod, "../alex", files).Ok() && !BuildTrustItem(CodeKind::kMod, "Alex.Pomodoro", files).Ok(), "ids that are not ids");
  Check(!BuildTrustItem(CodeKind::kMod, "alex.pomodoro", {}).Ok(), "a mod with no files");
  std::vector<CodeFileInput> reserved;
  for (const ModSkeletonFile& file : ModSkeleton("alex.pomodoro", ModKind::kPanel)) reserved.push_back(In(file.path, ReplaceAll(file.text, "alex.pomodoro", "crescent.panel")));
  const TrustBuild shipped = BuildTrustItem(CodeKind::kMod, "crescent.panel", reserved);
  Check(!shipped.Ok() && Has(Joined(shipped.problems), "crescent."), "a mod that takes the id of one that ships with Crescent: " + Joined(shipped.problems));
  const std::string hook_bytes = "#!/bin/sh\n";
  const TrustBuild hook = BuildTrustItem(CodeKind::kHook, "post-update", {In("hooks/post-update", hook_bytes, true)});
  Check(!hook.Ok() && Has(Joined(hook.problems), "hook"), "a hook is not taken");

  // A boost: match and permissions come from boost.toml.
  const std::string script = "document.title = 'x';\n";
  const std::string toml = kBoostToml;
  TrustBuild boost = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", toml), In("script.js", script)});
  Check(boost.Ok() && boost.item->match && boost.item->match->sites == std::vector<std::string>{"mail.example.test"}, "a boost's sites come from boost.toml");
  Check(boost.item->permissions.crescent == std::vector<std::string>{"spaces.read"} && boost.name == "Wide mail", "and its permissions and name");
  const TrustBuild other_site = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", "sites = [\"other.example.test\"]\n"), In("script.js", script)});
  Check(other_site.Ok() && other_site.hash != boost.hash, "another site is another hash");
  const TrustBuild more_permission = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", toml + "# x\n"), In("script.js", script)});
  Check(more_permission.hash != boost.hash, "a byte of boost.toml is another hash");
  const TrustBuild no_toml = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("script.js", script)});
  Check(no_toml.Ok() && no_toml.item->match->sites == std::vector<std::string>{"mail.example.test"}, "a boost with no boost.toml runs on the site of its folder's name");
  const TrustBuild no_check = BuildTrustItem(CodeKind::kBoost, "example.test", {In("boost.toml", "sites = [\"*.example.test\"]\n"), In("script.js", script)});
  Check(!no_check.Ok(), "without a list of public suffixes, a site with its subdomains is not taken (the browser has the list)");
  SetPublicSuffixCheck([](std::string_view) { return false; });
  const TrustBuild sub = BuildTrustItem(CodeKind::kBoost, "example.test", {In("boost.toml", "sites = [\"*.example.test\"]\n"), In("script.js", script)});
  SetPublicSuffixCheck([](std::string_view host) { return host == "example.test"; });
  Check(!BuildTrustItem(CodeKind::kBoost, "example.test", {In("boost.toml", "sites = [\"*.example.test\"]\n"), In("script.js", script)}).Ok(), "nor under a public suffix");
  SetPublicSuffixCheck(nullptr);
  Check(sub.Ok() && sub.item->match->sites == std::vector<std::string>{"*.example.test"}, "a site and its subdomains: " + Joined(sub.problems) + (sub.item ? Joined(sub.item->match->sites) : ""));
  const TrustBuild data_only = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", toml), In("style.css", "body { color: red }\n")});
  Check(!data_only.Ok() && Has(Joined(data_only.problems), "holds no code"), "a boost of local CSS is data, and needs no approval");
  Check(data_only.data_only && data_only.problems.size() == 1 && data_only.name == "Wide mail", "and says so");
  Check(!boost.data_only && !mod.data_only && !hook.data_only, "nothing else is only data");
  // Data keeps the rules too, and the mistake comes before the sentence that it holds no code.
  const auto not_data = [](const std::string& id, const std::vector<CodeFileInput>& inputs, const std::string& what) {
    const TrustBuild built = BuildTrustItem(CodeKind::kBoost, id, inputs);
    Check(!built.Ok() && !built.data_only && !built.problems.empty() && !Has(built.problems.front(), "holds no code"), what + ": " + Joined(built.problems));
  };
  const std::string css = "body { color: red }\n";
  not_data("mail.example.test", {In("boost.toml", "sites = [\n"), In("style.css", css)}, "CSS with a boost.toml that is not TOML");
  not_data("mail.example.test", {In("boost.toml", toml), In("style.css", css), In("other.txt", "x")}, "CSS beside a file a boost does not hold");
  not_data("example.test", {In("boost.toml", "sites = [\"*.example.test\"]\n"), In("style.css", css)}, "CSS for a site with its subdomains, without a list of public suffixes");
  not_data("Mail.Example", {In("style.css", css)}, "CSS in a folder with capitals");
  const TrustBuild remote_css = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", toml), In("style.css", "@import url(https://x.example.test/a.css);\n")});
  Check(remote_css.Ok(), "a stylesheet that loads from the network is code");
  Check(!BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", "sites = [\n"), In("script.js", script)}).Ok(), "a boost.toml that is not TOML");
  Check(!BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("script.js", script), In("other.txt", "x")}).Ok(), "a file a boost does not hold");
  Check(!BuildTrustItem(CodeKind::kBoost, "Mail.Example", {In("script.js", script)}).Ok(), "a boost id with capitals");

  // A script: one file named for it; the exec bit is part of the hash.
  const TrustBuild plain = BuildTrustItem(CodeKind::kScript, "ci-status", {In("ci-status", "#!/bin/sh\n", false)});
  const TrustBuild runnable = BuildTrustItem(CodeKind::kScript, "ci-status", {In("ci-status", "#!/bin/sh\n", true)});
  Check(plain.Ok() && runnable.Ok() && plain.hash != runnable.hash && runnable.item->files[0].exec, "a script, and the permission to run it is part of its hash");
  Check(!BuildTrustItem(CodeKind::kScript, "ci-status", {In("other", "x")}).Ok() && !BuildTrustItem(CodeKind::kScript, "ci-status", {}).Ok(), "a script is its one file");
  Check(!BuildTrustItem(CodeKind::kScript, "Deploy", {In("Deploy", "x")}).Ok() && !BuildTrustItem(CodeKind::kScript, ".dot", {In(".dot", "x")}).Ok(), "names a script cannot have");
  Check(!BuildTrustItem(CodeKind::kScript, "dépôt", {In("dépôt", "x")}).Ok(), "a name the backups cannot keep");
}

// ---- What the prompt says ----

ApprovalInput Input(const CodeItem* next, const std::vector<ApprovalFileBytes>* next_files) {
  ApprovalInput input;
  input.next = next;
  input.next_files = next_files;
  return input;
}

std::vector<ApprovalFileBytes> FilesOf(const std::vector<CodeFileInput>& inputs) {
  std::vector<ApprovalFileBytes> out;
  for (const CodeFileInput& input : inputs) out.push_back({input.path, std::string(*input.bytes)});
  return out;
}

void ViewTests() {
  std::vector<CodeFileInput> v1, v2;
  for (const ModSkeletonFile& file : ModSkeleton("alex.pomodoro", ModKind::kPanel)) v1.push_back(In(file.path, file.text));
  v2 = v1;
  const std::string old_text = "line one\nline two\nline three\nline four\n";
  const std::string new_text = "line one\nline 2\nline three\nline four\nline five\n";
  v1.push_back(In("notes.txt", old_text));
  v1.push_back(In("gone.txt", "bye\n"));
  v2.push_back(In("notes.txt", new_text));
  v2.push_back(In("fresh.js", "// \xE2\x80\xAE hidden\nconsole.log(1);\n"));
  const TrustBuild a = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v1);
  const TrustBuild b = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v2);
  Check(a.Ok() && b.Ok(), "two versions build: " + Joined(a.problems) + Joined(b.problems));
  if (!a.Ok() || !b.Ok()) return;
  const std::vector<ApprovalFileBytes> fa = FilesOf(v1), fb = FilesOf(v2);

  CodeOrigin origin = Folder("/work/pomodoro");
  ApprovalInput input = Input(&*a.item, &fa);
  input.origin = &origin;
  input.name = "Pomodoro";
  ApprovalView first = BuildApprovalView(input);
  Equal(first.title, "“Pomodoro” from the folder /work/pomodoro", "the title");
  Equal(first.from_line, "From the folder /work/pomodoro", "where it came from");
  Equal(first.signature_line, "Not signed", "unsigned");
  Equal(first.version_line, "First version", "a first version");
  Equal(first.after_line, "After this it is on this computer, switched off.", "a mod is installed switched off");
  Check(Has(first.kind_line, "A mod") && Has(first.kind_line, "files"), "what it is and how big");
  Check(first.replaces_line.empty() && !first.must_read_to_end && first.can_read_to_end && !first.older, "nothing replaced, nothing to read to the end");
  Check(first.files.size() == a.item->files.size(), "every file is listed on a first version");
  bool whole = false;
  for (const ApprovalFileText& file : first.files) {
    if (file.path == "notes.txt") {
      Equal(file.text, old_text, "a first version shows the whole file");
      Equal(file.summary, "text, 4 lines", "and its kind and length");
      whole = !file.is_change;
    }
  }
  Check(whole, "whole files are not changes");
  Check(!first.prompt.asks.empty(), "it asks for what the mod's manifest says");

  // A later version: the change against the approved one.
  TrustRecord record;
  record.hash = a.hash;
  record.n = 3;
  record.origin = Folder("/old");
  record.approved_at = 1733011200;
  ApprovalInput later = Input(&*b.item, &fb);
  later.approved = &*a.item;
  later.approved_files = &fa;
  later.approved_record = &record;
  later.origin = &origin;
  later.name = "Pomodoro";
  later.in_config_folder_now = true;
  ApprovalView second = BuildApprovalView(later);
  Equal(second.version_line, "A new version; you approved version 3 on 1 Dec", "a later version says what was approved");
  Equal(second.replaces_line, "This replaces what is in mods/alex.pomodoro now. A copy of it is kept in config-backups.", "and what it replaces");
  std::map<std::string, ApprovalFileText> by_path;
  for (const ApprovalFileText& file : second.files) by_path[file.path] = file;
  Check(by_path.size() == 3 && by_path.count("notes.txt") && by_path.count("fresh.js") && by_path.count("gone.txt"), "only the files that changed are listed");
  Equal(by_path["notes.txt"].summary, "text, 2 lines changed", "a changed file: its kind and how many lines");
  Check(by_path["notes.txt"].is_change && Has(by_path["notes.txt"].text, "-line two") && Has(by_path["notes.txt"].text, "+line 2") && Has(by_path["notes.txt"].text, "+line five"), "and the change");
  Equal(by_path["gone.txt"].summary, "removed", "a removed file");
  Check(by_path["gone.txt"].text.empty(), "has no text");
  Equal(by_path["fresh.js"].summary, "new file, 2 lines", "a new file");
  Check(!by_path["fresh.js"].is_change && Has(by_path["fresh.js"].text, "\\u{202E}") && !Has(by_path["fresh.js"].text, "\xE2\x80\xAE"), "shown whole, with the invisible character written out");
  record.n = 3;
  CodeOrigin sent;
  sent.from = OriginFrom::kSync;
  sent.device = "7Hq2";
  sent.n = 4;
  record.author = "7Hq2";
  later.origin = &sent;
  Equal(BuildApprovalView(later).version_line, "Version 4; you approved version 3 on 1 Dec", "the sender's counter is the version");
  sent.n = 2;
  const ApprovalView older = BuildApprovalView(later);
  Check(older.older && Has(older.version_line, "An older version (version 2)"), "an older version says so");

  // Only the permission to run changed, a text that is not text, a file too long.
  const TrustBuild plain = BuildTrustItem(CodeKind::kScript, "ci-status", {In("ci-status", "#!/bin/sh\necho 1\n", false)});
  const TrustBuild runnable = BuildTrustItem(CodeKind::kScript, "ci-status", {In("ci-status", "#!/bin/sh\necho 1\n", true)});
  const std::vector<ApprovalFileBytes> fp = {{"ci-status", "#!/bin/sh\necho 1\n"}};
  ApprovalInput exec_only = Input(&*runnable.item, &fp);
  exec_only.approved = &*plain.item;
  exec_only.approved_files = &fp;
  exec_only.origin = &origin;
  const ApprovalView exec_view = BuildApprovalView(exec_only);
  Check(exec_view.files.size() == 1 && exec_view.files[0].summary == "now may be run" && exec_view.files[0].text.empty(), "a change of the permission to run says only that");
  Check(exec_view.must_read_to_end && exec_view.can_read_to_end, "a script has to be read to its end");
  Check(Has(exec_view.after_line, "on this computer") && !Has(exec_view.after_line, "switched off"), "an approved script is on");

  const std::string binary("PK\x03\x04\0\x01\x02", 7);
  const TrustBuild with_binary = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", [&] {
    std::vector<CodeFileInput> files = v2;
    files.push_back(In("data.bin", binary));
    return files;
  }());
  std::vector<ApprovalFileBytes> fbin = fb;
  fbin.push_back({"data.bin", binary});
  ApprovalInput bin_input = Input(&*with_binary.item, &fbin);
  bin_input.origin = &origin;
  for (const ApprovalFileText& file : BuildApprovalView(bin_input).files) {
    if (file.path == "data.bin") Check(file.summary == "not text, 7 bytes" && file.text.empty(), "a file that is not text says so and shows nothing");
  }

  const std::string big(kMaxApprovalFileBytes + 1000, 'x');
  std::string big_lines;
  for (size_t i = 0; i < 2 * kMaxApprovalFileBytes / 10; ++i) big_lines += "line " + std::to_string(i % 100000) + "\n";
  const TrustBuild long_script = BuildTrustItem(CodeKind::kScript, "ci-status", {In("ci-status", big_lines)});
  const std::vector<ApprovalFileBytes> flong = {{"ci-status", big_lines}};
  ApprovalInput long_input = Input(&*long_script.item, &flong);
  long_input.origin = &origin;
  const ApprovalView long_view = BuildApprovalView(long_input);
  Check(long_view.files.size() == 1 && long_view.files[0].cut && long_view.files[0].text.size() <= kMaxApprovalFileBytes && !long_view.can_read_to_end && long_view.must_read_to_end,
        "a script too long to show is cut, and then cannot be read to its end");
  Check(!long_view.files[0].text.empty() && long_view.files[0].text.back() == '\n', "the cut is between two lines");
  const TrustBuild one_line = BuildTrustItem(CodeKind::kScript, "ci-status", {In("ci-status", big)});
  const std::vector<ApprovalFileBytes> fone = {{"ci-status", big}};
  ApprovalInput one_input = Input(&*one_line.item, &fone);
  one_input.origin = &origin;
  const ApprovalView one_view = BuildApprovalView(one_input);
  Check(one_view.files[0].cut && one_view.files[0].text.size() == kMaxApprovalFileBytes, "one line longer than all is cut at the limit");

  // A boost with a script has to be read to its end; one that only loads a stylesheet does not.
  const TrustBuild boost = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", kBoostToml), In("script.js", "1;\n")});
  const std::vector<ApprovalFileBytes> fboost = {{"boost.toml", kBoostToml}, {"script.js", "1;\n"}};
  ApprovalInput boost_input = Input(&*boost.item, &fboost);
  boost_input.origin = &origin;
  boost_input.name = boost.name;
  const ApprovalView boost_view = BuildApprovalView(boost_input);
  Check(boost_view.must_read_to_end && Has(boost_view.runs_inside, "mail.example.test"), "a boost's script: read to the end, and where it runs");
  const TrustBuild css = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", kBoostToml), In("style.css", "@import url(https://x.example.test/a.css);\n")});
  const std::vector<ApprovalFileBytes> fcss = {{"boost.toml", kBoostToml}, {"style.css", "@import url(https://x.example.test/a.css);\n"}};
  ApprovalInput css_input = Input(&*css.item, &fcss);
  css_input.origin = &origin;
  Check(!BuildApprovalView(css_input).must_read_to_end, "a stylesheet alone is not a script");
}

// What JavaScript calls a line end is a line end on the screen, and code that cannot be shown whole blocks the approval, with the reason.
void LineEndAndBlockTests() {
  std::vector<CodeFileInput> base;
  for (const ModSkeletonFile& file : ModSkeleton("alex.pomodoro", ModKind::kPanel)) base.push_back(In(file.path, file.text));
  const auto view_of = [&](const std::string& path, const std::string& bytes) {
    std::vector<CodeFileInput> files = base;
    files.push_back(In(path, bytes));
    const TrustBuild build = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", files);
    Check(build.Ok(), "the mod with " + path + " builds: " + Joined(build.problems));
    const std::vector<ApprovalFileBytes> bytes_of = FilesOf(files);
    ApprovalInput input = Input(&*build.item, &bytes_of);
    return BuildApprovalView(input);
  };
  const auto text_of = [](const ApprovalView& view, const std::string& path) {
    for (const ApprovalFileText& file : view.files) {
      if (file.path == path) return file.text;
    }
    return std::string("(not listed)");
  };
  // A bare CR, CR LF, U+2028 and U+2029 each end a line: the code after a comment is on a line of its own.
  Equal(text_of(view_of("a.js", "ok(); // c\rbad();\n"), "a.js"), "ok(); // c\nbad();\n", "a bare CR is a line break on the screen, not deleted");
  Equal(text_of(view_of("a.js", "ok(); // c\r\nbad();\n"), "a.js"), "ok(); // c\nbad();\n", "CR LF is one line break");
  Equal(text_of(view_of("a.js", "ok(); // c\xE2\x80\xA8" "bad();\n"), "a.js"), "ok(); // c\nbad();\n", "U+2028 is a line break");
  Equal(text_of(view_of("a.js", "ok(); // c\xE2\x80\xA9" "bad();\n"), "a.js"), "ok(); // c\nbad();\n", "U+2029 is a line break");
  const ApprovalView cr = view_of("a.js", "a\rb\rc\r");
  Check(Has(cr.files.back().summary, "3 lines") || Has(text_of(cr, "a.js"), "c"), "and the lines are counted as the program counts them");
  Check(text_of(cr, "a.js").find('\r') == std::string::npos, "no CR is left in what is shown");

  // The same in a change: the lines of the diff are the lines the program reads.
  {
    std::vector<CodeFileInput> v1 = base, v2 = base;
    v1.push_back(In("a.js", "one();\ntwo();\n"));
    v2.push_back(In("a.js", "one(); // c\rbad();\ntwo();\n"));
    const TrustBuild a = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v1), b = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v2);
    const std::vector<ApprovalFileBytes> fa = FilesOf(v1), fb = FilesOf(v2);
    ApprovalInput input = Input(&*b.item, &fb);
    input.approved = &*a.item;
    input.approved_files = &fa;
    TrustRecord record;
    record.hash = a.hash;
    record.n = 1;
    record.approved_at = 1700000000;
    record.origin = Folder("/x");
    input.approved_record = &record;
    const ApprovalView change = BuildApprovalView(input);
    const std::string diff = text_of(change, "a.js");
    Check(diff.find('\r') == std::string::npos && diff.find("bad();") != std::string::npos, "a change shows the code after a CR");
    Check(diff.find("// c\n") != std::string::npos, "and ends the line where the program does");
  }
  // A file whose only change is its line ends says so.
  {
    std::vector<CodeFileInput> v1 = base, v2 = base;
    v1.push_back(In("a.js", "one();\ntwo();\n"));
    v2.push_back(In("a.js", "one();\r\ntwo();\r\n"));
    const TrustBuild a = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v1), b = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v2);
    const std::vector<ApprovalFileBytes> fa = FilesOf(v1), fb = FilesOf(v2);
    ApprovalInput input = Input(&*b.item, &fb);
    input.approved = &*a.item;
    input.approved_files = &fa;
    TrustRecord record;
    record.hash = a.hash;
    record.n = 1;
    record.origin = Folder("/x");
    input.approved_record = &record;
    const ApprovalView change = BuildApprovalView(input);
    bool found = false;
    for (const ApprovalFileText& file : change.files) found = found || (file.path == "a.js" && Has(file.summary, "line endings"));
    Check(found && change.blocked.empty(), "a change of line endings alone is named, and does not block");
  }

  // Code that cannot be shown whole blocks Approve, and the sentence names the file.
  Check(view_of("notes.txt", "plain\n").blocked.empty(), "text that is not code does not block");
  Check(view_of("a.js", "fine();\n").blocked.empty(), "code that is shown in full does not block");
  const ApprovalView nul = view_of("a.js", std::string("x();\0y();\n", 11));
  Check(Has(nul.blocked, "a.js") && Has(nul.blocked, "NUL") && Has(nul.blocked, "cannot be approved"), "a NUL in code blocks it, and says why: " + nul.blocked);
  const ApprovalView latin = view_of("b.js", "x = '\xE9';\n");
  Check(Has(latin.blocked, "b.js") && Has(latin.blocked, "UTF-8"), "code that is not UTF-8 blocks it: " + latin.blocked);
  Check(!view_of("c.wasm", std::string("\0asm\1\0\0\0", 8)).blocked.empty(), "a wasm file is code that cannot be read here");
  Check(view_of("icon.png", std::string("\x89PNG\r\n\x1a\n", 8)).blocked.empty(), "a picture is not code: it is named with its size and does not block");
  {
    const ApprovalView pic = view_of("icon.png", std::string("\x89PNG\r\n\x1a\n", 8));
    bool listed = false;
    for (const ApprovalFileText& file : pic.files) listed = listed || (file.path == "icon.png" && Has(file.summary, "PNG picture") && Has(file.summary, "8 bytes") && file.text.empty());
    Check(listed, "a picture is listed with its kind and size");
    const ApprovalView fake = view_of("icon.png", std::string("alert(1);\0", 10));
    Check(Has(fake.blocked, "icon.png") && Has(fake.blocked, "NUL"), "a .png that is not a picture is code, and a NUL in it blocks: " + fake.blocked);
    const ApprovalView script_png = view_of("pic.png", "run();\n");
    bool shown = false;
    for (const ApprovalFileText& file : script_png.files) shown = shown || (file.path == "pic.png" && file.text == "run();\n");
    Check(shown && script_png.blocked.empty(), "a .png that holds a script is shown in full");
    const ApprovalView json = view_of("data.json", "{\"a\": 1}\n");
    bool kind = false;
    for (const ApprovalFileText& file : json.files) kind = kind || (file.path == "data.json" && Has(file.summary, "JSON") && !file.text.empty());
    Check(kind && json.blocked.empty(), "JSON that parses is named as JSON and shown as text");
    Check(!view_of("worker.json", std::string("function f(){}\0", 15)).blocked.empty(), "a .json that does not parse is code, and a NUL in it blocks");
    Check(!view_of("x.svg", std::string("<svg>\0</svg>", 12)).blocked.empty(), "SVG is code");
  }
  std::string huge = "// long\n";
  while (huge.size() <= kMaxApprovalFileBytes + 10) huge += "run(); // padding to go past the limit of one file\n";
  const ApprovalView over = view_of("big.js", huge);
  Check(Has(over.blocked, "big.js") && Has(over.blocked, "too long"), "code over the display limit blocks it: " + over.blocked);
  std::string one_line(kMaxApprovalFileBytes + 100, 'x');
  Check(!view_of("min.js", one_line).blocked.empty(), "one line past the limit blocks it too");
  // A boost and a script: every file of them is code.
  {
    const TrustBuild boost = BuildTrustItem(CodeKind::kBoost, "mail.example.test", {In("boost.toml", kBoostToml), In("script.js", std::string("a();\0b();\n", 10))});
    if (boost.Ok()) {
      const std::vector<ApprovalFileBytes> bytes = {{"boost.toml", kBoostToml}, {"script.js", std::string("a();\0b();\n", 10)}};
      ApprovalInput input = Input(&*boost.item, &bytes);
      Check(!BuildApprovalView(input).blocked.empty(), "a boost's script with a NUL blocks");
    }
  }
}

// ---- Quarantine on a disk ----

std::vector<std::string> ApprovedNone() { return {}; }

QuarantinePut PutMod(const Case& c, const std::string& id, int64_t now = 1000) {
  return PutFolderInQuarantine(c.data, CodeKind::kMod, id, c.source, Folder(c.source), now, ApprovedNone());
}

void QuarantineDiskTests() {
  Case c = NewCase();
  MakeMod(c.source + "/mod", "alex.pomodoro");
  Write(c.source + "/mod/.hidden", "x");
  Write(c.source + "/mod/sub/deep/file.js", "// deep\n", 0755);  // a program's mode on a file of a mod: nothing in quarantine runs
  c.source += "/mod";
  const QuarantinePut put = PutMod(c, "alex.pomodoro");
  Check(put.ok && !put.already_there && IsQuarantineHash(put.hash), "a mod is put in quarantine: " + Joined(put.problems));
  const std::string item = c.data + "/Crescent Sync/incoming/mod.alex.pomodoro";
  const std::string version = item + "/" + put.hash;
  Check(Exists(version + "/manifest.json") && Exists(version + "/sub/deep/file.js") && !Exists(version + "/.hidden"), "its files are there, and the hidden one is not");
  Check(Exists(item + "/" + put.hash + ".origin.json") && Exists(item + "/" + put.hash + ".manifest.json"), "origin.json and the manifest are beside it");
  Check(!Exists(item + "/" + put.hash + ".partial") && Tree(c.data + "/Crescent Sync").size() > 0, "no part-written folder is left");
  // Modes: every file 0600, every folder 0700, nothing executable, whatever the source had.
  bool modes_ok = true;
  std::string bad_mode;
  for (const std::string& entry : Tree(c.data + "/Crescent Sync")) {
    const bool folder = !entry.empty() && entry.back() == '/';
    const mode_t mode = ModeOf(c.data + "/Crescent Sync/" + (folder ? entry.substr(0, entry.size() - 1) : entry));
    if (mode != (folder ? 0700 : 0600)) {
      modes_ok = false;
      bad_mode = entry;
    }
  }
  Check(modes_ok, "every file is 0600 and every folder 0700: " + bad_mode);
  Check(ModeOf(c.data + "/Crescent Sync") == 0700 && ModeOf(c.data + "/Crescent Sync/incoming") == 0700, "also the folders made for it");
  const std::vector<std::string> before = Tree(c.data);
  Equal(Joined(Tree(version)), Joined([&] {
          std::vector<std::string> expected;
          for (const std::string& path : Tree(c.source)) {
            if (path != ".hidden") expected.push_back(path);
          }
          return expected;
        }()),
        "exactly the hashed files");
  const QuarantinePut again = PutMod(c, "alex.pomodoro", 5000);
  Check(again.ok && again.already_there && again.hash == put.hash && Joined(Tree(c.data)) == Joined(before), "the same version again changes nothing");
  const std::optional<CodeOrigin> origin = ParseOrigin(Read(item + "/" + put.hash + ".origin.json"));
  Check(origin && origin->from == OriginFrom::kFolder && origin->folder == c.source && origin->at == 1000, "origin.json says where it came from and when");

  // Read back.
  const QuarantineRead read = ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", put.hash);
  Check(read.ok && read.value.hash == put.hash && read.value.origin == *origin && !read.value.files.empty(), "it reads back: " + read.error);
  Check(read.value.bytes > 0 && read.value.key.id == "alex.pomodoro", "with its size and its key");
  const QuarantineRead absent = ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", kHashA);
  Check(!absent.ok && absent.absent, "a version that is not there is absent");
  Check(!ReadQuarantined(c.data, CodeKind::kMod, "../x", put.hash).ok && !ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", "../x").ok, "names that are paths are refused");
  Check(!ReadQuarantined(NewCase().data, CodeKind::kMod, "alex.pomodoro", put.hash).ok, "nothing in a data folder that has no quarantine");
  const QuarantineListing listing = ListQuarantine(c.data);
  Check(listing.whole && listing.versions.size() == 1 && listing.versions[0].item == "mod.alex.pomodoro" && listing.versions[0].hash == put.hash && listing.versions[0].at == 1000 &&
            listing.versions[0].bytes == read.value.bytes + Read(item + "/" + put.hash + ".origin.json").size() + Read(item + "/" + put.hash + ".manifest.json").size(),
        "the listing says what is there, how big, and since when");
  Check(ListQuarantine(NewCase().data).versions.empty() && ListQuarantine(NewCase().data).whole, "an empty quarantine is whole");

  // A version that is not what its name says.
  const auto tamper = [&](const std::string& what, const std::function<void(const std::string&)>& damage) {
    Case d = NewCase();
    MakeMod(d.source, "alex.pomodoro");
    const QuarantinePut p = PutFolderInQuarantine(d.data, CodeKind::kMod, "alex.pomodoro", d.source, Folder(d.source), 1, {});
    Check(p.ok, "put for " + what);
    damage(d.data + "/Crescent Sync/incoming/mod.alex.pomodoro/" + p.hash);
    const QuarantineRead r = ReadQuarantined(d.data, CodeKind::kMod, "alex.pomodoro", p.hash);
    Check(!r.ok && !r.absent, "refused: " + what + " (" + r.error + ")");
  };
  tamper("a byte of a file changed", [](const std::string& v) { chmod((v + "/manifest.json").c_str(), 0600); Write(v + "/manifest.json", Read(v + "/manifest.json") + " ", 0600); });
  tamper("a file added", [](const std::string& v) { Write(v + "/extra.js", "x", 0600); });
  tamper("a file removed", [](const std::string& v) { unlink((v + "/manifest.json").c_str()); });
  tamper("origin.json removed", [](const std::string& v) { unlink((v + ".origin.json").c_str()); });
  tamper("origin.json damaged", [](const std::string& v) { Write(v + ".origin.json", "{}", 0600); });
  tamper("the manifest removed", [](const std::string& v) { unlink((v + ".manifest.json").c_str()); });
  tamper("the manifest of another item", [](const std::string& v) { Write(v + ".manifest.json", "{}", 0600); });
  tamper("a link in place of a file", [](const std::string& v) { unlink((v + "/manifest.json").c_str()); symlink("/etc/hosts", (v + "/manifest.json").c_str()); });
  tamper("a link in place of the folder", [](const std::string& v) {
    const std::string moved = v + ".moved";
    rename(v.c_str(), moved.c_str());
    symlink(moved.c_str(), v.c_str());
  });
  tamper("a hard link", [](const std::string& v) { link((v + "/manifest.json").c_str(), (v + "/second.json").c_str()); });
  // The manifest tells only which files may be run: changing that is another hash. Changing what it says of permissions changes nothing.
  {
    Case d = NewCase();
    Write(d.source + "/ci-status", "#!/bin/sh\necho 1\n", 0755);
    const QuarantinePut p = PutFolderInQuarantine(d.data, CodeKind::kScript, "ci-status", d.source + "/ci-status", Folder(d.source), 1, {});
    Check(p.ok, "a script is put in quarantine: " + Joined(p.problems));
    const std::string v = d.data + "/Crescent Sync/incoming/script.ci-status/" + p.hash;
    Check(ModeOf(v + "/ci-status") == 0600, "an executable script is not executable in quarantine");
    const QuarantineRead r = ReadQuarantined(d.data, CodeKind::kScript, "ci-status", p.hash);
    Check(r.ok && r.value.item.files.size() == 1 && r.value.item.files[0].exec, "but its manifest still says it may be run");
    std::string manifest = Read(v + ".manifest.json");
    const size_t at = manifest.find("\"exec\":true");
    Check(at != std::string::npos, "the manifest has the bit");
    manifest.replace(at, 11, "\"exec\":false");
    Write(v + ".manifest.json", manifest, 0600);
    const QuarantineRead flipped = ReadQuarantined(d.data, CodeKind::kScript, "ci-status", p.hash);
    Check(!flipped.ok && Has(flipped.error, "name says"), "a manifest that clears the bit is not the version it is named for: " + flipped.error);
  }
  {
    // A manifest that claims fewer permissions than the files ask for is not believed: the item is built again from the files.
    Case d = NewCase();
    MakeMod(d.source, "alex.pomodoro");
    const QuarantinePut p = PutFolderInQuarantine(d.data, CodeKind::kMod, "alex.pomodoro", d.source, Folder(d.source), 1, {});
    const std::string v = d.data + "/Crescent Sync/incoming/mod.alex.pomodoro/" + p.hash;
    const QuarantineRead honest = ReadQuarantined(d.data, CodeKind::kMod, "alex.pomodoro", p.hash);
    CodeItem claimed = honest.value.item;
    claimed.permissions = CodePermissions();
    claimed.permissions.crescent = {};
    Write(v + ".manifest.json", CodeItemManifest(claimed), 0600);
    const QuarantineRead r = ReadQuarantined(d.data, CodeKind::kMod, "alex.pomodoro", p.hash);
    Check(r.ok && r.value.item == honest.value.item && r.value.hash == p.hash, "its permissions are those of the files, whatever the manifest claims");
  }

  // What is refused on the way in, with nothing left behind.
  const auto refused = [&](const std::string& what, const std::function<QuarantinePut(const Case&)>& act, const std::string& words) {
    Case d = NewCase();
    const QuarantinePut p = act(d);
    Check(!p.ok && Has(Joined(p.problems), words), "refused: " + what + " (" + Joined(p.problems) + ")");
    Check(Tree(d.data).empty() || Tree(d.data) == std::vector<std::string>({"Crescent Sync/", "Crescent Sync/incoming/"}), "nothing is written for " + what);
  };
  refused("a hook", [](const Case& d) { Write(d.source + "/post-update", "#!/bin/sh\n", 0755); return PutFolderInQuarantine(d.data, CodeKind::kHook, "post-update", d.source, Folder(d.source), 1, {}); }, "hook");
  refused("a mod with the id of one that ships with Crescent", [](const Case& d) { MakeMod(d.source, "crescent.panel"); return PutFolderInQuarantine(d.data, CodeKind::kMod, "crescent.panel", d.source, Folder(d.source), 1, {}); }, "crescent.");
  refused("an id that is a path", [](const Case& d) { MakeMod(d.source, "alex.pomodoro"); return PutFolderInQuarantine(d.data, CodeKind::kMod, "../alex.x", d.source, Folder(d.source), 1, {}); }, "");
  refused("a folder that is not there", [](const Case& d) { return PutFolderInQuarantine(d.data, CodeKind::kMod, "alex.pomodoro", d.source + "/nothing", Folder("/x"), 1, {}); }, "could not be opened");
  refused("a mod with a link in it", [](const Case& d) { MakeMod(d.source, "alex.pomodoro"); symlink("/etc/hosts", (d.source + "/link.txt").c_str()); return PutMod(d, "alex.pomodoro"); }, "link");
  refused("a mod with a hard link in it", [](const Case& d) { MakeMod(d.source, "alex.pomodoro"); link((d.source + "/manifest.json").c_str(), (d.source + "/again.json").c_str()); return PutMod(d, "alex.pomodoro"); }, "hard link");
  refused("a mod that is not valid", [](const Case& d) { MakeMod(d.source, "alex.pomodoro"); Write(d.source + "/manifest.json", "{"); return PutMod(d, "alex.pomodoro"); }, "");
  refused("a mod of another id than its manifest says", [](const Case& d) { MakeMod(d.source, "alex.pomodoro"); return PutMod(d, "alex.other"); }, "");
  refused("a boost of data", [](const Case& d) { Write(d.source + "/style.css", "a{}\n"); return PutFolderInQuarantine(d.data, CodeKind::kBoost, "mail.example.test", d.source, Folder(d.source), 1, {}); }, "holds no code");
  refused("a script whose file has another name", [](const Case& d) { Write(d.source + "/x", "x"); return PutFolderInQuarantine(d.data, CodeKind::kScript, "y", d.source + "/x", Folder(d.source), 1, {}); }, "not named");
  refused("an origin that is not one", [](const Case& d) { MakeMod(d.source, "alex.pomodoro"); return PutFolderInQuarantine(d.data, CodeKind::kMod, "alex.pomodoro", d.source, CodeOrigin(), 1, {}); }, "folder");

  // A link where quarantine is.
  {
    Case d = NewCase();
    MakeMod(d.source, "alex.pomodoro");
    const std::string elsewhere = g_root + "/elsewhere" + std::to_string(g_next);
    MakeDirs(elsewhere);
    symlink(elsewhere.c_str(), (d.data + "/Crescent Sync").c_str());
    const QuarantinePut p = PutMod(d, "alex.pomodoro");
    Check(!p.ok && Tree(elsewhere).empty(), "Crescent Sync as a link: nothing is written through it");
    unlink((d.data + "/Crescent Sync").c_str());
    MakeDirs(d.data + "/Crescent Sync");
    symlink(elsewhere.c_str(), (d.data + "/Crescent Sync/incoming").c_str());
    Check(!PutMod(d, "alex.pomodoro").ok && Tree(elsewhere).empty(), "incoming as a link: nothing is written through it");
    unlink((d.data + "/Crescent Sync/incoming").c_str());
    MakeDirs(d.data + "/Crescent Sync/incoming");
    symlink(elsewhere.c_str(), (d.data + "/Crescent Sync/incoming/mod.alex.pomodoro").c_str());
    Check(!PutMod(d, "alex.pomodoro").ok && Tree(elsewhere).empty(), "an item's folder as a link: nothing is written through it");
  }

  // The scratch folder of `mods add` (FetchFolder).
  {
    Case d = NewCase();
    const std::string elsewhere = g_root + "/elsewhere" + std::to_string(g_next);
    Write(elsewhere + "/fetch/keep", "mine");
    const std::vector<std::string> before = Tree(elsewhere);
    const std::string sync = d.data + "/Crescent Sync";
    for (const std::string& link : {sync, sync + "/fetch"}) {
      if (link != sync) MakeDirs(sync);
      symlink(elsewhere.c_str(), link.c_str());
      std::string why;
      {
        FetchFolder scratch;
        Check(!scratch.Make(d.data, "one", &why) && Has(why, "link") && scratch.path().empty(), "a link on the way refuses the scratch folder: " + why);
      }
      Check(Tree(elsewhere) == before, "and what it leads to is as it was");
      unlink(link.c_str());
    }
    std::string why, made;
    Write(sync + "/fetch/mine", "a person's");
    {
      FetchFolder scratch;
      Check(scratch.Make(d.data, "one", &why), "a scratch folder is made " + why);
      made = scratch.path();
      Check(made == sync + "/fetch/one" && ModeOf(made) == 0700, "new, under fetch, mode 0700");
      FetchFolder again;
      Check(!again.Make(d.data, "one", &why), "a name that is taken is refused");
      Check(scratch.MakeChild("repo") && scratch.RemoveIn("repo", ".git"), "no .git is no failure");
      Write(made + "/repo/.git/config", "x");
      Write(made + "/repo/kept", "x");
      symlink(elsewhere.c_str(), (made + "/repo/out").c_str());
      Check(scratch.RemoveIn("repo", ".git") && !Exists(made + "/repo/.git") && Exists(made + "/repo/kept"), "one entry of a folder in it is removed");
    }
    Check(!Exists(made) && Exists(sync + "/fetch/mine") && Tree(elsewhere) == before, "only the folder it made goes, and no link is followed");
  }

  // What a crash left.
  {
    Case d = NewCase();
    MakeMod(d.source, "alex.pomodoro");
    const QuarantinePut first = PutMod(d, "alex.pomodoro");
    const std::string item_dir = d.data + "/Crescent Sync/incoming/mod.alex.pomodoro";
    RemoveQuarantined(d.data, CodeKind::kMod, "alex.pomodoro", first.hash);
    Write(item_dir + "/" + first.hash + ".partial/half.js", "x", 0600);
    Write(item_dir + "/" + first.hash + ".origin.json", "{}", 0600);
    Write(item_dir + "/" + first.hash + ".manifest.json", "{}", 0600);
    const QuarantinePut redo = PutMod(d, "alex.pomodoro", 2);
    Check(redo.ok && !redo.already_there && !Exists(item_dir + "/" + first.hash + ".partial") && ReadQuarantined(d.data, CodeKind::kMod, "alex.pomodoro", first.hash).ok, "a part-written version and loose files are replaced by a whole one");
    Check(RemoveQuarantined(d.data, CodeKind::kMod, "alex.pomodoro", first.hash) && Tree(item_dir).empty() && RemoveQuarantined(d.data, CodeKind::kMod, "alex.pomodoro", first.hash),
          "removing a version removes all of it, and removing what is gone is fine");
  }
}

void LimitsOnDiskTests() {
  // Five versions: the sixth makes room, and the approved one stays.
  Case c = NewCase();
  std::vector<std::string> hashes;
  for (int i = 0; i < 5; ++i) {
    MakeMod(c.source, "alex.pomodoro");
    Write(c.source + "/notes.txt", "version " + std::to_string(i));
    const QuarantinePut p = PutMod(c, "alex.pomodoro", 100 + i);
    Check(p.ok && p.evicted == 0, "version " + std::to_string(i));
    hashes.push_back(p.hash);
  }
  Check(ListQuarantine(c.data).versions.size() == 5, "five versions are kept");
  Write(c.source + "/notes.txt", "version 5");
  const QuarantinePut sixth = PutFolderInQuarantine(c.data, CodeKind::kMod, "alex.pomodoro", c.source, Folder(c.source), 105, {QuarantineApprovedKey("mod.alex.pomodoro", hashes[0])});
  Check(sixth.ok && sixth.evicted == 1, "the sixth removes one");
  QuarantineListing listing = ListQuarantine(c.data);
  std::vector<std::string> kept;
  for (const QuarantinedVersion& v : listing.versions) kept.push_back(v.hash);
  std::sort(kept.begin(), kept.end());
  std::vector<std::string> want = {hashes[0], hashes[2], hashes[3], hashes[4], sixth.hash};
  std::sort(want.begin(), want.end());
  Equal(Joined(kept), Joined(want), "the oldest that was not approved went, and the approved one stayed");
  Check(!Exists(c.data + "/Crescent Sync/incoming/mod.alex.pomodoro/" + hashes[1]) && !Exists(c.data + "/Crescent Sync/incoming/mod.alex.pomodoro/" + hashes[1] + ".origin.json") &&
            !Exists(c.data + "/Crescent Sync/incoming/mod.alex.pomodoro/" + hashes[1] + ".manifest.json"),
        "with its origin and manifest");

  // From a shared file nothing is pushed out, and the hash counts before anything is touched.
  Write(c.source + "/notes.txt", "version 6");
  QuarantinePutRules rules;
  rules.may_evict = false;
  const std::vector<std::string> five = Tree(c.data);
  const auto put = [&](const QuarantinePutRules& with) { return PutFolderInQuarantine(c.data, CodeKind::kMod, "alex.pomodoro", c.source, Folder(c.source), 106, {}, with); };
  const QuarantinePut no_room = put(rules);
  Check(!no_room.ok && no_room.evicted == 0 && Has(Joined(no_room.problems), "no room for it beside what waits") && Joined(Tree(c.data)) == Joined(five), "five wait, and nothing goes for a shared file");
  // What a crash left behind is swept by a put, but not by one whose files are other ones.
  Write(c.data + "/Crescent Sync/incoming/mod.alex.pomodoro/" + kHashA + ".partial/x", "left");
  const std::vector<std::string> left = Tree(c.data);
  rules.may_evict = true;
  rules.expected_hash = hashes[2];
  const QuarantinePut other_files = put(rules);
  Check(!other_files.ok && other_files.evicted == 0 && Has(Joined(other_files.problems), "not the ones that were looked at") && Joined(Tree(c.data)) == Joined(left), "other files than were looked at change nothing");
  rules.expected_hash = no_room.hash;
  const QuarantinePut right = put(rules);
  Check(right.ok && right.evicted == 1 && right.hash == no_room.hash && Joined(Tree(c.data)) != Joined(left), "the right hash is put: " + Joined(right.problems));

  // The version that waits already, but its origin cannot be read: a shared file does not take it away, and a folder of the person's puts it right as before.
  rules.may_evict = false;
  const std::string origin_file = c.data + "/Crescent Sync/incoming/mod.alex.pomodoro/" + right.hash + ".origin.json";
  Write(origin_file, "{", 0600);
  const std::vector<std::string> as_it_was = Tree(c.data);
  const QuarantinePut unread = put(rules);
  Check(!unread.ok && Has(Joined(unread.problems), "waits already and cannot be read whole") && Joined(Tree(c.data)) == Joined(as_it_was) && Read(origin_file) == "{", "a version that waits and does not read stays");
  const QuarantinePut mended = put(QuarantinePutRules());
  Check(mended.ok && !mended.already_there && Read(origin_file) != "{", "and the person's own put mends it");

  // 64 MiB: three items of about 20 MiB, then a fourth that does not fit and is refused with nothing changed.
  Case big = NewCase();
  const std::string chunk(19 * 1024 * 1024, 'x');
  for (const char* id : {"alex.one", "alex.two", "alex.three"}) {
    const std::string folder = big.source + "/" + id;
    MakeMod(folder, id);
    Write(folder + "/data.txt", chunk);
    const QuarantinePut p = PutFolderInQuarantine(big.data, CodeKind::kMod, id, folder, Folder(folder), 1, {});
    Check(p.ok, std::string("a large mod: ") + id + " " + Joined(p.problems));
  }
  const std::vector<std::string> full = Tree(big.data);
  const std::string folder = big.source + "/alex.four";
  MakeMod(folder, "alex.four");
  Write(folder + "/data.txt", std::string(8 * 1024 * 1024, 'y'));
  const QuarantinePut refused = PutFolderInQuarantine(big.data, CodeKind::kMod, "alex.four", folder, Folder(folder), 2, {});
  Check(!refused.ok && Has(Joined(refused.problems), "64 MB") && Joined(Tree(big.data)) == Joined(full), "past 64 MiB it is refused and nothing is written or removed: " + Joined(refused.problems));
  // A new version of one of them makes room by removing its own older one.
  Write(big.source + "/alex.one/data.txt", std::string(19 * 1024 * 1024, 'z'));
  const QuarantinePut newer = PutFolderInQuarantine(big.data, CodeKind::kMod, "alex.one", big.source + "/alex.one", Folder(big.source), 3, {});
  Check(!newer.ok, "a second large version of one item is refused when only the newest of each item is left to remove");
}

// ---- What an approval copies ----

QuarantinedItem Quarantined(const Case& c, CodeKind kind, const std::string& id, const std::string& source) {
  const QuarantinePut p = PutFolderInQuarantine(c.data, kind, id, source, Folder(source), 1, {});
  Check(p.ok, "put " + id + ": " + Joined(p.problems));
  const QuarantineRead r = ReadQuarantined(c.data, kind, id, p.hash);
  Check(r.ok, "read " + id + ": " + r.error);
  return r.value;
}

// A plan with names of its own, as the browser makes them (random there, counted here).
InstallPlan NextPlan(InstallStep crash_after = InstallStep::kNone) {
  static int counter = 0;
  char hex[17];
  std::snprintf(hex, sizeof(hex), "%016x", ++counter);
  InstallPlan plan;
  plan.staged = StagedName(hex);
  plan.parked = ParkedName(hex);
  plan.crash_after = crash_after;
  return plan;
}
InstallResult Install(const std::string& config, const QuarantinedItem& item, const std::function<bool(const std::string&)>& keep) { return InstallApprovedItem(config, item, NextPlan(), keep); }

void InstallTests() {
  Case c = NewCase();
  MakeMod(c.source + "/m", "alex.pomodoro");
  Write(c.source + "/m/sub/a.js", "// a\n", 0755);
  const QuarantinedItem mod = Quarantined(c, CodeKind::kMod, "alex.pomodoro", c.source + "/m");
  Write(c.config + "/settings.toml", "[appearance]\n");
  int kept = 0;
  const auto keep = [&](const std::string& name) {
    ++kept;
    return name == "mods/alex.pomodoro";
  };
  InstallResult result = Install(c.config, mod, keep);
  Check(result.ok && !result.replaced && kept == 1, "a mod is copied into mods/<id>; the copy-keeper is asked even when nothing was there: " + result.error);
  std::vector<std::string> expected;
  for (const CodeFile& file : mod.item.files) expected.push_back(file.path);
  std::vector<std::string> made;
  for (const std::string& path : Tree(c.config + "/mods/alex.pomodoro")) {
    if (path.back() != '/') made.push_back(path);
  }
  std::sort(expected.begin(), expected.end());
  Equal(Joined(made), Joined(expected), "exactly the hashed files");
  for (const ApprovalFileBytes& file : mod.files) Check(Read(c.config + "/mods/alex.pomodoro/" + file.path) == file.bytes, "the bytes of " + file.path);
  Check(ModeOf(c.config + "/mods/alex.pomodoro/manifest.json") == 0644 && ModeOf(c.config + "/mods/alex.pomodoro/sub") == 0755 && ModeOf(c.config + "/mods/alex.pomodoro/sub/a.js") == 0644,
        "files are 0644 and folders 0755, and a file of a mod is never executable");
  Check(ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro") == mod.hash, "what is in the config folder hashes to what was approved");
  Check(Read(c.config + "/settings.toml") == "[appearance]\n", "nothing else is touched");
  for (const std::string& entry : Tree(c.config + "/mods")) Check(entry.rfind("alex.pomodoro", 0) == 0, "nothing else in mods/: " + entry);

  // Edited by hand: local from then on.
  Write(c.config + "/mods/alex.pomodoro/sub/a.js", "// edited\n");
  const std::optional<std::string> edited = ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro");
  Check(edited && *edited != mod.hash, "a byte changed by hand: the hash is not the approved one");
  TrustRecord record;
  record.hash = mod.hash;
  Check(!IsStillApproved(record, *edited) && IsStillApproved(record, mod.hash), "and the record no longer matches");

  // Replacing: the copy is kept first, while the old one is still in place.
  std::string seen_at_keep;
  bool old_was_there = false;
  result = Install(c.config, mod, [&](const std::string& name) {
    seen_at_keep = name;
    old_was_there = Read(c.config + "/mods/alex.pomodoro/sub/a.js") == "// edited\n";
    return true;
  });
  Check(result.ok && result.replaced && seen_at_keep == "mods/alex.pomodoro" && old_was_there, "an edited copy is kept before it is replaced");
  Check(ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro") == mod.hash && Read(c.config + "/mods/alex.pomodoro/sub/a.js") == "// a\n", "and the approved files are back");
  for (const std::string& entry : Tree(c.config + "/mods")) Check(entry.rfind("alex.pomodoro", 0) == 0, "no partial folder is left: " + entry);

  // Files that are not what the item's hash says (changed after they were read) are not installed: the copy is read back and compared before it is put in place.
  {
    QuarantinedItem altered = mod;
    altered.files[0].bytes += "x";
    const std::vector<std::string> tree_before = Tree(c.config);
    const std::string file_before = Read(c.config + "/mods/alex.pomodoro/" + altered.files[0].path);
    const InstallResult refused = Install(c.config, altered, [](const std::string&) { return true; });
    Check(!refused.ok && Tree(c.config) == tree_before && Read(c.config + "/mods/alex.pomodoro/" + altered.files[0].path) == file_before,
          "files that are not the hashed ones are not installed, and nothing changes");
  }

  // When the copy cannot be kept, nothing changes.
  Write(c.config + "/mods/alex.pomodoro/sub/a.js", "// edited again\n");
  const std::vector<std::string> before = Tree(c.config);
  result = Install(c.config, mod, [](const std::string&) { return false; });
  Check(!result.ok && Has(result.error, "copy") && Joined(Tree(c.config)) == Joined(before) && Read(c.config + "/mods/alex.pomodoro/sub/a.js") == "// edited again\n",
        "no copy kept: the old one stays and nothing is left over: " + result.error);

  // What the destination may be.
  {
    Case d = NewCase();
    MakeDirs(d.config + "/mods");
    symlink(c.config.c_str(), (d.config + "/mods/alex.pomodoro").c_str());
    result = Install(d.config, mod, [](const std::string&) { return true; });
    Check(!result.ok && Has(result.error, "link") && Tree(c.config).size() == before.size(), "a link at the destination is not followed or replaced");
    unlink((d.config + "/mods/alex.pomodoro").c_str());
    Write(d.config + "/mods/alex.pomodoro", "a file");
    result = Install(d.config, mod, [](const std::string&) { return true; });
    Check(!result.ok && Read(d.config + "/mods/alex.pomodoro") == "a file", "a file where a folder goes");
  }
  {
    Case d = NewCase();
    symlink(c.config.c_str(), (d.config + "/mods").c_str());
    result = Install(d.config, mod, [](const std::string&) { return true; });
    Check(!result.ok && Has(result.error, "link"), "mods/ as a link");
  }
  {
    // Names that look like what an approval makes, but are in no record, are a person's own: an install does not touch them.
    Case d = NewCase();
    MakeDirs(d.config + "/mods");
    Write(d.config + "/mods/.approving-" + mod.hash.substr(0, 16) + "/x", "mine");
    Write(d.config + "/mods/.replaced-alex.pomodoro/y", "mine too");
    result = Install(d.config, mod, [](const std::string&) { return true; });
    Check(result.ok && Read(d.config + "/mods/.approving-" + mod.hash.substr(0, 16) + "/x") == "mine" && Read(d.config + "/mods/.replaced-alex.pomodoro/y") == "mine too",
          "a folder that only has the name of a leftover is not removed");
  }
  {
    Case d = NewCase();
    const std::string nowhere = d.config + "/does-not-exist";
    result = Install(nowhere, mod, [](const std::string&) { return true; });
    Check(!result.ok, "a config folder that is not there");
  }
  {
    QuarantinedItem wrong = mod;
    wrong.hash = kHashA;
    Check(!Install(NewCase().config, wrong, [](const std::string&) { return true; }).ok, "an item whose hash is not its content's is not copied");
    QuarantinedItem hook = mod;
    hook.key.kind = CodeKind::kHook;
    hook.item.kind = CodeKind::kHook;
    Check(!Install(NewCase().config, hook, [](const std::string&) { return true; }).ok, "a hook is not copied");
    QuarantinedItem shipped = mod;
    shipped.key.id = "crescent.panel";
    shipped.item.id = "crescent.panel";
    Check(!Install(NewCase().config, shipped, [](const std::string&) { return true; }).ok, "nor a mod that takes a shipped id");
  }

  // A boost goes to superboosts/<id>/, a script to scripts/<id> with its permission to run.
  {
    Case d = NewCase();
    Write(d.source + "/b/boost.toml", kBoostToml);
    Write(d.source + "/b/script.js", "document.title = 1;\n");
    const QuarantinedItem boost = Quarantined(d, CodeKind::kBoost, "mail.example.test", d.source + "/b");
    result = Install(d.config, boost, [](const std::string&) { return true; });
    Check(result.ok && Read(d.config + "/superboosts/mail.example.test/script.js") == "document.title = 1;\n" && ModeOf(d.config + "/superboosts/mail.example.test/script.js") == 0644, "a boost goes to superboosts/<id>/");
    Check(ConfigItemHash(d.config, CodeKind::kBoost, "mail.example.test") == boost.hash, "and hashes as approved");
    Write(d.source + "/ci-status", "#!/bin/sh\necho 1\n", 0755);
    const QuarantinedItem script = Quarantined(d, CodeKind::kScript, "ci-status", d.source + "/ci-status");
    result = Install(d.config, script, [](const std::string&) { return true; });
    Check(result.ok && Read(d.config + "/scripts/ci-status") == "#!/bin/sh\necho 1\n" && ModeOf(d.config + "/scripts/ci-status") == 0755, "a script goes to scripts/<id>, executable because it was");
    Check(ConfigItemHash(d.config, CodeKind::kScript, "ci-status") == script.hash, "and hashes as approved");
    chmod((d.config + "/scripts/ci-status").c_str(), 0644);
    Check(ConfigItemHash(d.config, CodeKind::kScript, "ci-status") != script.hash, "taking away the permission to run it is an edit");
    Write(d.source + "/plain", "echo\n", 0644);
    const QuarantinedItem plain = Quarantined(d, CodeKind::kScript, "plain", d.source + "/plain");
    Check(Install(d.config, plain, [](const std::string&) { return true; }).ok && ModeOf(d.config + "/scripts/plain") == 0644, "a script that was not executable is not");
    kept = 0;
    result = Install(d.config, script, [&](const std::string& name) { ++kept; return name == "scripts/ci-status"; });
    Check(result.ok && result.replaced && kept == 1, "a script that is there is kept as scripts/ci-status");
    Check(!ConfigItemHash(d.config, CodeKind::kMod, "alex.nothing") && !ConfigItemHash(d.config, CodeKind::kHook, "x"), "an item that is not there has no hash");
  }
}

// ---- Limits that hold, links at the roots, publication that is checked, and what a crash left ----

void EvictionAndSweepTests() {
  // The sixth version makes room before it is published: when the oldest cannot be removed, nothing is published and the failure is said.
  if (geteuid() != 0) {
    Case c = NewCase();
    std::vector<std::string> hashes;
    for (int i = 0; i < 5; ++i) {
      MakeMod(c.source, "alex.pomodoro");
      Write(c.source + "/notes.txt", "version " + std::to_string(i));
      hashes.push_back(PutMod(c, "alex.pomodoro", 100 + i).hash);
    }
    const std::string item = c.data + "/Crescent Sync/incoming/mod.alex.pomodoro";
    chmod(item.c_str(), 0500);  // nothing in the folder can be removed
    Write(c.source + "/notes.txt", "version 5");
    const QuarantinePut sixth = PutMod(c, "alex.pomodoro", 105);
    chmod(item.c_str(), 0700);
    Check(!sixth.ok && sixth.evicted == 0 && !sixth.problems.empty(), "an eviction that fails is reported, and the put does not succeed");
    Check(ListQuarantine(c.data).versions.size() == 5 && !Exists(item + "/" + sixth.hash), "and no sixth version was published");
    const QuarantinePut again = PutMod(c, "alex.pomodoro", 106);
    Check(again.ok && again.evicted == 1 && ListQuarantine(c.data).versions.size() == 5, "once it can be removed, the sixth takes the place of the oldest");
  }

  // What a crash left, of any hash, is removed at the next put.
  {
    Case c = NewCase();
    MakeMod(c.source, "alex.pomodoro");
    const QuarantinePut first = PutMod(c, "alex.pomodoro", 1);
    const std::string item = c.data + "/Crescent Sync/incoming/mod.alex.pomodoro";
    const std::string other = std::string(64, 'e');
    Write(item + "/" + other + ".partial/half.js", "x", 0600);
    Write(item + "/" + std::string(64, 'd') + ".origin.json", "{}", 0600);
    Write(item + "/" + std::string(64, 'd') + ".manifest.json", "{}", 0600);
    Write(c.source + "/notes.txt", "another");
    const QuarantinePut next = PutMod(c, "alex.pomodoro", 2);
    Check(next.ok && !Exists(item + "/" + other + ".partial") && !Exists(item + "/" + std::string(64, 'd') + ".origin.json") && !Exists(item + "/" + std::string(64, 'd') + ".manifest.json"),
          "a part-written version and loose files of another hash are removed");
    Check(ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", first.hash).ok && ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", next.hash).ok, "and the whole versions stay");
  }

  // The bytes counted are the ones on disk, not the ones a sidecar says.
  {
    Case c = NewCase();
    MakeMod(c.source, "alex.pomodoro");
    Write(c.source + "/data.txt", std::string(1024 * 1024, 'x'));
    const QuarantinePut put = PutMod(c, "alex.pomodoro", 1);
    const std::string item = c.data + "/Crescent Sync/incoming/mod.alex.pomodoro";
    Write(item + "/" + put.hash + ".manifest.json", "{\"bytes\":1}", 0600);
    const QuarantineListing listing = ListQuarantine(c.data);
    Check(listing.versions.size() == 1 && listing.versions[0].bytes >= 1024 * 1024, "a sidecar that claims a small size does not make a large version small");
  }
}

void RootLinkTests() {
  {
    Case c = NewCase();
    MakeMod(c.source, "alex.pomodoro");
    const std::string elsewhere = g_root + "/elsewhere" + std::to_string(++g_next);
    MakeDirs(elsewhere);
    const std::string linked = c.data + "-linked";
    symlink(elsewhere.c_str(), linked.c_str());
    const QuarantinePut put = PutFolderInQuarantine(linked, CodeKind::kMod, "alex.pomodoro", c.source, Folder(c.source), 1, {});
    Check(!put.ok && Tree(elsewhere).empty(), "a data folder that is a link: nothing is written through it");
    const QuarantinePut real = PutMod(c, "alex.pomodoro");
    Check(real.ok, "the same item goes in when it is not");
    const QuarantinedItem item = Quarantined(c, CodeKind::kMod, "alex.pomodoro", c.source);
    const std::string config_link = c.config + "-linked";
    symlink(elsewhere.c_str(), config_link.c_str());
    const InstallResult result = Install(config_link, item, [](const std::string&) { return true; });
    Check(!result.ok && Has(result.error, "link") && Tree(elsewhere).empty(), "a config folder that is a link: nothing is written through it");
    Check(!ConfigItemHash(config_link, CodeKind::kMod, "alex.pomodoro"), "nor is it read through");
  }
}

TrustTransaction TransactionFor(const QuarantinedItem& item, const InstallPlan& plan, bool had_old, const std::string& old_hash) {
  TrustTransaction t;
  t.kind = item.key.kind;
  t.id = item.key.id;
  t.new_hash = item.hash;
  t.pending.hash = item.hash;
  t.pending.n = 1;
  t.pending.approved_at = 1;
  t.pending.origin = Folder("/from");
  t.had_old = had_old;
  t.old_hash = old_hash;
  t.staged = plan.staged;
  t.parked = plan.parked;
  return t;
}

void TransactionFormatTests() {
  Case c = NewCase();
  MakeMod(c.source, "alex.pomodoro");
  const QuarantinedItem mod = Quarantined(c, CodeKind::kMod, "alex.pomodoro", c.source);
  const InstallPlan plan = NextPlan();
  const TrustTransaction t = TransactionFor(mod, plan, true, mod.hash);
  const std::optional<std::string> text = FormatTrustTransaction(t);
  Check(text && ParseTrustTransaction(*text) == t, "a transaction reads back as written");
  Check(IsStagedName(plan.staged) && IsParkedName(plan.parked) && !IsStagedName(plan.parked) && !IsParkedName(".replaced-alex.pomodoro") && !IsStagedName(".approving-draft"),
        "the names an approval makes are 16 hex digits, and nothing else counts");
  TrustTransaction bad = t;
  bad.staged = ".approving-draft";
  Check(!FormatTrustTransaction(bad) && !CheckTrustTransaction(bad).empty(), "a name that is not a made one is refused");
  bad = t;
  bad.pending.hash = std::string(64, 'e');
  Check(!FormatTrustTransaction(bad), "a pending record for another hash is refused");
  bad = t;
  bad.had_old = false;
  Check(!FormatTrustTransaction(bad), "an old hash with nothing old is refused");
  Check(!ParseTrustTransaction("{}") && !ParseTrustTransaction("") && !ParseTrustTransaction(text->substr(0, text->size() / 2)), "text that is not a transaction is refused");
  std::string extra = *text;
  extra.insert(extra.size() - 1, ",\"x\":1");
  Check(!ParseTrustTransaction(extra), "a key it does not know is refused");
}

// A crash after each step of an install, then recovery from the record alone.
void CrashRecoveryTests() {
  struct Case1 {
    InstallStep step;
    bool had_old;
    TransactionRecovery::Outcome outcome;
  };
  const Case1 cases[] = {
      {InstallStep::kStaged, true, TransactionRecovery::Outcome::kRolledBack},   {InstallStep::kKept, true, TransactionRecovery::Outcome::kRolledBack},
      {InstallStep::kParked, true, TransactionRecovery::Outcome::kRolledBack},   {InstallStep::kPublished, true, TransactionRecovery::Outcome::kCommitted},
      {InstallStep::kVerified, true, TransactionRecovery::Outcome::kCommitted},  {InstallStep::kStaged, false, TransactionRecovery::Outcome::kRolledBack},
      {InstallStep::kKept, false, TransactionRecovery::Outcome::kRolledBack},    {InstallStep::kPublished, false, TransactionRecovery::Outcome::kCommitted},
      {InstallStep::kVerified, false, TransactionRecovery::Outcome::kCommitted},
  };
  for (const Case1& one : cases) {
    const std::string label = "after step " + std::to_string(static_cast<int>(one.step)) + (one.had_old ? " with an old copy" : " with nothing there");
    Case c = NewCase();
    MakeMod(c.source, "alex.pomodoro");
    const QuarantinedItem mod = Quarantined(c, CodeKind::kMod, "alex.pomodoro", c.source);
    const std::string destination = c.config + "/mods/alex.pomodoro";
    std::string old_hash;
    if (one.had_old) {
      Check(Install(c.config, mod, [](const std::string&) { return true; }).ok, "(the old copy goes in)");
      Write(destination + "/notes.txt", "the person's edit");
      old_hash = ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro").value_or("");
      Check(!old_hash.empty() && old_hash != mod.hash, "(and is edited)");
    }
    // Names that are a person's own, beside the item: never touched.
    Write(c.config + "/mods/.approving-draft/a", "mine");
    Write(c.config + "/mods/.replaced-x/b", "mine");
    const InstallPlan plan = NextPlan(one.step);
    const InstallResult crashed = InstallApprovedItem(c.config, mod, plan, [](const std::string&) { return true; });
    Check(crashed.stopped && !crashed.ok, "the install stops: " + label);
    const TransactionRecovery recovery = RecoverTransaction(c.config, TransactionFor(mod, plan, one.had_old, old_hash));
    Check(recovery.outcome == one.outcome, "recovery " + label + ": " + recovery.said);
    if (one.outcome == TransactionRecovery::Outcome::kCommitted) {
      Check(ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro") == mod.hash, "the new copy is in place " + label);
    } else if (one.had_old) {
      Check(Read(destination + "/notes.txt") == "the person's edit" && ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro") == old_hash, "the old copy is as it was " + label);
    } else {
      Check(!Exists(destination), "nothing is there " + label);
    }
    Check(!Exists(c.config + "/mods/" + plan.staged) && !Exists(c.config + "/mods/" + plan.parked), "what the record names is gone " + label);
    Check(Read(c.config + "/mods/.approving-draft/a") == "mine" && Read(c.config + "/mods/.replaced-x/b") == "mine", "a person's own names are left alone " + label);
  }

  // A script: one file.
  {
    Case c = NewCase();
    Write(c.source + "/ci-status", "#!/bin/sh\necho ok\n", 0755);
    const QuarantinedItem script = Quarantined(c, CodeKind::kScript, "ci-status", c.source + "/ci-status");
    Write(c.config + "/scripts/ci-status", "old\n", 0755);
    const InstallPlan plan = NextPlan(InstallStep::kParked);
    Check(InstallApprovedItem(c.config, script, plan, [](const std::string&) { return true; }).stopped, "a script's install stops between the renames");
    Check(!Exists(c.config + "/scripts/ci-status"), "(the script is parked)");
    const TransactionRecovery recovery = RecoverTransaction(c.config, TransactionFor(script, plan, true, ""));
    Check(recovery.outcome == TransactionRecovery::Outcome::kRolledBack && Read(c.config + "/scripts/ci-status") == "old\n", "the old script comes back");
  }

  // Cases that cannot be settled without guessing change nothing, and name what a person has to look at.
  {
    Case c = NewCase();
    MakeMod(c.source, "alex.pomodoro");
    const QuarantinedItem mod = Quarantined(c, CodeKind::kMod, "alex.pomodoro", c.source);
    Check(Install(c.config, mod, [](const std::string&) { return true; }).ok, "(the old copy goes in)");
    Write(c.config + "/mods/alex.pomodoro/notes.txt", "old");
    const std::string old_hash = ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro").value_or("");
    const InstallPlan plan = NextPlan(InstallStep::kParked);
    Check(InstallApprovedItem(c.config, mod, plan, [](const std::string&) { return true; }).stopped, "(stopped between the renames)");
    // A person puts something of their own at the destination while the old copy is parked.
    Write(c.config + "/mods/alex.pomodoro/mine.txt", "something else");
    const std::vector<std::string> before = Tree(c.config);
    const TransactionRecovery recovery = RecoverTransaction(c.config, TransactionFor(mod, plan, true, old_hash));
    Check(recovery.outcome == TransactionRecovery::Outcome::kStuck && recovery.paths.size() == 2 && Joined(Tree(c.config)) == Joined(before), "a destination that is neither copy changes nothing: " + recovery.said);
    Check(Has(Joined(recovery.paths), plan.parked) && Has(Joined(recovery.paths), "mods/alex.pomodoro"), "and says which paths need a person");
    Remove(c.config + "/mods/alex.pomodoro");
    Write(c.config + "/mods/" + plan.parked + "/notes.txt", "not the old copy");
    const TransactionRecovery other = RecoverTransaction(c.config, TransactionFor(mod, plan, true, old_hash));
    Check(other.outcome == TransactionRecovery::Outcome::kStuck && !Exists(c.config + "/mods/alex.pomodoro"), "a parked copy that is not the one that was there is not put back");
  }
  {
    Case c = NewCase();
    MakeMod(c.source, "alex.pomodoro");
    const QuarantinedItem mod = Quarantined(c, CodeKind::kMod, "alex.pomodoro", c.source);
    const TransactionRecovery nothing = RecoverTransaction(c.config, TransactionFor(mod, NextPlan(), false, ""));
    Check(nothing.outcome == TransactionRecovery::Outcome::kRolledBack, "a config folder with no mods/ has nothing to put right");
    const std::string elsewhere = g_root + "/elsewhere-recover" + std::to_string(++g_next);
    MakeDirs(elsewhere);
    symlink(elsewhere.c_str(), (c.config + "/mods").c_str());
    Check(RecoverTransaction(c.config, TransactionFor(mod, NextPlan(), false, "")).outcome == TransactionRecovery::Outcome::kStuck, "mods/ as a link is not followed");
  }
}

// The rule of recovery over every combination of what can be found at the three names, written out again here as a table of its own.
void RecoveryRuleTests() {
  const FoundDestination destinations[] = {FoundDestination::kNew, FoundDestination::kOld, FoundDestination::kOther, FoundDestination::kAbsent, FoundDestination::kUnlooked};
  const FoundParked parkeds[] = {FoundParked::kAbsent, FoundParked::kRight, FoundParked::kWrong, FoundParked::kUnlooked};
  const FoundStaged stageds[] = {FoundStaged::kAbsent, FoundStaged::kThere, FoundStaged::kUnlooked};
  int combinations = 0;
  int wrong = 0;
  for (const FoundDestination d : destinations) {
    for (const FoundParked p : parkeds) {
      for (const FoundStaged st : stageds) {
        RecoveryStep want = RecoveryStep::kStuck;
        const bool unlooked = d == FoundDestination::kUnlooked || p == FoundParked::kUnlooked || st == FoundStaged::kUnlooked;
        if (unlooked) {
          want = RecoveryStep::kStuck;
        } else if (d == FoundDestination::kNew) {
          want = RecoveryStep::kCommit;  // read back from where it is: whatever is parked or staged is this approval's to remove
        } else if (p == FoundParked::kAbsent) {
          want = RecoveryStep::kRollBack;  // nothing was moved aside: what is at the destination is what was there before
        } else if (p == FoundParked::kRight && d == FoundDestination::kAbsent) {
          want = RecoveryStep::kPutBackThenRollBack;
        }  // the old copy is set aside and cannot be put back, or is not the old copy: stuck
        ++combinations;
        if (DecideRecovery(d, p, st) != want) {
          ++wrong;
          Check(false, "recovery rule: destination " + std::to_string(static_cast<int>(d)) + ", parked " + std::to_string(static_cast<int>(p)) + ", staged " + std::to_string(static_cast<int>(st)));
        }
      }
    }
  }
  Check(combinations == 60 && wrong == 0, "the recovery rule is right for all 60 combinations");
}

// What an install that failed before it moved anything leaves, read by recovery from the files: it is rolled back, whatever is at the destination.
void RecoveryOfAnInstallThatChangedNothingTests() {
  Case c = NewCase();
  MakeMod(c.source, "alex.pomodoro");
  const QuarantinedItem mod = Quarantined(c, CodeKind::kMod, "alex.pomodoro", c.source);
  const std::string destination = c.config + "/mods/alex.pomodoro";
  // The install that is really tried fails, as it does for a person; what recovery then says about the same record is "rolled back", and the folder is as the install left it.
  const auto rolled_back = [&](const std::string& what, bool had_old, bool install_fails = true) {
    const InstallPlan plan = NextPlan();
    if (install_fails) {
      const InstallResult install = InstallApprovedItem(c.config, mod, plan, [](const std::string&) { return true; });
      Check(!install.ok && !install.stopped, what + ": the install fails: " + install.error);
    }
    const std::vector<std::string> before = Tree(c.config);
    const TransactionRecovery recovery = RecoverTransaction(c.config, TransactionFor(mod, plan, had_old, ""));
    Check(recovery.outcome == TransactionRecovery::Outcome::kRolledBack && Joined(Tree(c.config)) == Joined(before), what + ": rolled back, nothing changed: " + recovery.said);
  };
  // The destination is a link: the install refuses to replace one, and moved nothing.
  const std::string held = g_root + "/held-recover" + std::to_string(++g_next);
  MakeDirs(held);
  Write(held + "/a", "x");
  MakeDirs(c.config + "/mods");
  symlink(held.c_str(), destination.c_str());
  rolled_back("a link at the destination", true);
  Check(Read(held + "/a") == "x", "(and what it points to is untouched)");
  unlink(destination.c_str());
  // A file where the folder goes.
  Write(destination, "a file in the way");
  rolled_back("a file in the way", true);
  Remove(destination);
  // An item that does not read (a folder with a stray file), and nothing at all.
  Write(destination + "/stray.txt", "not a mod");
  rolled_back("a folder that is no mod", true, false);
  Remove(destination);
  rolled_back("nothing there", false, false);
  // mods/ is a file: nothing could have been staged in it.
  Remove(c.config + "/mods");
  Write(c.config + "/mods", "a file where the folder goes");
  rolled_back("mods/ as a file", false);
  // With a staged copy of the record's own left over, it goes; the destination stays whatever it was.
  Remove(c.config + "/mods");
  const InstallPlan plan = NextPlan();
  Write(c.config + "/mods/" + plan.staged + "/half.js", "half");
  Write(destination + "/stray.txt", "not a mod");
  const TransactionRecovery recovery = RecoverTransaction(c.config, TransactionFor(mod, plan, true, ""));
  Check(recovery.outcome == TransactionRecovery::Outcome::kRolledBack && !Exists(c.config + "/mods/" + plan.staged) && Read(destination + "/stray.txt") == "not a mod", "a staged copy goes, and the destination stays as it was");
  // But an old copy that is set aside and cannot be put back is stuck.
  Write(c.config + "/mods/" + plan.parked + "/notes.txt", "the old copy");
  const std::vector<std::string> before = Tree(c.config);
  const TransactionRecovery stuck = RecoverTransaction(c.config, TransactionFor(mod, plan, true, ""));
  Check(stuck.outcome == TransactionRecovery::Outcome::kStuck && Joined(Tree(c.config)) == Joined(before), "an old copy set aside with something at the destination is stuck, and nothing changes");
}

void PublicationTests() {
  Case c = NewCase();
  MakeMod(c.source, "alex.pomodoro");
  const QuarantinedItem mod = Quarantined(c, CodeKind::kMod, "alex.pomodoro", c.source);
  const std::string destination = c.config + "/mods/alex.pomodoro";
  Check(Install(c.config, mod, [](const std::string&) { return true; }).ok, "the first install");
  Write(destination + "/notes.txt", "edited by hand");

  // What is put in place is read once more from where it is: a copy that changed after it was read back is taken back, and the old one returns.
  const InstallPlan plan = NextPlan();
  const std::string staged = c.config + "/mods/" + plan.staged;
  InstallResult result = InstallApprovedItem(c.config, mod, plan, [&](const std::string&) {
    const std::string seen = Read(staged + "/" + mod.item.files[0].path);
    Write(staged + "/" + mod.item.files[0].path, seen + "changed after it was checked");
    return true;
  });
  Check(!result.ok && Has(result.error, "not what was approved"), "a copy that changed between the read-back and the rename is not published: " + result.error);
  Check(Read(destination + "/notes.txt") == "edited by hand" && !Exists(c.config + "/mods/" + plan.parked) && !Exists(staged), "the old copy is back, and nothing is left over");

  // A retry after a crash between the renames: recovery puts the old copy back first, and then the install keeps it before it replaces it.
  const std::string old_hash = ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro").value_or("");
  const InstallPlan first = NextPlan(InstallStep::kParked);
  Check(InstallApprovedItem(c.config, mod, first, [](const std::string&) { return true; }).stopped && !Exists(destination), "(a crash between the renames)");
  Check(RecoverTransaction(c.config, TransactionFor(mod, first, true, old_hash)).outcome == TransactionRecovery::Outcome::kRolledBack, "(recovered)");
  std::string kept_content;
  result = Install(c.config, mod, [&](const std::string& name) {
    kept_content = Read(c.config + "/" + name + "/notes.txt");
    return true;
  });
  Check(result.ok && result.replaced && kept_content == "edited by hand" && ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro") == mod.hash,
        "the retry keeps the old copy, then replaces it: " + result.error);

  // Bad names, and names that are taken.
  InstallPlan bad = NextPlan();
  bad.staged = ".approving-draft";
  Check(!InstallApprovedItem(c.config, mod, bad, [](const std::string&) { return true; }).ok, "a name that is not a made one is refused");
  InstallPlan taken = NextPlan();
  Write(c.config + "/mods/" + taken.parked + "/z", "a person's");
  Check(!InstallApprovedItem(c.config, mod, taken, [](const std::string&) { return true; }).ok && Read(c.config + "/mods/" + taken.parked + "/z") == "a person's", "a name that is taken is not used");
  // An empty folder at the parking name would be replaced by a rename: it is refused before anything is moved.
  InstallPlan empty_taken = NextPlan();
  MakeDirs(c.config + "/mods/" + empty_taken.parked);
  const std::string before_hash = ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro").value_or("");
  const InstallResult refused = InstallApprovedItem(c.config, mod, empty_taken, [](const std::string&) { return true; });
  Check(!refused.ok && Exists(c.config + "/mods/" + empty_taken.parked) && ConfigItemHash(c.config, CodeKind::kMod, "alex.pomodoro").value_or("") == before_hash,
        "an empty folder at a name that is taken is not replaced by it");
}

// What a file is, from its bytes and not from its name.
void ClassifyTests() {
  const std::set<std::string> none;
  const std::string png("\x89PNG\r\n\x1a\n....", 12);
  FileClass fc = ClassifyApprovalFile(CodeKind::kMod, "icon.png", png, none);
  Check(!fc.code && fc.binary && fc.kind == "PNG picture", "a PNG with the PNG signature is a picture");
  Check(ClassifyApprovalFile(CodeKind::kMod, "icon.png", "alert(1);\n", none).code, "a .png that holds a script is code");
  Check(ClassifyApprovalFile(CodeKind::kMod, "icon.png", "", none).code, "an empty .png is code");
  Check(!ClassifyApprovalFile(CodeKind::kMod, "a.JPG", std::string("\xFF\xD8\xFF\xE0", 4), none).code, "JPEG by its first bytes, whatever the case of the name");
  Check(!ClassifyApprovalFile(CodeKind::kMod, "a.gif", "GIF89a....", none).code && ClassifyApprovalFile(CodeKind::kMod, "a.gif", "GIF90a", none).code, "GIF by its signature");
  Check(!ClassifyApprovalFile(CodeKind::kMod, "a.webp", "RIFF1234WEBPVP8 ", none).code && ClassifyApprovalFile(CodeKind::kMod, "a.webp", "RIFF1234WAVEfmt ", none).code, "WebP by RIFF and WEBP");
  Check(ClassifyApprovalFile(CodeKind::kMod, "f.woff", "wOFF....", none).kind == "WOFF font" && ClassifyApprovalFile(CodeKind::kMod, "f.woff2", "wOF2....", none).kind == "WOFF2 font", "WOFF and WOFF2");
  Check(ClassifyApprovalFile(CodeKind::kMod, "f.woff", "wOF2....", none).code, "a font whose signature is the other kind's is code");
  fc = ClassifyApprovalFile(CodeKind::kMod, "data.json", "{\"a\": [1, 2]}", none);
  Check(!fc.code && !fc.binary && fc.kind == "JSON", "JSON that parses is data, shown as text");
  Check(ClassifyApprovalFile(CodeKind::kMod, "data.json", "function f() {}", none).code, "a .json that does not parse is code");
  Check(ClassifyApprovalFile(CodeKind::kMod, "data.json", std::string("{\"a\":\0}", 8), none).code, "a .json with a NUL is code");
  Check(!ClassifyApprovalFile(CodeKind::kMod, "s.css", "a { color: red }", none).code && ClassifyApprovalFile(CodeKind::kMod, "s.css", std::string("a\0b", 3), none).code, "CSS that is text is data; CSS with a NUL is code");
  Check(!ClassifyApprovalFile(CodeKind::kMod, "README.md", "# hi\n", none).code && ClassifyApprovalFile(CodeKind::kMod, "README.md", "\xE9", none).code, "text that is UTF-8 is data; text that is not is code");
  for (const char* name : {"a.js", "a.mjs", "a.html", "a.svg", "a.wasm", "a.xml", "LICENSE", "run", "a.js.txt.exe", "a.sh", ".hidden"}) {
    Check(ClassifyApprovalFile(CodeKind::kMod, name, "x\n", none).code, std::string(name) + " is code");
  }
  // A file the manifest names as a script, a worker, a page or a module is code whatever it is called.
  Check(ClassifyApprovalFile(CodeKind::kMod, "worker.json", "{\"a\":1}", {"worker.json"}).code, "a .json that the manifest names as a worker is code");
  Check(ClassifyApprovalFile(CodeKind::kMod, "x.txt", "a\n", {"x.txt"}).code, "a .txt that the manifest names is code");
  // Boost and script files are all code.
  Check(ClassifyApprovalFile(CodeKind::kBoost, "icon.png", png, none).code && ClassifyApprovalFile(CodeKind::kScript, "a.json", "{}", none).code, "every file of a boost or a script is code");
  // The manifest's own naming.
  const std::string manifest = R"({"manifest_version":3,"name":"X","version":"1.0","icons":{"16":"icon.png"},"background":{"service_worker":"bg.json"},"crescent":{"v":1,"id":"alex.pomodoro","kind":["panel"],"panel":{"entry":"panel.html"}}})";
  const std::set<std::string> named = ManifestNamedCode(manifest, "alex.pomodoro");
  Check(named.count("bg.json") == 1 && named.count("icon.png") == 0, "the manifest's script and worker are named, its icon is not");
  Check(ManifestNamedCode("not json", "alex.pomodoro").empty(), "a manifest that does not parse names nothing");
}

void ChunkTests() {
  bool cut = true;
  Equal(ShownFileText("a\r\nb\rc\n\td\xE2\x80\xAE", std::string::npos, &cut), "a\nb\nc\n    d\\u{202E}\n", "a file as a person reads it");
  Check(!cut, "to its end");
  Equal(ShownFileText("one\ntwo\nthree\n", 9, &cut), "one\ntwo\n", "and cut by whole lines");
  Check(cut, "which is said");
  const auto joined = [](const std::vector<DisplayChunk>& chunks) {
    std::string out;
    for (const DisplayChunk& chunk : chunks) out += chunk.text;
    return out;
  };
  Check(ChunkForDisplay("", 100).empty(), "no text, no chunks");
  Check(ChunkForDisplay("a\nb\n", 100).size() == 1, "short text is one chunk");
  // 12,000 characters in lines of 40: more than a label keeps (10,000), so more than one piece, each well under the limit, whole lines, and joined they are the text.
  std::string text;
  for (int i = 0; text.size() < 12000; ++i) text += "line " + std::to_string(i) + " of the script that is shown\n";
  const std::vector<DisplayChunk> chunks = ChunkForDisplay(text, kMaxDisplayChunkBytes);
  bool within = true, whole_lines = true, none_continues = true;
  for (size_t i = 0; i < chunks.size(); ++i) {
    within = within && chunks[i].text.size() <= kMaxDisplayChunkBytes;
    whole_lines = whole_lines && chunks[i].text.back() == '\n';
    none_continues = none_continues && !chunks[i].continues;
  }
  Check(chunks.size() >= 3 && within && whole_lines && none_continues && joined(chunks) == text, "12,000 characters become pieces of whole lines, each under the limit, and joined they are the text");
  Check(kMaxDisplayChunkBytes * 2 < 10000, "and the limit is well under what a label keeps");
  // One line longer than the limit is split between characters and marked.
  std::string line;
  for (int i = 0; i < 9001; ++i) line += "\xC3\xA9";  // 18,002 bytes of two-byte characters
  const std::vector<DisplayChunk> split = ChunkForDisplay("before\n" + line + "\nafter\n", 4000);
  bool pieces_ok = true;
  size_t continues = 0;
  for (const DisplayChunk& chunk : split) {
    pieces_ok = pieces_ok && chunk.text.size() <= 4000 && (static_cast<unsigned char>(chunk.text[0]) & 0xC0) != 0x80;
    continues += chunk.continues;
  }
  Check(pieces_ok && continues >= 4 && joined(split) == "before\n" + line + "\nafter\n", "a long line is split between characters and every piece but the last says it goes on");
  Check(!split.front().continues && split.front().text == "before\n", "the line before it is its own piece");
  Check(!split.back().continues && split.back().text.find("after") != std::string::npos, "and the line after it starts a piece");
  // A line of bytes that are not UTF-8 is still cut within the limit.
  const std::string raw(10000, '\xE9');
  const std::vector<DisplayChunk> raw_chunks = ChunkForDisplay(raw, 4000);
  bool raw_ok = joined(raw_chunks) == raw;
  for (const DisplayChunk& chunk : raw_chunks) raw_ok = raw_ok && chunk.text.size() <= 4000;
  Check(raw_ok, "bytes that are not text are cut within the limit too");
  Check(joined(ChunkForDisplay("abcdefghij", 1)) == "abcdefghij" && ChunkForDisplay("abcdefghij", 1).size() == 3, "a limit under four bytes is four");
}

// A change too large to compare is shown whole, and nothing is allocated for a table.
void DiffBoundTests() {
  std::vector<CodeFileInput> base;
  for (const ModSkeletonFile& file : ModSkeleton("alex.pomodoro", ModKind::kPanel)) base.push_back(In(file.path, file.text));
  const auto lines = [](int count, const std::string& tag) {
    std::string out;
    for (int i = 0; i < count; ++i) out += tag + std::to_string(i) + "\n";
    return out;
  };
  std::vector<CodeFileInput> v1 = base, v2 = base;
  v1.push_back(In("a.js", lines(1500, "old ")));
  v2.push_back(In("a.js", lines(1500, "new ")));
  const TrustBuild a = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v1), b = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v2);
  const std::vector<ApprovalFileBytes> fa = FilesOf(v1), fb = FilesOf(v2);
  ApprovalInput input = Input(&*b.item, &fb);
  input.approved = &*a.item;
  input.approved_files = &fa;
  TrustRecord record;
  record.hash = a.hash;
  record.n = 1;
  record.origin = Folder("/x");
  input.approved_record = &record;
  const ApprovalView view = BuildApprovalView(input);
  for (const ApprovalFileText& file : view.files) {
    if (file.path != "a.js") continue;
    Check(Has(file.summary, "too large to compare") && Has(file.text, "old 1499") && Has(file.text, "new 1499") && Has(file.text, "This version:"), "a pair that is too large to compare is shown whole, both versions: " + file.summary);
  }
  // Smaller ones are compared.
  v1.back() = In("a.js", lines(100, "old "));
  v2.back() = In("a.js", lines(100, "old ") + "extra\n");
  const TrustBuild c = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v1), d = BuildTrustItem(CodeKind::kMod, "alex.pomodoro", v2);
  const std::vector<ApprovalFileBytes> fc = FilesOf(v1), fd = FilesOf(v2);
  ApprovalInput small = Input(&*d.item, &fd);
  small.approved = &*c.item;
  small.approved_files = &fc;
  small.approved_record = &record;
  bool compared = false;
  for (const ApprovalFileText& file : BuildApprovalView(small).files) compared = compared || (file.path == "a.js" && Has(file.summary, "line changed"));
  Check(compared, "a pair under the bound is compared");
}

// A version is retired by renaming its folder first; and one that is there is read back before it counts as there.
void RetireTests() {
  Case c = NewCase();
  MakeMod(c.source, "alex.pomodoro");
  const QuarantinePut put = PutMod(c, "alex.pomodoro", 1);
  const std::string item = c.data + "/Crescent Sync/incoming/mod.alex.pomodoro";
  // A crash in the middle of a removal: the folder was renamed to its retired name and the files were not cleared.
  Check(rename((item + "/" + put.hash).c_str(), (item + "/" + put.hash + ".retired").c_str()) == 0, "(the folder is retired)");
  Check(ListQuarantine(c.data).versions.empty() && !ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", put.hash).ok, "a retired version is not listed and does not read");
  const QuarantinePut again = PutMod(c, "alex.pomodoro", 2);
  Check(again.ok && !again.already_there && !Exists(item + "/" + put.hash + ".retired") && ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", put.hash).ok, "the next put clears the retired folder and puts the version again");
  // Removing leaves no retired folder and no sidecar.
  Check(RemoveQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", put.hash) && Tree(item).empty(), "a removal leaves nothing behind");
  // A version whose folder is there but was changed does not count as there.
  const QuarantinePut third = PutMod(c, "alex.pomodoro", 3);
  const QuarantineRead before = ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", third.hash);
  Check(third.ok && before.ok, "(a version is put)");
  Write(item + "/" + third.hash + "/" + before.value.item.files[0].path, "changed on disk", 0600);
  Check(!ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", third.hash).ok, "(and then changed on disk)");
  const QuarantinePut fourth = PutMod(c, "alex.pomodoro", 4);
  Check(fourth.ok && !fourth.already_there && ReadQuarantined(c.data, CodeKind::kMod, "alex.pomodoro", third.hash).ok, "a version that does not read back is not 'already there': it is put again");
  Check(PutMod(c, "alex.pomodoro", 5).already_there, "and one that reads back is");
}

// ---- Nothing that can approve ----

std::string Lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

void NoWayInTests(const std::vector<std::string>& files) {
  Check(files.size() == 2, "the lists of verbs and commands are given");
  const auto names_approval = [](const std::string& text) {
    for (const char* word : {"approv", "quarantin", "code-trust", "code_trust", "incoming"}) {
      if (Has(Lower(text), word)) return std::string(word);
    }
    return std::string();
  };
  for (const std::string& path : files) {
    const std::string text = Read(path);
    Check(text.size() > 100, "the list is read: " + path);
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
      if (!line.empty() && line[0] == '#') continue;  // what the list says about itself is not an entry
      Check(names_approval(line).empty(), "no verb or command is named for an approval: " + line);
    }
  }
  size_t permissions = 0;
  for (const CrescentPermission& permission : kCrescentPermissions) {
    ++permissions;
    Check(names_approval(std::string(permission.name)).empty() && names_approval(std::string(permission.unlocks)).empty(),
          "no chrome.crescent permission is named for an approval, and none unlocks a method that is: " + std::string(permission.name));
  }
  Check(permissions > 5, "the permissions were listed");
}

}  // namespace

int main(int argc, char** argv) {
  const char* tmp = std::getenv("TMPDIR");
  std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/crescent-code-trust-XXXXXX";
  const char* made = mkdtemp(pattern.data());
  if (!made) return 2;
  g_root = made;
  NameTests();
  RefusalTests();
  OriginTests();
  RecordTests();
  PlanTests();
  BuildTests();
  ViewTests();
  LineEndAndBlockTests();
  QuarantineDiskTests();
  LimitsOnDiskTests();
  InstallTests();
  EvictionAndSweepTests();
  RootLinkTests();
  PublicationTests();
  RecoveryRuleTests();
  RecoveryOfAnInstallThatChangedNothingTests();
  TransactionFormatTests();
  CrashRecoveryTests();
  ClassifyTests();
  ChunkTests();
  DiffBoundTests();
  RetireTests();
  NoWayInTests(std::vector<std::string>(argv + 1, argv + argc));
  Remove(g_root);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
