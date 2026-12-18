// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/keychain_retry.h"

#include <memory>
#include <string>
#include <utility>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"

#if BUILDFLAG(IS_MAC)
#include <array>
#include <vector>

#include "base/feature_list.h"
#include "base/types/expected.h"
#include "chrome/common/chrome_features.h"
#include "chrome/common/chrome_paths_internal.h"
#include "components/os_crypt/async/browser/key_provider.h"
#include "components/os_crypt/async/browser/keychain_key_provider.h"
#endif

namespace crescent::keychain_retry {
namespace {

using Handle = scoped_refptr<os_crypt_async::Encryptor>;
using Sourced = Source<Handle>;

#if BUILDFLAG(IS_MAC)
// "v10" in a directory that is not the default one: the same provider Chromium registers there (chrome/browser/browser_process_impl.cc, UnavailableKeyProvider), so that data sealed
// with the default directory's key is refused here as it is in the browser.
class UnavailableKeyProvider : public os_crypt_async::KeyProvider {
 public:
  explicit UnavailableKeyProvider(std::string tag) : tag_(std::move(tag)) {}
  ~UnavailableKeyProvider() override = default;

  void GetKey(KeyCallback callback) override { std::move(callback).Run(tag_, base::unexpected(KeyError::kTemporarilyUnavailable)); }
  bool UseForEncryption() override { return false; }

 private:
  const std::string tag_;
};

Layout CurrentLayout() {
  return LayoutFor(base::FeatureList::IsEnabled(features::kUseKeychainKeyProvider), base::FeatureList::IsEnabled(features::kKeychainKeyProviderUserDataDirProtection),
                   chrome::IsUsingDefaultDataDirectory().value_or(false));
}

// A new OSCryptAsync with the providers Chromium's own was made with (browser_process_impl.cc, the macOS block of PreMainMessageLoopRun): the same tags, salts and precedences, so
// what it seals the browser's own Encryptor opens at the next launch. Its GetInstance reads the Keychain, and nothing else does.
std::unique_ptr<os_crypt_async::OSCryptAsync> MakeAsker(Layout layout) {
  std::vector<std::pair<os_crypt_async::OSCryptAsync::Precedence, std::unique_ptr<os_crypt_async::KeyProvider>>> providers;
  switch (layout) {
    case Layout::kNone:
      break;
    case Layout::kDefaultDirectory:
      providers.emplace_back(/*precedence=*/10u, std::make_unique<os_crypt_async::KeychainKeyProvider>());
      break;
    case Layout::kOtherDirectory: {
      constexpr auto kCustomUserDataSalt = std::to_array<uint8_t>({'p', 'e', 'p', 'p', 'e', 'r'});
      providers.emplace_back(/*precedence=*/10u, std::make_unique<UnavailableKeyProvider>("v10"));
      providers.emplace_back(/*precedence=*/15u, std::make_unique<os_crypt_async::KeychainKeyProvider>("v11", kCustomUserDataSalt));
      break;
    }
  }
  return std::make_unique<os_crypt_async::OSCryptAsync>(std::move(providers));
}
#endif  // BUILDFLAG(IS_MAC)

class Broker {
 public:
  Broker()
      : source_(Sourced::Hooks{
            .browser = [this](Sourced::Ready ready) { Browser(std::move(ready)); },
            .ask_again = [this](Sourced::Ready ready) { AskAgain(std::move(ready)); },
            .can_seal = [](const Handle& encryptor) { return CanSeal(encryptor.get()); },
            .gained = [this] { usable_.Notify(); },
        }) {}

  void Get(os_crypt_async::OSCryptAsync* browser, Ask ask, EncryptorCallback callback) {
    browser_ = browser;
    // std::function needs a copyable callable: the callback is run by whichever copy gets the answer, once.
    auto once = std::make_shared<EncryptorCallback>(std::move(callback));
    source_.Get(ask, [once](Handle encryptor) {
      if (*once) std::move(*once).Run(std::move(encryptor));
    });
  }

  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return usable_.Add(std::move(callback)); }

 private:
  void Browser(Sourced::Ready ready) {
    if (!browser_) {
      ready(nullptr);
      return;
    }
    browser_->GetInstance(base::BindOnce([](Sourced::Ready ready, Handle encryptor) { ready(std::move(encryptor)); }, std::move(ready)));
  }

  void AskAgain(Sourced::Ready ready) {
#if BUILDFLAG(IS_MAC)
    const Layout layout = CurrentLayout();
    if (layout != Layout::kNone) {
      DCHECK(!asker_);
      asker_ = MakeAsker(layout);
      asker_->GetInstance(base::BindOnce(&Broker::Asked, base::Unretained(this), std::move(ready)));
      return;
    }
#endif
    Browser(std::move(ready));  // nothing to ask: no key provider is registered, or this is not a Mac
  }

  void Asked(Sourced::Ready ready, Handle fresh) {
    // This runs inside the asker's own callback loop: it goes after that has returned.
    if (asker_) base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, std::move(asker_));
    ready(std::move(fresh));
  }

  Sourced source_;
  raw_ptr<os_crypt_async::OSCryptAsync> browser_ = nullptr;
  std::unique_ptr<os_crypt_async::OSCryptAsync> asker_;  // the request under way (one at a time: Source joins the others to it)
  base::RepeatingClosureList usable_;
};

Broker& TheBroker() {
  static base::NoDestructor<Broker> broker;
  return *broker;
}

}  // namespace

void GetEncryptor(os_crypt_async::OSCryptAsync* browser, Ask ask, EncryptorCallback callback) {
  TheBroker().Get(browser, ask, std::move(callback));
}

bool CanSeal(const os_crypt_async::Encryptor* encryptor) {
  return encryptor && encryptor->IsEncryptionAvailable();
}

base::CallbackListSubscription OnUsableEncryptor(base::RepeatingClosure callback) {
  return TheBroker().Subscribe(std::move(callback));
}

}  // namespace crescent::keychain_retry
