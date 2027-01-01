// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "chrome/app/chrome_command_ids.h"

class BrowserView;
namespace crescent {
// Crescent's reserved command range follows native dynamic menu IDs.
inline constexpr int kToggleSidebarCommand = 2190;
inline constexpr int kClearTodayCommand = 2191;
inline constexpr int kCopyCleanURLCommand = 2192;
inline constexpr int kCopyMarkdownLinkCommand = 2193;
inline constexpr int kCreateSpaceCommand = 2194;
inline constexpr int kRenameSpaceCommand = 2195;
inline constexpr int kNewDocumentCommand = 2196;
inline constexpr int kCopyQuoteCommand = 2197;
// Capture Page: the whole page to the clipboard (crescent/page_capture.h).
// Shift+Cmd+2, an area, keeps Chromium's IDC_SHARING_HUB_SCREENSHOT.
inline constexpr int kCopyFullPageCaptureCommand = 2178;
// ... and the whole page on a gradient card, saved through a Save panel.
inline constexpr int kCapturePortraitCommand = 2179;
// Snapshots (crescent/snapshot_capture.h): Take Snapshot (Shift+Cmd+D, taken
// from Bookmark All Tabs) and, on a snapshot tab, Open Live Page.
inline constexpr int kTakeSnapshotCommand = 2180;
inline constexpr int kOpenLivePageCommand = 2181;
inline constexpr int kSpacesMenuButtonViewId = 2189;
// Arc keyboard-parity commands use the browser-command range 2150–2187.
inline constexpr int kCommandBarCommand = 2150;            // Cmd+T
inline constexpr int kCommandBarCurrentURLCommand = 2151;  // Cmd+L
inline constexpr int kSplitRightCommandBarCommand = 2152;  // Shift+Cmd+E
inline constexpr int kNextSpaceCommand = 2153;             // Opt+Cmd+Right
inline constexpr int kPreviousSpaceCommand = 2154;         // Opt+Cmd+Left
inline constexpr int kCloseSplitPaneCommand = 2155;        // Ctrl+Shift+-
inline constexpr int kNextSplitPaneCommand = 2156;         // Ctrl+Shift+]
inline constexpr int kPreviousSplitPaneCommand = 2157;     // Ctrl+Shift+[
inline constexpr int kSeparateSplitCommand = 2158;
inline constexpr int kBlankWindowCommand = 2159;           // Ctrl+Cmd+N
inline constexpr int kGoToSpaceFirstCommand = 2160;        // Ctrl+1 … Ctrl+9
inline constexpr int kGoToSpaceLastCommand = 2168;
// A Little Crescent window on the Start Page (Arc's New Little Arc Window, File menu), Opt+Cmd+N.
inline constexpr int kNewLittleCrescentWindowCommand = 2169;
inline constexpr int kFocusSplitPaneFirstCommand = 2170;   // Ctrl+Shift+1 … 4
inline constexpr int kFocusSplitPaneLastCommand = 2173;
inline constexpr int kCollapseAllFoldersCommand = 2174;
inline constexpr int kExpandAllFoldersCommand = 2175;
inline constexpr int kViewArchiveCommand = 2176;
// Arc Favorites: add/remove the active tab (Tab menu).
inline constexpr int kToggleFavoriteCommand = 2177;
// All Snoozed: the Library's list of every pin asleep now. No default key. (Outside the contiguous range below, which has no id left, and runs with it: 2178 to 2181 are other
// commands; 2182 is free.)
inline constexpr int kViewAllSnoozedCommand = 2182;
// Blocking ads, trackers and cookie banners on the page's site: off if it is on, on if it is off (the shield's switch, from the command bar). No default key.
inline constexpr int kToggleSiteBlockingCommand = 2183;
// The page's SuperBoost, off if it is on and on if it is off (the page bar's switch; several open its popover). No default key.
inline constexpr int kToggleSuperBoostCommand = 2184;
// Zap: hide a part of the page for good (crescent/superboost_zap.h). Starts picking mode on the page, or ends it. No default key.
inline constexpr int kZapSuperBoostCommand = 2185;
// Record Page (crescent/record_page.h): films this window's pages, or ends the recording that runs. No default key.
inline constexpr int kRecordPageCommand = 2186;
// What keybindings.toml can bind that has no command number of its own (issue #282): the registry's actions, and one number for each entry of commands.jsonc the
// file names (crescent/settings_shortcuts.h, FileKeymap::targets). Their keys run through the same command path as the parity commands. The names end in "Id":
// they are not commands of the registry.
inline constexpr int kAddLeftSplitKeyId = 2400;
inline constexpr int kWelcomeKeyId = 2401;
inline constexpr int kGettingStartedKeyId = 2402;
inline constexpr int kModeOffKeyId = 2403;
inline constexpr int kModeShowKeyId = 2404;
inline constexpr int kFirstEntryKeyId = 2410;
inline constexpr int kLastEntryKeyId = 2609;
// One number for each mode keybindings.toml gives a key ("mode:<id>"); a key for one more than these does nothing.
inline constexpr int kFirstModeKeyId = 2620;
inline constexpr int kLastModeKeyId = 2651;
inline bool IsKeybindingTargetId(int command) {
  return (command >= kAddLeftSplitKeyId && command <= kModeShowKeyId) || (command >= kFirstEntryKeyId && command <= kLastEntryKeyId) ||
         (command >= kFirstModeKeyId && command <= kLastModeKeyId);
}
inline bool IsKeyboardParityCommand(int command) {
  return (command >= kCommandBarCommand && command <= kToggleFavoriteCommand) || command == kViewAllSnoozedCommand ||
         command == kToggleSiteBlockingCommand || command == kToggleSuperBoostCommand || command == kZapSuperBoostCommand || command == kRecordPageCommand || IsKeybindingTargetId(command);
}
// Copy URL and Copy URL as Markdown: they copy in every kind of window, a web app's too.
inline bool IsCopyLinkCommand(int command) {
  return command == kCopyCleanURLCommand || command == kCopyMarkdownLinkCommand;
}
inline bool IsCrescentWindowCommand(int command) {
  return command == kToggleSidebarCommand || command == kClearTodayCommand ||
         command == kCopyCleanURLCommand || command == kCopyMarkdownLinkCommand || command == kCreateSpaceCommand || command == kRenameSpaceCommand || command == kNewDocumentCommand || command == kCopyQuoteCommand || command == kCopyFullPageCaptureCommand || command == kCapturePortraitCommand || command == kTakeSnapshotCommand || command == kOpenLivePageCommand ||
         IsKeyboardParityCommand(command);
}
// The commands only the macOS File menu held. On Windows the app menu offers them: the first list with its New items, the second beside Save Page.
struct AppMenuCommand {
  int command;
  const char16_t* name;
};
inline constexpr AppMenuCommand kAppMenuNewCommands[] = {
    {kBlankWindowCommand, u"Blank Window"},
    {kNewLittleCrescentWindowCommand, u"New Little Crescent Window"},
    {kNewDocumentCommand, u"New Document"}};
inline constexpr AppMenuCommand kAppMenuCaptureCommands[] = {
    {kCopyFullPageCaptureCommand, u"Capture Full Page"},
    {kCapturePortraitCommand, u"Capture in Portrait Mode"}};
inline int SidebarAcceleratorCommandForWindow(int command, bool normal_browser) {
  return command == kToggleSidebarCommand && !normal_browser ? IDC_SAVE_PAGE : command;
}
bool IsSidebarHidden(const BrowserView* view);
bool CanToggleSidebar(const BrowserView* view);
bool ToggleSidebar(BrowserView* view);
}  // namespace crescent
