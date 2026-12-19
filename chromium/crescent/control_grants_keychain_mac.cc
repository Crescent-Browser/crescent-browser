// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_grants_keychain.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include <optional>
#include <string_view>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/string_view_util.h"
#include "base/strings/sys_string_conversions.h"
#include "native/core/control/grants_file.h"

namespace crescent {

namespace {

using Found = GrantsKeyStore::Found;
using Dictionary = base::apple::ScopedCFTypeRef<CFMutableDictionaryRef>;

// The item of one data folder.
Dictionary Item(const std::string& data_folder) {
  Dictionary item(CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
  const base::apple::ScopedCFTypeRef<CFStringRef> account = base::SysUTF8ToCFStringRef(data_folder);
  CFDictionarySetValue(item.get(), kSecClass, kSecClassGenericPassword);
  CFDictionarySetValue(item.get(), kSecAttrService, CFSTR("Crescent Control Grants"));
  CFDictionarySetValue(item.get(), kSecAttrAccount, account.get());
  return item;
}

// macOS asks the person before it hands an item that another program made to the browser; that answer, or the refusal, comes back from this call.
Found ReadItem(const std::string& data_folder) {
  Dictionary query = Item(data_folder);
  CFDictionarySetValue(query.get(), kSecReturnData, kCFBooleanTrue);
  CFDictionarySetValue(query.get(), kSecMatchLimit, kSecMatchLimitOne);
  base::apple::ScopedCFTypeRef<CFTypeRef> result;
  const OSStatus status = SecItemCopyMatching(query.get(), result.InitializeInto());
  Found found;
  if (status == errSecItemNotFound) {
    found.state = Found::State::kAbsent;
    return found;
  }
  if (status != errSecSuccess) {
    LOG(WARNING) << "Crescent control: the Keychain did not give the grants key, status " << status;
    return found;
  }
  found.state = Found::State::kAbsent;  // until it reads as a key: one that does not is replaced
  CFDataRef data = base::apple::CFCast<CFDataRef>(result.get());
  if (!data) return found;
  // SAFETY: a CFData says how many bytes it holds.
  const base::span<const uint8_t> bytes = UNSAFE_BUFFERS(base::span<const uint8_t>(CFDataGetBytePtr(data), static_cast<size_t>(CFDataGetLength(data))));
  const std::optional<control::GrantsKey> key = control::ParseGrantsKey(base::as_string_view(bytes));
  if (!key) return found;
  found.state = Found::State::kFound;
  found.key = *key;
  return found;
}

// Always a new item, made by the browser: the key is never written into an item that another program may have put there, and may read.
bool WriteItem(const std::string& data_folder, const control::GrantsKey& key) {
  const std::string value = control::SerializeGrantsKey(key);
  const base::span<const uint8_t> bytes = base::as_byte_span(value);
  const base::apple::ScopedCFTypeRef<CFDataRef> data(CFDataCreate(kCFAllocatorDefault, bytes.data(), static_cast<CFIndex>(bytes.size())));
  Dictionary item = Item(data_folder);
  const OSStatus removed = SecItemDelete(item.get());
  if (removed != errSecSuccess && removed != errSecItemNotFound) return false;
  CFDictionarySetValue(item.get(), kSecAttrLabel, CFSTR("Crescent Control Grants"));
  CFDictionarySetValue(item.get(), kSecValueData, data.get());
  return SecItemAdd(item.get(), nullptr) == errSecSuccess;
}

}  // namespace

GrantsKeyStore KeychainGrantsKeys(const std::string& data_folder, const std::string& bundle_id) {
  GrantsKeyStore store;
  switch (control::ChooseGrantsKeeper(base::CommandLine::ForCurrentProcess()->HasSwitch("use-mock-keychain"), bundle_id)) {
    case control::GrantsKeeper::kKeychain:
      store.read = base::BindRepeating(&ReadItem, data_folder);
      store.write = base::BindRepeating(&WriteItem, data_folder);
      break;
    case control::GrantsKeeper::kMock:
      store.read = base::BindRepeating([] {
        Found found;
        found.state = Found::State::kFound;
        found.key.key.fill('m');
        return found;
      });
      store.write = base::BindRepeating([](const control::GrantsKey&) { return true; });
      break;
    case control::GrantsKeeper::kNone:
      store.read = base::BindRepeating([] { return Found(); });
      store.write = base::BindRepeating([](const control::GrantsKey&) { return false; });
      break;
  }
  return store;
}

}  // namespace crescent
