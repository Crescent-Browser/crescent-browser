// Copyright 2026 Crescent Authors. MIT License.
// Where a Profile's Crescent Cloud session lives. The access token is a
// credential: it is sealed with OSCrypt (os_crypt_async, whose key the OS
// protects, the macOS Keychain on Mac) and written to its own file in the
// Profile directory. It is never put in prefs, so it stays out of Export Data,
// Hub sync, logs and crash keys.
#ifndef CRESCENT_CLOUD_SESSION_STORE_H_
#define CRESCENT_CLOUD_SESSION_STORE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "url/gurl.h"

namespace os_crypt_async {
class Encryptor;
}

namespace crescent::cloud {

struct StoredSession {
  std::string token;
  // Last seen account, shown while the session is checked again.
  std::string name;
  std::string email;
  // Only a bootstrapped personal Hub is eligible for offline resumption.
  std::string relationship{};
  // The account service's own id for the account (stable; an email address can change). Empty for a session saved before this was kept: the next session check fills it in.
  std::string account_id{};
  // The accounts origin that issued the token: it is sent nowhere else. Empty for a session saved before this was kept (SessionBelongsTo).
  std::string origin{};
};

// A build people are given (tools/chromium-args.production.gn), as against one somebody built.
#if defined(OFFICIAL_BUILD)
inline constexpr bool kReleasedBuild = true;
#else
inline constexpr bool kReleasedBuild = false;
#endif
// Whether `accounts_origin` is the service that issued this session. One saved with no service named is from a build that kept one file for every service
// (--crescent-accounts-origin): in a released build it is production's, the only service a person is given, so nobody is signed out by the update; in any other build it
// may be the development service's or a local one's, so it goes nowhere and the person signs in again.
bool SessionBelongsTo(const StoredSession& session, const GURL& accounts_origin, bool released_build = kReleasedBuild);

bool IsValidSessionToken(std::string_view token);
// An account id as the service sends it: 1 to 128 printable ASCII characters without spaces.
bool IsValidAccountId(std::string_view id);

// A successful verified email sign-in from the configured accounts origin.
std::optional<StoredSession> ParseEmailSession(std::string_view response);
// An authenticated get-session response for a newly exchanged native token.
std::optional<StoredSession> ParseNativeSession(std::string token, std::string_view response);

// <Profile>/Crescent Cloud/session; for an accounts service on this computer (a test or development run) a file of its own beside it, with its own signed-out mark, so that such a run
// neither reads nor ends the session of a deployed one.
base::FilePath SessionFilePath(const base::FilePath& profile_dir, const GURL& accounts_origin);

// The session as encrypted bytes; nullopt if encryption is unavailable (then
// nothing is stored).
std::optional<std::vector<uint8_t>> SealSession(const os_crypt_async::Encryptor& encryptor,
                                                const StoredSession& session);

// The session from encrypted bytes; nullopt if they can't be decrypted or
// aren't a session.
std::optional<StoredSession> OpenSession(const os_crypt_async::Encryptor& encryptor,
                                         base::span<const uint8_t> sealed);

// File operations, on a sequence that may block. Writes are atomic and the
// file is readable only by the user.
bool WriteSessionFile(const base::FilePath& path, base::span<const uint8_t> sealed);
// The saved session; nullopt when there is none, or it was signed out (then
// removing it is tried again).
std::optional<std::vector<uint8_t>> ReadSessionFile(const base::FilePath& path);
// Signing out: the saved session is deleted; one that can't be deleted is
// emptied; one that can't be emptied either is marked, in the Profile
// directory, as signed out, until a new sign-in is saved. True when nothing
// saved can sign the Profile in at a later start.
bool EndSessionFile(const base::FilePath& path);
// Whether a Profile has a session saved that has not been signed out. Reads only.
bool HasSavedSession(const base::FilePath& path);

}  // namespace crescent::cloud

#endif  // CRESCENT_CLOUD_SESSION_STORE_H_
