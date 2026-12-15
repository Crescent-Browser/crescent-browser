// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/source_safe_storage.h"

#include <Security/Security.h>

#include "base/strings/string_view_util.h"
#include "crypto/apple/keychain_v2.h"
#include "third_party/boringssl/src/include/openssl/mem.h"

namespace crescent::internal {

KeychainPassword ReadSafeStoragePassword(const std::string& account) {
  // This lookup is what shows macOS's "wants to use your confidential
  // information stored in ..." prompt for another app's item.
  auto password = crypto::apple::KeychainV2::GetInstance().FindGenericPassword(
      account + " Safe Storage", account);
  KeychainPassword result;
  if (!password.has_value()) {
    result.missing = password.error() == errSecItemNotFound;
    return result;
  }
  result.password.assign(base::as_string_view(base::span(*password)));
  OPENSSL_cleanse(password->data(), password->size());
  return result;
}

}  // namespace crescent::internal
