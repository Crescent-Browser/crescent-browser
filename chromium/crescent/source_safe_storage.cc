// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/source_safe_storage.h"

#include "base/strings/string_view_util.h"
#include "base/command_line.h"
#include "base/synchronization/lock.h"
#include "base/numerics/byte_conversions.h"
#include "build/build_config.h"
#include "crypto/aes_cbc.h"
#include "third_party/boringssl/src/include/openssl/evp.h"
#include "third_party/boringssl/src/include/openssl/mem.h"

namespace crescent {
namespace {

// Chromium's macOS Keychain key (os_crypt_async's KeychainKeyProvider): the
// default data folder uses "v10" and the salt "saltysalt"; a custom
// --user-data-dir uses "v11" and "pepper".
constexpr std::array<uint8_t, 9> kV10Salt = {'s', 'a', 'l', 't', 'y', 's', 'a', 'l', 't'};
constexpr std::array<uint8_t, 6> kV11Salt = {'p', 'e', 'p', 'p', 'e', 'r'};
constexpr unsigned kIterations = 1003;
constexpr std::array<uint8_t, 16> kIv = {' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ',
                                         ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
// With --use-mock-keychain, Chromium answers every Keychain lookup with this
// password (crypto/apple/fake_keychain_v2.mm), so test Profiles made that way
// can be read without the real Keychain.
constexpr char kMockKeychainSwitch[] = "use-mock-keychain";
constexpr char kMockPassword[] = "mock_password";

#if BUILDFLAG(IS_WIN)
// Set by a smoke only (AllowMockKeychainForTesting).
bool g_mock_allowed_on_windows = false;
#endif

bool MockKeychain() {
#if BUILDFLAG(IS_WIN)
  if (!g_mock_allowed_on_windows) return false;
#endif
  return base::CommandLine::ForCurrentProcess()->HasSwitch(kMockKeychainSwitch);
}

internal::KeychainPassword ReadPassword(const std::string& account) {
  if (MockKeychain()) return {.password = kMockPassword};
#if BUILDFLAG(IS_MAC)
  return internal::ReadSafeStoragePassword(account);
#else
  return {.missing = true};
#endif
}

bool Derive(const std::string& password, base::span<const uint8_t> salt,
            std::array<uint8_t, 16>& key) {
  return PKCS5_PBKDF2_HMAC_SHA1(password.data(), password.size(), salt.data(), salt.size(),
                                kIterations, key.size(), key.data()) == 1;
}

}  // namespace

bool SourceSafeStorage::CanRead() {
#if BUILDFLAG(IS_MAC)
  return true;
#else
  return MockKeychain();
#endif
}

void SourceSafeStorage::AllowMockKeychainForTesting() {
#if BUILDFLAG(IS_WIN)
  g_mock_allowed_on_windows = true;
#endif
}

SourceSafeStorage::SourceSafeStorage(std::string_view account) : account_(account) {}

SourceSafeStorage::~SourceSafeStorage() {
  OPENSSL_cleanse(v10_.data(), v10_.size());
  OPENSSL_cleanse(v11_.data(), v11_.size());
}

bool SourceSafeStorage::Unlock() {
  if (state_ != State::kNotAsked) return state_ == State::kUnlocked;
  if (account_.empty()) {
    state_ = State::kMissing;
    return false;
  }
  auto read = ReadPassword(account_);
  state_ = read.missing ? State::kMissing : State::kDenied;
  if (!read.password.empty() && Derive(read.password, kV10Salt, v10_) &&
      Derive(read.password, kV11Salt, v11_))
    state_ = State::kUnlocked;
  OPENSSL_cleanse(read.password.data(), read.password.size());
  return state_ == State::kUnlocked;
}

SourceSafeStorage::State SourceSafeStorage::state() const {
  base::AutoLock hold(lock_);
  return state_;
}

bool SourceSafeStorage::locked() const {
  const auto now = state();
  return now == State::kDenied || now == State::kMissing;
}

std::optional<std::string> SourceSafeStorage::Decrypt(base::span<const uint8_t> value) {
  if (value.size() < 3) return std::nullopt;
  const auto tag = base::as_string_view(value.first(3u));
  if (tag != "v10" && tag != "v11") return std::nullopt;
  base::AutoLock hold(lock_);
  if (!Unlock()) return std::nullopt;
  auto plain = crypto::aes_cbc::Decrypt(tag == "v10" ? v10_ : v11_, kIv, value.subspan(3u));
  if (!plain) return std::nullopt;
  std::string result(base::as_string_view(base::span(*plain)));
  OPENSSL_cleanse(plain->data(), plain->size());
  return result;
}

std::optional<DecryptedSession> DecryptChromiumSession(std::string_view bytes,
                                                       SourceSafeStorage& storage) {
  constexpr std::string_view kEncryptedHeader("SNSS\x05\0\0\0", 8);
  if (!bytes.starts_with(kEncryptedHeader)) return std::nullopt;
  DecryptedSession out;
  out.plain.assign("SNSS\x03\0\0\0", 8);
  auto rest = base::as_byte_span(bytes).subspan(kEncryptedHeader.size());
  bool first = true;
  // Each command: a 32-bit length, then the encrypted id byte and contents.
  // The plain form is a 16-bit length, then the same id byte and contents.
  while (!rest.empty()) {
    if (rest.size() < 4) {
      out.truncated = true;
      break;
    }
    const uint32_t size = base::U32FromLittleEndian(rest.first<4u>());
    rest = rest.subspan(4u);
    if (size > rest.size()) {
      out.truncated = true;
      break;
    }
    auto command = storage.Decrypt(rest.first(size));
    rest = rest.subspan(size);
    if (!command || command->empty() || command->size() > UINT16_MAX) {
      if (first) return std::nullopt;
      out.truncated = true;
      break;
    }
    first = false;
    const auto length = base::U16ToLittleEndian(static_cast<uint16_t>(command->size()));
    out.plain.append(base::as_string_view(base::span(length)));
    out.plain.append(*command);
    OPENSSL_cleanse(command->data(), command->size());
  }
  return out;
}

}  // namespace crescent
