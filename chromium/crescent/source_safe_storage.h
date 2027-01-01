// Copyright 2026 Crescent Authors. MIT License.
// Reading the encrypted copies that Chromium-based browsers now keep of a
// Profile's bookmarks ("EncryptedBookmarks2") and session files
// ("Sessions_Encrypted").
//
// Chromium is moving those files to encrypted storage. At the last stage of
// that rollout it writes only the encrypted copies and deletes the plain
// ones, so without this a browser at that stage imports nothing. The key is
// the one the browser already uses for its cookies and passwords: on macOS a
// password in the login Keychain named "<Browser> Safe Storage", stretched
// with PBKDF2-SHA1 into an AES-128-CBC key. Reading that password shows
// macOS's own prompt, as other browsers' importers do.
//
// Crescent asks only when a Profile has no current plain copy, or when the
// person chooses to import saved passwords (login_import.h), which are
// encrypted with the same key. The derived keys live in this object for as
// long as an import sheet or the welcome page holds it, and are wiped when it
// is destroyed. The source's cookies are never read.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include "base/containers/span.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"

namespace crescent {

// Shared by the steps of one import (reading the Profile files, then the saved
// passwords) so macOS asks at most once; used from worker threads.
class SourceSafeStorage : public base::RefCountedThreadSafe<SourceSafeStorage> {
 public:
  // `account` is the Keychain account, e.g. "Chrome" for "Chrome Safe
  // Storage"; empty for a browser that has none (nothing can be decrypted).
  explicit SourceSafeStorage(std::string_view account);
  SourceSafeStorage(const SourceSafeStorage&) = delete;
  SourceSafeStorage& operator=(const SourceSafeStorage&) = delete;

  const std::string& account() const { return account_; }

  // Whether a source's key can be had on this computer at all: only from the
  // macOS Keychain (and from Chromium's --use-mock-keychain, for test
  // Profiles). A PC seals it to the browser that made it, and Crescent leaves
  // what it encrypts alone: encrypted files and saved passwords aren't opened,
  // with that switch or without.
  static bool CanRead();
  // Windows only, for a smoke that reads the files it made up as a mock
  // keychain "encrypted" them: lets the switch count there too.
  static void AllowMockKeychainForTesting();

  // Decrypts one "v10" or "v11" value. The Keychain is read on first use
  // only.
  std::optional<std::string> Decrypt(base::span<const uint8_t> value);

  enum class State {
    kNotAsked,
    kUnlocked,
    kDenied,   // The person chose Deny, or the Keychain gave no answer.
    kMissing,  // The Keychain has no "<account> Safe Storage" item.
  };
  State state() const;
  // Whether the Keychain was asked and gave no key (denied or missing).
  bool locked() const;

 private:
  friend class base::RefCountedThreadSafe<SourceSafeStorage>;
  ~SourceSafeStorage();
  bool Unlock() EXCLUSIVE_LOCKS_REQUIRED(lock_);
  const std::string account_;
  mutable base::Lock lock_;
  State state_ GUARDED_BY(lock_) = State::kNotAsked;
  // "v10": the default data folder. "v11": a custom --user-data-dir, which
  // newer Chromium (160 here) keys separately.
  std::array<uint8_t, 16> v10_ GUARDED_BY(lock_){};
  std::array<uint8_t, 16> v11_ GUARDED_BY(lock_){};
};

namespace internal {
struct KeychainPassword {
  std::string password;  // Empty when there is none or the person chose Deny.
  bool missing = false;  // No such item.
};
// The "<account> Safe Storage" password from the login Keychain. macOS only.
KeychainPassword ReadSafeStoragePassword(const std::string& account);
}  // namespace internal

struct DecryptedSession {
  std::string plain;
  // The file ended in a partial command (a running browser's last write) or
  // a command that couldn't be decrypted: everything before it is in `plain`.
  bool truncated = false;
};
// An encrypted session file (SNSS version 5) rewritten in the plain form
// (version 3) that DecodeChromiumSession reads; nullopt when `bytes` is not
// one or its first command can't be decrypted.
std::optional<DecryptedSession> DecryptChromiumSession(std::string_view bytes,
                                                       SourceSafeStorage& storage);

}  // namespace crescent
