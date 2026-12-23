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

// "line 7 looks like it holds a secret (a GitHub token); put it in a secret (Settings > Advanced > Secrets) and write {secret:NAME} or secrets = ["NAME"]".
std::string SecretFindingText(const SecretFinding& finding);

}  // namespace crescent::config
