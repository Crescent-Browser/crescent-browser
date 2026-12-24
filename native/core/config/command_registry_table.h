// Copyright 2026 Crescent Authors. MIT License.
// Crescent's command registry: every command that has a stable string id (issue #282), and its default keys. THIS IS THE ONE LIST. It is included more than once, so it has no
// include guard: native/core/config/command_registry.h reads it as portable data (the loader, commands.jsonc and the command line tool need no Chromium), and
// chromium/crescent/command_registry.h reads the same lines to get each command's number. After a change here, run tools/keybindings_reference.py; a new command
// also gets a line at the end of command_ids.lock.
//
//   CRESCENT_COMMAND(id, command, group, priority, description, macos, linux, windows)  a browser command (an IDC_* or crescent::k*Command number)
//   CRESCENT_ACTION(id, action, group, priority, description, macos, linux, windows)    something Crescent does that has no command number
//   CRESCENT_MAC_FALLBACK_KEY(id, chord, holder)   at the end, read only where the macro is defined: see there
//
// IDS AND GROUP NAMES ARE PERMANENT once released: people write them in their own files. Never rename or reuse one; add a new one instead. command_ids.lock
// keeps every released id with what it runs, and ctest fails when one of them changes.
//   * `subject.action`: lowercase a-z, digits and _, exactly one dot. The subject is what is acted on (tab, space, split, url, page, window ...), plural
//     where the thing is a list (downloads, bookmarks, extensions, settings). The action is a verb phrase (select_3, toggle_pin, go_home), or the direction of
//     a step (next, previous, back, forward, in, out). A numbered family ends _1, _2, ...
//   * `open` is for pages and windows, `show` for panels and menus. The command bar is the exception: command_bar.open, as issue #282 names it.
//   * `new` makes a tab, window or document, as the menus say; `create` makes a Space, a tab group or a split.
//   * Never `user.` or `crescent.`: those ids are the command-bar entries of commands.jsonc.
//
// group     what omit_defaults will turn off at once (kCommandGroups in command_registry.h). Its name is as permanent as an id.
// priority  who gets the key first by default when a website uses it too: kBrowser, kBoth (the page, then a second press) or kWebsite. Crescent's own window, tab, sidebar,
//   Space, split and Little Crescent commands are kBrowser (chromium/crescent/settings_shortcuts.cc DefaultsToBrowserFirst); only Find and Print are kBoth; the
//   page-level ones (reload, zoom, back, Save As, DevTools ...) stay kWebsite so web apps keep their keys. A saved choice or a line of keybindings.toml wins.
// macos, linux, windows  the default keys, separated by spaces, the one menus and Settings show first. "" means no key on that system. THE BROWSER'S
//   ACCELERATOR TABLES AND MACOS MENUS ARE FILLED FROM HERE (chromium/crescent/default_keys.h): a change here is a change of the shipped key. Mod is Cmd on
//   macOS and Ctrl elsewhere; modifiers are written in the order Mod, Ctrl, Alt, Shift, Fn. Punctuation is named (Comma, Period, Slash, Minus, Equal,
//   BracketLeft, BracketRight). Number-pad, media and browser keys, and keys that are a modifier alone, are Chromium's and not listed. A new macOS key shown
//   by a menu also needs its command in kMacMenuKeyCommands. Off macOS, never Ctrl+Alt on Windows, where it is AltGr.
//   tests/command_registry_defaults_test.py holds these against Chromium's own keys (tests/fixtures/chromium_default_keys.json).

// ---- Command bar ----
CRESCENT_COMMAND("command_bar.open", kCommandBarCommand, "command_bar", kBrowser, "Open Command Bar", "Mod+T", "Mod+T", "Mod+T")
CRESCENT_COMMAND("command_bar.open_current_url", kCommandBarCurrentURLCommand, "command_bar", kBrowser, "Open Command Bar with Current URL", "Mod+L", "Mod+L", "Mod+L")

// ---- Tabs ----
CRESCENT_COMMAND("tab.new", IDC_NEW_TAB, "tabs", kBrowser, "New Tab (opens the Command Bar)", "", "", "")
CRESCENT_COMMAND("tab.archive", IDC_CLOSE_TAB, "tabs", kBrowser, "Archive Tab", "Mod+W", "Mod+W Mod+F4", "Mod+W Mod+F4")
CRESCENT_COMMAND("tab.reopen_closed", IDC_RESTORE_TAB, "tabs", kBrowser, "Reopen Closed Tab", "Mod+Shift+T", "Mod+Shift+T", "Mod+Shift+T")
CRESCENT_COMMAND("tab.toggle_pin", IDC_WINDOW_PIN_TAB, "tabs", kBrowser, "Pin / Unpin Tab", "Mod+D", "Mod+D", "Mod+D")
CRESCENT_COMMAND("tab.toggle_favorite", kToggleFavoriteCommand, "tabs", kBrowser, "Add or Remove Favorite", "", "", "")
CRESCENT_COMMAND("tab.duplicate", IDC_DUPLICATE_TAB, "tabs", kBrowser, "Duplicate Tab", "", "Alt+Shift+D", "Alt+Shift+D")
CRESCENT_COMMAND("today.clear", kClearTodayCommand, "tabs", kBrowser, "Clear Today", "Mod+Shift+K", "Mod+Shift+K", "Mod+Shift+K")
CRESCENT_COMMAND("document.new", kNewDocumentCommand, "tabs", kBrowser, "New Document", "", "", "")
CRESCENT_COMMAND("tab.next", IDC_SELECT_NEXT_TAB, "tabs", kBrowser, "Select Next Tab", "Mod+Shift+BracketRight Ctrl+PageDown Mod+Alt+Down", "Mod+PageDown", "Mod+PageDown")
CRESCENT_COMMAND("tab.previous", IDC_SELECT_PREVIOUS_TAB, "tabs", kBrowser, "Select Previous Tab", "Mod+Shift+BracketLeft Ctrl+PageUp Mod+Alt+Up", "Mod+PageUp", "Mod+PageUp")
CRESCENT_COMMAND("tab.cycle_next", IDC_CYCLE_TO_NEXT_TAB, "tabs", kBrowser, "Cycle to Next Tab", "Ctrl+Tab", "Mod+Tab", "Mod+Tab")
CRESCENT_COMMAND("tab.cycle_previous", IDC_CYCLE_TO_PREV_TAB, "tabs", kBrowser, "Cycle to Previous Tab", "Ctrl+Shift+Tab", "Mod+Shift+Tab", "Mod+Shift+Tab")
CRESCENT_COMMAND("tab.move_next", IDC_MOVE_TAB_NEXT, "tabs", kWebsite, "Move Tab Forward", "Ctrl+Shift+PageDown", "Mod+Shift+PageDown", "Mod+Shift+PageDown")
CRESCENT_COMMAND("tab.move_previous", IDC_MOVE_TAB_PREVIOUS, "tabs", kWebsite, "Move Tab Backward", "Ctrl+Shift+PageUp", "Mod+Shift+PageUp", "Mod+Shift+PageUp")
CRESCENT_COMMAND("tab.select_1", IDC_SELECT_TAB_0, "tabs", kWebsite, "Select Tab 1", "Mod+1", "Mod+1 Alt+1", "Mod+1")
CRESCENT_COMMAND("tab.select_2", IDC_SELECT_TAB_1, "tabs", kWebsite, "Select Tab 2", "Mod+2", "Mod+2 Alt+2", "Mod+2")
CRESCENT_COMMAND("tab.select_3", IDC_SELECT_TAB_2, "tabs", kWebsite, "Select Tab 3", "Mod+3", "Mod+3 Alt+3", "Mod+3")
CRESCENT_COMMAND("tab.select_4", IDC_SELECT_TAB_3, "tabs", kWebsite, "Select Tab 4", "Mod+4", "Mod+4 Alt+4", "Mod+4")
CRESCENT_COMMAND("tab.select_5", IDC_SELECT_TAB_4, "tabs", kWebsite, "Select Tab 5", "Mod+5", "Mod+5 Alt+5", "Mod+5")
CRESCENT_COMMAND("tab.select_6", IDC_SELECT_TAB_5, "tabs", kWebsite, "Select Tab 6", "Mod+6", "Mod+6 Alt+6", "Mod+6")
CRESCENT_COMMAND("tab.select_7", IDC_SELECT_TAB_6, "tabs", kWebsite, "Select Tab 7", "Mod+7", "Mod+7 Alt+7", "Mod+7")
CRESCENT_COMMAND("tab.select_8", IDC_SELECT_TAB_7, "tabs", kWebsite, "Select Tab 8", "Mod+8", "Mod+8 Alt+8", "Mod+8")
CRESCENT_COMMAND("tab.select_last", IDC_SELECT_LAST_TAB, "tabs", kWebsite, "Select Last Tab", "Mod+9", "Mod+9 Alt+9", "Mod+9")
CRESCENT_COMMAND("tab.search", IDC_TAB_SEARCH, "tabs", kWebsite, "Search Tabs", "Mod+Shift+A", "Mod+Shift+A", "Mod+Shift+A")

// ---- Tab groups ----
CRESCENT_COMMAND("tab_group.create", IDC_CREATE_NEW_TAB_GROUP, "tab_groups", kWebsite, "Create Tab Group", "Mod+Ctrl+P", "Alt+Shift+P", "Alt+Shift+P")
CRESCENT_COMMAND("tab_group.new_tab", IDC_ADD_NEW_TAB_TO_GROUP, "tab_groups", kWebsite, "New Tab in Group", "Mod+Ctrl+C", "Alt+Shift+C", "Alt+Shift+C")
CRESCENT_COMMAND("tab_group.close", IDC_CLOSE_TAB_GROUP, "tab_groups", kWebsite, "Close Tab Group", "Mod+Ctrl+W", "Alt+Shift+W", "Alt+Shift+W")
CRESCENT_COMMAND("tab_group.next", IDC_FOCUS_NEXT_TAB_GROUP, "tab_groups", kWebsite, "Next Tab Group", "Mod+Ctrl+X", "Alt+Shift+X", "Alt+Shift+X")
CRESCENT_COMMAND("tab_group.previous", IDC_FOCUS_PREV_TAB_GROUP, "tab_groups", kWebsite, "Previous Tab Group", "Mod+Ctrl+Z", "Alt+Shift+Z", "Alt+Shift+Z")

// ---- Spaces ----
CRESCENT_COMMAND("space.create", kCreateSpaceCommand, "spaces", kBrowser, "Create Space", "", "", "")
CRESCENT_COMMAND("space.rename", kRenameSpaceCommand, "spaces", kBrowser, "Rename Space", "", "", "")
CRESCENT_COMMAND("space.next", kNextSpaceCommand, "spaces", kBrowser, "Next Space", "Mod+Alt+Right", "", "Alt+PageDown")
CRESCENT_COMMAND("space.previous", kPreviousSpaceCommand, "spaces", kBrowser, "Previous Space", "Mod+Alt+Left", "", "Alt+PageUp")
CRESCENT_COMMAND("space.select_1", kGoToSpaceFirstCommand + 0, "spaces", kBrowser, "Go to Space 1", "Ctrl+1", "", "Alt+1")
CRESCENT_COMMAND("space.select_2", kGoToSpaceFirstCommand + 1, "spaces", kBrowser, "Go to Space 2", "Ctrl+2", "", "Alt+2")
CRESCENT_COMMAND("space.select_3", kGoToSpaceFirstCommand + 2, "spaces", kBrowser, "Go to Space 3", "Ctrl+3", "", "Alt+3")
CRESCENT_COMMAND("space.select_4", kGoToSpaceFirstCommand + 3, "spaces", kBrowser, "Go to Space 4", "Ctrl+4", "", "Alt+4")
CRESCENT_COMMAND("space.select_5", kGoToSpaceFirstCommand + 4, "spaces", kBrowser, "Go to Space 5", "Ctrl+5", "", "Alt+5")
CRESCENT_COMMAND("space.select_6", kGoToSpaceFirstCommand + 5, "spaces", kBrowser, "Go to Space 6", "Ctrl+6", "", "Alt+6")
CRESCENT_COMMAND("space.select_7", kGoToSpaceFirstCommand + 6, "spaces", kBrowser, "Go to Space 7", "Ctrl+7", "", "Alt+7")
CRESCENT_COMMAND("space.select_8", kGoToSpaceFirstCommand + 7, "spaces", kBrowser, "Go to Space 8", "Ctrl+8", "", "Alt+8")
CRESCENT_COMMAND("space.select_9", kGoToSpaceFirstCommand + 8, "spaces", kBrowser, "Go to Space 9", "Ctrl+9", "", "Alt+9")

// ---- Split View ----
CRESCENT_COMMAND("split.create", IDC_NEW_SPLIT_TAB, "splits", kBrowser, "Add Split View", "", "Alt+Shift+N", "Alt+Shift+N")
CRESCENT_COMMAND("split.add_right", kSplitRightCommandBarCommand, "splits", kBrowser, "Split Right with New Page", "Mod+Shift+E Ctrl+Shift+Equal", "", "Alt+Shift+Equal")
CRESCENT_ACTION("split.add_left", add_left_split, "splits", kBrowser, "Add Left Split", "", "", "")
CRESCENT_COMMAND("split.close_pane", kCloseSplitPaneCommand, "splits", kBrowser, "Close This Split Pane", "Ctrl+Shift+Minus", "", "Alt+Shift+Minus")
CRESCENT_COMMAND("split.next_pane", kNextSplitPaneCommand, "splits", kBrowser, "Next Split Pane", "Ctrl+Shift+BracketRight", "", "Alt+Shift+BracketRight")
CRESCENT_COMMAND("split.previous_pane", kPreviousSplitPaneCommand, "splits", kBrowser, "Previous Split Pane", "Ctrl+Shift+BracketLeft", "", "Alt+Shift+BracketLeft")
CRESCENT_COMMAND("split.focus_pane_1", kFocusSplitPaneFirstCommand + 0, "splits", kBrowser, "Switch to Split Pane 1", "Ctrl+Shift+1", "", "Alt+Shift+1")
CRESCENT_COMMAND("split.focus_pane_2", kFocusSplitPaneFirstCommand + 1, "splits", kBrowser, "Switch to Split Pane 2", "Ctrl+Shift+2", "", "Alt+Shift+2")
CRESCENT_COMMAND("split.focus_pane_3", kFocusSplitPaneFirstCommand + 2, "splits", kBrowser, "Switch to Split Pane 3", "Ctrl+Shift+3", "", "Alt+Shift+3")
CRESCENT_COMMAND("split.focus_pane_4", kFocusSplitPaneFirstCommand + 3, "splits", kBrowser, "Switch to Split Pane 4", "Ctrl+Shift+4", "", "Alt+Shift+4")
CRESCENT_COMMAND("split.separate", kSeparateSplitCommand, "splits", kBrowser, "Separate Page from Split View", "", "", "")

// ---- Sidebar ----
CRESCENT_COMMAND("sidebar.toggle", kToggleSidebarCommand, "sidebar", kBrowser, "Show / Hide Sidebar", "Mod+S", "Mod+S", "Mod+S")
CRESCENT_COMMAND("sidebar.toggle_collapse", IDC_TOGGLE_VERTICAL_TABS_COLLAPSE, "sidebar", kBrowser, "Collapse / Expand Sidebar", "Mod+Shift+L", "Mod+Shift+L", "Mod+Shift+L")
CRESCENT_COMMAND("folder.collapse_all", kCollapseAllFoldersCommand, "sidebar", kBrowser, "Collapse All Folders", "", "", "")
CRESCENT_COMMAND("folder.expand_all", kExpandAllFoldersCommand, "sidebar", kBrowser, "Expand All Folders", "", "", "")

// ---- Windows ----
CRESCENT_COMMAND("window.new", IDC_NEW_WINDOW, "windows", kBrowser, "New Window", "Mod+N", "Mod+N", "Mod+N")
CRESCENT_COMMAND("window.new_private", IDC_NEW_INCOGNITO_WINDOW, "windows", kBrowser, "New Private Window", "Mod+Shift+N", "Mod+Shift+N", "Mod+Shift+N")
CRESCENT_COMMAND("window.new_blank", kBlankWindowCommand, "windows", kBrowser, "Blank Window", "Mod+Ctrl+N", "", "Alt+Shift+E")
CRESCENT_COMMAND("window.new_little", kNewLittleCrescentWindowCommand, "windows", kBrowser, "New Little Crescent Window", "Mod+Alt+N", "", "Alt+Shift+L")
CRESCENT_COMMAND("window.close", IDC_CLOSE_WINDOW, "windows", kBrowser, "Close Window", "Mod+Shift+W", "Mod+Shift+W Alt+F4", "Mod+Shift+W Alt+F4")
CRESCENT_COMMAND("window.minimize", IDC_MINIMIZE_WINDOW, "windows", kWebsite, "Minimize Window", "Mod+M", "", "")
CRESCENT_COMMAND("window.toggle_fullscreen", IDC_FULLSCREEN, "windows", kWebsite, "Full Screen", "Fn+F Mod+Ctrl+F", "F11", "F11")
CRESCENT_COMMAND("window.toggle_fullscreen_toolbar", IDC_TOGGLE_FULLSCREEN_TOOLBAR, "windows", kWebsite, "Show / Hide Toolbar in Full Screen", "Mod+Shift+F", "", "")

// ---- Navigation ----
CRESCENT_COMMAND("page.back", IDC_BACK, "navigation", kWebsite, "Go Back", "Mod+BracketLeft Mod+Left", "Alt+Left", "Alt+Left")
CRESCENT_COMMAND("page.forward", IDC_FORWARD, "navigation", kWebsite, "Go Forward", "Mod+BracketRight Mod+Right", "Alt+Right", "Alt+Right")
CRESCENT_COMMAND("page.reload", IDC_RELOAD, "navigation", kWebsite, "Reload Page", "Mod+R", "Mod+R F5", "Mod+R F5")
CRESCENT_COMMAND("page.reload_bypassing_cache", IDC_RELOAD_BYPASSING_CACHE, "navigation", kWebsite, "Force Reload Page", "Mod+Shift+R", "Mod+Shift+R Mod+F5 Shift+F5", "Mod+Shift+R Mod+F5 Shift+F5")
CRESCENT_COMMAND("page.stop", IDC_STOP, "navigation", kWebsite, "Stop Loading", "Mod+Period", "", "")
CRESCENT_COMMAND("page.go_home", IDC_HOME, "navigation", kWebsite, "Open Home Page", "Mod+Shift+H", "Alt+Home", "Alt+Home")
CRESCENT_COMMAND("address_bar.focus", IDC_FOCUS_LOCATION, "navigation", kWebsite, "Focus Address Bar", "", "Alt+D", "Alt+D")
CRESCENT_COMMAND("address_bar.search", IDC_FOCUS_SEARCH, "navigation", kWebsite, "Search the Web", "Mod+Alt+F", "Mod+E Mod+K", "Mod+E Mod+K")
CRESCENT_COMMAND("file.open", IDC_OPEN_FILE, "navigation", kWebsite, "Open File", "Mod+O", "Mod+O", "Mod+O")

// ---- Page ----
CRESCENT_COMMAND("page.find", IDC_FIND, "page", kBoth, "Find in Page", "Mod+F", "Mod+F", "Mod+F")
CRESCENT_COMMAND("page.find_next", IDC_FIND_NEXT, "page", kWebsite, "Find Next", "Mod+G", "Mod+G F3", "Mod+G F3")
CRESCENT_COMMAND("page.find_previous", IDC_FIND_PREVIOUS, "page", kWebsite, "Find Previous", "Mod+Shift+G", "Mod+Shift+G Shift+F3", "Mod+Shift+G Shift+F3")
CRESCENT_COMMAND("page.print", IDC_PRINT, "page", kBoth, "Print", "Mod+P", "Mod+P", "Mod+P")
CRESCENT_COMMAND("page.print_system_dialog", IDC_BASIC_PRINT, "page", kWebsite, "Print with System Dialog", "Mod+Alt+P", "Mod+Shift+P", "Mod+Shift+P")
CRESCENT_COMMAND("page.save_as", IDC_SAVE_PAGE, "page", kWebsite, "Save Page As", "Mod+Shift+S", "Mod+Shift+S", "Mod+Shift+S")
CRESCENT_COMMAND("zoom.in", IDC_ZOOM_PLUS, "page", kWebsite, "Zoom In", "Mod+Shift+Equal Mod+Equal", "Mod+Equal Mod+Shift+Equal", "Mod+Equal Mod+Shift+Equal")
CRESCENT_COMMAND("zoom.out", IDC_ZOOM_MINUS, "page", kWebsite, "Zoom Out", "Mod+Minus", "Mod+Minus Mod+Shift+Minus", "Mod+Minus Mod+Shift+Minus")
CRESCENT_COMMAND("zoom.reset", IDC_ZOOM_NORMAL, "page", kWebsite, "Actual Size", "Mod+0", "Mod+0", "Mod+0")
CRESCENT_COMMAND("reading_mode.show", IDC_SHOW_READING_MODE_KEYBOARD, "page", kWebsite, "Open Reading Mode", "Mod+Alt+R", "Alt+Shift+R", "Alt+Shift+R")
CRESCENT_COMMAND("caret_browsing.toggle", IDC_CARET_BROWSING_TOGGLE, "page", kWebsite, "Turn Caret Browsing On or Off", "F7", "F7", "F7")
CRESCENT_COMMAND("site.toggle_blocking", kToggleSiteBlockingCommand, "page", kBrowser, "Toggle Blocking on This Site", "", "", "")
CRESCENT_COMMAND("superboost.toggle_site", kToggleSuperBoostCommand, "page", kBrowser, "Toggle SuperBoost on This Site", "", "", "")
CRESCENT_COMMAND("superboost.zap", kZapSuperBoostCommand, "page", kBrowser, "Zap an Element", "", "", "")

// ---- Links ----
CRESCENT_COMMAND("url.copy_clean", kCopyCleanURLCommand, "links", kBrowser, "Copy Clean URL", "Mod+Shift+C", "Mod+Shift+C", "Mod+Shift+C")
CRESCENT_COMMAND("url.copy_markdown", kCopyMarkdownLinkCommand, "links", kBrowser, "Copy URL as Markdown", "Mod+Alt+Shift+C", "Mod+Alt+Shift+C", "Mod+Shift+X")
CRESCENT_COMMAND("url.copy_quote", kCopyQuoteCommand, "links", kBrowser, "Copy URL as Quote", "Mod+Ctrl+Shift+C", "Mod+Shift+Q", "Mod+Shift+Q")
CRESCENT_COMMAND("url.email", IDC_EMAIL_PAGE_LOCATION, "links", kWebsite, "Email Page Address", "Mod+Shift+I", "", "")

// ---- Capture ----
CRESCENT_COMMAND("capture.select_area", IDC_SHARING_HUB_SCREENSHOT, "capture", kBrowser, "Capture Area", "Mod+Shift+2", "", "Mod+Shift+2")
CRESCENT_COMMAND("capture.copy_full_page", kCopyFullPageCaptureCommand, "capture", kBrowser, "Copy Full-Page Capture", "", "", "")
CRESCENT_COMMAND("capture.save_portrait", kCapturePortraitCommand, "capture", kBrowser, "Capture in Portrait Mode", "", "", "")
CRESCENT_COMMAND("snapshot.take", kTakeSnapshotCommand, "capture", kBrowser, "Take Snapshot", "Mod+Shift+D", "", "Alt+Shift+S")
CRESCENT_COMMAND("snapshot.open_live_page", kOpenLivePageCommand, "capture", kBrowser, "Open Live Page", "", "", "")

// ---- Library: archive, downloads, history and bookmarks ----
CRESCENT_COMMAND("archive.show", kViewArchiveCommand, "library", kBrowser, "View Archive", "", "", "")
CRESCENT_COMMAND("snoozed.show", kViewAllSnoozedCommand, "library", kBrowser, "View All Snoozed", "", "", "")
CRESCENT_COMMAND("downloads.open", IDC_SHOW_DOWNLOADS, "library", kWebsite, "Downloads", "Mod+Shift+J Mod+Alt+L", "Mod+J", "Mod+J")
CRESCENT_COMMAND("history.open", IDC_SHOW_HISTORY, "library", kWebsite, "History", "Mod+Y", "Mod+H", "Mod+H")
CRESCENT_COMMAND("bookmarks.open_manager", IDC_SHOW_BOOKMARK_MANAGER, "library", kWebsite, "Bookmarks", "Mod+Alt+B", "Mod+Shift+O", "Mod+Shift+O")
CRESCENT_COMMAND("bookmarks_bar.toggle", IDC_SHOW_BOOKMARK_BAR, "library", kWebsite, "Show / Hide Bookmarks Bar", "Mod+Shift+B", "Mod+Shift+B", "Mod+Shift+B")
CRESCENT_COMMAND("bookmarks.add_tab", IDC_BOOKMARK_THIS_TAB, "library", kWebsite, "Bookmark This Tab", "", "", "")
CRESCENT_COMMAND("bookmarks.add_all_tabs", IDC_BOOKMARK_ALL_TABS, "library", kWebsite, "Bookmark All Tabs", "", "Mod+Shift+D", "Mod+Shift+D")

// ---- Developer ----
CRESCENT_COMMAND("devtools.open", IDC_DEV_TOOLS, "developer", kWebsite, "Developer Tools", "Mod+Alt+I", "Mod+Shift+I", "Mod+Shift+I")
CRESCENT_COMMAND("devtools.toggle", IDC_DEV_TOOLS_TOGGLE, "developer", kWebsite, "Show / Hide Developer Tools", "F12", "F12", "F12")
CRESCENT_COMMAND("devtools.open_console", IDC_DEV_TOOLS_CONSOLE, "developer", kWebsite, "Developer Console", "Mod+Alt+J", "Mod+Shift+J", "Mod+Shift+J")
CRESCENT_COMMAND("devtools.inspect", IDC_DEV_TOOLS_INSPECT, "developer", kWebsite, "Inspect Element", "Mod+Alt+C", "Mod+Alt+C", "Mod+Shift+4")
CRESCENT_COMMAND("page.view_source", IDC_VIEW_SOURCE, "developer", kWebsite, "View Page Source", "Mod+Alt+U", "Mod+U", "Mod+U")

// ---- Keyboard focus ----
CRESCENT_COMMAND("window.focus_next_region", IDC_FOCUS_NEXT_PANE, "focus", kWebsite, "Focus Next Part of the Window", "", "F6", "F6")
CRESCENT_COMMAND("window.focus_previous_region", IDC_FOCUS_PREVIOUS_PANE, "focus", kWebsite, "Focus Previous Part of the Window", "", "Shift+F6", "Shift+F6")
CRESCENT_COMMAND("page.focus", IDC_FOCUS_WEB_CONTENTS_PANE, "focus", kWebsite, "Focus the Page", "", "Mod+F6", "Mod+F6")
CRESCENT_COMMAND("toolbar.focus", IDC_FOCUS_TOOLBAR, "focus", kWebsite, "Focus the Toolbar", "", "Alt+Shift+T", "Alt+Shift+T")
CRESCENT_COMMAND("bookmarks_bar.focus", IDC_FOCUS_BOOKMARKS, "focus", kWebsite, "Focus the Bookmarks Bar", "", "Alt+Shift+B", "Alt+Shift+B")
CRESCENT_COMMAND("menu_bar.focus", IDC_FOCUS_MENU_BAR, "focus", kWebsite, "Focus the Menu", "", "F10", "F10")
CRESCENT_COMMAND("popup.focus", IDC_FOCUS_INACTIVE_POPUP_FOR_ACCESSIBILITY, "focus", kWebsite, "Focus the Open Pop-up", "Mod+Alt+Shift+A", "Alt+Shift+A", "Alt+Shift+A")

// ---- App ----
CRESCENT_COMMAND("app.show_menu", IDC_SHOW_APP_MENU, "app", kWebsite, "Open the App Menu", "", "Alt+E Alt+F", "Alt+E Alt+F")
CRESCENT_COMMAND("app.quit", IDC_EXIT, "app", kBrowser, "Quit Crescent", "Mod+Q", "", "")
CRESCENT_COMMAND("browsing_data.clear", IDC_CLEAR_BROWSING_DATA, "app", kWebsite, "Clear Browsing Data", "Mod+Shift+Backspace", "Mod+Shift+Delete", "Mod+Shift+Delete")
CRESCENT_COMMAND("settings.open", IDC_OPTIONS, "app", kWebsite, "Settings", "Mod+Comma", "", "Mod+Comma")
CRESCENT_COMMAND("extensions.open", IDC_MANAGE_EXTENSIONS, "app", kWebsite, "Extensions", "Mod+E", "", "")
CRESCENT_COMMAND("profile.show_menu", IDC_SHOW_AVATAR_MENU, "app", kWebsite, "Open the Profile Menu", "Mod+Shift+M", "Mod+Shift+M", "Mod+Shift+M")
CRESCENT_COMMAND("help.open", IDC_HELP_PAGE_VIA_KEYBOARD, "app", kWebsite, "Help", "Mod+Shift+Slash", "F1", "F1")
CRESCENT_COMMAND("task_manager.open", IDC_TASK_MANAGER_SHORTCUT, "app", kWebsite, "Task Manager", "", "Shift+Escape", "Shift+Escape")
CRESCENT_ACTION("welcome.open", welcome, "app", kBrowser, "Welcome to Crescent Browser", "", "", "")
CRESCENT_ACTION("guide.open", getting_started, "app", kBrowser, "Getting Started", "", "", "")
CRESCENT_ACTION("mode.off", mode_off, "app", kBrowser, "Turn Mode Off", "", "", "")
CRESCENT_ACTION("mode.show", mode_show, "app", kBrowser, "Show Modes", "", "", "")

// ---- macOS fallback keys ----
// A key that is `holder`'s, and that runs `id` while the holder's menu item is greyed out: a greyed item takes no key, so macOS asks the hidden shortcuts next.
// Shift+Cmd+C copies the clean URL, and on a page without one to copy (a data: page, for example) it inspects, as in Chromium. This is not a default key of
// `id`: menus, Settings, keybindings.toml and the reference file do not list it.
#ifdef CRESCENT_MAC_FALLBACK_KEY
CRESCENT_MAC_FALLBACK_KEY("devtools.inspect", "Mod+Shift+C", "url.copy_clean")
#endif
