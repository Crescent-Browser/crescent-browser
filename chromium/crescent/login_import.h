// Copyright 2026 Crescent Authors. MIT License.
// Saved passwords from a Chromium-family browser's "Login Data" databases
// (owner decision 2026-11-16: passwords come across when the person asks).
//
// Two halves, kept apart on purpose:
// - ReadLoginDatabases runs in the sandboxed import parser. Each database
//   arrives as bytes and is opened in memory, read-only. Passwords stay
//   encrypted there: the sandbox never has the key.
// - DecryptLogins runs in the browser, which holds the source's Safe Storage
//   key (source_safe_storage.h). It parses nothing.
// The browser then stores the results in the imported Profile's password
// store. Cookies, history and payment data are never read.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "base/containers/span.h"

namespace crescent {

class SourceSafeStorage;

inline constexpr size_t kMaxLoginDatabaseBytes = 64u * 1024 * 1024;
inline constexpr size_t kMaxImportedLogins = 100000;
inline constexpr size_t kMaxLoginFieldBytes = 64 * 1024;
inline constexpr size_t kMaxEncryptedPasswordBytes = 4 * 1024;

struct ImportedLogin {
  ImportedLogin();
  ImportedLogin(const ImportedLogin&);
  ImportedLogin& operator=(const ImportedLogin&);
  ImportedLogin(ImportedLogin&&);
  ImportedLogin& operator=(ImportedLogin&&);
  ~ImportedLogin();

  std::string signon_realm;
  std::string url;
  std::string action;
  std::string username_element;
  std::string username_value;
  std::string password_element;
  // "v10"/"v11" and the ciphertext; empty for a site the person chose never
  // to save.
  std::string encrypted_password;
  int scheme = 0;  // Chromium's PasswordForm::Scheme: 0 HTML, 1 Basic, 2 Digest.
  bool blocked_by_user = false;
  // Microseconds since 1601-01-01 UTC, as Chromium stores them; 0 if unknown.
  int64_t date_created = 0;
  int64_t date_last_used = 0;
  int64_t date_password_modified = 0;
  int times_used = 0;
};

// Whether `login` is one Crescent imports, made into the form Chromium's
// password store requires: a never-save site has no username or password
// (the store CHECKs that). Left out: another app's sign-in (Android), forms
// Chromium can't fill, and over-long fields. The sandboxed reader applies it,
// and the browser again to what the sandbox sends.
bool KeepImportedLogin(ImportedLogin& login);

// The saved passwords and never-save sites in `databases` (each a "Login Data"
// file), at most kMaxImportedLogins. A login in more than one database (Chrome
// keeps Google Account passwords apart) comes once, the most recently changed.
// Federated sign-ins and what KeepImportedLogin leaves out are left out. An
// unreadable database contributes nothing.
std::vector<ImportedLogin> ReadLoginDatabases(const std::vector<base::span<const uint8_t>>& databases);

struct DecryptedLogin {
  DecryptedLogin();
  DecryptedLogin(DecryptedLogin&&);
  DecryptedLogin& operator=(DecryptedLogin&&);
  ~DecryptedLogin();

  ImportedLogin login;   // encrypted_password cleared.
  std::u16string password;  // Empty for a never-save site; wiped when destroyed.
};

struct DecryptedLogins {
  DecryptedLogins();
  DecryptedLogins(DecryptedLogins&&);
  DecryptedLogins& operator=(DecryptedLogins&&);
  ~DecryptedLogins();

  std::vector<DecryptedLogin> logins;
  size_t unreadable = 0;  // Passwords that could not be decrypted (left out).
  // The Keychain gave no key: no password was decrypted, and `logins` holds
  // only never-save sites, which need none.
  bool locked = false;
};

// Decrypts each login's password with the source's key. Blocking: the first
// use may show macOS's Keychain prompt.
DecryptedLogins DecryptLogins(std::vector<ImportedLogin> logins, SourceSafeStorage& key);

}  // namespace crescent
