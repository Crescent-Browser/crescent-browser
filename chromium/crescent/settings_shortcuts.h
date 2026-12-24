// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <map>
#include <optional>
#include <set>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/values.h"
#include "base/functional/callback.h"
#include "components/prefs/pref_service.h"
#include "ui/base/accelerators/accelerator.h"
#include "crescent/default_keys.h"
#include "crescent/use_both_policy.h"
#include <native/core/config/keybindings_edit.h>
#include <native/core/config/keybindings_map.h>
#include <native/core/config/keybindings_page.h>
#if defined(__OBJC__)
@class NSEvent;
#endif
namespace views { class Widget; }
namespace crescent {
class ConfigService;
// ---- The choices Settings saved before it wrote keybindings.toml ----
// Local State. They are moved into the file once (MoveSavedShortcuts) and cleared; until then they apply above the file, as they used to.
inline constexpr char kShortcutOverrides[] = "crescent.shortcut_overrides";
// A copy of the saved choices from before they were moved, and that they have been (a tidy-up: the record of the move is kShortcutsMoveFileName,
// crescent/config_service.h).
inline constexpr char kShortcutOverridesBackup[] = "crescent.shortcut_overrides_backup";
inline constexpr char kShortcutOverridesMoved[] = "crescent.shortcut_overrides_moved";
struct ShortcutOverride {
  int command;
  std::optional<ui::Accelerator> accelerator;
  ShortcutPriority priority;
};
// Saved as version 2 ("priority": browser, both or website). Version 1 stored
// a "browserPriority" boolean; it reads as browser or website.
inline constexpr int kShortcutOverridesVersion = 2;
// Find and Print, which web apps use as much as the browser does, default to Use Both: the page first, then a second press within 2 seconds.
bool DefaultsToUseBoth(int command);
// Commands of Crescent's own that a website's key must not take: Pin/Unpin Tab, Show/Hide Sidebar, Collapse Sidebar, Duplicate Tab, New Split View and Capture
// Area. (Its other window, tab, Space, split, Little Crescent, Today, URL-copy, capture and snapshot commands are browser first already: they are Crescent's own
// command numbers or Chromium's reserved ones; the registry table, native/core/config/command_registry_table.h, says each one's priority.) The page-level commands
// (Find, Print, reload, zoom, back, Save As, DevTools) keep their rule so web apps keep their keys. A saved choice, and a line of keybindings.toml, win over this.
bool DefaultsToBrowserFirst(int command);
// The saved choice for a command, if any (nullopt for unreadable settings).
std::optional<ShortcutPriority> SavedShortcutPriority(PrefService* prefs, int command);
struct ShortcutDefault { int command; ui::Accelerator accelerator; };
// The choices still waiting to move: empty once they have moved. An entry that can't be read is left out and the others still apply; none when the whole is
// damaged or from a later version.
std::optional<std::vector<ShortcutOverride>> ReadShortcutOverrides(PrefService* prefs);
std::optional<ui::Accelerator> ParseShortcut(std::u16string_view text);
// The keys a text names, whether or not a person may assign them (Cmd+Q is the
// system's): what ParseShortcut reads before its safety check.
std::optional<ui::Accelerator> ParseShortcutKeys(std::u16string_view text);
std::u16string FormatShortcut(const ui::Accelerator& accelerator);
bool IsSafeShortcut(const ui::Accelerator& accelerator, config::Os os = kKeySystem);
// Tests only: writes one saved choice as an earlier version of Settings did.
void SetShortcutOverrideForTesting(PrefService* prefs, int command,
    std::optional<ui::Accelerator> accelerator, ShortcutPriority priority);
struct ShortcutResolution {
  bool customized;
  std::optional<int> command;  // Empty when a former default is unbound.
};
ShortcutResolution ResolveShortcut(const std::vector<ShortcutOverride>& overrides,
    const ui::Accelerator& accelerator, std::optional<int> default_command);
// The key that runs `command` now, for labels: the person's own binding (none
// once they unbound it), else the first of `defaults` (the platform's keys for
// it, preferred first) that no other command's binding has taken. It names only
// keys that ResolveShortcut sends to `command`.
std::optional<ui::Accelerator> EffectiveShortcut(const std::vector<ShortcutOverride>& overrides,
    int command, const std::vector<ui::Accelerator>& defaults);
// ---- keybindings.toml (issue #282; native/core/config/keybindings_map.h) ----
// Keys are, lowest first: the shipped ones, the file's preset, the file, then (until they have moved into the file) the choices saved by Settings for the
// commands they name. Without a file the keymap is empty and everything below answers as the saved choices alone would.
struct FileKey {
  std::optional<int> command;  // none: the key does nothing
  ShortcutPriority priority = ShortcutPriority::kBrowser;
  bool kept = false;  // a shipped key that stays beside the command's new one
  bool operator==(const FileKey&) const = default;
};
// A line of keybindings.toml that is not one key: a sequence, a held modifier, a mouse button or a swipe (crescent/key_triggers.h and key_hold_mac.h run them).
// Only kinds the browser acts on (config::KeyTriggerActs) are here.
struct FileTrigger {
  FileTrigger();
  FileTrigger(const FileTrigger&);
  FileTrigger& operator=(const FileTrigger&);
  ~FileTrigger();
  config::KeyTrigger trigger;
  std::string id;              // empty for a line that turns a held modifier, button or swipe off
  std::optional<int> command;  // none: the button or swipe does nothing
  bool operator==(const FileTrigger&) const = default;
};
struct FileKeymap {
  std::map<ui::Accelerator, FileKey> keys;
  std::map<int, std::optional<ui::Accelerator>> shown;  // the key in menus and labels, for commands whose key the file changed
  std::map<int, std::string> targets;                   // the id behind each number of IsKeybindingTargetId
  std::vector<FileTrigger> triggers;                    // in the order of their lines, held modifiers last
  std::set<int> taken;                                  // commands a sequence took a key from, for HasKey's fallback rule
  // What the file and its preset say of a sequence's first chord alone, for a window where none of its sequences runs. None: the shipped key.
  std::map<ui::Accelerator, FileKey> beneath;
  bool operator==(const FileKeymap&) const = default;
};
// `modes` are the ids of the modes that have a file: their keys get their numbers first, so that keys for modes that are not there crowd out none.
FileKeymap BuildFileKeymap(const config::KeybindingsResolved& resolved, const std::set<std::string>& modes = {});
// The browser's keymap, on the UI thread. Empty until a file is read.
const FileKeymap& ActiveFileKeymap();
void SetFileKeymap(FileKeymap keymap);
// The keys SuperBoost commands ask for by default, as (command ids, chord) (superboost_script_policy.h). Each is added to the keymap of the file only where its
// chord is free of the browser's shipped keys and of keybindings.toml, for the commands that have no key from the file. The page gets such a key first.
void SetSuperBoostKeys(std::vector<std::pair<std::vector<std::string>, config::KeyChord>> keys);
base::CallbackListSubscription SubscribeFileKeymap(base::RepeatingClosure callback);
// The id behind a number of IsKeybindingTargetId now; empty for every other command, and for a number that nothing has. Reading the file again may give a number to
// another id, so whoever keeps a number for later asks for its id at once, and again before it runs.
std::string KeybindingTargetId(int command);
// Told each time keybindings.toml is read again and is not the same but for its comments, also when no key is different for it.
base::CallbackListSubscription SubscribeFileReread(base::RepeatingClosure callback);
// Whether a sequence of the file starts with this key.
bool StartsASequence(const FileKeymap& keymap, const ui::Accelerator& accelerator);
const FileKey* FindFileKey(const FileKeymap& keymap, const ui::Accelerator& accelerator);
// An accelerator as a chord of the file (the other way is AcceleratorForChord, crescent/default_keys.h); none for a key the file has no name for.
std::optional<config::KeyChord> ChordForAccelerator(const ui::Accelerator& accelerator);
// What a key does, given the command the shipped tables would run.
ShortcutResolution ResolveBoundShortcut(const std::vector<ShortcutOverride>& overrides, const FileKeymap& keymap,
    const ui::Accelerator& accelerator, std::optional<int> default_command, const base::RepeatingCallback<bool(const std::string&)>& absent = {});
// `absent`, when given, says of a target of the file (FileKeymap::targets) that it is not there in this window: its key is as if the file did not bind it.
ShortcutResolution ResolveBoundShortcut(PrefService* prefs, const ui::Accelerator& accelerator, std::optional<int> default_command,
    const base::RepeatingCallback<bool(const std::string&)>& absent = {});
// The key a person chose for `command`, for menus and labels: none when neither Settings nor the file says anything about it (the platform's keys then apply),
// and an empty inner value when it was left without a key.
std::optional<std::optional<ui::Accelerator>> ChosenShortcut(PrefService* prefs, int command);
// The priority of the file's line for the key `pressed`, when it runs `command`. None for a shipped key, and where Settings has saved a choice for the command.
std::optional<ShortcutPriority> FileShortcutPriority(PrefService* prefs, int command, const ui::Accelerator& pressed);
// Who gets `pressed` when it runs `command` and a website also uses it: the choice saved by Settings, else FileShortcutPriority. None when neither says.
std::optional<ShortcutPriority> BoundShortcutPriority(PrefService* prefs, int command, const std::optional<ui::Accelerator>& pressed);
// The choices saved by Settings, by id, for the file's warnings.
std::vector<config::SettingsKey> SettingsKeysForFile(PrefService* prefs);
// Keeps the browser's keymap as keybindings.toml reads. Once; a second call does nothing until the service it followed is gone.
void FollowFileKeybindings(ConfigService* service);
// Tells the service what Settings has saved, for the clash warnings. Each window calls it when the saved choices change.
void ReportShortcutOverrides(ConfigService* service, PrefService* local_state);
// ---- Settings > Shortcuts as a view of the file (issue #282, PR 4) ----
// All on the UI thread. Writes happen on the config file sequence (ConfigService::ChangeKeybindings); the file's reload then updates the keys.
enum class ShortcutKeySource { kDefault, kPreset, kFile, kSaved };
// "Default", "Preset", "File", or "Settings" for a choice that has not moved into the file yet.
std::u16string_view ShortcutKeySourceName(ShortcutKeySource source);
struct ShortcutKeyInEffect {
  ui::Accelerator key;
  ShortcutKeySource source;
  bool operator==(const ShortcutKeyInEffect&) const = default;
};
// The keys that run `command`, the one menus show first, from the last version of the file that could be read.
std::vector<ShortcutKeyInEffect> ShortcutKeysOf(const ConfigService* service, PrefService* local_state, int command);
// Why Settings cannot write keybindings.toml now, as one line; empty when it can.
std::string KeybindingsCannotSave(const ConfigService* service);
// The sequences, held modifiers, buttons and swipes that run `command`, as Settings shows them ("\u2318G A", "Hold Option", "mouse:4"). Settings never changes them.
std::vector<std::u16string> ShortcutTriggersOf(const ConfigService* service, int command);
// What a command is called in Settings; an entry of commands.jsonc goes by its id.
std::u16string CommandDisplayName(const std::string& id);
// The first thing the file's reader skipped, as the Shortcuts page shows it ("keybindings.toml, line 4: ..."); empty when there is nothing.
// What is true of another system names it ("line 4: on macOS: ...").
std::u16string ShortcutFileWarning(const ConfigService* service);

// ---- Settings > Shortcuts > Keybindings file ----
// The page as it is now, from what the service last read of the file (config::BuildKeybindingsPage says what it holds). `service` may be null. The caller is subscribed to
// the text (ConfigService::SubscribeToKeybindingsText), or the page says only that the file is being read. `read_at` is
// ConfigService::keybindings_read_time() as the person reads a time.
config::KeybindingsPage KeybindingsPageNow(const ConfigService* service, bool only_changes, std::string read_at);
// A path as Settings shows it: with ~ for the home folder.
std::string PathForShow(const base::FilePath& path, const base::FilePath& home);
struct CommandPathFacts;
// Why Open in Editor does not ask the system to open keybindings.toml, or empty: the file has gone, what its name leads to is a folder or would start a program (the file
// may be a link to anything), or it is a link on Windows, where what it leads to is not looked at.
std::u16string KeybindingsOpenRefusal(const CommandPathFacts& facts);
// What the editor of one command holds when Save is pressed.
struct ShortcutDraft {
  bool recorded = false;  // a key was recorded, whether or not it differs from the one shown
  std::u16string text;    // the field, and what it held when the editor opened
  std::u16string initial_text;
  std::optional<ui::Accelerator> initial_binding;
  config::CommandPriority priority = config::CommandPriority::kBrowser;
  config::CommandPriority initial_priority = config::CommandPriority::kBrowser;
};
// The priority the editor of `command` starts from, for the key `binding` it shows: what is configured, whatever the window is doing. A choice Settings saved,
// else the file's line for that key, else the command's own (the registry's). Full screen, app windows and a claimed key change only who gets a key as it is
// pressed (KeyShortcutPriority, crescent/use_both.h), never what Settings shows or writes.
config::CommandPriority ShortcutEditorPriority(PrefService* prefs, int command, const std::optional<ui::Accelerator>& binding);
// The change Save makes for it; none when there is nothing to save, and none with `invalid` set when the text is not a key a person may choose.
std::optional<config::KeybindingsChange> ShortcutDraftChange(const std::string& id, const ShortcutDraft& draft, bool* invalid);
// Makes one change. Saved choices that have not moved yet move first, in a write of their own; where that fails the change is not made, Reset All included. `defaults` are the platform's keys
// (GetPlatformShortcutDefaults): those of text editing and the system are refused. `done` may run before this returns.
void SaveKeybindings(ConfigService* service, PrefService* local_state, config::KeybindingsChange change, const std::vector<ShortcutDefault>& defaults,
    base::OnceCallback<void(config::KeybindingsSaved)> done);
// The one-time move of the saved choices into the file, for a run that may change the person's files. The choices are copied to kShortcutOverridesBackup first
// and cleared once the move is recorded as done (ConfigService::MoveShortcuts); a move that fails for any reason leaves them, for the next start. `done` runs
// only when there was something to move.
void MoveSavedShortcuts(ConfigService* service, PrefService* local_state,
    base::OnceCallback<void(config::KeybindingsSaved)> done = base::OnceCallback<void(config::KeybindingsSaved)>());
// A refusal, or what a Reset could not give back, in the words Settings shows; empty for a plain success.
std::u16string DescribeKeybindingsResult(const config::KeybindingsSaved& result);
// Runs what a number of IsKeybindingTargetId stands for. False when the number stands for nothing now.
struct KeybindingTargetActions {
  base::RepeatingClosure add_left_split;
  base::RepeatingClosure welcome;
  base::RepeatingClosure getting_started;
  base::RepeatingCallback<void(const std::string& id)> entry;  // of commands.jsonc
  base::RepeatingClosure mode_off;
  base::RepeatingClosure mode_show;
  base::RepeatingCallback<void(const std::string& id)> mode;  // of modes/: on, and off again when it is on
};
bool DispatchKeybindingTarget(int command, const KeybindingTargetActions& actions);
// Desktop adapter: the platform's own keys for `command`, preferred first.
std::vector<ui::Accelerator> PlatformShortcutsFor(int command);
// Desktop adapter; includes protected editing/native-menu combinations.
std::vector<ShortcutDefault> GetPlatformShortcutDefaults();
void RestoreMacShortcutMenus();
void ApplyMacShortcutMenus();
void UpdateMacShortcutMenus();
class ShortcutKeyCapture {
 public:
  virtual ~ShortcutKeyCapture() = default;
};
std::unique_ptr<ShortcutKeyCapture> CaptureMacShortcut(
    const std::vector<views::Widget*>& windows,
    base::RepeatingCallback<void(std::optional<ui::Accelerator>)> callback);
#if defined(__OBJC__)
ShortcutResolution ResolveMacShortcut(NSEvent* event, int default_command);
#endif
// Desktop adapter, macOS: watches for the sequences and held modifiers of keybindings.toml from now on (crescent/key_sequences_mac.h, crescent/key_hold_mac.h). A
// second call does nothing.
void StartKeySequences();
}  // namespace crescent
