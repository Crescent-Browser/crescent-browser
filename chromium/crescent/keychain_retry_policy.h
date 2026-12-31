// Copyright 2026 Crescent Authors. MIT License.
// Asking the Keychain again. Pure: the standard library only, over any `E` that is cheap to copy (in the browser, a scoped_refptr to an os_crypt_async::Encryptor). The part that meets
// Chromium is keychain_retry.h; the checks are keychain_retry_smoke.cc.
//
// Why it is needed: Chromium asks the macOS Keychain for its Safe Storage key once, as the browser starts (OSCryptAsync::GetInstance, from BrowserProcessImpl::PreMainMessageLoopRun), and keeps
// the answer for the whole run. A refusal (the prompt was closed or answered Deny, the password was wrong, the Keychain was locked) leaves an Encryptor that holds no usable key, and every
// later GetInstance hands that same Encryptor out without asking anything. Crescent seals its sync keys and the account session with it, so after one refusal "Try again" could only fail, at
// once, with no prompt, until the browser was quit.
//
// What this decides, for each request for an Encryptor:
//   - Chromium's own is handed out when it can seal (the normal case: nothing here asks anything), and also, without asking, when nobody is waiting for the answer (Ask::kQuietly: a start
//     at launch, a step of a move, a timer: those must never put up a prompt of their own, or a refusal would be asked about again and again).
//   - When a person is waiting (Ask::kAgain: Turn On, Try again, a new sign-in) and Chromium's cannot seal, the operating system is asked again: one request, whatever the number of callers
//     that arrive meanwhile (they wait for its answer, so one click is one prompt). A failed answer is handed to the callers and forgotten: the next Ask::kAgain asks again.
//   - An answer that can seal is kept for the rest of the run and handed to everyone, so that what the person allowed once serves the Hub, the replica and the account together.
#ifndef CRESCENT_KEYCHAIN_RETRY_POLICY_H_
#define CRESCENT_KEYCHAIN_RETRY_POLICY_H_

#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace crescent::keychain_retry {

enum class Ask {
  kQuietly,  // use what Chromium has; never a new request to the operating system
  kAgain,    // a person is waiting: if what Chromium has cannot seal, ask the operating system again (once)
};

// One per browser, on one sequence (the UI's): not thread-safe.
template <typename E>
class Source {
 public:
  using Ready = std::function<void(E)>;

  struct Hooks {
    // Chromium's own Encryptor, made as the browser started. It may answer later than the call (the first request waits for the Keychain), and it answers the same each time.
    std::function<void(Ready)> browser;
    // A new request to the operating system: the Keychain is read again, so its prompt shows again if it would. Answers once, possibly much later (the person is typing).
    std::function<void(Ready)> ask_again;
    // The Encryptor holds a key that can seal a new secret.
    std::function<bool(const E&)> can_seal;
    // Called once, when an ask-again first gets an Encryptor that can seal: whoever kept something unsaved for want of one may try now. May be empty.
    std::function<void()> gained;
  };

  explicit Source(Hooks hooks) : hooks_(std::move(hooks)) {}
  Source(const Source&) = delete;
  Source& operator=(const Source&) = delete;

  // `done` runs exactly once, now or when the answer is in (also when the answer is one that cannot seal: the caller reports its own failure).
  void Get(Ask ask, Ready done) {
    if (usable_) {
      done(*usable_);
      return;
    }
    if (asking_) {
      waiting_.push_back(std::move(done));  // one request for everyone: the prompt is up, or about to be
      return;
    }
    hooks_.browser([this, ask, done = std::move(done)](E answer) mutable {
      if (usable_) {  // an ask-again finished while Chromium's answer was awaited
        done(*usable_);
        return;
      }
      if (ask != Ask::kAgain || hooks_.can_seal(answer)) {
        done(std::move(answer));
        return;
      }
      waiting_.push_back(std::move(done));
      if (!asking_) Again();
    });
  }

  // How many times the operating system was asked again (for the checks).
  int asked() const { return asked_; }
  // Whether an answer that can seal was got by asking again and is being handed out.
  bool has_usable() const { return usable_.has_value(); }

 private:
  void Again() {
    asking_ = true;
    ++asked_;
    hooks_.ask_again([this](E fresh) {
      const bool usable = hooks_.can_seal(fresh);
      const bool first = usable && !usable_;
      if (usable) usable_ = fresh;
      asking_ = false;
      std::vector<Ready> waiting = std::move(waiting_);
      waiting_.clear();
      for (Ready& one : waiting) one(fresh);
      if (first && hooks_.gained) hooks_.gained();
    });
  }

  Hooks hooks_;
  std::optional<E> usable_;  // an Encryptor that can seal, got by asking again; handed to every later request
  bool asking_ = false;
  std::vector<Ready> waiting_;
  int asked_ = 0;
};

// Which key providers Chromium registers for the macOS Keychain (chrome/browser/browser_process_impl.cc, BrowserProcessImpl::PreMainMessageLoopRun): none when the feature is off (then
// there is nothing to ask again); the shared "v10" key in the default user-data directory; and in any other directory a separate "v11" key made with another salt, "v10" being marked
// unavailable there. A key asked for again must be made exactly the same way, or what it seals could not be opened by the browser's own Encryptor at the next launch. No feature decides
// whether another directory has a key of its own (chromium/patches/0014-launch-switch-guards.patch): a command line could switch it off and open a copy of the default directory.
enum class Layout { kNone, kDefaultDirectory, kOtherDirectory };

constexpr Layout LayoutFor(bool provider_enabled, bool default_directory) {
  if (!provider_enabled) return Layout::kNone;
  return default_directory ? Layout::kDefaultDirectory : Layout::kOtherDirectory;
}

}  // namespace crescent::keychain_retry

#endif  // CRESCENT_KEYCHAIN_RETRY_POLICY_H_
