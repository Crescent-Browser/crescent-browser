// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/blocking_pack/manifest.h"

#include <algorithm>
#include <array>
#include <cmath>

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
    } else if (c >= '0' && c <= '9' && digits < 9) {
      parts[part] = parts[part] * 10 + (c - '0');
      ++digits;
    } else {
      return std::nullopt;
    }
  }
  if (digits == 0) return std::nullopt;
  return parts;
}

std::optional<Manifest> ReadManifest(std::string_view bytes) {
  Value root;
  if (!update::json::Parse(bytes, &root)) return std::nullopt;
  if (!HasOnly(root, {"type", "schemaVersion", "sequence", "packId", "version", "url", "size", "sha256", "minAppVersion", "revoked"})) return std::nullopt;
  for (const char* name : {"type", "packId", "version", "url", "sha256", "minAppVersion"}) {
    if (!root.Get(name)->is_string()) return std::nullopt;
  }
  Manifest manifest;
  const auto schema = PositiveInteger(root.Get("schemaVersion"));
  const auto sequence = PositiveInteger(root.Get("sequence"));
  const auto size = PositiveInteger(root.Get("size"));
  if (root.Get("type")->string != "crescent-blocking-pack" || schema != 1 || !sequence || !size || *size > kMaxPackBytes) return std::nullopt;
  manifest.sequence = *sequence;
  manifest.size = *size;
  manifest.pack_id = root.Get("packId")->string;
  manifest.version = root.Get("version")->string;
  manifest.url = root.Get("url")->string;
  manifest.sha256 = root.Get("sha256")->string;
  manifest.min_app_version = root.Get("minAppVersion")->string;
  if (!IsPackId(manifest.pack_id) || !VersionParts(manifest.version) || !update::ValidManifestUrl(manifest.url) || !IsSha256(manifest.sha256) ||
      !update::ParseVersion(manifest.min_app_version)) {
    return std::nullopt;
  }
  const Value* revoked = root.Get("revoked");
  if (!revoked->is_array() || revoked->values.size() > 256) return std::nullopt;
  for (const Value& version : revoked->values) {
    if (!version.is_string() || !VersionParts(version.string)) return std::nullopt;
    manifest.revoked.push_back(version.string);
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
  if (CompareVersions(device.app_version, manifest->min_app_version).value_or(-1) < 0) return refuse(Result::kNeedsNewerApp);
  return Verdict{Result::kAccept, std::move(manifest)};
}

std::optional<int> CompareVersions(std::string_view a, std::string_view b) {
  const auto left = VersionParts(a);
  const auto right = VersionParts(b);
  if (!left || !right) return std::nullopt;
  return *left < *right ? -1 : *left == *right ? 0 : 1;
}

Step NextStep(const Manifest& manifest, std::string_view installed) {
  const auto revoked = [&manifest](std::string_view version) {
    return std::any_of(manifest.revoked.begin(), manifest.revoked.end(), [version](const std::string& entry) { return CompareVersions(entry, version) == 0; });
  };
  if (!revoked(manifest.version) && (installed.empty() || CompareVersions(installed, manifest.version).value_or(-1) < 0)) return Step::kDownload;
  return !installed.empty() && revoked(installed) ? Step::kDrop : Step::kKeep;
}

}  // namespace crescent::blocking_pack
