// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/blocking_pack/manifest.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <utility>

#include "native/core/update/json_value.h"
#include "native/core/update/version.h"

namespace crescent::blocking_pack {
namespace {

using update::json::Value;

std::optional<std::string> DecodeBase64Text(std::string_view text) {
  constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  if (text.empty() || text.size() % 4 != 0) return std::nullopt;
  size_t padding = 0;
  while (padding < 2 && text[text.size() - 1 - padding] == '=') ++padding;
  std::string out;
  uint32_t bits = 0;
  int count = 0;
  for (const char c : text.substr(0, text.size() - padding)) {
    const size_t digit = kAlphabet.find(c);
    if (digit == std::string_view::npos) return std::nullopt;
    bits = (bits << 6) | static_cast<uint32_t>(digit);
    count += 6;
    if (count >= 8) {
      count -= 8;
      out.push_back(static_cast<char>((bits >> count) & 0xff));
    }
  }
  if ((bits & ((1u << count) - 1)) != 0) return std::nullopt;  // one spelling only
  return out;
}

bool HasOnly(const Value& object, std::initializer_list<std::string_view> names) {
  if (!object.is_object() || object.keys.size() != names.size()) return false;
  return std::all_of(names.begin(), names.end(), [&object](std::string_view name) { return object.Get(name) != nullptr; });
}

std::optional<int64_t> PositiveInteger(const Value* value) {
  if (!value || value->type != Value::Type::kNumber || value->number < 1 || value->number > 9007199254740991.0 || std::floor(value->number) != value->number) return std::nullopt;
  return static_cast<int64_t>(value->number);
}

bool IsPackId(std::string_view id) {
  return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) { return c >= 'a' && c <= 'p'; });
}

bool IsSha256(std::string_view text) {
  return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::optional<std::array<int64_t, 4>> VersionParts(std::string_view text) {
  std::array<int64_t, 4> parts{};
  size_t part = 0;
  size_t digits = 0;
  for (const char c : text) {
    if (c == '.') {
      if (digits == 0 || ++part == parts.size()) return std::nullopt;
      digits = 0;
    } else if (c >= '0' && c <= '9' && digits < 9 && !(digits > 0 && parts[part] == 0)) {
      parts[part] = parts[part] * 10 + (c - '0');
      ++digits;
    } else {
      return std::nullopt;
    }
  }
  if (digits == 0) return std::nullopt;
  return parts;
}

bool IsPackFileName(std::string_view name) {
  constexpr std::string_view kSuffix = ".crx";
  if (name.size() <= kSuffix.size() || name.size() > 128 || name.front() == '.' || name.substr(name.size() - kSuffix.size()) != kSuffix) return false;
  return std::all_of(name.begin(), name.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_';
  });
}

bool AreStrings(const Value& object, std::initializer_list<std::string_view> names) {
  return std::all_of(names.begin(), names.end(), [&object](std::string_view name) { return object.Get(name)->is_string(); });
}

std::optional<Pack> ReadPack(const Value& value) {
  if (!HasOnly(value, {"version", "url", "size", "sha256"}) || !AreStrings(value, {"version", "url", "sha256"})) return std::nullopt;
  const auto size = PositiveInteger(value.Get("size"));
  Pack pack{value.Get("version")->string, value.Get("url")->string, size.value_or(0), value.Get("sha256")->string};
  if (!size || *size > kMaxPackBytes || !VersionParts(pack.version) || !update::ValidManifestUrl(pack.url) || !IsSha256(pack.sha256)) return std::nullopt;
  return pack;
}

std::optional<Manifest> ReadManifest(std::string_view bytes) {
  Value root;
  if (!update::json::Parse(bytes, &root) || !HasOnly(root, {"type", "schemaVersion", "sequence", "packId", "minAppVersion", "pack"}) ||
      !AreStrings(root, {"type", "packId", "minAppVersion"})) {
    return std::nullopt;
  }
  Manifest manifest;
  const auto sequence = PositiveInteger(root.Get("sequence"));
  if (root.Get("type")->string != "crescent-blocking-pack" || PositiveInteger(root.Get("schemaVersion")) != 1 || !sequence) return std::nullopt;
  manifest.sequence = *sequence;
  manifest.pack_id = root.Get("packId")->string;
  manifest.min_app_version = root.Get("minAppVersion")->string;
  if (!IsPackId(manifest.pack_id) || !update::ParseVersion(manifest.min_app_version)) return std::nullopt;
  if (const Value& pack = *root.Get("pack"); pack.type != Value::Type::kNull) {
    manifest.pack = ReadPack(pack);
    if (!manifest.pack) return std::nullopt;
  }
  return manifest;
}

}  // namespace

const char* ReasonCode(Result result) {
  switch (result) {
    case Result::kAccept: return "accept";
    case Result::kMalformed: return "malformed";
    case Result::kInvalidField: return "invalid-field";
    case Result::kUntrustedKey: return "untrusted-key";
    case Result::kBadSignature: return "bad-signature";
    case Result::kWrongPack: return "wrong-pack";
    case Result::kNeedsNewerApp: return "needs-newer-app";
    case Result::kRollback: return "rollback";
  }
  return "malformed";
}

Verdict Verify(std::string_view envelope, const std::vector<update::PinnedKey>& keys, const Device& device, const update::Ed25519Verify& ed25519) {
  const auto refuse = [](Result result) { return Verdict{result, std::nullopt}; };
  Value root;
  if (envelope.size() > kMaxEnvelopeBytes || !update::json::Parse(envelope, &root) || !HasOnly(root, {"payload", "signatures"})) return refuse(Result::kMalformed);
  const Value& signatures = *root.Get("signatures");
  if (!root.Get("payload")->is_string() || !signatures.is_array() || signatures.values.empty() || signatures.values.size() > 4) return refuse(Result::kMalformed);
  const auto bytes = DecodeBase64Text(root.Get("payload")->string);
  if (!bytes) return refuse(Result::kMalformed);

  bool known = false;
  bool signed_by_us = false;
  for (const Value& entry : signatures.values) {
    std::array<uint8_t, 64> signature;
    if (!HasOnly(entry, {"keyId", "signature"}) || !entry.Get("keyId")->is_string() || !entry.Get("signature")->is_string() ||
        !update::DecodeBase64(entry.Get("signature")->string, &signature)) {
      return refuse(Result::kMalformed);
    }
    for (const update::PinnedKey& key : keys) {
      if (!key.active || key.key_id != entry.Get("keyId")->string) continue;
      known = true;
      if (ed25519(*bytes, signature, key.public_key)) signed_by_us = true;
    }
  }
  if (!known) return refuse(Result::kUntrustedKey);
  if (!signed_by_us) return refuse(Result::kBadSignature);

  std::optional<Manifest> manifest = ReadManifest(*bytes);
  if (!manifest) return refuse(Result::kInvalidField);
  if (manifest->pack_id != device.pack_id) return refuse(Result::kWrongPack);
  if (manifest->sequence < device.last_sequence) return refuse(Result::kRollback);
  // A release says 0.2.0; a development build still carries Chromium's own four numbers, and is newer than any release.
  // "No pack" is for every browser: one that is too old for the packs of today may have one that is to be taken back.
  if (manifest->pack && CompareVersions(device.app_version, manifest->min_app_version).value_or(-1) < 0) return refuse(Result::kNeedsNewerApp);
  return Verdict{Result::kAccept, std::move(manifest)};
}

std::optional<int> CompareVersions(std::string_view a, std::string_view b) {
  const auto left = VersionParts(a);
  const auto right = VersionParts(b);
  if (!left || !right) return std::nullopt;
  return *left < *right ? -1 : *left == *right ? 0 : 1;
}

std::string WriteRecord(const Record& record) {
  std::string out = "{\"sequence\": " + std::to_string(record.sequence);
  if (record.has_pack()) {
    out += ", \"version\": \"" + record.version + "\", \"file\": \"" + record.file + "\", \"sha256\": \"" + record.sha256 + "\"";
  }
  return out + "}\n";
}

std::optional<Record> ReadRecord(std::string_view json) {
  Value root;
  if (!update::json::Parse(json, &root) || !root.is_object()) return std::nullopt;
  const auto sequence = PositiveInteger(root.Get("sequence"));
  if (!sequence) return std::nullopt;
  if (HasOnly(root, {"sequence"})) return Record{*sequence, {}, {}, {}};
  if (!HasOnly(root, {"sequence", "version", "file", "sha256"}) || !AreStrings(root, {"version", "file", "sha256"})) return std::nullopt;
  Record record{*sequence, root.Get("version")->string, root.Get("file")->string, root.Get("sha256")->string};
  if (!VersionParts(record.version) || !IsPackFileName(record.file) || !IsSha256(record.sha256)) return std::nullopt;
  return record;
}

Record RecordFor(const Manifest& manifest) {
  if (!manifest.pack) return Record{manifest.sequence, {}, {}, {}};
  // The sequence in the name: a pack published again under its old version does not take the place of a file a Profile may be reading.
  return Record{manifest.sequence, manifest.pack->version, "pack-" + manifest.pack->version + "-" + std::to_string(manifest.sequence) + ".crx", manifest.pack->sha256};
}

Step NextStep(const Manifest& manifest, const Record& record, bool file_here) {
  if (!manifest.pack && record.has_pack()) return Step::kDrop;
  if (manifest.pack) {
    const bool same_version = record.has_pack() && CompareVersions(record.version, manifest.pack->version) == 0;
    if (same_version && record.sha256 != manifest.pack->sha256) return Step::kRefuse;
    if (!same_version || !file_here) return Step::kDownload;
  }
  return manifest.sequence > record.sequence ? Step::kNote : Step::kKeep;
}

}  // namespace crescent::blocking_pack
