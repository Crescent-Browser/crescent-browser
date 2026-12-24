// Copyright 2026 Crescent Authors. MIT License.
// The code trust path, its portable rules (docs/plans/v0.2/themes-boosts-mods.md, B5; research/customization/sync-design.md, 5.2): where code that came from
// elsewhere waits (quarantine), what is written beside it (origin.json), what an approval is kept as, what may be approved at all, and what the approval prompt says.
// The file work is code_quarantine.h; the trust store, the prompt and the click are in the browser (chromium/crescent/code_trust*).
//
//   <data folder>/Crescent Sync/incoming/<kind>.<id>/<hash>/            the item's files, exactly the hashed ones; files 0600, folders 0700, never executable
//   <data folder>/Crescent Sync/incoming/<kind>.<id>/<hash>.origin.json  where it came from
//   <data folder>/Crescent Sync/code-trust                               the approvals, in the sealed store the sync keys use
//
// Nothing that loads, stages, runs or watches looks under `incoming/`: it is outside the config folder, and every reader of the config folder is given the config
// folder alone. What is in the config folder was put there by the person or approved by them; quarantine holds the rest; nothing moves from one to the other
// without a click in Crescent's own window.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock (the caller says what time it is).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/code_item.h"

namespace crescent::config {

// ---- Names, modes and limits ----

// The Hub's folder in the data folder, which this also lives in (the plan says so; docs/implementation-status.md says what that costs).
inline constexpr char kCodeSyncFolderName[] = "Crescent Sync";
inline constexpr char kQuarantineFolderName[] = "incoming";
inline constexpr char kCodeTrustStoreName[] = "code-trust";
inline constexpr char kOriginFileSuffix[] = ".origin.json";  // "<hash>.origin.json", beside the item's "<hash>" folder
inline constexpr char kQuarantinePartialSuffix[] = ".partial";  // a version that is being written: "<hash>.partial"
inline constexpr char kQuarantineRetiredSuffix[] = ".retired";  // a version that is being removed: "<hash>.retired" (its folder renamed, then cleared)
inline constexpr unsigned kQuarantineFileMode = 0600;    // never executable
inline constexpr unsigned kQuarantineFolderMode = 0700;
inline constexpr size_t kMaxQuarantineVersions = 5;      // of one item
inline constexpr uint64_t kMaxQuarantineBytes = 64u * 1024u * 1024u;  // everything in incoming/: the files and the origin files
inline constexpr size_t kMaxOriginBytes = 8192;
inline constexpr size_t kMaxOriginTextBytes = 512;       // one text of an origin
// The modes of what an approval writes into the config folder: the person's own kind of file, and an executable one only where the approved manifest says exec.
inline constexpr unsigned kApprovedFileMode = 0644;
inline constexpr unsigned kApprovedExecMode = 0755;
inline constexpr unsigned kApprovedFolderMode = 0755;
// The prompt shows a file whole up to this many bytes, and all the files of one prompt up to the second number; past that it says so. A boost's script and a script
// have to be shown to their end before the button works, so one that is cut leaves the button off.
inline constexpr size_t kMaxApprovalFileBytes = 512u * 1024u;
inline constexpr size_t kMaxApprovalShownBytes = 4u * 1024u * 1024u;
inline constexpr size_t kMaxApprovalShownFiles = 200;
// Two versions of a file are compared line by line only when their line counts multiplied (each plus one) are at most this, and neither is over kMaxApprovalFileBytes; past it, both
// are shown whole and nothing is allocated for a comparison.
inline constexpr size_t kMaxApprovalDiffCells = 1000000;
// The longest text one label of the prompt is given, in bytes (a character is at least one byte, so that is at most as many characters). Chromium's text layout keeps the first
// 10,000 characters of a label and drops the rest (render_text_harfbuzz.cc, kMaxTextLength), so a longer text would show a cut end and look whole.
inline constexpr size_t kMaxDisplayChunkBytes = 4000;

bool IsQuarantineHash(std::string_view text);  // 64 lowercase hex digits

// ---- Where ----

// "<kind>.<id>": the folder of an item in quarantine and its name in the trust store (CodeItemKey of the item).
std::string QuarantineItemName(CodeKind kind, std::string_view id);
// The same read back: none for anything that is not "<kind>.<id>" of a kind this can approve and an id that passes CheckCodeItemId.
struct QuarantineKey {
  CodeKind kind = CodeKind::kMod;
  std::string id;
  bool operator==(const QuarantineKey&) const = default;
};
std::optional<QuarantineKey> ParseQuarantineName(std::string_view name);
// "incoming/<kind>.<id>/<hash>" and "incoming/<kind>.<id>/<hash>.origin.json" below the Crescent Sync folder; empty when the id or the hash is not valid.
std::string QuarantineVersionPath(CodeKind kind, std::string_view id, std::string_view hash);
std::string QuarantineOriginPath(CodeKind kind, std::string_view id, std::string_view hash);

// Where an approved item goes, relative to the config folder, and its name for config-backups/ (KeepConfigCopy): "mods/<id>", "superboosts/<id>" and "scripts/<id>".
// A mod and a boost are folders, a script is one file. Empty for a hook, which is not taken from elsewhere yet.
std::string ConfigDestination(CodeKind kind, std::string_view id);
bool DestinationIsFolder(CodeKind kind);

// ---- What may be approved ----

// Why an item cannot be put in quarantine or approved, or empty. A hook is not taken from elsewhere in this version; a mod whose id starts with "crescent." is one of
// those that ship with Crescent, and nothing from elsewhere may take their place.
std::string ApprovalRefusal(const CodeItem& item);

// ---- Where it came from ----

enum class OriginFrom { kFolder, kSync, kBundle, kGit };
std::string_view OriginFromName(OriginFrom from);  // "folder", "sync", "bundle", "git"

// origin.json. `folder` (the folder it was read from) is what the plan's list lacks: a local folder is the one transport of this version.
struct CodeOrigin {
  OriginFrom from = OriginFrom::kFolder;
  std::string device;   // sync: the computer that wrote it
  std::string url;      // git
  std::string commit;   // git: 7 to 64 hex digits
  std::string file;     // bundle: the file's name
  std::string folder;   // folder: where it was read
  std::optional<int64_t> n;  // sync: the sender's counter for the item
  int64_t at = 0;       // when it was put in quarantine, seconds since 1970
  bool operator==(const CodeOrigin&) const = default;
};
// Why an origin is not one, or empty.
std::string CheckOrigin(const CodeOrigin& origin);
// Canonical JSON, none for an origin that fails CheckOrigin. Keys with nothing to say are left out.
std::optional<std::string> FormatOrigin(const CodeOrigin& origin);
// Strict: the exact keys of FormatOrigin, each of its type, no other, at most kMaxOriginBytes. None for anything else.
std::optional<CodeOrigin> ParseOrigin(std::string_view text);
// "From the folder /x/y", "From the file setup.crescent-bundle", "From github.com/alex/pomodoro at 3f9c2ab", "From Mac mini" (text never cut, invisible characters written out).
std::string OriginLine(const CodeOrigin& origin);
// "not signed", or, for a sync record whose signature was checked, "signed by <device>". A record's signature is checked by the transport (step 9); nothing here does, so
// a sync origin is "not signed" until the caller says it was verified.
std::string SignatureLine(const CodeOrigin& origin, bool signature_verified);

// ---- What an approval is kept as ----

// {hash, n, author, origin, approvedAt}, under "<kind>.<id>" in code-trust. `author` is the device that wrote it, empty for a folder, a bundle or a git clone.
struct TrustRecord {
  std::string hash;
  int64_t n = 0;
  std::string author;
  CodeOrigin origin;
  int64_t approved_at = 0;  // seconds since 1970
  bool operator==(const TrustRecord&) const = default;
};
std::string CheckTrustRecord(const TrustRecord& record);  // empty, or why not
std::optional<std::string> FormatTrustRecord(const TrustRecord& record);  // canonical JSON
std::optional<TrustRecord> ParseTrustRecord(std::string_view text);       // strict, as ParseOrigin
// The counter an approval gets: the sender's own when the origin has one, else one more than the last approval's (1 for the first).
int64_t NextApprovalCounter(const TrustRecord* approved, const CodeOrigin& origin);
// A version from the same author whose counter is lower than the approved one's: shown as an older version, never as an update.
bool IsOlderVersion(const TrustRecord* approved, const CodeOrigin& origin);
// Whether the record still describes what the config folder holds: the hash of the files there now is the approved one. An item that was edited by hand is local from then
// on, and the rules for local code apply to it (a mod turns on after its prompt; a boost's script runs after the Scripts switch).
bool IsStillApproved(const TrustRecord& record, std::string_view hash_now);

// ---- An approval that is under way ----

// What is written down, sealed, before anything in the config folder changes, and removed when the approval ends. It names exactly what recovery may touch: the two random
// names it made for the copy being staged and for the old copy parked beside the destination. A folder without a transaction is never touched by recovery: a name like
// ".approving-draft" is a person's own.
struct TrustTransaction {
  CodeKind kind = CodeKind::kMod;
  std::string id;
  std::string new_hash;  // the version being installed
  TrustRecord pending;   // what the approval record becomes once the destination has been read back and holds new_hash
  bool had_old = false;  // something was at the destination (and is parked when the install gets that far)
  std::string old_hash;  // its hash when it was an item that reads (else empty: then recovery puts it back by name, not by content)
  std::string staged;    // ".approving-" and 16 lowercase hex digits
  std::string parked;    // ".replaced-" and 16 lowercase hex digits
  bool operator==(const TrustTransaction&) const = default;
};
inline constexpr char kStagedPrefix[] = ".approving-";
inline constexpr char kParkedPrefix[] = ".replaced-";
// A staged or parked name for 16 hex digits (`hex` is lower-case hex of at least 16 digits; the first 16 are used).
std::string StagedName(std::string_view hex);
std::string ParkedName(std::string_view hex);
bool IsStagedName(std::string_view name);  // exactly what StagedName makes
bool IsParkedName(std::string_view name);

// The rule of recovery, apart from the files it reads. What was found at the destination (the item's own place), at the parked name and at the staged name in a record:
//   destination: kNew (the item with the new hash), kOld (the item with the recorded old hash), kOther (anything else there: a link, a file in the way, an item that does not
//   read, an edited copy), kAbsent, kUnlooked (the system could not say).
//   parked: kAbsent, kRight (the copy that was there: it is the recorded old one, or none was recorded), kWrong (something else, or of the wrong kind), kUnlooked.
//   staged: kAbsent, kThere (whatever it is, it is the copy this record made), kUnlooked.
// The step: kCommit (the new files are in place), kRollBack (the new files are not in place and nothing was moved aside: the destination is whatever was there before, and the
// staged copy goes), kPutBackThenRollBack (the old copy is set aside and the destination is empty), kStuck (a name cannot be looked at, or the old copy is set aside and the
// destination is not empty, or what is set aside is not the copy that was there). Nothing was moved aside, nothing that is at the destination is this approval's to judge.
enum class FoundDestination { kNew, kOld, kOther, kAbsent, kUnlooked };
enum class FoundParked { kAbsent, kRight, kWrong, kUnlooked };
enum class FoundStaged { kAbsent, kThere, kUnlooked };
enum class RecoveryStep { kCommit, kRollBack, kPutBackThenRollBack, kStuck };
RecoveryStep DecideRecovery(FoundDestination destination, FoundParked parked, FoundStaged staged);
std::string CheckTrustTransaction(const TrustTransaction& transaction);  // empty, or why not
std::optional<std::string> FormatTrustTransaction(const TrustTransaction& transaction);  // canonical JSON
std::optional<TrustTransaction> ParseTrustTransaction(std::string_view text);            // strict

// ---- How many versions, how much ----

struct QuarantinedVersion {
  std::string item;  // "<kind>.<id>"
  std::string hash;
  uint64_t bytes = 0;  // its files and its origin file
  int64_t at = 0;      // when it arrived (origin.json's `at`)
  std::optional<CodeOrigin> origin;  // none when origin.json could not be read
  bool operator==(const QuarantinedVersion&) const = default;
};
struct QuarantineAddPlan {
  enum class Outcome { kAdd, kAlreadyThere, kRefused };
  Outcome outcome = Outcome::kRefused;
  std::vector<QuarantinedVersion> evict;  // what to remove first, oldest first
  std::string reason;                     // kRefused: one sentence
};
// What to do to add `incoming` (its `at` is now) to what is there. `approved` maps an item to the hash that was approved, which is never removed (`approved_hashes` holds
// "<item>/<hash>" pairs as QuarantineApprovedKey makes them). At most five versions of an item stay, the oldest that is not approved going first; when the total is over
// 64 MiB, the oldest versions that are neither approved nor the newest of their item go, any item's; when that is not enough, it is refused and nothing is removed.
// Without `may_evict` it is refused when anything would have to go: what somebody sends must not push out what waits.
std::string QuarantineApprovedKey(std::string_view item, std::string_view hash);
QuarantineAddPlan PlanQuarantineAdd(const std::vector<QuarantinedVersion>& there, const QuarantinedVersion& incoming, const std::vector<std::string>& approved_hashes,
                                    bool may_evict = true);

// What the browser tells a person is waiting, and how an approval ended.
struct WaitingVersions {
  std::vector<QuarantinedVersion> versions;  // newest first; never the version that is approved now
  bool whole = true;                         // false: quarantine or the trust store could not be read whole, so this may be less than there is
  std::string note;                          // why, in a sentence, when not whole
};
struct ApprovalOutcome {
  bool ok = false;
  bool replaced = false;   // what was in the config folder was kept in config-backups/ and replaced
  std::string error;       // when not ok: one sentence
  std::string note;        // when ok: something that is not finished, as a sentence
  bool origin_changed = false;  // not ok: the waiting version says another origin than the one shown; it is to be shown again
  bool record_left = false;     // a record of an approval of this item is still in the store (or that could not be told): a mod stays held
};

// ---- Building the item from what is in a folder ----

// The one place that says what `match` and `permissions` of an item are: they are read from the files (manifest.json, boost.toml), never taken from a sender's manifest.
struct TrustBuild {
  std::optional<CodeItem> item;
  std::string hash;
  std::string name;                   // what to call it: a mod's name, else its id
  std::vector<std::string> problems;  // why there is no item, as sentences without a full stop
  std::vector<std::string> warnings;
  size_t hidden_files = 0;            // a mod's files that start with a dot, left out of it
  // A SuperBoost that keeps every rule and holds no code. There is no item, because there is nothing to approve, and `problems` says so. False for everything else, a
  // SuperBoost with a mistake too: then the mistake comes first in `problems`.
  bool data_only = false;
  bool Ok() const { return item.has_value(); }
};
// A boost's "*." sites are refused under a public suffix, and without a list of them (portable code has none) are not taken at all. The browser sets the list of Chromium's
// registry once, at its start; a test sets its own. The callback is held atomically, so setting it from two threads is not a race, but it is a function with no state and the same function every time.
void SetPublicSuffixCheck(bool (*is_public_suffix)(std::string_view host));
bool (*PublicSuffixCheck())(std::string_view host);  // the one that was set, or null
// `files` are the files found under the item's folder (or the one file of a script), as CodeFileInput says, with `bytes`. Every rule of the kind is applied (code_item.h,
// mod_manifest.h for a mod, boost_files.h for a boost, which also has to hold code: a script, or a stylesheet that loads from the network), and ApprovalRefusal.
TrustBuild BuildTrustItem(CodeKind kind, const std::string& id, std::vector<CodeFileInput> files);

// ---- What the prompt says ----

struct ApprovalFileText {
  std::string path;
  std::string summary;  // "42 lines", "new file, 42 lines", "3 lines changed", "removed", "not text, 912 bytes"
  std::string text;     // whole (a first version, or a new file) or the change; invisible characters written out. Empty for a removed file
  bool is_change = false;  // `text` is a change against the approved file
  bool cut = false;     // `text` stops before the end of the file
  bool operator==(const ApprovalFileText&) const = default;
};
struct ApprovalView {
  std::string name;          // “Pomodoro”
  std::string title;         // "“Pomodoro” from Mac mini" / "“Pomodoro” from the folder /x/y"
  std::string kind_line;     // "A mod · 6 files, 14 KB"
  std::string runs_inside;   // a boost with a script
  std::string from_line;     // OriginLine
  std::string signature_line;
  std::string version_line;  // "Version 4; you approved version 3 on 2 Dec" or "First version"; "an older version" says so
  std::string after_line;    // "After this it is on this computer, switched off." / "... and on."
  std::string replaces_line; // what is in the config folder now that this replaces, empty when nothing is
  CodePrompt prompt;         // what it asks for, with the new ones marked, and the file lines
  std::vector<ApprovalFileText> files;
  size_t files_not_shown = 0;
  bool must_read_to_end = false;  // a boost's script or a script: the button works once the whole text was scrolled to its end
  bool can_read_to_end = true;    // false when a text it has to show was cut
  std::string blocked;            // not empty: a file of code cannot be shown in full (not text, a NUL, too long), so Approve does not work, and this says why in a sentence
  bool older = false;
};

// ---- What a file is ----

// Whether a file of an item is code (what a person has to read, whole, before approving it) or data, and what it is called. Nothing is data by its name alone. Every file of a
// boost or a script is code. A mod's file is code when its manifest names it as anything but an icon (a script, a worker, a page, a module) whatever its ending; any other file is
// data only when it is one of a short list of kinds and its content is that kind: PNG, JPEG, GIF, WebP, WOFF and WOFF2 by their first bytes, JSON that parses, CSS and plain text
// that are UTF-8 text. Everything else (no ending, an ending not in the list, content that is not what the ending says, SVG, HTML, wasm) is code.
struct FileClass {
  bool code = true;
  bool binary = false;       // data that is not shown as text
  std::string kind = "code";  // "code", "PNG picture", "JPEG picture", "GIF picture", "WebP picture", "WOFF font", "WOFF2 font", "JSON", "CSS", "text"
};
FileClass ClassifyApprovalFile(CodeKind kind, std::string_view path, std::string_view bytes, const std::set<std::string>& named_as_code);
// The paths manifest.json (a mod's) names as anything but an icon. Empty when it does not parse.
std::set<std::string> ManifestNamedCode(std::string_view manifest_text, std::string_view mod_id);

// ---- Text for a label ----

// `text` in pieces of at most `most` bytes (never fewer than 4), by whole lines; a line longer than that is split between two characters and every piece but its last has
// `continues` set, so the screen can say the line goes on. The pieces joined are `text`, byte for byte.
struct DisplayChunk {
  std::string text;
  bool continues = false;
  bool operator==(const DisplayChunk&) const = default;
};
std::vector<DisplayChunk> ChunkForDisplay(std::string_view text, size_t most);

// The bytes of a file as a person reads them: each kind of line end is one line break, a tab is four spaces, and every character that shows nothing or turns the reading
// order round is written out (ExactCodeText). At most `most` bytes, by whole lines; `cut` says that it stops before the end.
std::string ShownFileText(std::string_view bytes, size_t most, bool* cut);
size_t ShownLineCount(std::string_view bytes);  // how many lines ShownFileText makes of all of it
std::string FileSizeText(uint64_t bytes);  // "512 bytes", "3 KB", "2 MB"

// What a version's files hold, by path: for the first version's whole text and for the change against the approved version.
struct ApprovalFileBytes {
  std::string path;
  std::string bytes;
};
struct ApprovalInput {
  const CodeItem* next = nullptr;
  const std::vector<ApprovalFileBytes>* next_files = nullptr;
  const CodeItem* approved = nullptr;  // null for a first version, or when the approved version is not kept
  const std::vector<ApprovalFileBytes>* approved_files = nullptr;
  const TrustRecord* approved_record = nullptr;
  const CodeOrigin* origin = nullptr;
  std::string name;
  bool signature_verified = false;
  bool in_config_folder_now = false;  // something is at the destination already
};
// Months and days are those of UTC; `now` is only for nothing: the text names the day of the approval.
ApprovalView BuildApprovalView(const ApprovalInput& input);
// "2 Dec" for seconds since 1970 (UTC).
std::string ApprovalDayText(int64_t seconds);

}  // namespace crescent::config
