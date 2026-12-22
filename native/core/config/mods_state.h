// Copyright 2026 Crescent Authors. MIT License.
// What a Profile does with the mods it has read (v0.2 step 7, PR 13): which extension id a mod has, which folders may load without developer mode, what the Profile keeps of
// each mod, and every decision the mods service takes (what to run, what to turn off, what to remove, what to tell the person), as plain functions of what was read and what
// is kept. The browser's mods service only carries these decisions out, so each of them can be tested here, without a browser.
//
// A mod is OFF until a person turns it on in Crescent's own window. Nothing in the config folder can turn one on: this file has no input that is read from there but the
// mod's content hash. The state is kept per Profile, in the Profile's preferences (never in the config folder, never synced):
//
//   on         the person turned it on, and it has not been turned off since
//   approved   the content hash of what the person turned on (code_item.h): the only content that runs
//   grant      the hash of that content's permission set, for the grants of chrome.crescent (a later row) to be bound to
//   changed    the content hash read now, when it is not `approved`: "changed, needs approval"
//   granted    the history permissions of chrome.crescent the person allowed (row 23), for exactly the content `granted_for` while the mod is on. Turning it on or off takes
//              them back, and so does any other content.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

// The folder of a Profile's folder that holds what Crescent staged of its mods: <Profile>/Crescent Mods/<mod id>/<content hash>/ (mod_stage.h).
inline constexpr char kStagedModsFolderName[] = "Crescent Mods";

// ---- Identity ----

// The extension id Chromium derives from an unpacked extension's `key`: the key is decoded from base64, the SHA-256 of those bytes is taken, the first 16 bytes are written
// in hexadecimal and each digit 0-f is written a-p (components/crx_file/id_util.cc, extensions/common/extension.cc). Empty when `key` is not base64 that Chromium decodes.
std::string ExtensionIdFromKey(std::string_view key);
// The extension id of a mod: ExtensionIdFromKey(ModExtensionKey(mod_id)). Two packages with the same mod id have the same extension id, on every computer.
std::string ModExtensionId(std::string_view mod_id);

// ---- The developer-mode exception ----

// Whether an extension loaded as unpacked may load without developer mode: only a copy that Crescent staged. `below_staging_root` are the parts of the extension's path below
// the Profile's "Crescent Mods" folder (the caller works that out from the paths, and an extension that is not below it passes nothing). It has to be exactly two: a mod's id
// and a content hash (64 lower-case hexadecimal digits), and the extension's id and its manifest's `key` have to be those of that mod. Everything else is refused: another
// folder, a deeper or shallower path, an id that is not the mod's (another extension with the same key in another folder is no staged mod), a key that is not the mod's.
bool IsStagedModExtension(const std::vector<std::string>& below_staging_root, std::string_view extension_id, std::string_view public_key);

// Whether a path is somewhere Crescent keeps staged mods, judged on its text alone: some part of it is the name of the staging folder ("Crescent Mods", compared without regard
// to case). `components` are the parts of an absolute path (base::FilePath::GetComponents). It does not look at the Profile or at what is above the name, so it holds for every
// Profile in every user-data folder, opened or not, before any engine exists, and for a path that was written with a ".." or "." in it. It is wider than the staging folders
// themselves on purpose: an extension of any other kind in a folder of that name is refused too, unless the engine authorised exactly it.
bool IsStagingPath(const std::vector<std::string>& components);

// ---- What the Profile keeps of a mod ----

struct ModRecord {
  bool on = false;
  std::string approved;  // the content hash the person turned on; empty if never
  std::string grant;     // CodePermissionsHash of that content
  std::string changed;   // the content hash read now when it is not `approved`; empty when it is
  // The asks of what was turned on (mods_page.h, ModAskKeys), so the next prompt can mark what is new. Empty if never.
  std::vector<std::string> asked;
  std::vector<std::string> granted;
  std::string granted_for;
  bool operator==(const ModRecord&) const = default;
  bool Empty() const { return !on && approved.empty() && grant.empty() && changed.empty(); }
};

// The mods that are held off because of an approval (B5), by id. Two separate holds: an approval that is under way, and an approval whose record could not be settled. The
// second ends only when recovery, or a later approval, says the record is gone.
class ModHolds {
 public:
  ModHolds();
  ~ModHolds();
  ModHolds(const ModHolds&) = delete;
  ModHolds& operator=(const ModHolds&) = delete;
  void Approving(const std::string& id);
  // The approval of `id` ended. `record_left`: a record of it is still in the store, or that could not be told.
  void Ended(const std::string& id, bool record_left);
  // What a recovery found: `stuck` ids have a record that could not be settled. Only a `whole` recovery (every record was read) releases the ones it does not name.
  void Recovered(const std::vector<std::string>& stuck, bool whole);
  bool Held(const std::string& id) const;
  std::vector<std::string> All() const;

 private:
  std::set<std::string> approving_;
  std::set<std::string> unsettled_;
};

enum class ModState {
  kOff,         // listed, not running
  kOn,          // running
  kChanged,     // changed since the person turned it on: off until they approve it again
  kCannotLoad,  // a rule is broken, or it could not be read or staged
  kNeedsNewer,  // crescent.v is a later number than this Crescent reads
  kHeldBack,    // turned on, and not running now (safe mode)
};
std::string_view ModStateName(ModState state);  // "off", "on", "changed", "cannot_load", "needs_newer", "held_back"

// What the person sees on a mod that changed (Settings, row 14): the mod is off, and this is the line under its name.
inline constexpr char kModChangedStatus[] = "Changed since you turned it on. It is off until you review it and turn it on again.";
inline constexpr char kModOffStatus[] = "Off";
inline constexpr char kModOnStatus[] = "On";
inline constexpr char kModNeedsNewerStatus[] = "Needs a newer Crescent";
inline constexpr char kModHeldBackStatus[] = "On, but not running: safe mode is on";

// ---- What was read ----

enum class ModReadKind {
  kValid,       // read whole, no rule broken
  kInvalid,     // read whole, and a rule is broken (or the folder is a link): `reason` says which
  kNeedsNewer,  // crescent.v is a later number than this Crescent reads
  kUnreadable,  // the file system would not give it whole: nothing is known of its content, so nothing is changed
  kGone,        // the folder is not in mods/ any more (and mods/ was read)
};

struct ModRead {
  ModReadKind kind = ModReadKind::kUnreadable;
  std::string hash;              // the content hash, when valid
  std::string permissions_hash;  // CodePermissionsHash, when valid
  std::string reason;            // one line, when not valid
  std::vector<std::string> asks;  // ModAskKeys of it, when valid
  bool staged_ok = false;        // a valid mod's staged copy is there and was read back as it should be
  std::string stage_error;       // why not, when it is valid and not staged
};

struct ModEnvironment {
  bool regular_profile = true;  // a Private or Guest Profile never loads a mod
  bool safe_mode = false;       // safe mode loads none
  bool running = false;         // the mod is running now (only used when its folder could not be read)
};

// ---- Decisions ----

struct ModDecision {
  bool keep_record = true;  // false: the Profile keeps nothing of this mod (it is gone, or nothing was ever kept)
  ModRecord record;
  ModState state = ModState::kOff;
  std::string status;       // the words for Settings
  bool want_loaded = false;     // it runs, from the staged copy of the content hash `approved`
  bool unload = false;          // it must not run: if it is registered and enabled, disable it
  bool uninstall = false;       // its folder is gone: remove it from Chromium
  bool remove_staged = false;   // and remove its staged copies
  bool turned_off = false;      // this decision turned off a mod that was on
};

// What to do with one mod after a read, given what the Profile kept of it (`before`, or null) and the environment. Never turns a mod on: only DecideTurnOn does.
ModDecision DecideMod(const ModRecord* before, const ModRead& read, const ModEnvironment& environment);

struct TurnOnDecision {
  bool ok = false;
  std::string refusal;  // a sentence, when not ok
  ModRecord record;     // what to keep, when ok
};
// The one decision that turns a mod on. It is asked for by the click in Crescent's own window (row 14), which names the content hash it showed. Refused when the mod is not valid,
// when what was read now is not what was shown, and when its staged copy is not there.
TurnOnDecision DecideTurnOn(const ModRecord* before, const ModRead& read, std::string_view shown_hash, const ModEnvironment& environment);
// The history permissions that stand for a mod running the content `content_hash`: those of `record`, only while it is on and that content is both what was approved and what
// they were allowed for.
std::vector<std::string> GrantedHistory(const ModRecord* record, std::string_view content_hash);
// The person allowed `permissions` (names of the permission table that need sites; any other is dropped) in Crescent's window, shown for the content `shown_hash`. Refused
// (none) unless the mod is on and runs exactly that content. What was allowed before for it stays.
std::optional<ModRecord> DecideGrant(const ModRecord* record, std::string_view shown_hash, const std::vector<std::string>& permissions);

// Turning off keeps what was approved (the record is not erased), so the next prompt can show what changed.
ModRecord DecideTurnOff(const ModRecord* before);

// ---- What happens outside Crescent ----

// Something other than the mods service changed an extension that has a mod's id: the extensions page, a crash, a reload, Chromium at startup.
enum class OutsideEvent { kDisabled, kUninstalled, kEnabled, kLoaded, kReloaded };

struct OutsideDecision {
  bool record_off = false;      // the person turned it off there: keep that
  bool disable_again = false;   // it is on there and must not be: turn it off again
  bool verify = false;          // it runs from the staged copy: read the copy back, and turn it off if it differs
};
// `record` is what the Profile keeps of the mod (null for none); `from_approved_copy` says that the extension's folder is the staged copy of the content hash `approved`.
OutsideDecision DecideOutside(const ModRecord* record, OutsideEvent event, bool from_approved_copy, bool safe_mode);

}  // namespace crescent::config
