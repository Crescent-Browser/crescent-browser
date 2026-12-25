// Copyright 2026 Crescent Authors. MIT License.
// Does a config file hold a secret in the clear? See secret_scan.h.
#include "native/core/config/secret_scan.h"

#include <algorithm>
#include <array>
#include <optional>

#include "native/core/config/jsonc.h"
#include "native/core/config/secrets.h"

namespace crescent::config {

namespace {

constexpr size_t kMinParameterBytes = 16;
constexpr size_t kMinAssignedBytes = 20;
constexpr size_t kMinHeaderBytes = 8;

bool IsUpper(char c) { return c >= 'A' && c <= 'Z'; }
bool IsLower(char c) { return c >= 'a' && c <= 'z'; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsAlnum(char c) { return IsUpper(c) || IsLower(c) || IsDigit(c); }
bool IsBlank(char c) { return c == ' ' || c == '\t'; }
bool IsQuote(char c) { return c == '"' || c == '\''; }
bool IsTokenChar(char c) { return IsAlnum(c) || c == '_' || c == '-'; }
// What a secret in a header, an address or an assignment is made of. Not '=', ':' or '&': each value ends before the next name, so no byte is read twice.
bool IsValueChar(char c) { return IsTokenChar(c) || c == '.' || c == '+' || c == '/' || c == '~' || c == '%'; }
char LowerOf(char c) { return IsUpper(c) ? static_cast<char>(c - 'A' + 'a') : c; }

std::string Lower(std::string_view text) {
  std::string lower(text);
  std::ranges::transform(lower, lower.begin(), LowerOf);
  return lower;
}

// The run of characters `is` takes, from the start of `text`.
template <typename Is>
std::string_view Run(std::string_view text, Is is) {
  size_t end = 0;
  while (end < text.size() && is(text[end])) ++end;
  return text.substr(0, end);
}

std::string_view SkipBlanks(std::string_view text) {
  text.remove_prefix(Run(text, IsBlank).size());
  return text;
}

bool AllAlnum(std::string_view text) { return std::ranges::all_of(text, IsAlnum); }
bool HasDigit(std::string_view text) { return std::ranges::any_of(text, IsDigit); }

// One run of token characters: is it a token whose maker gave it a known shape?
std::optional<SecretKind> KnownToken(std::string_view run) {
  for (const std::string_view start : {std::string_view("ghp_"), std::string_view("gho_"), std::string_view("ghu_"), std::string_view("ghs_"), std::string_view("ghr_")}) {
    if (run.starts_with(start) && run.size() >= start.size() + 36 && AllAlnum(run.substr(start.size()))) return SecretKind::kGitHubToken;
  }
  if (run.starts_with("github_pat_") && run.size() >= 40) return SecretKind::kGitHubToken;
  // A CSS class may begin with sk- too ("sk-folding-cube-container"): a key has digits and capitals.
  if (run.starts_with("sk-") && run.size() >= 24 && HasDigit(run) && std::ranges::any_of(run, IsUpper)) return SecretKind::kOpenAiKey;
  for (const std::string_view start : {std::string_view("xoxb-"), std::string_view("xoxp-"), std::string_view("xoxa-"), std::string_view("xoxr-"), std::string_view("xoxs-"),
                                       std::string_view("xoxe-"), std::string_view("xapp-")}) {
    if (run.starts_with(start) && run.size() >= start.size() + 10 && HasDigit(run)) return SecretKind::kSlackToken;
  }
  if ((run.starts_with("AKIA") || run.starts_with("ASIA")) && run.size() == 20 && std::ranges::all_of(run, [](char c) { return IsUpper(c) || IsDigit(c); })) {
    return SecretKind::kAwsKey;
  }
  if (run.starts_with("AIza") && run.size() == 39) return SecretKind::kGoogleKey;
  if (run.starts_with("GOCSPX-") && run.size() >= 30) return SecretKind::kGoogleKey;
  return std::nullopt;
}

// `runs`: the last three runs of token characters with one dot between each. A JWT is three parts, the first two of them JSON in base64 ("eyJ").
bool IsJwt(const std::array<std::string_view, 3>& runs) {
  return runs[0].starts_with("eyJ") && runs[0].size() >= 10 && runs[1].starts_with("eyJ") && runs[1].size() >= 10 && runs[2].size() >= 10;
}

std::optional<SecretKind> TokenOf(std::string_view line) {
  std::array<std::string_view, 3> runs;
  size_t pos = 0;
  while (pos < line.size()) {
    if (!IsTokenChar(line[pos])) {
      if (line[pos] != '.' || (pos > 0 && line[pos - 1] == '.')) runs = {};
      ++pos;
      continue;
    }
    const std::string_view run = Run(line.substr(pos), IsTokenChar);
    if (const std::optional<SecretKind> kind = KnownToken(run)) return kind;
    runs = {runs[1], runs[2], run};
    if (IsJwt(runs)) return SecretKind::kJwt;
    pos += run.size();
  }
  return std::nullopt;
}

// A value as a header holds one: a word of prose after "Authorization:" is shorter, or has no digit.
// Base64 with no digit is told by its capitals.
bool IsHeaderValue(std::string_view word) {
  if (word.size() >= 24) return true;
  if (word.size() >= kMinHeaderBytes && HasDigit(word)) return true;
  return word.size() >= 16 && std::ranges::any_of(word.substr(1), IsUpper) && std::ranges::any_of(word, IsLower);
}

// `lower` is the line in lower case, of the same length.
bool HasAuthorization(std::string_view line, std::string_view lower) {
  constexpr std::string_view kHeader = "authorization";
  for (size_t at = lower.find(kHeader); at != std::string_view::npos; at = lower.find(kHeader, at + kHeader.size())) {
    std::string_view rest = line.substr(at + kHeader.size());
    if (!rest.empty() && IsQuote(rest.front())) rest.remove_prefix(1);
    rest = SkipBlanks(rest);
    if (rest.empty() || (rest.front() != ':' && rest.front() != '=')) continue;
    rest = SkipBlanks(rest.substr(1));
    if (!rest.empty() && IsQuote(rest.front())) rest = SkipBlanks(rest.substr(1));
    std::string_view word = Run(rest, IsValueChar);
    // The scheme's name comes first ("Basic", "token"); Bearer is looked for below too.
    if (!IsHeaderValue(word) && word.size() < rest.size() && IsBlank(rest[word.size()])) word = Run(SkipBlanks(rest.substr(word.size())), IsValueChar);
    if (IsHeaderValue(word)) return true;
  }
  constexpr std::string_view kBearer = "bearer";
  for (size_t at = lower.find(kBearer); at != std::string_view::npos; at = lower.find(kBearer, at + kBearer.size())) {
    if (at > 0 && IsTokenChar(line[at - 1])) continue;
    const std::string_view rest = line.substr(at + kBearer.size());
    if (!rest.empty() && IsBlank(rest.front()) && IsHeaderValue(Run(SkipBlanks(rest), IsValueChar))) return true;
  }
  return false;
}

bool HasAddressPassword(std::string_view line) {
  constexpr std::string_view kScheme = "://";
  for (size_t at = line.find(kScheme); at != std::string_view::npos; at = line.find(kScheme, at + kScheme.size())) {
    const std::string_view authority =
        Run(line.substr(at + kScheme.size()), [](char c) { return !IsBlank(c) && !IsQuote(c) && c != '/' && c != '?' && c != '#' && c != '{' && c != '<' && c != '$'; });
    const size_t user_end = authority.rfind('@');
    if (user_end == std::string_view::npos) continue;
    const size_t colon = authority.substr(0, user_end).find(':');
    if (colon != std::string_view::npos && colon + 1 < user_end) return true;
  }
  return false;
}

// Is this the name of something kept secret? Read word by word ("api_key", "X-Amz-Signature", "accessToken"), so "keyword", "author" and "design" are not.
bool IsSecretLikeName(std::string_view name) {
  bool found = false;
  size_t pos = 0;
  while (pos < name.size()) {
    if (!IsAlnum(name[pos])) {
      ++pos;
      continue;
    }
    size_t end = pos + 1;
    while (end < name.size() && IsAlnum(name[end]) && !(IsUpper(name[end]) && IsLower(name[end - 1]))) ++end;
    const std::string word = Lower(name.substr(pos, end - pos));
    pos = end;
    if (word == "public") return false;
    for (const std::string_view whole : {std::string_view("key"), std::string_view("sig"), std::string_view("signature"), std::string_view("auth"), std::string_view("secrets"),
                                         std::string_view("passwd"), std::string_view("pwd")}) {
      if (word == whole) found = true;
    }
    for (const std::string_view end_of_word : {std::string_view("token"), std::string_view("secret"), std::string_view("password"), std::string_view("apikey")}) {
      if (word.ends_with(end_of_word)) found = true;
    }
  }
  return found;
}

bool HasAddressParameter(std::string_view line) {
  size_t pos = line.find("://");
  if (pos == std::string_view::npos) return false;
  while ((pos = line.find_first_of("?&", pos)) != std::string_view::npos) {
    ++pos;
    const std::string_view name = Run(line.substr(pos), [](char c) { return IsTokenChar(c) || c == '.'; });
    pos += name.size();
    if (pos >= line.size() || line[pos] != '=') continue;
    ++pos;
    const std::string_view value = Run(line.substr(pos), [](char c) { return IsValueChar(c) || c == '=' || c == ':' || c == ','; });
    pos += value.size();
    if (value.size() >= kMinParameterBytes && name.size() <= kMaxSecretNameBytes && IsSecretLikeName(name)) return true;
  }
  return false;
}

// Letters and digits mixed as a machine mixes them: the kind of character changes often inside the words. "2026-report-for-finance-v2" is not, and neither is a path.
bool LooksRandom(std::string_view value) {
  if (value.size() < kMinAssignedBytes || !HasDigit(value) || std::ranges::none_of(value, [](char c) { return IsUpper(c) || IsLower(c); })) return false;
  const auto kind = [](char c) { return IsDigit(c) ? 1 : IsUpper(c) ? 2 : IsLower(c) ? 3 : 0; };
  size_t changes = 0;
  for (size_t i = 1; i < value.size(); ++i) {
    if (kind(value[i]) != 0 && kind(value[i - 1]) != 0 && kind(value[i]) != kind(value[i - 1])) ++changes;
  }
  return changes * 6 >= value.size();
}

bool HasAssignment(std::string_view line) {
  for (size_t at = line.find_first_of("=:"); at != std::string_view::npos; at = line.find_first_of("=:", at + 1)) {
    size_t end = at;
    while (end > 0 && IsBlank(line[end - 1])) --end;
    if (end > 0 && IsQuote(line[end - 1])) --end;
    size_t begin = end;
    while (begin > 0 && end - begin <= kMaxSecretNameBytes && (IsTokenChar(line[begin - 1]) || line[begin - 1] == '.')) --begin;
    if (begin == end || end - begin > kMaxSecretNameBytes) continue;
    std::string_view rest = SkipBlanks(line.substr(at + 1));
    // A list counts by its first item: secrets = ["the value itself"].
    if (!rest.empty() && rest.front() == '[') rest = SkipBlanks(rest.substr(1));
    if (!rest.empty() && IsQuote(rest.front())) rest.remove_prefix(1);
    if (LooksRandom(Run(rest, IsValueChar)) && IsSecretLikeName(line.substr(begin, end - begin))) return true;
  }
  return false;
}

std::optional<SecretKind> KindOf(std::string_view line) {
  if (const size_t begin = line.find("-----BEGIN "); begin != std::string_view::npos && line.find("PRIVATE KEY", begin) != std::string_view::npos) {
    return SecretKind::kPrivateKey;
  }
  if (const std::optional<SecretKind> token = TokenOf(line)) return token;
  if (HasAuthorization(line, Lower(line))) return SecretKind::kAuthorization;
  if (HasAddressPassword(line)) return SecretKind::kAddressPassword;
  if (HasAddressParameter(line)) return SecretKind::kAddressParameter;
  if (HasAssignment(line)) return SecretKind::kAssignment;
  return std::nullopt;
}

// The line with every `{secret:NAME}` taken out: what stands there is a name, whatever it looks like.
std::string WithoutReferences(std::string_view line) {
  constexpr std::string_view kStart = "{secret:";
  std::string rest;
  while (true) {
    const size_t at = line.find(kStart);
    if (at == std::string_view::npos) break;
    const std::string_view name = Run(line.substr(at + kStart.size()), IsTokenChar);
    const size_t end = at + kStart.size() + name.size();
    const bool reference = IsSecretName(name) && end < line.size() && line[end] == '}';
    rest += line.substr(0, reference ? at : end);
    if (reference) rest += "{}";
    line.remove_prefix(reference ? end + 1 : end);
  }
  return rest += line;
}

// ---- A short text for a name that says it is a secret ----

// The words of a name, in lower case: "dbPassword2" is "db" and "password", without the number.
std::vector<std::string> WordsOf(std::string_view name) {
  std::vector<std::string> words;
  for (size_t pos = 0; pos < name.size();) {
    if (!IsAlnum(name[pos])) {
      ++pos;
      continue;
    }
    size_t end = pos + 1;
    while (end < name.size() && IsAlnum(name[end]) && !(IsUpper(name[end]) && IsLower(name[end - 1]))) ++end;
    std::string word = Lower(name.substr(pos, end - pos));
    while (word.size() > 1 && IsDigit(word.back())) word.pop_back();
    words.push_back(std::move(word));
    pos = end;
  }
  return words;
}

enum class NameSays { kNothing, kSecret, kSecretNames };  // kSecretNames: `secrets`, which in Crescent's own files lists names

NameSays WhatNameSays(std::string_view name) {
  // Of a.b.c the last part; "password.value" says no more than "password".
  if (name.ends_with(".value")) name.remove_suffix(6);
  if (const size_t dot = name.rfind('.'); dot != std::string_view::npos) name.remove_prefix(dot + 1);
  const std::vector<std::string> words = WordsOf(name);
  if (words.empty()) return NameSays::kNothing;
  // What is only about one: "token_type", "passwordField".
  for (const std::string_view about : {"name", "names", "url", "uri", "type", "kind", "field", "input", "selector", "id", "file", "path", "folder", "dir", "command", "cmd", "env", "var", "variable", "label",
                                       "placeholder", "hint", "prompt", "title", "length", "size", "header", "pattern", "regex", "format", "scope", "endpoint", "host", "class", "description", "message", "error",
                                       "style", "color", "expires", "expiry"}) {
    if (words.back() == about) return NameSays::kNothing;
  }
  NameSays says = NameSays::kNothing;
  for (size_t i = 0; i < words.size(); ++i) {
    const std::string& word = words[i];
    if (word == "public") return NameSays::kNothing;
    if (word == "secrets") says = std::max(says, NameSays::kSecretNames);
    for (const std::string_view end : {"password", "passwords", "passphrase", "passphrases", "passwd", "passcode", "secret", "token", "apikey", "apikeys"}) {
      if (word.ends_with(end)) return NameSays::kSecret;
    }
    if (word == "pwd" || ((word == "key" || word == "keys") && i > 0 && words[i - 1] == "api")) return NameSays::kSecret;
  }
  return says;
}

struct Quoted {
  char quote = 0;        // 0: there is no quoted text here
  bool escaped = false;  // \"...\", in another text
  bool format = false;   // f"...", as Python has it
  bool ends = true;      // on this line
  std::string_view text;
  std::string_view rest;  // of the line, after it
};

// The quoted text at the start of `rest`: "x", 'x', `x`, \"x\", three quotes, and what a language may write before the first one.
Quoted ReadQuoted(std::string_view rest) {
  Quoted out;
  const size_t prefix = Run(rest, [](char c) { return IsAlnum(c) || c == '$' || c == '@'; }).size();
  if (prefix > 2) return out;
  for (const char c : rest.substr(0, prefix)) {
    if (std::string_view("rRbBuUfF$@").find(c) == std::string_view::npos) return out;
    out.format = out.format || c == 'f' || c == 'F';
  }
  rest.remove_prefix(prefix);
  if (rest.starts_with("\\")) {
    out.escaped = true;
    rest.remove_prefix(1);
  }
  if (rest.empty() || (!IsQuote(rest.front()) && rest.front() != '`')) return out;
  const char quote = rest.front();
  out.quote = quote;
  if (const std::string three(3, quote); !out.escaped && rest.starts_with(three)) {
    rest.remove_prefix(3);
    const size_t end = rest.find(three);
    out.ends = end != std::string_view::npos;
    out.text = rest.substr(0, end);
    out.rest = out.ends ? rest.substr(end + 3) : std::string_view();
    return out;
  }
  rest.remove_prefix(1);
  size_t end = 0;
  while (end < rest.size() && rest[end] != (out.escaped ? '\\' : quote)) end += !out.escaped && rest[end] == '\\' ? 2 : 1;
  out.ends = end < rest.size();
  out.text = rest.substr(0, end);
  out.rest = out.ends ? rest.substr(end + (out.escaped ? 2 : 1)) : std::string_view();
  return out;
}

// Whether something is in the text besides references, variables and calls.
bool IsLiteralText(const Quoted& quoted, bool dollar_names) {
  std::string literal;
  bool taken = false;
  std::string_view text = quoted.text;
  const auto take = [&](size_t size) {
    taken = true;
    text.remove_prefix(std::min(size, text.size()));
  };
  while (!text.empty()) {
    if (constexpr std::string_view kStart = "{secret:"; text.starts_with(kStart)) {
      const std::string_view name = Run(text.substr(kStart.size()), IsTokenChar);
      const size_t end = kStart.size() + name.size();
      if (IsSecretName(name) && end < text.size() && text[end] == '}') {
        take(end + 1);
        continue;
      }
    }
    if (text.starts_with("${") || (quoted.format && text.front() == '{')) {
      const size_t end = text.find('}');
      const std::string_view inside = text.substr(0, end);
      // ${TOKEN:-hunter2}: what is used when there is none.
      const size_t other = std::min(inside.find(":-"), inside.find(":="));
      if (other != std::string_view::npos && other + 2 < inside.size() && inside[other + 2] != '$') return true;
      take(end == std::string_view::npos ? text.size() : end + 1);
      continue;
    }
    if (text.starts_with("$(")) {
      size_t end = 1;
      int depth = 0;
      do {
        depth += text[end] == '(' ? 1 : text[end] == ')' ? -1 : 0;
        ++end;
      } while (end < text.size() && depth > 0);
      take(end);
      continue;
    }
    if (dollar_names && quoted.quote == '"' && text.size() > 1 && text.front() == '$') {
      const size_t name = Run(text.substr(1), [](char c) { return IsAlnum(c) || c == '_'; }).size();
      if (name > 0 || text[1] == '@' || text[1] == '*') {
        take(1 + std::max<size_t>(name, 1));
        continue;
      }
    }
    literal += text.front();
    text.remove_prefix(1);
  }
  const size_t begin = literal.find_first_not_of(" \t");
  if (begin == std::string::npos) return !quoted.ends && !taken;  // a text that begins on this line and goes on below
  literal = Lower(std::string_view(literal).substr(begin, literal.find_last_not_of(" \t") - begin + 1));
  return !taken || (literal != "bearer" && literal != "basic" && literal != "token");
}

// What a text with \u0047 and the like says, as JSON reads it. None when there is nothing to read in it, or when it is no text of JSON.
std::optional<std::string> Decoded(const Quoted& quoted) {
  if (quoted.quote != '"' || quoted.escaped || quoted.text.find('\\') == std::string_view::npos) return std::nullopt;
  const ParseResult parsed = ParseJsonc("{\"text\":\"" + std::string(quoted.text) + "\"}");
  const Value* text = parsed.ok && parsed.value.size() == 1 ? parsed.value.Find("text") : nullptr;
  return text != nullptr && text->IsString() ? std::optional<std::string>(text->string_value()) : std::nullopt;
}

// Whether name="text" is a condition of a CSS selector, [data-token="accent"], also with an "i" or an "s" after the text. `before` is the line before the name. In a script
// [token = "x"] = list gives the name a value.
bool IsSelector(std::string_view before, bool plain_sign, const Quoted& quoted) {
  while (!before.empty() && IsBlank(before.back())) before.remove_suffix(1);
  if (!plain_sign || !before.ends_with('[')) return false;
  std::string_view rest = SkipBlanks(quoted.rest);
  if (!rest.empty() && std::string_view("iIsS").find(rest.front()) != std::string_view::npos) rest = SkipBlanks(rest.substr(1));
  if (!rest.starts_with(']')) return false;
  rest = SkipBlanks(rest.substr(1));
  return !rest.starts_with('=') || rest.starts_with("==");
}

constexpr size_t kMaxTypeBytes = 64;
constexpr size_t kMaxListed = 64;

bool LineGivesSecretLiteral(std::string_view line, bool dollar_names) {
  char inside = 0;  // the quote of the text that `at` is in
  size_t seen = 0;
  for (size_t at = line.find_first_of("=:"); at != std::string_view::npos; at = line.find_first_of("=:", at + 1)) {
    for (; seen < at; ++seen) {
      const char c = line[seen];
      if (c == '\\') {
        ++seen;
      } else if (inside != 0) {
        if (c == inside) inside = 0;
      } else if (c == '"' || c == '`' || (c == '\'' && !(seen > 0 && IsAlnum(line[seen - 1]) && seen + 1 < line.size() && IsAlnum(line[seen + 1])))) {  // not the one of "don't"
        inside = c;
      }
    }
    const char before = at > 0 ? line[at - 1] : ' ', after = at + 1 < line.size() ? line[at + 1] : ' ';
    size_t end = at;
    std::string_view rest = line.substr(at + 1);
    if (line[at] == '=') {
      if (after == '>') rest.remove_prefix(1);
      // What an assignment may have before its sign. A comparison ("!=", "==") has another one there, and so no name.
      while (end > 0 && std::string_view(":+?|&").find(line[end - 1]) != std::string_view::npos) --end;
    } else {
      if (after == '=' || after == ':' || before == ':') continue;
      // password: string = "x"
      const std::string_view type = Run(rest.substr(0, kMaxTypeBytes), [](char c) { return IsAlnum(c) || IsBlank(c) || std::string_view("_.|[]<>").find(c) != std::string_view::npos; });
      if (!SkipBlanks(type).empty() && type.size() + 1 < rest.size() && rest[type.size()] == '=' && rest[type.size() + 1] != '=') rest.remove_prefix(type.size() + 1);
    }
    rest = SkipBlanks(rest);
    const bool list = rest.starts_with("[");
    if (list || rest.starts_with("(")) rest = SkipBlanks(rest.substr(1));
    Quoted quoted = ReadQuoted(rest);
    if (quoted.quote == 0) continue;
    // "Password: " is a text that ends here, and no other one begins.
    const char next = !quoted.text.empty() ? quoted.text.front() : quoted.ends ? quoted.quote : ' ';
    if (inside == quoted.quote && !quoted.escaped && !list && std::string_view(" \t,;:)]}+>").find(next) != std::string_view::npos) continue;

    while (end > 0 && IsBlank(line[end - 1])) --end;
    if (end > 0 && line[end - 1] == ']') --end;
    if (end > 0 && (IsQuote(line[end - 1]) || line[end - 1] == '`')) --end;
    if (end > 0 && line[end - 1] == '\\') --end;
    size_t begin = end;
    while (begin > 0 && end - begin < kMaxSecretNameBytes && (IsTokenChar(line[begin - 1]) || line[begin - 1] == '.')) --begin;
    const NameSays says = WhatNameSays(line.substr(begin, end - begin));
    if (says == NameSays::kNothing || IsSelector(line.substr(0, begin), line[at] == '=' && after != '>', quoted)) continue;
    // TOKEN=`pass show x`, in a shell.
    if (quoted.quote == '`' && !IsBlank(before) && !IsBlank(after) && std::ranges::any_of(quoted.text, IsBlank)) continue;
    for (size_t i = 0; i < kMaxListed && quoted.quote != 0; ++i) {
      const std::optional<std::string> meant = Decoded(quoted);
      if (meant) quoted.text = *meant;
      if (IsLiteralText(quoted, dollar_names) && !(says == NameSays::kSecretNames && IsSecretName(quoted.text))) return true;
      rest = SkipBlanks(quoted.rest);
      if (!list || !rest.starts_with(",")) break;
      quoted = ReadQuoted(SkipBlanks(rest.substr(1)));
    }
  }
  return false;
}

}  // namespace

const char* SecretKindText(SecretKind kind) {
  switch (kind) {
    case SecretKind::kGitHubToken: return "a GitHub token";
    case SecretKind::kOpenAiKey: return "an OpenAI key";
    case SecretKind::kSlackToken: return "a Slack token";
    case SecretKind::kAwsKey: return "an AWS key";
    case SecretKind::kGoogleKey: return "a Google key";
    case SecretKind::kJwt: return "a sign-in token";
    case SecretKind::kPrivateKey: return "a private key";
    case SecretKind::kAuthorization: return "an Authorization value";
    case SecretKind::kAddressPassword: return "a password in an address";
    case SecretKind::kAddressParameter: return "a key in an address";
    case SecretKind::kAssignment: return "a key or a password";
  }
  return "";
}

std::string IdWithoutSecret(std::string_view id) {
  if (LooksLikeSecret(id).empty()) return std::string(id);
  std::string shown;
  for (size_t from = 0; from <= id.size();) {
    const std::string_view part = id.substr(from, id.find('.', from) - from);
    const bool secret = !LooksLikeSecret(part).empty();
    shown += (from == 0 ? "" : ".") + std::string(part.substr(0, secret ? 4 : part.size())) + (secret ? "\u2026" : "");
    from += part.size() + 1;
  }
  return LooksLikeSecret(shown).empty() ? shown : std::string(id.substr(0, 4)) + "\u2026";  // (a secret with dots in it)
}

std::vector<SecretFinding> LooksLikeSecret(std::string_view text) {
  text = text.substr(0, kMaxSecretScanBytes);
  std::vector<SecretFinding> findings;
  size_t line = 0;
  while (!text.empty() && findings.size() < kMaxSecretFindings) {
    ++line;
    const size_t end = text.find('\n');
    const std::string_view one = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    if (const std::optional<SecretKind> kind = KindOf(WithoutReferences(one))) findings.push_back({line, *kind});
  }
  return findings;
}

bool GivesSecretLiteral(std::string_view text, bool dollar_names) {
  text = text.substr(0, kMaxSecretScanBytes);
  while (!text.empty()) {
    const size_t end = text.find('\n');
    if (LineGivesSecretLiteral(text.substr(0, end), dollar_names)) return true;
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
  }
  return false;
}

std::string SecretFindingText(const SecretFinding& finding) {
  return "line " + std::to_string(finding.line) + " looks like it holds a secret (" + SecretKindText(finding.kind) + "); put it in a secret (" + kSecretsPlace +
         ") and write {secret:NAME} or secrets = [\"NAME\"]";
}

}  // namespace crescent::config
