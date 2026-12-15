// Copyright 2026 Crescent Authors. MIT License.
// Which macOS keychain item holds a user-data directory's Safe Storage key
// (port plan PR 3, E1; design: research/crest/keychain-namespace-design.md).
// Crescent keeps its key under its own item ("Crescent Safe Storage") rather
// than the "Chromium Safe Storage" item every unbranded Chromium shares. It
// picks an item by itself only when the directory's own records name one, or
// the directory is provably fresh; every other case stops and asks.
// Pure: record parsing, the build's names, the freshness test and the
// decision table. Reading the directory is keychain_files.h; the dialog and
// the startup hook are keychain_startup_mac.mm.
// Unit-tested in keychain_namespace_smoke.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::keychain {

// The backup record in Local State and in each Profile's Preferences (R3, R4).
inline constexpr char kRecordPref[] = "crescent.keychain";
// An explicit choice for a used directory without records: legacy|crescent.
inline constexpr char kNamespaceSwitch[] = "crescent-keychain-namespace";
// Runs the decision under --use-mock-keychain too (integration tests).
inline constexpr char kTestRecordsSwitch[] = "crescent-keychain-test-records";

enum class Namespace { kCrescent, kLegacy };

struct Item {
  std::string service;
  std::string account;
  Namespace ns = Namespace::kCrescent;
};
// Two records name the same item when service and account match byte for byte.
bool SameItem(const Item& a, const Item& b);

// The shared item every unbranded Chromium on the Mac uses.
Item LegacyItem();
// The build's own item, from its bundle ID; none for a build without names.
std::optional<Item> NamesForBundle(std::string_view bundle_id);

// A record read: not there (confirmed), valid, or anything else.
enum class Read { kAbsent, kValid, kUnknown };
struct Record {
  Read read = Read::kAbsent;
  Item item;  // kValid only.
};
Record AbsentRecord();
Record UnknownRecord();
// A record's JSON: {"version":1,"service":…,"account":…,"namespace":…}.
Record ParseRecord(std::string_view json);
std::string SerializeRecord(const Item& item);
// 1–128 bytes, each 0x20–0x7E.
bool IsValidName(std::string_view name);

// The user-data directory as found at the hook. Children are listed for the
// directories the freshness test looks inside.
struct Entry {
  std::string name;
  bool directory = false;
  std::vector<Entry> children;
};
struct Listing {
  bool ok = false;  // Every enumeration and stat succeeded.
  std::vector<Entry> entries;
};
// `local_state_created_new`: Local State's read found no file. `default_dir`:
// the user-data directory is the default one (Crashpad lives only there).
bool IsFresh(bool local_state_created_new, const Listing& listing, bool default_dir);

// Later backups of the record: Local State's and each Profile's.
struct Backups {
  Record local_state;
  std::vector<Record> profiles;
};

enum class Stop { kConflict, kUnrecorded, kUnknownBuild };

struct Decision {
  bool stop = false;
  // A selection: the item, and which primaries must be written first.
  Item item;
  bool write_primary = false;
  bool write_backup_primary = false;
  // A stop: why, and the items it may offer as explicit choices.
  Stop reason = Stop::kConflict;
  std::vector<Item> choices;
  // Whether the --crescent-keychain-namespace switch decided it.
  bool used_switch = false;
};

// Whether the backups must be read: the primaries alone don't settle it.
bool NeedsBackups(const Record& primary, const Record& backup_primary);

// The decision table. `backups` is read only when NeedsBackups(); `fresh` and
// `names` only when no record exists; `switch_value` ("legacy" or
// "crescent") only once the table has reached "unrecorded".
Decision Decide(const Record& primary, const Record& backup_primary, const Backups& backups, bool fresh,
                const std::optional<Item>& names, std::optional<std::string_view> switch_value);

}  // namespace crescent::keychain
