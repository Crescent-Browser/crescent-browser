// Copyright 2026 Crescent Authors. MIT License.
// The blocking pack's description against tests/fixtures/blocking-pack-manifest-vectors.json (its path is the argument). OpenSSL 3 is the test's Ed25519.
#include "native/core/blocking_pack/manifest.h"

#include <openssl/evp.h>

#include "native/core/update/json_value.h"
#include "native/core/update/test/check.h"

using namespace crescent;
using update::json::Value;

namespace {

bool OpenSslVerify(std::string_view message, const std::array<uint8_t, 64>& signature, const std::array<uint8_t, 32>& public_key) {
  EVP_PKEY* key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, public_key.data(), public_key.size());
  EVP_MD_CTX* context = EVP_MD_CTX_new();
  const bool verified = key && context && EVP_DigestVerifyInit(context, nullptr, nullptr, nullptr, key) == 1 &&
                        EVP_DigestVerify(context, signature.data(), signature.size(), reinterpret_cast<const uint8_t*>(message.data()), message.size()) == 1;
  EVP_MD_CTX_free(context);
  EVP_PKEY_free(key);
  return verified;
}

const char* StepName(blocking_pack::Step step) {
  switch (step) {
    case blocking_pack::Step::kKeep: return "keep";
    case blocking_pack::Step::kRefuse: return "refuse";
    case blocking_pack::Step::kNote: return "note";
    case blocking_pack::Step::kDownload: return "download";
    case blocking_pack::Step::kDrop: return "drop";
  }
  return "";
}

}  // namespace

int main(int argc, char** argv) {
  Value vectors;
  CHECK(argc == 2 && update::json::Parse(update::test::ReadFile(argv[1]), &vectors));
  if (update::test::Failures()) return 1;

  std::vector<update::PinnedKey> keys;
  for (const Value& entry : vectors.Get("keys")->values) {
    update::PinnedKey key{entry.Get("keyId")->string, {}, true};
    CHECK(update::DecodeBase64(entry.Get("publicKey")->string, &key.public_key));
    keys.push_back(key);
  }
  for (const Value& entry : vectors.Get("cases")->values) {
    const Value& on = *entry.Get("device");
    const blocking_pack::Device device{on.Get("packId")->string, on.Get("appVersion")->string, static_cast<int64_t>(on.Get("lastSequence")->number)};
    const std::string& envelope = entry.Get("envelope")->string;
    const blocking_pack::Verdict verdict = blocking_pack::Verify(envelope, keys, device, &OpenSslVerify);
    const std::string result = blocking_pack::ReasonCode(verdict.result);
    if (result != entry.Get("result")->string) std::fprintf(stderr, "%s: %s\n", entry.Get("name")->string.c_str(), result.c_str());
    CHECK_EQ(result, entry.Get("result")->string);
    CHECK_EQ(verdict.manifest.has_value(), result == "accept");
    if (verdict.manifest) {
      CHECK_EQ(verdict.manifest->pack ? verdict.manifest->pack->version : std::string(), entry.Get("version")->string);
      CHECK_EQ(verdict.manifest->sequence, static_cast<int64_t>(entry.Get("sequence")->number));
    }
    if (result == "accept") {  // a retired key signs nothing
      std::vector<update::PinnedKey> retired = keys;
      for (auto& key : retired) key.active = false;
      CHECK(blocking_pack::Verify(envelope, retired, device, &OpenSslVerify).result == blocking_pack::Result::kUntrustedKey);
    }
  }
  for (const Value& entry : vectors.Get("steps")->values) {
    blocking_pack::Manifest manifest;
    manifest.sequence = static_cast<int64_t>(entry.Get("sequence")->number);
    if (const std::string& version = entry.Get("pack")->string; !version.empty()) manifest.pack = blocking_pack::Pack{version, "", 1, "digest of " + version};
    blocking_pack::Record record;
    if (const Value& has = *entry.Get("has"); has.is_array()) {
      const std::string& version = has.values[1].string;
      record.sequence = static_cast<int64_t>(has.values[0].number);
      if (!version.empty()) record = {record.sequence, version, "pack.crx", has.values.size() > 2 ? has.values[2].string : "digest of " + version};
    }
    const bool file_here = !entry.Get("fileGone");
    CHECK_EQ(std::string(StepName(blocking_pack::NextStep(manifest, record, file_here))), entry.Get("step")->string);
    if (entry.Get("step")->string != "keep" && entry.Get("step")->string != "refuse") {  // and carrying it out leaves nothing to do
      CHECK(blocking_pack::NextStep(manifest, blocking_pack::RecordFor(manifest), true) == blocking_pack::Step::kKeep);
    }
  }
  for (const Value& entry : vectors.Get("records")->values) {
    const auto record = blocking_pack::ReadRecord(entry.Get("json")->string);
    CHECK_EQ(record.has_value(), entry.Get("good")->boolean);
    if (record) CHECK_EQ(blocking_pack::WriteRecord(*blocking_pack::ReadRecord(blocking_pack::WriteRecord(*record))), blocking_pack::WriteRecord(*record));
  }
  CHECK(!blocking_pack::CompareVersions("1..2", "1") && !blocking_pack::CompareVersions("", "1") && !blocking_pack::CompareVersions("1.", "1") &&
        !blocking_pack::CompareVersions("01.2", "1.2") && blocking_pack::CompareVersions("0.10", "0.9.9") == 1 && blocking_pack::CompareVersions("4", "4.0") == 0);

  std::printf("%d checks, %d failed\n", update::test::Checks(), update::test::Failures());
  return update::test::Failures() ? 1 : 0;
}
