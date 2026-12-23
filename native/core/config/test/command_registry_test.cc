// Copyright 2026 Crescent Authors. MIT License.
// Tests for the command registry's portable half (command_registry.h): ids are unique and well formed, groups, descriptions and chords follow the table's
// rules, no key has two commands on one system, every released id is still what it was (command_ids.lock), Crescent's own commands and the command bar's
// actions have ids, and the shipped keybindings.reference.toml is the one the registry writes.
//
//   command_registry_test <keybindings.reference.toml> <command_ids.lock> <sidebar_commands.h> <command_bar.cc>   check
//   command_registry_test <keybindings.reference.toml> --write                                                   write the file (tools/keybindings_reference.py)
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/command_registry.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

bool IsWord(std::string_view word) {
  if (word.empty() || word.front() < 'a' || word.front() > 'z') return false;
  return std::ranges::all_of(word, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}

void Ids() {
  std::set<std::string_view> ids, targets;
  for (const CommandInfo& command : Commands()) {
    const std::string name(command.id);
    Check(ids.insert(command.id).second, name + ": the id is used once");
    Check(targets.insert(command.target).second, name + ": runs something no other command runs (" + std::string(command.target) + ")");
    const size_t dot = command.id.find('.');
    Check(dot != std::string_view::npos && IsWord(command.id.substr(0, dot)) && IsWord(command.id.substr(dot + 1)),
          name + ": subject.action in lowercase letters, digits and _");
    // commands.jsonc's limit and its two prefixes (commands_map.h).
    Check(command.id.size() <= 64, name + ": at most 64 bytes");
    Check(!command.id.starts_with("user.") && !command.id.starts_with("crescent."), name + ": not an id of a commands.jsonc entry");
    Check(FindCommand(command.id) == &command, name + ": found by its id");
  }
  Check(!FindCommand("tab.nothing") && !FindCommand("") && !FindCommand("tab"), "an unknown id finds nothing");
  // Ids that people may already have written; they must keep their names.
  for (const char* id : {"command_bar.open", "space.next", "split.close_pane", "tab.archive", "url.copy_markdown", "url.copy_clean", "space.create"}) {
    Check(FindCommand(id) != nullptr, std::string(id) + ": the issue's example ids exist");
  }
}

void GroupsAndDescriptions() {
  std::vector<std::string_view> seen;
  std::set<std::string_view> descriptions;
  for (const CommandInfo& command : Commands()) {
    const std::string name(command.id);
    if (seen.empty() || seen.back() != command.group) seen.push_back(command.group);
    Check(!command.description.empty() && command.description.size() <= 80, name + ": a one-line description");
    Check(std::ranges::all_of(command.description, [](char c) { return c >= ' ' && c <= '~' && c != '"' && c != '\\'; }),
          name + ": the description is plain ASCII without quotes or backslashes");
    Check(descriptions.insert(command.description).second, name + ": no other command has the same description");
  }
  Check(std::ranges::equal(seen, kCommandGroups), "the table lists each group of kCommandGroups once, together and in that order");
}

bool IsKeyName(std::string_view key) {
  if (key.empty()) return false;
  if (key.size() == 1) return (key[0] >= 'A' && key[0] <= 'Z') || (key[0] >= '0' && key[0] <= '9');
  if (key.size() <= 3 && key[0] == 'F') {
    const std::string_view number = key.substr(1);
    for (int n = 1; n <= 24; ++n) {
      if (number == std::to_string(n)) return true;
    }
  }
  for (const char* named : {"Comma", "Period", "Slash", "Minus", "Equal", "BracketLeft", "BracketRight", "Tab", "Escape", "Backspace", "Delete", "Home", "End",
                            "PageUp", "PageDown", "Left", "Right", "Up", "Down"}) {
    if (key == named) return true;
  }
  return false;
}

// Modifiers in the written order, each at most once, then one key. Off the Mac, Ctrl is written Mod and there is no Fn.
bool IsChord(std::string_view chord, bool mac) {
  const std::vector<std::string_view> order = mac ? std::vector<std::string_view>{"Mod", "Ctrl", "Alt", "Shift", "Fn"}
                                                  : std::vector<std::string_view>{"Mod", "Alt", "Shift"};
  size_t next = 0;
  bool any_modifier = false;
  for (size_t plus = chord.find('+'); plus != std::string_view::npos; plus = chord.find('+')) {
    const std::string_view modifier = chord.substr(0, plus);
    while (next < order.size() && order[next] != modifier) ++next;
    if (next == order.size()) return false;
    ++next;
    any_modifier = true;
    chord.remove_prefix(plus + 1);
  }
  const bool function_key = chord.size() > 1 && chord[0] == 'F';
  return IsKeyName(chord) && (any_modifier || function_key);
}

void Chords() {
  struct System {
    const char* name;
    std::string_view CommandInfo::* keys;
  };
  const System systems[] = {{"macos", &CommandInfo::macos}, {"linux", &CommandInfo::linux_keys}, {"windows", &CommandInfo::windows}};
  for (const System& system : systems) {
    std::map<std::string_view, std::string_view> bound;
    for (const CommandInfo& command : Commands()) {
      const std::string_view text = command.*system.keys;
      const std::string name = std::string(command.id) + " (" + system.name + ")";
      Check(text.empty() || (text.front() != ' ' && text.back() != ' ' && text.find("  ") == std::string_view::npos), name + ": one space between chords");
      for (std::string_view chord : SplitChords(text)) {
        Check(IsChord(chord, std::string_view(system.name) == "macos"), name + ": " + std::string(chord) + " is written as the table says");
        const auto [other, added] = bound.emplace(chord, command.id);
        Check(added, name + ": " + std::string(chord) + " is also " + std::string(other->second));
      }
    }
  }
  Check(SplitChords("").empty(), "no chords in an empty field");
  Check(SplitChords("Mod+T") == std::vector<std::string_view>{"Mod+T"}, "one chord");
  Check(SplitChords("Mod+R F5") == std::vector<std::string_view>{"Mod+R", "F5"}, "two chords");
  Check(!IsChord("T", true) && !IsChord("Shift+Mod+T", true) && !IsChord("Mod+Mod+T", true) && !IsChord("Mod+", true) && !IsChord("Ctrl+Tab", false) &&
            !IsChord("Super+T", false) && !IsChord("Mod+LeftBracket", true),
        "the chord check refuses what the table may not say");
}

// A fallback key is the holder's default macOS key, and the command it falls to does not list it as its own.
void MacFallbacks() {
  const auto keys = [](const CommandInfo* command) { return command ? SplitChords(command->macos) : std::vector<std::string_view>(); };
  for (const MacFallbackKey& fallback : MacFallbackKeys()) {
    const std::string name = std::string(fallback.id) + " falls back to " + std::string(fallback.chord);
    const std::vector<std::string_view> own = keys(FindCommand(fallback.id)), held = keys(FindCommand(fallback.holder));
    Check(FindCommand(fallback.id) && FindCommand(fallback.holder), name + ": both commands exist");
    Check(std::ranges::find(held, fallback.chord) != held.end(), name + ": the holder has that key");
    Check(std::ranges::find(own, fallback.chord) == own.end(), name + ": it is not one of the command's default keys");
  }
  const auto all = MacFallbackKeys();
  Check(all.size() == 1 && all[0].id == "devtools.inspect" && all[0].chord == "Mod+Shift+C" && all[0].holder == "url.copy_clean",
        "Shift+Cmd+C inspects while there is no URL to copy");
}

std::string ReadFile(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  Check(file.good(), "can be read: " + path);
  std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  std::erase(text, '\r');  // a checkout that rewrites line ends
  return text;
}

// command_ids.lock, "id target" a line: a released id is never removed, renamed or given something else to run.
void Lock(const std::string& path) {
  std::set<std::string> locked;
  const std::string text = ReadFile(path);
  std::string_view rest = text;
  while (!rest.empty()) {
    const size_t end = rest.find('\n');
    const std::string_view line = rest.substr(0, end);
    rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
    if (line.empty() || line.starts_with('#')) continue;
    const size_t space = line.find(' ');
    const std::string id(line.substr(0, space));
    const std::string target(space == std::string_view::npos ? std::string_view() : line.substr(space + 1));
    Check(locked.insert(id).second, id + ": once in command_ids.lock");
    const CommandInfo* command = FindCommand(id);
    Check(command != nullptr, id + ": a released id is gone from the registry; ids are never removed or renamed");
    if (command) {
      Check(command->target == target,
            id + ": released running " + target + ", now runs " + std::string(command->target) + "; add a new id instead");
    }
  }
  for (const CommandInfo& command : Commands()) {
    Check(locked.contains(std::string(command.id)),
          std::string(command.id) + ": append \"" + std::string(command.id) + " " + std::string(command.target) + "\" to command_ids.lock");
  }
}

bool IsNameChar(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

std::string_view NameAt(std::string_view text, size_t start) {
  size_t end = start;
  while (end < text.size() && IsNameChar(text[end])) ++end;
  return text.substr(start, end - start);
}

// Every command number sidebar_commands.h declares (constexpr int k...Command = N;), a First..Last pair standing for each number between, has an id.
void CrescentCommandsHaveIds(const std::string& path) {
  const std::string header = ReadFile(path);
  std::map<std::string, int, std::less<>> numbers;
  constexpr std::string_view kDeclaration = "constexpr int ";
  for (size_t at = header.find(kDeclaration); at != std::string::npos; at = header.find(kDeclaration, at + 1)) {
    const std::string_view name = NameAt(header, at + kDeclaration.size());
    std::string_view value = std::string_view(header).substr(at + kDeclaration.size() + name.size());
    if (!name.starts_with("k") || !name.ends_with("Command") || !value.starts_with(" = ")) continue;
    value.remove_prefix(3);
    int number = 0;
    size_t digits = 0;
    while (digits < value.size() && value[digits] >= '0' && value[digits] <= '9') number = number * 10 + (value[digits++] - '0');
    if (digits && value.substr(digits).starts_with(";")) numbers.emplace(name, number);
  }
  Check(numbers.size() >= 30, "sidebar_commands.h was read: " + std::to_string(numbers.size()) + " commands");
  std::set<std::string_view> targets;
  for (const CommandInfo& command : Commands()) targets.insert(command.target);
  for (const auto& [name, number] : numbers) {
    if (name.ends_with("LastCommand")) continue;
    if (!name.ends_with("FirstCommand")) {
      Check(targets.contains(name), name + ": a command of sidebar_commands.h has an id");
      continue;
    }
    std::string last = name;
    last.replace(last.rfind("First"), 5, "Last");
    const auto end = numbers.find(last);
    Check(end != numbers.end(), name + ": has its " + last);
    for (int n = 0; end != numbers.end() && n <= end->second - number; ++n) {
      const std::string member = name + " + " + std::to_string(n);
      Check(targets.contains(member), member + ": a command of sidebar_commands.h has an id");
    }
  }
}

// Every action the command bar lists (the `actions` array of command_bar.cc: {kSomethingCommand, u"...) has an id.
void CommandBarActionsHaveIds(const std::string& path) {
  const std::string source = ReadFile(path);
  const size_t begin = source.find("> actions{{");
  const size_t end = begin == std::string::npos ? begin : source.find("return actions;", begin);
  Check(end != std::string::npos, "command_bar.cc has its list of actions");
  if (end == std::string::npos) return;
  const std::string_view block = std::string_view(source).substr(begin, end - begin);
  std::set<std::string_view> targets;
  for (const CommandInfo& command : Commands()) targets.insert(command.target);
  size_t found = 0;
  for (size_t brace = block.find('{'); brace != std::string_view::npos; brace = block.find('{', brace + 1)) {
    const std::string_view name = NameAt(block, brace + 1);
    const bool named = name.starts_with("IDC_") || (name.starts_with("k") && (name.ends_with("Command") || name.ends_with("Action")));
    if (!named || !block.substr(brace + 1 + name.size()).starts_with(", u\"")) continue;
    ++found;
    const std::string_view target = name == "kWelcomeAction"    ? "welcome"
                                    : name == "kGuideAction"    ? "getting_started"
                                    : name == "kModeOffAction"  ? "mode_off"
                                    : name == "kModeShowAction" ? "mode_show"
                                                                : name;
    Check(targets.contains(target), std::string(name) + ": a command bar action has an id");
  }
  Check(found >= 12, "command_bar.cc was read: " + std::to_string(found) + " actions");
  // "Add Left Split" is the Split Right command run to the left.
  Check(targets.contains("add_left_split"), "Add Left Split has an id");
}

std::string Joined(const Value* list) {
  std::string out;
  for (size_t i = 0; list && list->IsArray() && i < list->size(); ++i) {
    if (i) out += ' ';
    if (list->item(i).IsString()) out += list->item(i).string_value();
  }
  return out;
}

void Reference(const std::string& path) {
  const std::string expected = KeybindingsReference();
  const ParseResult parsed = Parse(expected);
  Check(parsed.ok, "the reference file is valid TOML: line " + std::to_string(parsed.error.line) + " " + parsed.error.message);
  const Value* list = parsed.ok ? parsed.value.Find("command") : nullptr;
  Check(list && list->IsArray() && list->size() == Commands().size(), "one [[command]] for each command");
  for (size_t i = 0; list && i < list->size() && i < Commands().size(); ++i) {
    const Value& entry = list->item(i);
    const CommandInfo& command = Commands()[i];
    Check(entry.GetString({"id"}) == std::string(command.id) && entry.GetString({"description"}) == std::string(command.description) &&
              entry.GetString({"group"}) == std::string(command.group) &&
              entry.GetString({"priority"}) == std::string(CommandPriorityName(command.priority)) && Joined(entry.Find("macos")) == command.macos &&
              Joined(entry.Find("linux")) == command.linux_keys && Joined(entry.Find("windows")) == command.windows,
          std::string(command.id) + ": the reference file says what the registry says");
  }
  const std::string shipped = ReadFile(path);
  Check(shipped == expected, "keybindings.reference.toml is out of date: run python3 tools/keybindings_reference.py");
  // The header says what is true since Settings writes the file: there is one source of shortcuts, and no second one that wins over it.
  Check(shipped.find("writes your changes into this computer's section of keybindings.toml") != std::string::npos &&
            shipped.find("win over the file") == std::string::npos,
        "keybindings.reference.toml says where Settings keeps shortcuts");
}

}  // namespace

int main(int argc, char** argv) {
  const bool write = argc == 3 && std::string_view(argv[2]) == "--write";
  if (!write && argc != 5) {
    std::fprintf(stderr, "usage: command_registry_test <keybindings.reference.toml> (--write | <command_ids.lock> <sidebar_commands.h> <command_bar.cc>)\n");
    return 2;
  }
  if (write) {
    std::ofstream file(argv[1], std::ios::binary | std::ios::trunc);
    file << KeybindingsReference();
    file.close();
    if (!file.good()) {
      std::fprintf(stderr, "could not write %s\n", argv[1]);
      return 1;
    }
    std::printf("wrote %s (%zu commands)\n", argv[1], Commands().size());
    return 0;
  }
  Ids();
  GroupsAndDescriptions();
  Chords();
  MacFallbacks();
  Reference(argv[1]);
  Lock(argv[2]);
  CrescentCommandsHaveIds(argv[3]);
  CommandBarActionsHaveIds(argv[4]);
  std::printf("command_registry: %zu commands, %d checks, %d failures\n", Commands().size(), g_checks, g_failures);
  return g_failures ? 1 : 0;
}
