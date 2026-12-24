// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/keybindings_map.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <set>
#include <utility>

#include "native/core/config/boost_files.h"
#include "native/core/config/internal.h"
#include "native/core/config/mode_ids.h"
#include "native/core/config/mod_panel_ids.h"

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
    {"Mod+Shift+2", "", true, false, true},
    {"Mod+E", "", true, false, false},
    // Little Crescent took Add Split View's key on macOS (Arc's New Little Arc Window).
    {"Mod+Alt+N", "split.create", true, false, false},
    // Inspect Element's key while Mod+Shift+C is Copy Clean URL: Windows has no Ctrl+Alt, which is AltGr there.
    {"Mod+Alt+C", "", false, true, false},
    {"Mod+Shift+4", "", false, false, true},
    // Settings has no key in Chrome for Windows.
    {"Mod+Comma", "", false, false, true},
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

// ---- Triggers ----

constexpr std::string_view kHoldModifiers[] = {"Alt", "Ctrl", "Shift", "Cmd", "Fn"};
constexpr std::string_view kMouseButtons[] = {"4", "5"};
constexpr std::string_view kGestures[] = {"swipe3_left", "swipe3_right", "swipe3_up", "swipe3_down"};

// Other names for a modifier, with the one to hold.
constexpr KeyHint kHoldHints[] = {{"option", "Alt"}, {"opt", "Alt"},     {"control", "Ctrl"}, {"command", "Cmd"},
                                  {"meta", "Cmd"},   {"super", "Cmd"},   {"win", "Cmd"},      {"mod", "Cmd"}};

// The switch (KeyTriggerActs), in the order of KeyTriggerKind: chord, sequence, hold, mouse button, gesture. A version that runs a kind turns it on here.
std::array<bool, 5> g_trigger_acts = {true, true, true, true, true};

// What a chord the system keeps is told.
std::string Kept(std::string_view written, std::string_view use, Os os) {
  return Quoted(written) + " " + std::string(use) + " on " + OsName(os) + ", so Crescent can't use it";
}

// A chord as written, for one system. `plain_ok`: a key people type with may stand alone (a later stroke of a sequence).
ParsedChord ReadChord(std::string_view text, Os os, bool plain_ok) {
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
  if (!plain_ok && !held && IsTextKey(key) && !(key == "Escape" && (modifiers & kKeyShift))) {
    return refuse("would take a key that pages use for typing or moving; add Mod, Ctrl or Alt");
  }
  result.chord = KeyChord{modifiers, std::move(key)};
  return result;
}

// Two words that together name one key or modifier: a side and a modifier, the names of more than one word the reader or people use, and the same ones turned
// round. All lowercase. "f" with a function key's number, and "num" with a number, are told by OneKeyName.
constexpr std::string_view kSides[] = {"left", "right"};
constexpr std::string_view kSidedModifiers[] = {"mod", "cmd", "command", "meta", "win", "super", "ctrl", "control", "alt", "option", "opt", "shift", "fn"};
constexpr std::string_view kTwoWordNames[] = {
    "left arrow",    "right arrow",   "up arrow",     "down arrow",   "arrow left", "arrow right", "arrow up",     "arrow down",    "page up",
    "page down",     "pg up",         "pg dn",        "pg down",      "left bracket", "right bracket", "bracket left", "bracket right", "back space",
    "back slash",    "back quote",    "semi colon",   "num lock",     "num pad"};

bool OneKeyName(const std::string& first, const std::string& second) {
  if (std::ranges::find(kTwoWordNames, first + " " + second) != std::end(kTwoWordNames)) return true;
  auto sided = [](const std::string& side, const std::string& modifier) {
    return std::ranges::find(kSides, side) != std::end(kSides) && std::ranges::find(kSidedModifiers, modifier) != std::end(kSidedModifiers);
  };
  if (sided(first, second) || sided(second, first)) return true;
  // "F 1" is a function key's name only where the joined name is one: F0 and F25 are not, so "Mod+F 0" stays a sequence.
  if (first == "f" && std::ranges::any_of(KeyNames(), [&](const std::string& name) { return Lower(name) == "f" + second; })) return true;
  const bool number = !second.empty() && std::ranges::all_of(second, [](char c) { return c >= '0' && c <= '9'; });
  return number && (first == "num" || first == "numpad");
}

// The two words of a spaced line that together name one key ("Right Shift", "F 1"), as written; empty when no two do. Such a line is one chord with a mistake in
// it and never a sequence: the word that ends one part and the word that starts the next are looked at, whatever modifiers stand before and after them.
std::string KeyNameInTwoWords(std::string_view text) {
  std::string_view before;
  for (std::string_view rest = text;;) {
    const size_t space = rest.find(' ');
    const std::string_view part = rest.substr(0, space);
    if (!part.empty()) {
      const std::string_view last = before.substr(before.rfind('+') + 1);
      const std::string_view first = part.substr(0, part.find('+'));
      if (!before.empty() && OneKeyName(Lower(last), Lower(first))) return std::string(last) + " " + std::string(first);
      before = part;
    }
    if (space == std::string_view::npos) return {};
    rest.remove_prefix(space + 1);
  }
}

// The strokes of a sequence, or none when the text is not written as one. It is written as one only when a key comes first and each part after it is a key, or
// an attempt at one with a "+" ("Cmd+Nope"), and no two words of it read as one key's name. Anything else with spaces in it is one chord with a mistake, and is
// told what it always was ("Mod + K", "Mod+Page Up", "Mod+F 1").
std::vector<std::string_view> SequenceStrokes(std::string_view text, Os os) {
  std::vector<std::string_view> strokes;
  // Three strokes of the longest chord are far below this.
  if (text.size() > 250 || text.find(' ') == std::string_view::npos || !KeyNameInTwoWords(text).empty()) return {};
  for (std::string_view rest = text;;) {
    const size_t space = rest.find(' ');
    const std::string_view stroke = rest.substr(0, space);
    if (stroke.empty() || stroke.front() == '+' || stroke.back() == '+') return {};
    const bool attempt = !strokes.empty() && stroke.find('+') != std::string_view::npos;
    if (!attempt && !ReadChord(stroke, os, /*plain_ok=*/true).chord) return {};
    strokes.push_back(stroke);
    if (space == std::string_view::npos) break;
    rest.remove_prefix(space + 1);
  }
  return strokes;
}

ParsedTrigger ReadSequence(std::string_view text, const std::vector<std::string_view>& strokes, Os os) {
  ParsedTrigger result;
  auto refuse = [&](std::string why) {
    result.problem = Quoted(text) + " " + std::move(why);
    return result;
  };
  if (strokes.size() > kMaxSequenceStrokes) return refuse("has " + std::to_string(strokes.size()) + " keys; a sequence is two or three");
  KeyTrigger trigger;
  trigger.kind = KeyTriggerKind::kSequence;
  for (size_t i = 0; i < strokes.size(); ++i) {
    ParsedChord parsed = ReadChord(strokes[i], os, /*plain_ok=*/true);
    if (parsed.chord && parsed.chord->key == "Escape") return refuse("is not a sequence: Escape ends a wait, so no stroke can be Escape");
    // The first stroke is a chord like any other.
    if (parsed.chord && i == 0) parsed = ParseKeyChord(strokes[i], os);
    if (!parsed.chord) return refuse("is not a sequence: " + parsed.problem);
    if (const auto use = ReservedKeyUse(*parsed.chord, os)) return refuse("is not a sequence: " + Kept(strokes[i], *use, os));
    trigger.strokes.push_back(std::move(*parsed.chord));
  }
  if (os != Os::kMac) return refuse(std::string("cannot be used on ") + OsName(os) + ": sequences work on macOS only for now");
  result.trigger = std::move(trigger);
  return result;
}

KeyTrigger DeviceTrigger(KeyTriggerKind kind, std::string_view device) {
  KeyTrigger trigger;
  trigger.kind = kind;
  trigger.device = std::string(device);
  return trigger;
}

ParsedTrigger ReadHold(std::string_view text, std::string_view name, Os os) {
  ParsedTrigger result;
  const std::string typed = Lower(name);
  for (std::string_view modifier : kHoldModifiers) {
    if (Lower(modifier) != typed) continue;
    if (os != Os::kMac) {
      result.problem = Quoted(text) + " cannot be used on " + OsName(os) + ": holding a key works on macOS only";
    } else {
      result.trigger = DeviceTrigger(KeyTriggerKind::kHold, modifier);
    }
    return result;
  }
  for (const KeyHint& hint : kHoldHints) {
    if (hint.typed == typed) {
      result.problem = Quoted(text) + " is not a key: write hold:" + std::string(hint.name);
      return result;
    }
  }
  result.problem = "hold works with one modifier key for now";
  return result;
}

ParsedTrigger ReadMouse(std::string_view text, std::string_view name) {
  ParsedTrigger result;
  for (std::string_view button : kMouseButtons) {
    if (button != name) continue;
    result.trigger = DeviceTrigger(KeyTriggerKind::kMouse, button);
    return result;
  }
  result.problem = Quoted(text) + " is not a button Crescent can use: only mouse:4 (back) and mouse:5 (forward)";
  return result;
}

ParsedTrigger ReadGesture(std::string_view text, std::string_view name, Os os) {
  ParsedTrigger result;
  const std::string typed = Lower(name);
  for (std::string_view gesture : kGestures) {
    if (gesture != typed) continue;
    if (os != Os::kMac) {
      result.problem = Quoted(text) + " cannot be used on " + OsName(os) + ": three-finger swipes work on macOS only";
    } else {
      result.trigger = DeviceTrigger(KeyTriggerKind::kGesture, gesture);
    }
    return result;
  }
  result.problem = Quoted(text) + " is not a gesture Crescent knows: use gesture:swipe3_left, swipe3_right, swipe3_up or swipe3_down";
  return result;
}

// The command that ships with a chord, or none (the registry gives a key to one command on each system).
const CommandInfo* ShippedHolder(const KeyChord& chord, Os os) {
  for (const CommandInfo& command : Commands()) {
    const std::vector<KeyChord> chords = DefaultKeyChords(command, os);
    if (std::ranges::find(chords, chord) != chords.end()) return &command;
  }
  return nullptr;
}

KeyTrigger ChordTrigger(const KeyChord& chord) {
  KeyTrigger trigger;
  trigger.strokes = {chord};
  return trigger;
}

// What is said of a line that takes a mouse button or a swipe from what it did, or empty.
std::string Replaced(const KeyBinding& binding) {
  const std::string_view was = TriggerDefault(binding.trigger);
  if (was.empty()) return {};
  return std::string(binding.target == KeyTarget::kNone ? "turns off " : "replaces ") + std::string(was) +
         (binding.trigger.kind == KeyTriggerKind::kMouse ? " on that button" : " on that swipe");
}

// What a later line says of a trigger replaces an earlier one's, and counts as written where the later one is.
void Apply(std::map<KeyTrigger, KeyBinding>& file, std::vector<KeyTrigger>& written, std::vector<KeyBinding> bindings) {
  for (KeyBinding& binding : bindings) {
    std::erase(written, binding.trigger);
    written.push_back(binding.trigger);
    file.insert_or_assign(binding.trigger, std::move(binding));
  }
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
      // all = { ... }: a key may stand below the line the table starts on, after a value of several lines.
      if (path.size() != 1) continue;
      for (const internal::InlineKeyInfo& key : keyval.inline_keys) Note({path[0], key.name}, key.begin);
    }
  }

  // The line of `section`.`key`, or of a top-level `key` when `section` is empty.
  size_t Of(const std::string& section, const std::string& key) const {
    if (section.empty()) {
      const auto found = top_.find(key);
      return found == top_.end() ? 1 : found->second;
    }
    if (const auto found = pairs_.find({section, key}); found != pairs_.end()) return found->second;
    return Of(std::string(), section);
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

struct Warning {
  size_t line = 0;
  std::string message;
  std::optional<Os> elsewhere;  // true on that system, whose section was checked, and not of the keys here
  bool shared = false;          // `elsewhere`, about a line outside that system's section
  bool operator==(const Warning&) const = default;
};

struct Warnings {
  // Kept in the order of the lines they name, so that a long list is cut at the file's end.
  std::vector<Warning> found;
  std::vector<KeyNote> hints;  // notes about lines that have a warning
  void Add(size_t line, std::string message) { found.push_back({line, std::move(message), std::nullopt, false}); }
  // `every`, when given, gets them all, without the line numbers. What is true of another system says so; in the list, a line under that system's own header does not
  // need to.
  void Finish(KeybindingsResolved& out, std::vector<KeyNote>* every) {
    std::ranges::stable_sort(found, {}, &Warning::line);
    for (const Warning& warning : found) {
      const std::string there = warning.elsewhere ? "on " + std::string(OsName(*warning.elsewhere)) + ": " : std::string();
      if (every) every->push_back({warning.line, there + warning.message});
      if (out.first_warning.empty()) out.first_warning = "line " + std::to_string(warning.line) + ": " + there + warning.message;
      if (out.warnings.size() < kMaxKeybindingsWarnings) {
        out.warnings.push_back("line " + std::to_string(warning.line) + ": " + (warning.shared ? there : std::string()) + warning.message);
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

// The kind of trigger a text is written as, right or wrong.
KeyTriggerKind WrittenKind(std::string_view text, Os os) {
  const std::string lower = Lower(text);
  if (lower.starts_with("hold:")) return KeyTriggerKind::kHold;
  if (lower.starts_with("mouse:")) return KeyTriggerKind::kMouse;
  if (lower.starts_with("gesture:")) return KeyTriggerKind::kGesture;
  return SequenceStrokes(text, os).empty() ? KeyTriggerKind::kChord : KeyTriggerKind::kSequence;
}

// The lines of a section's keys, good or not, and the ones of them past the limit.
struct SectionLines {
  std::vector<size_t> all, past;
};

// One section's good lines, in the order they are written. `accepted` gets each of them as written; a line that repeats a key is not one.
std::vector<KeyBinding> ReadSection(const Value& table, const std::string& section, Os os, std::span<const std::string> entry_ids,
                                    std::span<const std::string> inert_entry_ids, const Lines& lines, Warnings& warnings, std::set<std::string>* accepted = nullptr,
                                    SectionLines* where = nullptr) {
  std::vector<KeyBinding> bindings;
  std::map<KeyTrigger, std::pair<std::string, size_t>> seen;  // trigger -> how and where the line in use is written
  std::map<KeyTrigger, size_t> tried;                         // trigger -> the first line that names it, good or not
  // In the order of the lines (a [section."chord"] table may be written after later plain lines).
  std::vector<std::pair<size_t, size_t>> order;
  for (size_t i = 0; i < table.size(); ++i) order.emplace_back(lines.Of(section, table.key(i)), i);
  std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  for (size_t i = 0; where && i < order.size(); ++i) {
    where->all.push_back(order[i].first);
    if (i >= kMaxKeybindingLines) where->past.push_back(order[i].first);
  }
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
    ParsedTrigger parsed = ParseKeyTrigger(written, os);
    if (!parsed.trigger) {
      warnings.Add(line, parsed.problem);
      if (WrittenKind(written, os) == KeyTriggerKind::kChord) {
        if (const std::string name = KeyNameInTwoWords(written); !name.empty()) {
          warnings.hints.push_back({line, Quoted(name) + " reads as one key, so this cannot be written as a sequence"});
        }
      }
      continue;
    }
    const size_t first_line = tried.emplace(*parsed.trigger, line).first->second;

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
    binding.trigger = std::move(*parsed.trigger);
    if (binding.trigger.kind == KeyTriggerKind::kChord) binding.chord = binding.trigger.strokes.front();
    binding.line = line;
    binding.written = written;
    CommandPriority usual = CommandPriority::kBrowser;
    if (!id.empty()) {
      if (id.starts_with(kModeKeyPrefix)) {
        // Whether modes/ has this mode is not asked here: a key for a mode that is not there says so when it is pressed.
        if (!IsModeId(std::string_view(id).substr(kModeKeyPrefix.size()))) {
          warnings.Add(line, Quoted(id) + " is not a mode's name (lowercase letters, digits and -, as modes/<name>.toml)");
          continue;
        }
        binding.target = KeyTarget::kMode;
      } else if (const CommandInfo* command = FindCommand(id)) {
        binding.target = command->is_action ? KeyTarget::kAction : KeyTarget::kCommand;
        usual = command->priority;
      } else if (id != kModPanelsKnown && (std::ranges::find(entry_ids, id) != entry_ids.end() || ParseBoostCommandId(id))) {
        // A SuperBoost's command ("boost.<id>.<name>") is one whether or not its boost is here now: the key does nothing where there is no such command.
        binding.target = KeyTarget::kEntry;
      } else if (IsModPanelCommandId(id) && std::ranges::find(entry_ids, kModPanelsKnown) == entry_ids.end()) {
        binding.target = KeyTarget::kEntry;  // nothing is known of mods here (mod_panel_ids.h)
      } else if (IsModPanelCommandId(id)) {
        warnings.Add(line, ModPanelNotOnText(id) + ", so " + Quoted(id) + " is not used");
        continue;
      } else if (std::ranges::find(inert_entry_ids, id) != inert_entry_ids.end()) {
        // The entry is there, and no key runs it (a provider). The line is read, says so, and binds nothing.
        warnings.Add(line, Quoted(id) + " is a provider, which runs only after its alias in the command bar, so this line is not used");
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
    const auto [first, added] = seen.emplace(binding.trigger, std::make_pair(written, line));
    if (!added) {
      warnings.Add(line, Quoted(written) + " is the same key as " + Quoted(first->second.first) + " on line " + std::to_string(first->second.second));
      continue;
    }
    if (accepted && binding.trigger.kind == KeyTriggerKind::kChord) accepted->insert(written);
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

// The triggers of one system's lines ([all]'s, then its own section's) checked against each other. Returns the ones that are not chords, in the order of their
// lines. `skipped` gets the lines of the sequences the limit or a clash leaves out, each with its trigger: a line of [all] may name the same one. While sequences act, `prefixes` gets the first chords they take, and a line that binds
// such a chord alone is warned about: the sequence has the chord. `section_lines` are the lines of another system's section while it is checked, else none.
std::vector<KeyBinding> CheckTriggers(const std::map<KeyTrigger, KeyBinding>& file, const std::vector<KeyTrigger>& written, Os os,
                                      const std::set<size_t>& section_lines, Warnings& warnings, std::set<std::pair<size_t, KeyTrigger>>& skipped,
                                      std::map<KeyChord, size_t>& prefixes) {
  std::vector<KeyBinding> others;
  for (const KeyTrigger& trigger : written) {
    if (trigger.kind != KeyTriggerKind::kChord) others.push_back(file.at(trigger));
  }
  std::ranges::stable_sort(others, {}, &KeyBinding::line);

  // The limit first, so that only a sequence that can be used skips another. A sequence turned off does not count and clashes with nothing.
  std::vector<const KeyBinding*> counted;
  for (const KeyBinding& binding : others) {
    if (binding.trigger.kind == KeyTriggerKind::kSequence && binding.target != KeyTarget::kNone) counted.push_back(&binding);
  }
  if (counted.size() > kMaxKeySequences) {
    const std::string too_many = "there are more than " + std::to_string(kMaxKeySequences) + " sequences; this one and the ones after it are ignored";
    warnings.Add(counted[kMaxKeySequences]->line, too_many);
    // What [all] has alone is not said for another system's section, so the section's first ignored line is said too.
    for (size_t i = kMaxKeySequences + 1; i < counted.size(); ++i) {
      if (section_lines.contains(counted[i]->line) && !section_lines.contains(counted[kMaxKeySequences]->line)) {
        warnings.Add(counted[i]->line, too_many);
        break;
      }
    }
    for (size_t i = kMaxKeySequences; i < counted.size(); ++i) skipped.emplace(counted[i]->line, counted[i]->trigger);
    counted.resize(kMaxKeySequences);
  }
  // Of two sequences where one is the start of the other, the longer is skipped.
  for (const KeyBinding* longer : counted) {
    for (const KeyBinding* shorter : counted) {
      const std::vector<KeyChord>& a = shorter->trigger.strokes;
      const std::vector<KeyChord>& b = longer->trigger.strokes;
      if (a.size() >= b.size() || !std::equal(a.begin(), a.end(), b.begin())) continue;
      warnings.Add(longer->line, KeyTriggerText(longer->trigger, os) + " starts with the whole sequence on line " + std::to_string(shorter->line) +
                                     ", so it cannot run " + longer->id);
      skipped.emplace(longer->line, longer->trigger);
      break;
    }
  }

  std::vector<KeyBinding> used;
  for (const KeyBinding& binding : others) {
    if (binding.trigger.kind == KeyTriggerKind::kSequence) {
      if (binding.target == KeyTarget::kNone || skipped.contains({binding.line, binding.trigger})) continue;
      if (KeyTriggerActs(KeyTriggerKind::kSequence)) prefixes.emplace(binding.trigger.strokes.front(), binding.line);
    }
    used.push_back(binding);
  }
  // A sequence takes its first chord: a line that binds that chord alone is skipped.
  for (const auto& [chord, line] : prefixes) {
    const auto lone = file.find(ChordTrigger(chord));
    if (lone == file.end() || lone->second.target == KeyTarget::kNone) continue;
    warnings.Add(lone->second.line, KeyChordText(chord, os) + " starts the sequence on line " + std::to_string(line) + ", so it cannot run " + lone->second.id + " alone");
  }
  return used;
}

// The lines in use that name an entry past kMaxKeybindingEntries: `file` has the chords, `others` the triggers that are not one.
std::vector<KeyBinding> PastEntries(const std::map<KeyTrigger, KeyBinding>& file, const std::vector<KeyBinding>& others) {
  std::vector<const KeyBinding*> in_turn;
  for (const auto& [trigger, binding] : file) {
    if (trigger.kind == KeyTriggerKind::kChord && binding.target == KeyTarget::kEntry) in_turn.push_back(&binding);
  }
  for (const KeyBinding& binding : others) {
    if (KeyTriggerActs(binding.trigger.kind) && binding.target == KeyTarget::kEntry) in_turn.push_back(&binding);
  }
  std::ranges::stable_sort(in_turn, {}, [](const KeyBinding* binding) {
    const KeyTriggerKind kind = binding->trigger.kind;
    return std::pair(kind == KeyTriggerKind::kChord ? 0 : kind == KeyTriggerKind::kHold ? 2 : 1, binding->line);
  });
  std::set<std::string_view> entries;
  std::vector<KeyBinding> past;
  for (const KeyBinding* binding : in_turn) {
    if (entries.contains(binding->id)) continue;
    if (entries.size() < kMaxKeybindingEntries) {
      entries.insert(binding->id);
    } else {
      past.push_back(*binding);
    }
  }
  return past;
}

}  // namespace

bool KeyTriggerActs(KeyTriggerKind kind) { return g_trigger_acts[static_cast<size_t>(kind)]; }

bool SetKeyTriggerActsForTesting(KeyTriggerKind kind, bool acts) { return std::exchange(g_trigger_acts[static_cast<size_t>(kind)], acts); }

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

ParsedChord ParseKeyChord(std::string_view text, Os os) { return ReadChord(text, os, /*plain_ok=*/false); }

std::span<const std::string_view> HoldModifierNames() { return kHoldModifiers; }
std::span<const std::string_view> MouseButtonNames() { return kMouseButtons; }
std::span<const std::string_view> GestureNames() { return kGestures; }

ParsedTrigger ParseKeyTrigger(std::string_view text, Os os) {
  switch (WrittenKind(text, os)) {
    case KeyTriggerKind::kHold:
      return ReadHold(text, text.substr(5), os);
    case KeyTriggerKind::kMouse:
      return ReadMouse(text, text.substr(6));
    case KeyTriggerKind::kGesture:
      return ReadGesture(text, text.substr(8), os);
    case KeyTriggerKind::kSequence:
      return ReadSequence(text, SequenceStrokes(text, os), os);
    case KeyTriggerKind::kChord:
      break;
  }
  ParsedTrigger result;
  ParsedChord parsed = ParseKeyChord(text, os);
  if (!parsed.chord) {
    result.problem = std::move(parsed.problem);
  } else if (const auto use = ReservedKeyUse(*parsed.chord, os)) {
    result.problem = Kept(text, *use, os);
  } else {
    result.trigger = ChordTrigger(*parsed.chord);
  }
  return result;
}

std::string_view TriggerDefault(const KeyTrigger& trigger) {
  if (trigger.kind == KeyTriggerKind::kMouse) return trigger.device == "4" ? "Back" : "Forward";
  if (trigger.kind != KeyTriggerKind::kGesture) return {};
  if (trigger.device == "swipe3_left") return "Back";
  if (trigger.device == "swipe3_right") return "Forward";
  return {};
}

std::string KeyTriggerText(const KeyTrigger& trigger, Os os) {
  switch (trigger.kind) {
    case KeyTriggerKind::kHold:
      return "hold:" + trigger.device;
    case KeyTriggerKind::kMouse:
      return "mouse:" + trigger.device;
    case KeyTriggerKind::kGesture:
      return "gesture:" + trigger.device;
    case KeyTriggerKind::kChord:
    case KeyTriggerKind::kSequence:
      break;
  }
  std::string out;
  for (const KeyChord& stroke : trigger.strokes) {
    if (!out.empty()) out += ' ';
    out += KeyChordText(stroke, os);
  }
  return out;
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

bool DefaultKeyIsFree(const KeyChord& chord, std::string_view command_id, const KeybindingsResolved* resolved, Os os) {
  if (ReservedKeyUse(chord, os)) return false;
  const uint8_t mod = os == Os::kMac ? kKeyMeta : kKeyCtrl;
  const bool edits = (chord.modifiers == mod && (chord.key == "C" || chord.key == "V" || chord.key == "X" || chord.key == "A" || chord.key == "Z")) ||
                     (chord.modifiers == (mod | kKeyShift) && (chord.key == "V" || chord.key == "Z"));
  if (edits) return false;
  for (const CommandInfo& command : Commands()) {
    const std::vector<KeyChord> shipped = DefaultKeyChords(command, os);
    if (std::ranges::find(shipped, chord) != shipped.end()) return false;
  }
  for (const PresetKey& preset : kChromePreset) {
    const bool here = os == Os::kMac ? preset.macos : os == Os::kWindows ? preset.windows : preset.linux_keys;
    if (here && ParseKeyChord(preset.chord, os).chord == chord) return false;
  }
  if (!resolved) return true;
  if (resolved->Find(chord)) return false;
  return std::ranges::none_of(resolved->keys, [&](const KeyBinding& binding) { return binding.source == KeySource::kFile && binding.id == command_id; });
}

const KeyBinding* KeybindingsResolved::Find(const KeyChord& chord) const {
  for (const KeyBinding& binding : keys) {
    if (binding.chord == chord) return &binding;
  }
  return nullptr;
}

const KeyBinding* KeybindingsResolved::FindTrigger(const KeyTrigger& trigger) const {
  for (const KeyBinding& binding : triggers) {
    if (binding.trigger == trigger) return &binding;
  }
  return nullptr;
}

const ShownKey* KeybindingsResolved::Shown(std::string_view id) const {
  for (const ShownKey& key : shown) {
    if (key.id == id) return &key;
  }
  return nullptr;
}

bool SameButForLines(KeybindingsResolved a, KeybindingsResolved b) {
  for (KeybindingsResolved* resolved : {&a, &b}) {
    for (std::vector<KeyBinding>* bindings : {&resolved->keys, &resolved->triggers, &resolved->beneath}) {
      for (KeyBinding& binding : *bindings) binding.line = 0;
    }
    for (KeyNote& note : resolved->notes) note.line = 0;
  }
  return a == b;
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

namespace {

// ResolveKeybindings. `sequences_take`: a sequence that acts has its first chord. `reading`, when given, gets what became of each line, but not the result itself.
KeybindingsResolved Resolve(std::string_view text, Os os, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids,
                            bool sequences_take, KeybindingsReading* reading = nullptr) {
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
        if (reading) reading->preset_line = line;
      } else {
        warnings.Add(line, "preset can't be " + (value.IsString() ? Quoted(value.string_value()) : std::string("that")) + "; use \"arc\" or \"chrome\"");
      }
    } else if (key == "omit_defaults") {
      if (!value.IsArray()) {
        warnings.Add(line, "omit_defaults is a list of groups, such as [\"splits\"]");
        continue;
      }
      if (reading) reading->omit_line = line;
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
      // A chord by how it is written, one the system keeps included: what is wrong here is that it is outside a section.
      const bool chord = ParseKeyChord(key, os).chord.has_value() || ParseKeyTrigger(key, os).trigger.has_value();
      warnings.Add(line, Quoted(key) + (chord ? " is outside a section; put it under [all]"
                                              : " is not part of keybindings.toml; use preset, omit_defaults, [all], [macos], [linux] and [windows]"));
    } else if (!value.IsTable()) {
      warnings.Add(line, key + " is a section: write [" + key + "] and the keys under it");
    }
  }

  // ---- The sections: [all], then this system's, which wins for the same trigger. The others are only checked. ----
  struct Section {
    std::string_view name;
    Os os;
  };
  const Section sections[] = {{"all", os}, {"macos", Os::kMac}, {"linux", Os::kLinux}, {"windows", Os::kWindows}};
  std::map<KeyTrigger, KeyBinding> file;
  std::vector<KeyTrigger> written;  // in the order of the lines, [all]'s first, for the key a command shows
  std::vector<std::pair<size_t, KeyTrigger>> waiting;  // lines of a kind the browser does not act on yet: their line and trigger
  auto apply_here = [&](std::vector<KeyBinding> bindings) {
    for (const KeyBinding& binding : bindings) {
      if (reading) reading->rows.push_back({binding, KeyRowUse::kUsed, 0});
      if (!KeyTriggerActs(binding.trigger.kind)) waiting.emplace_back(binding.line, binding.trigger);
    }
    Apply(file, written, std::move(bindings));
  };
  std::vector<KeyBinding> own_bindings;
  for (const Section& section : sections) {
    const Value* table = root.Find(section.name);
    if (!table || !table->IsTable()) continue;
    SectionLines where;
    const size_t warned = warnings.found.size();
    std::vector<KeyBinding> bindings =
        ReadSection(*table, std::string(section.name), section.os, entry_ids, inert_entry_ids, lines, warnings, /*accepted=*/nullptr, reading ? &where : nullptr);
    if (reading) {
      const bool here = section.name == "all" || section.name == own;
      std::vector<size_t>& to = here ? reading->past_keys : reading->other_lines;
      const std::vector<size_t>& from = here ? where.past : where.all;
      to.insert(to.end(), from.begin(), from.end());
    }
    if (section.name == "all") {
      apply_here(std::move(bindings));
    } else if (section.name == own) {
      own_bindings = std::move(bindings);
    } else {
      for (size_t i = warned; i < warnings.found.size(); ++i) warnings.found[i].elsewhere = section.os;
      // What clashes there is said here too, by that system's rules. Nothing of it is applied. What [all] says there without this section, mistakes and clashes,
      // is not this system's.
      std::map<KeyTrigger, KeyBinding> shared, there;
      std::vector<KeyTrigger> shared_order, order;
      if (const Value* all = root.Find("all"); all && all->IsTable()) {
        Warnings unused;
        Apply(shared, shared_order, ReadSection(*all, "all", section.os, entry_ids, inert_entry_ids, lines, unused));
        there = shared;
        order = shared_order;
      }
      std::set<size_t> section_lines;
      for (const KeyBinding& binding : bindings) section_lines.insert(binding.line);
      Apply(there, order, std::move(bindings));
      auto clashes = [&section](const std::map<KeyTrigger, KeyBinding>& file_there, const std::vector<KeyTrigger>& written_there,
                                const std::set<size_t>& lines_there) {
        Warnings found;
        std::set<std::pair<size_t, KeyTrigger>> skipped;
        std::map<KeyChord, size_t> prefixes;
        CheckTriggers(file_there, written_there, section.os, lines_there, found, skipped, prefixes);
        return found.found;
      };
      const auto of_all = clashes(shared, shared_order, {});
      for (auto& found : clashes(there, order, section_lines)) {
        if (std::ranges::find(of_all, found) != of_all.end()) continue;
        found.elsewhere = section.os;
        found.shared = !section_lines.contains(found.line);
        warnings.found.push_back(std::move(found));
      }
    }
  }
  apply_here(std::move(own_bindings));

  // ---- Sequences, holds, buttons and gestures ----
  std::set<std::pair<size_t, KeyTrigger>> skipped;
  std::map<KeyChord, size_t> prefixes;  // the first chords sequences take, while they act -> the first such line
  // What the lines were before some name an entry too many. Those go, and the rest is checked again without them: a sequence that is gone takes no key.
  const std::map<KeyTrigger, KeyBinding> file_as_written = reading ? file : std::map<KeyTrigger, KeyBinding>();
  std::set<std::pair<size_t, KeyTrigger>> past_entries;
  for (;;) {
    Warnings found;
    skipped.clear();
    prefixes.clear();
    out.triggers = CheckTriggers(file, written, os, /*section_lines=*/{}, found, skipped, prefixes);
    const std::vector<KeyBinding> over = PastEntries(file, out.triggers);
    if (over.empty()) {
      warnings.found.insert(warnings.found.end(), found.found.begin(), found.found.end());
      break;
    }
    for (const KeyBinding& binding : over) {
      warnings.Add(binding.line, Quoted(binding.written) + " is ignored: the file already has keys for " + std::to_string(kMaxKeybindingEntries) +
                                     " entries, and there can be no more");
      past_entries.emplace(binding.line, binding.trigger);
      file.erase(binding.trigger);
      std::erase(written, binding.trigger);
    }
  }
  for (const auto& row : waiting) {
    if (!skipped.contains(row)) out.notes.push_back({row.first, "not used yet; this version reads it but does not act on it, so nothing changes"});
  }

  if (reading) {
    for (KeybindingsRow& row : reading->rows) {
      const KeyBinding& binding = row.binding;
      const KeyBinding& wins = file_as_written.at(binding.trigger);
      if (wins.line != binding.line || wins.written != binding.written) {
        row.use = KeyRowUse::kOverridden;
        row.by = wins.line;
      } else if (skipped.contains({binding.line, binding.trigger}) || past_entries.contains({binding.line, binding.trigger}) ||
                 (binding.trigger.kind == KeyTriggerKind::kChord && binding.target != KeyTarget::kNone && prefixes.contains(binding.chord))) {
        row.use = KeyRowUse::kSkipped;
      } else if (!KeyTriggerActs(binding.trigger.kind)) {
        row.use = KeyRowUse::kNotActedOn;
      }
    }
    std::vector<size_t> in_order;
    for (const auto& [trigger, binding] : file) {
      if (trigger.kind == KeyTriggerKind::kSequence && binding.target != KeyTarget::kNone) in_order.push_back(binding.line);
    }
    std::ranges::sort(in_order);
    if (in_order.size() > kMaxKeySequences) reading->past_sequences.assign(in_order.begin() + static_cast<std::ptrdiff_t>(kMaxKeySequences), in_order.end());
  }

  // ---- The layers ----
  std::map<KeyChord, KeyBinding> keys;
  auto omits = [&](std::string_view id) {
    const CommandInfo* command = FindCommand(id);
    return command && omitted.contains(command->group);
  };
  auto take = [&keys](KeyChord chord, KeyTarget target, std::string id, CommandPriority priority, KeySource source) {
    KeyBinding binding;
    binding.chord = chord;
    binding.trigger = ChordTrigger(chord);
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
  const std::map<KeyChord, KeyBinding> omitted_only = reading ? keys : std::map<KeyChord, KeyBinding>();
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
  if (reading) {
    reading->omit_keys = omitted_only.size();
    for (const auto& [chord, binding] : keys) {
      reading->below.push_back(binding);
      if (binding.source != KeySource::kPreset) continue;
      // A preset key that is what the key does anyway, or that turns off a key that does nothing, changes nothing.
      const CommandInfo* shipped = omitted_only.contains(chord) ? nullptr : ShippedHolder(chord, os);
      if (binding.id != (shipped ? shipped->id : std::string_view()) || (shipped && binding.priority != shipped->priority)) ++reading->preset_keys;
    }
  }
  std::vector<KeyChord> written_chords;
  for (const KeyTrigger& trigger : written) {
    if (trigger.kind != KeyTriggerKind::kChord) continue;
    written_chords.push_back(trigger.strokes.front());
    keys.insert_or_assign(trigger.strokes.front(), file.at(trigger));
  }
  // While sequences act, the first chord of one does nothing alone. A default key there is off, which is worth a note.
  for (const auto& [chord, line] : sequences_take ? prefixes : std::map<KeyChord, size_t>()) {
    // What the chord did until now: what a line of the file, the preset or a group turned off made of it, else what it ships with.
    const auto below = keys.find(chord);
    KeyBinding binding;
    if (below != keys.end()) {
      out.beneath.push_back(below->second);
      binding.taken_from = below->second.id;
      binding.taken_from_line = below->second.source == KeySource::kFile;
    } else if (const CommandInfo* shipped = ShippedHolder(chord, os)) {
      binding.taken_from = std::string(shipped->id);
    }
    // A default or preset key that is now off is worth a note. A line of the file there has its warning, or turns the key off itself.
    if (const CommandInfo* was = FindCommand(binding.taken_from); was && !binding.taken_from_line) {
      out.notes.push_back({line, KeyChordText(chord, os) + " no longer runs " + std::string(was->description) + "; it starts a sequence"});
    }
    binding.chord = chord;
    binding.trigger = ChordTrigger(chord);
    binding.line = line;
    binding.written = KeyChordText(chord, os);
    binding.starts_sequence = true;
    keys.insert_or_assign(chord, std::move(binding));
  }
  for (const KeyBinding& binding : out.triggers) {
    if (!KeyTriggerActs(binding.trigger.kind)) continue;
    if (std::string replaced = Replaced(binding); !replaced.empty()) out.notes.push_back({binding.line, std::move(replaced)});
  }
  out.notes.insert(out.notes.end(), warnings.hints.begin(), warnings.hints.end());
  std::ranges::stable_sort(out.notes, {}, &KeyNote::line);

  // ---- The key each command shows, and the shipped keys that must be held ----
  std::vector<KeyBinding> held;
  for (const CommandInfo& command : Commands()) {
    if (command.is_action) continue;
    std::optional<KeyChord> mine;
    for (const std::vector<KeyChord>* order : {&written_chords, &preset_order}) {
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
      binding.trigger = ChordTrigger(chord);
      binding.target = KeyTarget::kCommand;
      binding.id = std::string(command.id);
      binding.priority = command.priority;
      binding.source = KeySource::kShipped;
      held.push_back(std::move(binding));
    }
  }
  for (KeyBinding& binding : held) keys.emplace(binding.chord, std::move(binding));
  for (auto& [chord, binding] : keys) out.keys.push_back(std::move(binding));
  warnings.Finish(out, reading ? &reading->warnings : nullptr);
  return out;
}

}  // namespace

KeybindingsResolved ResolveKeybindings(std::string_view text, Os os, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids) {
  return Resolve(text, os, entry_ids, inert_entry_ids, /*sequences_take=*/true);
}

KeybindingsReading ReadKeybindings(std::string_view text, Os os, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids) {
  KeybindingsReading reading;
  reading.resolved = Resolve(text, os, entry_ids, inert_entry_ids, /*sequences_take=*/true, &reading);
  return reading;
}

KeybindingsResolved ResolveKeybindingsBeneathSequences(std::string_view text, Os os, std::span<const std::string> entry_ids) {
  return Resolve(text, os, entry_ids, {}, /*sequences_take=*/false);
}

std::vector<KeybindingsClash> KeybindingsClashes(const KeybindingsResolved& resolved, std::span<const SettingsKey> settings, Os os) {
  std::vector<KeybindingsClash> found;
  for (const KeyBinding& binding : resolved.keys) {
    if (binding.source != KeySource::kFile) continue;
    // Settings' choice for the key itself comes first: it decides what the key does.
    const auto holder = std::ranges::find_if(settings, [&](const SettingsKey& key) { return key.chord == binding.chord; });
    if (holder != settings.end()) {
      if (holder->id == binding.id) continue;
      found.push_back({binding.line, binding.chord,
                       Quoted(binding.written.empty() ? KeyChordText(binding.chord, os) : binding.written) + " is " + holder->id + " in Settings > Shortcuts, which wins"});
      continue;
    }
    const auto command = std::ranges::find_if(settings, [&](const SettingsKey& key) { return !binding.id.empty() && key.id == binding.id; });
    if (command != settings.end()) {
      found.push_back({binding.line, binding.chord,
                       binding.id + " has its own " + (command->chord ? "key" : "empty key") + " in Settings > Shortcuts, which wins; reset it there to use this line"});
    }
  }
  std::ranges::stable_sort(found, {}, &KeybindingsClash::line);
  return found;
}

std::vector<std::string> KeybindingsClashWarnings(const KeybindingsResolved& resolved, std::span<const SettingsKey> settings, Os os) {
  std::vector<std::string> warnings;
  for (const KeybindingsClash& clash : KeybindingsClashes(resolved, settings, os)) warnings.push_back("line " + std::to_string(clash.line) + ": " + clash.text);
  return warnings;
}

}  // namespace crescent::config
