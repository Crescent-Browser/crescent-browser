// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/grants_item.h"

#include <algorithm>

namespace crescent::control {

namespace {

// What a program that is not trusted may hold: it can put something in the item, which the partition list then tells, and can read nothing.
bool OnlyWrites(const AccessEntry& entry) {
  return !entry.authorizations.empty() && std::all_of(entry.authorizations.begin(), entry.authorizations.end(), [](const std::string& authorization) {
    return authorization == "ACLAuthorizationEncrypt" || authorization == "ACLAuthorizationIntegrity";
  });
}

bool IsOwn(const GrantsItem::Look& look, const ItemOwner& owner) { return look.seen == GrantsItem::Seen::kItem && IsOwnItem(look.access, owner); }

}  // namespace

std::string PartitionOf(std::string_view team, std::span<const uint8_t> cdhash) {
  if (!team.empty()) return "teamid:" + std::string(team);
  if (cdhash.empty()) return std::string();
  static constexpr std::string_view kHex = "0123456789abcdef";
  std::string partition = "cdhash:";
  for (const uint8_t byte : cdhash) {
    partition += kHex[byte >> 4];
    partition += kHex[byte & 0xf];
  }
  return partition;
}

bool IsOwnItem(const ItemAccess& access, const ItemOwner& owner) {
  if (owner.partition.empty() || owner.program.empty()) return false;
  if (!access.partitions || access.partitions->size() != 1 || access.partitions->front() != owner.partition) return false;
  bool reads = false;
  for (const AccessEntry& entry : access.entries) {
    if (OnlyWrites(entry)) continue;
    if (!entry.programs) return false;
    for (const std::string& program : *entry.programs) {
      if (program != owner.program) return false;
    }
    if (!entry.programs->empty() && std::find(entry.authorizations.begin(), entry.authorizations.end(), "ACLAuthorizationDecrypt") != entry.authorizations.end()) {
      reads = true;
    }
  }
  return reads;
}

GrantsKeyRead ReadGrantsKey(GrantsItem& item, const ItemOwner& owner) {
  GrantsKeyRead read;
  const GrantsItem::Look look = item.LookAt();
  if (look.seen == GrantsItem::Seen::kNoAnswer) return read;
  if (look.seen == GrantsItem::Seen::kNothing) {
    read.state = GrantsKeyRead::State::kAbsent;
    return read;
  }
  if (!IsOwnItem(look.access, owner)) {
    read.state = GrantsKeyRead::State::kForeign;
    return read;
  }
  const std::optional<std::string> value = item.Value();
  if (!value) return read;
  if (!IsOwn(item.LookAt(), owner)) {
    read.state = GrantsKeyRead::State::kForeign;
    return read;
  }
  const std::optional<GrantsKey> key = ParseGrantsKey(*value);
  if (!key) {
    read.state = GrantsKeyRead::State::kAbsent;
    return read;
  }
  read.state = GrantsKeyRead::State::kFound;
  read.key = *key;
  return read;
}

bool WriteGrantsKey(GrantsItem& item, const ItemOwner& owner, const GrantsKey& key) {
  const std::string value = SerializeGrantsKey(key);
  const GrantsItem::Look look = item.LookAt();
  if (look.seen == GrantsItem::Seen::kNoAnswer) return false;
  if (IsOwn(look, owner)) {
    if (!item.Change(value)) return false;
  } else {
    if (look.seen == GrantsItem::Seen::kItem && !item.Delete()) return false;
    if (!item.Add(value)) return false;
  }
  return IsOwn(item.LookAt(), owner);
}

}  // namespace crescent::control
