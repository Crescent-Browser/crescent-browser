// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/grants_file.h"

#include <algorithm>
#include <vector>

namespace crescent::control {

namespace {

constexpr char kKeyVersion = 1;
constexpr std::string_view kMagic = "CRESGRN1";
constexpr std::string_view kLabel = "crescent.control.grants.v1";
constexpr size_t kNumberBytes = 8;
constexpr size_t kHeaderBytes = 8 + kNumberBytes;  // the magic and the number
constexpr size_t kNonceBytes = 12;
constexpr size_t kTagBytes = 16;
static_assert(kMagic.size() + kNumberBytes == kHeaderBytes);

const uint8_t* Bytes(std::string_view text) { return reinterpret_cast<const uint8_t*>(text.data()); }

void AppendNumber(std::string* out, uint64_t number) {
  for (int shift = 56; shift >= 0; shift -= 8) out->push_back(static_cast<char>((number >> shift) & 0xff));
}
uint64_t ReadNumber(std::string_view bytes) {
  uint64_t number = 0;
  for (const char byte : bytes.substr(0, kNumberBytes)) number = (number << 8) | static_cast<uint8_t>(byte);
  return number;
}

// What the table is bound to: the label, the data folder and the header, each apart from the next.
std::string Bound(std::string_view data_folder, std::string_view header) {
  std::string bound(kLabel);
  bound.push_back('\0');
  bound += data_folder;
  bound.push_back('\0');
  bound += header;
  return bound;
}

}  // namespace

std::string SerializeGrantsKey(const GrantsKey& key) {
  std::string out(1, kKeyVersion);
  out.append(reinterpret_cast<const char*>(key.key.data()), key.key.size());
  AppendNumber(&out, key.generation);
  return out;
}

std::optional<GrantsKey> ParseGrantsKey(std::string_view bytes) {
  if (bytes.size() != 1 + kGrantsKeyBytes + kNumberBytes || bytes[0] != kKeyVersion) return std::nullopt;
  GrantsKey key;
  std::copy_n(Bytes(bytes.substr(1)), kGrantsKeyBytes, key.key.begin());
  key.generation = ReadNumber(bytes.substr(1 + kGrantsKeyBytes));
  return key;
}

std::optional<std::string> SealGrantsFile(const crescent_crypto& crypto, const GrantsKey& key, std::string_view data_folder, std::string_view table) {
  if (table.size() > kMaxGrantsFile - kHeaderBytes - kNonceBytes - kTagBytes) return std::nullopt;
  std::string file(kMagic);
  AppendNumber(&file, key.generation);
  const std::string bound = Bound(data_folder, file);
  std::array<uint8_t, kNonceBytes> nonce{};
  if (crypto.random_bytes(crypto.user, nonce.data(), nonce.size()) != 0) return std::nullopt;
  std::vector<uint8_t> sealed(table.size() + kTagBytes);
  if (crypto.aead_seal(crypto.user, key.key.data(), key.key.size(), nonce.data(), Bytes(bound), bound.size(), Bytes(table), table.size(), sealed.data()) != 0) {
    return std::nullopt;
  }
  file.append(nonce.begin(), nonce.end());
  file.append(sealed.begin(), sealed.end());
  return file;
}

OpenedGrantsFile OpenGrantsFile(const crescent_crypto& crypto, const GrantsKey& key, std::string_view data_folder, std::string_view bytes) {
  OpenedGrantsFile opened;
  if (bytes.size() < kHeaderBytes + kNonceBytes + kTagBytes || bytes.size() > kMaxGrantsFile || !bytes.starts_with(kMagic)) return opened;
  const std::string bound = Bound(data_folder, bytes.substr(0, kHeaderBytes));
  const std::string_view nonce = bytes.substr(kHeaderBytes, kNonceBytes);
  const std::string_view sealed = bytes.substr(kHeaderBytes + kNonceBytes);
  std::vector<uint8_t> table(sealed.size() - kTagBytes + 1);  // one spare byte, so that an empty table has somewhere to go
  if (crypto.aead_open(crypto.user, key.key.data(), key.key.size(), Bytes(nonce), Bytes(bound), bound.size(), Bytes(sealed), sealed.size(), table.data()) != 0) {
    return opened;
  }
  opened.generation = ReadNumber(bytes.substr(kMagic.size()));
  // A number above the system's is a write whose second half never happened; below it, an older file.
  if (opened.generation < key.generation) {
    opened.state = OpenedGrantsFile::State::kOld;
    return opened;
  }
  table.pop_back();
  opened.table.assign(table.begin(), table.end());
  opened.state = OpenedGrantsFile::State::kRead;
  return opened;
}

GrantsKeeper ChooseGrantsKeeper(bool mock_keychain, std::string_view bundle_id) {
  if (!mock_keychain) return GrantsKeeper::kKeychain;
  return bundle_id == "com.crescentbrowser.macos" ? GrantsKeeper::kNone : GrantsKeeper::kMock;
}

}  // namespace crescent::control
