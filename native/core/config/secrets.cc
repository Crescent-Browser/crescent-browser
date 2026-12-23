// Copyright 2026 Crescent Authors. MIT License.
// Secrets, the portable half: see secrets.h.
#include "native/core/config/secrets.h"

#include <algorithm>
#include <utility>

#include "native/core/config/pages_feed.h"  // CleanFetchedText
#include "native/core/config/toml.h"

namespace crescent::config {

namespace {

constexpr size_t kMaxNamesInAMessage = 4;
constexpr size_t kMinPathBytes = 8;  // a path and query this long say enough by themselves

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Percent-decoded and cleaned as a page's text is (runs of space are one, controls and marks go) until nothing changes, in lower case. Both sides of a comparison go through
// this, so that what the cleaning takes out of one is not missed in the other. False: there is more to decode after kMaxDecodings rounds.
bool Decoded(std::string_view text, std::string* out) {
  *out = CleanFetchedText(text, text.size());
  for (int round = 0; round <= kMaxDecodings; ++round) {
    std::string next;
    next.reserve(out->size());
    for (size_t i = 0; i < out->size(); ++i) {
      const int high = (*out)[i] == '%' && i + 2 < out->size() ? HexDigit((*out)[i + 1]) : -1;
      const int low = high >= 0 ? HexDigit((*out)[i + 2]) : -1;
      if (low >= 0) {
        next += static_cast<char>(high * 16 + low);
        i += 2;
      } else {
        next += (*out)[i];
      }
    }
    next = CleanFetchedText(next, next.size());
    if (next == *out) {
      std::ranges::transform(*out, out->begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
      return true;
    }
    *out = std::move(next);
  }
  return false;
}

// What of an address is looked for.
std::string_view TellingPart(std::string_view address) {
  address = address.substr(0, address.find('#'));  // a fragment is not sent
  if (const size_t scheme = address.find("://"); scheme != std::string_view::npos) address.remove_prefix(scheme + 3);
  const size_t path = address.find_first_of("/?");
  return path != std::string_view::npos && address.size() - path >= kMinPathBytes ? address.substr(path) : address;
}

}  // namespace

bool IsSecretName(std::string_view name) {
  if (name.empty() || name.size() > kMaxSecretNameBytes || (name.front() >= '0' && name.front() <= '9')) return false;
  return std::ranges::all_of(name, [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
}

std::string SecretValueProblem(std::string_view value) {
  if (value.empty()) return "Write the value.";
  if (value.size() > kMaxSecretValueBytes) return "A value is at most 4 KiB.";
  if (value.find('\0') != std::string_view::npos) return "A value cannot hold a NUL character.";
  if (value.find_first_of("\r\n") != std::string_view::npos) return "A value is one line.";
  return std::string();
}

bool ReadSecretNames(const Value& list, std::vector<std::string>* names, std::string* problem) {
  if (!list.IsArray() || list.size() == 0 || list.size() > kMaxEntrySecrets) {
    *problem = "secrets must be a list of 1 to " + std::to_string(kMaxEntrySecrets) + " names in quotes, such as [\"API_TOKEN\"]";
    return false;
  }
  std::vector<std::string> read;
  for (size_t i = 0; i < list.size(); ++i) {
    const Value& item = list.item(i);
    if (!item.IsString() || !IsSecretName(item.string_value())) {
      // What was written is not repeated: it may be the secret itself.
      *problem = "secrets: item " + std::to_string(i + 1) + " is not a secret's name (A-Z, 0-9 and _, at most " + std::to_string(kMaxSecretNameBytes) +
                 ", not starting with a digit); write the name here and the value in " + kSecretsPlace;
      return false;
    }
    if (std::ranges::find(read, item.string_value()) == read.end()) read.push_back(item.string_value());
  }
  *names = std::move(read);
  return true;
}

void AddSecretsToEnvironment(const std::vector<std::string>& names, const SecretValues& values, std::map<std::string, std::string>* environment) {
  for (const auto& [name, value] : values) {
    if (std::ranges::find(names, name) != names.end()) (*environment)[kSecretEnvironmentPrefix + name] = value;
  }
}

void WipeText(std::string* text) {
  for (char& c : *text) {
    volatile char& written = c;
    written = '\0';
  }
  text->clear();
}

void WipeSecrets(SecretValues* values) {
  for (auto& entry : *values) WipeText(&entry.second);
  values->clear();
}

std::string MissingSecretsText(const std::vector<std::string>& missing) {
  std::string text = missing.size() == 1 ? "it needs the secret " : "it needs the secrets ";
  const size_t shown = std::min(missing.size(), kMaxNamesInAMessage);
  const size_t more = missing.size() - shown;
  for (size_t i = 0; i < shown; ++i) {
    if (i > 0) text += more == 0 && i + 1 == shown ? " and " : ", ";
    text += missing[i];
  }
  if (more > 0) text += " and " + std::to_string(more) + " more";
  return text + (missing.size() == 1 ? ", which is not set (" : ", which are not set (") + kSecretsPlace + ")";
}

bool RepeatsSecretAddress(std::string_view text, const std::vector<std::string>& addresses) {
  if (addresses.empty() || text.empty()) return false;
  std::string said;
  if (!Decoded(text, &said)) return true;
  for (const std::string& address : addresses) {
    std::string secret;
    // One that cannot be decoded cannot be looked for: nothing is let through.
    if (!Decoded(TellingPart(address), &secret)) return true;
    if (!secret.empty() && said.find(secret) != std::string::npos) return true;
  }
  return false;
}

}  // namespace crescent::config
