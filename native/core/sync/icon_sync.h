// Copyright 2026 Crescent Authors. MIT License.
// Site icon records (SPEC 6.12): the icons of the pins and Favorites a person keeps, shared between their desktops as records of the `settings` collection. This file holds the pure parts:
// the canonical page address and the keys made from it, the shape of the two records and how they are read, which ops a joined computer may send for them, the plan that decides which
// pages a computer writes (and in how many commands), and the Hub computer's clean-up. No file I/O, no clock of its own, no picture decoding (the host scales and decodes in its own sandbox).
//
// Records: `icon.<img>` = {"v":1,"size":32,"png":<base64 of a 32 x 32 PNG>} (a value of at most 4096 bytes) and `iconpage.<page>` = {"v":1,"img":<img>}, with <img> and <page> 32 hex digits:
// SHA-256 of the PNG, and SHA-256 of "<Profile id>\n<canonical address>" in UTF-8. A client that does not know them keeps and ignores them, so no reader version is needed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/replica.h"

namespace crescent::sync {

inline constexpr char kIconImagePrefix[] = "icon.";
inline constexpr char kIconPagePrefix[] = "iconpage.";
inline constexpr char kIconActorName[] = "icon-sync";
inline constexpr int64_t kIconRecordVersion = 1;
inline constexpr int kIconPixels = 32;
inline constexpr size_t kMaxIconValueBytes = 4096;   // a `settings` value (SPEC 6.4)
inline constexpr size_t kMaxIconPngBytes = 3051;     // the most a value of 4096 bytes holds: (4096 - 26) / 4 * 3
inline constexpr size_t kMaxIconPageRecords = 2048;
inline constexpr size_t kMaxIconImageRecords = 1024;
inline constexpr size_t kMaxIconPayloadBytes = 3 * 1024 * 1024;  // the PNG bytes of the live `icon.` records together
inline constexpr size_t kMaxIconCommandBytes = 128 * 1024 - 4096;  // a command's canonical JSON; the rest of the 128 KiB is for what the client adds
inline constexpr size_t kMaxIconCommandOps = 256;
// Icons never take the synced state past `state_budget - kIconStateHeadroomBytes`: the last 2 MiB of the 16 MiB budget (SPEC 6.8) are for what a person does (pins, tabs, edits), never for pictures.
inline constexpr int64_t kIconStateHeadroomBytes = 2 * 1024 * 1024;
inline constexpr size_t kMaxIconUrlBytes = 8192;
inline constexpr int64_t kIconGraceMillis = 7LL * 24 * 3600 * 1000;       // a record waits this long unreferenced before the Hub computer deletes it
inline constexpr int64_t kIconCleanupEveryMillis = 24LL * 3600 * 1000;    // the clean-up runs at most this often

// ---- Addresses and keys ----

// The address of a saved page as the records know it (SPEC 6.12), or none: http and https only, no user name, password or fragment, the query kept, scheme and host in lower case (ASCII
// letters only), the default port left out, an empty path "/". Pure string work on the bytes as saved: no percent-decoding, no dot segments, no IDNA.
std::optional<std::string> CanonicalIconUrl(std::string_view url);
// The key of a page in one Profile (the Profile's node id in the vault): 32 lower-case hex digits, or "" when the address has no canonical form or the id is not a node id.
std::string IconPageKey(const Crypto& crypto, std::string_view profile_id, std::string_view url);
// 32 lower-case hex digits of the first half of SHA-256 of the PNG bytes.
std::string IconImageKey(const Crypto& crypto, const Bytes& png);

struct IconKey {
  bool image = false;  // `icon.<id>`; else `iconpage.<id>`
  std::string id;      // 32 lower-case hex digits
};
// "icon.<32 hex>" or "iconpage.<32 hex>"; none for any other key.
std::optional<IconKey> ParseIconKey(std::string_view key);
inline std::string IconImageRecordKey(const std::string& img) { return std::string(kIconImagePrefix) + img; }
inline std::string IconPageRecordKey(const std::string& page) { return std::string(kIconPagePrefix) + page; }

// "" when the bytes begin as a PNG of exactly 32 x 32 pixels (the signature and an IHDR that says so), else "NOT_PNG" or "WRONG_SIZE". The picture itself is decoded by the host.
std::string IconPngProblem(const Bytes& png);
// The value of `icon.<img>` for these bytes; none when they cannot travel (not a 32 x 32 PNG, more than kMaxIconPngBytes, or a value over kMaxIconValueBytes).
std::optional<Json> IconImageValue(const Bytes& png);
Json IconPageValue(const std::string& img);

// ---- Reading ----

struct IconImageRecord {
  enum class Kind { kLive, kUnknownVersion, kBroken };
  Kind kind = Kind::kBroken;
  Bytes png;                // kLive: the bytes, whose hash is the key and whose header says 32 x 32 (the host still decodes them in its sandbox)
  int64_t row_bytes = 0;    // what the row counts for in the synced state (SPEC 6.8)
  int64_t png_bytes = 0;    // what it counts for in the vault's picture budget: the bytes of a live record, the claimed ones of a broken one
};
struct IconPageRecord {
  enum class Kind { kLive, kUnknownVersion, kBroken };
  Kind kind = Kind::kBroken;
  std::string img;          // kLive
  int64_t row_bytes = 0;
};
struct IconRecords {
  std::map<std::string, IconImageRecord> images;  // by <img>
  std::map<std::string, IconPageRecord> pages;    // by <page>
  std::set<std::string> queued;                   // the keys ("icon.<img>", "iconpage.<page>") that a command of this computer's, still waiting for the Hub, writes or deletes (the rows show it)
  int64_t state_bytes = 0;                        // the synced state's size, with this computer's waiting commands (never under it)
  int64_t state_budget = kStateBudget;
  int64_t payload_bytes = 0;                      // the picture budget in use: the sum of IconImageRecord::png_bytes
};
// The records of {"icon.<img>": value, "iconpage.<page>": value, ...}; other keys are left out. Records are untrusted input: a value that is not exactly the shape is broken, one with an
// integer `v` other than 1 is a later format (kept and never overwritten or deleted). Never throws.
IconRecords IconRecordsFrom(const Crypto& crypto, const Json& records);
// The live image a page shows, if any: the first of `keys` that has a live mapping to a live image.
const IconImageRecord* IconFor(const IconRecords& records, const std::vector<std::string>& keys, std::string* img = nullptr);

// What the `iconRecords` action of DesktopHub and DesktopReplica answers, from a replica: {"ok":true,"records":{"icon.<img>":..,"iconpage.<page>":..},"queued":["<key>"],"stateBytes":n,
// "stateBudget":n}: the icon rows of the confirmed state with this computer's waiting commands applied over them as the view has them; `queued`: the keys those commands write or delete;
// `stateBytes`: the whole state's size with them. `with_held`: also "held":["<page>"] and "whole":true: the pages the confirmed state keeps (SPEC 6.12) for the clean-up.
Json IconRecordsAnswer(const Crypto& crypto, const State& confirmed, const std::vector<Replica::Pending>& waiting, bool with_held);
// The pages a state keeps: the page key of every pin and Favorite whose ancestors lead, through folders, splits and Spaces, to a Profile that is not in the Trash, and none that is under
// `today:`, `archive:` or `trash`. (The Hub computer's clean-up; a joined computer does not delete.)
std::set<std::string> HeldIconPages(const Crypto& crypto, const State& state);

struct IconAnswer {
  IconRecords records;
  std::set<std::string> held;
  bool has_held = false;
};
// That answer. False, and nothing in `out`, when the text is not one. Never throws.
bool ReadIconRecords(const crescent_crypto* table, const std::string& answer, IconAnswer* out);

// ---- What a joined computer may send ----

// Every op a `collection.put` on `settings` of a live `icon.<img>` record (the image's hash is its key, 32 x 32) or a live `iconpage.<page>` record, with `scope` "all" and no other member.
// Never a delete (only the Hub computer deletes), never anything else. DesktopReplica's guard (queue and send) uses it; a command with anything else in it is refused whole.
bool IconOpsAllowed(const Crypto& crypto, const Json& ops);

// ---- Writing ----

// A page this computer keeps. `keys`: its page keys, the first the one a new mapping is written under (from the address the vault has for it), then any other the computer reads it under
// (from the address it has itself). `png`: the 32 x 32 PNG of the exact page that this computer's icon store already has, scaled and encoded by the host; empty: it has none.
struct IconSource {
  std::vector<std::string> keys;
  Bytes png;
};
struct IconPublishInput {
  std::vector<IconSource> pages;  // in the order they are to be written; a key already taken by an earlier page is not written twice
  IconRecords records;            // the vault's, with this computer's waiting commands (IconRecordsAnswer)
  size_t max_commands = 8;        // at most this many commands in one plan; `more` says there is more to write
};
struct IconSkip {
  std::string page;    // keys[0]
  std::string reason;  // NO_KEY, NOT_ICON, TOO_LARGE (a value over 4096 bytes), NEWER (a record of a later format is not overwritten), WAITING (a command of this computer's has it),
                       // PAGES_FULL, IMAGES_FULL, PAYLOAD_FULL or VAULT_FULL (a limit of SPEC 6.12, or the state's budget 6.8 less kIconStateHeadroomBytes)
};
struct IconPublishPlan {
  std::vector<Json> commands;  // for the `command` action, in order: {"actor":{..},"ops":[..]}; each at most kMaxIconCommandOps ops and kMaxIconCommandBytes of canonical JSON, puts only
  size_t pages = 0;            // the mappings the commands write
  std::vector<IconSkip> skipped;
  bool more = false;           // pages are left that a later plan will write
};
// Which pages to write: only a missing or a broken mapping, or a live one whose image the vault does not have (or has broken); the picture is the one given, so a mapping is never changed
// because this computer has a newer one. Never over a limit, a record of a later format, or what a waiting command of this computer's writes.
IconPublishPlan PlanIconPublish(const Crypto& crypto, const IconPublishInput& input);

// ---- Clean-up (the Hub computer only) ----

struct IconCleanupInput {
  IconRecords records;
  std::set<std::string> held;  // IconRecordsAnswer with_held
  bool whole = false;          // the confirmed state is whole (no bootstrap under way, no Hub move): when false nothing is deleted and nothing is remembered
  int64_t now_ms = 0;
  int64_t last_run_ms = 0;     // when a clean-up last deleted (0: never)
  // When each record (by key) was first seen unreferenced, as remembered; the plan returns the new memory.
  std::map<std::string, int64_t> unreferenced_since;
};
struct IconCleanupPlan {
  std::vector<Json> commands;  // deletes only, each within the limits above
  size_t deleted = 0;
  std::map<std::string, int64_t> unreferenced_since;  // to remember
};
// A page record whose page nothing holds, and an image record no remaining page record names, wait kIconGraceMillis unreferenced and are then deleted, in as many commands as the limits
// need, at most once every kIconCleanupEveryMillis. A record of a later format, or one a waiting command of this computer's touches, is never deleted. While any page record is of a later
// format no image is deleted (what it names is not known).
IconCleanupPlan PlanIconCleanup(const IconCleanupInput& input);

}  // namespace crescent::sync
