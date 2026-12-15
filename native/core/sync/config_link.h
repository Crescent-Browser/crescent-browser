// Copyright 2026 Crescent Authors. MIT License.
// Whose vault this computer's config folder syncs with (docs/plans/v0.2/sync-phase-1.md, sections 3.1, 4.1 and 4.2). The browser keeps the owner in Local State
// (crescent.config_sync); this file is the pure rule that says, from the owner and the party a command would go to, whether sync may run. Pure: no file I/O, no
// prefs, no clock. The account ids are the account service's, never an email address.
#pragma once

#include <optional>
#include <string>

namespace crescent::sync {

// Who a command would go to: the vault that answered `status`, and the account behind it. The account is empty for a Hub that has no account behind it.
struct ConfigParty {
  std::string account;
  std::string vault;  // empty: `status` did not answer
  bool operator==(const ConfigParty&) const = default;
};

// The stored link. `vault` is never empty in a stored owner; `account` is empty for a Hub with no account behind it.
struct ConfigOwner {
  std::string account;
  std::string vault;
  bool operator==(const ConfigOwner&) const = default;
};

// What reading the stored link gave. Unreadable is never treated as absent (rule 2 of the design's section 8).
struct ConfigOwnerRead {
  enum class Kind { kAbsent, kPresent, kUnreadable };
  Kind kind = Kind::kAbsent;
  ConfigOwner owner;     // kPresent only
  bool newer = false;    // kUnreadable: written by a later format (a `v` above 1) rather than malformed
  bool operator==(const ConfigOwnerRead&) const = default;
};

enum class ConfigLinkState {
  kNoParty,       // no vault answered: nothing is judged and nothing runs
  kUnlinked,      // no owner stored; the first pass may adopt one (AdoptedOwner)
  kSame,          // runs
  kSameNewVault,  // runs: one person whose Hub was made anew; the owner's vault is updated
  kOther,         // paused, with the question
  kUnknown,       // paused: the stored link cannot be read
};

// Whether `now` (the party that is open at this moment) is still `pass` (the party a pass captured once, from the answer of `status`). The accounts must be equal; the vaults
// too, except that a caller that cannot tell its vault synchronously (the Hub's own computer) gives an empty one, which says nothing against the other. A pass that finds
// the party changed ends at once and does nothing; the next pass judges again.
bool SameParty(const ConfigParty& pass, const ConfigParty& now);

// The judgement of section 4.1.
ConfigLinkState JudgeConfigLink(const ConfigOwnerRead& owner, const ConfigParty& party);

// Whether sync runs under this state (kUnlinked runs only when a link was adopted first).
bool ConfigLinkRuns(ConfigLinkState state);
// Whether the state pauses sync (4.3).
bool ConfigLinkPauses(ConfigLinkState state);

// The owner to store after a judgement of kSame or kSameNewVault, when it differs from the stored one: an empty stored account takes the party's, and a new vault of the
// same account is taken over. None for any other state, and when nothing changes.
std::optional<ConfigOwner> RefreshedOwner(const ConfigOwner& stored, const ConfigParty& party, ConfigLinkState state);

// ---- Adopting a link (4.2) ----
// What reading the theme memory gave, as far as adopting needs it.
struct MemoryRead {
  enum class Kind { kAbsent, kPresent, kError };
  Kind kind = Kind::kAbsent;
  std::string vault;  // kPresent: the vault the memory was made with; empty when it names none (or is not a memory)
};
struct Adoption {
  enum class Kind {
    kNothing,           // nothing to adopt: the switch is off, no vault answered, or a link is stored
    kOwner,             // store `owner`
    kUnreadableMemory,  // the memory could not be read: nothing is adopted and nothing runs
  };
  Kind kind = Kind::kNothing;
  ConfigOwner owner;
};
// Called only while no owner is stored. The first account whose vault is in use while the switch is on becomes the owner. A memory made with another vault means this
// computer last synced with that vault: the owner becomes that vault with no account, which the judgement reads as another party.
Adoption AdoptedOwner(bool themes_on, const ConfigParty& party, const MemoryRead& memory);

// ---- The Move (5.1) ----
// What pressing `Sync` in the question's dialog may do. The dialog names the party it was drawn for (`named`: the account and the vault the pass that paused was bound to). The
// Move writes the owner only if that party is still the one the pause is about (`bound`, from the host's last judgement, with the host still paused) and still the one open now
// (`now`: the party open now, with the vault that is open now: an empty vault is not a party to move to, and the caller reads the vault first where it cannot tell it at once).
// Anything else writes nothing and the card is drawn again.
struct MoveCheck {
  enum class Kind { kWrite, kPartyChanged };
  Kind kind = Kind::kPartyChanged;
  ConfigOwner owner;  // kWrite only: the named party
};
MoveCheck CheckMove(const ConfigParty& named, const ConfigOwnerRead& stored, const ConfigParty& bound, const ConfigParty& now);

// ---- The vault pin (4.4) ----
// `args_json` (the arguments of a `command` or `themeRecords` action) with `"vault"` added, the vault they were planned for. DesktopHub and DesktopReplica refuse
// arguments for another vault with WRONG_VAULT before anything is queued or answered. Empty when `args_json` is not a JSON object or `vault` is empty.
std::string PinToVault(const std::string& args_json, const std::string& vault);

}  // namespace crescent::sync
