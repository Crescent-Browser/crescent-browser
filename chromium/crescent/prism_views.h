// Copyright 2026 Crescent Authors. MIT License.
// Theme views and hooks compiled with the browser view (declarations only).
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "crescent/preview_look_policy.h"
#include "ui/gfx/geometry/point.h"
class BrowserView;
class BrowserWindowInterface;
class Profile;
class SkBitmap;
namespace gfx { class Canvas; class ImageSkia; class Point; class RectF; struct VectorIcon; }
namespace views { class View; }
namespace crescent {
struct ThemeSettings;
struct ThemeTokens;
enum class AppearanceMode;
// A miniature window in the theme (sidebar, content card) for Settings, `width` by `height` drawn at `scale` pixels a point.
gfx::ImageSkia BuildThemePreview(const ThemeSettings& settings, bool system_dark, int width,
                                 int height, float scale = 1.f);
// The larger drawing that `crescent theme look` writes: a made-up window in these colours, kThemeLookWidth by kThemeLookHeight (theme_checks.h) at one pixel a
// point. Every word in it is fixed: no tab, Space, name or setting of anybody's is in it. Needs no window and changes nothing; the UI thread, as
// every text drawn with gfx::FontList.
SkBitmap BuildThemeLook(const ThemeTokens& tokens);
inline constexpr int kSidebarFacetWashViewId = 2188;
inline constexpr int kCreateSpacePanelViewId = 2184;  // space_theme_editor.cc
// A paint-only, event-transparent, layout-ignored backdrop for the vertical
// tab strip, drawn from the Profile's theme: Prism facets, Afterglow's Space
// gradient with grain and horizon glow, or the flat/tinted fills of Lumen,
// Eclipse and Meridian. It tracks its parent's bounds and the theme prefs.
std::unique_ptr<views::View> CreateSidebarFacetWash(BrowserWindowInterface* browser);
// The backdrop itself (fill, a Space's texture, grain), for panels drawn
// over the sidebar (Create a Space).
void PaintSidebarBackdrop(gfx::Canvas* canvas, const gfx::RectF& bounds, const ThemeTokens& tokens,
                          AppearanceMode prism_mode, float facet_cell = 38);
// Paints the sidebar's backdrop as the wash shows it under `view` (a view in the sidebar), into `view`'s canvas: for what is
// drawn over rows that scroll under it (the Favorites and the Space title kept on top, crescent/sidebar_sticky_header.h).
void PaintSidebarWashUnder(const views::View* view, gfx::Canvas* canvas);
// Where that backdrop's origin is in `view`: a copy painted with it at one place is wrong once it is at another. None with no
// backdrop above `view`.
std::optional<gfx::Point> SidebarWashOriginIn(const views::View* view);
// Run whenever any window's backdrop repaints (a look, its fade or a swipe's blend), for those copies.
base::CallbackListSubscription OnSidebarWashRepainted(base::RepeatingClosure repainted);
// Has those copies painted again though the backdrop did not change: one was painted while its place was moved (a swipe).
void RepaintSidebarWashCopies();
// Repaints the window's sidebar backdrop (a Space look changed).
void RepaintSidebarBackdrop(BrowserWindowInterface* browser);
// While a swipe drags toward another Space, the window's sidebar backdrop is
// `fraction` (0 to 1) of the way to that Space's look `toward`; null ends it.
// When the window has taken that look by then, its switch fade carries on
// from where the swipe left it; otherwise the preview fades out.
void BlendSidebarBackdrop(BrowserWindowInterface* browser, const ThemeTokens* toward, double fraction);
// The sidebar's header beside the traffic lights: the button that hides it.
// Navigation and the address are in the page bars (crescent/page_bar.h).
std::unique_ptr<views::View> CreateSidebarNavigationControls(BrowserWindowInterface* browser);
// The sidebar toggle's icon: a panel drawn on the side the sidebar is on.
const gfx::VectorIcon& SidebarToggleIcon(bool on_right);
// True when `point` (in `container` coordinates) lands on empty window
// chrome: the view under it and each ancestor up to `container` is a plain
// layout container, not a button, field, tab or web page. Such points drag
// the window, as Arc's header and page margins do.
bool IsWindowDragPoint(views::View* container, const gfx::Point& point);
// True when `point` (in `container` coordinates, the infobar container) lands
// on an infobar's background, text or icon, not on its buttons, links or
// close button. Infobars sit at the top of the page, where a title bar would.
bool IsInfoBarDragPoint(views::View* container, const gfx::Point& point);
// Gives ThemeService the Profile's scheme and theme seed (theme_apply.cc).
// `shown`, when given, is the window now showing (activated or switched
// Space): Afterglow takes its Space's colours.
void ApplyCrescentTheme(Profile* profile, BrowserWindowInterface* shown = nullptr);
// Shows `look` on a Space of `window`'s Profile without saving it (theme editor), held for `owner` (NewPreviewOwner,
// one per editor). A step applies the look through the same path a save uses, in all windows of the Profile at once,
// light or dark included; only writing it to the Space waits for Save (crescent/preview_look_policy.h).
void PreviewSpaceLook(BrowserWindowInterface* window, const std::string& space_id, const ThemeSettings& look, PreviewOwner owner);
// Ends `owner`'s preview of a Space (any owner's with kAnyPreviewOwner) and, with `apply`, applies the saved look again.
// Does nothing when another editor has previewed the Space since. It names the Profile by path, not by window, so it
// works after the window is gone; the Profile's previews also end with its last window.
void EndSpaceLookPreview(const base::FilePath& profile_path, const std::string& space_id, PreviewOwner owner, bool apply = true);
PreviewOwner NewPreviewOwner();
// The resolved tokens for the Profile's current theme and light/dark state.
ThemeTokens CurrentThemeTokens(Profile* profile);
// The tokens `space_id` of `profile` paints with, shown or not.
ThemeTokens SpaceThemeTokens(Profile* profile, const std::string& space_id);
// Runs `callback` (Profile folder, Space id) whenever a look that Profile can show may have changed: a Space's look previewed, saved or put back, a theme
// chosen or edited, the tokens the windows paint with changing. The Space is empty when any Space of the Profile may be affected. It also says so for a Space
// that is not in front, which the windows' own tokens do not. Pages of Crescent's own that draw with the theme variables (theme_vars_handler.h) use it. UI thread;
// the subscription ends the calls.
base::CallbackListSubscription SubscribeShownLookChanged(base::RepeatingCallback<void(const base::FilePath&, const std::string&)> callback);
// Tells the pages that draw with the theme variables that a Profile's tabs may have changed Space (SetTabSpace ends in NotifyPinChanged, window_pins.cc, which calls
// this): Move to Space, Delete with Move and a drag to another Space move no window to another Space, so none of the windows' own changes says it. Each page sends its
// look again only if it is not the one it has.
void NotifyTabSpacesMayHaveChanged(const base::FilePath& profile_path);
// The theme as painted, adjusted for Reduce Transparency and Increase Contrast.
ThemeTokens ResolveThemeForDisplay(const ThemeSettings& settings, bool system_dark);
// Layout hooks for the browser view (windows with page bars; `browser_view` is
// the BrowserView, which layout code only sees as a View).
// Whether the theme frames the page: Chromium's own content corners and corner
// pieces stay off even when the Profile's page frame leaves no margin (edge to
// edge, crescent/page_frame.h).
bool ThemeFramesContent(const views::View* browser_view);
int ThemeContentInset(const views::View* browser_view);
int ThemeContentRadius(const views::View* browser_view);
}  // namespace crescent
