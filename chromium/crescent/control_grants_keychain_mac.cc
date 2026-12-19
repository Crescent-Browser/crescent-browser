// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_grants_keychain.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <pwd.h>
#include <unistd.h>

#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/numerics/safe_conversions.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/sys_string_conversions.h"

// The file keychain, its items' access lists and their partition lists have only the deprecated calls (as Chromium's crypto/apple_keychain*.mm use them).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace crescent {

namespace {

constexpr std::string_view kService = "Crescent Control Grants";

// A length as these calls take it: what is named and kept here is small.
UInt32 Length(std::string_view text) { return base::checked_cast<UInt32>(text.size()); }

// SAFETY: a CFData says how many bytes it holds.
base::span<const uint8_t> BytesOf(CFDataRef data) {
  return UNSAFE_BUFFERS(base::span<const uint8_t>(CFDataGetBytePtr(data), static_cast<size_t>(CFDataGetLength(data))));
}

// The strings of an array; anything else in it is left out.
std::vector<std::string> Strings(CFArrayRef array) {
  std::vector<std::string> strings;
  if (!array) return strings;
  for (CFIndex i = 0; i < CFArrayGetCount(array); ++i) {
    if (CFStringRef text = base::apple::CFCast<CFStringRef>(CFArrayGetValueAtIndex(array, i))) strings.push_back(base::SysCFStringRefToUTF8(text));
  }
  return strings;
}

// An access list names a program by its path, with the closing NUL.
std::optional<std::string> ProgramOf(SecTrustedApplicationRef application) {
  base::apple::ScopedCFTypeRef<CFDataRef> data;
  if (SecTrustedApplicationCopyData(application, data.InitializeInto()) != errSecSuccess || !data) return std::nullopt;
  const base::span<const uint8_t> bytes = BytesOf(data.get());
  std::string path(bytes.begin(), bytes.end());
  if (path.ends_with('\0')) path.pop_back();
  return path;
}

// The partition list, as securityd keeps it: a property list in hex, {"Partitions": [...]}.
std::optional<std::vector<std::string>> PartitionsOf(CFStringRef description) {
  if (!description) return std::nullopt;
  std::string bytes;
  if (!base::HexStringToString(base::SysCFStringRefToUTF8(description), &bytes)) return std::nullopt;
  const base::apple::ScopedCFTypeRef<CFDataRef> data(
      CFDataCreate(kCFAllocatorDefault, base::as_byte_span(bytes).data(), static_cast<CFIndex>(bytes.size())));
  const base::apple::ScopedCFTypeRef<CFPropertyListRef> list(
      CFPropertyListCreateWithData(kCFAllocatorDefault, data.get(), kCFPropertyListImmutable, nullptr, nullptr));
  CFDictionaryRef dictionary = list ? base::apple::CFCast<CFDictionaryRef>(list.get()) : nullptr;
  if (!dictionary) return std::nullopt;
  CFArrayRef partitions = base::apple::CFCast<CFArrayRef>(CFDictionaryGetValue(dictionary, CFSTR("Partitions")));
  if (!partitions) return std::nullopt;
  std::vector<std::string> strings = Strings(partitions);
  if (strings.size() != static_cast<size_t>(CFArrayGetCount(partitions))) return std::nullopt;
  return strings;
}

// Who may use an item, from its access list. Nothing when the list does not read whole.
std::optional<control::ItemAccess> AccessOf(SecKeychainItemRef item) {
  base::apple::ScopedCFTypeRef<SecAccessRef> access;
  if (SecKeychainItemCopyAccess(item, access.InitializeInto()) != errSecSuccess || !access) return std::nullopt;
  base::apple::ScopedCFTypeRef<CFArrayRef> lists;
  if (SecAccessCopyACLList(access.get(), lists.InitializeInto()) != errSecSuccess || !lists) return std::nullopt;
  control::ItemAccess said;
  int partition_entries = 0;
  for (CFIndex i = 0; i < CFArrayGetCount(lists.get()); ++i) {
    const SecACLRef entry = reinterpret_cast<SecACLRef>(const_cast<void*>(CFArrayGetValueAtIndex(lists.get(), i)));
    const base::apple::ScopedCFTypeRef<CFArrayRef> authorizations(SecACLCopyAuthorizations(entry));
    base::apple::ScopedCFTypeRef<CFArrayRef> applications;
    base::apple::ScopedCFTypeRef<CFStringRef> description;
    SecKeychainPromptSelector selector = 0;
    if (!authorizations || SecACLCopyContents(entry, applications.InitializeInto(), description.InitializeInto(), &selector) != errSecSuccess) {
      return std::nullopt;
    }
    control::AccessEntry one;
    one.authorizations = Strings(authorizations.get());
    bool partition_entry = false;
    for (const std::string& authorization : one.authorizations) {
      partition_entry = partition_entry || authorization == base::SysCFStringRefToUTF8(kSecACLAuthorizationPartitionID);
    }
    if (partition_entry) {
      // One list, or none that can be trusted.
      said.partitions = ++partition_entries == 1 ? PartitionsOf(description.get()) : std::nullopt;
      continue;
    }
    if (applications) {
      one.programs.emplace();
      for (CFIndex j = 0; j < CFArrayGetCount(applications.get()); ++j) {
        const std::optional<std::string> program =
            ProgramOf(reinterpret_cast<SecTrustedApplicationRef>(const_cast<void*>(CFArrayGetValueAtIndex(applications.get(), j))));
        if (!program) return std::nullopt;
        one.programs->push_back(*program);
      }
    }
    said.entries.push_back(std::move(one));
  }
  return said;
}

class KeychainItem : public control::GrantsItem {
 public:
  KeychainItem(const std::string& keychain_path, std::string account) : account_(std::move(account)) {
    // Opens nothing yet: a keychain that is not there fails each call that follows.
    if (SecKeychainOpen(keychain_path.c_str(), keychain_.InitializeInto()) != errSecSuccess) keychain_.reset();
  }

  Look LookAt() override {
    Look look;
    base::apple::ScopedCFTypeRef<SecKeychainItemRef> item;
    const OSStatus status = Find(item);
    if (status == errSecItemNotFound) {
      look.seen = Seen::kNothing;
      return look;
    }
    if (status != errSecSuccess) return look;
    std::optional<control::ItemAccess> access = AccessOf(item.get());
    if (!access) return look;
    look.seen = Seen::kItem;
    look.access = std::move(*access);
    return look;
  }

  std::optional<std::string> Value() override {
    base::apple::ScopedCFTypeRef<SecKeychainItemRef> item;
    if (Find(item) != errSecSuccess) return std::nullopt;
    UInt32 length = 0;
    void* data = nullptr;
    const OSStatus status = SecKeychainItemCopyContent(item.get(), nullptr, nullptr, &length, &data);
    if (status != errSecSuccess || !data) {
      LOG(WARNING) << "Crescent control: the Keychain did not give the grants key, status " << status;
      return std::nullopt;
    }
    // SAFETY: the call says how many bytes it gave.
    const base::span<const uint8_t> bytes = UNSAFE_BUFFERS(base::span<const uint8_t>(static_cast<const uint8_t*>(data), length));
    std::string value(bytes.begin(), bytes.end());
    SecKeychainItemFreeContent(nullptr, data);
    return value;
  }

  bool Add(std::string_view value) override {
    if (!keychain_) return false;
    return SecKeychainAddGenericPassword(keychain_.get(), Length(kService), kService.data(), Length(account_), account_.data(), Length(value), value.data(),
                                         nullptr) == errSecSuccess;
  }

  bool Change(std::string_view value) override {
    base::apple::ScopedCFTypeRef<SecKeychainItemRef> item;
    return Find(item) == errSecSuccess && SecKeychainItemModifyAttributesAndData(item.get(), nullptr, Length(value), value.data()) == errSecSuccess;
  }

  bool Delete() override {
    base::apple::ScopedCFTypeRef<SecKeychainItemRef> item;
    return Find(item) == errSecSuccess && SecKeychainItemDelete(item.get()) == errSecSuccess;
  }

 private:
  // The item of this account, without its value, so that the system asks nothing.
  OSStatus Find(base::apple::ScopedCFTypeRef<SecKeychainItemRef>& item) {
    if (!keychain_) return errSecNoSuchKeychain;
    return SecKeychainFindGenericPassword(keychain_.get(), Length(kService), kService.data(), Length(account_), account_.data(), nullptr, nullptr,
                                          item.InitializeInto());
  }

  const std::string account_;
  base::apple::ScopedCFTypeRef<SecKeychainRef> keychain_;
};

// Never from HOME: the program that starts the browser chooses it.
std::string LoginKeychainPath() {
  passwd entry = {};
  passwd* found = nullptr;
  std::vector<char> buffer(size_t{16} << 10);
  if (getpwuid_r(getuid(), &entry, buffer.data(), buffer.size(), &found) != 0 || !found || !found->pw_dir) return std::string();
  return std::string(found->pw_dir) + "/Library/Keychains/login.keychain-db";
}

}  // namespace

std::unique_ptr<control::GrantsItem> KeychainGrantsItem(const std::string& keychain_path, const std::string& account) {
  return std::make_unique<KeychainItem>(keychain_path, account);
}

control::ItemOwner OwnKeychainIdentity() {
  control::ItemOwner owner;
  base::apple::ScopedCFTypeRef<SecTrustedApplicationRef> self;
  if (SecTrustedApplicationCreateFromPath(nullptr, self.InitializeInto()) == errSecSuccess && self) {
    owner.program = ProgramOf(self.get()).value_or(std::string());
  }
  base::apple::ScopedCFTypeRef<SecCodeRef> code;
  base::apple::ScopedCFTypeRef<CFDictionaryRef> signing;
  if (SecCodeCopySelf(kSecCSDefaultFlags, code.InitializeInto()) != errSecSuccess || !code ||
      SecCodeCopySigningInformation(code.get(), kSecCSSigningInformation, signing.InitializeInto()) != errSecSuccess || !signing) {
    return owner;
  }
  // A team only for a signature of Apple's issue; any other program is named by its code hash.
  std::string team;
  if (CFStringRef named = base::apple::CFCast<CFStringRef>(CFDictionaryGetValue(signing.get(), kSecCodeInfoTeamIdentifier))) {
    team = base::SysCFStringRefToUTF8(named);
  }
  CFDataRef hash = base::apple::CFCast<CFDataRef>(CFDictionaryGetValue(signing.get(), kSecCodeInfoUnique));
  owner.partition = control::PartitionOf(team, hash ? BytesOf(hash) : base::span<const uint8_t>());
  return owner;
}

GrantsKeyStore KeychainGrantsKeys(const std::string& data_folder) {
  if (base::CommandLine::ForCurrentProcess()->HasSwitch("use-mock-keychain")) {
    GrantsKeyStore store;
    store.memory_only = true;
    return store;
  }
  return ItemGrantsKeys(
      base::BindRepeating([](const std::string& account) { return KeychainGrantsItem(LoginKeychainPath(), account); }, data_folder),
      base::BindRepeating(&OwnKeychainIdentity));
}

}  // namespace crescent

#pragma clang diagnostic pop
