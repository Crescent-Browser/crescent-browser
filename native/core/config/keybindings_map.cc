// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/keybindings_map.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "native/core/config/internal.h"

namespace crescent::config {
namespace {

// The named keys, after the letters, digits and function keys. Punctuation has W3C KeyboardEvent.code names.
constexpr std::string_view kNamedKeys[] = {"Comma",  "Period", "Slash",  "Backslash", "Semicolon", "Quote",  "Backquote", "BracketLeft", "BracketRight",
                                           "Minus",  "Equal",  "Space",  "Tab",       "Enter",     "Escape", "Backspace", "Delete",      "Home",
                                           "End",    "PageUp", "PageDown", "Left",    "Right",     "Up",     "Down"};

// Other spellings people may try, with what to write instead.
struct KeyHint {
  std::string_view typed;  // lowercase
  std::string_view name;
};
constexpr KeyHint kKeyHints[] = {{",", "Comma"},           {".", "Period"},           {"/", "Slash"},          {"\\", "Backslash"},      {";", "Semicolon"},
                                 {"'", "Quote"},           {"`", "Backquote"},        {"[", "BracketLeft"},    {"]", "BracketRight"},    {"-", "Minus"},
                                 {"=", "Equal"},           {"leftbracket", "BracketLeft"}, {"rightbracket", "BracketRight"}, {"plus", "Equal"},
                                 {"esc", "Escape"},        {"return", "Enter"},       {"del", "Delete"},       {"pgup", "PageUp"},       {"pgdn", "PageDown"},
                                 {"dot", "Period"},        {"grave", "Backquote"}};

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// A key or value as a warning quotes it: short, on one line.
std::string Quoted(std::string_view text) {
  constexpr size_t kLongest = 60;
  std::string out = "\"";
  for (size_t i = 0; i < text.size(); ++i) {
    if (i >= kLongest) {
      out += "...";
      break;
    }
    const unsigned char c = static_cast<unsigned char>(text[i]);
    out.push_back(c < 0x20 || c == 0x7F ? '?' : text[i]);
  }
  out += "\"";
  return out;
}

const char* OsName(Os os) {
  switch (os) {
    case Os::kMac:
      return "macOS";
    case Os::kLinux:
      return "Linux";
    case Os::kWindows:
      return "Windows";
  }
  return "this system";
}

// A key people type with or move the cursor with: everything but the function keys.
bool IsTextKey(std::string_view key) { return !(key.size() > 1 && key[0] == 'F' && key[1] >= '1' && key[1] <= '9'); }

bool IsPrintableKey(std::string_view key) {
  if (key.size() == 1) return true;
  for (std::string_view name : {"Comma", "Period", "Slash", "Backslash", "Semicolon", "Quote", "Backquote", "BracketLeft", "BracketRight", "Minus", "Equal", "Space"}) {
    if (key == name) return true;
  }
  return false;
}

bool IsNavigationKey(std::string_view key) {
  for (std::string_view name : {"Left", "Right", "Up", "Down", "Home", "End", "PageUp", "PageDown", "Backspace", "Delete"}) {
    if (key == name) return true;
  }
  return false;
}

struct Reserved {
  uint8_t modifiers;
  std::string_view key;
  std::string_view use;
};

// Small on purpose: what the system itself acts on before a browser can. A key a person set up in their system's settings cannot be known here.
constexpr Reserved kReservedMac[] = {
    {kKeyMeta, "Tab", "switches apps"},
    {kKeyMeta | kKeyShift, "Tab", "switches apps"},
    {kKeyMeta, "Backquote", "switches windows"},
    {kKeyMeta | kKeyShift, "Backquote", "switches windows"},
    {kKeyMeta, "Space", "opens Spotlight"},
    {kKeyMeta | kKeyAlt, "Space", "opens Spotlight's search window"},
    {kKeyMeta | kKeyCtrl, "Space", "opens the character viewer"},
    {kKeyMeta | kKeyAlt, "Escape", "opens Force Quit"},
    {kKeyMeta | kKeyAlt | kKeyShift, "Escape", "force quits the front app"},
    {kKeyMeta | kKeyCtrl, "Q", "locks the screen"},
    {kKeyMeta | kKeyShift, "Q", "logs out"},
    {kKeyMeta | kKeyAlt | kKeyShift, "Q", "logs out"},
    {kKeyMeta, "H", "hides the app"},
    {kKeyMeta | kKeyAlt, "H", "hides the other apps"},
    {kKeyMeta | kKeyShift, "3", "takes a screenshot"},
    {kKeyMeta | kKeyShift, "4", "takes a screenshot"},
    {kKeyMeta | kKeyShift, "5", "opens the screenshot controls"},
    {kKeyMeta | kKeyCtrl | kKeyShift, "3", "takes a screenshot"},
    {kKeyMeta | kKeyCtrl | kKeyShift, "4", "takes a screenshot"},
    {kKeyCtrl, "Left", "switches desktops"},
    {kKeyCtrl, "Right", "switches desktops"},
    {kKeyCtrl, "Up", "opens Mission Control"},
    {kKeyCtrl, "Down", "shows the app's windows"},
};
// Super chords belong to the desktop on both of these (checked in ReservedKeyUse).
constexpr Reserved kReservedLinux[] = {
    {kKeyAlt, "Tab", "switches windows"},
    {kKeyAlt | kKeyShift, "Tab", "switches windows"},
    {kKeyCtrl | kKeyAlt, "Delete", "is the desktop's session key"},
    {kKeyCtrl | kKeyAlt, "F1", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F2", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F3", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F4", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F5", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F6", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F7", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F8", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F9", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F10", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F11", "switches to a text console"},
    {kKeyCtrl | kKeyAlt, "F12", "switches to a text console"},
};
constexpr Reserved kReservedWindows[] = {
    {kKeyAlt, "Tab", "switches windows"},
    {kKeyAlt | kKeyShift, "Tab", "switches windows"},
    {kKeyAlt, "Escape", "switches windows"},
    {kKeyCtrl, "Escape", "opens Start"},
    {kKeyCtrl | kKeyShift, "Escape", "opens Task Manager"},
    {kKeyCtrl | kKeyAlt, "Delete", "is the security screen's key"},
};

constexpr PresetKey kChromePreset[] = {
    // chord, command, macOS, Linux, Windows
    {"Mod+T", "tab.new", true, true, true},
    {"Mod+L", "address_bar.focus", true, true, true},
    {"Mod+S", "page.save_as", true, true, true},
    {"Mod+Shift+S", "", true, true, true},
    {"Mod+D", "bookmarks.add_tab", true, true, true},
    {"Mod+Shift+C", "devtools.inspect", true, true, true},
    {"Mod+Shift+D", "bookmarks.add_all_tabs", true, false, false},
    {"Mod+Alt+Right", "tab.next", true, false, false},
    {"Mod+Alt+Left", "tab.previous", true, false, false},
    {"Mod+Alt+Down", "window.focus_next_region", true, false, false},
    {"Mod+Alt+Up", "window.focus_previous_region", true, false, false},
    {"Mod+Shift+2", "", true, false, false},
    {"Mod+E", "", true, false, false},
    // Inspect Element's key while Mod+Shift+C is Copy Clean URL: Windows has no Ctrl+Alt, which is AltGr there.
    {"Mod+Alt+C", "", false, true, false},
    {"Mod+Shift+4", "", false, false, true},
};

// On macOS Chrome keeps these beside the menu's key (global_keyboard_shortcuts_mac.mm; the menu says Cmd+Alt+C for Inspect Element), so menus and labels go
// on showing the command's shipped key.
constexpr std::string_view kMacSecondPresetKeys[] = {"Mod+Shift+C"};

std::string_view DefaultKeys(const CommandInfo& command, Os os) {
  switch (os) {
    case Os::kMac:
      return command.macos;
    case Os::kLinux:
      return command.linux_keys;
    case Os::kWindows:
      return command.windows;
  }
  return {};
}

// Where each part of the file is written, for the warnings.
class Lines {
 public:
  Lines(std::string_view text, const internal::Layout& layout) {
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\n') ends_.push_back(i);
    }
    // Headers first: [all."Mod+K"] is where that binding is written.
    for (const internal::HeaderInfo& header : layout.headers) Note(header.path, header.begin);
    for (const internal::KeyValInfo& keyval : layout.keyvals) {
      Path path = keyval.header < 0 ? Path() : layout.headers[static_cast<size_t>(keyval.header)].path;
      // Only the first two parts matter, so a long header over many keys costs no more.
      if (path.size() > 2) path.resize(2);
      for (size_t i = 0; i < keyval.key.size() && path.size() < 2; ++i) path.push_back(keyval.key[i]);
      Note(path, keyval.line_begin);
    }
  }

  // The line of `section`.`key`, or of a top-level `key` when `section` is empty.
  size_t Of(const std::string& section, const std::string& key) const {
    if (section.empty()) {
      const auto found = top_.find(key);
      return found == top_.end() ? 1 : found->second;
    }
    if (const auto found = pairs_.find({section, key}); found != pairs_.end()) return found->second;
    return Of(std::string(), section);  // written inline: all = { ... }
  }

 private:
  void Note(const Path& path, size_t offset) {
    const size_t line = static_cast<size_t>(std::lower_bound(ends_.begin(), ends_.end(), offset) - ends_.begin()) + 1;
    if (path.empty()) return;
    top_.emplace(path[0], line);
    if (path.size() > 1) pairs_.emplace(std::make_pair(path[0], path[1]), line);
  }

  std::vector<size_t> ends_;
  std::map<std::string, size_t> top_;
  std::map<std::pair<std::string, std::string>, size_t> pairs_;
};

struct Warnings {
  // Kept in the order of the lines they name, so that a long list is cut at the file's end.
  std::vector<std::pair<size_t, std::string>> found;
  void Add(size_t line, std::string message) { found.emplace_back(line, "line " + std::to_string(line) + ": " + std::move(message)); }
  void Finish(KeybindingsResolved& out) {
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [line, message] : found) {
      if (out.warnings.size() < kMaxKeybindingsWarnings) {
        out.warnings.push_back(std::move(message));
      } else {
        ++out.more_warnings;
      }
    }
  }
};

std::string GroupList() {
  std::string out;
  for (std::string_view group : kCommandGroups) {
    if (!out.empty()) out += ", ";
    out += group;
  }
  return out;
}

// One section's good lines, in the order they are written. `accepted` gets each of them as written; a line that repeats a key is not one.
std::vector<KeyBinding> ReadSection(const Value& table, const std::string& section, Os os, std::span<const std::string> entry_ids,
                                    std::span<const std::string> inert_entry_ids, const Lines& lines, Warnings& warnings, std::set<std::string>* accepted = nullptr) {
  std::vector<KeyBinding> bindings;
  std::map<KeyChord, std::pair<std::string, size_t>> seen;  // chord -> how and where the line in use is written
  std::map<KeyChord, size_t> tried;                         // chord -> the first line that names it, good or not
  // In the order of the lines (a [section."chord"] table may be written after later plain lines).
  std::vector<std::pair<size_t, size_t>> order;
  for (size_t i = 0; i < table.size(); ++i) order.emplace_back(lines.Of(section, table.key(i)), i);
  std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  if (order.size() > kMaxKeybindingLines) {
    warnings.Add(order[kMaxKeybindingLines].first,
                 "[" + section + "] has more than " + std::to_string(kMaxKeybindingLines) + " keys; the rest are ignored");
    order.resize(kMaxKeybindingLines);
  }
  for (const auto& [line, index] : order) {
    const std::string& written = table.key(index);
    const Value& value = table.item(index);
    if (written == "preset" || written == "omit_defaults") {
      warnings.Add(line, written + " belongs at the top of the file, above the first [section]");
      continue;
    }
    ParsedChord parsed = ParseKeyChord(written, os);
    if (!parsed.chord) {
      warnings.Add(line, parsed.problem);
      continue;
    }
    if (const auto use = ReservedKeyUse(*parsed.chord, os)) {
      warnings.Add(line, Quoted(written) + " " + std::string(*use) + " on " + OsName(os) + ", so Crescent can't use it");
      continue;
    }
    const size_t first_line = tried.emplace(*parsed.chord, line).first->second;

    std::string id;
    std::optional<CommandPriority> priority;
    if (value.IsString()) {
      id = value.string_value();
    } else if (value.IsTable()) {
      bool good = true;
      for (size_t k = 0; k < value.size() && good; ++k) {
        const std::string& key = value.key(k);
        const Value& part = value.item(k);
        if (key == "command" && part.IsString()) {
          id = part.string_value();
        } else if (key == "priority" && part.IsString()) {
          for (CommandPriority candidate : {CommandPriority::kBrowser, CommandPriority::kBoth, CommandPriority::kWebsite}) {
            if (CommandPriorityName(candidate) == part.string_value()) priority = candidate;
          }
          if (!priority) {
            warnings.Add(line, "priority can't be " + Quoted(part.string_value()) + "; use browser, both or website");
            good = false;
          }
        } else if (key == "command" || key == "priority") {
          warnings.Add(line, key + " has to be text in quotes");
          good = false;
        } else {
          warnings.Add(line, "unknown key " + Quoted(key) + "; use command and priority");
          good = false;
        }
      }
      if (good && !value.Find("command")) {
        warnings.Add(line, Quoted(written) + " needs a command");
        good = false;
      }
      if (!good) continue;
    } else {
      warnings.Add(line, Quoted(written) + " takes a command's name in quotes, \"\" to turn the key off, or { command = ..., priority = ... }");
      continue;
    }

    KeyBinding binding;
    binding.chord = std::move(*parsed.chord);
    binding.line = line;
    binding.written = written;
    CommandPriority usual = CommandPriority::kBrowser;
    if (!id.empty()) {
      if (const CommandInfo* command = FindCommand(id)) {
        binding.target = command->is_action ? KeyTarget::kAction : KeyTarget::kCommand;
        usual = command->priority;
      } else if (std::ranges::find(entry_ids, id) != entry_ids.end()) {
        binding.target = KeyTarget::kEntry;
      } else if (std::ranges::find(inert_entry_ids, id) != inert_entry_ids.end()) {
        // The entry is there, and the browser does not run it from a key (no kind waits while every kind runs). The line is read, says so, and binds nothing.
        warnings.Add(line, Quoted(id) + " is not a url entry, and this version runs only a url entry from a key, so this line is not used");
        continue;
      } else if (id.starts_with("user.") || id.starts_with("crescent.")) {
        warnings.Add(line, "commands.jsonc has no entry " + Quoted(id));
        continue;
      } else {
        warnings.Add(line, "unknown command " + Quoted(id) + " (keybindings.reference.toml lists them)");
        continue;
      }
    }
    binding.id = std::move(id);
    binding.priority = priority.value_or(usual);
    const auto [first, added] = seen.emplace(binding.chord, std::make_pair(written, line));
    if (!added) {
      warnings.Add(line, Quoted(written) + " is the same key as " + Quoted(first->second.first) + " on line " + std::to_string(first->second.second));
      continue;
    }
    if (accepted) accepted->insert(written);
    if (first_line != line) {
      warnings.Add(line, Quoted(written) + " is also written on line " + std::to_string(first_line) + ", which is skipped; this line is used");
    }
    // Windows reads Ctrl+Alt as AltGr, which types characters on many layouts. Bound all the same: only the person knows their layout.
    if (os == Os::kWindows && binding.target != KeyTarget::kNone && (binding.chord.modifiers & kKeyCtrl) && (binding.chord.modifiers & kKeyAlt) &&
        IsPrintableKey(binding.chord.key)) {
      warnings.Add(line, Quoted(written) + " uses Ctrl+Alt, which is AltGr on many Windows keyboard layouts and may stop a character from being typed");
    }
    bindings.push_back(std::move(binding));
  }
  return bindings;
}

}  // namespace

std::span<const std::string> KeyNames() {
  static const std::vector<std::string>* const names = [] {
    auto* list = new std::vector<std::string>();
    for (char c = 'A'; c <= 'Z'; ++c) list->emplace_back(1, c);
    for (char c = '0'; c <= '9'; ++c) list->emplace_back(1, c);
    for (int n = 1; n <= 24; ++n) list->push_back("F" + std::to_string(n));
    for (std::string_view name : kNamedKeys) list->emplace_back(name);
    return list;
  }();
  return *names;
}

ParsedChord ParseKeyChord(std::string_view text, Os os) {
  ParsedChord result;
  const std::string shown = Quoted(text);
  auto refuse = [&](std::string why) {
    result.problem = shown + " " + std::move(why);
    return result;
  };
  if (text.empty() || text.size() > 80) return refuse("is not a key");

  std::vector<std::string_view> parts;
  for (std::string_view rest = text;;) {
    const size_t plus = rest.find('+');
    parts.push_back(rest.substr(0, plus));
    if (plus == std::string_view::npos) break;
    rest.remove_prefix(plus + 1);
  }
  for (std::string_view part : parts) {
    if (part.empty()) return refuse("is not a key: join names with one +, and write the + key as Equal");
    if (part.front() == ' ' || part.back() == ' ') return refuse("is not a key: write it without spaces, such as Mod+Shift+T");
  }

  uint8_t modifiers = 0;
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    const std::string name = Lower(parts[i]);
    uint8_t flag = 0;
    if (name == "mod") {
      flag = os == Os::kMac ? kKeyMeta : kKeyCtrl;
    } else if (name == "cmd") {
      if (os != Os::kMac) return refuse(std::string("cannot exist on ") + OsName(os) + ": there is no Cmd key (Mod is Ctrl there)");
      flag = kKeyMeta;
    } else if (name == "super") {
      if (os == Os::kMac) return refuse("cannot exist on macOS: write Cmd or Mod");
      flag = kKeyMeta;
    } else if (name == "ctrl") {
      flag = kKeyCtrl;
    } else if (name == "alt") {
      flag = kKeyAlt;
    } else if (name == "shift") {
      flag = kKeyShift;
    } else if (name == "fn") {
      if (os != Os::kMac) return refuse(std::string("cannot exist on ") + OsName(os) + ": programs there never see the Fn key");
      flag = kKeyFn;
    } else if (name == "option" || name == "opt") {
      return refuse("is not a key: write Alt");
    } else if (name == "control") {
      return refuse("is not a key: write Ctrl");
    } else if (name == "command" || name == "meta" || name == "win") {
      return refuse("is not a key: write Mod");
    } else {
      return refuse("is not a key: " + Quoted(parts[i]) + " is not Mod, Cmd, Ctrl, Alt, Shift, Fn or Super");
    }
    if (modifiers & flag) return refuse("names the same modifier twice");
    modifiers |= flag;
  }

  std::string typed = Lower(parts.back());
  // W3C's names for the arrows.
  for (std::string_view arrow : {"left", "right", "up", "down"}) {
    if (typed == "arrow" + std::string(arrow)) typed = std::string(arrow);
  }
  std::string key;
  for (const std::string& name : KeyNames()) {
    if (Lower(name) == typed) key = name;
  }
  if (key.empty()) {
    for (const KeyHint& hint : kKeyHints) {
      if (hint.typed == typed) return refuse("is not a key: write " + std::string(hint.name));
    }
    for (std::string_view modifier : {"mod", "cmd", "ctrl", "alt", "shift", "fn", "super"}) {
      if (typed == modifier) return refuse("needs a key after its modifiers");
    }
    return refuse("is not a key");
  }

  const bool function_key = !IsTextKey(key);
  if (os == Os::kMac && function_key && key.size() == 3 && key > "F20") {
    return refuse("cannot exist on macOS: the function keys there are F1 to F20");
  }
  if ((modifiers & kKeyFn) && function_key) {
    return refuse("cannot exist on macOS: Fn is how a keyboard types a function key, so write it without Fn");
  }
  if ((modifiers & kKeyFn) && IsNavigationKey(key)) {
    return refuse("cannot exist on macOS: Fn changes that key into another one (Fn+Left is Home, for example)");
  }
  const bool held = (modifiers & (kKeyCtrl | kKeyAlt | kKeyMeta | kKeyFn)) != 0;
  if (!held && IsTextKey(key) && !(key == "Escape" && (modifiers & kKeyShift))) {
    return refuse("would take a key that pages use for typing or moving; add Mod, Ctrl or Alt");
  }
  result.chord = KeyChord{modifiers, std::move(key)};
  return result;
}

std::string KeyChordText(const KeyChord& chord, Os os) {
  const bool mac = os == Os::kMac;
  std::string out;
  auto add = [&out](std::string_view name) {
    out += name;
    out += '+';
  };
  if (chord.modifiers & (mac ? kKeyMeta : kKeyCtrl)) add("Mod");
  if (!mac && (chord.modifiers & kKeyMeta)) add("Super");
  if (mac && (chord.modifiers & kKeyCtrl)) add("Ctrl");
  if (chord.modifiers & kKeyAlt) add("Alt");
  if (chord.modifiers & kKeyShift) add("Shift");
  if (chord.modifiers & kKeyFn) add("Fn");
  return out + chord.key;
}

std::optional<std::string_view> ReservedKeyUse(const KeyChord& chord, Os os) {
  if (os != Os::kMac && (chord.modifiers & kKeyMeta)) return "belongs to the desktop (every Super key does)";
  const std::span<const Reserved> list = os == Os::kMac     ? std::span<const Reserved>(kReservedMac)
                                         : os == Os::kLinux ? std::span<const Reserved>(kReservedLinux)
                                                            : std::span<const Reserved>(kReservedWindows);
  for (const Reserved& reserved : list) {
    if (reserved.modifiers == chord.modifiers && reserved.key == chord.key) return reserved.use;
  }
  return std::nullopt;
}

std::vector<KeyChord> DefaultKeyChords(const CommandInfo& command, Os os) {
  std::vector<KeyChord> chords;
  for (std::string_view text : SplitChords(DefaultKeys(command, os))) {
    if (ParsedChord parsed = ParseKeyChord(text, os); parsed.chord) chords.push_back(std::move(*parsed.chord));
  }
  return chords;
}

std::span<const PresetKey> ChromePresetKeys() { return kChromePreset; }

const KeyBinding* KeybindingsResolved::Find(const KeyChord& chord) const {
  for (const KeyBinding& binding : keys) {
    if (binding.chord == chord) return &binding;
  }
  return nullptr;
}

const ShownKey* KeybindingsResolved::Shown(std::string_view id) const {
  for (const ShownKey& key : shown) {
    if (key.id == id) return &key;
  }
  return nullptr;
}

std::set<std::string> AcceptedKeybindingLines(std::string_view text, std::string_view section, Os os, std::span<const std::string> entry_ids,
                                              std::span<const std::string> inert_entry_ids) {
  std::set<std::string> accepted;
  internal::Layout layout;
  const ParseResult parsed = internal::ParseWithLayout(text, ParseOptions(), &layout);
  const Value* table = parsed.ok ? parsed.value.Find(section) : nullptr;
  if (!table || !table->IsTable()) return accepted;
  Warnings unused;
  ReadSection(*table, std::string(section), os, entry_ids, inert_entry_ids, Lines(text, layout), unused, &accepted);
  return accepted;
}

KeybindingsResolved ResolveKeybindings(std::string_view text, Os os, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids) {
  KeybindingsResolved out;
  internal::Layout layout;
  const ParseResult parsed = internal::ParseWithLayout(text, ParseOptions(), &layout);
  if (!parsed.ok) return out;  // the loader reports the parse error and keeps the last good text
  const Value& root = parsed.value;
  const Lines lines(text, layout);
  Warnings warnings;

  // ---- The top of the file ----
  bool chrome = false;
  std::set<std::string_view> omitted;
  const std::string_view own = os == Os::kMac ? "macos" : os == Os::kLinux ? "linux" : "windows";
  for (size_t i = 0; i < root.size(); ++i) {
    const std::string& key = root.key(i);
    const Value& value = root.item(i);
    const size_t line = lines.Of(std::string(), key);
    if (key == "preset") {
      if (value.IsString() && (value.string_value() == "arc" || value.string_value() == "chrome")) {
        chrome = value.string_value() == "chrome";
      } else {
        warnings.Add(line, "preset can't be " + (value.IsString() ? Quoted(value.string_value()) : std::string("that")) + "; use \"arc\" or \"chrome\"");
      }
    } else if (key == "omit_defaults") {
      if (!value.IsArray()) {
        warnings.Add(line, "omit_defaults is a list of groups, such as [\"splits\"]");
        continue;
      }
      for (size_t g = 0; g < value.size(); ++g) {
        const Value& item = value.item(g);
        const auto* group = item.IsString() ? std::ranges::find(kCommandGroups, std::string_view(item.string_value())) : std::end(kCommandGroups);
        if (group != std::end(kCommandGroups)) {
          omitted.insert(*group);
        } else {
          warnings.Add(line, "omit_defaults: " + (item.IsString() ? Quoted(item.string_value()) : std::string("a value")) +
                                 " is not a group; the groups are " + GroupList());
        }
      }
    } else if (key != "all" && key != "macos" && key != "linux" && key != "windows") {
      const bool chord = ParseKeyChord(key, os).chord.has_value();
      warnings.Add(line, Quoted(key) + (chord ? " is outside a section; put it under [all]"
                                              : " is not part of keybindings.toml; use preset, omit_defaults, [all], [macos], [linux] and [windows]"));
    } else if (!value.IsTable()) {
      warnings.Add(line, key + " is a section: write [" + key + "] and the keys under it");
    }
  }

  // ---- The sections: [all], then this system's, which wins for the same chord. The others are only checked. ----
  std::map<KeyChord, KeyBinding> file;
  std::vector<KeyChord> written;  // in the order of the lines, [all]'s first, for the key a command shows
  auto apply = [&](std::vector<KeyBinding> bindings) {
    for (KeyBinding& binding : bindings) {
      std::erase(written, binding.chord);
      written.push_back(binding.chord);
      file.insert_or_assign(binding.chord, std::move(binding));
    }
  };
  struct Section {
    std::string_view name;
    Os os;
  };
  const Section sections[] = {{"all", os}, {"macos", Os::kMac}, {"linux", Os::kLinux}, {"windows", Os::kWindows}};
  std::vector<KeyBinding> own_bindings;
  for (const Section& section : sections) {
    const Value* table = root.Find(section.name);
    if (!table || !table->IsTable()) continue;
    std::vector<KeyBinding> bindings = ReadSection(*table, std::string(section.name), section.os, entry_ids, inert_entry_ids, lines, warnings);
    if (section.name == "all") {
      apply(std::move(bindings));
    } else if (section.name == own) {
      own_bindings = std::move(bindings);
    }
  }
  apply(std::move(own_bindings));

  // ---- The layers ----
  std::map<KeyChord, KeyBinding> keys;
  auto omits = [&](std::string_view id) {
    const CommandInfo* command = FindCommand(id);
    return command && omitted.contains(command->group);
  };
  auto take = [&keys](KeyChord chord, KeyTarget target, std::string id, CommandPriority priority, KeySource source) {
    KeyBinding binding;
    binding.chord = chord;
    binding.target = target;
    binding.id = std::move(id);
    binding.priority = priority;
    binding.source = source;
    keys.insert_or_assign(std::move(chord), std::move(binding));
  };
  for (const CommandInfo& command : Commands()) {
    if (!omitted.contains(command.group)) continue;
    for (KeyChord& chord : DefaultKeyChords(command, os)) take(std::move(chord), KeyTarget::kNone, {}, CommandPriority::kBrowser, KeySource::kOmitted);
  }
  std::vector<KeyChord> preset_order;
  if (chrome) {
    for (const PresetKey& entry : kChromePreset) {
      if (!(os == Os::kMac ? entry.macos : os == Os::kLinux ? entry.linux_keys : entry.windows)) continue;
      ParsedChord chord = ParseKeyChord(entry.chord, os);
      if (!chord.chord) continue;
      const CommandInfo* command = entry.id.empty() ? nullptr : FindCommand(entry.id);
      if (command && !omits(entry.id)) {
        if (os != Os::kMac || std::ranges::find(kMacSecondPresetKeys, entry.chord) == std::end(kMacSecondPresetKeys)) preset_order.push_back(*chord.chord);
        take(std::move(*chord.chord), KeyTarget::kCommand, std::string(entry.id), command->priority, KeySource::kPreset);
      } else {
        take(std::move(*chord.chord), KeyTarget::kNone, {}, CommandPriority::kBrowser, KeySource::kPreset);
      }
    }
  }
  for (const KeyChord& chord : written) keys.insert_or_assign(chord, file.at(chord));

  // ---- The key each command shows, and the shipped keys that must be held ----
  std::vector<KeyBinding> held;
  for (const CommandInfo& command : Commands()) {
    if (command.is_action) continue;
    std::optional<KeyChord> mine;
    for (const std::vector<KeyChord>* order : {&written, &preset_order}) {
      for (const KeyChord& chord : *order) {
        const auto found = keys.find(chord);
        if (!mine && found != keys.end() && found->second.id == command.id) mine = chord;
      }
    }
    const std::vector<KeyChord> shipped = DefaultKeyChords(command, os);
    std::optional<KeyChord> free;
    bool lost = false;
    for (const KeyChord& chord : shipped) {
      const auto found = keys.find(chord);
      if (found != keys.end() && found->second.id != command.id) {
        lost = true;
      } else if (!free) {
        free = chord;
      }
    }
    if (!mine && !lost) continue;
    out.shown.push_back({std::string(command.id), mine ? mine : free});
    for (const KeyChord& chord : shipped) {
      if (keys.contains(chord)) continue;
      KeyBinding binding;
      binding.chord = chord;
      binding.target = KeyTarget::kCommand;
      binding.id = std::string(command.id);
      binding.priority = command.priority;
      binding.source = KeySource::kShipped;
      held.push_back(std::move(binding));
    }
  }
  for (KeyBinding& binding : held) keys.emplace(binding.chord, std::move(binding));
  for (auto& [chord, binding] : keys) out.keys.push_back(std::move(binding));
  warnings.Finish(out);
  return out;
}

std::vector<std::string> KeybindingsClashWarnings(const KeybindingsResolved& resolved, std::span<const SettingsKey> settings, Os os) {
  std::vector<std::pair<size_t, std::string>> found;
  for (const KeyBinding& binding : resolved.keys) {
    if (binding.source != KeySource::kFile) continue;
    const std::string line = "line " + std::to_string(binding.line) + ": ";
    // Settings' choice for the key itself comes first: it decides what the key does.
    const auto holder = std::ranges::find_if(settings, [&](const SettingsKey& key) { return key.chord == binding.chord; });
    if (holder != settings.end()) {
      if (holder->id == binding.id) continue;
      found.emplace_back(binding.line, line + Quoted(binding.written.empty() ? KeyChordText(binding.chord, os) : binding.written) + " is " + holder->id +
                                           " in Settings > Shortcuts, which wins");
      continue;
    }
    const auto command = std::ranges::find_if(settings, [&](const SettingsKey& key) { return !binding.id.empty() && key.id == binding.id; });
    if (command != settings.end()) {
      found.emplace_back(binding.line, line + binding.id + " has its own " + (command->chord ? "key" : "empty key") +
                                           " in Settings > Shortcuts, which wins; reset it there to use this line");
    }
  }
  std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<std::string> warnings;
  for (auto& [line, message] : found) warnings.push_back(std::move(message));
  return warnings;
}

}  // namespace crescent::config
