// Copyright 2026 Crescent Authors. MIT License.
// The keychain namespace decision (crescent/keychain_namespace.h): every row
// of the design's decision table, records, names and freshness, checked
// without a browser or a keychain.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "base/check.h"
#include "base/check_op.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "crescent/keychain_files.h"
#include "crescent/keychain_namespace.h"

namespace {

using crescent::keychain::Backups;
using crescent::keychain::Decision;
using crescent::keychain::Entry;
using crescent::keychain::Item;
using crescent::keychain::Listing;
using crescent::keychain::Namespace;
using crescent::keychain::Read;
using crescent::keychain::Record;
using crescent::keychain::Stop;
namespace kc = crescent::keychain;

Record Valid(const Item& item) {
  return {Read::kValid, item};
}

Item Release() {
  return {"Crescent Safe Storage", "Crescent", Namespace::kCrescent};
}
Item QA() {
  return {"Crescent QA Safe Storage", "Crescent QA", Namespace::kCrescent};
}
Item Dev() {
  return {"Crescent Dev Safe Storage", "Crescent Dev", Namespace::kCrescent};
}

bool Selected(const Decision& decision, const Item& item) {
  return !decision.stop && kc::SameItem(decision.item, item);
}

void Names() {
  CHECK(kc::SameItem(*kc::NamesForBundle("com.crescentbrowser.macos"), Release()));
  CHECK(kc::SameItem(*kc::NamesForBundle("com.crescentbrowser.macos.qa"), QA()));
  CHECK(kc::SameItem(*kc::NamesForBundle("com.crescentbrowser.macos.qa.import15"), QA()));
  CHECK(kc::SameItem(*kc::NamesForBundle("com.crescentbrowser.macos.dev"), Dev()));
  CHECK(kc::SameItem(*kc::NamesForBundle("com.crescentbrowser.macos.dev.x"), Dev()));
  // Builds without names.
  for (const char* id : {"org.chromium.Chromium", "com.crescentbrowser.macos.beta", "com.crescentbrowser.macos.qax",
                         "com.crescentbrowser.macos.qa.", "com.crescentbrowser.macosx", "", "com.google.Chrome"}) {
    CHECK(!kc::NamesForBundle(id)) << id;
  }
  // Other platforms' IDs (docs/identifiers.md) are siblings, not variants of the macOS app, and the retired
  // pre-release desktop ID must not mint names either.
  for (const char* id : {"com.crescentbrowser.ios", "com.crescentbrowser.ios.share", "com.crescentbrowser.android",
                         "com.crescentbrowser", "org.crescent.browser", "org.crescent.browser.dev"}) {
    CHECK(!kc::NamesForBundle(id)) << id;
  }
  CHECK_EQ(kc::LegacyItem().service, "Chromium Safe Storage");
  CHECK_EQ(kc::LegacyItem().account, "Chromium");
  std::cout << "KEYCHAIN_NAMES_PASS\n";
}

void Records() {
  // A record survives a round trip.
  for (const Item& item : {Release(), QA(), kc::LegacyItem()}) {
    const Record read = kc::ParseRecord(kc::SerializeRecord(item));
    CHECK(read.read == Read::kValid);
    CHECK(kc::SameItem(read.item, item));
    CHECK(read.item.ns == item.ns);
  }
  // Anything else is unknown, never absent.
  for (const char* json : {"", "{", "[]", "null", R"({"version":2,"service":"a","account":"b","namespace":"crescent"})",
                           R"({"version":1,"service":"","account":"b","namespace":"crescent"})",
                           R"({"version":1,"service":"a","account":"b","namespace":"other"})",
                           R"({"version":1,"service":"a","namespace":"crescent"})",
                           R"({"version":"1","service":"a","account":"b","namespace":"crescent"})",
                           R"({"version":1,"service":"a\u0007","account":"b","namespace":"crescent"})",
                           R"({"version":1,"service":"café","account":"b","namespace":"crescent"})"}) {
    CHECK(kc::ParseRecord(json).read == Read::kUnknown) << json;
  }
  CHECK(kc::IsValidName(std::string(128, 'a')));
  CHECK(!kc::IsValidName(std::string(129, 'a')));
  CHECK(kc::IsValidName(" ~"));
  CHECK(!kc::IsValidName("\x7f"));
  // Same item means the same bytes: case matters.
  CHECK(!kc::SameItem(Release(), Item{"crescent safe storage", "Crescent", Namespace::kCrescent}));
  CHECK(kc::SameItem(Release(), Item{"Crescent Safe Storage", "Crescent", Namespace::kLegacy}));
  std::cout << "KEYCHAIN_RECORDS_PASS\n";
}

void Freshness() {
  const Entry metrics{"BrowserMetrics", true, {{"BrowserMetrics-6740A1B2-1F3.pma", false, {}}}};
  const Entry crashpad{"Crashpad",
                       true,
                       {{"new", true, {}}, {"pending", true, {}}, {"completed", true, {}}, {"attachments", true, {}},
                        {"settings.dat", false, {}}}};
  const std::vector<Entry> base_entries = {{"SingletonCookie", false, {}}, {"SingletonLock", false, {}},
                                           {"SingletonSocket", false, {}}, {"Variations", false, {}}, metrics};
  Listing custom{true, base_entries};
  CHECK(kc::IsFresh(true, custom, /*default_dir=*/false));
  Listing logged = custom;
  logged.entries.push_back({"chrome_debug.log", false, {}});
  CHECK(kc::IsFresh(true, logged, false));
  Listing default_dir = custom;
  default_dir.entries.push_back(crashpad);
  CHECK(kc::IsFresh(true, default_dir, /*default_dir=*/true));
  CHECK(kc::IsFresh(true, Listing{true, {}}, false));
  // Not fresh.
  CHECK(!kc::IsFresh(false, custom, false));            // Local State was there.
  CHECK(!kc::IsFresh(true, Listing{false, {}}, false));  // Enumeration failed.
  CHECK(!kc::IsFresh(true, default_dir, /*default_dir=*/false));  // Crashpad in a custom dir.
  const auto with = [&](Listing listing, Entry entry) {
    listing.entries.push_back(std::move(entry));
    return listing;
  };
  for (const Entry& entry :
       {Entry{"Default", true, {}}, Entry{"Profile 3", true, {}}, Entry{"Work", true, {}},
        Entry{"Cookies", false, {}}, Entry{"Login Data", false, {}}, Entry{"Web Data", false, {}},
        Entry{"Preferences", false, {}}, Entry{"Local State", false, {}}, Entry{"NativeMessagingHosts", true, {}},
        Entry{"Crescent Keychain.tmp1", false, {}}, Entry{"Crescent Keychain", false, {}},
        Entry{"First Run", false, {}}, Entry{"Variations", true, {}}}) {
    CHECK(!kc::IsFresh(true, with(default_dir, entry), true)) << entry.name;
  }
  Listing odd_metrics = custom;
  odd_metrics.entries.back().children.push_back({"notes.txt", false, {}});
  CHECK(!kc::IsFresh(true, odd_metrics, false));
  Listing nested_metrics = custom;
  nested_metrics.entries.back().children.push_back({"BrowserMetrics-1.pma", true, {}});
  CHECK(!kc::IsFresh(true, nested_metrics, false));
  // Crash reports come from every user-data directory of the build, so they
  // don't make the default one used (measured: three in pending).
  for (const char* folder : {"new", "pending", "completed", "attachments"}) {
    Listing reported = default_dir;
    for (Entry& child : reported.entries.back().children)
      if (child.name == folder) child.children.push_back({"21e1b492-bb4c-438d-a25a-5274c0bd7cf5.dmp", false, {}});
    CHECK(kc::IsFresh(true, reported, true)) << folder;
    CHECK(!kc::IsFresh(true, reported, false)) << folder;
  }
  Listing extra_crash = default_dir;
  extra_crash.entries.back().children.push_back({"CrashpadMetrics-active.pma", false, {}});
  CHECK(!kc::IsFresh(true, extra_crash, true));
  std::cout << "KEYCHAIN_FRESHNESS_PASS\n";
}

void Decisions() {
  const Record none = kc::AbsentRecord();
  const Record torn = kc::UnknownRecord();
  const Backups no_backups;
  const auto names = kc::NamesForBundle("com.crescentbrowser.macos.dev");
  // Fresh mint for each bundle; both primaries written first.
  for (const char* id : {"com.crescentbrowser.macos", "com.crescentbrowser.macos.qa", "com.crescentbrowser.macos.dev"}) {
    const Decision d = kc::Decide(none, none, no_backups, true, kc::NamesForBundle(id), std::nullopt);
    CHECK(Selected(d, *kc::NamesForBundle(id)));
    CHECK(d.write_primary && d.write_backup_primary);
  }
  // A fresh directory on a build without names writes nothing.
  for (const char* id : {"org.chromium.Chromium", "com.crescentbrowser.macos.beta"}) {
    const Decision d = kc::Decide(none, none, no_backups, true, kc::NamesForBundle(id), std::nullopt);
    CHECK(d.stop && d.reason == Stop::kUnknownBuild && d.choices.empty());
  }
  // 1. The fast path: the backups aren't needed.
  CHECK(!kc::NeedsBackups(Valid(Dev()), Valid(Dev())));
  {
    const Decision d = kc::Decide(Valid(Dev()), Valid(Dev()), no_backups, false, names, std::nullopt);
    CHECK(Selected(d, Dev()) && !d.write_primary && !d.write_backup_primary);
  }
  // A release build keeps a QA directory's item; any bundle keeps legacy.
  CHECK(Selected(kc::Decide(Valid(QA()), Valid(QA()), no_backups, false, kc::NamesForBundle("com.crescentbrowser.macos"),
                            std::nullopt),
                 QA()));
  for (const char* id : {"com.crescentbrowser.macos", "com.crescentbrowser.macos.dev", "org.chromium.Chromium"}) {
    CHECK(Selected(kc::Decide(Valid(kc::LegacyItem()), Valid(kc::LegacyItem()), no_backups, false,
                              kc::NamesForBundle(id), std::nullopt),
                   kc::LegacyItem()));
  }
  // 2. Primaries that disagree (even by case) or can't be read.
  {
    const Item lower{"crescent dev safe storage", "Crescent Dev", Namespace::kCrescent};
    const Decision d = kc::Decide(Valid(Dev()), Valid(lower), no_backups, false, names, std::nullopt);
    CHECK(d.stop && d.reason == Stop::kConflict && d.choices.size() == 2);
  }
  {
    // A torn primary, the other absent, a valid Local State backup: a
    // conflict that offers the backup's item, choosing nothing.
    const Decision d = kc::Decide(torn, none, Backups{Valid(QA()), {}}, false, names, std::nullopt);
    CHECK(d.stop && d.reason == Stop::kConflict);
    CHECK(d.choices.size() == 1 && kc::SameItem(d.choices[0], QA()));
  }
  CHECK(kc::Decide(Valid(Dev()), torn, no_backups, false, names, std::nullopt).stop);
  // 3. One primary lost: rewritten from the other, with no backups or
  // agreeing ones.
  {
    const Decision d = kc::Decide(Valid(Dev()), none, no_backups, false, names, std::nullopt);
    CHECK(Selected(d, Dev()) && !d.write_primary && d.write_backup_primary);
    const Decision e = kc::Decide(none, Valid(Dev()), Backups{Valid(Dev()), {Valid(Dev()), none}}, false, names,
                                  std::nullopt);
    CHECK(Selected(e, Dev()) && e.write_primary && !e.write_backup_primary);
  }
  {
    // R1 = A, R2 absent, R3 = B: never B, never A; a conflict.
    const Decision d = kc::Decide(Valid(Dev()), none, Backups{Valid(kc::LegacyItem()), {}}, false, names,
                                  std::nullopt);
    CHECK(d.stop && d.reason == Stop::kConflict && d.choices.size() == 2);
    // R3 unknown (a Local State that failed to load): a conflict.
    CHECK(kc::Decide(Valid(Dev()), none, Backups{torn, {}}, false, names, std::nullopt).stop);
    // An unreadable Profile backup: a conflict.
    CHECK(kc::Decide(Valid(Dev()), none, Backups{none, {torn}}, false, names, std::nullopt).stop);
  }
  // 4. Both primaries lost: recovered from Local State alone, or from one
  // Profile's Preferences alone; both written.
  {
    const Decision d = kc::Decide(none, none, Backups{Valid(QA()), {}}, false, names, std::nullopt);
    CHECK(Selected(d, QA()) && d.write_primary && d.write_backup_primary);
    const Decision e = kc::Decide(none, none, Backups{none, {none, Valid(kc::LegacyItem())}}, false, names,
                                  std::nullopt);
    CHECK(Selected(e, kc::LegacyItem()));
    // Backups that disagree, or one that can't be read.
    const Decision f = kc::Decide(none, none, Backups{Valid(QA()), {Valid(Dev())}}, false, names, std::nullopt);
    CHECK(f.stop && f.reason == Stop::kConflict && f.choices.size() == 2);
    CHECK(kc::Decide(none, none, Backups{Valid(QA()), {torn}}, false, names, std::nullopt).stop);
  }
  // No record, not fresh: "unrecorded", with the explicit choices.
  {
    const Decision d = kc::Decide(none, none, no_backups, false, names, std::nullopt);
    CHECK(d.stop && d.reason == Stop::kUnrecorded && d.choices.size() == 2);
    CHECK(kc::SameItem(d.choices[0], kc::LegacyItem()) && kc::SameItem(d.choices[1], Dev()));
    // A build without names is offered only the shared item.
    const Decision e = kc::Decide(none, none, no_backups, false, std::nullopt, std::nullopt);
    CHECK(e.stop && e.reason == Stop::kUnrecorded && e.choices.size() == 1);
  }
  // The switch: only at "unrecorded".
  {
    const Decision legacy = kc::Decide(none, none, no_backups, false, names, "legacy");
    CHECK(Selected(legacy, kc::LegacyItem()) && legacy.used_switch && legacy.write_primary);
    CHECK(Selected(kc::Decide(none, none, no_backups, false, names, "crescent"), Dev()));
    const Decision nameless = kc::Decide(none, none, no_backups, false, std::nullopt, "crescent");
    CHECK(nameless.stop && nameless.reason == Stop::kUnknownBuild);
    const Decision junk = kc::Decide(none, none, no_backups, false, names, "other");
    CHECK(junk.stop && junk.reason == Stop::kUnrecorded);
    // Ignored on a fresh directory, the fast path and a conflict.
    const Decision fresh = kc::Decide(none, none, no_backups, true, names, "legacy");
    CHECK(Selected(fresh, Dev()) && !fresh.used_switch);
    const Decision fast = kc::Decide(Valid(QA()), Valid(QA()), no_backups, false, names, "crescent");
    CHECK(Selected(fast, QA()) && !fast.used_switch);
    const Decision conflict = kc::Decide(Valid(QA()), Valid(Dev()), no_backups, false, names, "legacy");
    CHECK(conflict.stop && conflict.reason == Stop::kConflict && !conflict.used_switch);
  }
  std::cout << "KEYCHAIN_DECISION_PASS\n";
}

// The directory readers on real files (crescent/keychain_files.h).
void Files() {
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const base::FilePath root = temp.GetPath();
  const auto write = [](const base::FilePath& path, const std::string& text) { CHECK(base::WriteFile(path, text)); };
  const auto set_mode = [](const base::FilePath& path, mode_t mode) {
    CHECK_EQ(chmod(path.value().c_str(), mode), 0);
  };
  const auto link = [](const std::string& target, const base::FilePath& path) {
    CHECK(base::CreateSymbolicLink(base::FilePath(target), path));
  };

  // Record files.
  const base::FilePath user = root.Append("user");
  CHECK(base::CreateDirectory(user));
  CHECK(kc::ReadRecordFile(user.Append(kc::kPrimaryFile)).read == Read::kAbsent);
  write(user.Append(kc::kPrimaryFile), kc::SerializeRecord(Dev()));
  const Record read = kc::ReadRecordFile(user.Append(kc::kPrimaryFile));
  CHECK(read.read == Read::kValid && kc::SameItem(read.item, Dev()));
  CHECK(base::CreateDirectory(user.Append(kc::kBackupFile)));
  CHECK(kc::ReadRecordFile(user.Append(kc::kBackupFile)).read == Read::kUnknown);  // A directory.
  link(user.Append(kc::kPrimaryFile).value(), root.Append("linked record"));
  CHECK(kc::ReadRecordFile(root.Append("linked record")).read == Read::kUnknown);  // A link.
  write(root.Append("big record"), std::string(5000, ' ') + kc::SerializeRecord(Dev()));
  CHECK(kc::ReadRecordFile(root.Append("big record")).read == Read::kUnknown);  // Over 4096 bytes.

  // A never-used directory as found at the hook: the Singleton entries are
  // links whose targets don't exist.
  const base::FilePath fresh = root.Append("fresh");
  CHECK(base::CreateDirectory(fresh.Append("BrowserMetrics")));
  write(fresh.Append("BrowserMetrics").Append("BrowserMetrics-6740A1B2-1F3.pma"), "x");
  write(fresh.Append("Variations"), "x");
  link("host-123", fresh.Append("SingletonLock"));
  link("4567", fresh.Append("SingletonCookie"));
  Listing listing = kc::ListDirectory(fresh);
  CHECK(listing.ok);
  CHECK_EQ(listing.entries.size(), 4u);
  CHECK(kc::IsFresh(true, listing, /*default_dir=*/false));
  CHECK(kc::ListDirectory(root.Append("no such directory")).ok == false);

  // Profile backups: one valid, one unreadable; a folder without Preferences,
  // a file and a dangling link add nothing; a linked Profile is read.
  const base::FilePath profiles_dir = root.Append("profiles");
  for (const char* name : {"Default", "Profile 2", "Empty"}) CHECK(base::CreateDirectory(profiles_dir.Append(name)));
  base::DictValue prefs;
  prefs.SetByDottedPath(kc::kRecordPref, kc::SerializeRecord(Dev()));
  write(profiles_dir.Append("Default").Append("Preferences"), base::WriteJson(prefs).value());
  write(profiles_dir.Append("Profile 2").Append("Preferences"), "{not json");
  write(profiles_dir.Append("Local State"), "{}");
  link("missing", profiles_dir.Append("dangling"));
  const auto count = [](const std::vector<Record>& records, Read kind) {
    return std::ranges::count_if(records, [&](const Record& record) {
      return record.read == kind && (kind != Read::kValid || kc::SameItem(record.item, Dev()));
    });
  };
  std::vector<Record> found;
  kc::ReadProfileRecords(profiles_dir, found);
  CHECK_EQ(found.size(), 2u);
  CHECK_EQ(count(found, Read::kValid), 1);
  CHECK_EQ(count(found, Read::kUnknown), 1);
  link(profiles_dir.Append("Default").value(), profiles_dir.Append("Linked"));
  found.clear();
  kc::ReadProfileRecords(profiles_dir, found);
  CHECK_EQ(count(found, Read::kValid), 2);

  // Nothing that can't be read is left out (root ignores permissions).
  if (geteuid() != 0) {
    // A directory inside that can't be opened: the listing fails, it doesn't
    // come back empty.
    set_mode(fresh.Append("BrowserMetrics"), 0);
    CHECK(!kc::ListDirectory(fresh).ok);
    CHECK(!kc::IsFresh(true, kc::ListDirectory(fresh), false));
    set_mode(fresh.Append("BrowserMetrics"), 0755);
    // Names that can be read but not looked up (no search permission): a used
    // directory doesn't lose its Profile from the listing or the backups.
    const base::FilePath used = root.Append("used");
    CHECK(base::CreateDirectory(used.Append("Default")));
    write(used.Append("Default").Append("Preferences"), base::WriteJson(prefs).value());
    set_mode(used, 0444);
    CHECK(!kc::ListDirectory(used).ok);
    found.clear();
    kc::ReadProfileRecords(used, found);
    CHECK(found.size() == 1 && found[0].read == Read::kUnknown);
    // The user-data directory itself can't be opened.
    set_mode(used, 0);
    CHECK(!kc::ListDirectory(used).ok);
    found.clear();
    kc::ReadProfileRecords(used, found);
    CHECK(found.size() == 1 && found[0].read == Read::kUnknown);
    set_mode(used, 0755);
  }
  std::cout << "KEYCHAIN_FILES_PASS\n";
}

}  // namespace

int main() {
  Names();
  Records();
  Freshness();
  Decisions();
  Files();
  return 0;
}
