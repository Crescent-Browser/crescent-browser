# Crest scan: Spaces, identity and look

Scope: Crest (MPL-2.0, read-only at `crescent-browser/Crest`, HEAD 9149409) compared with Crescent (`new-arc`, HEAD cf906eb).
Areas covered: Spaces and isolation, Sub-Spaces, how Spaces map to engine profiles, Space switching, Crest Studio, Appearance, onboarding, Getting Started, Start Page, import and export, settings architecture and sync.

Crest's code is MPL-2.0. Every porting sketch below describes a clean reimplementation for Chromium C++/views or WebUI. None of it copies code. One Crest Chromium file, `crest_browser_window.h`, says it is "Adapted from Mori (MIT)". That has no effect here, because Crescent uses Chromium's own BrowserView.

Paths are shortened as follows:
- `CS/` is `Crest/CrestShared/`
- `CM/` is `Crest/CrestMac/`
- `CC/` is `Crest/CrestCore/src/CrestCore/`
- `CE/` is `Crest/CrestEngines/Chromium/Overlay/chrome/`
- `CR/` is `new-arc/chromium/crescent/`

Crescent status codes: **have**, **partial**, **missing**.

---

## 0. The architectural difference that shapes every port

| | Crest | Crescent |
|---|---|---|
| Unit of isolation | **Every Space** has its own engine profile (`SpaceState.OwnProfileId`, never changes). Chromium profile `Crest-<profile id>`; WebKit gets its own data store. (`CC/Contracts/Session/SpaceState.cs`, `CE/browser/ui/crest/crest_engine_profiles.h`) | **Chromium Profile** is the unit. Spaces are tab sets inside a Profile (`CR/workspace_registry.h`, pref registry `{version, spaces[{id,name,icon,color,look}]}`) |
| Sharing sign-ins | Opt-in Sub-Space groups: `SpaceMembership{PrimaryId, SharedProfileId, ModifiedAt}`. A Space that joins a group browses with the primary's profile, and its own profile is kept, unused. | Spaces in the same Profile always share sign-ins. Isolation means moving the Space with **Set Profile** (`CR/space_menu.cc`) |
| Window / engine | Its own SwiftUI window. Chromium's `Browser`/`TabStripModel` runs behind a stub `BrowserWindow` (`CE/browser/ui/crest/crest_browser_window.h`), so one NSWindow can show WebContents from **any** profile. | One BrowserView per Profile. A switch to another Profile's Space is a **window handoff**: the window is hidden and another shown (`CR/profile_handoff.cc` `HandOffToProfile`) |
| Private | OTR profile derived from a root engine profile that no Space owns | Chromium Incognito |
| Deletion | `EngineProfiles::BeginDeletion/Delete` wipes the profile, marks its directory for deletion at next launch, and holds keep-alive leases while pages are released. Sync tombstones stop a deleted Space from coming back. | Removing a Profile uses Chromium's flow. Removing a Space removes tabs and folders only. |

Consequence: Crest's *cross-Space* motion and in-window cross-account features ("Open Link in <Space>" as a Quick Window) work because it does not use Chromium's windows. Crescent can match these smoothly **inside one Profile**. Across Profiles it has to fake the motion with snapshots or overlay windows (see 2.1).

Crescent's model already matches Arc: an Arc Profile becomes a Crescent Profile, and its Spaces become in-Profile Spaces. Crest needs Sub-Spaces to get the same result (its Arc import makes "each Arc profile's Spaces one group"). **Do not change Crescent's model.** Port Crest's UX for *showing* groups and moving Spaces between them.

---

## 1. Spaces, isolation, Sub-Spaces

### 1.1 Group-aware Space model and labels for shared settings
- **What Crest does:** a group is shown as a group everywhere.
  - The Space picker draws an outline around each group.
  - Settings indents Sub-Spaces under their primary.
  - A group's page shows the crests of all its Spaces, with a "+".
  - Each shared settings page ends with "Shared by Work's Sub-Spaces."
  - **New Sub-Space** copies the look and settings and starts with one Start Page tab.
  - **Make Sub-Space of…** asks for confirmation first and says what will change.
  - **Separate from "Primary"…** gives the Space back its own dormant data. History recorded while it was in the group stays with the group.
- **How it is built:**
  - `CC/Domain/Spaces/SpaceGroup.cs` defines a group as a primary plus Sub-Spaces in order, with `LastUsed` = the member whose tab was shown most recently.
  - `SpaceMembership.Joining/Leading/Leaving` handle membership. `Leaving` keeps a timestamp so an older synced copy cannot rejoin the group.
  - Intents: `CC/Application/Session/Intents/Spaces/{AddSubSpace,JoinSpace,SeparateSpace,SetSeparatePinnedTabs,BeginDeletingSpace,FinishDeletingSpace,ReorderSpaces}.cs`.
  - UI: `CS/Features/Settings/BrowserSpaceGroups/{BrowserSpaceGroupCrestRow,BrowserSpaceGroupConfirmations}.swift` and `CS/Features/Spaces/Components/CrestSpaceSelector/Components/CrestSpaceIconPicker/Support/SpacePickerGroupOutline.swift`.
- **Crescent:** **partial**.
  - Profiles group Spaces implicitly.
  - Set Profile moves a Space with its folders, pins and Today tabs to another Profile or a new one (`CR/space_menu.cc`).
  - The footer icon row (`CR/space_icon_views.cc`) lists the Spaces of every Profile and shows no group boundary.
  - Settings shows no "shared by" wording.
- **Is Crest better?** Yes, on legibility. Users see which Spaces share cookies before they sign in. Crest's "own profile kept dormant" design is elegant, but it costs a full Chromium Profile per Space, and Crescent should not adopt that.
- **Porting sketch:**
  1. In `SpaceIconsView`, group the buttons by Profile path. Paint a rounded outline (a `views::Background` subclass, or a paint step) behind each run of more than one Space, using a tone between the Profile's colour and the ink colour.
  2. On hover, show the Profile name in the tooltip (the code already shows both names).
  3. Rename **Set Profile** to read "Share sign-ins with ▸ <Profile>" / "Give its own sign-ins (new Profile)". Keep Arc's wording as a subtitle.
  4. Add a confirmation that lists what changes: cookies, history, passwords and extensions follow the Profile; tabs and look stay.
- **Effort / value:** S–M / med.

### 1.2 Group-wide settings with last-writer-wins and a safety tie-break
- **What Crest does:** some settings are group-wide: lock, Crest Passwords, content blocking with data retention, and Separate Pinned Tabs. An edit in any member changes every copy.
- **How it is built:** `CC/Domain/Spaces/GroupSetting.cs`. Each `GroupSetting` holds:
  - `chosenAt` (a per-setting timestamp field in `SpaceSettings`, for example `AccessPolicyModifiedAt`)
  - `copy(from, to)`
  - an optional `guards` predicate. On equal timestamps the guarded side wins (a lock wins), otherwise the primary wins.
  - `SpaceSettings.Chosen(replaced, now)` bumps the new time to `replaced + 1 s` when this device's clock is behind, so the newer choice always wins a merge.
- **Crescent:** **have** by construction, because Profile prefs are shared. **Missing:** per-Space overrides (1.3) and the timestamp discipline, which only matters for sync.
- **Is Crest better?** It is the right pattern when sync arrives: per-field timestamps plus an explicit tie-break rule.
- **Porting sketch:** when Crescent adds per-Space overrides or sync, store `{value, chosen_at}` pairs in the workspace registry and reuse the "safe side wins ties" rule for lock and blocking.
- **Effort / value:** S / low now, high with sync.

### 1.3 Per-Space settings pages and overrides
- **What Crest does:** every Space has a page in Settings with these tabs:
  - **Appearance:** Crest Studio.
  - **Browsing:** "Search with" (Default (Google) until changed), Search suggestions, Archive current tabs after 12 h / 24 h / 7 d / 30 d / never, Archive Now, download folder and "ask where to save", Delete Space.
  - **Privacy:** Require Touch ID, retention for History / Archive / Download Records, content blocking, site permissions.
  - **Passwords** and **Extensions**.
  Selecting a Space in the Settings sidebar switches the window to that Space, and Settings follows. Settings opens as a browser tab and keeps its place.
- **How it is built:**
  - `CM/Features/Settings/Models/BrowserSpaceSettingsTab.swift`: `appearance|browsing|privacy|passwords|extensions`. Each tab has search words and the global destination it stands in for, so a request for "Passwords" opens the current Space's Passwords tab.
  - `CS/Features/Settings/BrowserSpaceSettingsSections/Components/BrowserSpaceBrowsingSection.swift`
  - `CS/Features/Settings/Models/BrowserSettingsDestination.swift`
- **Crescent:** **missing** at Space level.
  - `CR/settings_view.cc` has Arc's tabs (Account, General, Profiles, Links, Shortcuts, Appearance, Advanced).
  - Search engine, archive hours (`kAutoArchiveHours`) and downloads are per Profile.
  - Many rows link out to `chrome://settings` pages.
- **Is Crest better?** Yes for heavy Space users: one Space can search with a work engine and save downloads to a client folder. Defaulting to the Profile value, with an explicit "Default (X)" entry, keeps it simple.
- **Porting sketch:**
  1. Add optional `search_engine_guid`, `download_dir` and `archive_hours` fields to each Space record in `crescent.workspace_registry`. When a field is absent, the Profile pref applies.
  2. Resolve the override at use time:
     - Omnibox and command bar: use the Space's TemplateURL when it is set.
     - Downloads: use a `DownloadTargetDeterminer` delegate hook keyed on the tab's Space.
     - Auto-archive: per-Space hours in the archive policy (`CR/archive_policy.h`).
  3. In `settings_view.cc`, add a left-rail section listing the window Profile's Spaces with their icon. Each Space opens a page with Look / Browsing tabs. The Look tab reuses `space_theme_editor.cc` inline rather than as a bubble.
- **Effort / value:** M / med-high.

### 1.4 Space lock (Touch ID or password)
- **What Crest does:**
  - "Require Touch ID or password" is set per Space, and a lock on one Space locks its whole group.
  - A locked Space shows a full-page placeholder with its crest, its name, "Space Locked" and an Unlock button.
  - Crest relocks when the app leaves the foreground.
  - Agents and exports refuse locked Spaces: export is blocked while any Space is locked (`BrowserDataPortabilityModel.lockedSpaces`).
- **How it is built:**
  - `SpaceSettings.AccessPolicy` and `RequiresAuthentication`. A policy this build cannot name reads as guarded.
  - `CS/Application/BrowserSpaceAccess/BrowserSpaceAccessController.swift` holds a per-process grant per profile.
  - The placeholder view is `CS/Features/Settings/BrowserSpaceAccessView.swift`.
- **Crescent:** **missing** (no LocalAuthentication anywhere in `CR/`).
- **Is Crest better?** It is a real feature for shared Macs and screen-sharing. Within one Chromium Profile a lock only hides tabs, pins and history in Crescent's UI; cookies stay usable by other Spaces of that Profile. Present it as "hide this Space", or offer it per Profile.
- **Porting sketch:**
  1. Add `locked: bool` to the Space (or Profile) record.
  2. On a switch to a locked Space, swap the contents area for a `views::View` placeholder. The placeholder paints the Space backdrop with the Prism painter, the icon, and an Unlock button.
  3. Do not materialize or activate pins until the Space is unlocked. Hide its rows in the sidebar, history and command bar.
  4. Unlock through an `LAContext evaluatePolicy:LAPolicyDeviceOwnerAuthentication` call in a small `.mm` file.
  5. Relock on `NSApplicationDidResignActiveNotification` (optionally after a delay) and on screen lock.
  6. For Profile-level locks, block `HandOffToProfile` until unlocked.
- **Effort / value:** M / med.

### 1.5 Open a link or page in another Space's session as a floating window
- **What Crest does:** right-click a link → **Open Link in ▸ <Space>** opens a Quick Window over the current window, using that Space's cookies. Site Controls has "Open This Page in…". A Quick Window's address bar can switch Space.
- **How it is built:** transient browsing (`CS/Features/TransientBrowsing`). It works because Crest can host any profile's WebContents in any window.
- **Crescent:** **partial**. Chromium's own "Open link as <Profile>" opens in that Profile's window, and only across Profiles.
- **Is Crest better?** Yes. You can compare "the same site under the other account" without losing your place.
- **Porting sketch:** create a `Browser` of `TYPE_POPUP` for the target Profile. Position its widget over the current window's contents area (child-window style, like Arc's Little Arc), and give it a header chip showing the target Profile's Space. Add it to the link context menu by extending `RenderViewContextMenu` next to the profile submenu. This probably overlaps with the Peek / Little Arc agent's area. Coordinate.
- **Effort / value:** M / med.

### 1.6 Inline rename
- **What Crest does:** a pencil appears on hover over the name in the Space header or Settings header and renames in place (`CS/Features/Spaces/Components/BrowserInlineSpaceName.swift`). After "+ Add Space", the name field is already in edit mode.
- **Crescent:** **partial**. Double-clicking the Space title row opens a modal `RenameSpaceDelegate` dialog (`CR/space_menu.cc:203`).
- **Porting sketch:** turn the title-row label into a `views::Textfield` on double-click. Commit on Return or blur and cancel on Escape. Reuse `NormalizeSpaceName`.
- **Effort / value:** S / low-med.

---

## 2. Switching Spaces

### 2.1 Interactive Space pager: 1:1 tracking, Arc's curve, colour blending
- **What Crest does:**
  - A two-finger swipe drags the sidebar between Spaces **under the fingers**. On release it settles, and an interrupted slide continues at the same top speed.
  - The background crossfades through every Space boundary it crosses, so a reversal through a third Space shows that Space's real colours rather than a straight blend.
  - Sidebar text tone and accent are interpolated continuously.
  - Next/Previous wraps from the last Space to the first (when there are more than two).
  - The web page does not move. "Animate pages when switching Spaces" is a setting.
- **How it is built:**
  - `CS/Features/Chrome/Components/BrowserSpacePager/Support/SpacePagerSettlement.swift`:
    - Release curve: cubic-bezier **(0.27, 1, 0.18, 1)**, "the measured Arc curve".
    - Duration: `0.32 s × max(1, |pages travelled|)`.
    - Tracking speed is 4 pages/s.
    - Keyframe times are placed on each crossed boundary.
    - Starts at `beginTime 0` so the slide begins on the first committed frame.
  - `SpacePagerInterpolation.swift`: the fractional position becomes (lower, upper, fraction), with the wrap rules.
  - `SpaceForegroundBlend.swift`: an `Animatable` modifier blends white/black text tone and mixes the two Spaces' accents.
  - `CM/Features/Chrome/Components/SpacePager/SpacePagerViewport.swift` (1,110 lines):
    - Keeps native sidebar roots for the current Space and its neighbours (at most 4).
    - Moves the roots' views directly, without publishing gesture progress into SwiftUI.
    - Rebuilds only roots whose role changed.
  - `SpaceSidebarBands.swift`: when two Spaces share pins or the extension strip (same group), a still copy of that band stays fixed while the rest slides.
  - `SpaceBackdropBlend.swift`: only layer opacity changes per frame.
  - `SpaceScrollGestureRecognizer.swift`:
    - Phased gestures stay latched until their end. Phase-less wheels end after a quiet gap measured from the last event.
    - Momentum never starts a new step.
    - Turning back across the origin before acceptance cancels the gesture.
- **Crescent:** **partial**.
  - `CR/profile_handoff.cc` `SwipeHandler` adds up horizontal delta to a 60 px threshold, then calls `StepSpace` once, with no motion.
  - There is no wrap (`CanStepSpace` stops at the ends).
  - Crossing into another Profile is a window handoff.
  - Afterglow re-applies colours after the switch.
- **Is Crest better?** Much better UX and very efficient: no page snapshots, no WebContents moves, per-frame work limited to layer transforms and opacity. This is the single most "Arc-feeling" item Crescent lacks.
- **Porting sketch (views):**
  1. Give the sidebar content of each in-Profile Space its own layer (`SetPaintToLayer`). Keep the neighbours' content views built and hidden, at most current ±1. Crescent's sidebar model is filtered per Space, so add a "render Space X" mode for a sibling content view.
  2. In `SwipeHandler`, stop using the threshold. Map `x_offset` to a fractional position and set the layer transforms directly with `ui::ScopedLayerAnimationSettings` disabled.
  3. On `kEnded`, or a 300 ms idle for wheels, settle:
     - Pick the target Space from position and velocity.
     - Animate with `ui::LayerAnimationElement::CreateInterpolatedTransformElement` and `gfx::Tween` (a `gfx::CubicBezier(0.27, 1, 0.18, 1)`), for `320 ms × pages`.
     - Commit the Space selection only at the end.
  4. Backdrop:
     - Extend the Prism/Afterglow painter (`CR/prism_views.cc`, `themes.h`) to accept `(lookA, lookB, t)`. Either paint two cached bitmaps and crossfade them as layer opacity, or lerp the gradient stops. Cache each Space's backdrop bitmap per size (the code already caches per origin).
     - Interpolate text ink and accent in the `ColorProvider` mixer only at the end. During the drag, use a per-frame override colour on the sidebar labels.
  5. Shared Favorites band: Favorites belong to every Space in the Profile, so keep the Favorites grid out of the sliding layer. This is Crest's "band" idea, and it fits Crescent exactly.
  6. Wrap-around: let `CanStepSpace` wrap when there are more than two stops.
  7. Cross-Profile: while the window is still the old Profile's, show a snapshot of the destination window's sidebar, taken with `ui::GrabLayerSnapshot` after its last paint, or a cached bitmap from the previous visit. Slide the snapshot in, then call `HandOffToProfile` at the end and fade the real window in.
  8. Respect Reduce Motion with an instant switch.
- **Effort / value:** L / **high**.

### 2.2 Space picker: sliding selection, drag to reorder, fit sizing, dots
- **What Crest does:**
  - The picker draws a track and a selection pill. A platform layer moves the pill with the pager's position.
  - Drag an icon to reorder it: the icon lifts, its neighbours move into the gap, and the change commits on release.
  - It outlines groups.
  - Its context menu holds the Space commands.
  - Device settings: **Space icons** as icons or dots; **Space icon size** fitted to the sidebar width or a fixed scale ("fit more Space icons").
- **How it is built:** `CS/Features/Spaces/Components/CrestSpaceSelector/Components/CrestSpaceIconPicker/{CrestSpaceIconPicker.swift, Support/CrestSpacePickerReordering.swift, CrestSpaceIconPickerMetrics.swift, CrestSpaceIconPickerShape.swift}`. Reordering uses a temporary horizontal layout and corrects for scroll movement during the drag.
- **Crescent:** **partial**. `CR/folder_views.cc` and `space_icon_views.cc` draw Arc-sized emoji or dots that scroll sideways and keep the shown Space in view. They have a right-click Space menu. There is no drag reorder, no animated selection indicator and no fit-to-width option.
- **Porting sketch:**
  1. Add a pill `views::View` with its own layer behind the buttons. Animate its bounds with `views::BoundsAnimator` on switch, or drive it from the pager position in 2.1.
  2. Reorder: in each button's `OnMousePressed` / `OnMouseDragged`, past a drag threshold, lift the button (layer transform and shadow) and move siblings with the `BoundsAnimator`. On release, write the order to the registry. Cross-Profile reorder needs a global order in Local State: the code already orders Profiles then Spaces in `Stops()`.
  3. Fit sizing: compute the icon pitch as `min(32, available / count)` before falling back to scrolling.
- **Effort / value:** M / med-high.

### 2.3 Settings and moved tabs follow the Space
- **What Crest does:** Settings shown in a tab follows the selected Space. **Follow tabs moved to another Space** is a Tabs setting. "Next/Previous Space slide around the ends."
- **Crescent:** **partial**. It has Move to Space and Set Profile. Whether the window follows a moved tab is not a setting.
- **Porting sketch:** add a Profile pref `crescent.follow_moved_tab` and branch in the Move to Space handler.
- **Effort / value:** S / low.

---

## 3. Identity and look: Crest Studio

### 3.1 Studio editing tools: galleries with live previews, Undo, Shuffle, Reset, named colour slots
- **What Crest does:** Crest Studio, on the Space's Appearance page, puts the crest on the Space's own sidebar background (the "stage").
  - Next to it are colour swatches **named by what they paint**:
    - Crest: Field, Second field, Band, Emblem, Border, Edge.
    - Sidebar: Background, Accent, Pattern.
  - Swatches for parts the crest doesn't draw are dimmed. Hovering one says how to add that part, and clicking leads to the step.
  - A step bar: **Start from · Shape · Field · Band · Emblem · Border · Finish · Sidebar**.
  - Each step is a gallery of tiles, **each tile drawn with that choice applied to the current look**, plus sliders: Edge, Size, Teeth, Repeats, Width, Weight, Details, Shadow, Outline, Sheen angle.
  - **Shuffle** suggests a new design. **Undo** steps back through up to 40 changes; a slider drag counts as one change.
  - **Reset Appearance** and **Artwork Credits** sit in the page's ⋯ menu.
  - On iPhone the steps become a list showing what each step has chosen.
- **How it is built:**
  - Editor: `CS/Features/Spaces/Components/Forge/BrowserCrestForge.swift`.
    - `history` stack, with `editingStart` grouping a drag into one change.
    - `restoredBranding` stops Undo from recording itself.
    - `shuffled()` picks random values within rules: dark tinctures (luminance < 0.3) for field and division, light ones (> 0.42) for charges and border, so a light colour always sits on a dark one; the sidebar uses dark tinctures; 15 % chance of a gradient sidebar.
  - Steps: `CS/Features/Spaces/Models/BrowserCrestStudioStep.swift`. Each step has a `summary(branding)` and an `isCrestOnly` flag that disables the step for icons.
  - Stage: `Forge/BrowserCrestForgeStage.swift`. Colour layers: `Forge/BrowserCrestForgeColors.swift`.
  - Data model:
    - `CC/Contracts/Session/Branding/SpaceBranding.cs`: colors, banner pattern, strength, readability fade, keeps-controls-readable, theme mode banner/gradient, gradient angle, texture strength, icon style, symbol colour, `SpaceCrest`, `RenderingVersion`, folder colour intensity, text colour mode.
    - `SpaceCrest.cs`: about 30 parametric fields.
    - Terms in `Terms/*.cs`: 12 backplates, 11 field divisions, 13 ordinaries, 9 trims, 3 finishes, 3 depths, 5 charge layouts, 64 heraldic symbols, 57 tinctures, 9 "Houses" (templates), schemes, and 9 banner patterns (Solid, Split, Bands, Diagonal, Chevron, Quartered, Stripes, Checkered, Lozenges).
- **Crescent:** **partial**.
  - `CR/space_theme_editor.cc` (1,542 lines) is an Arc-faithful theme bubble: light/dark/auto, a dotted colour field with one or two handles, preset swatches paged, an intensity wave slider, a grain dial, and texture tiles (Theme, Smooth, Facets, Dots, Ripples) with live previews.
  - It has **no Undo, no Shuffle, no Reset to the Profile theme in the editor** (there is "Use Profile theme"), and no preview tiles for presets.
  - Icons are emoji only.
- **Is Crest better?** The heraldic crest itself is Crest's brand. **Do not port the heraldry.** Crescent's Prism faceted identity is its own. The editing mechanics are better and cheap.
- **Porting sketch:**
  1. Undo: keep a `std::vector<SpaceLook>` (cap 40) in `SpaceThemeEditorView`. Push on each committed change. While the colour field or a slider is dragged (`OnMousePressed` → `OnMouseReleased`), record a single entry. Map ⌘Z inside the bubble and add a small ↶ button in the header.
  2. Shuffle: sample a preset family, a random hue pair with good contrast (reuse `themecolor::EnsureContrast` from `CR/themes.h`), a texture, grain and glow. Apply it as one undoable change.
  3. Preview tiles: render each preset swatch as a miniature sidebar using the real backdrop painter at 56×48. Theme presets already have live texture tiles.
  4. Reset: add it to the Space menu ("Reset Theme to Profile").
- **Effort / value:** S–M / med.

### 3.2 "Customization style" for progressive disclosure, chosen in onboarding
- **What Crest does:**
  - Setup's **Look** step offers three looks, each shown as a full mock window: **Heraldic** (banners and crests), **Modern** (gradient and icon), and **Simple** (tinted sidebar, Spaces as dots).
  - The choice restyles every later onboarding preview.
  - It also sets **how much of Settings → Appearance is visible**. Modern and Simple keep a short list on the page and fold the rest under **Advanced**.
  - Each Space can override the style.
  - Crest remembers the look each Space wore in each style, so switching back restores it.
  - The Modern editor is a short colour-set grid, a custom two-end gradient, Fill (gradient/solid), Intensity, Texture, Angle, and an icon.
- **How it is built:**
  - `CS/Features/Settings/Models/BrowserCustomizationStyle.swift`: one table of which `BrowserAppearanceSetting` rows each style keeps. `look(for:remembered:)` and `keeps()` handle remembered looks.
  - `BrowserAppearanceSettingFilter.swift`: a `.browserAppearanceSetting(.x)` view modifier hides rows by environment.
  - Persistence: `BrowserDeviceAppearanceStore` keys `crest.appearance.customization-style`, `space-customization-styles` and `space-style-looks`.
  - Editors: `Forge/Styles/BrowserSpaceModernEditor.swift` and the Simple editor.
  - Onboarding: `CM/Features/Onboarding/.../BrowserOnboardingLookPage/BrowserOnboardingLookPage.swift`.
- **Crescent:** **partial**. There are five whole-window themes (Prism default, Afterglow, Lumen, Eclipse, Meridian) and an onboarding Look step ("Choose your light") with Spectrum/Mono, grain and glow. Crescent has **no progressive disclosure**. The Appearance page is short today, but 3.5 would make it long.
- **Is Crest better?** Yes as an information-architecture pattern: one declarative table decides which rows are visible, and Advanced holds the rest.
- **Porting sketch:**
  1. Define `enum class AppearanceDetail { kSimple, kStandard, kEverything }` (Profile or Local State pref) and a static table `{row_id, min_detail}`.
  2. In `settings_view.cc`, build rows through a helper that skips rows above the detail level and appends an "Advanced ▸" disclosure holding them.
  3. In `welcome.js`, preview the three levels as mock windows.
- **Effort / value:** S–M / med (it becomes necessary once 3.5 lands).

### 3.3 Sidebar background controls: patterns, angle dial, readability fade, text mode, APCA
- **What Crest does:**
  - The **Sidebar** step: 9 banner patterns or Gradient, Intensity, an angle dial for gradients, **Readability fade**, **Folder colors**, **Texture**, and **Text** (Automatic / Light / Dark / System).
  - Automatic text picks the tone with the best worst-case **APCA** contrast across the palette, as drawn at the look's strength over the window background and under the fade.
  - **Keep controls readable**: glass controls (address field, pins, extension strip) draw in the scheme the Space reads in.
  - **Dark Space dimming**: a device slider that dims every Space's colours toward charcoal in dark mode.
- **How it is built:**
  - `CS/Domain/BrowserSpace/Branding/ColorPalette+ForegroundTone.swift` (APCA).
  - `CS/Features/Chrome/Components/BrowserSpacePager/Support/SpaceColorScheme.swift`.
  - `CS/Features/Spaces/Components/BrowserSpaceBranding/BrowserSpaceBannerBackground.swift`.
  - `CS/Features/Spaces/Components/BrowserSpaceBrandingEditor/Components/Pattern/BrowserSpaceGradientAngleDial.swift`.
  - `BrowserDeviceAppearanceStore.darkSpaceDimming`.
- **Crescent:** **partial / have**.
  - It has textures (5), grain, glow, light/dark/auto, one or two colours, and WCAG contrast with `EnsureContrast` that pushes backgrounds to 7:1 or 9:1 (`CR/themes.h:129-149`), checked by `theme_smoke`.
  - **Missing:** gradient angle, a manual text-tone override, dark dimming, and a readability fade (a scrim behind the controls instead of changing the colours themselves).
- **Is Crest better?** Its readability fade and text override keep user colours *as chosen* while staying legible. Crescent's `EnsureContrast` changes the user's colour. That is safer, but users may notice their colour has moved.
- **Porting sketch:**
  1. Add `angle` (0–315 in 45° steps) and `text_mode` to the Space look record.
  2. Draw the gradient with an `SkGradientShader` rotated by the angle.
  3. Readability fade: a vertical black alpha gradient painted behind the header and Favorites band only.
  4. Dark dimming: blend the look toward `kVoid1` by t when the scheme is dark.
- **Effort / value:** S / med.

### 3.4 Space icon types: symbol catalog, monogram, emoji
- **What Crest does:** the **Emblem** step has an **Identity** switch: Crest or Icon.
  - Icon offers a **searchable SF Symbols catalog** (`CS/Features/Spaces/Components/BrowserSpaceBrandingEditor/Studio/BrowserSystemSymbolPicker.swift`) or an **Emoji**.
  - Crest charges can be heraldic, SF Symbol, Emoji (one grapheme), **Monogram (up to two capital letters)**, or None. `CC/Contracts/Session/Branding/Terms/CrestChargeKind.cs` normalizes the text.
  - Imports map Arc's built-in icon names (planet, briefcase, book, code) and Zen's icon files to symbols (`CC/Application/Portability/ArcSidebar.cs`, `ZenSessions.cs`).
- **Crescent:** **partial**. Icons are emoji only (`CR/space_icon_policy.h`, exactly one emoji sequence). Arc and SF Symbol names are mapped to emoji at import.
- **Is Crest better?** Monochrome symbols read better at 12 pt than emoji, and monograms are the natural default for work and client Spaces.
- **Porting sketch:**
  1. Monogram: store `icon = "mono:AB"`. Draw the letters with a bold `gfx::FontList` on a circle in the Space colour, using its contrast ink.
  2. Symbols: ship an open icon set as Chromium `VectorIcon`s generated from `.icon` files. Lucide (ISC) or Material Symbols (Apache-2.0) suit this; check the licence of whichever set you choose. Store `icon = "sym:<name>"` and add a searchable grid in the Create Space and theme panels.
  3. Import: map Arc and Zen icon names straight to symbols instead of emoji.
- **Effort / value:** M / med.

### 3.5 Device-wide Appearance settings, live preview and per-row reset
- **What Crest does:** Settings → Appearance (device-wide, not synced) has a **live preview** of the sidebar (`CS/Features/Settings/Components/BrowserLookAndFeelPreview/*`, `BrowserSidebarCustomizationPreview.swift`). Every changed row has its own **Reset** (`CrestResettableSetting`). Continuous controls show **preset stops** with fine tuning underneath (`BrowserAppearancePreset.swift`; for example corner radius Square 0 / Soft 6 / Round / Capsule 40; a stop reads as selected only within a tolerance). The rows (`CS/Features/Settings/Models/BrowserAppearanceSetting.swift` and `BrowserDeviceAppearanceStore.swift`) are:
  - **Window:**
    - Window border width (0 = borderless pages, with the page corner concentric to the window corner)
    - Material (ultraThin…ultraThick)
    - Material colour/tone
    - **Sidebar on right**
    - Light/Dark/System
    - Dark Space dimming
    - Animate pages when switching Spaces
    - Sidebar reveal strip width, reveal delay, slide duration, and full-screen reveal
  - **Tabs and pins:**
    - Corner radius
    - **Tab size** (Thin 0.6 / Compact 0.8 / Default / Comfortable 1.2 / Large 1.4)
    - Spacing
    - **Pin layout** (balanced rows, one per row, up to 2–6 per row) and stretch pins to fill a row
    - Colour borders on Selected / Pins / All
    - Accent outline on the selected tab
    - **Website colours for pins**
    - **Dim unloaded tabs**
    - Pinned fill, selected-tab glow and hover tint (sliders)
    - Tab status as a badge or an icon
    - Audio visualizer
  - **Address field:**
    - Display: two lines, one line, or site only
    - Colour fill and border
    - Accent outline while editing
    - **Animate into command palette**
    - Copy URL button
  - **Folders:** always show highlights, tab counts, colour borders, icon only, tint title.
  - **Hover previews** for tabs and folders.
  - **Space icons:** icons or dots, and size.
  - **Follow Space accent** (off means a custom accent colour).
  - **Default page zoom**, 50–300 %.
  - **App icon palette.**
  - **Efficiency:**
    - Each group is an `@Observable` object, so a row that reads one value doesn't re-render while another slider is dragged.
    - Values stay in memory and are written **after 300 ms of stillness** (`settleDelay`).
    - Comments explain why `@AppStorage` is avoided: each write would make hundreds of sidebar views re-check their values.
- **Crescent:** **partial**.
  - `CR/settings_view.cc:1060-1135` has the theme, its preset, Spectrum/Mono, scheme, grain and glow, a "Customize…" link to the onboarding Look step, and the app icon.
  - Missing: sidebar on right, window border width, tab scale and spacing, corner radius, pin layout, dim unloaded tabs, address display, hover-preview toggles, folder display options, the hover reveal strip, dark dimming, and the default zoom row (Chromium has it under `chrome://settings/appearance`, which Crescent's "More Settings…" links to).
  - There is no live preview in the Settings page and no per-row reset.
- **Is Crest better?** Yes, on breadth and ergonomics. The settle-then-write pattern also maps directly to Chromium: avoid writing prefs on every slider tick, which triggers `PrefChangeRegistrar` observers in every window.
- **Porting sketch (in order of value per effort):**
  1. **Default page zoom** row: `zoom::ZoomPrefs`/`ChromeZoomLevelPrefs::SetDefaultZoomLevelPref`. S.
  2. **Dim unloaded tabs** toggle: the sidebar row painter already knows the unload state (`CR/pin_state.h` `IsUnloaded`). Apply 0.5 alpha to the favicon and title. S.
  3. **Tab scale / spacing / corner radius**: a Local State `crescent.sidebar.scale` multiplies row height (34 pt now), icon size and font size delta in the sidebar layout constants. Corner radius feeds the row background painter. M.
  4. **Window border / borderless**: the content card framing exists ("every theme shows the page as a rounded card"). Make the inset and radius a pref, where 0 means edge to edge. S.
  5. **Address display mode**: in the Crescent header URL label, choose host-only, one line, or two lines. S.
  6. **Pin layout columns and stretch**: in the Favorites grid ("up to four per row"), make max columns a pref and add a stretch-last-row flag. S.
  7. **Sidebar on right**: in Chromium's vertical-tab region, swap leading and trailing in the BrowserView layout and mirror the content-card corners. Window buttons need care. M–L.
  8. **Live preview and reset**: a small `views::View` that paints a miniature sidebar from the current token set. A per-row "↺" appears when the value differs from its registered default (`PrefService::FindPreference()->IsDefaultValue()`), and clicking it calls `ClearPref`. M.
  9. Write through a 300 ms `base::OneShotTimer` while sliders are dragged.
- **Effort / value:** M overall (S per row) / high.

### 3.6 Follow Space accent
- **What Crest does:** selected tab, pins, address field and Space picker use the current Space's accent. Turning **Follow Space accent** off reveals a custom colour well.
- **Crescent:** **partial**. Spectrum uses the active Space accent (`CR/appearance.h` `AppearanceAccent`). Mono uses a fixed accent. There is no custom-accent option.
- **Porting sketch:** add a Local State `crescent.accent.custom` colour. `AppearanceAccent()` returns it when set.
- **Effort / value:** S / low-med.

### 3.7 Folder colours and icons
- **What Crest does:**
  - Each folder menu can set a colour and an icon: a search of the full SF Symbols catalog, or an emoji.
  - **Icon only** shows the custom icon instead of the animated folder artwork.
  - **Tint Folder Title** makes titles semibold in the folder colour, with contrast adjusted for light or dark sidebars.
  - The Space look sets **Folder colours** intensity. The device setting controls tab counts and borders.
- **Crescent:** **missing**. `CR/folder_registry.h` records hold `{id, space_id, parent_id, name, collapsed}`.
- **Porting sketch:**
  1. Add `color` (ARGB) and `icon` (an emoji, or `sym:` from 3.4) to folder records.
  2. In `folder_views.cc`, paint the folder glyph in the colour (or draw the icon) and optionally tint the title with `EnsureContrast`.
  3. Add "Folder Colour ▸ swatches" and "Change Icon…" to the folder context menu.
- **Effort / value:** M / med.

### 3.8 App icon palette with a Dock tile plug-in
- **What Crest does:** palette choices change the Dock icon **even while Crest is not running**, and follow macOS 26 icon appearances (Clear, Tinted, Dark).
- **How it is built:**
  - `Crest/CrestDockTilePlugin/CrestDockTilePlugin.swift` is an `NSDockTilePlugIn`.
  - `CM/Features/AppIcon/BrowserMacAppIconAssets.swift` stores the choice in a shared defaults domain (`CrestAppIconPreferenceDomain`) and watches `AppleIconAppearanceTheme`.
  - A distributed notification `…appIconChanged` keeps processes in step.
  - Loaded palette images are cached.
- **Crescent:** **partial**. There are six Crescent icon styles plus Match Colour Mode. The status doc says "The icon changes the running macOS app icon, not signed bundle/Finder artwork."
- **Porting sketch:**
  1. Add a `CrescentDockTile.docktileplugin` bundle target (Objective-C++, `NSDockTilePlugIn`) and the `NSDockTilePlugIn` Info.plist key.
  2. Package it in `Contents/PlugIns` through the mac bundle data in GN.
  3. On icon change, the browser writes `NSUserDefaults(suiteName:)` (app group or the bundle's own domain) and posts a distributed notification.
  4. The plug-in draws the chosen PNG from its own resources.
- **Effort / value:** S–M / med.

### 3.9 Versioned look vocabulary
- **What Crest does:**
  - A look announces the newest vocabulary it uses (`RenderingVersion`; Baseline 2, ExpandedCharges 3, Customization 4, Studio 5).
  - Each term records which vocabulary it first appeared in (`DrawnSince`), so an older reader knows what it cannot draw.
  - Legacy looks are derived from old accent/symbol data (`SpaceBranding.Legacy`), and old banner strengths are converted to today's units (`InTodaysUnits`).
  - Sync carries unknown fields forward (`CC/Application/Sync/NativeSyncCompatibility.cs`).
- **Crescent:** **missing**. Per-Space looks have no schema version.
- **Porting sketch:** add `look_version` to each Space look record. Readers that meet a newer version render with a documented fallback and never rewrite unknown keys. Needed before sync or export round-trips.
- **Effort / value:** S / med (it is infrastructure).

---

## 4. Onboarding, Getting Started, Start Page

### 4.1 Onboarding flow: a state machine with a "make your Spaces" step
- **What Crest does:** setup is a full-screen window over a backdrop with a progress rail.
  - **Welcome** → **Look** (3 styles as windows) → **Import** (grid of installed browsers, "Scan for more") → **Review** (per browser, queued) → **Manual setup**, which makes Spaces by hand: a chip rail of Spaces with "+", each Space shown as its sidebar beside a page with its name editable there, and one "sheet" of the choices the chosen look allows (Heraldic, Modern or Simple sheet) → **Complete**, a summary of what setup is about to do or did.
  - Finishing opens **Getting Started** in the first Space.
  - **Rerun onboarding** is in Advanced settings.
- **How it is built:**
  - `CC/Contracts/Setup/SetupStep.cs`: each step has `next(platform)` and `back(entry, platform)` closures and a progress position out of 6. Steps travel as their index in an append-only list.
  - `SetupFlowState` lives in the core: step, look, queue, review, phase.
  - `CM/Features/Onboarding/BrowserOnboardingWindow/Models/BrowserOnboardingFlow.swift`:
    - A per-operation generation counter discards stale reads.
    - Selection is locked while a read or commit runs.
    - Cancel is safe mid-read.
  - Pages: `CM/Features/Onboarding/BrowserOnboardingWindow/Components/{BrowserOnboardingMakePage,BrowserOnboardingCompletionPage,BrowserOnboardingLookPage}`, `CS/Features/Onboarding/BrowserManualSetupView/*`.
- **Crescent:** **partial**.
  - `CR/onboarding/welcome.{html,js}` has 7 steps: Welcome "Arc set. Crescent rises." → Import → Review → Importing → Look → "Quiet by default" (privacy) → Shortcuts.
  - There is **no step for creating and naming Spaces**, no completion summary, and no guided tour at the end.
  - It reopens from Settings and the command bar.
  - Open items in the status doc: "the stock New Tab Page after onboarding", "onboarding in a normal tab".
- **Is Crest better?** Its manual-setup step is what non-importing users need: they leave with Work and Personal set up and coloured. The step-graph approach (next/back computed from entry point and platform) also avoids hard-coded index arithmetic.
- **Porting sketch:**
  1. In `welcome.js`, add a "Your Spaces" step after Look, shown when nothing was imported or when the user asks. It holds a chip row of draft Spaces with an inline name, an emoji/monogram picker, and a colour from the theme presets.
  2. Mojo/WebUI messages `createSpace{name, icon, color}` go to `onboarding_ui.cc`, which calls the existing `CreateSpace` registry function and the per-Space look writer.
  3. Add a **Done** summary step listing what will happen ("3 Spaces, Afterglow, 1,624 pins imported, cookies blocked").
  4. At the end, open the Getting Started tab (4.2).
  5. Model the steps in JS as `{id, next(ctx), back(ctx)}` rather than an index.
- **Effort / value:** M / high.

### 4.2 Getting Started: an interactive guide tab
- **What Crest does:**
  - After setup, a **Getting Started** tab opens in the first Space. It is saved, and "This guide stays in your Saved tabs."
  - A practice window shows **the real sidebar** with example tabs: Gmail, Calendar, Wikipedia, AllTrails, Todoist logos. The pages never load.
  - Lessons have TRY IT buttons:
    1. Pin everyday apps ("Pin Gmail")
    2. Save a tab
    3. Folders and nested folders ("Add folder", "Nest a folder")
    4. Clear open tabs ("Clean Up Current Tabs")
  - Chapter 2 is Split View.
  - **Reset practice**. "Practice changes affect only this example Space."
- **How it is built:**
  - `CS/Features/GettingStarted/BrowserGettingStartedPractice.swift` creates a **separate in-memory core** (`CrestCore()` and a `BrowserStore` with `InMemoryCredentialVault`, family `.practice`). The real sidebar component is bound to it, so a practice gesture can never reach user tabs.
  - Favicons are rasterized once from bundled SVGs (`Documentation/GettingStartedLogos.md`).
  - `BrowserGettingStartedState.swift` defines chapters and lessons (with touch variants). `BrowserGettingStartedView.swift` and `BrowserGettingStartedPracticeWindow.swift` draw it.
- **Crescent:** **missing**. There is an "Essential shortcuts" dialog (`CR/settings_view.cc:1226,1298`) and a Shortcuts onboarding step.
- **Is Crest better?** Yes. It teaches Arc's mental model (pinned vs Today, folders, archive) by doing. Isolating the practice in a throwaway model is the safe design.
- **Porting sketch:** pick one of two options.
  - (a) **WebUI**: `chrome://crescent-guide` draws a faithful HTML replica of the Crescent sidebar (reuse `welcome.css` tokens) with drag, pin, fold and archive animations on a JS model. There is no risk to real tabs. Each lesson also offers "Do it for real", which sends a command to the browser (a `CreateSpace` "Practice" Space, pin, folder) and highlights the native control with a coach-mark bubble (`views::BubbleDialogDelegateView` anchored to the sidebar row).
  - (b) **Native**: host a second sidebar view bound to an in-memory model. That is harder, because Crescent's sidebar reads the live `TabStripModel`.
  Recommend (a) with (b)-style coach marks. Open the guide as a Favorite or pinned tab after onboarding.
- **Effort / value:** M–L / high.

### 4.3 Start Page: what an empty tab shows
- **What Crest does:**
  - A tab with no page shows the **Start Page**: the app mark, a title, a private-browsing notice when relevant, and an **embedded command palette** (full palette results inline on the page, not an overlay).
  - Where supported, the sidebar address field **animates (matched geometry) into** the palette ("Animate into command palette" is a setting).
  - It renders once per Split View card, and only the focused card's palette is live.
  - On phones it scrolls over the Space banner.
- **How it is built:** `CS/Features/StartPage/Components/BrowserStartPage/{BrowserStartPage.swift, Models/BrowserStartPageLayout.swift, Models/BrowserStartPagePromotion.swift, Components/BrowserStartPageCommandPalette.swift}`. `BrowserStartPageLayout` is a value with per-shell metrics.
- **Crescent:** **partial**. ⌘T and New Tab open the native overlay command bar (`CR/command_bar.cc`). The status doc lists "the stock New Tab Page after onboarding" as open, so an empty or new tab still shows Chromium's NTP.
- **Is Crest better?** A themed, minimal Start Page fixes the jarring stock NTP and gives Split View panes an empty state.
- **Porting sketch:** override `chrome://newtab` with a Crescent WebUI.
  - Space-themed backdrop: colours come from a mojo `GetSpaceLook`.
  - A centered search field that hands off to the native command bar on focus or typing, or embeds the ranked results through a mojo interface onto `command_bar_rank.h`.
  - Recent Today tabs as cards.
  - No Google doodle, shortcuts tiles or customize chrome.
  - Also show it as the empty state of an untouched split pane.
- **Effort / value:** M / med-high.

---

## 5. Import and export

### 5.1 More import sources and "Scan for more"
- **What Crest does:** import sources (`CC/Contracts/Portability/ImportSource.cs`) are Arc, Zen, Chrome, Safari, Firefox, Chrome Beta/Dev/Canary, Chromium, Brave, Edge, Vivaldi, Opera, Dia, Comet, Aside, ego lite, and **OtherChromium**.
  - Each entry carries its bundle id, data folder, Keychain "Safe Storage" service, section titles in the source's own words (FAVORITES, ESSENTIALS, BOOKMARKS, PINNED, SAVED), and naming rules.
  - **Scan for more** (`CC/Application/Portability/InstalledBrowser.Search.cs`) looks for unlisted Chromium browsers:
    - Breadth-first search up to depth 3 under `~/Library/Application Support`, capped at 4,000 folders, skipping the listed browsers' folders.
    - A folder counts as browser data when it holds `Local State` next to profiles with `Preferences` (or Opera's flat layout).
    - Folders are matched to installed apps by score: bundle id 3 > same name 2 > shared prefix of at least 4 letters 1. Ties go to the newest `Local State`.
  - Scanning runs only when asked ("macOS may say Crest looked at other apps' data").
  - Safari: `SafariBookmarks.cs` and `SafariSession.cs` (bookmarks, windows, open and pinned tabs).
  - Data access goes through a remembered folder grant or the user's folder pick (`CM/Features/Onboarding/Support/BrowserInstalledImportSource/*`).
- **Crescent:** **partial**. `CR/browser_import_files.cc` handles Arc, Chrome, Dia, Zen and Firefox only.
- **Is Crest better?** Yes, on breadth, and the Chromium family is almost free because those browsers share Chrome's layout. Safari matters for Mac users.
- **Porting sketch:**
  1. Replace the browser-name string checks with a table `{name, bundle_id, data_rel_path, family: chromium|gecko|arc|safari, opsettings_key}` and loop the existing Chromium reader over it.
  2. Use the scan heuristic above in a blocking task, and show results under "Other browsers found".
  3. Safari:
     - `~/Library/Safari/Bookmarks.plist` is a binary plist. Parse it in the sandboxed parser with a small bplist decoder, or with `CFPropertyListCreateWithData` in the browser process before sending JSON to the sandbox.
     - Pinned and open tabs come from `LastSession.plist` or the Safari tabs database.
     - Reading needs Full Disk Access. Offer a "Choose Safari folder…" `NSOpenPanel` (user intent grants access), as Crest does.
- **Effort / value:** S (Chromium family) + S–M (scan) + M (Safari) / high.

### 5.2 Visual import review
- **What Crest does:** one page per Space for each source browser.
  - **Left:** the source browser's sidebar as that browser draws it: Arc's FAVORITES grid, Zen's ESSENTIALS, a New Tab row.
  - **Right:** **Crest's resulting sidebar in the chosen look**.
  - **Middle:** a checklist card:
    - Include this Space.
    - Destination: **New Space**, or an existing one. By default a Space goes into the existing Space with the same name, matched on letters and digits only, ignoring case, accents and width.
    - Name and look customization (`BrowserImportSpaceCustomizationView`).
    - A tab checklist. **Duplicates already in the destination are unchecked by default** (matched on the normalized history URL key).
    - **Tab placement remap**: for example pinned tabs move to a saved folder (`TabPlacementChoice`).
    - Passwords with a count.
    - Extensions with icons and a toggle each.
  - Groups are outlined, with a **Separate** button. "No room for another Space" appears at the cap.
  - A **"left out" list** behind a count gives each profile or Space that could not be brought and why.
  - The last Space's button reads **Import & Continue** when more browsers are queued.
  - Scrolling between Spaces commits only once the scroll settles.
- **How it is built:**
  - `CC/Contracts/Setup/SetupReviewSpace.cs`: `Started`, `Analyzed(destination)`, `DuplicateTabIds`, `MatchedTabIds`, `JoinsGroupOf`.
  - `SetupImportReview.Editing.cs`.
  - `SpaceState.Joining` (name match) and `TabsAlsoIn` (URL key).
  - `CM/Features/Onboarding/BrowserOnboardingWindow/Components/{BrowserOnboardingReviewPage/*, BrowserSourceImportPreview/*, BrowserCrestImportPreview/*, BrowserImportSidebar/*}`.
  - The review's view models are cached per published choice, so moving through Spaces rebuilds nothing.
- **Crescent:** **partial**. Onboarding's Review step shows per-Profile text ("Each source Profile becomes its own Crescent Profile"). The native import sheet (`CR/browser_import_view.cc`) has progress per Profile. Re-import merges by stable identity into the Profile imported before. Crescent has **no per-item toggles, no destination choice per Space, no URL de-duplication against the destination, no side-by-side preview and no "left out" list**. The preview does say when the source browser was open.
- **Is Crest better?** Yes. Users trust an import they can see before committing, and it lets Crescent safely offer "merge into my existing Work Space".
- **Porting sketch:**
  1. The sandboxed parser already produces the `ImportSnapshot` (Profiles, Spaces, nodes). Send it to `welcome.js` as JSON with favicons as data URLs (the code already copies favicons from the source `Favicons` database).
  2. Render two mini sidebars in HTML: source style and Crescent style in the chosen theme tokens, plus the checklist.
  3. Send the user's choices back as a "plan" `{space_key → {include, destination: new|<profile,space>, excluded_node_keys[], placement_map}}`.
  4. Apply the plan in the materializer. Add a URL-key de-duplication pass against the destination Space's existing pins (normalize the URL as history does: strip the fragment, lower-case the host).
  5. Return `issues[]` (Easels, missing Profiles, size caps) as the "left out" list.
- **Effort / value:** M–L / high.

### 5.3 Password import, opt-in
- **What Crest does:**
  - Imports saved passwords from Arc and every Chromium-family source.
  - Reads `Login Data` with SQLite (cap 512 MB, 100k records).
  - Gets the key from the macOS Keychain item (`"<Browser> Safe Storage"`, which prompts the user).
  - Decrypts `v10`/`v11` blobs: **PBKDF2-HMAC-SHA1, salt "saltysalt", 1003 iterations, AES-128-CBC, IV of 16 spaces**.
  - Routes each password to Spaces. A per-profile source sends it to that profile's Space. Arc and Zen, which name their own Spaces, send it to every Space holding that site or a parent domain (`ImportSource.PasswordCounts`, `SpaceSites.cs`).
  - Saved once per group. Password export is a separate, device-authenticated step.
- **How it is built:**
  - `CM/Features/Onboarding/Support/BrowserPasswordImport/{ChromiumPasswordCrypto,BrowserPasswordSQLiteDatabase,SecurityBrowserSafeStorage,LaunchScopedBrowserSafeStorage}.swift`
  - `CM/Features/Onboarding/Services/BrowserPasswordImport/{BrowserPasswordImportReader,BrowserPasswordImportCommitter}.swift`
- **Crescent:** **have (opt-in)**, since 2026-11-16 by owner decision: "Also import saved passwords" in the import sheet. Login Data is parsed in the sandbox, decrypted in the browser with the source's Safe Storage key, and stored in the new Profile's password store (`chromium/crescent/login_import.h`). No per-Space routing: Crescent's Profiles share passwords across their Spaces.
- **Is Crest better?** For migration, yes: password re-entry is the biggest friction for Arc refugees. Crescent's own Chromium build stores passwords in the same format, so the work is mostly key retrieval.
- **Porting sketch (needs an owner decision):**
  1. Off by default, with an explicit checkbox in the review: "Passwords (macOS will ask to allow access to 'Arc Safe Storage')".
  2. In the browser process, not the parser: get the Keychain item with `SecItemCopyMatching` and derive the key as above.
  3. Read `Login Data` from a temporary copy with `sql::Database` (read-only) and decrypt.
  4. Hand the `password_manager::PasswordForm`s to the target Profile's `PasswordStoreInterface::AddLogins`, or go through Chromium's own `PasswordImporter` path, which handles conflicts.
  5. Clear plaintext buffers immediately, and never write it to the import record.
- **Effort / value:** M / high.

### 5.4 Extensions installed in the background after the review
- **What Crest does:**
  - The review lists each Space's Chrome Web Store extensions under its address bar, with icons. Users turn off what they don't want.
  - After import, Crest installs the rest **without asking about each one**: "the person chose each when they reviewed the import".
  - Crest waits for the imported Spaces to exist and reports once at the end.
  - Disabled, built-in, unpacked, theme and app items are skipped, and so are extensions that update from another store. Opera's `extensions.opsettings` is read.
- **How it is built:** `CC/Application/Portability/ChromiumExtensions.cs` and `Crest/CrestEngines/Chromium/Apple/Extensions/ChromiumExtensionStore.swift` (`installImported`, queue).
- **Crescent:** **partial**. `CR/extension_import_plan.cc` and `imported_extensions_view.cc` restore separately: "Extensions are restored separately, so you approve each install yourself."
- **Is Crest better?** One consent instead of N prompts, which is better for 20 or more extensions.
- **Porting sketch:**
  1. Show the extension list (names and icons from the source's `Extensions/<id>/<ver>/manifest.json`) in the review and collect consent there.
  2. Install with `extensions::WebstoreInstaller` using an `Approval` created for a no-prompt install (Chromium supports this for sync-driven installs), or `WebstoreInstallWithPrompt` with the prompt auto-accepted. Permissions-increase prompts still apply.
  3. Queue the installs per Profile and show one summary toast at the end.
- **Effort / value:** M / med-high.

### 5.5 Zen containers become groups
- **What Crest does:** Zen workspaces that open their tabs in one container come in as a group of their own, sharing that container's sign-ins. Zen icon files map to SF Symbols (`CC/Application/Portability/ZenSessions.cs`).
- **Crescent:** **missing**. The plan lists "Gecko containers" as out of scope.
- **Porting sketch:** group Zen workspaces by `containerTabId` / userContextId into separate Crescent Profiles, named after the container.
- **Effort / value:** S–M / low-med.

### 5.6 Export and re-import of Crescent's own data, plus a bookmarks HTML export
- **What Crest does:**
  - **Export Browser Data…** writes `Crest Browser Data.json`: format and schema version, Spaces, folders, saved and current tabs, Archive, history, browsing preferences. Keys are sorted and indented, and times are in ms. It excludes passwords, cookies, site storage, permissions, favicons and extensions.
  - **Import** reads it back. Readers accept every schema version since the first, validate IDs and relationships, and **append** the imported Spaces after the existing ones.
  - A second format is **Netscape bookmarks HTML** of every Space's pins, saved tabs and folders.
  - Export is refused while any Space is locked.
- **How it is built:** `CC/Contracts/Portability/ExportFormat.cs`, `CC/Application/Portability/{BrowserDataFile,BrowserDataSpace,ExportWriter,BookmarkFile}.cs`, `CS/Features/DataPortability/Components/BrowserDataPortabilitySection/Models/BrowserDataPortabilityModel.swift`.
- **Crescent:** **partial**.
  - `CR/settings_view.cc:619-668` exports `crescent-local-export/v1` (Profile name, organization prefs, windows and tabs with Space, folder, pin name, emoji and split ratio). There is **no import back**.
  - Each Space has "Export into Folder" (into another Space) and "Share Space" (Markdown).
  - There is no bookmarks HTML export.
- **Porting sketch:**
  1. Treat `crescent-local-export` as another import source in the parser and normalize it into the same `ImportSnapshot`. The materializer and review then come for free.
  2. Bump to v2, adding folders, look, icon and archive. Readers accept v1.
  3. Bookmarks HTML: write `<DL><DT><H3>` per Space and folder, the same layout as `bookmark_html_writer`.
- **Effort / value:** S–M / med.

### 5.7 Where Crescent's importer is ahead (keep these)
- Arc parsing parity: both read `newContainerIDs` pair arrays, Favorites per Profile and splits.
- Crescent parses in a **sandboxed utility process over mojo** (`CR/browser_import_parser_service.cc`). Crest's .NET core parses in-process.
- Crescent captures live sources, retrying on change and accepting a partial last SNSS command.
- Crescent imports **favicons** from the source `Favicons` database. Crest's archive excludes favicons; it fetches them later.
- Crescent **materializes pins lazily per Space and folder** (377 pins in 2.9 s against 1,624 in 88 s), with tombstones so re-import never resurrects closed pins.
- Live Folders, Share as Markdown, and Set Profile with data move.

---

## 6. Settings architecture and sync

### 6.1 A declarative settings catalog with search, gating and stable IDs
- **What Crest does:**
  - One shared catalog of destinations: General, Tabs, Search, Appearance, Links, Engines, Shortcuts, Sync, Privacy, the Spaces…, Agents, Advanced, About.
  - Each destination has a title, a short title, a glyph, a tint, **search vocabulary**, and the engine capability it depends on. A destination is not offered when the engine lacks that capability.
  - The names are a "shipped contract": accessibility IDs `settings-<name>` derive from them for automation.
  - A Settings search field finds destinations and per-Space tabs by their words.
  - On Mac and wide windows Settings is a browser tab. On compact layouts it is a sheet.
  - Per-row reset and preset stops (3.5).
- **How it is built:** `CS/Features/Settings/Models/BrowserSettingsDestination.swift`, `Components/BrowserSettingsDestinationRouter.swift`, `CM/Features/Settings/Models/BrowserSpaceSettingsTab.swift`, `CS/Features/Settings/Support/BrowserStore+SettingsBindings.swift`.
- **Crescent:** **partial**.
  - `CR/settings_view.cc` (1,517 lines) builds each page imperatively, with a page-index `QueueSelect(n)`.
  - The only search is for shortcuts.
  - Many rows link out to `chrome://settings` pages.
- **Is Crest better?** Yes, for scale: search, reset, detail levels (3.2) and automation IDs all come from one table.
- **Porting sketch:**
  1. Introduce `struct SettingRow {std::string_view id; std::u16string title; std::u16string keywords; Page page; Kind kind /*bool|choice|slider|action*/; const char* pref; AppearanceDetail min_detail;}` and a `kRows[]` table.
  2. Render pages by filtering the table. A search field at the top of the rail filters rows across pages.
  3. Set `GetViewAccessibility().SetName` and the view ID from `id`.
  4. Keep the escape hatches into `chrome://settings` as `Kind::kLink` rows.
- **Effort / value:** M / med.

### 6.2 Sync data design (for when Crescent builds sync)
- **What Crest does:**
  - iCloud (CloudKit) syncs Spaces, tabs, folders, splits, appearance, Archive, history and supported preferences.
  - Password values never enter CloudKit. Each Space has its own "Sync with iCloud Keychain" switch.
  - Private Spaces and transient windows are excluded.
  - **Fractional order keys** let devices insert and reorder without renumbering (`CC/Domain/Sync/SyncOrderTokens.cs`).
  - **Per-field edit dates** decide conflicts. A copy with no date loses (`SyncRecordStamp.cs`).
  - **Tombstones**: deletion wins.
  - Unknown fields are carried forward (`NativeSyncCompatibility.cs`).
  - A merge commits only against the revision it read.
  - On a local/cloud history conflict, sync **pauses** with **Use This Device** / **Use iCloud**.
  - Older clients degrade gracefully: they show a Sub-Space as a signed-out Space of its own.
  - Payloads: `CC/Application/Sync/Payloads/{SpacePayload*,TabPayload,FolderPayload,ArchivePayload,HistoryPayload,SyncTombstone}.cs`.
- **Crescent:** **missing**. The status doc says "Account/Hub sign-in and sync are not implemented."
- **Porting sketch:** adopt the record design now, even for local data:
  - Fractional `order` strings on Spaces, folders and pins instead of list positions.
  - `{value, modified_at}` on mutable fields.
  - A tombstone list in the import record (it partly exists).
  - Unknown-key passthrough in prefs dictionaries.
  - `look_version` (3.9).
  This keeps future sync cheap and makes re-import merges deterministic. Do not use Chromium Sync (Google-bound) for Crescent organization data.
- **Effort / value:** L for sync itself, S for the data-shape groundwork / high long-term.

---

## 7. Ranked top-10 port list

| # | Port | Why | Effort | Value |
|---|---|---|---|---|
| 1 | **Interactive Space pager** (2.1): 1:1 swipe tracking, cubic-bezier(0.27,1,0.18,1) at 320 ms per page, backdrop crossfade through crossed Spaces, live text and accent blend, Favorites band held still, wrap-around. Snapshot slide for cross-Profile handoff. | The defining Arc feel. Crest shows it can be done with layer transforms only. | L | high |
| 2 | **More import sources** (5.1): table-driven Chromium family (Brave, Edge, Vivaldi, Opera, Comet, Chrome channels, Chromium, Aside), "Scan for more" heuristic, Safari bookmarks and tabs with a folder-pick grant. | Cheap reach. The Chromium family reuses the existing reader. | S–M | high |
| 3 | **Visual import review** (5.2): source vs Crescent sidebars side by side, per-Space include and destination (new, or existing Space matched by name), per-item toggles, URL de-duplication against the destination, placement remap, "left out" list, Import & Continue queue. | Trust, and it enables merging into existing Spaces. | M–L | high |
| 4 | **Opt-in password import** (5.3) through the Keychain Safe Storage key and `PasswordStore`, routed to the right Profile. | Biggest migration pain. Needs an owner decision. | M | high |
| 5 | **Getting Started guide tab** (4.2): an isolated practice sidebar (WebUI replica) with Pin, Save, Folders, Clear and Split lessons, plus coach marks for doing it for real. | Teaches the Arc model, and onboarding currently ends abruptly. | M–L | high |
| 6 | **Onboarding "Your Spaces" step and completion summary** (4.1). Model the step graph as next/back functions. | Non-importers leave with Spaces already set up. | M | high |
| 7 | **Appearance expansion with live preview and per-row reset** (3.5). In order: default zoom row, dim unloaded tabs, tab scale, spacing and corner radius, borderless and border width, address display, pin columns and stretch, dark Space dimming (3.3), then sidebar on right. Debounced 300 ms writes. Pair with the detail-level table (3.2). | Many quick, visible wins. | M (S each) | high |
| 8 | **Start Page** (4.3): a themed Crescent WebUI NTP with a search field handing off to the command bar, also used as the empty split-pane state. | Removes the stock NTP that is still open in the status doc. | M | med-high |
| 9 | **Extension install after the review, without per-item prompts** (5.4), with icons in the review. | One consent instead of N prompts. | M | med-high |
| 10 | **Per-Space settings pages and overrides** (1.3): search engine, download folder and archive schedule per Space, defaulting to the Profile. A Settings rail of Spaces and Settings search (6.1). | Power users. Gives in-Profile Spaces a real identity beyond tabs. | M | med-high |

**Next tier:**
- Space picker drag-reorder, sliding selection pill and Profile-group outlines (2.2, 1.1). M, med-high.
- Folder colours and icons (3.7). M, med.
- Theme editor Undo, Shuffle, Reset and preview tiles (3.1). S–M, med.
- Monogram and vector-symbol Space icons (3.4). M, med.
- Dock tile plug-in so the chosen icon persists while quit (3.8). S–M, med.
- Space or Profile lock with Touch ID (1.4). M, med.
- Open link in another Profile as a floating window (1.5). M, med.
- Re-importable Crescent export v2 and bookmarks HTML export (5.6). S–M, med.
- Look schema versioning and sync-ready record shapes (3.9, 6.2). S, med.
- Inline Space rename (1.6). S.
- Zen containers as Profiles (5.5). S–M.
