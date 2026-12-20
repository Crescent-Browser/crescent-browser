// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_grants_keychain.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <limits.h>
#include <pwd.h>
#include <unistd.h>

#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/numerics/safe_conversions.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/sys_string_conversions.h"

// The file keychain, its items' access lists and their partition lists have only the deprecated calls (as Chromium's crypto/apple_keychain*.mm use them).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

// Exported by Security.framework and declared only in Apple's private SecTrustedApplicationPriv.h: the requirement an access list holds a program to.
extern "C" OSStatus SecTrustedApplicationCopyRequirement(SecTrustedApplicationRef application, SecRequirementRef* requirement);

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

// A requirement as the system writes it; nothing when there is none.
std::optional<std::string> TextOf(SecRequirementRef requirement) {
  base::apple::ScopedCFTypeRef<CFStringRef> text;
  if (!requirement || SecRequirementCopyString(requirement, kSecCSDefaultFlags, text.InitializeInto()) != errSecSuccess || !text) return std::nullopt;
  return base::SysCFStringRefToUTF8(text.get());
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

// Who may use an item, from its access list. The status of the first call that fails, and errSecACLNotSimple for a list that does not read.
OSStatus AccessOf(SecKeychainItemRef item, control::ItemAccess& said) {
  base::apple::ScopedCFTypeRef<SecAccessRef> access;
  OSStatus status = SecKeychainItemCopyAccess(item, access.InitializeInto());
  if (status != errSecSuccess || !access) return status != errSecSuccess ? status : errSecACLNotSimple;
  base::apple::ScopedCFTypeRef<CFArrayRef> lists;
  status = SecAccessCopyACLList(access.get(), lists.InitializeInto());
  if (status != errSecSuccess || !lists) return status != errSecSuccess ? status : errSecACLNotSimple;
  for (CFIndex i = 0; i < CFArrayGetCount(lists.get()); ++i) {
    const SecACLRef entry = reinterpret_cast<SecACLRef>(const_cast<void*>(CFArrayGetValueAtIndex(lists.get(), i)));
    const base::apple::ScopedCFTypeRef<CFArrayRef> authorizations(SecACLCopyAuthorizations(entry));
    base::apple::ScopedCFTypeRef<CFArrayRef> applications;
    base::apple::ScopedCFTypeRef<CFStringRef> description;
    SecKeychainPromptSelector selector = 0;
    if (!authorizations) return errSecACLNotSimple;
    status = SecACLCopyContents(entry, applications.InitializeInto(), description.InitializeInto(), &selector);
    if (status != errSecSuccess) return status;
    control::AccessEntry one;
    one.authorizations = Strings(authorizations.get());
    if (applications) {
      one.programs.emplace();
      for (CFIndex j = 0; j < CFArrayGetCount(applications.get()); ++j) {
        base::apple::ScopedCFTypeRef<SecRequirementRef> requirement;
        status = SecTrustedApplicationCopyRequirement(
            reinterpret_cast<SecTrustedApplicationRef>(const_cast<void*>(CFArrayGetValueAtIndex(applications.get(), j))), requirement.InitializeInto());
        if (status != errSecSuccess) return status;
        std::optional<std::string> text = TextOf(requirement.get());
        if (!text) return errSecACLNotSimple;
        one.programs->push_back(std::move(*text));
      }
    }
    // The description of the partition list's entry is the list; any other entry's is only a name.
    control::AddEntry(said, std::move(one), PartitionsOf(description.get()));
  }
  return errSecSuccess;
}

control::GrantsItem::Done DoneOf(OSStatus status) {
  if (status == errSecSuccess) return control::GrantsItem::Done::kDone;
  return control::IsNoAnswer(status) ? control::GrantsItem::Done::kNoAnswer : control::GrantsItem::Done::kFailed;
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
    control::ItemAccess access;
    const OSStatus read = AccessOf(item.get(), access);
    if (control::IsNoAnswer(read)) return look;
    // An access list that does not read is not Crescent's: what was taken of it is left behind.
    look.seen = Seen::kItem;
    if (read == errSecSuccess) look.access = std::move(access);
    return look;
  }

  bool Unlocked() override {
    SecKeychainStatus status = 0;
    return keychain_ && SecKeychainGetStatus(keychain_.get(), &status) == errSecSuccess && (status & kSecUnlockStateStatus) != 0;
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

  Done Add(std::string_view value) override {
    if (!keychain_) return Done::kNoAnswer;
    return DoneOf(SecKeychainAddGenericPassword(keychain_.get(), Length(kService), kService.data(), Length(account_), account_.data(), Length(value),
                                                value.data(), nullptr));
  }

  Done Change(std::string_view value) override {
    base::apple::ScopedCFTypeRef<SecKeychainItemRef> item;
    const OSStatus found = Find(item);
    return DoneOf(found != errSecSuccess ? found : SecKeychainItemModifyAttributesAndData(item.get(), nullptr, Length(value), value.data()));
  }

  Done Delete() override {
    base::apple::ScopedCFTypeRef<SecKeychainItemRef> item;
    const OSStatus found = Find(item);
    return DoneOf(found != errSecSuccess ? found : SecKeychainItemDelete(item.get()));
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

// The path the system gives for a keychain; empty when it gives none.
std::string PathOf(SecKeychainRef keychain) {
  std::string path(PATH_MAX, '\0');
  UInt32 length = Length(path);
  if (!keychain || SecKeychainGetPath(keychain, &length, path.data()) != errSecSuccess) return std::string();
  path.resize(length);
  return path;
}

// What the process's one unlock callback runs, and the keychain it is told of. SecKeychainRemoveCallback does not stop a notice already queued, which still
// calls the function with the context it was registered with: so it is registered once, never removed, and given nothing that is ever freed. Watching sets
// these and unwatching empties the closure. UI thread only.
base::RepeatingClosure& UnlockClosure() {
  static base::NoDestructor<base::RepeatingClosure> closure;
  return *closure;
}
std::string& WatchedKeychain() {
  static base::NoDestructor<std::string> path;
  return *path;
}

OSStatus OnUnlock(SecKeychainEvent event, SecKeychainCallbackInfo* info, void* context) {
  // Another keychain's unlock says nothing of this one.
  const std::string path = info ? PathOf(info->keychain) : std::string();
  if (path.empty() || path != WatchedKeychain()) return errSecSuccess;
  // A copy: what runs may end the watch.
  if (const base::RepeatingClosure unlocked = UnlockClosure(); unlocked) unlocked.Run();
  return errSecSuccess;
}

}  // namespace

base::ScopedClosureRunner WatchKeychainUnlock(const std::string& keychain_path, base::RepeatingClosure unlocked) {
  static bool registered = false;
  if (!registered) registered = SecKeychainAddCallback(&OnUnlock, kSecUnlockEventMask, nullptr) == errSecSuccess;
  base::apple::ScopedCFTypeRef<SecKeychainRef> keychain;
  if (!registered || SecKeychainOpen(keychain_path.c_str(), keychain.InitializeInto()) != errSecSuccess) return base::ScopedClosureRunner();
  // The system's own spelling of the path, which its notices carry.
  // One watch at a time: the service is one a process.
  DCHECK(UnlockClosure().is_null());
  WatchedKeychain() = PathOf(keychain.get());
  UnlockClosure() = std::move(unlocked);
  return base::ScopedClosureRunner(base::BindOnce([] { UnlockClosure().Reset(); }));
}

std::unique_ptr<control::GrantsItem> KeychainGrantsItem(const std::string& keychain_path, const std::string& account) {
  return std::make_unique<KeychainItem>(keychain_path, account);
}

control::ItemOwner OwnKeychainIdentity() {
  control::ItemOwner owner;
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
  // What this program says identifies it, wherever it is run from.
  base::apple::ScopedCFTypeRef<SecRequirementRef> requirement;
  if (SecCodeCopyDesignatedRequirement(code.get(), kSecCSDefaultFlags, requirement.InitializeInto()) == errSecSuccess) {
    owner.requirement = TextOf(requirement.get()).value_or(std::string());
  }
  return owner;
}

GrantsKeyStore KeychainGrantsKeys(const std::string& data_folder) {
  if (base::CommandLine::ForCurrentProcess()->HasSwitch("use-mock-keychain")) {
    GrantsKeyStore store;
    store.memory_only = true;
    return store;
  }
  GrantsKeyStore store = ItemGrantsKeys(
      base::BindRepeating([](const std::string& account) { return KeychainGrantsItem(LoginKeychainPath(), account); }, data_folder),
      base::BindRepeating(&OwnKeychainIdentity));
  store.watch_unlock =
      base::BindRepeating([](base::RepeatingClosure unlocked) { return WatchKeychainUnlock(LoginKeychainPath(), std::move(unlocked)); });
  return store;
}

}  // namespace crescent

#pragma clang diagnostic pop
