// Copyright 2026 Crescent Authors. MIT License.
// Where the browser's events reach hooks (issue #279, PR 6; crescent/hook_events.h decides what fires). UI thread. Compiled into
// //chrome/browser/ui/views/frame:browser_view.
//
// space-switched, theme-changed and profile-switched all say what the front normal window shows: of the normal windows that are neither private nor guest, the
// visible one used last. Nothing fires for what a start does by itself: what is seen while a session is restored and in the first seconds after the first window
// is only remembered, and what the front window shows when those seconds end is where it starts from.
#pragma once

#include <string>

class BrowserWindowInterface;
class Profile;

namespace crescent {

struct ThemedLook;

// From EnsureSettingsServices, for each normal window: the first call starts watching which window is in front, and each Profile's downloads from its first.
void EnsureHooksBrowser(BrowserWindowInterface* browser);
// From ApplyCrescentTheme, which every change of a window's Space or theme goes through: the front window is looked at again.
void NoteFrontChangedForHooks();
// The theme and colour mode `profile` shows for `space_id`, as saved (an unsaved look in the theme editor does not count); false when what shows is not
// Crescent's theme. Defined with the theme (crescent/theme_apply.cc).
bool ThemeShownForHooks(Profile* profile, const std::string& space_id, std::string* theme, std::string* colour_mode);
// The look the theme templates follow (crescent/themed_service.h): the saved look of `profile` as `space_id` shows it (empty: the Profile's own), as the window would draw it
// but never an unsaved preview. False when the Profile has no theme settings or an extension or enterprise theme is in use. Defined with the theme (crescent/theme_apply.cc).
bool SavedLookForThemes(Profile* profile, const std::string& space_id, ThemedLook* look);
// The theme templates' service is started with the first window and told of the first look at once (crescent/themed_service.h).

}  // namespace crescent
