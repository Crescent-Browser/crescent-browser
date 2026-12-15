// Copyright 2026 Crescent Authors. MIT License.
// The browser half of login_import.h: decryption. The database reader is in
// login_database.cc, which only the sandboxed parser links.
#include "crescent/login_import.h"

#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/source_safe_storage.h"
#include "third_party/boringssl/src/include/openssl/mem.h"

namespace crescent {

ImportedLogin::ImportedLogin() = default;
ImportedLogin::ImportedLogin(const ImportedLogin&) = default;
ImportedLogin& ImportedLogin::operator=(const ImportedLogin&) = default;
ImportedLogin::ImportedLogin(ImportedLogin&&) = default;
ImportedLogin& ImportedLogin::operator=(ImportedLogin&&) = default;
ImportedLogin::~ImportedLogin() = default;
DecryptedLogin::DecryptedLogin() = default;
DecryptedLogin::DecryptedLogin(DecryptedLogin&&) = default;
DecryptedLogin& DecryptedLogin::operator=(DecryptedLogin&&) = default;
DecryptedLogin::~DecryptedLogin() {
  OPENSSL_cleanse(password.data(), password.size() * sizeof(char16_t));
}
DecryptedLogins::DecryptedLogins() = default;
DecryptedLogins::DecryptedLogins(DecryptedLogins&&) = default;
DecryptedLogins& DecryptedLogins::operator=(DecryptedLogins&&) = default;
DecryptedLogins::~DecryptedLogins() = default;

bool KeepImportedLogin(ImportedLogin& login) {
  // Chromium's PasswordForm::Scheme values a browser can fill: HTML, Basic,
  // Digest. Android sign-ins are HTML too, so they are told by their realm.
  constexpr int kSchemeHtml = 0, kSchemeDigest = 2;
  if (login.signon_realm.empty() || login.scheme < kSchemeHtml || login.scheme > kSchemeDigest ||
      base::StartsWith(login.signon_realm, "android://", base::CompareCase::INSENSITIVE_ASCII))
    return false;
  for (const auto* field : {&login.signon_realm, &login.url, &login.action, &login.username_element,
                            &login.username_value, &login.password_element}) {
    if (field->size() > kMaxLoginFieldBytes) return false;
  }
  if (login.blocked_by_user) {
    login.username_value.clear();
    login.encrypted_password.clear();
    return true;
  }
  return !login.encrypted_password.empty() && login.encrypted_password.size() <= kMaxEncryptedPasswordBytes;
}

DecryptedLogins DecryptLogins(std::vector<ImportedLogin> logins, SourceSafeStorage& key) {
  DecryptedLogins out;
  for (auto& login : logins) {
    DecryptedLogin decrypted;
    if (!login.blocked_by_user) {
      if (out.locked) continue;
      // Chromium encrypts a password's UTF-8 form.
      auto plain = key.Decrypt(base::as_byte_span(login.encrypted_password));
      if (!plain || plain->empty() || !base::IsStringUTF8(*plain)) {
        if (plain) OPENSSL_cleanse(plain->data(), plain->size());
        if (key.locked()) {
          // Without the key none can be read: say that, not a count.
          out.locked = true;
          out.unreadable = 0;
          continue;
        }
        ++out.unreadable;
        continue;
      }
      decrypted.password = base::UTF8ToUTF16(*plain);
      OPENSSL_cleanse(plain->data(), plain->size());
    }
    login.encrypted_password.clear();
    decrypted.login = std::move(login);
    out.logins.push_back(std::move(decrypted));
  }
  return out;
}

}  // namespace crescent
