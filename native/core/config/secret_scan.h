// Copyright 2026 Crescent Authors. MIT License.
// Does a config file hold a secret in the clear? A guess from the shape of the text, for a warning (`crescent config check`) and, later, for sync. It says the line and
// the kind, and never the text. It can miss one, and it can point at a line that holds none.
//
// Linear in the text: every byte is looked at a fixed number of times. At most kMaxSecretScanBytes are read and kMaxSecretFindings lines said.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

inline constexpr size_t kMaxSecretScanBytes = 1024 * 1024;
inline constexpr size_t kMaxSecretFindings = 10;

enum class SecretKind {
  kGitHubToken,
  kOpenAiKey,
  kSlackToken,
  kAwsKey,
  kGoogleKey,
  kJwt,
  kPrivateKey,
  kAuthorization,     // `Authorization:` or `Bearer` with a value
  kAddressPassword,   // https://user:password@host
  kAddressParameter,  // ?token=..., 16 characters or more
  kAssignment,        // api_key = "a long random-looking value"
};
const char* SecretKindText(SecretKind kind);  // "a GitHub token", "a password in an address"

struct SecretFinding {
  size_t line = 0;  // 1-based
  SecretKind kind = SecretKind::kAssignment;
  bool operator==(const SecretFinding&) const = default;
};

// The lines of `text` that look like they hold a secret, each once, in order. A `{secret:NAME}` and any other placeholder is not one.
std::vector<SecretFinding> LooksLikeSecret(std::string_view text);

// The id of an entry (entry_id.h), as it may be shown and written down: a part of it that looks like a secret is cut to its first four characters. Any other id is given back as it is.
std::string IdWithoutSecret(std::string_view id);

// For the history of the config folder (config_history.h), which keeps old texts for months and so is stricter: whether a line gives a quoted text, however short, to a name that says it is
// a password, a passphrase, a secret, a token or an API key: `password = "hunter2"`, `"apiKey": 'x'`. Not an empty text, not a `{secret:NAME}`, and not a call or a variable, also one in
// quotes ("$(pass show x)", "${TOKEN}"), and not a condition of a CSS selector ([data-token="accent"]). `dollar_names`: in this file "$TOKEN" is a variable too, as in a shell script; elsewhere it is a text.
// It knows this one shape. A name that says nothing, a text on the next line and a word without quotes are not found.
bool GivesSecretLiteral(std::string_view text, bool dollar_names);

// "line 7 looks like it holds a secret (a GitHub token); put it in a secret (Settings > Advanced > Secrets) and write {secret:NAME} or secrets = ["NAME"]".
std::string SecretFindingText(const SecretFinding& finding);

}  // namespace crescent::config
