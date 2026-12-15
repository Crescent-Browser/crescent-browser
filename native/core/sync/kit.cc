// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/kit.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/envelope.h"
#include "native/core/sync/model.h"

namespace crescent::sync {
namespace {
const char kCrockford[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
}

std::string Base32(const Bytes& bytes) {
  std::string out;
  uint32_t acc = 0;
  int bits = 0;
  for (uint8_t byte : bytes) {
    acc = (acc << 8) | byte; bits += 8;
    while (bits >= 5) { out.push_back(kCrockford[(acc >> (bits - 5)) & 31]); bits -= 5; }
    acc &= (1u << bits) - 1;
  }
  if (bits) out.push_back(kCrockford[(acc << (5 - bits)) & 31]);
  return out;
}

Bytes Unbase32(const std::string& text) {
  Bytes out;
  uint32_t acc = 0;
  int bits = 0;
  for (char raw : text) {
    if (std::isspace(static_cast<unsigned char>(raw)) || raw == '-') continue;
    char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    if (c == 'O') c = '0';
    if (c == 'I' || c == 'L') c = '1';
    const char* at = std::char_traits<char>::find(kCrockford, 32, c);
    if (!at || c == '\0') throw ProtocolError("BAD_KIT", "bad kit character");
    acc = (acc << 5) | static_cast<uint32_t>(at - kCrockford); bits += 5;
    if (bits >= 8) { out.push_back(static_cast<uint8_t>((acc >> (bits - 8)) & 255)); bits -= 8; acc &= (1u << bits) - 1; }
  }
  return out;
}

namespace {
Bytes Checksum(const Crypto& crypto, const Bytes& body) { Bytes d = crypto.Sha256(body); d.resize(2); return d; }
std::string Trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}
}  // namespace

std::string KitCode(const Crypto& crypto, const Kit& kit) {
  if (kit.vault_bytes.size() != 16 || kit.recovery_private.size() != 32) throw ProtocolError("BAD_KIT", "a Kit holds a 16-byte vault id and a 32-byte private scalar");
  Bytes body = kit.vault_bytes;
  Append(&body, kit.recovery_private);
  Bytes all = body;
  Append(&all, Checksum(crypto, body));
  const std::string text = Base32(all);
  std::string out = "CRKIT2";
  for (size_t i = 0; i < text.size(); i += 4) { out += '-'; out += text.substr(i, 4); }
  return out;
}

Kit ParseKitCode(const Crypto& crypto, const std::string& code) {
  const std::string trimmed = Trim(code);
  if (trimmed.size() < 6 || !std::equal(trimmed.begin(), trimmed.begin() + 6, "CRKIT2", [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == b; }))
    throw ProtocolError("BAD_KIT", "not a Recovery Kit code");
  size_t at = 6;
  while (at < trimmed.size() && (std::isspace(static_cast<unsigned char>(trimmed[at])) || trimmed[at] == '-')) ++at;
  if (at >= trimmed.size()) throw ProtocolError("BAD_KIT", "not a Recovery Kit code");
  const Bytes bytes = Unbase32(trimmed.substr(at));
  if (bytes.size() < 50) throw ProtocolError("BAD_KIT", "code too short");
  const Bytes body(bytes.begin(), bytes.begin() + 48);
  const Bytes check(bytes.begin() + 48, bytes.begin() + 50);
  if (Checksum(crypto, body) != check) throw ProtocolError("BAD_KIT", "checksum mismatch");
  return Kit{Bytes(body.begin(), body.begin() + 16), Bytes(body.begin() + 16, body.end())};
}

Json KitFile(const std::string& vault, const Bytes& recovery_private) {
  Json f = Json::MakeObject();
  f.Set("v", 2); f.Set("type", "recovery-kit"); f.Set("vault", vault); f.Set("recoveryKey", Base64(recovery_private));
  return f;
}

Json ExportBackup(const Crypto& crypto, const std::vector<Json>& membership, const Json& snapshot) {
  CheckSnapshot(snapshot);
  const size_t index = static_cast<size_t>(snapshot.Get("membershipIndex")->as_int());
  if (membership.size() < index) throw ProtocolError("BAD_REQUEST", "the chain is shorter than the snapshot expects");
  {
    // a backup is useful only if its checkpoint already contains the Kit: the active recovery member and the key of the snapshot's epoch wrapped to it
    const std::vector<Json> prefix(membership.begin(), membership.begin() + index);
    const Chain at = VerifyChain(crypto, prefix);
    bool has_kit = false;
    for (const auto& kv : at.members) {
      if (kv.second.active && kv.second.role == "recovery" && WrapFor(prefix, kv.first, snapshot.Get("keyEpoch")->as_int())) has_kit = true;
    }
    if (!has_kit) throw ProtocolError("BAD_REQUEST", "the checkpoint does not include the Recovery Kit: take a new snapshot");
  }
  Json chain = Json::MakeArray();
  for (size_t i = 0; i < index; ++i) chain.Push(membership[i]);
  Json b = Json::MakeObject();
  b.Set("v", 2); b.Set("type", kBackupType); b.Set("vault", snapshot.Get("vault")->as_string()); b.Set("membership", std::move(chain)); b.Set("snapshot", snapshot);
  return b;
}

Restored RestoreFromBackup(const Crypto& crypto, const Kit& kit, const Json& backup, int64_t reader_version) {
  auto bad = [](const char* code, const char* why) { throw ProtocolError(code, why); };
  const Json* type = backup.is_object() ? backup.Get("type") : nullptr;
  const Json* version = backup.is_object() ? backup.Get("v") : nullptr;
  const Json* membership = backup.is_object() ? backup.Get("membership") : nullptr;
  if (!version || !version->is_int() || version->as_int() != 2 || !type || !type->is_string() || type->as_string() != kBackupType || !membership || !membership->is_array()) bad("BAD_REQUEST", "not a backup bundle");
  const Json* snapshot_ptr = backup.Get("snapshot");
  if (!snapshot_ptr) bad("BAD_REQUEST", "not a backup bundle");
  const Json& snapshot = *snapshot_ptr;
  CheckSnapshot(snapshot);
  if (snapshot.Get("minReaderVersion")->as_int() > reader_version) bad("UPDATE_REQUIRED", "the backup needs a newer reader");
  const std::string vault = Base64Url(kit.vault_bytes);
  const Chain chain = VerifyChain(crypto, membership->items());
  const Json* bundle_vault = backup.Get("vault");
  if (chain.vault != vault || snapshot.Get("vault")->as_string() != vault || !bundle_vault || !bundle_vault->is_string() || bundle_vault->as_string() != vault) bad("BAD_REQUEST", "the Kit is for another vault");
  if (snapshot.Get("membershipIndex")->as_int() != chain.index || snapshot.Get("keyEpoch")->as_int() != chain.epoch) bad("BAD_REQUEST", "the chain must end where the snapshot was taken");
  KeyPair recovery = crypto.ImportScalar(kit.recovery_private);
  try {
    const std::string device = DeviceIdOf(crypto, recovery.public_key);
    auto me = chain.members.find(device);
    if (me == chain.members.end() || !me->second.active || me->second.role != "recovery") bad("UNAUTHORIZED", "the Kit is not the recovery member of this chain");
    auto author = chain.members.find(snapshot.Get("device")->as_string());
    if (author == chain.members.end() || !author->second.active || author->second.role != "member" || !VerifySnapshot(crypto, snapshot, author->second.public_key)) bad("BAD_SIGNATURE", "snapshot");
    const int64_t epoch = snapshot.Get("keyEpoch")->as_int();
    const std::optional<std::string> wrap = WrapFor(membership->items(), device, epoch);
    if (!wrap) bad("BAD_MEMBERSHIP", "no wrap of the snapshot epoch for the recovery member");
    Restored out;
    out.vault_key = UnwrapVaultKey(crypto, vault, epoch, device, recovery, *wrap);
    out.epoch = epoch;
    out.chain = chain;
    out.state = OpenSnapshot(crypto, out.vault_key, snapshot);
    ValidateSerializedState(out.state);
    out.snapshot = snapshot;
    out.recovery_key = recovery;
    return out;
  } catch (...) {
    crypto.Release(recovery.handle);
    throw;
  }
}

}  // namespace crescent::sync
