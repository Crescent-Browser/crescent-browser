// Copyright 2026 Crescent Authors. MIT License.
// What may leave this computer in a `.crescent-bundle` file, and the file (bundle.h).
#include <algorithm>
#include <cstdint>
#include <memory>
#include <set>
#include <utility>

#include "native/core/config/base64.h"
#include "native/core/config/bundle.h"
#include "native/core/config/bundle_internal.h"
#include "native/core/config/canonical_json.h"
#include "native/core/config/command_registry.h"
#include "native/core/config/internal.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"
#include "native/core/config/secret_scan.h"
#include "native/core/config/toml_lines.h"
#include "native/core/config/unicode_normalize.h"

namespace crescent::config {

namespace {

using namespace bundle_internal;

// ---- what must not leave ----

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string Lowered(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(), Lower);
  return out;
}
int HexDigit(char c) { return c >= '0' && c <= '9' ? c - '0' : Lower(c) >= 'a' && Lower(c) <= 'f' ? Lower(c) - 'a' + 10 : -1; }
size_t LineAt(std::string_view text, size_t pos) { return 1 + static_cast<size_t>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(pos), '\n')); }

// The first line of `text` that looks like it holds a secret. The scan reads kMaxSecretScanBytes at a time: a long text is given to it in pieces that end at a line, and the
// pieces of a line that is longer than that overlap by more than any secret it knows by its shape.
std::optional<SecretFinding> FindSecret(std::string_view text) {
  constexpr size_t kOverlap = 16 * 1024;
  size_t lines = 0;
  while (!text.empty()) {
    std::string_view piece = text.substr(0, kMaxSecretScanBytes);
    size_t next = piece.size();
    if (piece.size() < text.size()) {
      if (const size_t end = piece.rfind('\n'); end != std::string_view::npos) {
        piece = piece.substr(0, end + 1);
        next = piece.size();
      } else {
        next = piece.size() - kOverlap;
      }
    }
    if (const std::vector<SecretFinding> found = LooksLikeSecret(piece); !found.empty()) return SecretFinding{lines + found.front().line, found.front().kind};
    lines += static_cast<size_t>(std::count(piece.begin(), piece.end(), '\n'));
    text.remove_prefix(next);
  }
  return std::nullopt;
}

// Reads what starts at `at`: %41 as the byte it stands for, \u00e7 as the character (two halves of a pair as one), and anything else as it is. Adds it to `out`; how long it was.
size_t DecodeOne(std::string_view text, size_t at, std::string* out) {
  const auto hex = [&](size_t begin, size_t digits) {
    int value = 0;
    for (size_t i = begin; i < begin + digits; ++i) {
      const int digit = i < text.size() ? HexDigit(text[i]) : -1;
      if (digit < 0) return -1;
      value = value * 16 + digit;
    }
    return value;
  };
  const auto unit = [&](size_t begin) { return text.substr(begin, 2) == "\\u" ? hex(begin + 2, 4) : -1; };
  if (text[at] == '%') {
    if (const int byte = hex(at + 1, 2); byte >= 0) {
      out->push_back(static_cast<char>(byte));
      return 3;
    }
  } else if (const int first = unit(at); first >= 0) {
    const int second = first >= 0xD800 && first < 0xDC00 ? unit(at + 6) : -1;
    if (second >= 0xDC00 && second < 0xE000) {
      internal::AppendUtf8(out, static_cast<uint32_t>(0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00)));
      return 12;
    }
    if (first < 0xD800 || first >= 0xE000) {
      internal::AppendUtf8(out, static_cast<uint32_t>(first));
      return 6;
    }
  }
  out->push_back(text[at]);
  return 1;
}
std::string Decoded(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size();) i += DecodeOne(text, i, &out);
  return out;
}
// Where the byte `pos` of Decoded(text) comes from.
size_t BeforeDecoding(std::string_view text, size_t pos) {
  std::string out;
  for (size_t i = 0; i < text.size();) {
    const size_t length = DecodeOne(text, i, &out);
    if (out.size() > pos) return i;
    i += length;
  }
  return text.size();
}

// The home folder and the login name, looked for in small letters. A "+" and a space count as the same, since an address may have either for a space.
class Homes {
 public:
  explicit Homes(const std::vector<std::string>& homes) {
    for (std::string_view home : homes) {
      while (home.size() > 1 && (home.back() == '/' || home.back() == '\\')) home.remove_suffix(1);
      if (home.size() < 2) continue;
      known_ = true;
      const std::string_view login = home.substr(home.find_last_of("/\\") + 1);
      for (const auto normal : {ToNfc, ToNfd}) {
        const std::string form = normal(home).value_or(std::string(home));
        AddForms(form);
        // A name of one letter is in every text.
        if (login.size() > 1) logins_.insert(Folded(normal(login).value_or(std::string(login))));
      }
    }
  }
  bool known() const { return known_; }

  // Where the path of the home folder starts, or none.
  std::optional<size_t> Find(std::string_view text) const { return Search(text, forms_, false); }
  // Where the login name stands as a word of its own, or none.
  std::optional<size_t> FindLogin(std::string_view text) const { return Search(text, logins_, true); }

 private:
  static bool IsNameChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || static_cast<unsigned char>(c) >= 0x80; }

  // "megan-laptop" and "megan_2" hold the word "megan", and "megan2" does not.
  static bool IsWord(std::string_view text, size_t begin, size_t end) {
    const auto is_letter = [](char c) { return IsNameChar(c) && c != '-' && c != '_'; };
    return (begin == 0 || !is_letter(text[begin - 1])) && (end >= text.size() || !is_letter(text[end]));
  }

  static std::string Folded(std::string_view text) {
    std::string out = Lowered(text);
    std::replace(out.begin(), out.end(), '+', ' ');
    return out;
  }

  // In the text as it is, and with its escapes read up to three times: a part of an address may hold another address, and a JSON text an address.
  static std::optional<size_t> Search(std::string_view text, const std::set<std::string>& words, bool whole_word) {
    constexpr size_t kMostDecodings = 3;
    std::vector<std::string> layers = {std::string(text)};
    for (;;) {
      if (std::optional<size_t> found = SearchOnce(Folded(layers.back()), words, whole_word)) {
        for (size_t i = layers.size() - 1; i > 0; --i) found = BeforeDecoding(layers[i - 1], *found);
        return found;
      }
      if (layers.size() > kMostDecodings || layers.back().find_first_of("%\\") == std::string::npos) return std::nullopt;
      std::string next = Decoded(layers.back());
      if (next == layers.back()) return std::nullopt;
      layers.push_back(std::move(next));
    }
  }
  static std::optional<size_t> SearchOnce(const std::string& folded, const std::set<std::string>& words, bool whole_word) {
    std::optional<size_t> first;
    for (const std::string& word : words) {
      for (size_t at = folded.find(word); at != std::string::npos; at = folded.find(word, at + 1)) {
        // "/Users/me" is not in "/Users/megan".
        const size_t end = at + word.size();
        if (whole_word ? !IsWord(folded, at, end) : end < folded.size() && IsNameChar(folded[end])) continue;
        if (!first || at < *first) first = at;
        break;
      }
    }
    return first;
  }

  // The path as it is, in a JSON text, and as an address has it.
  void AddForms(const std::string& path) {
    std::string slashes, backslashes, forward = path;
    std::replace(forward.begin(), forward.end(), '\\', '/');
    for (const char c : path) {
      if (c == '/') slashes += "\\/";
      else slashes.push_back(c);
      if (c == '\\') backslashes += "\\\\";
      else backslashes.push_back(c);
    }
    for (const std::string& form : {path, slashes, backslashes, forward}) forms_.insert(Folded(form));
  }

  bool known_ = false;
  std::set<std::string> forms_, logins_;
};

// Why these bytes must not leave, in words that follow the name of what they are in; empty when they may.
std::string PrivateText(std::string_view text, const Homes& homes, std::string_view where) {
  const std::string start = where.empty() ? std::string() : std::string(where) + " ";
  if (const std::optional<SecretFinding> secret = FindSecret(text)) {
    return start + "line " + std::to_string(secret->line) + " looks like it holds " + SecretKindText(secret->kind);
  }
  if (const std::optional<size_t> home = homes.Find(text)) return start + "line " + std::to_string(LineAt(text, *home)) + " holds the path of your home folder";
  return std::string();
}

std::string PrivateFiles(const std::vector<BundleFile>& files, const Homes& homes) {
  for (const BundleFile& file : files) {
    if (!PrivateText(file.path, homes, "").empty()) return "the name of one of its files looks like it holds something private";
    if (std::string why = PrivateText(file.bytes, homes, PrintableCodeText(file.path)); !why.empty()) return why;
  }
  return std::string();
}

// What a person has to see beside something that can leave.
constexpr std::string_view kHasLogin = "has your login name in it";
std::vector<std::string> LoginWarnings(std::string_view id, const std::vector<BundleFile>& files, const Homes& homes) {
  std::vector<std::string> warnings;
  if (homes.FindLogin(id)) warnings.push_back("its name " + std::string(kHasLogin));
  for (const BundleFile& file : files) {
    if (homes.FindLogin(file.path)) warnings.push_back("the name of one of its files " + std::string(kHasLogin));
    if (const std::optional<size_t> at = homes.FindLogin(file.bytes)) {
      warnings.push_back(PrintableCodeText(file.path) + " line " + std::to_string(LineAt(file.bytes, *at)) + " " + std::string(kHasLogin));
    }
  }
  return warnings;
}

// ---- what is here ----

struct Candidate {
  BundleName name;                 // as it is
  std::string shown;               // the id for a row; a place when the id itself must not be shown
  std::string problem;             // why it cannot leave, whatever goes with it
  std::vector<BundleFile> files;   // theme, boost, mod
  Value value;                     // command, key
  std::vector<std::string> warnings;
  // What the last evaluation says of it.
  std::string left_out;
  std::vector<BundleFile> leaves;  // the files as they leave
  BundleView view;
  std::vector<BundleName> needs;
};

struct Found {
  std::vector<Candidate> candidates;
  size_t keys_of_one_system = 0;
};

void FindFolders(const BundleHere& here, const Homes& homes, BundleKind kind, Found* found) {
  size_t number = 0;
  for (const BundleHereFolder& folder : here.folders) {
    if (folder.kind != kind) continue;
    ++number;
    Candidate one;
    one.name = {kind, folder.id};
    one.shown = PrivateText(folder.id, homes, "").empty() ? folder.id : "folder " + std::to_string(number);
    if (one.shown != folder.id) one.problem = "its name looks like it holds something private";
    else if (!folder.problem.empty()) one.problem = "could not be read: " + Safe(folder.problem);
    one.files = kind == BundleKind::kTheme ? ThemeFilesOf(folder.files) : WithoutHidden(folder.files);
    // What is written in light.mode does not leave, so it does not count.
    const std::vector<BundleFile> leaves = kind == BundleKind::kTheme ? WithEmptyMark(one.files) : one.files;
    if (one.problem.empty()) one.problem = PrivateFiles(leaves, homes);
    if (one.problem.empty() && one.files.size() > kMaxBundleItemFiles) one.problem = "has more than " + std::to_string(kMaxBundleItemFiles) + " files";
    if (one.problem.empty() && std::any_of(one.files.begin(), one.files.end(), [](const BundleFile& file) { return IsTooDeep(file.path); })) {
      one.problem = "has a file with more than " + std::to_string(kMaxBundleFolders) + " folders in its path";
    }
    if (one.problem.empty()) one.warnings = LoginWarnings(folder.id, leaves, homes);
    found->candidates.push_back(std::move(one));
  }
}

// A row that stands for a file that cannot be read.
void AddFileRow(BundleKind kind, std::string_view file, std::string problem, Found* found) {
  Candidate one;
  one.name = {kind, std::string(file)};
  one.shown = one.name.id;
  one.problem = std::move(problem);
  found->candidates.push_back(std::move(one));
}

void FindCommands(const BundleHere& here, const Homes& homes, Found* found) {
  if (here.commands.state == BundleHereText::State::kAbsent) return;
  if (here.commands.state != BundleHereText::State::kRead) {
    return AddFileRow(BundleKind::kCommand, kCommandsFileName, here.commands.state == BundleHereText::State::kProblem ? Safe(here.commands.problem) : "was not looked at", found);
  }
  const std::string& text = here.commands.text;
  internal::JsoncLayout layout;
  layout.list_key = "commands";
  const ParseResult file = internal::ParseJsoncWithLayout(text, ParseOptions(), &layout);
  if (!file.ok) return AddFileRow(BundleKind::kCommand, kCommandsFileName, "has a mistake: fix line " + std::to_string(file.error.line) + " first", found);
  const Value* list = file.value.Find("commands");
  if (!list || !list->IsArray()) return;
  std::map<std::string, size_t, std::less<>> times;
  for (size_t i = 0; i < list->size(); ++i) {
    if (const Value* id = list->item(i).IsTable() ? list->item(i).Find("id") : nullptr; id && id->IsString()) ++times[id->string_value()];
  }
  for (size_t i = 0; i < list->size(); ++i) {
    const Value& entry = list->item(i);
    const Value* id = entry.IsTable() ? entry.Find("id") : nullptr;
    const std::string place = "entry " + std::to_string(i + 1);
    Candidate one;
    one.name = {BundleKind::kCommand, id && id->IsString() ? id->string_value() : place};
    one.shown = one.name.id;
    one.value = entry;
    if (!id || !id->IsString()) {
      one.problem = "has no id";
    } else if (const std::optional<std::string> whole = CanonicalJson(entry); !whole) {
      one.problem = "holds something that no command has";
      if (!PrivateText(one.name.id, homes, "").empty()) one.shown = place;
    } else if (!PrivateText(*whole, homes, "").empty()) {
      // Judged on what would leave (escapes read, no comments). The line is the first one that says it, or the one where the entry starts.
      if (!PrivateText(one.name.id, homes, "").empty()) one.shown = place;
      const internal::JsoncPart part = i < layout.list.parts.size() ? layout.list.parts[i] : internal::JsoncPart();
      const std::string_view written = std::string_view(text).substr(part.begin, part.end - part.begin);
      const size_t start = LineAt(text, part.begin);
      if (const std::optional<SecretFinding> secret = FindSecret(*whole)) {
        const std::optional<SecretFinding> there = FindSecret(written);
        one.problem = "line " + std::to_string(start + (there ? there->line - 1 : 0)) + " looks like it holds " + SecretKindText(secret->kind);
      } else {
        const std::optional<size_t> there = homes.Find(written);
        one.problem = "line " + std::to_string(start + (there ? LineAt(written, *there) - 1 : 0)) + " holds the path of your home folder";
      }
    } else if (times.find(id->string_value())->second > 1) {
      one.problem = "is the id of two entries";
    } else if (homes.FindLogin(*whole)) {
      const internal::JsoncPart part = i < layout.list.parts.size() ? layout.list.parts[i] : internal::JsoncPart();
      const std::string_view written = std::string_view(text).substr(part.begin, part.end - part.begin);
      const std::optional<size_t> there = homes.FindLogin(written);
      one.warnings.push_back("line " + std::to_string(LineAt(text, part.begin) + (there ? LineAt(written, *there) - 1 : 0)) + " " + std::string(kHasLogin));
    }
    if (one.value.IsTable()) one.value.Erase("id");
    found->candidates.push_back(std::move(one));
  }
}

void FindKeys(const BundleHere& here, const Homes& homes, Found* found) {
  if (here.keybindings.state == BundleHereText::State::kAbsent) return;
  if (here.keybindings.state != BundleHereText::State::kRead) {
    return AddFileRow(BundleKind::kKey, kKeybindingsFileName, here.keybindings.state == BundleHereText::State::kProblem ? Safe(here.keybindings.problem) : "was not looked at", found);
  }
  const std::string& text = here.keybindings.text;
  const ParseResult file = Parse(text);
  if (!file.ok) return AddFileRow(BundleKind::kKey, kKeybindingsFileName, "has a mistake: fix line " + std::to_string(file.error.line) + " first", found);
  for (const std::string_view section : {"macos", "linux", "windows"}) {
    if (const Value* table = file.value.Find(section); table && table->IsTable()) found->keys_of_one_system += table->size();
  }
  const Value* all = file.value.Find("all");
  if (!all || !all->IsTable()) return;
  const std::vector<TomlTablePlace> places = ScanTomlLines(text);
  const TomlTablePlace* table = FindTomlTable(places, "all", false);
  // Every command that a line names is taken as one, so that only what is wrong with the keys counts here. JudgeKey asks about the command.
  std::vector<std::string> named;
  for (size_t i = 0; i < all->size(); ++i) {
    if (all->item(i).IsString()) named.push_back(all->item(i).string_value());
  }
  const std::set<std::string> accepted = AcceptedKeybindingLines(text, "all", here.os, named);
  const KeybindingsResolved now = ResolveKeybindings(text, here.os, named);
  for (size_t i = 0; i < all->size(); ++i) {
    const std::string& id = all->key(i);
    Candidate one;
    one.name = {BundleKind::kKey, id};
    one.shown = id;
    one.value = all->item(i);
    std::string line;
    if (!Serialize(one.value, &line)) line.clear();
    const TomlKeyPlace* place = table ? table->Find(id) : nullptr;
    if (!PrivateText(id, homes, "").empty() || !PrivateText(line, homes, "").empty() || !PrivateText(FormatKey(id) + " = " + line, homes, "").empty()) {
      one.shown = place ? "line " + std::to_string(place->line) : "key " + std::to_string(i + 1);
      one.problem = "looks like it holds something private";
    } else if (id.size() > kMaxBundleIdBytes) {
      one.problem = "is not a key";
    } else if (const std::optional<KeyChord> chord = ParseKeyChord(id, here.os).chord; chord && one.value.IsString() && !one.value.string_value().empty()) {
      if (!accepted.contains(id)) one.problem = "is not a line that Crescent uses";
      else if (!here.saved_keys) one.problem = "cannot be checked: it is not known which keys Settings holds";
      else if (!KeyRunsHere(now, here.os, *here.saved_keys, *chord, one.value.string_value())) one.problem = "does something else on this computer, by another line or a choice in Settings";
    }
    if (one.problem.empty() && (homes.FindLogin(id) || homes.FindLogin(line))) {
      one.warnings.push_back((place ? "line " + std::to_string(place->line) : std::string("it")) + " " + std::string(kHasLogin));
    }
    found->candidates.push_back(std::move(one));
  }
}

Found FindAll(const BundleHere& here) {
  Found found;
  const Homes homes(here.homes);
  for (const BundleKind kind : {BundleKind::kTheme, BundleKind::kBoost, BundleKind::kMod}) FindFolders(here, homes, kind, &found);
  FindCommands(here, homes, &found);
  FindKeys(here, homes, &found);
  if (!homes.known()) {
    for (Candidate& one : found.candidates) one.problem = "cannot be checked: Crescent does not know where the home folder is";
  }
  return found;
}

// ---- which of them can leave together ----

// Fills `left_out`, `leaves`, `view` and `needs` of the chosen candidates, as if they are all there is in the file.
void Evaluate(const BundleHere& here, const std::vector<size_t>& chosen, std::vector<Candidate>* all) {
  std::vector<size_t> themes, commands;
  std::vector<ThemeItem> theme_items;
  std::vector<CommandItem> command_items;
  for (const size_t i : chosen) {
    Candidate& one = (*all)[i];
    one.left_out = one.problem;
    one.view = BundleView();
    one.needs.clear();
    if (!one.problem.empty()) continue;
    one.leaves = one.files;
    if (one.name.kind == BundleKind::kTheme) {
      themes.push_back(i);
      theme_items.push_back({one.name.id, one.files});
    } else if (one.name.kind == BundleKind::kCommand) {
      commands.push_back(i);
      command_items.push_back({one.name.id, one.value});
    } else if (one.name.kind == BundleKind::kBoost) {
      BoostJudged judged = JudgeBoost(one.name.id, one.files, here.os);
      one.left_out = judged.problem;
      if (!judged.problem.empty()) continue;
      one.view = ViewOfBoost(one.name.id, judged);
      one.leaves = std::move(judged.files);
    } else if (one.name.kind == BundleKind::kMod) {
      one.left_out = CheckId(BundleKind::kMod, one.name.id);
      if (!one.left_out.empty()) continue;
      const TrustBuild trust = BuildItem(CodeKind::kMod, one.name.id, one.files);
      if (trust.Ok()) one.view = ViewOfMod(trust, one.files);
      else one.left_out = "is not a mod that Crescent takes: " + (trust.problems.empty() ? std::string("nobody can say why") : Safe(trust.problems.front()));
    }
  }
  const std::vector<ThemeJudged> judged_themes = JudgeThemes(theme_items, here.shipped_themes);
  for (size_t k = 0; k < themes.size(); ++k) {
    Candidate& one = (*all)[themes[k]];
    one.left_out = judged_themes[k].problem;
    if (!one.left_out.empty()) continue;
    one.leaves = judged_themes[k].files;
    one.view = ViewOfTheme(one.name.id, judged_themes[k]);
    for (const std::string& base : judged_themes[k].bases) one.needs.push_back({BundleKind::kTheme, base});
  }
  const CommandsJudged judged_commands = JudgeCommands(command_items, here.site_normalizer, here.command_context ? &*here.command_context : nullptr);
  std::set<std::string, std::less<>> good;
  for (size_t k = 0; k < commands.size(); ++k) {
    Candidate& one = (*all)[commands[k]];
    one.left_out = judged_commands.problems[k];
    if (!one.left_out.empty()) continue;
    good.insert(one.name.id);
    one.view = ViewOfCommand(command_items[k], judged_commands.entries);
    for (const std::string& name : judged_commands.names[k]) one.needs.push_back({BundleKind::kCommand, name});
  }
  for (const size_t i : chosen) {
    Candidate& one = (*all)[i];
    if (one.name.kind != BundleKind::kKey || !one.problem.empty()) continue;
    const KeyJudged key = JudgeKey(one.name.id, one.value, here.os, judged_commands.entries);
    one.left_out = key.problem;
    const bool of_the_file = FindCommand(key.command) == nullptr;
    if (one.left_out.empty() && of_the_file && !good.contains(key.command)) one.left_out = "runs " + PrintableCodeText(key.command) + ", which cannot be shared";
    if (!one.left_out.empty()) continue;
    one.view = ViewOfKey(one.name.id, key, judged_commands.entries, here.os);
    if (of_the_file) one.needs.push_back({BundleKind::kCommand, key.command});
  }
}

// ---- the file ----

constexpr std::string_view kStart = "{\"crescentBundle\":1,\"items\":[\n";
constexpr std::string_view kEnd = "]}\n";

std::optional<std::string> ItemText(const Candidate& one) {
  std::string out = "{\"kind\":" + JsonString(BundleKindName(one.name.kind)) + ",\"id\":" + JsonString(one.name.id);
  if (!HasFiles(one.name.kind)) {
    const std::optional<std::string> value = CanonicalJson(one.value);
    if (!value) return std::nullopt;
    return out + ",\"value\":" + *value + "}";
  }
  out += ",\"files\":{";
  for (size_t i = 0; i < one.leaves.size(); ++i) {
    const BundleFile& file = one.leaves[i];
    if (i > 0) out += ",";
    out += JsonString(file.path) + (internal::ValidUtf8(file.bytes) ? ":{\"text\":" + JsonString(file.bytes) : ":{\"base64\":\"" + EncodeBase64(file.bytes) + "\"") + "}";
  }
  return out + "}}";
}

// Whether the text reads back as exactly these.
bool ReadsBack(const std::string& text, const std::vector<const Candidate*>& in_it) {
  const BundleRead read = ReadBundle(text);
  if (!read.bundle) return false;
  const std::vector<Item>& items = Access::Of(*read.bundle).items;
  return std::equal(items.begin(), items.end(), in_it.begin(), in_it.end(), [](const Item& item, const Candidate* one) {
    return item.kind == one->name.kind && item.id == one->name.id &&
           (HasFiles(one->name.kind) ? item.files == one->leaves : Equivalent(item.value, one->value));
  });
}

}  // namespace

bool bundle_internal::HoldsHomePath(std::string_view text, const std::vector<std::string>& homes) { return Homes(homes).Find(text).has_value(); }

BundleShareList ListShareable(const BundleHere& here) {
  Found found = FindAll(here);
  std::vector<size_t> all(found.candidates.size());
  for (size_t i = 0; i < all.size(); ++i) all[i] = i;
  Evaluate(here, all, &found.candidates);
  BundleShareList list;
  list.keys_of_one_system = found.keys_of_one_system;
  for (Candidate& one : found.candidates) {
    BundleShareRow row;
    row.name = {one.name.kind, std::move(one.shown)};
    row.left_out = std::move(one.left_out);
    if (row.left_out.empty()) {
      row.view = std::move(one.view);
      row.needs = std::move(one.needs);
      row.warnings = std::move(one.warnings);
    }
    list.rows.push_back(std::move(row));
  }
  return list;
}

MadeBundle MakeBundle(const BundleHere& here, const std::vector<BundleName>& ticked) {
  MadeBundle made;
  Found found = FindAll(here);
  std::vector<Candidate>& all = found.candidates;
  std::vector<size_t> chosen;
  for (const BundleName& name : ticked) {
    const auto at = std::find_if(all.begin(), all.end(), [&](const Candidate& one) { return one.name.kind == name.kind && one.shown == name.id; });
    if (at == all.end()) made.left_out.push_back({name, "is not here any more"});
    else chosen.push_back(static_cast<size_t>(at - all.begin()));
  }
  std::sort(chosen.begin(), chosen.end());
  chosen.erase(std::unique(chosen.begin(), chosen.end()), chosen.end());
  // Something that does not fit is taken out for good, and the rest is judged again without it.
  for (bool again = true; again;) {
    again = false;
    Evaluate(here, chosen, &all);
    made.text = kStart;
    made.items.clear();
    std::vector<const Candidate*> in_it;
    for (const size_t i : chosen) {
      Candidate& one = all[i];
      if (!one.left_out.empty()) continue;
      const std::optional<std::string> text = ItemText(one);
      if (!text) one.problem = "holds something that a shared file cannot hold";
      else if (in_it.size() == kMaxBundleItems) one.problem = "is one item too many: a file holds " + std::to_string(kMaxBundleItems);
      else if (made.text.size() + 2 + text->size() + kEnd.size() > kMaxBundleBytes) one.problem = "would make the file larger than " + std::to_string(kMaxBundleBytes / (1024 * 1024)) + " MB";
      if (!one.problem.empty()) {
        again = true;
        continue;
      }
      if (!in_it.empty()) made.text += ",\n";
      made.text += *text;
      in_it.push_back(&one);
      made.items.push_back(one.name);
    }
    made.text += kEnd;
    if (again) continue;
    made.ok = !in_it.empty() && ReadsBack(made.text, in_it);
    for (const size_t i : chosen) {
      const Candidate& one = all[i];
      if (!one.left_out.empty()) {
        made.left_out.push_back({{one.name.kind, one.shown}, one.left_out});
      } else if (!made.ok) {
        made.left_out.push_back({one.name, "cannot be written so that it reads back the same"});
      } else {
        for (const std::string& warning : one.warnings) made.warnings.push_back({one.name, warning});
      }
    }
  }
  if (!made.ok) {
    made.text.clear();
    made.items.clear();
  }
  return made;
}

}  // namespace crescent::config
