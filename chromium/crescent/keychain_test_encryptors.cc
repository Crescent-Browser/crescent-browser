// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/keychain_test_encryptors.h"

#include <memory>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/types/expected.h"
#include "components/os_crypt/async/browser/key_provider.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/browser/test_key_provider.h"

namespace crescent::keychain_testing {
namespace {

// A provider whose Keychain would not give the key now, as KeychainKeyProvider answers when the password cannot be read.
class RefusingKeyProvider : public os_crypt_async::KeyProvider {
 public:
  explicit RefusingKeyProvider(std::string tag);
  ~RefusingKeyProvider() override;

  void GetKey(KeyCallback callback) override;
  bool UseForEncryption() override;

 private:
  const std::string tag_;
};

RefusingKeyProvider::RefusingKeyProvider(std::string tag) : tag_(std::move(tag)) {}
RefusingKeyProvider::~RefusingKeyProvider() = default;

void RefusingKeyProvider::GetKey(KeyCallback callback) {
  std::move(callback).Run(tag_, base::unexpected(KeyError::kTemporarilyUnavailable));
}

bool RefusingKeyProvider::UseForEncryption() {
  return true;
}

// What OSCryptAsync::GetInstance gives for one provider, as the browser asks it. These providers answer at once, so the answer is in when the call returns.
scoped_refptr<const os_crypt_async::Encryptor> EncryptorFor(std::unique_ptr<os_crypt_async::KeyProvider> provider) {
  std::vector<std::pair<os_crypt_async::OSCryptAsync::Precedence, std::unique_ptr<os_crypt_async::KeyProvider>>> providers;
  providers.emplace_back(10, std::move(provider));
  os_crypt_async::OSCryptAsync browser(std::move(providers));
  scoped_refptr<const os_crypt_async::Encryptor> answer;
  browser.GetInstance(base::BindOnce(
      [](scoped_refptr<const os_crypt_async::Encryptor>* out, scoped_refptr<os_crypt_async::Encryptor> got) { *out = std::move(got); }, base::Unretained(&answer)));
  CHECK(answer);
  return answer;
}

}  // namespace

scoped_refptr<const os_crypt_async::Encryptor> RefusedEncryptor(const std::string& tag) {
  return EncryptorFor(std::make_unique<RefusingKeyProvider>(tag));
}

scoped_refptr<const os_crypt_async::Encryptor> AllowedEncryptor(const std::string& tag) {
  return EncryptorFor(std::make_unique<os_crypt_async::TestKeyProvider>(tag, /*use_for_encryption=*/true));
}

}  // namespace crescent::keychain_testing
