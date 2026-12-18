// Copyright 2026 Crescent Authors. MIT License.
// Arc's Space theme editor and "Create a Space" panel (compiled with the
// browser view).
#pragma once
#include <memory>
#include <set>
#include <string>
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/native_ui_types.h"

#include "base/files/file_path.h"
#include "base/functional/callback.h"

class BrowserWindowInterface;
class Profile;
namespace gfx { class Rect; }
namespace views { class View; class Widget; }

namespace crescent {

// The same controls, editing the Profile defaults before a Space or browser window exists: Welcome's "Sidebar appearance" popover. A bubble over the LEFT half
// of the window `parent` (vertically centred on it, inside the screen), never over its right half, which shows the look being edited. One header row holds the
// title, the light / dark / system switch, Shuffle, Undo and Done; the rest scrolls under it (crescent/theme_popover_policy.h), with a chevron and a fade over its bottom edge
// while there is more below (crescent/scroll_hint_policy.h). Not modal: Done, Escape or a click
// elsewhere closes it, saving the look, and `on_closed` runs then (at once if there is no window to open it over, or the Profile's theme cannot be written).
void ShowProfileThemeEditor(Profile* profile, gfx::NativeWindow parent, base::OnceClosure on_closed);

// The colours of the Profile's theme, in a bubble pointing at `anchor` (screen coordinates) of the Settings window: the editor's colour field, one to three
// colours, Shuffle, Undo, glow and grain, an exact colour and Save as Theme…. Changes apply to the Profile as they are made; Escape closes it. On Prism, whose
// rules take no colours, a colour moves the Profile to Afterglow; with `custom_card` it moves there as the bubble opens, which Undo takes back.
// `closed` runs once the bubble closes, with true where the Save as Theme dialog took its place; then `saved` runs if the Profile took the theme saved, and
// `save_dialog_closed` once the dialog goes.
void ShowProfileColourPopover(Profile* profile, views::Widget* settings_window, const gfx::Rect& anchor, bool custom_card,
                              base::OnceCallback<void(bool)> closed, base::RepeatingClosure saved,
                              base::OnceClosure save_dialog_closed);
// The editor's grain dial (`grain`) or glow wave for the Profile's theme, drawn in `ink` on a card of `surface`. `dragging` runs with true when a press starts
// and false once it ends and is written.
std::unique_ptr<views::View> CreateProfileThemeLevel(Profile* profile, bool grain, SkColor ink, SkColor surface,
                                                     SkColor accent, base::RepeatingCallback<void(bool)> dragging);

// The theme editor for a Space of the window's Profile, as a bubble beside
// `anchor` (the sidebar when null). Every change previews live on the Space:
//  - light/dark/automatic toggles;
//  - a colour field whose handles pick the Space's one or two colours (−/+);
//  - Crescent's preset themes as swatches (paged);
//  - an intensity wave slider (glow) and a grain dial;
//  - a texture panel (Theme, Smooth, Facets, Dots, Ripples, and None where the theme's file names one) with live tiles;
//  - Undo (⌘Z, 40 steps; a drag is one step), Shuffle (a new look in one
//    step) and Use Profile theme (crescent/look_history.h).
// `show_space` false (a Space's card on the Library's Spaces page): the window is not moved to the Space first, and the editor stays at `anchor` even when that is in
// another window than `window` (a Space of another Profile, edited from the window that shows the Library); the preview shows on the card (SpaceThemeTokens) and,
// when the window shows the Space, in the window.
void ShowSpaceThemeEditor(BrowserWindowInterface* window, const std::string& space_id,
                          views::View* anchor, base::OnceClosure on_closed = {}, bool show_space = true);

// Whether a Space of `profile` keeps its own look (rather than following the
// Profile's theme), and returning it to the Profile's theme (the Space menu's
// Use Profile Theme).
bool SpaceKeepsOwnLook(Profile* profile, const std::string& space_id);
void UseProfileThemeForSpace(BrowserWindowInterface* window, const std::string& space_id);

// Arc's "Create a Space" panel over the sidebar: icon and name, Profile,
// Choose a Theme, Create Space / Cancel. The new Space exists (and is shown)
// while the panel is open so its theme previews live; Cancel removes it.
// Returns false when the sidebar is not available (the caller falls back to
// the plain dialog).
// `on_created` runs, with the new Space's id, when Create Space is pressed
// (not when it is cancelled).
bool ShowCreateSpacePanel(BrowserWindowInterface* window,
                          base::OnceCallback<void(const std::string&)> on_created = base::OnceCallback<void(const std::string&)>());

// Whether the window shows a Create a Space panel.
bool IsCreateSpacePanelOpen(BrowserWindowInterface* window);

// Leaves the window's open Create a Space panel without creating: the unfinished Space is removed. `back`: return to the
// Space the panel was opened from (Cancel); otherwise the window stays where it is (another Space was chosen).
void DismissCreateSpacePanel(BrowserWindowInterface* window, bool back);
// The window's shown Space may have changed (an icon, a key, the Library): an open panel for another Space leaves, once
// the change is over. Called from the footer's refresh (RefreshSpaceSwitcher).
void CreateSpacePanelFollowsActiveSpace(BrowserWindowInterface* window);

// Spaces left unfinished by a Create a Space panel that is gone (crescent/space_create_policy.h OrphanDraftSpaces): a draft of a Profile that no panel of
// any of its windows holds can never be finished, so it is removed, and a window showing it moves to the first real Space. The Spaces the Profile's open
// panels are making.
std::set<std::string> OpenCreatePanelSpaces(Profile* profile);
// The sweep now, for a Profile (null: none).
void SweepOrphanDrafts(Profile* profile);
// The sweep once the current event is over, once however often it is asked for (a panel going, a switch of Space, a Profile handed over, a Profile loaded).
void SweepOrphanDraftsSoon(const base::FilePath& profile);
// Sweeps every loaded Profile now, and each Profile as it loads (the drafts of a session that ended with its panel open: a crash, a quit).
void StartOrphanDraftSweeper();
// A window opened: its Profile is swept.
void RemoveDraftSpaces(BrowserWindowInterface* window);

}  // namespace crescent
