// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/config_link.h"

#include "native/core/sync/json.h"

namespace crescent::sync {

bool SameParty(const ConfigParty& pass, const ConfigParty& now) {
  if (pass.account != now.account) return false;
  return pass.vault.empty() || now.vault.empty() || pass.vault == now.vault;
}

ConfigLinkState JudgeConfigLink(const ConfigOwnerRead& read, const ConfigParty& party) {
  if (party.vault.empty()) return ConfigLinkState::kNoParty;
  switch (read.kind) {
    case ConfigOwnerRead::Kind::kAbsent:
      return ConfigLinkState::kUnlinked;
    case ConfigOwnerRead::Kind::kUnreadable:
      return ConfigLinkState::kUnknown;
    case ConfigOwnerRead::Kind::kPresent:
      break;
  }
  const ConfigOwner& owner = read.owner;
  // A stored owner with no vault is not one this code writes: it cannot be compared, so it pauses.
  if (owner.vault.empty()) return ConfigLinkState::kUnknown;
  const bool accounts_set = !owner.account.empty() && !party.account.empty();
  if (owner.vault == party.vault) {
    // An empty account on either side says nothing against the other.
    if (accounts_set && owner.account != party.account) return ConfigLinkState::kOther;
    return ConfigLinkState::kSame;
  }
  if (accounts_set && owner.account == party.account) return ConfigLinkState::kSameNewVault;
  return ConfigLinkState::kOther;
}

bool ConfigLinkRuns(ConfigLinkState state) { return state == ConfigLinkState::kSame || state == ConfigLinkState::kSameNewVault; }

bool ConfigLinkPauses(ConfigLinkState state) { return state == ConfigLinkState::kOther || state == ConfigLinkState::kUnknown; }

std::optional<ConfigOwner> RefreshedOwner(const ConfigOwner& stored, const ConfigParty& party, ConfigLinkState state) {
  if (state != ConfigLinkState::kSame && state != ConfigLinkState::kSameNewVault) return std::nullopt;
  ConfigOwner next = stored;
  if (state == ConfigLinkState::kSameNewVault) next.vault = party.vault;
  if (next.account.empty()) next.account = party.account;
  if (next == stored) return std::nullopt;
  return next;
}

Adoption AdoptedOwner(bool themes_on, const ConfigParty& party, const MemoryRead& memory) {
  Adoption none;
  if (!themes_on || party.vault.empty()) return none;
  Adoption adoption;
  switch (memory.kind) {
    case MemoryRead::Kind::kError:
      adoption.kind = Adoption::Kind::kUnreadableMemory;
      return adoption;
    case MemoryRead::Kind::kAbsent:
      break;
    case MemoryRead::Kind::kPresent:
      if (!memory.vault.empty() && memory.vault != party.vault) {
        adoption.kind = Adoption::Kind::kOwner;
        adoption.owner = ConfigOwner{std::string(), memory.vault};
        return adoption;
      }
      break;
  }
  adoption.kind = Adoption::Kind::kOwner;
  adoption.owner = ConfigOwner{party.account, party.vault};
  return adoption;
}

MoveCheck CheckMove(const ConfigParty& named, const ConfigOwnerRead& stored, const ConfigParty& bound, const ConfigParty& now) {
  MoveCheck check;
  // A link written by a later Crescent is not ours to write over (5.3), however the card was drawn: the read here is the fresh one, and `newer` is part of it.
  if (stored.kind == ConfigOwnerRead::Kind::kUnreadable && stored.newer) return check;
  // Only a pause has a question to answer; a vault is needed to name an owner; the party the host judged must be the one named, and the party open now too, with its vault KNOWN
  // and equal: SameParty lets an empty vault stand for any, which here would let a Hub that was retired and replaced under the same account pass for the one the dialog named
  // (finding 4 of the third review). The caller that cannot tell the vault at once asks for it before it asks this.
  if (!ConfigLinkPauses(JudgeConfigLink(stored, named)) || named.vault.empty() || !(bound == named) || now.vault.empty() || !(now == named)) return check;
  check.kind = MoveCheck::Kind::kWrite;
  check.owner = ConfigOwner{named.account, named.vault};
  return check;
}

std::string PinToVault(const std::string& args_json, const std::string& vault) {
  if (vault.empty()) return std::string();
  try {
    ParseOptions options;
    options.strict_keys = false;
    options.max_depth = 64;
    Json args = args_json.empty() ? Json::MakeObject() : ParseJson(args_json, options);
    if (!args.is_object()) return std::string();
    args.Set("vault", vault);
    return CanonicalJson(args);
  } catch (...) {
    return std::string();
  }
}

}  // namespace crescent::sync
