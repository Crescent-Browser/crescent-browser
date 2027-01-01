// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/cloud_session_store.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/private_folder.h"

namespace crescent::cloud {
namespace {
constexpr int kVersion = 1;
constexpr size_t kMaxFileBytes = 64 * 1024;

constexpr base::FilePath::CharType kLocalSessionName[] = FILE_PATH_LITERAL("session-local");

// In the Profile directory, beside the session's folder: what is saved there was
// signed out and could not be removed.
base::FilePath SignedOutMarker(const base::FilePath& path) {
  return path.DirName().DirName().Append(path.BaseName().value() == kLocalSessionName ? FILE_PATH_LITERAL("Crescent Cloud Signed Out Local")
                                                                                     : FILE_PATH_LITERAL("Crescent Cloud Signed Out"));
}

std::optional<StoredSession> VerifiedSession(std::string token, const base::DictValue* user) {
  const auto* email = user ? user->FindString("email") : nullptr;
  const auto* name = user ? user->FindString("name") : nullptr;
  if (!IsValidSessionToken(token) || !email || email->empty() ||
      !user->FindBool("emailVerified").value_or(false)) {
    return std::nullopt;
  }
  const auto* id = user->FindString("id");
  StoredSession session{std::move(token), name ? *name : std::string(), *email};
  if (id && IsValidAccountId(*id)) session.account_id = *id;
  return session;
}
}  // namespace

bool IsValidSessionToken(std::string_view token) {
  return token.size() >= 16 && token.size() <= 4096 && base::ContainsOnlyChars(
      token, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._~+/=-");
}

bool IsValidAccountId(std::string_view id) {
  return !id.empty() && id.size() <= 128 &&
         std::all_of(id.begin(), id.end(), [](char c) { return c > 0x20 && c < 0x7f; });
}

std::optional<StoredSession> ParseEmailSession(std::string_view response) {
  const auto json = base::JSONReader::ReadDict(response, base::JSON_PARSE_RFC);
  const auto* token = json ? json->FindString("token") : nullptr;
  return token ? VerifiedSession(*token, json->FindDict("user")) : std::nullopt;
}

std::optional<StoredSession> ParseNativeSession(std::string token, std::string_view response) {
  const auto json = base::JSONReader::ReadDict(response, base::JSON_PARSE_RFC);
  if (!json || !json->FindDict("session")) return std::nullopt;
  return VerifiedSession(std::move(token), json->FindDict("user"));
}

bool SessionBelongsTo(const StoredSession& session, const GURL& accounts_origin, bool released_build) {
  if (session.origin.empty()) return released_build && accounts_origin == GURL(kProductionAccountsOrigin);
  return GURL(session.origin) == accounts_origin;
}

base::FilePath SessionFilePath(const base::FilePath& profile_dir, const GURL& accounts_origin) {
  return profile_dir.Append(FILE_PATH_LITERAL("Crescent Cloud"))
      .Append(IsLoopbackHost(accounts_origin.host()) ? kLocalSessionName : FILE_PATH_LITERAL("session"));
}

std::optional<std::vector<uint8_t>> SealSession(const os_crypt_async::Encryptor& encryptor,
                                                const StoredSession& session) {
  // Never fall back to storing the token unprotected.
  if (session.token.empty() || !encryptor.IsEncryptionAvailable()) return std::nullopt;
  base::DictValue dict;
  dict.Set("v", kVersion);
  dict.Set("token", session.token);
  dict.Set("name", session.name);
  dict.Set("email", session.email);
  if (!session.account_id.empty()) dict.Set("accountId", session.account_id);
  if (!session.relationship.empty()) dict.Set("relationship", session.relationship);
  if (!session.origin.empty()) dict.Set("origin", session.origin);
  const std::optional<std::string> json = base::WriteJson(dict);
  if (!json) return std::nullopt;
  std::optional<std::vector<uint8_t>> sealed = encryptor.EncryptString(*json);
  if (!sealed || sealed->empty()) return std::nullopt;
  // Belt and braces: the output must not contain the token.
  const std::string_view bytes(reinterpret_cast<const char*>(sealed->data()), sealed->size());
  if (bytes.find(session.token) != std::string_view::npos) return std::nullopt;
  return sealed;
}

std::optional<StoredSession> OpenSession(const os_crypt_async::Encryptor& encryptor,
                                         base::span<const uint8_t> sealed) {
  if (sealed.empty() || sealed.size() > kMaxFileBytes) return std::nullopt;
  const std::optional<std::string> json = encryptor.DecryptData(sealed);
  if (!json) return std::nullopt;
  const std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(*json, base::JSON_PARSE_RFC);
  if (!dict || dict->FindInt("v") != kVersion) return std::nullopt;
  const std::string* token = dict->FindString("token");
  if (!token || token->empty() || !base::IsStringASCII(*token)) return std::nullopt;
  StoredSession session;
  session.token = *token;
  if (const std::string* name = dict->FindString("name")) session.name = *name;
  if (const std::string* email = dict->FindString("email")) session.email = *email;
  if (const auto* id = dict->FindString("relationship")) session.relationship = *id;
  if (const auto* origin = dict->FindString("origin")) session.origin = *origin;
  if (const auto* id = dict->FindString("accountId"); id && IsValidAccountId(*id)) session.account_id = *id;
  return session;
}

bool WriteSessionFile(const base::FilePath& path, base::span<const uint8_t> sealed) {
  const base::FilePath dir = path.DirName();
  if (!MakePrivateFolder(dir, /*mode_required=*/false)) return false;
  const std::string_view data(reinterpret_cast<const char*>(sealed.data()), sealed.size());
  if (!base::ImportantFileWriter::WriteFileAtomically(path, data)) return false;
#if BUILDFLAG(IS_POSIX)
  base::SetPosixFilePermissions(path, base::FILE_PERMISSION_READ_BY_USER |
                                          base::FILE_PERMISSION_WRITE_BY_USER);
#endif
  // A new sign-in: an earlier sign-out's mark no longer applies.
  return base::DeleteFile(SignedOutMarker(path));
}

std::optional<std::vector<uint8_t>> ReadSessionFile(const base::FilePath& path) {
  if (base::PathExists(SignedOutMarker(path))) {
    EndSessionFile(path);
    return std::nullopt;
  }
  std::string data;
  if (!base::ReadFileToStringWithMaxSize(path, &data, kMaxFileBytes) || data.empty()) {
    return std::nullopt;
  }
  return std::vector<uint8_t>(data.begin(), data.end());
}

bool EndSessionFile(const base::FilePath& path) {
  // The mark first: if the browser stops half way, what is there is not used.
  const base::FilePath marker = SignedOutMarker(path);
  const bool marked = base::WriteFile(marker, "signed out\n");
  bool removed = base::DeleteFile(path);
  if (!removed) {
    base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_WRITE);
    removed = file.IsValid() && file.SetLength(0) && file.Flush();  // empty, it signs nothing in
  }
  if (removed) {
    base::DeleteFile(marker);
    return true;
  }
  return marked;
}

bool HasSavedSession(const base::FilePath& path) {
  std::string data;
  return !base::PathExists(SignedOutMarker(path)) &&
         base::ReadFileToStringWithMaxSize(path, &data, kMaxFileBytes) && !data.empty();
}

}  // namespace crescent::cloud
