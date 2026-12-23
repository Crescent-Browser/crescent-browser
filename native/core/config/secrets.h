// Copyright 2026 Crescent Authors. MIT License.
// Secrets, the portable half (v0.2 step 5): the names config files use, what a value may be, and what a person is told. No value is kept here: the browser's secrets
// store holds them (chromium/crescent/secrets_store.h). Design: docs/plans/v0.2/files-and-rules.md, 0.6 and 0.10.
//
// A config file holds a secret's name and never its value. A name stands in two places:
//
//   ics = "{secret:NAME}"     a page's calendar: the whole address is the secret (pages_map.h)
//   secrets = ["NAME"]        an entry that runs a program: that one run gets CRESCENT_SECRET_NAME in its environment
//
// No message here repeats what was written in place of a name or a value: a person may have pasted the secret itself.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crescent::config {

class Value;

inline constexpr size_t kMaxSecretNameBytes = 64;
inline constexpr size_t kMaxSecretValueBytes = 4096;
inline constexpr size_t kMaxSecrets = 100;
inline constexpr size_t kMaxEntrySecrets = 16;
inline constexpr char kSecretsKey[] = "secrets";
inline constexpr char kSecretEnvironmentPrefix[] = "CRESCENT_SECRET_";
inline constexpr char kSecretsPlace[] = "Settings > Advanced > Secrets";
// Why {secret:NAME} is refused in every template but a page's calendar address.
inline constexpr char kSecretTemplateMessage[] =
    "{secret:NAME} is only for the ics address of a page's calendar; an address that opens in a tab would show it, and a program gets a secret with secrets = [\"NAME\"]";
// `secrets` on something that runs no program of its own.
inline constexpr char kSecretsNeedProgramMessage[] = "secrets is only for an entry that runs a program";
// The store could not be read: not the same as "not set".
inline constexpr char kSecretsUnreadableMessage[] = "your secrets cannot be read now (see Settings > Advanced > Secrets)";
inline constexpr char kSecretsPlatformMessage[] = "secrets are not on this system yet";

// 1 to 64 of A-Z, 0-9 and _, not starting with a digit.
bool IsSecretName(std::string_view name);

// Why a value cannot be saved, for a person; empty when it can. At most kMaxSecretValueBytes, no NUL, no line break, not empty. Never repeats the value.
std::string SecretValueProblem(std::string_view value);

// `secrets = ["NAME", ...]`: 1 to kMaxEntrySecrets names. A name written twice counts once. False, with `problem` set, when the list is not used.
bool ReadSecretNames(const Value& list, std::vector<std::string>* names, std::string* problem);

// A name and its value, on its way to one use.
using SecretValues = std::vector<std::pair<std::string, std::string>>;

// Puts CRESCENT_SECRET_<name> into a program's environment, for each of `names` that `values` has, and nothing else that `values` holds.
void AddSecretsToEnvironment(const std::vector<std::string>& names, const SecretValues& values, std::map<std::string, std::string>* environment);

// Writes over the text and empties it. What the text's earlier copies held is not reached.
void WipeText(std::string* text);
void WipeSecrets(SecretValues* values);

// "it needs the secret A, which is not set (Settings > Advanced > Secrets)"; the names of `missing`, at most four and "and N more".
std::string MissingSecretsText(const std::vector<std::string>& missing);

// Does `text`, which a site sent, say one of `addresses` again? They are secret addresses: as the person wrote it, as it was asked for, and where it redirected to. An address
// counts by its path and query, which a site sees and which hold the key; by its host too when they are short. Both sides are percent-decoded until nothing is left to decode,
// and cleaned as CleanFetchedText does; capital letters do not matter. A text that is still encoded after kMaxDecodings rounds counts as one that does.
inline constexpr int kMaxDecodings = 8;
bool RepeatsSecretAddress(std::string_view text, const std::vector<std::string>& addresses);

}  // namespace crescent::config
