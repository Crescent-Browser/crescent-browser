// Copyright 2026 Crescent Authors. MIT License.
// The Encryptor that seals Crescent's own secrets (the Hub's and the replica's sync keys, the account session), and the one way to ask the macOS Keychain again after it refused.
// Chromium asks the Keychain once, as the browser starts, and keeps a refusal for the whole run (keychain_retry_policy.h has the whole story and the rule). Everything in Crescent
// that needs an Encryptor asks here instead of calling OSCryptAsync::GetInstance itself:
//   Ask::kQuietly  at a launch, in a step of a move, on a timer: what Chromium has, never a prompt of Crescent's own.
//   Ask::kAgain    a person is waiting (Turn On, Try again, a new sign-in): if Chromium's Encryptor cannot seal, the Keychain is read again, so macOS shows its prompt again if it would.
// Sequence: the UI's, like OSCryptAsync itself. The callback may run before GetEncryptor returns.
#ifndef CRESCENT_KEYCHAIN_RETRY_H_
#define CRESCENT_KEYCHAIN_RETRY_H_

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "crescent/keychain_retry_policy.h"

namespace os_crypt_async {
class Encryptor;
class OSCryptAsync;
}  // namespace os_crypt_async

namespace crescent::keychain_retry {

using EncryptorCallback = base::OnceCallback<void(scoped_refptr<os_crypt_async::Encryptor>)>;

// `browser` is g_browser_process->os_crypt_async(). The Encryptor handed to `callback` may be one that cannot seal (the Keychain refused again, or the person is not being asked): the
// caller finds that out the way it always did (the sealed stores refuse, SealSession answers nothing) and reports its own failure.
void GetEncryptor(os_crypt_async::OSCryptAsync* browser, Ask ask, EncryptorCallback callback);

// The Encryptor holds a key that can seal a new secret.
bool CanSeal(const os_crypt_async::Encryptor* encryptor);

// Told, on the UI sequence, when the Keychain was asked again and gave a key for the first time in this run: whatever was left unsaved for want of one may try now (quietly: the key is
// there to be handed out).
base::CallbackListSubscription OnUsableEncryptor(base::RepeatingClosure callback);

}  // namespace crescent::keychain_retry

#endif  // CRESCENT_KEYCHAIN_RETRY_H_
