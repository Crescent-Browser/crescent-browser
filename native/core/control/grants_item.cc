// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/grants_item.h"

#include <algorithm>
#include <array>
#include <utility>

namespace crescent::control {

namespace {

// What a program that is not trusted may hold: it can put something in the item, which the partition list then tells, and can read nothing.
bool OnlyWrites(const AccessEntry& entry) {
  return !entry.authorizations.empty() && std::all_of(entry.authorizations.begin(), entry.authorizations.end(), [](const std::string& authorization) {
    return authorization == "ACLAuthorizationEncrypt" || authorization == "ACLAuthorizationIntegrity";
  });
}

constexpr std::string_view kPartitionId = "ACLAuthorizationPartitionID";

bool Names(const AccessEntry& entry, std::string_view authorization) {
  return std::find(entry.authorizations.begin(), entry.authorizations.end(), authorization) != entry.authorizations.end();
}

GrantsKeyWrite Unwritten(GrantsItem::Done done) { return done == GrantsItem::Done::kNoAnswer ? GrantsKeyWrite::kNoAnswer : GrantsKeyWrite::kFailed; }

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

void AddEntry(ItemAccess& access, AccessEntry entry, std::optional<std::vector<std::string>> partitions) {
  if (!access.partition_entry && entry.authorizations.size() == 1 && entry.authorizations.front() == kPartitionId) {
    access.partition_entry = true;
    access.partitions = std::move(partitions);
    return;
  }
  access.entries.push_back(std::move(entry));
}

bool IsNoAnswer(int32_t status) {
  // errSecUserCanceled, errSecNotAvailable, errSecAuthFailed, errSecNoSuchKeychain, errSecInteractionNotAllowed, errSecInteractionRequired.
  static constexpr std::array<int32_t, 6> kNoAnswer = {-128, -25291, -25293, -25294, -25308, -25315};
  return std::find(kNoAnswer.begin(), kNoAnswer.end(), status) != kNoAnswer.end();
}

bool IsOwnItem(const ItemAccess& access, const ItemOwner& owner) {
  if (owner.partition.empty() || owner.requirement.empty()) return false;
  if (!access.partitions || access.partitions->size() != 1 || access.partitions->front() != owner.partition) return false;
  bool reads = false;
  for (const AccessEntry& entry : access.entries) {
    if (Names(entry, kPartitionId)) return false;
    if (OnlyWrites(entry)) continue;
    if (!entry.programs) return false;
    for (const std::string& program : *entry.programs) {
      if (program != owner.requirement) return false;
    }
    if (!entry.programs->empty() && Names(entry, "ACLAuthorizationDecrypt")) reads = true;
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

GrantsKeyWrite WriteGrantsKey(GrantsItem& item, const ItemOwner& owner, const GrantsKey& key) {
  const std::string value = SerializeGrantsKey(key);
  const GrantsItem::Look look = item.LookAt();
  if (look.seen == GrantsItem::Seen::kNoAnswer) return GrantsKeyWrite::kNoAnswer;
  GrantsItem::Done done;
  if (IsOwn(look, owner)) {
    done = item.Change(value);
  } else {
    if (look.seen == GrantsItem::Seen::kItem) {
      const GrantsItem::Done dropped = item.Delete();
      if (dropped != GrantsItem::Done::kDone) return Unwritten(dropped);
    }
    done = item.Add(value);
  }
  if (done != GrantsItem::Done::kDone) return Unwritten(done);
  const GrantsItem::Look after = item.LookAt();
  if (after.seen == GrantsItem::Seen::kNoAnswer) return GrantsKeyWrite::kNoAnswer;
  return IsOwn(after, owner) ? GrantsKeyWrite::kKept : GrantsKeyWrite::kFailed;
}

}  // namespace crescent::control
