// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include "crescent/all_snoozed_title.h"
#include "crescent/command_registry.h"
#include "crescent/sidebar_commands.h"
#include "base/strings/string_util.h"
#include "build/build_config.h"
namespace ui { class Accelerator; }
namespace crescent {
// Cocoa menus take precedence over legacy hidden aliases on macOS.
bool GetMacSettingsShortcut(int command, ui::Accelerator* accelerator);
struct SettingsShortcutCommand {
  int id;  // the command number, which saved overrides are keyed by
  std::u16string_view label;
  std::string_view name;  // the stable string id (crescent/command_registry.h)
};
// Not defined: naming an id the registry does not have, or an action, stops the build here.
SettingsShortcutCommand CommandIsNotInTheRegistry();
consteval SettingsShortcutCommand SettingsCommand(std::string_view name) {
  for (const auto& command : kRegisteredCommands) {
    if (command.id == name && command.number != 0) return {command.number, command.label, command.id};
  }
  return CommandIsNotInTheRegistry();
}
// Commands backed by the current browser. Unbuilt Arc-only actions are not
// presented as working Crescent commands. Key labels come from native maps.
// Numbers and labels come from the command registry; this is the order of
// Settings > Shortcuts.
inline constexpr SettingsShortcutCommand kSettingsShortcutCommands[] = {
    // Cmd/Ctrl+T and Cmd/Ctrl+L open the command bar (Arc parity). New Tab has
    // no default key: in a normal window it opens the command bar too, as the
    // sidebar "+" does, and no command opens a plain New Tab page.
    SettingsCommand("command_bar.open"),
    SettingsCommand("command_bar.open_current_url"),
    SettingsCommand("tab.new"),
    SettingsCommand("window.new"),
    SettingsCommand("window.new_private"),
    SettingsCommand("tab.archive"),
    SettingsCommand("window.close"),
    SettingsCommand("tab.reopen_closed"),
    SettingsCommand("tab.toggle_pin"),
    SettingsCommand("sidebar.toggle"),
    SettingsCommand("today.clear"),
    SettingsCommand("url.copy_clean"),
    SettingsCommand("url.copy_markdown"),
    SettingsCommand("url.copy_quote"),
    SettingsCommand("space.create"),
    SettingsCommand("space.rename"),
    SettingsCommand("document.new"),
    SettingsCommand("split.create"),
    SettingsCommand("split.add_right"),
    SettingsCommand("split.close_pane"),
    SettingsCommand("split.next_pane"),
    SettingsCommand("split.previous_pane"),
    SettingsCommand("split.focus_pane_1"),
    SettingsCommand("split.focus_pane_2"),
#if BUILDFLAG(IS_WIN)
    SettingsCommand("split.focus_pane_3"),
    SettingsCommand("split.focus_pane_4"),
#endif
    SettingsCommand("split.separate"),
    SettingsCommand("space.next"),
    SettingsCommand("space.previous"),
    SettingsCommand("space.select_1"),
    SettingsCommand("space.select_2"),
    SettingsCommand("space.select_3"),
    SettingsCommand("space.select_4"),
    SettingsCommand("space.select_5"),
    SettingsCommand("space.select_6"),
    SettingsCommand("space.select_7"),
    SettingsCommand("space.select_8"),
    SettingsCommand("space.select_9"),
    SettingsCommand("folder.collapse_all"),
    SettingsCommand("folder.expand_all"),
    SettingsCommand("archive.show"),
    SettingsCommand("snoozed.show"),
    SettingsCommand("site.toggle_blocking"),
    SettingsCommand("superboost.toggle_site"),
    SettingsCommand("superboost.zap"),
    SettingsCommand("window.new_blank"),
    SettingsCommand("tab.duplicate"),
    SettingsCommand("capture.select_area"),
    SettingsCommand("capture.copy_full_page"),
    SettingsCommand("capture.save_portrait"),
    SettingsCommand("capture.record_page"),
    SettingsCommand("snapshot.take"),
    SettingsCommand("sidebar.toggle_collapse"),
    SettingsCommand("tab.next"),
    SettingsCommand("tab.previous"),
    SettingsCommand("address_bar.focus"),
    SettingsCommand("page.back"),
    SettingsCommand("page.forward"),
    SettingsCommand("page.reload"),
    SettingsCommand("page.reload_bypassing_cache"),
    SettingsCommand("page.find"),
    SettingsCommand("page.find_next"),
    SettingsCommand("page.find_previous"),
    SettingsCommand("page.print"),
    SettingsCommand("page.save_as"),
    SettingsCommand("downloads.open"),
    SettingsCommand("history.open"),
    SettingsCommand("bookmarks.open_manager"),
    SettingsCommand("extensions.open"),
    SettingsCommand("settings.open"),
    SettingsCommand("zoom.in"),
    SettingsCommand("zoom.out"),
    SettingsCommand("zoom.reset"),
    SettingsCommand("window.toggle_fullscreen"),
    SettingsCommand("devtools.open"),
    SettingsCommand("devtools.open_console"),
    SettingsCommand("devtools.inspect"),
    SettingsCommand("page.view_source"),
};
// The All Snoozed panel and the catalog call the command the same thing.
static_assert(SettingsCommand("snoozed.show").label == kAllSnoozedCommandTitle);
inline std::u16string NormalizeShortcutSearch(std::u16string_view value) {
  auto text = base::ToLowerASCII(value);
  for (const auto& [from, to] : {
      std::pair<std::u16string_view, std::u16string_view>{u"command", u"cmd"},
      {u"control", u"ctrl"}, {u"option", u"alt"},
      {u"⌘", u"cmd"}, {u"⌃", u"ctrl"}, {u"⌥", u"alt"}, {u"⇧", u"shift"}})
    base::ReplaceSubstringsAfterOffset(&text, 0, from, to);
  std::erase_if(text, [](char16_t c) { return base::IsAsciiWhitespace(c) || c == u'+'; });
  // Modifier order differs between platform labels and typed descriptions.
  std::u16string modifiers;
  for (const auto word : {u"ctrl", u"alt", u"shift", u"cmd"}) {
    if (text.find(word) == std::u16string::npos) continue;
    modifiers += word;
    base::ReplaceSubstringsAfterOffset(&text, 0, word, u"");
  }
  return modifiers + text;
}
inline bool ShortcutSearchMatches(std::u16string_view query,
                                  std::u16string_view label,
                                  std::u16string_view binding) {
  if (query.empty()) return true;
  const auto needle = NormalizeShortcutSearch(query);
  return NormalizeShortcutSearch(label).find(needle) != std::u16string::npos ||
         (!binding.empty() && NormalizeShortcutSearch(binding).find(needle) != std::u16string::npos);
}
}  // namespace crescent
