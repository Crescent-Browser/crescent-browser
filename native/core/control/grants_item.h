// Copyright 2026 Crescent Authors. MIT License.
// The one item the system keeps for a data folder, which holds the key of its grants file (grants_file.h), and whether that item is this Crescent's own
// (docs/plans/v0.2/cli-and-agents.md, section 2.6). A program of the person's can replace an item's value without a question, and can put an item of its own
// where Crescent looks. So the item is looked at before its value is asked for: what the system reports of who may use it has to name this Crescent and nobody
// else. The browser gives the item (chromium/crescent/control_grants_keychain.h, macOS); the rules are here so that ctest (crescent_control) tests them.
//
// C++20, standard library only. Nothing here throws.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/grants_file.h"

namespace crescent::control {

// One entry of an item's access list, as the system says it.
struct AccessEntry {
  std::vector<std::string> authorizations;           // "ACLAuthorizationDecrypt"
  std::optional<std::vector<std::string>> programs;  // who it lets do that without a question; nullopt: every program
};

// Who may use an item. Nothing of its value.
struct ItemAccess {
  // The signing identities the system lets use the item without the keychain's password (its "partition list"); nullopt when the item has no such list, or
  // it does not read.
  std::optional<std::vector<std::string>> partitions;
  std::vector<AccessEntry> entries;  // the rest of the access list
};

// This copy of Crescent, as the system names it.
struct ItemOwner {
  std::string partition;  // "teamid:<team>" or "cdhash:<hex>"
  std::string program;    // what an access list calls it
};

// The partition of a program signed by `team`, else of the one whose code hash is `cdhash`. Empty when neither is known.
std::string PartitionOf(std::string_view team, std::span<const uint8_t> cdhash);

// Whether the item is `owner`'s alone: its partition list is exactly the owner's identity; every entry that lets a program do more than write to the item
// names no program but the owner's; and one of them lets the owner read it. An item made or changed by another program does not pass.
bool IsOwnItem(const ItemAccess& access, const ItemOwner& owner);

// The system's item of one data folder. Used on one sequence, which may block.
class GrantsItem {
 public:
  enum class Seen {
    kNothing,   // there is none
    kItem,      // there is one, and `access` says who may use it
    kNoAnswer,  // the system did not say: it is locked, or refused
  };
  struct Look {
    Seen seen = Seen::kNoAnswer;
    ItemAccess access;
  };

  virtual ~GrantsItem() = default;
  // Never reads the value, so that the system asks the person nothing.
  virtual Look LookAt() = 0;
  // The value. The system may ask the person before it gives it.
  virtual std::optional<std::string> Value() = 0;
  // A new item, which the system makes this program's own. False when there is one already.
  virtual bool Add(std::string_view value) = 0;
  // The value of the item that is there, changed where it is.
  virtual bool Change(std::string_view value) = 0;
  virtual bool Delete() = 0;
};

struct GrantsKeyRead {
  enum class State {
    kFound,
    kAbsent,   // there is none, or what is there is not one
    kForeign,  // there is one that is not this Crescent's: its value is not used
    kLocked,   // the system did not give it
  };
  State state = State::kLocked;
  GrantsKey key;  // kFound only
};

// The key the item holds. The value is asked for only when the item is the owner's, and it is taken only when the item still is after that: a program could
// replace it between the look and the read.
GrantsKeyRead ReadGrantsKey(GrantsItem& item, const ItemOwner& owner);

// Keeps `key`. The owner's item is changed where it is, so that nothing can stop between a delete and an add. An item that is not the owner's is deleted and
// a new one made: the key is never written into what another program may read. True only when the item is then the owner's.
bool WriteGrantsKey(GrantsItem& item, const ItemOwner& owner, const GrantsKey& key);

}  // namespace crescent::control
