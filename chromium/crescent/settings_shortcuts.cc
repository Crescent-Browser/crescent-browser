// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/settings_shortcuts.h"
#include "crescent/settings_shortcut_catalog.h"
#include <algorithm>
#include <set>
#include <string_view>
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include <native/core/config/command_registry.h>
#include <native/core/config/mode_ids.h>
#include "crescent/command_actions.h"
#include "crescent/command_registry.h"
#include "crescent/config_service.h"
namespace crescent {
namespace {
constexpr int kModifiers = ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN |
    ui::EF_SHIFT_DOWN | ui::EF_COMMAND_DOWN | ui::EF_FUNCTION_DOWN;
bool KnownCommand(int command) {
  return std::ranges::any_of(kSettingsShortcutCommands,
      [command](const auto& item) { return item.id == command; });
}
bool Writable(PrefService* prefs) {
  const auto* pref = prefs ? prefs->FindPreference(kShortcutOverrides) : nullptr;
  return pref && pref->IsUserModifiable() && pref->GetValue()->is_dict();
}
bool Moved(PrefService* prefs) {
  return prefs && prefs->FindPreference(kShortcutOverridesMoved) && prefs->GetBoolean(kShortcutOverridesMoved);
}
void BackUpSavedShortcuts(PrefService* prefs) {
  if (!Writable(prefs) || !prefs->FindPreference(kShortcutOverridesBackup) || prefs->GetDict(kShortcutOverrides).empty()) return;
  prefs->SetDict(kShortcutOverridesBackup, prefs->GetDict(kShortcutOverrides).Clone());
}
// Whether Local State has everything a move needs.
bool CanMove(PrefService* prefs) {
  return Writable(prefs) && prefs->FindPreference(kShortcutOverridesMoved);
}
// The saved choices are in the file: they are cleared and never looked at again.
void ForgetSavedShortcuts(PrefService* prefs) {
  if (!CanMove(prefs)) return;
  prefs->SetBoolean(kShortcutOverridesMoved, true);
  prefs->ClearPref(kShortcutOverrides);
}
config::CommandPriority CommandPriorityOf(ShortcutPriority priority) {
  switch (priority) {
    case ShortcutPriority::kBoth: return config::CommandPriority::kBoth;
    case ShortcutPriority::kWebsite: return config::CommandPriority::kWebsite;
    case ShortcutPriority::kBrowser: break;
  }
  return config::CommandPriority::kBrowser;
}
std::u16string KeyName(ui::KeyboardCode key) {
  if (key >= ui::VKEY_A && key <= ui::VKEY_Z) return std::u16string(1, u'A' + key - ui::VKEY_A);
  if (key >= ui::VKEY_0 && key <= ui::VKEY_9) return std::u16string(1, u'0' + key - ui::VKEY_0);
  if (key >= ui::VKEY_F1 && key <= ui::VKEY_F24) return u"F" + base::NumberToString16(key - ui::VKEY_F1 + 1);
  for (const auto& item : kNamedKeys) if (item.key == key) return std::u16string(item.name);
  return {};
}
// The saved choices, each looked at on its own: one that can't be read (a command that is gone, a damaged entry) leaves the others in place.
struct SavedChoices {
  std::vector<ShortcutOverride> valid;
  std::vector<std::string> unreadable;  // what each of the others was saved for
};
// What the commands that are browser first by default were before that: Pin, Collapse Sidebar, Duplicate, New Split View and Capture Area were Website first and the
// sidebar toggle was Use both. A Settings choice saved with exactly that priority is the old default, written down when the person only rebound the key, so it
// is not a choice: the command stays browser first. A priority that differs from the old default is a real choice and stays.
std::optional<ShortcutPriority> PriorityBeforeBrowserFirst(int command) {
  if (!DefaultsToBrowserFirst(command)) return std::nullopt;
  return command == kToggleSidebarCommand ? ShortcutPriority::kBoth : ShortcutPriority::kWebsite;
}
// None when the whole of it is not something this version reads: damaged, or saved by a later version.
std::optional<SavedChoices> ReadSavedChoices(PrefService* prefs) {
  SavedChoices result;
  const auto* pref = prefs ? prefs->FindPreference(kShortcutOverrides) : nullptr;
  if (!pref || Moved(prefs)) return result;
  const auto* value = pref->GetValue();
  if (!value->is_dict() || (pref->HasUserSetting() &&
      (value == prefs->GetDefaultPrefValue(kShortcutOverrides) || value == pref->GetRecommendedValue()))) return std::nullopt;
  const auto& saved = value->GetDict();
  if (saved.empty()) return result;
  const auto version = saved.FindInt("version");
  if (version != 1 && version != kShortcutOverridesVersion) return std::nullopt;
  const auto* bindings = saved.FindDict("bindings");
  if (!bindings) return std::nullopt;
  std::set<ui::Accelerator> keys;
  const auto read = [&keys, &version](int command, const base::Value& data) -> std::optional<ShortcutOverride> {
    if (!data.is_dict()) return std::nullopt;
    const auto code = data.GetDict().FindInt("key");
    const auto modifiers = data.GetDict().FindInt("modifiers");
    std::optional<ShortcutPriority> priority;
    if (*version == 1) {
      if (const auto browser = data.GetDict().FindBool("browserPriority"))
        priority = *browser ? ShortcutPriority::kBrowser : ShortcutPriority::kWebsite;
    } else if (const auto* name = data.GetDict().FindString("priority")) {
      priority = ParseShortcutPriority(*name);
    }
    if (!code || !modifiers || !priority || *code < 0 || *code > 255 || (*modifiers & ~kModifiers)) return std::nullopt;
    if (priority == PriorityBeforeBrowserFirst(command)) priority = ShortcutPriority::kBrowser;
    std::optional<ui::Accelerator> accelerator;
    if (*code != ui::VKEY_UNKNOWN) {
      accelerator.emplace(static_cast<ui::KeyboardCode>(*code), *modifiers);
      if (!IsSafeShortcut(*accelerator) || !keys.insert(*accelerator).second) return std::nullopt;
    } else if (*modifiers != 0) {
      return std::nullopt;
    }
    return ShortcutOverride{command, accelerator, *priority};
  };
  for (const auto [id, data] : *bindings) {
    int command = 0;
    const bool known = base::StringToInt(id, &command) && base::NumberToString(command) == id && KnownCommand(command);
    if (const auto item = known ? read(command, data) : std::nullopt) {
      result.valid.push_back(*item);
      continue;
    }
    const auto name = known ? CommandStringId(command) : std::nullopt;
    result.unreadable.push_back(name ? std::string(*name) : "command number " + id);
  }
  return result;
}
}  // namespace
bool IsSafeShortcut(const ui::Accelerator& key, config::Os os) {
  if (key.key_state() != ui::Accelerator::KeyState::PRESSED ||
      (key.modifiers() & ~kModifiers) || KeyName(key.key_code()).empty()) return false;
  const bool mac = os == config::Os::kMac;
  if (!mac) {
    if (key.modifiers() & (ui::EF_COMMAND_DOWN | ui::EF_FUNCTION_DOWN)) return false;
    if (key.IsCtrlDown() && key.key_code() == ui::VKEY_ESCAPE) return false;
    // Alt+Tab, Alt+Esc and Alt+Space are the system's.
    if (key.IsAltDown() && (key.key_code() == ui::VKEY_TAB || key.key_code() == ui::VKEY_ESCAPE || key.key_code() == ui::VKEY_SPACE)) return false;
  }
  // Ctrl+Alt is AltGr on Windows: it types.
  if (os == config::Os::kWindows && key.IsCtrlDown() && key.IsAltDown()) return false;
  if (key.IsFunctionDown()) {
    switch (key.key_code()) {
      case ui::VKEY_LEFT: case ui::VKEY_RIGHT: case ui::VKEY_UP: case ui::VKEY_DOWN:
      case ui::VKEY_HOME: case ui::VKEY_END: case ui::VKEY_PRIOR: case ui::VKEY_NEXT:
      case ui::VKEY_BACK: case ui::VKEY_DELETE: return false;
      default: break;
    }
  }
  const bool function = key.key_code() >= ui::VKEY_F1 && key.key_code() <= ui::VKEY_F24;
  // Off macOS Alt holds shortcuts too, and Shift+Esc is the Task Manager's.
  const bool alt = !mac && key.IsAltDown();
  const bool task_manager = !mac && key.modifiers() == ui::EF_SHIFT_DOWN && key.key_code() == ui::VKEY_ESCAPE;
  if (!(key.modifiers() & (ui::EF_COMMAND_DOWN | ui::EF_CONTROL_DOWN)) && !function && !alt && !task_manager) return false;
  // OS-owned combinations cannot be reliably assigned to a browser command.
  if (key.IsCmdDown() && (key.key_code() == ui::VKEY_TAB || key.key_code() == ui::VKEY_SPACE ||
      key.key_code() == ui::VKEY_OEM_3)) return false;
  if (key.IsCmdDown() && key.key_code() == ui::VKEY_Q) return false;
  if (key.IsCmdDown() && key.IsAltDown() && key.key_code() == ui::VKEY_ESCAPE) return false;
  if (key.IsCmdDown() && !key.IsCtrlDown() && !key.IsShiftDown() &&
      (key.key_code() == ui::VKEY_H || key.key_code() == ui::VKEY_M)) return false;
  if (key.IsCtrlDown() && key.IsAltDown() && key.key_code() == ui::VKEY_DELETE) return false;
  if (key.IsAltDown() && !key.IsCtrlDown() && !key.IsCmdDown() && key.key_code() == ui::VKEY_F4) return false;
  return true;
}
std::optional<ui::Accelerator> ParseShortcutKeys(std::u16string_view text) {
  if (text.empty() || text.size() > 80) return std::nullopt;
  auto normalized = NormalizeShortcutSearch(text);
  int modifiers = 0;
  for (const auto& [word, flag] : {
      std::pair<std::u16string_view, int>{u"ctrl", ui::EF_CONTROL_DOWN},
      {u"alt", ui::EF_ALT_DOWN}, {u"shift", ui::EF_SHIFT_DOWN},
      {u"cmd", ui::EF_COMMAND_DOWN}, {u"fn", ui::EF_FUNCTION_DOWN}}) {
    if (!normalized.starts_with(word)) continue;
    modifiers |= flag;
    normalized.erase(0, word.size());
  }
  ui::KeyboardCode code = ui::VKEY_UNKNOWN;
  if (normalized.size() == 1 && normalized[0] >= u'a' && normalized[0] <= u'z')
    code = static_cast<ui::KeyboardCode>(ui::VKEY_A + normalized[0] - u'a');
  if (normalized.size() == 1 && normalized[0] >= u'0' && normalized[0] <= u'9')
    code = static_cast<ui::KeyboardCode>(ui::VKEY_0 + normalized[0] - u'0');
  for (const auto& item : kNamedKeys)
    if (base::ToLowerASCII(item.name) == normalized) code = item.key;
  if (normalized.starts_with(u"f")) {
    int number;
    if (base::StringToInt(std::u16string_view(normalized).substr(1), &number) && number >= 1 && number <= 24)
      code = static_cast<ui::KeyboardCode>(ui::VKEY_F1 + number - 1);
  }
  if (code == ui::VKEY_UNKNOWN) return std::nullopt;
  return ui::Accelerator(code, modifiers);
}
std::optional<ui::Accelerator> ParseShortcut(std::u16string_view text) {
  const auto result = ParseShortcutKeys(text);
  return result && IsSafeShortcut(*result) ? result : std::nullopt;
}
std::u16string FormatShortcut(const ui::Accelerator& key) {
  std::u16string text;
  if (key.IsCtrlDown()) text += u"Ctrl+";
  if (key.IsAltDown()) text += u"Alt+";
  if (key.IsShiftDown()) text += u"Shift+";
  if (key.IsCmdDown()) text += u"Cmd+";
  if (key.modifiers() & ui::EF_FUNCTION_DOWN) text += u"Fn+";
  return text + KeyName(key.key_code());
}
std::optional<std::vector<ShortcutOverride>> ReadShortcutOverrides(PrefService* prefs) {
  auto saved = ReadSavedChoices(prefs);
  if (!saved) return std::nullopt;
  return std::move(saved->valid);
}
void SetShortcutOverrideForTesting(PrefService* prefs, int command,
    std::optional<ui::Accelerator> accelerator, ShortcutPriority priority) {
  base::DictValue saved = prefs->GetDict(kShortcutOverrides).Clone();
  saved.Set("version", kShortcutOverridesVersion);
  base::DictValue item;
  item.Set("key", accelerator ? static_cast<int>(accelerator->key_code()) : 0);
  item.Set("modifiers", accelerator ? accelerator->modifiers() : 0);
  item.Set("priority", ShortcutPriorityName(priority));
  saved.EnsureDict("bindings")->Set(base::NumberToString(command), std::move(item));
  prefs->SetDict(kShortcutOverrides, std::move(saved));
}
bool DefaultsToUseBoth(int command) {
  return command == IDC_FIND || command == IDC_PRINT;
}
bool DefaultsToBrowserFirst(int command) {
  return command == IDC_WINDOW_PIN_TAB || command == kToggleSidebarCommand || command == IDC_TOGGLE_VERTICAL_TABS_COLLAPSE || command == IDC_DUPLICATE_TAB ||
         command == IDC_NEW_SPLIT_TAB || command == IDC_SHARING_HUB_SCREENSHOT;
}
std::optional<ShortcutPriority> SavedShortcutPriority(PrefService* prefs, int command) {
  const auto keys = ReadShortcutOverrides(prefs);
  if (!keys) return std::nullopt;
  for (const auto& item : *keys)
    if (item.command == command) return item.priority;
  return std::nullopt;
}
ShortcutResolution ResolveShortcut(const std::vector<ShortcutOverride>& overrides,
    const ui::Accelerator& accelerator, std::optional<int> default_command) {
  if (accelerator.key_state() != ui::Accelerator::KeyState::PRESSED) return {false, default_command};
  for (const auto& item : overrides)
    if (item.accelerator && *item.accelerator == accelerator) return {true, item.command};
  if (default_command && std::ranges::any_of(overrides,
      [&](const auto& item) { return item.command == *default_command; })) return {true, std::nullopt};
  return {false, default_command};
}
std::optional<ui::Accelerator> EffectiveShortcut(const std::vector<ShortcutOverride>& overrides,
    int command, const std::vector<ui::Accelerator>& defaults) {
  for (const auto& item : overrides)
    if (item.command == command) return item.accelerator;
  for (const auto& key : defaults)
    if (std::ranges::none_of(overrides, [&](const auto& item) { return item.accelerator == key; })) return key;
  return std::nullopt;
}

// ---- keybindings.toml ----

namespace {

ShortcutPriority PriorityOf(config::CommandPriority priority) {
  switch (priority) {
    case config::CommandPriority::kBoth: return ShortcutPriority::kBoth;
    case config::CommandPriority::kWebsite: return ShortcutPriority::kWebsite;
    case config::CommandPriority::kBrowser: break;
  }
  return ShortcutPriority::kBrowser;
}

FileKeymap& MutableFileKeymap() {
  static base::NoDestructor<FileKeymap> keymap;
  return *keymap;
}
// What SetFileKeymap was given, and the boosts' default keys: the browser's keymap is the first with those of the second that are free.
FileKeymap& KeymapOfFile() {
  static base::NoDestructor<FileKeymap> keymap;
  return *keymap;
}
std::vector<std::pair<std::vector<std::string>, config::KeyChord>>& SuperBoostKeys() {
  static base::NoDestructor<std::vector<std::pair<std::vector<std::string>, config::KeyChord>>> keys;
  return *keys;
}
base::RepeatingClosureList& FileRereadSubscribers() {
  static base::NoDestructor<base::RepeatingClosureList> subscribers;
  return *subscribers;
}
base::RepeatingClosureList& FileKeymapSubscribers() {
  static base::NoDestructor<base::RepeatingClosureList> subscribers;
  return *subscribers;
}

// Lives as long as the process, as the browser's config service does, so it holds nothing that is destroyed at shutdown (no preferences). It is not told when a
// service goes: the weak pointer then reads empty, and the keys stay until another service is followed (which only a test does).
class FileKeybindingsFollower : public ConfigObserver {
 public:
  void Follow(ConfigService* service) {
    if (service_ || !service) return;
    SetFileKeymap(FileKeymap());  // nothing of an earlier service stays
    service_ = service->AsWeakPtr();
    service_->AddObserver(this);
    Take();
  }
  void OnConfigFileChanged(const std::string& file, const config::Value&, const config::FileStatus&) override {
    if (file != config::kKeybindingsFileName) return;
    Take();
    FileRereadSubscribers().Notify();
  }
  void OnModeChanged() override { Take(); }

 private:
  void Take() {
    const auto* resolved = service_->keybindings_resolved();
    if (!resolved) return;
    std::set<std::string> modes;
    for (const config::Mode& mode : service_->modes()) modes.insert(mode.id);
    // A mode whose file does not read is there too: its key says why it cannot be on.
    const std::string folder = std::string(config::kModesFolderName) + "/";
    for (const config::FileStatus& status : service_->statuses()) {
      constexpr std::string_view kSuffix = ".toml";
      if (status.state == config::FileState::kOk || status.state == config::FileState::kMissing) continue;
      if (status.name.starts_with(folder) && status.name.ends_with(kSuffix)) {
        modes.insert(status.name.substr(folder.size(), status.name.size() - folder.size() - kSuffix.size()));
      }
    }
    SetFileKeymap(BuildFileKeymap(*resolved, modes));
  }
  base::WeakPtr<ConfigService> service_;
};
}  // namespace

std::optional<config::KeyChord> ChordForAccelerator(const ui::Accelerator& accelerator) {
  const std::u16string name = KeyName(accelerator.key_code());
  if (name.empty()) return std::nullopt;
  config::KeyChord chord;
  chord.key = base::UTF16ToUTF8(name);
  for (const auto& [theirs, ours] : kRenamedKeys)
    if (name == ours) chord.key = std::string(theirs);
  for (const auto& [flag, event_flag] : kChordModifiers)
    if (accelerator.modifiers() & event_flag) chord.modifiers |= flag;
  return chord;
}

FileTrigger::FileTrigger() = default;
FileTrigger::FileTrigger(const FileTrigger&) = default;
FileTrigger& FileTrigger::operator=(const FileTrigger&) = default;
FileTrigger::~FileTrigger() = default;

static_assert(kLastEntryKeyId - kFirstEntryKeyId + 1 == static_cast<int>(config::kMaxKeybindingEntries));

FileKeymap BuildFileKeymap(const config::KeybindingsResolved& resolved, const std::set<std::string>& present) {
  FileKeymap keymap;
  // Held modifiers come last, so that none takes the last number from a key, a sequence, a button or a swipe. (Of entries the reader lets no more through than
  // there are numbers, with a warning; of modes, those that have a file always get one.)
  const std::vector<config::KeyBinding> triggers = [&resolved] {
    std::vector<config::KeyBinding> in_turn = resolved.triggers;
    std::ranges::stable_partition(in_turn, [](const config::KeyBinding& binding) { return binding.trigger.kind != config::KeyTriggerKind::kHold; });
    return in_turn;
  }();
  std::map<std::string, int> entries;
  std::map<std::string, int> modes;
  // The modes that have a file get their numbers first, so that lines for ones that do not crowd out nothing.
  for (const auto* lines : {&resolved.keys, &triggers, &resolved.beneath}) {
    for (const config::KeyBinding& binding : *lines) {
      if (binding.target != config::KeyTarget::kMode || !present.contains(binding.id.substr(std::string_view(config::kModeKeyPrefix).size()))) continue;
      const int next = kFirstModeKeyId + static_cast<int>(modes.size());
      if (next <= kLastModeKeyId) modes.emplace(binding.id, next);
    }
  }
  // The number a line's target runs as, noting what stands behind the numbers that are no command's; false for one that cannot run here.
  const auto number_of = [&keymap, &entries, &modes](const config::KeyBinding& binding, std::optional<int>* command) {
    switch (binding.target) {
      case config::KeyTarget::kNone:
        return true;
      case config::KeyTarget::kCommand:
        *command = CommandNumber(binding.id);
        return command->has_value();
      case config::KeyTarget::kAction:
        if (binding.id == "split.add_left") *command = kAddLeftSplitKeyId;
        if (binding.id == "welcome.open") *command = kWelcomeKeyId;
        if (binding.id == "guide.open") *command = kGettingStartedKeyId;
        if (binding.id == "mode.off") *command = kModeOffKeyId;
        if (binding.id == "mode.show") *command = kModeShowKeyId;
        if (!command->has_value()) return false;
        keymap.targets[**command] = binding.id;
        return true;
      case config::KeyTarget::kEntry: {
        const int next = kFirstEntryKeyId + static_cast<int>(entries.size());
        const auto found = entries.find(binding.id);
        if (found == entries.end() && next > kLastEntryKeyId) return false;
        *command = found == entries.end() ? entries.emplace(binding.id, next).first->second : found->second;
        keymap.targets[**command] = binding.id;
        return true;
      }
      case config::KeyTarget::kMode: {
        const int next = kFirstModeKeyId + static_cast<int>(modes.size());
        const auto found = modes.find(binding.id);
        if (found == modes.end() && next > kLastModeKeyId) return false;
        *command = found == modes.end() ? modes.emplace(binding.id, next).first->second : found->second;
        keymap.targets[**command] = binding.id;
        return true;
      }
    }
    return false;
  };
  for (const config::KeyBinding& binding : resolved.beneath) {
    const auto accelerator = AcceleratorForChord(binding.chord);
    FileKey key;
    key.priority = PriorityOf(binding.priority);
    key.kept = binding.source == config::KeySource::kShipped;
    if (accelerator && number_of(binding, &key.command)) keymap.beneath[*accelerator] = key;
  }
  for (const config::KeyBinding& binding : resolved.keys) {
    if (!binding.taken_from.empty()) {
      if (const auto from = CommandNumber(binding.taken_from)) keymap.taken.insert(*from);
    }
    const auto accelerator = AcceleratorForChord(binding.chord);
    if (!accelerator) continue;
    FileKey key;
    key.priority = PriorityOf(binding.priority);
    key.kept = binding.source == config::KeySource::kShipped;
    if (!number_of(binding, &key.command)) continue;
    keymap.keys[*accelerator] = key;
  }
  for (const config::KeyBinding& binding : triggers) {
    if (!config::KeyTriggerActs(binding.trigger.kind)) continue;
    FileTrigger trigger;
    trigger.trigger = binding.trigger;
    trigger.id = binding.id;
    if (!number_of(binding, &trigger.command)) continue;
    keymap.triggers.push_back(std::move(trigger));
  }
  for (const config::ShownKey& shown : resolved.shown) {
    const auto command = CommandNumber(shown.id);
    if (!command) continue;
    keymap.shown[*command] = shown.chord ? AcceleratorForChord(*shown.chord) : std::nullopt;
  }
  return keymap;
}

const FileKeymap& ActiveFileKeymap() { return MutableFileKeymap(); }

std::string KeybindingTargetId(int command) {
  const auto target = ActiveFileKeymap().targets.find(command);
  return target == ActiveFileKeymap().targets.end() ? std::string() : target->second;
}

namespace {

FileKeymap WithSuperBoostKeys(FileKeymap keymap) {
  int next = kFirstEntryKeyId;
  for (const auto& [number, id] : keymap.targets) {
    if (number >= next && number <= kLastEntryKeyId) next = number + 1;
  }
  for (const auto& [ids, chord] : SuperBoostKeys()) {
    const auto accelerator = AcceleratorForChord(chord);
    // A command that keybindings.toml gives its own key has no default.
    std::string target;
    for (const std::string& id : ids) {
      if (std::ranges::any_of(keymap.targets, [&id](const auto& bound) { return bound.second == id; })) continue;
      target += (target.empty() ? "" : " ") + id;
    }
    if (!accelerator || target.empty() || next > kLastEntryKeyId || keymap.keys.contains(*accelerator) ||
        !config::DefaultKeyIsFree(chord, ids.front(), nullptr, kKeySystem)) {
      continue;
    }
    FileKey key;
    key.command = next;
    // The page has a boost's default key first; only one it does not handle reaches the boost.
    key.priority = ShortcutPriority::kWebsite;
    keymap.targets[next++] = target;
    keymap.keys[*accelerator] = key;
  }
  return keymap;
}

}  // namespace

void SetSuperBoostKeys(std::vector<std::pair<std::vector<std::string>, config::KeyChord>> keys) {
  if (keys == SuperBoostKeys()) return;
  SuperBoostKeys() = std::move(keys);
  FileKeymap keymap = WithSuperBoostKeys(KeymapOfFile());
  if (keymap == MutableFileKeymap()) return;
  MutableFileKeymap() = std::move(keymap);
  FileKeymapSubscribers().Notify();
}

void SetFileKeymap(FileKeymap keymap) {
  KeymapOfFile() = keymap;
  keymap = WithSuperBoostKeys(std::move(keymap));
  if (keymap == MutableFileKeymap()) return;
  MutableFileKeymap() = std::move(keymap);
  FileKeymapSubscribers().Notify();
}

base::CallbackListSubscription SubscribeFileReread(base::RepeatingClosure callback) {
  return FileRereadSubscribers().Add(std::move(callback));
}

bool StartsASequence(const FileKeymap& keymap, const ui::Accelerator& accelerator) {
  if (keymap.triggers.empty()) return false;
  const auto chord = ChordForAccelerator(accelerator);
  return chord && std::ranges::any_of(keymap.triggers, [&chord](const FileTrigger& trigger) {
    return trigger.trigger.kind == config::KeyTriggerKind::kSequence && trigger.trigger.strokes.front() == *chord;
  });
}

base::CallbackListSubscription SubscribeFileKeymap(base::RepeatingClosure callback) {
  return FileKeymapSubscribers().Add(std::move(callback));
}

const FileKey* FindFileKey(const FileKeymap& keymap, const ui::Accelerator& accelerator) {
  if (keymap.keys.empty() || accelerator.key_state() != ui::Accelerator::KeyState::PRESSED) return nullptr;
  auto found = keymap.keys.find(accelerator);
  // macOS marks function and navigation keys with Fn even when Fn is not held.
  if (found == keymap.keys.end() && accelerator.IsFunctionDown()) {
    const ui::KeyboardCode code = accelerator.key_code();
    const bool marked = (code >= ui::VKEY_F1 && code <= ui::VKEY_F24) || (code >= ui::VKEY_PRIOR && code <= ui::VKEY_DOWN) ||
        code == ui::VKEY_BACK || code == ui::VKEY_DELETE;
    if (marked) found = keymap.keys.find(ui::Accelerator(code, accelerator.modifiers() & ~ui::EF_FUNCTION_DOWN));
  }
  return found == keymap.keys.end() ? nullptr : &found->second;
}

namespace {

// Whether `accelerator` is a fallback key of `command` (config::MacFallbackKeys): Shift+Cmd+C for Inspect Element, reached while Copy Clean URL is greyed.
bool IsFallbackKey(const ui::Accelerator& accelerator, int command) {
  if (kKeySystem != config::Os::kMac) return false;
  return std::ranges::any_of(config::MacFallbackKeys(), [&](const config::MacFallbackKey& fallback) {
    const config::ParsedChord parsed = config::ParseKeyChord(fallback.chord, config::Os::kMac);
    return CommandNumber(fallback.id) == command && parsed.chord && AcceleratorForChord(*parsed.chord) == accelerator;
  });
}

// Whether a key still runs `command`: one the preset or the file gave it, or a shipped one that neither they nor a saved choice gave away or turned off.
bool HasKey(const std::vector<ShortcutOverride>& overrides, const FileKeymap& keymap, int command) {
  const auto taken = [&overrides](const ui::Accelerator& key) {
    return std::ranges::any_of(overrides, [&key](const auto& item) { return item.accelerator == key; });
  };
  return keymap.taken.contains(command) ||  // a sequence has it: the key is not gone by the person's choice
         std::ranges::any_of(keymap.keys, [&](const auto& entry) { return entry.second.command == command && !taken(entry.first); }) ||
         std::ranges::any_of(DefaultKeysFor(command), [&](const ui::Accelerator& key) { return !keymap.keys.contains(key) && !taken(key); });
}

}  // namespace

namespace {

// Whether `accelerator` starts sequences and none of them runs in this window (`absent`): a first key of nothing is a key like any other.
bool StartsOnlyAbsentSequences(const FileKeymap& keymap, const ui::Accelerator& accelerator, const base::RepeatingCallback<bool(const std::string&)>& absent) {
  const auto chord = ChordForAccelerator(accelerator);
  if (!chord) return false;
  bool any = false;
  for (const FileTrigger& trigger : keymap.triggers) {
    if (trigger.trigger.kind != config::KeyTriggerKind::kSequence || trigger.trigger.strokes.front() != *chord) continue;
    if (!trigger.command || !IsKeybindingTargetId(*trigger.command) || !absent.Run(trigger.id)) return false;
    any = true;
  }
  return any;
}

}  // namespace

ShortcutResolution ResolveBoundShortcut(const std::vector<ShortcutOverride>& overrides, const FileKeymap& keymap,
    const ui::Accelerator& accelerator, std::optional<int> default_command, const base::RepeatingCallback<bool(const std::string&)>& absent) {
  if (accelerator.key_state() != ui::Accelerator::KeyState::PRESSED) return {false, default_command};
  const ShortcutResolution saved = ResolveShortcut(overrides, accelerator, std::nullopt);
  if (saved.customized) return saved;
  const auto named = [&overrides](int command) {
    return std::ranges::any_of(overrides, [command](const auto& item) { return item.command == command; });
  };
  const FileKey* key = FindFileKey(keymap, accelerator);
  // A first key whose sequences all run nothing here is as without them: what the file says of that chord alone, "nothing" too.
  if (key && !key->command && absent && StartsOnlyAbsentSequences(keymap, accelerator, absent)) {
    const auto under = keymap.beneath.find(accelerator);
    key = under == keymap.beneath.end() ? nullptr : &under->second;
  }
  if (key && key->command && absent) {
    const auto target = keymap.targets.find(*key->command);
    if (target != keymap.targets.end() && absent.Run(target->second)) key = nullptr;
  }
  if (key) {
    // A command Settings moved takes none of the file's keys with it.
    if (!key->command || named(*key->command)) return {true, std::nullopt};
    if (key->kept && default_command == key->command) return {false, default_command};
    return {true, key->command};
  }
  // A fallback key runs its command only while that has a key of its own: clearing Inspect Element's keys turns Shift+Cmd+C's fallback off too.
  if (default_command && IsFallbackKey(accelerator, *default_command) && !HasKey(overrides, keymap, *default_command)) return {true, std::nullopt};
  return ResolveShortcut(overrides, accelerator, default_command);
}

ShortcutResolution ResolveBoundShortcut(PrefService* prefs, const ui::Accelerator& accelerator, std::optional<int> default_command,
    const base::RepeatingCallback<bool(const std::string&)>& absent) {
  const auto overrides = ReadShortcutOverrides(prefs);
  return ResolveBoundShortcut(overrides ? *overrides : std::vector<ShortcutOverride>(), ActiveFileKeymap(), accelerator, default_command, absent);
}

std::optional<std::optional<ui::Accelerator>> ChosenShortcut(PrefService* prefs, int command) {
  const auto overrides = ReadShortcutOverrides(prefs);
  if (overrides) {
    for (const auto& item : *overrides)
      if (item.command == command) return item.accelerator;
  }
  const auto found = ActiveFileKeymap().shown.find(command);
  if (found == ActiveFileKeymap().shown.end()) return std::nullopt;
  std::optional<ui::Accelerator> key = found->second;
  if (key && overrides && std::ranges::any_of(*overrides, [&](const auto& item) { return item.accelerator == key; })) key.reset();
  return key;
}

std::optional<ShortcutPriority> FileShortcutPriority(PrefService* prefs, int command, const ui::Accelerator& pressed) {
  if (SavedShortcutPriority(prefs, command)) return std::nullopt;
  const FileKey* key = FindFileKey(ActiveFileKeymap(), pressed);
  if (key && !key->command) {
    // A first key of sequences that do not run here runs what the line beneath says (ResolveBoundShortcut), with that line's priority.
    const auto under = ActiveFileKeymap().beneath.find(pressed);
    if (under != ActiveFileKeymap().beneath.end()) key = &under->second;
  }
  if (!key || key->kept || key->command != command) return std::nullopt;
  return key->priority;
}

std::optional<ShortcutPriority> BoundShortcutPriority(PrefService* prefs, int command, const std::optional<ui::Accelerator>& pressed) {
  if (const auto saved = SavedShortcutPriority(prefs, command)) return saved;
  return pressed ? FileShortcutPriority(prefs, command, *pressed) : std::nullopt;
}

std::vector<config::SettingsKey> SettingsKeysForFile(PrefService* prefs) {
  std::vector<config::SettingsKey> keys;
  const auto overrides = ReadShortcutOverrides(prefs);
  if (!overrides) return keys;
  for (const auto& item : *overrides) {
    const auto id = CommandStringId(item.command);
    if (!id) continue;
    keys.push_back({std::string(*id), item.accelerator ? ChordForAccelerator(*item.accelerator) : std::nullopt});
  }
  return keys;
}

void FollowFileKeybindings(ConfigService* service) {
  static base::NoDestructor<FileKeybindingsFollower> follower;
  follower->Follow(service);
}

void ReportShortcutOverrides(ConfigService* service, PrefService* local_state) {
  if (service) service->SetShortcutOverrides(SettingsKeysForFile(local_state));
}

// ---- Settings > Shortcuts as a view of the file ----

namespace {

// The move of the saved choices into the file, with what of them can't be moved.
config::KeybindingsChange MoveChange(const SavedChoices& saved) {
  config::KeybindingsChange change;
  change.kind = config::KeybindingsChange::Kind::kMoveSaved;
  const auto left_out = [&change](const std::string& what, const char* why) {
    change.left_out.push_back("The shortcut saved in Settings for " + what + " was not moved: " + why);
  };
  for (const std::string& what : saved.unreadable) left_out(what, "Crescent can't read it");
  for (const ShortcutOverride& item : saved.valid) {
    const auto id = CommandStringId(item.command);
    if (!id) {
      left_out("command number " + base::NumberToString(item.command), "keybindings.toml has no name for it");
      continue;
    }
    config::SavedKey key{std::string(*id), std::nullopt, CommandPriorityOf(item.priority)};
    if (item.accelerator) {
      key.chord = ChordForAccelerator(*item.accelerator);
      if (!key.chord) {
        left_out(key.id, "keybindings.toml has no name for its key");
        continue;
      }
    }
    change.saved.push_back(std::move(key));
  }
  return change;
}

// The choices that still have to move; none once they have, or when there is nothing this version can read.
std::optional<SavedChoices> PendingChoices(PrefService* prefs) {
  if (!CanMove(prefs) || Moved(prefs)) return std::nullopt;
  auto saved = ReadSavedChoices(prefs);
  if (!saved || (saved->valid.empty() && saved->unreadable.empty())) return std::nullopt;
  return saved;
}

// The move, as a write of its own. The choices are copied first, and cleared only once the move's record says it is done (ConfigService::MoveShortcuts, which
// is the truth: Local State may be saved late or not at all). Asked twice, the second finds it done.
void MoveChoices(ConfigService* service, PrefService* local_state, const SavedChoices& saved, ConfigKeybindingsCallback done) {
  BackUpSavedShortcuts(local_state);
  service->MoveShortcuts(MoveChange(saved),
      base::BindOnce(
          // The reply is dropped when the service goes, which is before Local State does.
          [](PrefService* local_state, ConfigKeybindingsCallback done, config::KeybindingsSaved result) {
            if (result.ok) {
              ForgetSavedShortcuts(local_state);
              local_state->CommitPendingWrite();
              LOG(INFO) << "Crescent config: the shortcuts saved by Settings are in keybindings.toml (" << result.skipped.size() << " left out)";
            } else if (result.replaced) {
              LOG(WARNING) << "Crescent config: " << result.message;  // the file was written; only the record of the move failed
            } else {
              LOG(WARNING) << "Crescent config: the shortcuts saved by Settings were not moved into keybindings.toml: " << result.message
                           << "; the next start tries again";
            }
            if (done) std::move(done).Run(std::move(result));
          },
          local_state, std::move(done)));
}

// A key as menus write it.
std::u16string ChordText(const config::KeyChord& chord) {
  const auto accelerator = AcceleratorForChord(chord);
  return accelerator ? accelerator->GetShortcutText() : base::UTF8ToUTF16(config::KeyChordText(chord, kKeySystem));
}

// "Hold Option", with the name on the key. Only macOS has these lines.
std::u16string HoldText(std::string_view modifier) {
  const std::string_view key = modifier == "Alt" ? "Option" : modifier == "Ctrl" ? "Control" : modifier == "Cmd" ? "Command" : modifier;
  return u"Hold " + base::UTF8ToUTF16(key);
}

}  // namespace

std::u16string CommandDisplayName(const std::string& id) {
  for (const auto& item : kSettingsShortcutCommands)
    if (item.name == id) return std::u16string(item.label);
  const config::CommandInfo* command = config::FindCommand(id);
  return base::UTF8ToUTF16(command ? command->description : std::string_view(id));
}

std::vector<std::u16string> ShortcutTriggersOf(const ConfigService* service, int command) {
  std::vector<std::u16string> triggers;
  const config::KeybindingsResolved* read = service ? service->keybindings_resolved() : nullptr;
  if (!read) return triggers;
  for (const config::KeyBinding& binding : read->triggers) {
    if (!config::KeyTriggerActs(binding.trigger.kind) || binding.target != config::KeyTarget::kCommand || CommandNumber(binding.id) != command) continue;
    if (binding.trigger.kind == config::KeyTriggerKind::kHold) {
      triggers.push_back(HoldText(binding.trigger.device));
      continue;
    }
    std::u16string text;
    for (const config::KeyChord& stroke : binding.trigger.strokes) text += (text.empty() ? u"" : u" ") + ChordText(stroke);
    triggers.push_back(binding.trigger.kind == config::KeyTriggerKind::kSequence ? text : base::UTF8ToUTF16(config::KeyTriggerText(binding.trigger, kKeySystem)));
  }
  return triggers;
}

std::u16string_view ShortcutKeySourceName(ShortcutKeySource source) {
  switch (source) {
    case ShortcutKeySource::kDefault: return u"Default";
    case ShortcutKeySource::kPreset: return u"Preset";
    case ShortcutKeySource::kFile: return u"File";
    case ShortcutKeySource::kSaved: break;
  }
  return u"Settings";
}

std::vector<ShortcutKeyInEffect> ShortcutKeysOf(const ConfigService* service, PrefService* local_state, int command) {
  std::vector<ShortcutKeyInEffect> keys;
  const auto overrides = ReadShortcutOverrides(local_state);
  const auto taken = [&overrides](const ui::Accelerator& key) {
    return overrides && std::ranges::any_of(*overrides, [&](const auto& item) { return item.accelerator == key; });
  };
  if (overrides) {
    for (const auto& item : *overrides) {
      if (item.command != command) continue;
      if (item.accelerator) keys.push_back({*item.accelerator, ShortcutKeySource::kSaved});
      return keys;
    }
  }
  const auto id = CommandStringId(command);
  if (!id) return keys;
  const config::KeybindingsResolved* read = service ? service->keybindings_resolved() : nullptr;
  const config::KeybindingsResolved none;
  for (const config::CommandKey& key : config::KeysInEffect(read ? *read : none, kKeySystem, *id)) {
    const auto accelerator = AcceleratorForChord(key.chord);
    if (!accelerator || taken(*accelerator)) continue;
    keys.push_back({*accelerator, key.origin == config::KeyOrigin::kFile     ? ShortcutKeySource::kFile
                                  : key.origin == config::KeyOrigin::kPreset ? ShortcutKeySource::kPreset
                                                                             : ShortcutKeySource::kDefault});
  }
  return keys;
}

std::string KeybindingsCannotSave(const ConfigService* service) {
  if (!service) return "Shortcuts can't be saved in this window.";
  if (service->safe_mode_on()) return "Can't save: Crescent is in safe mode, so it does not write to your config folder.";
  if (!service->may_change_files()) return "Can't save: this copy of Crescent runs with its own data folder, so it does not write to your config folder.";
  if (service->config_folder().empty()) return "Can't save: there is no config folder on this computer.";
  if (service->folder_linked()) return "Can't save: your config folder is a link (managed elsewhere).";
  if (!service->folder_writable()) return "Can't save: your config folder is read-only.";
  const config::FileStatus* status = service->status(config::kKeybindingsFileName);
  if (!status) return "Can't save yet: Crescent is still reading keybindings.toml.";
  if (status->symlink || status->hard_linked) return "Can't save: keybindings.toml is a link to another file.";
  if (status->foreign_owner) return "Can't save: keybindings.toml or its folder belongs to another user.";
  if (status->read_only) return "Can't save: keybindings.toml is read-only.";
  switch (status->state) {
    case config::FileState::kError:
      return "Can't save: keybindings.toml has a mistake on line " + base::NumberToString(status->error.line) + ".";
    case config::FileState::kUnreadable:
      return "Can't save: Crescent can't read keybindings.toml.";
    case config::FileState::kTooLarge:
      return "Can't save: keybindings.toml is larger than 1 MiB.";
    case config::FileState::kOk:
    case config::FileState::kMissing:
    case config::FileState::kSymlink:
      break;
  }
  return {};
}

std::u16string ShortcutFileWarning(const ConfigService* service) {
  const config::KeybindingsResolved* keys = service ? service->keybindings_resolved() : nullptr;
  if (!keys || keys->warnings.empty()) return {};
  return u"keybindings.toml, " + base::UTF8ToUTF16(keys->first_warning);
}

config::KeybindingsPage KeybindingsPageNow(const ConfigService* service, bool only_changes, std::string read_at) {
  config::KeybindingsPageFacts facts;
  if (!service) return config::BuildKeybindingsPage(facts, config::ShownFile(), {}, only_changes);
  facts.safe_mode = service->safe_mode_on();
  facts.has_folder = !service->config_folder().empty();
  if (facts.has_folder) facts.path = PathForShow(service->config_folder().AppendASCII(config::kKeybindingsFileName), service->home_folder());
  // The text comes a moment after the first look at it (SubscribeToKeybindingsText).
  if (const config::FileStatus* status = !service->keybindings_read_time().is_null() ? service->status(config::kKeybindingsFileName) : nullptr) {
    facts.loaded = true;
    facts.state = status->state;
    facts.error = status->error;
    facts.cannot_save = KeybindingsCannotSave(service);
    facts.older_in_use = service->keybindings_older_in_use();
    facts.read_at = std::move(read_at);
  }
  return config::BuildKeybindingsPage(facts, service->keybindings_text(), service->keybindings_lines(), only_changes);
}

std::string PathForShow(const base::FilePath& path, const base::FilePath& home) {
  base::FilePath below;
  if (!home.empty() && home.AppendRelativePath(path, &below)) return "~/" + below.AsUTF8Unsafe();
  return path.AsUTF8Unsafe();
}

std::u16string KeybindingsOpenRefusal(const CommandPathFacts& facts) {
  if (!facts.exists) return u"keybindings.toml is not there any more.";
  if (facts.unfollowed_link) return u"Not opened: keybindings.toml is a link. Open the file that it leads to.";
  if (facts.folder) return u"Not opened: keybindings.toml is a folder.";
  if (facts.program) return u"Not opened: the system would start keybindings.toml as a program.";
  return {};
}

config::CommandPriority ShortcutEditorPriority(PrefService* prefs, int command, const std::optional<ui::Accelerator>& binding) {
  if (const auto chosen = BoundShortcutPriority(prefs, command, binding)) return CommandPriorityOf(*chosen);
  const auto id = CommandStringId(command);
  const config::CommandInfo* info = id ? config::FindCommand(*id) : nullptr;
  return info ? info->priority : config::CommandPriority::kBrowser;
}

std::optional<config::KeybindingsChange> ShortcutDraftChange(const std::string& id, const ShortcutDraft& draft, bool* invalid) {
  *invalid = false;
  const bool key_changed = draft.recorded || draft.text != draft.initial_text;
  const bool priority_changed = draft.priority != draft.initial_priority;
  if (!key_changed && (!priority_changed || !draft.initial_binding)) return std::nullopt;
  config::KeybindingsChange change;
  change.id = id;
  if (!key_changed) {
    // Only who gets the key: its own line says so, and the command's other keys stay.
    change.kind = config::KeybindingsChange::Kind::kPriority;
    change.chord = ChordForAccelerator(*draft.initial_binding);
    change.priority = draft.priority;
    return change;
  }
  change.kind = config::KeybindingsChange::Kind::kRecord;
  if (draft.text.empty()) return change;
  const auto binding = ParseShortcut(draft.text);
  if (!binding) {
    *invalid = true;
    return std::nullopt;
  }
  change.chord = ChordForAccelerator(*binding);
  // The line names who gets the key when that was chosen, or is not what the command does by itself.
  const config::CommandInfo* command = config::FindCommand(change.id);
  if (priority_changed || (command && command->priority != draft.priority)) change.priority = draft.priority;
  return change;
}

void SaveKeybindings(ConfigService* service, PrefService* local_state, config::KeybindingsChange change, const std::vector<ShortcutDefault>& defaults,
    ConfigKeybindingsCallback done) {
  if (std::string why = KeybindingsCannotSave(service); !why.empty()) {
    config::KeybindingsSaved refused;
    refused.message = std::move(why);
    std::move(done).Run(std::move(refused));
    return;
  }
  if (change.kind == config::KeybindingsChange::Kind::kRecord) {
    const auto command = CommandNumber(change.id);
    for (const ShortcutDefault& entry : defaults) {
      if (command == entry.command) continue;
      if (auto chord = ChordForAccelerator(entry.accelerator)) change.system_keys.push_back(std::move(*chord));
    }
  }
  const auto pending = PendingChoices(local_state);
  if (!pending) {
    service->ChangeKeybindings(std::move(change), std::move(done));
    return;
  }
  // The saved choices first, on their own: were the change in the same write, a start that did not see the move noted would bring back the keys it replaced.
  MoveChoices(service, local_state, *pending,
      base::BindOnce(
          [](base::WeakPtr<ConfigService> service, config::KeybindingsChange change, ConfigKeybindingsCallback done, config::KeybindingsSaved moved) {
            if (!service) return;
            // A change on top of choices that still apply above the file would not take effect, and only a move that wrote them may clear them.
            if (!moved.ok) {
              std::move(done).Run(std::move(moved));
              return;
            }
            service->ChangeKeybindings(std::move(change), std::move(done));
          },
          service->AsWeakPtr(), std::move(change), std::move(done)));
}

void MoveSavedShortcuts(ConfigService* service, PrefService* local_state, ConfigKeybindingsCallback done) {
  if (!service || !service->may_change_files() || !CanMove(local_state) || Moved(local_state)) return;
  // Choices a later version saved, or that are damaged as a whole, are left as they are.
  const auto saved = ReadSavedChoices(local_state);
  if (!saved) return;
  if (saved->valid.empty() && saved->unreadable.empty()) {
    ForgetSavedShortcuts(local_state);  // nothing to move
    return;
  }
  MoveChoices(service, local_state, *saved, std::move(done));
}

std::u16string DescribeKeybindingsResult(const config::KeybindingsSaved& result) {
  if (!result.ok) {
    if (result.taken) {
      const std::u16string key = ChordText(result.taken->chord);
      if (result.taken->id.empty()) return key + u" is used by text editing or the system.";
      return key + u" is already used by " + CommandDisplayName(result.taken->id) + u".";
    }
    std::u16string message = base::UTF8ToUTF16(result.message);
    if (!message.empty() && message.back() != u'.') message += u'.';
    return message;
  }
  std::u16string text;
  for (const config::TakenKey& key : result.still_taken) {
    if (!text.empty()) text += u" ";
    text += ChordText(key.chord) + u" stays with " + CommandDisplayName(key.id) + u".";
  }
  return text;
}

bool DispatchKeybindingTarget(int command, const KeybindingTargetActions& actions) {
  if (!IsKeybindingTargetId(command)) return false;
  const auto found = ActiveFileKeymap().targets.find(command);
  if (found == ActiveFileKeymap().targets.end()) return false;
  if (command == kAddLeftSplitKeyId) actions.add_left_split.Run();
  else if (command == kWelcomeKeyId) actions.welcome.Run();
  else if (command == kGettingStartedKeyId) actions.getting_started.Run();
  else if (command == kModeOffKeyId) actions.mode_off.Run();
  else if (command == kModeShowKeyId) actions.mode_show.Run();
  else if (command >= kFirstModeKeyId && command <= kLastModeKeyId) actions.mode.Run(found->second.substr(config::kModeKeyPrefix.size()));
  else actions.entry.Run(found->second);
  return true;
}
}  // namespace crescent
