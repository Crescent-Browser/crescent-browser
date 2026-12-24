// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/code_item.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <set>
#include <utility>

#include "native/core/config/canonical_json.h"
#include "native/core/config/hooks.h"
#include "native/core/config/internal.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/migrations.h"  // Sha256Hex
#include "native/core/config/provider_rows.h"  // HasForbiddenRowCharacter
#include "native/core/config/toml.h"
#include "native/core/config/unicode_normalize.h"

namespace crescent::config {
namespace {

constexpr std::string_view kModManifest = "manifest.json";
constexpr std::string_view kBoostScript = "script.js";
constexpr std::array<std::string_view, 4> kBoostFiles = {"boost.toml", "style.css", "zap.css", kBoostScript};
constexpr std::array<std::string_view, 3> kBoostCode = {kBoostScript, "style.css", "zap.css"};

// The lists of CodePermissions, by the names the manifest gives them.
struct PermissionList {
  std::string_view name;
  std::vector<std::string> CodePermissions::* list;
};
constexpr std::array<PermissionList, 8> kPermissionLists = {{{"chrome", &CodePermissions::chrome},
                                                             {"hosts", &CodePermissions::hosts},
                                                             {"crescent", &CodePermissions::crescent},
                                                             {"optional", &CodePermissions::optional},
                                                             {"optional_chrome", &CodePermissions::optional_chrome},
                                                             {"optional_hosts", &CodePermissions::optional_hosts},
                                                             {"history_hosts", &CodePermissions::history_hosts},
                                                             {"secrets", &CodePermissions::secrets}}};
struct MatchList {
  std::string_view name;
  std::vector<std::string> BoostMatch::* list;
  std::vector<std::string> CodeMatchLists::* delta;
};
constexpr std::array<MatchList, 3> kMatchLists = {{{"sites", &BoostMatch::sites, &CodeMatchLists::sites},
                                                   {"paths", &BoostMatch::paths, &CodeMatchLists::paths},
                                                   {"exclude", &BoostMatch::exclude, &CodeMatchLists::exclude}}};
struct MatchWord {
  std::string_view name;
  std::string BoostMatch::* word;
  std::array<std::string_view, 3> allowed;  // empty entries are not words
};
constexpr std::array<MatchWord, 3> kMatchWords = {{{"frames", &BoostMatch::frames, {"top", "all", ""}},
                                                   {"world", &BoostMatch::world, {"isolated", "main", ""}},
                                                   {"run_at", &BoostMatch::run_at, {"start", "end", "idle"}}}};

// Which permission lists a kind has.
bool KindHasList(CodeKind kind, std::string_view list) {
  switch (kind) {
    case CodeKind::kMod: return list != "secrets";
    case CodeKind::kBoost: return list == "crescent";
    case CodeKind::kScript:
    case CodeKind::kHook: return list == "secrets";
  }
  return false;
}
// Which of a kind's lists the manifest writes when they are empty. The two it leaves out keep the design's shape for a mod without optional permissions of
// Chromium's. (A mod's content scripts are left out when it has none.)
bool AlwaysWritten(std::string_view list) { return list != "optional_chrome" && list != "optional_hosts"; }

constexpr std::array<std::string_view, 2> kWorlds = {"isolated", "main"};
constexpr std::array<std::string_view, 3> kRunAts = {"start", "end", "idle"};  // in the order they happen: a smaller number is earlier
int RunAtRank(std::string_view run_at) {
  const auto at = std::find(kRunAts.begin(), kRunAts.end(), run_at);
  return static_cast<int>(at - kRunAts.begin());
}

constexpr size_t kMaxShownBytes = 200;

// "U+00AD".
std::string CodePointName(uint32_t code) {
  static constexpr std::string_view kUpperHex = "0123456789ABCDEF";
  std::string digits;
  for (; code != 0 || digits.size() < 4; code >>= 4) digits.insert(digits.begin(), kUpperHex[code & 15]);
  return "U+" + digits;
}

// Whether `text` starts as what follows the backslash of a mark: "u{", or "x" and a byte that is no ASCII.
bool ReadsAsMark(std::string_view text) {
  if (text.starts_with("u{")) return true;
  const auto is_hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
  return text.size() >= 3 && text[0] == 'x' && is_hex(text[1]) && text[1] >= '8' && is_hex(text[2]);
}

// `text` as one line of plain text, cut with "…" once `most` bytes are written. `exact`: ExactCodeText.
std::string Escaped(std::string_view text, size_t most, bool exact = false) {
  static constexpr std::string_view kHex = "0123456789abcdef";
  static constexpr std::string_view kUpperHex = "0123456789ABCDEF";
  std::string out;
  size_t backslashes = 0;  // written just before, and not yet known to need a second time
  for (size_t pos = 0; pos < text.size();) {
    if (out.size() >= most) return out + "…";
    if (exact && text[pos] == '\\') {
      out.push_back('\\');
      ++backslashes;
      if (++pos < text.size() && ReadsAsMark(text.substr(pos))) out.append(std::exchange(backslashes, 0), '\\');
      continue;
    }
    const size_t before = std::exchange(backslashes, 0);
    // The bytes of the character the first byte announces; a byte that starts none, or whose character is cut short, is shown alone.
    const unsigned char lead = static_cast<unsigned char>(text[pos]);
    const size_t length = lead < 0xC0 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    const std::string_view one = text.substr(pos, length);
    if (!internal::ValidUtf8(one)) {
      const unsigned char byte = static_cast<unsigned char>(text[pos]);
      out.append(before, '\\');
      out += "\\x";
      out.push_back(kHex[byte >> 4]);
      out.push_back(kHex[byte & 15]);
      ++pos;
      continue;
    }
    uint32_t code = static_cast<unsigned char>(one[0]) & (length == 1 ? 0x7Fu : 0x7Fu >> length);
    for (size_t i = 1; i < length; ++i) code = (code << 6) | (static_cast<unsigned char>(one[i]) & 0x3Fu);
    if (HasForbiddenRowCharacter(one) || IsDefaultIgnorable(code)) {
      std::string digits;
      for (; code != 0 || digits.empty(); code >>= 4) digits.insert(digits.begin(), kUpperHex[code & 15]);
      out.append(before, '\\');
      out += "\\u{" + digits + "}";
    } else {
      out += one;
    }
    pos += length;
  }
  return out;
}

// For what a person is asked to agree to: never cut, so two names that differ only far in are told apart. An entry of a list is at most 512 bytes.
std::string Whole(std::string_view text) { return Escaped(text, std::string::npos); }

std::string Quoted(std::string_view text) { return "“" + PrintableCodeText(text) + "”"; }
std::string QuotedWhole(std::string_view text) { return "“" + Whole(text) + "”"; }

std::vector<std::string_view> Parts(std::string_view path) {
  std::vector<std::string_view> parts;
  for (size_t begin = 0;;) {
    const size_t slash = path.find('/', begin);
    parts.push_back(path.substr(begin, slash == std::string_view::npos ? slash : slash - begin));
    if (slash == std::string_view::npos) return parts;
    begin = slash + 1;
  }
}

// CON, NUL, COM1 and the like, with or without an extension, in any capitals.
bool IsWindowsDeviceName(std::string_view part) {
  std::string_view stem = part.substr(0, part.find('.'));
  while (!stem.empty() && stem.back() == ' ') stem.remove_suffix(1);
  std::string upper(stem);
  for (char& c : upper) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  }
  for (std::string_view name : {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"}) {
    if (upper == name) return true;
  }
  if (!upper.starts_with("COM") && !upper.starts_with("LPT")) return false;
  const std::string_view number = std::string_view(upper).substr(3);
  if (number.size() == 1) return number[0] >= '0' && number[0] <= '9';
  return number == "¹" || number == "²" || number == "³";
}

bool IsLowerOrDigit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

// A letter or digit, then those and `more`, at most `max` bytes.
bool IsName(std::string_view text, std::string_view more, size_t max) {
  if (text.empty() || text.size() > max || !IsLowerOrDigit(text.front())) return false;
  return std::all_of(text.begin(), text.end(), [&](char c) { return IsLowerOrDigit(c) || more.find(c) != std::string_view::npos; });
}

// One file name in scripts/ or hooks/<event>.d/.
bool IsProgramName(std::string_view name) {
  return name.size() <= kMaxScriptIdBytes && name.find('/') == std::string_view::npos && CheckCodePath(name).empty();
}

// The path under hooks/ of the hook `id` names, or none.
std::optional<std::string> HookPath(std::string_view id) {
  const size_t folder = id.find(".d.");
  const std::string_view event = id.substr(0, folder);
  const bool known = std::any_of(std::begin(kHookEvents), std::end(kHookEvents), [&](HookEvent e) { return event == HookEventName(e); });
  if (!known) return std::nullopt;
  if (folder == std::string_view::npos) return std::string(event);
  const std::string_view name = id.substr(folder + 3);
  if (!IsProgramName(name) || !HookNameSkipReason(name).empty()) return std::nullopt;
  return std::string(event) + ".d/" + std::string(name);
}

bool IsSha256(std::string_view text) {
  return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

uint64_t SizeOf(const CodeFileInput& file) { return file.bytes ? file.bytes->size() : file.size; }

// The problems of one build, the first kMaxCodeProblems of them kept.
class Problems {
 public:
  explicit Problems(CodeItemResult& result) : result_(result) {}
  void Add(CodeProblemArea area, std::string message, std::string_view path = {}) {
    if (result_.problems.size() >= kMaxCodeProblems) {
      ++result_.more_problems;
      return;
    }
    result_.problems.push_back({area, path.empty() ? std::string() : PrintableCodeText(path), std::move(message)});
  }
  void File(std::string_view path, const std::string& what) { Add(CodeProblemArea::kFiles, Quoted(path) + " " + what, path); }
  bool none() const { return result_.problems.empty(); }

 private:
  CodeItemResult& result_;
};

// The rules of one file by its kind. Its path has passed CheckCodePath.
void CheckFile(CodeKind kind, const std::string& id, const CodeFileInput& file, Problems& problems) {
  if (file.type == CodeFileType::kSymbolicLink) problems.File(file.path, "is a link");
  if (file.type == CodeFileType::kOther) problems.File(file.path, "is not an ordinary file");
  if (file.hard_linked) problems.File(file.path, "is a hard link");
  if (!file.bytes && !IsSha256(file.sha256)) problems.File(file.path, "has no SHA-256 digest");
  const bool binary = file.bytes ? IsNativeBinary(*file.bytes) : file.native_binary;
  const uint64_t size = SizeOf(file);
  switch (kind) {
    case CodeKind::kMod: {
      const std::vector<std::string_view> parts = Parts(file.path);
      if (std::any_of(parts.begin(), parts.end(), [](std::string_view part) { return CaselessKey(part) == "node_modules"; })) {
        problems.File(file.path, "is inside node_modules, which a mod cannot hold");
      }
      if (binary) problems.File(file.path, "is a compiled program, which a mod cannot hold");
      return;
    }
    case CodeKind::kBoost: {
      if (std::find(kBoostFiles.begin(), kBoostFiles.end(), file.path) == kBoostFiles.end()) {
        problems.File(file.path, "is not one of a SuperBoost's files");
        return;
      }
      const uint64_t limit = file.path == "boost.toml" ? kMaxBoostTomlBytes : file.path == kBoostScript ? kMaxCodeBoostScriptBytes : kMaxCodeBoostCssBytes;
      if (size > limit) problems.File(file.path, "is larger than " + std::to_string(limit / 1024) + " KB");
      if (binary) problems.File(file.path, "is a compiled program");
      return;
    }
    case CodeKind::kScript:
    case CodeKind::kHook: {
      const std::optional<std::string> expected = kind == CodeKind::kHook ? HookPath(id) : std::optional<std::string>(id);
      if (expected && file.path != *expected) problems.File(file.path, "is not the file of " + Quoted(id));
      if (size > kMaxScriptBytes) problems.File(file.path, "is larger than " + std::to_string(kMaxScriptBytes / (1024 * 1024)) + " MB");
      return;
    }
  }
}

// Files that would be one on a file system that ignores case, a file that is also a folder, and a path listed twice. `files` is sorted by path, and every path
// has passed CheckCodePath.
void CheckCollisions(const std::vector<const CodeFileInput*>& files, Problems& problems) {
  // The tree the paths make, a node for each folder and file, found by its parent and the caseless key of its name. The top is node 0.
  struct Node {
    std::string_view name;  // as it was first spelled
    bool file = false;
    bool reported = false;
  };
  std::vector<Node> nodes(1);
  std::map<std::pair<size_t, std::string>, size_t> children;
  for (const CodeFileInput* file : files) {
    const std::string_view path = file->path;
    const std::vector<std::string_view> parts = Parts(path);
    size_t parent = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
      const bool is_file = i + 1 == parts.size();
      const auto [found, added] = children.try_emplace({parent, CaselessKey(parts[i]).value_or(std::string(parts[i]))}, nodes.size());
      parent = found->second;
      if (added) {
        nodes.push_back({parts[i], is_file});
        continue;
      }
      Node& other = nodes[found->second];
      // The path down to here; the folders above are spelled alike, or the walk would have stopped at them.
      const size_t end = static_cast<size_t>(parts[i].data() + parts[i].size() - path.data());
      std::string what;
      if (other.name != parts[i]) {
        what = "differs only by case from " + Quoted(std::string(path.substr(0, end - parts[i].size())) + std::string(other.name));
      } else if (is_file && other.file) {
        what = "is listed twice";
      } else if (is_file != other.file) {
        what = "is both a file and a folder";
      } else {
        continue;  // the same folder again
      }
      if (!other.reported) problems.File(path.substr(0, end), what);
      other.reported = true;
      break;
    }
  }
}

// `sorted` are the files of `input` whose paths are good, by path.
void CheckFiles(const CodeItemInput& input, const std::vector<const CodeFileInput*>& sorted, Problems& problems) {
  const std::string name(CodeKindName(input.kind));
  if (input.files.empty()) {
    problems.Add(CodeProblemArea::kFiles, "the " + name + " has no files");
    return;
  }
  for (const CodeFileInput* file : sorted) CheckFile(input.kind, input.id, *file, problems);
  CheckCollisions(sorted, problems);
  const auto holds = [&](std::string_view path) {
    return std::any_of(sorted.begin(), sorted.end(), [&](const CodeFileInput* f) { return f->path == path; });
  };
  switch (input.kind) {
    case CodeKind::kMod: {
      if (!holds(kModManifest)) problems.Add(CodeProblemArea::kFiles, "the mod has no manifest.json");
      uint64_t left = kMaxModBytes;
      for (const CodeFileInput* file : sorted) {
        if (SizeOf(*file) > left) {
          problems.Add(CodeProblemArea::kFiles, "the mod is larger than " + std::to_string(kMaxModBytes / (1024 * 1024)) + " MB");
          break;
        }
        left -= SizeOf(*file);
      }
      return;
    }
    case CodeKind::kBoost:
      if (std::none_of(kBoostCode.begin(), kBoostCode.end(), holds)) {
        problems.Add(CodeProblemArea::kFiles, "the boost has no script.js, style.css or zap.css");
      }
      return;
    case CodeKind::kScript:
    case CodeKind::kHook:
      if (input.files.size() != 1) problems.Add(CodeProblemArea::kFiles, "a " + name + " is one file");
      return;
  }
}

bool HasNonAscii(std::string_view text) {
  return std::any_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
}

// Why `pattern` is not a host permission or a content-script match that Chromium reads, or empty. A pattern that fails here is dropped by Chromium without a word,
// so two that differ in how they fail could never be told apart by their text: they are refused instead. The scheme is in small letters and one Chromium grants,
// the host is a name in ASCII (an international name in its xn-- form; an IP address in [ ] is refused, as Chromium's rules for it are long), a `*` stands for a
// whole host or a leading "*.", a port is a number or `*` and only for a scheme that has hosts, and the path is there (https://example.test is ignored,
// https://example.test/* is a grant). A file pattern is read in one form only, file:///<path>.
std::string CheckUrlPattern(std::string_view pattern) {
  if (pattern == "<all_urls>") return std::string();
  const size_t scheme_end = pattern.find("://");
  if (scheme_end == std::string_view::npos) return "is not a pattern: write <scheme>://<host>/<path>, or <all_urls>";
  const std::string_view scheme = pattern.substr(0, scheme_end);
  constexpr std::array<std::string_view, 7> kSchemes = {"*", "http", "https", "ftp", "ws", "wss", "file"};
  if (std::find(kSchemes.begin(), kSchemes.end(), scheme) == kSchemes.end()) {
    return "has a scheme Chromium does not read here: use http, https, ftp, ws, wss, file or *, in small letters";
  }
  const std::string_view rest = pattern.substr(scheme_end + 3);
  if (scheme == "file") return rest.starts_with('/') ? std::string() : "is a file pattern Crescent does not read: write file:///path/* with three slashes and no host";
  const size_t slash = rest.find('/');
  if (slash == std::string_view::npos) return "has no path, and Chromium ignores a pattern without one: end it with /*";
  const std::string_view authority = rest.substr(0, slash);
  if (HasNonAscii(authority)) {
    return "has a host that is not ASCII: write its xn-- form (the name in punycode)";
  }
  if (authority.find_first_of("[]") != std::string_view::npos) return "has an IP address in [ ] as its host, which Crescent does not take: write a host name";
  std::string_view host = authority;
  std::string_view port;
  const size_t colon = authority.find(':');
  if (colon != std::string_view::npos) {
    host = authority.substr(0, colon);
    port = authority.substr(colon + 1);
    if (port.empty()) return "has a : and no port";
    if (scheme == "*") return "has a port, and a pattern for every scheme cannot: write http, https, ftp, ws or wss";
  }
  std::string_view name = host;
  if (name == "*") name = std::string_view();
  if (name.starts_with("*.")) name.remove_prefix(2);
  if (host != "*" && name.empty()) return "has no host";
  if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") != std::string_view::npos) {
    return name.find('*') != std::string_view::npos ? "has a * that is not the whole host or a leading *." : "has a character a host cannot hold";
  }
  if (name.starts_with('.') || name.find("..") != std::string_view::npos) return "has an empty part in its host";
  if (!port.empty() && port != "*") {
    const std::string_view bad_port = "has a port that is not a number up to 65535 or *";
    if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string_view::npos) return std::string(bad_port);
    unsigned number = 0;
    for (const char digit : port) number = number * 10 + static_cast<unsigned>(digit - '0');
    if (number > 65535) return std::string(bad_port);
  }
  return std::string();
}

enum class ListKind { kPlain, kSites, kPatterns };

// One list of permissions or sites: its size, then each thing in it. A site is refused by name when it holds a character that shows nothing; a pattern when
// Chromium would not read it.
void CheckList(const std::vector<std::string>& list, std::string_view name, CodeProblemArea area, Problems& problems, ListKind kind = ListKind::kPlain) {
  const std::string what = Quoted(name);
  if (list.size() > kMaxCodeListItems) {
    problems.Add(area, what + " has more than " + std::to_string(kMaxCodeListItems) + " entries");
    return;
  }
  for (const std::string& item : list) {
    if (item.empty()) {
      problems.Add(area, what + " has an empty entry");
    } else if (item.size() > kMaxCodeListItemBytes) {
      problems.Add(area, what + " has an entry longer than " + std::to_string(kMaxCodeListItemBytes) + " bytes");
    } else if (const std::optional<uint32_t> hidden = kind == ListKind::kSites ? FirstDefaultIgnorable(item) : std::nullopt) {
      problems.Add(area, what + " has an entry that holds an invisible character, " + CodePointName(*hidden) + ": " + Quoted(item));
    } else if (HasForbiddenRowCharacter(item)) {  // also text that is not UTF-8
      problems.Add(area, what + " has an entry with a control or invisible character, " + Quoted(item));
    } else if (kind == ListKind::kSites && HasNonAscii(item)) {
      problems.Add(area, what + " has an entry with a host that is not ASCII: write its xn-- form (the name in punycode): " + Quoted(item));
    } else if (kind == ListKind::kPatterns) {
      if (const std::string why = CheckUrlPattern(item); !why.empty()) problems.Add(area, what + " entry " + Quoted(item) + " " + why);
    }
  }
}

void CheckMatch(const CodeItemInput& input, Problems& problems) {
  if (input.kind != CodeKind::kBoost) {
    if (input.match) problems.Add(CodeProblemArea::kMatch, "only a boost says which sites it runs on");
    return;
  }
  if (!input.match) {
    problems.Add(CodeProblemArea::kMatch, "the boost does not say which sites it runs on");
    return;
  }
  const BoostMatch& match = *input.match;
  if (match.sites.empty()) problems.Add(CodeProblemArea::kMatch, "the boost names no site");
  for (const MatchList& list : kMatchLists) {
    CheckList(match.*list.list, list.name, CodeProblemArea::kMatch, problems, list.list == &BoostMatch::sites ? ListKind::kSites : ListKind::kPlain);
  }
  for (const MatchWord& word : kMatchWords) {
    const std::string& value = match.*word.word;
    if (value.empty() || std::find(word.allowed.begin(), word.allowed.end(), value) == word.allowed.end()) {
      problems.Add(CodeProblemArea::kMatch, Quoted(word.name) + " cannot be " + Quoted(value));
    }
  }
}

// The declarations of a mod's content_scripts.
void CheckContentScripts(const std::vector<ContentScript>& scripts, Problems& problems) {
  const CodeProblemArea area = CodeProblemArea::kPermissions;
  if (scripts.size() > kMaxContentScripts) {
    problems.Add(area, "“content_scripts” has more than " + std::to_string(kMaxContentScripts) + " entries");
    return;
  }
  for (const ContentScript& script : scripts) {
    if (script.matches.empty()) problems.Add(area, "a content script names no pattern in “matches”");
    CheckList(script.matches, "content_scripts matches", area, problems, ListKind::kPatterns);
    CheckList(script.exclude_matches, "content_scripts exclude_matches", area, problems, ListKind::kPatterns);
    CheckList(script.include_globs, "content_scripts include_globs", area, problems);
    CheckList(script.exclude_globs, "content_scripts exclude_globs", area, problems);
    if (std::find(kWorlds.begin(), kWorlds.end(), script.world) == kWorlds.end()) problems.Add(area, "a content script's “world” cannot be " + Quoted(script.world));
    if (std::find(kRunAts.begin(), kRunAts.end(), script.run_at) == kRunAts.end()) problems.Add(area, "a content script's “run_at” cannot be " + Quoted(script.run_at));
  }
}

void CheckPermissions(const CodeItemInput& input, Problems& problems) {
  if (!input.permissions.content_scripts.empty()) {
    if (input.kind == CodeKind::kMod) {
      CheckContentScripts(input.permissions.content_scripts, problems);
    } else {
      problems.Add(CodeProblemArea::kPermissions, "a " + std::string(CodeKindName(input.kind)) + " has no “content_scripts”");
    }
  }
  for (const PermissionList& list : kPermissionLists) {
    const std::vector<std::string>& items = input.permissions.*list.list;
    if (items.empty()) continue;
    if (!KindHasList(input.kind, list.name)) {
      problems.Add(CodeProblemArea::kPermissions, "a " + std::string(CodeKindName(input.kind)) + " has no " + Quoted(list.name) + " permissions");
      continue;
    }
    const bool grants = list.list == &CodePermissions::hosts || list.list == &CodePermissions::optional_hosts;
    CheckList(items, list.name, CodeProblemArea::kPermissions, problems, grants ? ListKind::kPatterns : ListKind::kPlain);
  }
}

void SortUnique(std::vector<std::string>& list) {
  std::sort(list.begin(), list.end());  // std::string compares bytes as unsigned
  list.erase(std::unique(list.begin(), list.end()), list.end());
}

// ---- The manifest as a value ----

Value Strings(const std::vector<std::string>& list) {
  Value out = Value::MakeArray();
  for (const std::string& item : list) out.Append(Value::MakeString(item));
  return out;
}

Value ContentScriptValue(const ContentScript& script) {
  Value out = Value::MakeTable();
  out.Set("matches", Strings(script.matches));
  out.Set("exclude_matches", Strings(script.exclude_matches));
  out.Set("include_globs", Strings(script.include_globs));
  out.Set("exclude_globs", Strings(script.exclude_globs));
  out.Set("all_frames", Value::MakeBool(script.all_frames));
  out.Set("match_about_blank", Value::MakeBool(script.match_about_blank));
  if (script.match_origin_as_fallback.has_value()) out.Set("match_origin_as_fallback", Value::MakeBool(*script.match_origin_as_fallback));
  out.Set("world", Value::MakeString(script.world));
  out.Set("run_at", Value::MakeString(script.run_at));
  return out;
}

// Every list sorted and repeat-free, then the declarations by their canonical text, each once.
void SortContentScripts(std::vector<ContentScript>& scripts) {
  std::vector<std::pair<std::string, ContentScript>> keyed;
  for (ContentScript& script : scripts) {
    SortUnique(script.matches);
    SortUnique(script.exclude_matches);
    SortUnique(script.include_globs);
    SortUnique(script.exclude_globs);
    std::string text = CanonicalJson(ContentScriptValue(script)).value_or(std::string());
    keyed.emplace_back(std::move(text), std::move(script));
  }
  std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  keyed.erase(std::unique(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first == b.first; }), keyed.end());
  scripts.clear();
  for (auto& entry : keyed) scripts.push_back(std::move(entry.second));
}

// A host permission as Chromium reads it (see NormalizeHostPermission).
std::string NormalizedHost(std::string_view pattern) {
  const size_t scheme_end = pattern.find("://");
  if (scheme_end == std::string_view::npos) return std::string(pattern);
  const auto lower = [](std::string_view text) {
    std::string out(text);
    for (char& c : out) {
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
  };
  const std::string scheme = lower(pattern.substr(0, scheme_end));
  const std::string_view rest = pattern.substr(scheme_end + 3);
  if (scheme == "file") return scheme + "://" + std::string(rest);  // the path of a file is part of what it names
  std::string host = lower(rest.substr(0, rest.find('/')));
  if (host.ends_with('.')) host.pop_back();
  return scheme + "://" + host + "/*";
}

// `grants` as one list: each in its normal form, sorted, once.
std::vector<std::string> NormalizedHosts(const std::vector<std::string>& grants) {
  std::vector<std::string> out;
  out.reserve(grants.size());
  for (const std::string& grant : grants) out.push_back(NormalizedHost(grant));
  SortUnique(out);
  return out;
}

Value PermissionsValue(CodeKind kind, const CodePermissions& permissions) {
  Value out = Value::MakeTable();
  for (const PermissionList& list : kPermissionLists) {
    if (!KindHasList(kind, list.name)) continue;
    const std::vector<std::string>& items = permissions.*list.list;
    if (AlwaysWritten(list.name) || !items.empty()) out.Set(list.name, Strings(items));
  }
  if (kind == CodeKind::kMod && !permissions.content_scripts.empty()) {
    Value scripts = Value::MakeArray();
    for (const ContentScript& script : permissions.content_scripts) scripts.Append(ContentScriptValue(script));
    out.Set("content_scripts", std::move(scripts));
  }
  return out;
}

Value ManifestValue(const CodeItem& item) {
  Value files = Value::MakeArray();
  for (const CodeFile& file : item.files) {
    Value entry = Value::MakeTable();
    entry.Set("path", Value::MakeString(file.path));
    entry.Set("sha256", Value::MakeString(file.sha256));
    entry.Set("bytes", Value::MakeInteger(static_cast<int64_t>(file.bytes)));
    entry.Set("exec", Value::MakeBool(file.exec));
    files.Append(std::move(entry));
  }
  Value match = Value::MakeNull();
  if (item.match) {
    match = Value::MakeTable();
    for (const MatchList& list : kMatchLists) match.Set(list.name, Strings((*item.match).*list.list));
    for (const MatchWord& word : kMatchWords) match.Set(word.name, Value::MakeString((*item.match).*word.word));
    match.Set("http", Value::MakeBool(item.match->http));
  }
  Value out = Value::MakeTable();
  out.Set("v", Value::MakeInteger(kCodeItemVersion));
  out.Set("kind", Value::MakeString(std::string(CodeKindName(item.kind))));
  out.Set("id", Value::MakeString(item.id));
  out.Set("files", std::move(files));
  out.Set("match", std::move(match));
  out.Set("permissions", PermissionsValue(item.kind, item.permissions));
  return out;
}

// ---- Reading a manifest ----

const std::string* StringAt(const Value& table, std::string_view key) {
  const Value* value = table.Find(key);
  return value && value->IsString() ? &value->string_value() : nullptr;
}

bool ReadStrings(const Value* value, std::vector<std::string>& out) {
  if (!value || !value->IsArray()) return false;
  for (size_t i = 0; i < value->size(); ++i) {
    if (!value->item(i).IsString()) return false;
    out.push_back(value->item(i).string_value());
  }
  return true;
}

// The manifest's members as BuildCodeItem takes them. What is missing or of another type is the reason; a member too many is found by comparing the texts.
std::string ReadManifest(const Value& root, CodeItemInput& out) {
  if (!root.IsTable()) return "it is not an object";
  const Value* version = root.Find("v");
  if (!version || !version->IsInteger()) return "\"v\" is missing";
  if (version->integer_value() != kCodeItemVersion) return "it is of a version this Crescent does not know";
  const std::string* kind_name = StringAt(root, "kind");
  const std::optional<CodeKind> kind = kind_name ? CodeKindFromName(*kind_name) : std::nullopt;
  if (!kind) return "\"kind\" is not a kind this Crescent knows";
  out.kind = *kind;
  const std::string* id = StringAt(root, "id");
  if (!id) return "\"id\" is missing";
  out.id = *id;
  const Value* files = root.Find("files");
  if (!files || !files->IsArray()) return "\"files\" is not a list";
  if (files->size() > kMaxModFiles) return "it lists too many files";
  for (size_t i = 0; i < files->size(); ++i) {
    const Value& entry = files->item(i);
    if (!entry.IsTable()) return "a file is not an object";
    const std::string* path = StringAt(entry, "path");
    const std::string* sha256 = StringAt(entry, "sha256");
    const Value* bytes = entry.Find("bytes");
    const Value* exec = entry.Find("exec");
    if (!path || !sha256 || !bytes || !bytes->IsInteger() || bytes->integer_value() < 0 || !exec || !exec->IsBool()) return "a file lacks a member";
    CodeFileInput file;
    file.path = *path;
    file.sha256 = *sha256;
    file.size = static_cast<uint64_t>(bytes->integer_value());
    file.exec = exec->bool_value();
    out.files.push_back(std::move(file));
  }
  if (const Value* match = root.Find("match")) {  // the parser leaves a null member out
    if (!match->IsTable()) return "\"match\" is not an object";
    out.match.emplace();
    for (const MatchList& list : kMatchLists) {
      if (!ReadStrings(match->Find(list.name), (*out.match).*list.list)) return "\"match\" lacks a list";
    }
    for (const MatchWord& word : kMatchWords) {
      const std::string* text = StringAt(*match, word.name);
      if (!text) return "\"match\" lacks a word";
      (*out.match).*word.word = *text;
    }
    const Value* http = match->Find("http");
    if (!http || !http->IsBool()) return "\"match\" lacks \"http\"";
    out.match->http = http->bool_value();
  }
  const Value* permissions = root.Find("permissions");
  if (!permissions || !permissions->IsTable()) return "\"permissions\" is not an object";
  for (const PermissionList& list : kPermissionLists) {
    const Value* value = permissions->Find(list.name);
    if (value && !ReadStrings(value, out.permissions.*list.list)) return "a permission list is not a list of text";
  }
  if (const Value* scripts = permissions->Find("content_scripts")) {
    if (!scripts->IsArray()) return "\"content_scripts\" is not a list";
    if (scripts->size() > kMaxContentScripts) return "it lists too many content scripts";
    for (size_t i = 0; i < scripts->size(); ++i) {
      const Value& entry = scripts->item(i);
      if (!entry.IsTable()) return "a content script is not an object";
      ContentScript script;
      if (!ReadStrings(entry.Find("matches"), script.matches) || !ReadStrings(entry.Find("exclude_matches"), script.exclude_matches) ||
          !ReadStrings(entry.Find("include_globs"), script.include_globs) || !ReadStrings(entry.Find("exclude_globs"), script.exclude_globs)) {
        return "a content script lacks a list";
      }
      const std::pair<const char*, bool*> flags[] = {{"all_frames", &script.all_frames},
                                                     {"match_about_blank", &script.match_about_blank}};
      for (const auto& [name, flag] : flags) {
        const Value* value = entry.Find(name);
        if (!value || !value->IsBool()) return "a content script lacks a flag";
        *flag = value->bool_value();
      }
      if (const Value* fallback = entry.Find("match_origin_as_fallback")) {
        if (!fallback->IsBool()) return "a content script has a flag that is not true or false";
        script.match_origin_as_fallback = fallback->bool_value();
      }
      const std::string* world = StringAt(entry, "world");
      const std::string* run_at = StringAt(entry, "run_at");
      if (!world || !run_at) return "a content script lacks a word";
      script.world = *world;
      script.run_at = *run_at;
      out.permissions.content_scripts.push_back(std::move(script));
    }
  }
  return std::string();
}

// ---- What changed ----

std::vector<std::string> Without(const std::vector<std::string>& from, const std::vector<std::string>& without) {
  std::vector<std::string> out;
  std::set_difference(from.begin(), from.end(), without.begin(), without.end(), std::back_inserter(out));
  return out;
}

// `names` in words: those in `changed` first, every one of them, then the others until `most` are listed, and a count of the rest. So what changed is never
// under the count. Both lists are sorted and `changed` is part of `names`; it is null when nothing was approved, and then every name is listed.
std::string Listed(const std::vector<std::string>& names, const std::vector<std::string>* changed, size_t most, std::string_view more_of,
                   std::string (*show)(std::string_view)) {
  const size_t total = names.size();
  const size_t shown = changed ? std::max(changed->size(), std::min(total, most)) : total;
  std::string out;
  size_t written = 0;
  const auto put = [&](const std::string& name) {
    if (written != 0) out += written + 1 == shown && shown == total ? " and " : ", ";
    out += show(name);
    ++written;
  };
  if (changed) {
    for (const std::string& name : *changed) put(name);
  }
  for (const std::string& name : names) {
    if (written == shown) break;
    if (changed && std::binary_search(changed->begin(), changed->end(), name)) continue;
    put(name);
  }
  if (shown != total) out += " and " + std::to_string(total - shown) + " more " + std::string(more_of);
  return out;
}

// Whether `wide` (a path pattern) reaches every path `narrow` does, as far as plain reading can tell: `wide` is a prefix with no wildcard and a final "*", and
// `narrow` starts with that prefix. (A pattern is never covered by itself here: the callers hand over patterns the other list lacks.) Anything else is not covered, which asks again: that is the safe side.
bool PatternCovers(std::string_view wide, std::string_view narrow) {
  if (!wide.ends_with('*')) return false;
  const std::string_view prefix = wide.substr(0, wide.size() - 1);
  return prefix.find_first_of("*?[]{}\\") == std::string_view::npos && narrow.starts_with(prefix);
}

bool CoveredByAny(const std::vector<std::string>& wide, std::string_view narrow) {
  return std::any_of(wide.begin(), wide.end(), [&](const std::string& pattern) { return PatternCovers(pattern, narrow); });
}

// The sentences about a boost's match. A path pattern is a glob, so they say what is listed, not which pages a taken pattern stops matching.
std::vector<std::string> MatchChanges(const BoostMatch& before, const BoostMatch& after) {
  std::vector<std::string> out;
  const auto each = [&](std::string_view words, const std::vector<std::string>& patterns) {
    for (const std::string& pattern : patterns) out.push_back(std::string(words) + " " + Whole(pattern));
  };
  if (before.paths.empty() && !after.paths.empty()) {
    out.push_back("Now works only on paths matching " + Listed(after.paths, nullptr, 0, "paths", &Whole));
  } else {
    if (after.paths.empty() && !before.paths.empty()) out.push_back("Now works on every page of its sites");
    for (const std::string& pattern : Without(after.paths, before.paths)) {
      out.push_back((CoveredByAny(before.paths, pattern) ? "Now lists path pattern " : "Now also matches pattern ") + Whole(pattern));
    }
    each("No longer lists path pattern", Without(before.paths, after.paths));
  }
  each("Now also excludes pattern", Without(after.exclude, before.exclude));
  each("No longer lists excluded pattern", Without(before.exclude, after.exclude));
  if (before.frames != after.frames) {
    out.push_back(after.frames == "all" ? "Now works in every frame of a page" : "Now works only in a page's top frame");
  }
  if (before.world != after.world) {
    out.push_back(after.world == "main" ? "Now runs in the page's own JavaScript world" : "Now runs in a JavaScript world of its own");
  }
  if (before.run_at != after.run_at) {
    out.push_back(after.run_at == "start"  ? "Its script now runs as a page starts to load"
                  : after.run_at == "end" ? "Its script now runs as soon as a page's content is read"
                                          : "Its script now runs after a page has loaded");
  }
  if (before.http != after.http) {
    out.push_back(after.http ? "Now works on http pages too, which are not encrypted" : "No longer works on http pages");
  }
  return out;
}

// ---- A mod's content scripts ----

bool Includes(const std::vector<std::string>& wide, const std::vector<std::string>& narrow) {
  return std::includes(wide.begin(), wide.end(), narrow.begin(), narrow.end());
}

// What Chromium does with a script's frames that take their parent's origin, as content_scripts_handler.cc reads it: a written match_origin_as_fallback is its
// own mode; left out, match_about_blank gives the mode that matches about: frames.
enum class FallbackMode { kNever, kAboutFrames, kAlways };

FallbackMode EffectiveFallback(const ContentScript& script) {
  if (script.match_origin_as_fallback.has_value()) return *script.match_origin_as_fallback ? FallbackMode::kAlways : FallbackMode::kNever;
  return script.match_about_blank ? FallbackMode::kAboutFrames : FallbackMode::kNever;
}

// Whether `old` already reaches everything `now` does. Chromium's rules for frames, about:blank, the page's origin and the two worlds do not order
// cleanly (dropping one flag while keeping another can let a frame match a different address, and the page's own world and the isolated one each have what the
// other lacks), so they are not modelled: every setting must be the same, and so must the address limit. The frames that take their parent's origin are
// compared by the mode Chromium ends up with (EffectiveFallback), not by the two flags that give it. The patterns of `now` must be among those of `old`,
// and its exclusions must include all of the old ones. Anything else is a change that asks again, even a narrowing, which is the safe side. Each declaration
// is compared as a whole with each before it. With `patterns` false the patterns are left out.
bool Covers(const ContentScript& old, const ContentScript& now, bool patterns = true) {
  return (!patterns || Includes(old.matches, now.matches)) && Includes(now.exclude_matches, old.exclude_matches) && old.include_globs == now.include_globs &&
         Includes(now.exclude_globs, old.exclude_globs) && old.all_frames == now.all_frames &&
         EffectiveFallback(old) == EffectiveFallback(now) && old.world == now.world && old.run_at == now.run_at;
}

// For each declaration of `next`, whether no declaration of `approved` covers it.
std::vector<bool> Uncovered(const std::vector<ContentScript>& approved, const std::vector<ContentScript>& next) {
  std::vector<bool> out;
  out.reserve(next.size());
  for (const ContentScript& now : next) {
    out.push_back(std::none_of(approved.begin(), approved.end(), [&](const ContentScript& old) { return Covers(old, now); }));
  }
  return out;
}

size_t SharedCount(const std::vector<std::string>& a, const std::vector<std::string>& b) {
  size_t count = 0;
  for (auto x = a.begin(), y = b.begin(); x != a.end() && y != b.end();) {
    if (*x < *y) {
      ++x;
    } else if (*y < *x) {
      ++y;
    } else {
      ++count;
      ++x;
      ++y;
    }
  }
  return count;
}

// The approved declaration that shares the most patterns with `now`, or null when it shares none.
const ContentScript* PartnerOf(const std::vector<ContentScript>& approved, const ContentScript& now) {
  const ContentScript* partner = nullptr;
  size_t best = 0;
  for (const ContentScript& old : approved) {
    const size_t shared = SharedCount(old.matches, now.matches);
    if (shared > best) {
      best = shared;
      partner = &old;
    }
  }
  return partner;
}

// What `now` says differently from `old`, in sentences. Without a declaration it grew from (`real` false) `old` is a plain one that limits nothing, so what
// `now` limits is not said, only what it reaches.
void ScriptDifferences(const ContentScript& old, const ContentScript& now, bool real, std::vector<std::string>& out) {
  const std::string who = "A content script ";
  for (const std::string& pattern : Without(now.matches, old.matches)) out.push_back(who + "now also matches pattern " + Whole(pattern));
  for (const std::string& pattern : Without(old.exclude_matches, now.exclude_matches)) out.push_back(who + "no longer lists excluded pattern " + Whole(pattern));
  if (real && old.include_globs.empty() && !now.include_globs.empty()) {
    for (const std::string& pattern : now.include_globs) out.push_back(who + "now runs only where the address matches " + Whole(pattern));
  } else if (!old.include_globs.empty() && now.include_globs.empty()) {
    out.push_back(who + "no longer runs only where the address matches a pattern");
  } else if (!old.include_globs.empty()) {
    for (const std::string& pattern : Without(now.include_globs, old.include_globs)) out.push_back(who + "now also runs where the address matches " + Whole(pattern));
    for (const std::string& pattern : Without(old.include_globs, now.include_globs)) out.push_back(who + "no longer runs where the address matches " + Whole(pattern));
  }
  for (const std::string& pattern : Without(old.exclude_globs, now.exclude_globs)) out.push_back(who + "no longer skips addresses matching " + Whole(pattern));
  if (now.all_frames != old.all_frames) {
    out.push_back(who + (now.all_frames ? "now also runs in frames inside pages it matches" : "now runs only in the top frame of a page"));
  }
  const FallbackMode was = EffectiveFallback(old);
  const FallbackMode is = EffectiveFallback(now);
  if (was != is) {
    if (is == FallbackMode::kAlways) {
      out.push_back(who + "now also runs in frames that take their parent page's origin");
    } else if (was == FallbackMode::kAlways) {
      out.push_back(who + "no longer runs in frames that take their parent page's origin");
    } else {
      out.push_back(who + (is == FallbackMode::kAboutFrames ? "now also runs in about:blank frames" : "no longer runs in about:blank frames"));
    }
  }
  if (now.world != old.world) {
    out.push_back(who + (now.world == "main" ? "now runs in the page's own JavaScript world" : "now runs in a JavaScript world of its own"));
  }
  if (now.run_at != old.run_at) {
    out.push_back(who + (now.run_at == "start" ? "now runs as a page starts to load" : now.run_at == "end" ? "now runs as soon as a page's content is read" : "now runs after a page has loaded"));
  }
}

// The sentences for every declaration of `next` that `approved` does not cover, each against the declaration that shares the most patterns with it (against
// a plain one when there is none), each sentence once.
std::vector<std::string> ScriptChanges(const std::vector<ContentScript>& approved, const std::vector<ContentScript>& next, const std::vector<bool>& uncovered) {
  std::vector<std::string> out;
  const ContentScript plain;
  std::set<std::string> seen;
  for (size_t i = 0; i < next.size(); ++i) {
    if (!uncovered[i]) continue;
    const ContentScript* partner = PartnerOf(approved, next[i]);
    std::vector<std::string> sentences;
    ScriptDifferences(partner ? *partner : plain, next[i], partner != nullptr, sentences);
    for (std::string& sentence : sentences) {
      if (seen.insert(sentence).second) out.push_back(std::move(sentence));
    }
  }
  return out;
}

// A host grant's entries of `after` whose normal form `before` lacks, as written, in the order of `after`.
std::vector<std::string> HostsGained(const std::vector<std::string>& before, const std::vector<std::string>& after) {
  const std::vector<std::string> known = NormalizedHosts(before);
  std::vector<std::string> out;
  for (const std::string& host : after) {
    if (!std::binary_search(known.begin(), known.end(), NormalizedHost(host))) out.push_back(host);
  }
  return out;
}

// ---- What the prompt says ----

// "912 bytes", "1.2 KB", "14 KB", "2.5 MB": units of 1024, one decimal under ten.
std::string SizeText(uint64_t bytes) {
  if (bytes < 1024) return std::to_string(bytes) + (bytes == 1 ? " byte" : " bytes");
  const bool mega = bytes >= 1024u * 1024u;
  const uint64_t unit = mega ? 1024u * 1024u : 1024u;
  const uint64_t tenths = (bytes * 10 + unit / 2) / unit;
  const std::string number = tenths < 100 ? std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) : std::to_string((bytes + unit / 2) / unit);
  return number + (mega ? " MB" : " KB");
}

std::string HostsOf(std::string_view site) { return site.starts_with("*.") ? Whole(site.substr(2)) + " and its subdomains" : Whole(site); }

// A host permission or a content-script match as the prompt says it: whom it reaches in words, then the whole pattern. A pattern that can cover local files
// says so: Chromium reads them only where the person has turned file access on for the mod.
std::string PatternSentence(std::string_view pattern, bool content_script) {
  const std::string data = content_script ? "Run its scripts inside pages on " : "Read and change your data on ";
  const std::string files = std::string(content_script ? "Run its scripts inside files on this computer" : "Read and change files on this computer") +
                            " if file access is turned on for it";
  const std::string whole = " (" + Whole(pattern) + ")";
  if (pattern == "<all_urls>") {
    return std::string(content_script ? "Run its scripts inside pages on every website, and inside files on this computer if file access is turned on for it"
                                      : "Read and change your data on every website, and files on this computer if file access is turned on for it") +
           whole;
  }
  const size_t scheme_end = pattern.find("://");
  if (scheme_end == std::string_view::npos) return data + Whole(pattern) + whole;
  if (pattern.substr(0, scheme_end) == "file") return files + whole;
  const std::string_view rest = pattern.substr(scheme_end + 3);
  const std::string_view host = rest.substr(0, rest.find('/'));
  return data + (host == "*" ? std::string("every website") : HostsOf(host)) + whole;
}

// What a declaration adds to each of its patterns' lines: where and how its scripts run.
std::string ScriptOptions(const ContentScript& script, bool name_world) {
  const std::vector<std::string> none;
  std::string out;
  if (script.all_frames) out += ", in every frame";
  const FallbackMode fallback = EffectiveFallback(script);
  if (fallback == FallbackMode::kAboutFrames) out += ", in about:blank frames too";
  if (fallback == FallbackMode::kAlways) out += ", in frames that take their parent page's origin";
  if (script.world == "main") {
    out += ", in the page's own JavaScript world";
  } else if (name_world) {
    out += ", in a JavaScript world of its own";
  }
  if (script.run_at == "start") out += ", as a page starts to load";
  if (script.run_at == "end") out += ", as soon as a page's content is read";
  if (!script.exclude_matches.empty()) out += ", not on " + Listed(script.exclude_matches, &none, 3, "patterns", &Whole);
  if (!script.include_globs.empty()) out += ", only where the address matches " + Listed(script.include_globs, &none, 3, "patterns", &Whole);
  if (!script.exclude_globs.empty()) out += ", not where the address matches " + Listed(script.exclude_globs, &none, 3, "patterns", &Whole);
  return out;
}

// One of the permissions whose sentence names the history hosts.
bool IsHistoryPermission(std::string_view name) {
  return std::any_of(std::begin(kCrescentPermissions), std::end(kCrescentPermissions), [&](const CrescentPermission& p) { return p.name == name && p.needs_sites; });
}

bool HoldsHistoryPermission(const CodePermissions& permissions) {
  return std::any_of(permissions.crescent.begin(), permissions.crescent.end(), IsHistoryPermission) ||
         std::any_of(permissions.optional.begin(), permissions.optional.end(), IsHistoryPermission);
}

// A history permission may ask about a site it could not before: a new named site, or no named site left, which leaves the choice open.
bool HistoryWidened(const CodePermissions& before, const CodePermissions& after) {
  if (!Without(after.history_hosts, before.history_hosts).empty()) return true;
  return after.history_hosts.empty() && !before.history_hosts.empty() && HoldsHistoryPermission(after);
}

// What an optional declaration's line ends with.
constexpr std::string_view kLater = ", may ask for later";

void Ask(std::vector<CodeAsk>& out, CodeAskKind kind, const std::string& name, std::string text, bool later = false, bool is_new = false) {
  if (later) text += kLater;
  out.push_back({kind, name, std::move(text), is_new, later});
}

bool Has(const std::vector<std::string>& sorted, const std::string& name) { return std::binary_search(sorted.begin(), sorted.end(), name); }

// The chrome.crescent permissions of one list, in the table's order, then the ones this Crescent does not know. `gained` is what the list gained, or null when
// there is nothing approved; `widened` is a history permission that may now ask about more sites.
void CrescentAsks(const std::vector<std::string>& held, const std::vector<std::string>& history_hosts, const std::vector<std::string>* history_gained,
                  const std::vector<std::string>* gained, bool widened, bool later, std::vector<CodeAsk>& out) {
  const std::string where = history_hosts.empty() ? std::string("a site you choose") : Listed(history_hosts, history_gained, 5, "sites", &Whole);
  const auto is_new = [&](const std::string& name) { return gained && (Has(*gained, name) || (widened && IsHistoryPermission(name))); };
  for (const CrescentPermission& permission : kCrescentPermissions) {
    if (std::find(held.begin(), held.end(), permission.name) == held.end()) continue;
    std::string text(permission.sentence);
    if (const size_t at = text.find("%s"); at != std::string::npos) text.replace(at, 2, where);
    Ask(out, CodeAskKind::kCrescent, std::string(permission.name), std::move(text), later, is_new(std::string(permission.name)));
  }
  for (const std::string& name : held) {
    const bool known = std::any_of(std::begin(kCrescentPermissions), std::end(kCrescentPermissions), [&](const CrescentPermission& p) { return p.name == name; });
    if (!known) Ask(out, CodeAskKind::kCrescent, name, "Use " + QuotedWhole(name) + ", which this Crescent does not know", later, is_new(name));
  }
}

// `gained` is what the list gained, or null when there is nothing approved.
void BrowserAsks(const std::vector<std::string>& held, const std::vector<std::string>* gained, bool later, std::vector<CodeAsk>& out) {
  for (const std::string& name : held) {
    // "crescent" lets a mod use chrome.crescent at all, and its own permissions say what it does: it is a line of its own only when a later version adds it.
    const bool fresh = gained && Has(*gained, name);
    if (name == "crescent" && !fresh) continue;
    // A permission a mod may hold has its own sentence (mod_permissions.h); any other (a hook's, or one a newer Crescent allows) is said by its name.
    const ChromiumPermission* known = FindChromiumPermission(name);
    Ask(out, CodeAskKind::kBrowser, name, known ? std::string(known->sentence) : "Browser permission: " + Whole(name), later, fresh);
  }
}

bool HasScript(const CodeItem& item) {
  return std::any_of(item.files.begin(), item.files.end(), [](const CodeFile& f) { return f.path == kBoostScript; });
}

// The lines about where and how an item runs, a few at most.
void ScopeAsks(const CodeItem& item, std::vector<CodeAsk>& out) {
  if (item.match) {
    if (HasScript(item)) Ask(out, CodeAskKind::kScope, "script", "Run its script inside those pages, where you are signed in");
    if (HasScript(item) && item.match->run_at == "start") Ask(out, CodeAskKind::kScope, "start", "Run its script before the page's own scripts");
    if (item.match->frames == "all") Ask(out, CodeAskKind::kScope, "frames", "Work in every frame of those pages");
    if (item.match->world == "main") Ask(out, CodeAskKind::kScope, "world", "Run in the page's own JavaScript world");
    if (item.match->http) Ask(out, CodeAskKind::kScope, "http", "Work on http pages too, which are not encrypted");
  }
  if (item.kind == CodeKind::kScript) Ask(out, CodeAskKind::kScope, "run", "Run on this computer as you, with your files and network");
  if (item.kind == CodeKind::kHook) {
    const std::string event = item.id.substr(0, item.id.find(".d."));
    Ask(out, CodeAskKind::kScope, "run", "Run on this computer as you, with your files and network, at every " + PrintableCodeText(event) + " event");
  }
}

// Everything an item declares, one line for each declaration, the new ones first. With `approved` (and `change` from comparing it with the item) what it lacks is
// marked new from the lists of what changed, so no list is looked through again.
std::vector<CodeAsk> AsksOf(const CodeItem& item, const CodeItem* approved, const CodeChange* change) {
  std::vector<CodeAsk> out;
  const CodePermissions& permissions = item.permissions;
  if (item.match) {
    for (const std::string& site : item.match->sites) Ask(out, CodeAskKind::kSite, site, "Work on pages of " + HostsOf(site), false, change && Has(change->match_added.sites, site));
  }
  const size_t scope_from = out.size();
  ScopeAsks(item, out);
  if (approved) {
    std::vector<CodeAsk> held;
    ScopeAsks(*approved, held);
    for (size_t i = scope_from; i < out.size(); ++i) {
      out[i].is_new = std::none_of(held.begin(), held.end(), [&](const CodeAsk& old) { return old.name == out[i].name; });
    }
  }
  const bool widened = approved && HistoryWidened(approved->permissions, permissions);
  const std::vector<std::string>* history = change ? &change->gained.history_hosts : nullptr;
  CrescentAsks(permissions.crescent, permissions.history_hosts, history, change ? &change->gained.crescent : nullptr, widened, false, out);
  for (const std::string& pattern : permissions.hosts) {
    Ask(out, CodeAskKind::kHost, pattern, PatternSentence(pattern, false), false, change && Has(change->gained.hosts, pattern));
  }
  const std::vector<bool> uncovered = approved ? Uncovered(approved->permissions.content_scripts, permissions.content_scripts) : std::vector<bool>();
  for (size_t i = 0; i < permissions.content_scripts.size(); ++i) {
    const ContentScript& script = permissions.content_scripts[i];
    // A line that is new names the world its script runs in, whichever it is; the lines that are not new say what they said before.
    const std::string options = ScriptOptions(script, false);
    const std::string new_options = ScriptOptions(script, true);
    // A declaration that reaches further than every one before it: when it differs from one of them only in its patterns, the new patterns are the new lines,
    // and otherwise every line is, as all of them are reached in a way that was not.
    const std::vector<std::string>* known = nullptr;
    if (approved && uncovered[i]) {
      const std::vector<ContentScript>& before_scripts = approved->permissions.content_scripts;
      const auto same_but_patterns = std::find_if(before_scripts.begin(), before_scripts.end(), [&](const ContentScript& old) { return Covers(old, script, false); });
      if (same_but_patterns != before_scripts.end()) known = &same_but_patterns->matches;
    }
    for (const std::string& pattern : script.matches) {
      const bool fresh = approved && uncovered[i] && (!known || !Has(*known, pattern));
      Ask(out, CodeAskKind::kMatch, pattern, PatternSentence(pattern, true) + (fresh ? new_options : options), false, fresh);
    }
  }
  BrowserAsks(permissions.chrome, change ? &change->gained.chrome : nullptr, false, out);
  for (const std::string& name : permissions.secrets) Ask(out, CodeAskKind::kSecret, name, "Use your secret " + QuotedWhole(name), false, change && Has(change->gained.secrets, name));
  if (!HoldsHistoryPermission(permissions)) {
    const bool had_permission = approved && HoldsHistoryPermission(approved->permissions);
    for (const std::string& host : permissions.history_hosts) {
      Ask(out, CodeAskKind::kHistory, host, "Ask about your history on " + Whole(host), false, change && (had_permission || Has(change->gained.history_hosts, host)));
    }
  }
  CrescentAsks(permissions.optional, permissions.history_hosts, history, change ? &change->gained.optional : nullptr, widened, true, out);
  BrowserAsks(permissions.optional_chrome, change ? &change->gained.optional_chrome : nullptr, true, out);
  for (const std::string& pattern : permissions.optional_hosts) {
    Ask(out, CodeAskKind::kHost, pattern, PatternSentence(pattern, false), true, change && Has(change->gained.optional_hosts, pattern));
  }
  std::stable_partition(out.begin(), out.end(), [](const CodeAsk& ask) { return ask.is_new; });
  return out;
}

// A declaration that was taken away, for the list of what is no longer asked. A site or a pattern may still be reached through another one that stays, so its
// line says only that it is no longer listed.
CodeAsk Dropped(CodeAsk ask) {
  if (ask.kind == CodeAskKind::kHost) ask.text = std::string(ask.later ? "No longer lists optional site permission " : "No longer lists site permission ") + Whole(ask.name);
  if (ask.kind == CodeAskKind::kMatch) ask.text = "No longer lists content script pattern " + Whole(ask.name);
  if (ask.kind == CodeAskKind::kSite) ask.text = "No longer lists site " + Whole(ask.name);
  return ask;
}

// What `approved` declared and `next` does not, built from what `change` took away. A declaration that only moved between the required and the optional list is
// not dropped.
std::vector<CodeAsk> DroppedAsks(const CodeItem& approved, const CodeItem& next, const CodeChange& change) {
  std::vector<CodeAsk> raw;
  const CodePermissions& before = approved.permissions;
  const CodePermissions& after = next.permissions;
  const CodePermissions& lost = change.lost;
  for (const std::string& site : change.match_removed.sites) Ask(raw, CodeAskKind::kSite, site, std::string());
  std::vector<CodeAsk> held, now;
  ScopeAsks(approved, held);
  ScopeAsks(next, now);
  for (CodeAsk& ask : held) {
    if (std::none_of(now.begin(), now.end(), [&](const CodeAsk& other) { return other.name == ask.name; })) raw.push_back(std::move(ask));
  }
  CrescentAsks(Without(lost.crescent, after.optional), before.history_hosts, nullptr, nullptr, false, false, raw);
  const std::vector<std::string> optional_hosts = NormalizedHosts(after.optional_hosts);
  const std::vector<std::string> required_hosts = NormalizedHosts(after.hosts);
  for (const std::string& pattern : lost.hosts) {
    if (!Has(optional_hosts, NormalizedHost(pattern))) Ask(raw, CodeAskKind::kHost, pattern, std::string());
  }
  std::vector<std::string> remaining;
  for (const ContentScript& script : after.content_scripts) remaining.insert(remaining.end(), script.matches.begin(), script.matches.end());
  SortUnique(remaining);
  std::vector<std::string> gone;
  for (const ContentScript& script : lost.content_scripts) gone.insert(gone.end(), script.matches.begin(), script.matches.end());
  SortUnique(gone);
  for (const std::string& pattern : gone) {
    if (!Has(remaining, pattern)) Ask(raw, CodeAskKind::kMatch, pattern, std::string());
  }
  BrowserAsks(Without(lost.chrome, after.optional_chrome), nullptr, false, raw);
  for (const std::string& name : lost.secrets) Ask(raw, CodeAskKind::kSecret, name, "Use your secret " + QuotedWhole(name));
  // A history site that stays under a permission has no line of its own, one that was a line or still is, is told here.
  if (!HoldsHistoryPermission(before) || HoldsHistoryPermission(after)) {
    for (const std::string& host : lost.history_hosts) Ask(raw, CodeAskKind::kHistory, host, "Ask about your history on " + Whole(host));
  }
  CrescentAsks(Without(lost.optional, after.crescent), before.history_hosts, nullptr, nullptr, false, true, raw);
  BrowserAsks(Without(lost.optional_chrome, after.chrome), nullptr, true, raw);
  for (const std::string& pattern : lost.optional_hosts) {
    if (!Has(required_hosts, NormalizedHost(pattern))) Ask(raw, CodeAskKind::kHost, pattern, std::string(), true);
  }
  std::vector<CodeAsk> out;
  for (CodeAsk& ask : raw) out.push_back(Dropped(std::move(ask)));
  return out;
}

// Whether what a version can do or reach grew beyond the approved one of the same key. `uncovered` is Uncovered() of the content scripts.
bool Grew(const CodeItem& approved, const CodeItem& next, const CodeChange& change, const std::vector<bool>& uncovered) {
  for (const PermissionList& list : kPermissionLists) {
    if (!(change.gained.*list.list).empty()) return true;
  }
  if (std::any_of(uncovered.begin(), uncovered.end(), [](bool value) { return value; })) return true;
  if (HistoryWidened(approved.permissions, next.permissions)) return true;
  if (approved.match && next.match) {
    const BoostMatch& before = *approved.match;
    const BoostMatch& after = *next.match;
    if (!change.match_added.sites.empty() || !change.match_removed.exclude.empty()) return true;
    if (!before.paths.empty() && (after.paths.empty() || !std::all_of(change.match_added.paths.begin(), change.match_added.paths.end(),
                                                                      [&](const std::string& path) { return CoveredByAny(before.paths, path); }))) {
      return true;
    }
    if (before.frames != after.frames && after.frames == "all") return true;
    if (before.world != after.world && after.world == "main") return true;
    if (RunAtRank(after.run_at) < RunAtRank(before.run_at)) return true;
    if (!before.http && after.http) return true;
    if (!HasScript(approved) && HasScript(next)) return true;
  }
  // A script or a hook that may now be run.
  if (next.kind != CodeKind::kScript && next.kind != CodeKind::kHook) return false;
  return std::any_of(change.files.begin(), change.files.end(), [](const CodeFileDelta& file) { return !file.old_exec && file.new_exec; });
}

std::string FileNote(const CodeFileDelta& delta) {
  const std::string program = ", runs as a program";
  if (delta.change == CodeFileDelta::Change::kRemoved) return "removed";
  if (delta.change == CodeFileDelta::Change::kAdded) return "new file, " + SizeText(delta.new_bytes) + (delta.new_exec ? program : "");
  std::string out = delta.contents ? "changed, " + SizeText(delta.old_bytes) + " to " + SizeText(delta.new_bytes) : std::string();
  if (delta.old_exec != delta.new_exec) {
    if (!out.empty()) out += ", ";
    out += delta.new_exec ? "can now run as a program" : "can no longer run as a program";
  }
  return out;
}

}  // namespace

std::string_view CodeKindName(CodeKind kind) {
  switch (kind) {
    case CodeKind::kMod: return "mod";
    case CodeKind::kBoost: return "boost";
    case CodeKind::kScript: return "script";
    case CodeKind::kHook: return "hook";
  }
  return "";
}

std::optional<CodeKind> CodeKindFromName(std::string_view name) {
  for (const CodeKind kind : {CodeKind::kMod, CodeKind::kBoost, CodeKind::kScript, CodeKind::kHook}) {
    if (name == CodeKindName(kind)) return kind;
  }
  return std::nullopt;
}

std::string PrintableCodeText(std::string_view text) { return Escaped(text, kMaxShownBytes); }

std::string WholeCodeText(std::string_view text) { return Whole(text); }

std::string ExactCodeText(std::string_view text) { return Escaped(text, std::string::npos, true); }

std::string CheckCodePath(std::string_view path) {
  if (path.empty()) return "has an empty name";
  if (path.size() > kMaxCodePathBytes) return "is longer than " + std::to_string(kMaxCodePathBytes) + " bytes";
  if (!internal::ValidUtf8(path)) return "is not valid UTF-8";
  if (const std::optional<uint32_t> hidden = FirstDefaultIgnorable(path)) return "holds an invisible character, " + CodePointName(*hidden);
  if (HasForbiddenRowCharacter(path)) return "holds a control or invisible character";
  if (path.find('\\') != std::string_view::npos) return "holds a backslash (folders are separated with /)";
  if (path.front() == '/') return "is not a relative path";
  for (const std::string_view part : Parts(path)) {
    if (part.empty()) return "has an empty part";
    if (part == "..") return "goes up with ..";
    if (part == ".") return "has a . part";
    if (part.front() == '.') return "has a name that starts with a dot";
    if (part.size() > kMaxCodeNameBytes) return "has a name longer than " + std::to_string(kMaxCodeNameBytes) + " bytes";
    if (part.find_first_of("<>:\"|?*") != std::string_view::npos) return "holds a character Windows cannot use (< > : \" | ? *)";
    if (part.back() == '.' || part.back() == ' ') return "has a name that ends in a dot or a space";
    if (IsWindowsDeviceName(part)) return "uses a name Windows keeps for a device";
  }
  if (!IsNfc(path)) return "is not in Unicode NFC form";
  return std::string();
}

bool IsHiddenCodePath(std::string_view path) {
  const std::vector<std::string_view> parts = Parts(path);
  return std::any_of(parts.begin(), parts.end(), [](std::string_view part) { return part.starts_with('.'); });
}

bool IsNativeBinary(std::string_view head) {
  // ELF, Mach-O (32 and 64 bit, either byte order) and the universal ("fat") wrappers.
  for (const std::string_view magic : {std::string_view("\x7f" "ELF", 4), std::string_view("\xfe\xed\xfa\xce", 4), std::string_view("\xce\xfa\xed\xfe", 4),
                                       std::string_view("\xfe\xed\xfa\xcf", 4), std::string_view("\xcf\xfa\xed\xfe", 4), std::string_view("\xca\xfe\xba\xbe", 4),
                                       std::string_view("\xbe\xba\xfe\xca", 4), std::string_view("\xca\xfe\xba\xbf", 4), std::string_view("\xbf\xba\xfe\xca", 4)}) {
    if (head.starts_with(magic)) return true;
  }
  // PE starts with "MZ" and a header full of zero bytes, which text never has.
  return head.starts_with("MZ") && head.substr(0, 64).find('\0') != std::string_view::npos;
}

namespace {

// Why `id` does not have the shape of one of the kind's, or empty. It bounds the id's length.
std::string CheckIdShape(CodeKind kind, std::string_view id) {
  switch (kind) {
    case CodeKind::kMod: {
      const size_t dot = id.find('.');
      if (dot != std::string_view::npos && IsName(id.substr(0, dot), "-", 32) && IsName(id.substr(dot + 1), "-", 32)) return std::string();
      return Quoted(id) + " is not a mod id: <user>.<name>, each 1 to 32 of a-z, 0-9 and -, starting with a letter or digit";
    }
    case CodeKind::kBoost:
      if (IsName(id, ".-", 64)) return std::string();
      return Quoted(id) + " is not a boost id: 1 to 64 of a-z, 0-9, . and -, starting with a letter or digit";
    case CodeKind::kScript:  // what the file system makes of the name is CheckCodeItemId's
      if (id.size() <= kMaxScriptIdBytes && id.find('/') == std::string_view::npos) return std::string();
      return Quoted(id) + " is not a script's name";
    case CodeKind::kHook:
      if (HookPath(id)) return std::string();
      return Quoted(id) + " is not a hook: <event> or <event>.d.<name>, with an event this Crescent knows";
  }
  return std::string();
}

}  // namespace

std::string CheckCodeItemId(CodeKind kind, std::string_view id) {
  // Two ids that look alike must not be two, so what shows nothing is refused by name first (an id past 512 bytes is refused by its shape).
  if (id.size() <= kMaxCodePathBytes) {
    if (const std::optional<uint32_t> hidden = FirstDefaultIgnorable(id)) return Quoted(id) + " holds an invisible character, " + CodePointName(*hidden);
  }
  if (std::string why = CheckIdShape(kind, id); !why.empty()) return why;
  // The id names a folder (mods/<id>/, superboosts/<site>/, scripts/<id>, "<kind>.<id>" in quarantine), so every system must be able to hold it, and as one
  // folder only.
  if (const std::string why = CheckCodePath(id); !why.empty()) return Quoted(id) + " " + why;
  const std::optional<std::string> small = ToNfc(CaselessKey(id).value_or(std::string()));
  if (small != id) {
    return Quoted(id) + " is not in small letters, and ids that differ only by capitals would be one folder. Rename " + Quoted(id) + " to " +
           Quoted(small.value_or(std::string()));
  }
  return std::string();
}

CodeItemResult BuildCodeItem(const CodeItemInput& input) {
  CodeItemResult result;
  Problems problems(result);
  if (std::string why = CheckCodeItemId(input.kind, input.id); !why.empty()) problems.Add(CodeProblemArea::kId, std::move(why));
  // Past the largest count any kind allows, the files are not looked at one by one.
  if (input.files.size() > kMaxModFiles) {
    problems.Add(CodeProblemArea::kFiles, "the " + std::string(CodeKindName(input.kind)) + " has " + std::to_string(input.files.size()) + " files; the limit is " +
                                              std::to_string(kMaxModFiles));
    return result;
  }
  // Each path is checked once, which looks at its length first; only good ones are sorted, split into parts and compared, so a path of any size costs no more.
  std::vector<const CodeFileInput*> sorted;
  for (const CodeFileInput& file : input.files) {
    if (const std::string why = CheckCodePath(file.path); why.empty()) {
      sorted.push_back(&file);
    } else {
      problems.File(file.path, why);
    }
  }
  std::sort(sorted.begin(), sorted.end(), [](const CodeFileInput* a, const CodeFileInput* b) { return a->path < b->path; });
  CheckFiles(input, sorted, problems);
  CheckMatch(input, problems);
  CheckPermissions(input, problems);
  if (!problems.none()) return result;

  CodeItem& item = result.item.emplace();
  item.kind = input.kind;
  item.id = input.id;
  for (const CodeFileInput* file : sorted) {
    item.files.push_back({file->path, file->bytes ? Sha256Hex(*file->bytes) : file->sha256, SizeOf(*file), file->exec});
  }
  item.match = input.match;
  if (item.match) {
    for (const MatchList& list : kMatchLists) SortUnique((*item.match).*list.list);
  }
  item.permissions = input.permissions;
  for (const PermissionList& list : kPermissionLists) SortUnique(item.permissions.*list.list);
  SortContentScripts(item.permissions.content_scripts);
  return result;
}

std::string CodeItemManifest(const CodeItem& item) { return CanonicalJson(ManifestValue(item)).value_or(std::string()); }

std::string CodeItemHash(const CodeItem& item) {
  const std::string manifest = CodeItemManifest(item);
  return manifest.empty() ? std::string() : Sha256Hex(manifest);
}

std::string CodePermissionsHash(const CodeItem& item) {
  CodePermissions permissions = item.permissions;
  permissions.hosts = NormalizedHosts(permissions.hosts);
  permissions.optional_hosts = NormalizedHosts(permissions.optional_hosts);
  const std::optional<std::string> text = CanonicalJson(PermissionsValue(item.kind, permissions));
  return text ? Sha256Hex(*text) : std::string();
}

std::string NormalizeHostPermission(std::string_view pattern) { return NormalizedHost(pattern); }

std::string CodeItemKey(const CodeItem& item) { return std::string(CodeKindName(item.kind)) + "." + item.id; }

CodeItemResult ParseCodeItem(std::string_view manifest) {
  const auto refused = [](const std::string& why) {
    CodeItemResult result;
    Problems(result).Add(CodeProblemArea::kManifest, "the manifest cannot be read: " + why);
    return result;
  };
  ParseOptions options;
  options.max_bytes = kMaxCodeManifestBytes;
  const ParseResult parsed = ParseJsonc(manifest, options);
  if (!parsed.ok) return refused(PrintableCodeText(parsed.error.message));
  CodeItemInput input;
  if (const std::string why = ReadManifest(parsed.value, input); !why.empty()) return refused(why);
  CodeItemResult result = BuildCodeItem(input);
  // The hash of the text must be the item's hash: a comment, another order, a repeat or a member too many makes another text.
  if (result.item && CodeItemManifest(*result.item) != manifest) return refused("it is not in canonical form");
  return result;
}

CodeChange CompareCodeItems(const CodeItem* approved, const CodeItem& next) {
  CodeChange change;
  if (approved && (approved->kind != next.kind || approved->id != next.id)) approved = nullptr;
  if (!approved) {
    change.first = true;
    for (const CodeFile& file : next.files) {
      change.files.push_back({CodeFileDelta::Change::kAdded, file.path, 0, file.bytes, true, false, file.exec});
    }
    return change;
  }
  change.same = CodeItemHash(*approved) == CodeItemHash(next);
  std::map<std::string, const CodeFile*> before;
  for (const CodeFile& file : approved->files) before.emplace(file.path, &file);
  for (const CodeFile& file : next.files) {
    const auto found = before.find(file.path);
    if (found == before.end()) {
      change.files.push_back({CodeFileDelta::Change::kAdded, file.path, 0, file.bytes, true, false, file.exec});
      continue;
    }
    const CodeFile& old = *found->second;
    const bool contents = old.sha256 != file.sha256 || old.bytes != file.bytes;
    if (contents || old.exec != file.exec) {
      change.files.push_back({CodeFileDelta::Change::kChanged, file.path, old.bytes, file.bytes, contents, old.exec, file.exec});
    }
    before.erase(found);
  }
  for (const auto& [path, file] : before) change.files.push_back({CodeFileDelta::Change::kRemoved, path, file->bytes, 0, true, file->exec, false});
  std::sort(change.files.begin(), change.files.end(), [](const CodeFileDelta& a, const CodeFileDelta& b) { return a.path < b.path; });

  for (const PermissionList& list : kPermissionLists) {
    change.gained.*list.list = Without(next.permissions.*list.list, approved->permissions.*list.list);
    change.lost.*list.list = Without(approved->permissions.*list.list, next.permissions.*list.list);
  }
  // Host grants are the same when Chromium reads them the same.
  change.gained.hosts = HostsGained(approved->permissions.hosts, next.permissions.hosts);
  change.lost.hosts = HostsGained(next.permissions.hosts, approved->permissions.hosts);
  change.gained.optional_hosts = HostsGained(approved->permissions.optional_hosts, next.permissions.optional_hosts);
  change.lost.optional_hosts = HostsGained(next.permissions.optional_hosts, approved->permissions.optional_hosts);
  const std::vector<ContentScript>& scripts_before = approved->permissions.content_scripts;
  const std::vector<ContentScript>& scripts_after = next.permissions.content_scripts;
  for (const ContentScript& script : scripts_after) {
    if (std::find(scripts_before.begin(), scripts_before.end(), script) == scripts_before.end()) change.gained.content_scripts.push_back(script);
  }
  for (const ContentScript& script : scripts_before) {
    if (std::find(scripts_after.begin(), scripts_after.end(), script) == scripts_after.end()) change.lost.content_scripts.push_back(script);
  }
  const std::vector<bool> uncovered = Uncovered(scripts_before, scripts_after);
  if (approved->match && next.match) {
    for (const MatchList& list : kMatchLists) {
      change.match_added.*list.delta = Without((*next.match).*list.list, (*approved->match).*list.list);
      change.match_removed.*list.delta = Without((*approved->match).*list.list, (*next.match).*list.list);
    }
    change.match_changes = MatchChanges(*approved->match, *next.match);
  }
  for (std::string& sentence : ScriptChanges(scripts_before, scripts_after, uncovered)) change.match_changes.push_back(std::move(sentence));
  change.permissions_grew = Grew(*approved, next, change, uncovered);
  return change;
}

CodePrompt DescribeCodeItem(const CodeItem* approved, const CodeItem& next) {
  const CodeChange change = CompareCodeItems(approved, next);
  if (change.first) approved = nullptr;
  CodePrompt prompt;
  switch (next.kind) {
    case CodeKind::kMod: prompt.kind_text = "A mod"; break;
    case CodeKind::kBoost: prompt.kind_text = "A SuperBoost"; break;
    case CodeKind::kScript: prompt.kind_text = "A script"; break;
    case CodeKind::kHook: prompt.kind_text = "A hook"; break;
  }
  uint64_t total = 0;
  for (const CodeFile& file : next.files) total += file.bytes;
  prompt.size_text = std::to_string(next.files.size()) + (next.files.size() == 1 ? " file, " : " files, ") + SizeText(total);
  if (next.match && HasScript(next)) {
    const std::vector<std::string>* sites = approved && approved->match ? &change.match_added.sites : nullptr;
    prompt.runs_inside = "Runs inside pages on " + Listed(next.match->sites, sites, 3, "sites", &HostsOf) + " while you are signed in there";
  }

  prompt.asks = AsksOf(next, approved, approved ? &change : nullptr);
  if (approved) prompt.no_longer = DroppedAsks(*approved, next, change);
  prompt.match_changes = change.match_changes;

  for (const CodeFileDelta& delta : change.files) {
    if (change.first) {
      prompt.files.push_back({delta.path, SizeText(delta.new_bytes) + (delta.new_exec ? ", runs as a program" : ""), std::nullopt});
    } else {
      prompt.files.push_back({delta.path, FileNote(delta), delta.change});
    }
  }
  return prompt;
}

}  // namespace crescent::config
