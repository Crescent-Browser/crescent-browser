// Copyright 2026 Crescent Authors. MIT License.
// For the smokes only: the two answers a macOS Keychain gives, as Chromium's own Encryptor holds them.
//
//   RefusedEncryptor(tag): the Keychain would not give the key (the prompt was closed or answered Deny, the login Keychain was locked). Chromium's OSCryptAsync keeps the provider in the
//     key ring with no key (KeyError::kTemporarilyUnavailable): IsDecryptionAvailable() is true, since the ring is not empty, IsEncryptionAvailable() is false, EncryptString() gives
//     nothing and DecryptData() of anything sealed with that tag fails. That is not the same as os_crypt_async::GetTestEncryptorWithoutKeysForTesting(), whose ring is empty: this one is
//     what a refused Keychain really leaves, and is built the way Chromium builds it, by an OSCryptAsync asked for an instance.
//   AllowedEncryptor(tag): the Keychain gave the key. The key is made from the tag alone, so two Encryptors with the same tag hold the same key, as two asks of one Keychain do, and
//     what one sealed the other opens. Two tags are two Keychains.
#ifndef CRESCENT_KEYCHAIN_TEST_ENCRYPTORS_H_
#define CRESCENT_KEYCHAIN_TEST_ENCRYPTORS_H_

#include <string>

#include "base/memory/scoped_refptr.h"
#include "components/os_crypt/async/common/encryptor.h"

namespace crescent::keychain_testing {

scoped_refptr<const os_crypt_async::Encryptor> RefusedEncryptor(const std::string& tag = "k1");
scoped_refptr<const os_crypt_async::Encryptor> AllowedEncryptor(const std::string& tag = "k1");

}  // namespace crescent::keychain_testing

#endif  // CRESCENT_KEYCHAIN_TEST_ENCRYPTORS_H_
