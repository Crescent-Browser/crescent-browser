// Copyright 2026 Crescent Authors. MIT License.
// Where macOS keeps the key of a data folder's grants file (control_grants.h): a generic password of Crescent's own in the person's login keychain, service
// "Crescent Control Grants", the data folder as its account. It is apart from Chromium's "Safe Storage", and nothing in the file is taken as the key or as
// proof of it.
//
// The keychain is opened by its path, "Library/Keychains/login.keychain-db" under the home folder the password database gives, and named to every call. The
// keychain search list, the default keychain and HOME are never asked: any program of the person's can change all three without a question.
#ifndef CRESCENT_CONTROL_GRANTS_KEYCHAIN_H_
#define CRESCENT_CONTROL_GRANTS_KEYCHAIN_H_

#include <memory>
#include <string>

#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "crescent/control_grants.h"
#include "native/core/control/grants_item.h"

namespace crescent {

// With --use-mock-keychain the Keychain is not touched, and nothing is kept on disk: there is no key there that another program could not know.
GrantsKeyStore KeychainGrantsKeys(const std::string& data_folder);

// The item of one account in the keychain file at `keychain_path`, and in no other. It asks the system on the calling sequence, which may block.
std::unique_ptr<control::GrantsItem> KeychainGrantsItem(const std::string& keychain_path, const std::string& account);
// Runs `unlocked` each time the keychain at `keychain_path` is unlocked, until the returned one is destroyed. One watch at a time in a process. Called, and
// the closure run, on a thread that runs a CFRunLoop: the browser's UI thread.
base::ScopedClosureRunner WatchKeychainUnlock(const std::string& keychain_path, base::RepeatingClosure unlocked);
// This process as the system names it in an item: its signing identity and its designated requirement. Either is empty when the system does not say.
control::ItemOwner OwnKeychainIdentity();

}  // namespace crescent

#endif  // CRESCENT_CONTROL_GRANTS_KEYCHAIN_H_
