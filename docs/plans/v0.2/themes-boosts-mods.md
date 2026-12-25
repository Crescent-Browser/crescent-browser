<!-- Copyright 2026 Crescent Authors. MIT License. -->
# v0.2.0 steps 6 and 7: theme variables, templates, SuperBoost, mods, your own pages, code trust

Design of 2026-12-13, for `next/v0.2` at `59f8ed7d`. Design only: nothing here is built. Paths are relative to the repository root; Chromium paths are relative to `.cache/chromium/src` (Chromium 160.0.8171.0).

Each statement about existing code is marked **F** (found, with the file) or **U** (not verified). Everything else is proposed. Line counts for pull requests are estimates of changed lines, tests included.

## 0. What this covers, and what it stands on

| Step | Part | Use case |
| --- | --- | --- |
| 6 | Theme variables (`--crescent-*`) for internal pages, SuperBoosts, mods and the start page | 13 |
| 6 | Templates: `themed/*.tpl` render the palette into other apps' files | 13 |
| 6 | SuperBoost: per-site CSS, Zap, JS, keys, a page-bar switch, import from Arc | 12 |
| 7 | Mods: an MV3 extension plus a `crescent` manifest key, loaded from `mods/<id>/`, off after install | 2, 1 |
| 7 | `chrome.crescent`, version 1 | 2, 1, 14 |
| 7 | Slots: side panel, sidebar widget, start page | 2, 1, 14 |
| 7 | Your own pages and their schedule | 14 |
| 7 | The code trust path (sync phase 4) | all code |

**Binding inputs.** `docs/plans/customization-v0.2.md` (the rules that hold throughout), `research/customization/sync-design.md` section 5 (quarantine, approval by content hash, author signature, no approval from the CLI or a mod), `plan.json` ("CSS Boosts and Zap first; JS Boosts are local-only, signed, and need explicit approval on each device; never synced silently", and "No general plugin framework commitment"), and issue #280 ("`chrome.crescent` starts with unpacked and user-folder extensions only", a declared manifest permission, extensions land disabled).

**State of the branch.** Steps 1 to 5 are not on `next/v0.2` yet: there is no `crescent` CLI, no `layout.toml`, no `rules.toml`, no `scripts/`, no secrets store and no code-trust store (**F**: none of these names exist under `chromium/crescent/`, `native/core/` or `tools/`). This design names what it needs from them:

| Needed | From | Used by |
| --- | --- | --- |
| The `crescent` binary and its verb table; `crescent config check` | step 1 | `theme render`, `boost check`, `mods validate`, `mods add` |
| Entry ids, the root `.sync-marker`, `config-backups/` | step 2 | every new file here is born syncable (the sync itself is step 9) |
| The script runner for `scripts/<id>` (argv, no shell, 30 s, a log), safe mode | step 3 | `script` sections; safe mode switches every boost script and mod off |
| `layout.toml` with `[widget.<id>]` and the native sidebar widget slot; `{secret:NAME}`; `local/` | step 5 | the widget slot gets a second source; calendar and feed secrets; template targets |

Where an earlier step has not delivered one of these when its PR here starts, that PR is blocked. It does not build a private copy.

**One naming difference to settle.** The sync design writes `boosts/<id>/`. The owner's brief and the customization map write `superboosts/<site>/`. This design uses `superboosts/`. The sync collection stays `boosts` with keys `boost.<id>`, because that collection already exists in reader version 2 (**F** sync-design 1, SPEC 6.4). See open question 1.

**New files and folders in the config folder:**

```
~/.config/crescent/
  themed/<name>.tpl            templates of your own (a shipped one of the same name loses)
  themed/out/<name>            what Crescent rendered; written only by Crescent
  superboosts/<site>/          boost.toml, style.css, zap.css, script.js
  mods/<user>.<name>/          manifest.json and the mod's files
  pages/<name>/                page.toml, and the files its html sections name
  pages.toml                   which page opens when
  local/themed.toml            where rendered files are copied to, on this computer only
```

None of these is in `kKnownFiles` today (**F** `native/core/config/README.md`: "A file that is not in the list is never read or written"). Each part below adds its own reader beside `theme_files`, the way themes are a separate reader and not a known file.

---

# Part A. Step 6

## A0. The command bar's look, per Space

Added on the owner's request, 2026-12-13: "allow user to also customize the theme of the current space that might even affect the search box (CMD+T)'s look including the border".

### What exists

- The command bar (Cmd+T) takes its colours from the **Profile's** look, `CurrentThemeTokens(profile)` in `MakePalette` (**F** `chromium/crescent/command_bar.cc`), not from the active Space's own look. In a Space with a look of its own the bar does not match the window. Only Prism's selection accent follows the Space (`SpaceAccent`).
- Its edge is fixed in code (`OnPaintBackground`, **F** `command_bar.cc`):
  - Prism draws a 1 px outline in 16 % white and a 1.5 px Spectrum (or titanium, in Mono) line along the top.
  - Eclipse draws a 1.5 px accent line along the top.
  - The other themes draw a 1 px `panel_line` outline only.
- A theme file sets `panel`, `panel_line`, `panel_text`, `panel_dim`, `panel_selected`, `panel_selected_text`, `panel_radius` and `panel_hairline` (on or off) (**F** `docs/manual/themes.md`, the tokens table). Nothing else of the bar can be changed.

### What changes

1. **The bar follows the Space.** `MakePalette` uses `SpaceThemeTokens(profile, <the window's active Space>)`. With no active Space (a private or Guest window, Little Crescent) it keeps `CurrentThemeTokens`. The Start Page's field already follows the tab's Space (A1, "Which look") and keeps doing so.
2. **New `[tokens]` keys for the bar's edge.** All of them are optional. Without them, every shipped theme draws exactly as today.

| Key | Value | Default (the look today) |
| --- | --- | --- |
| `bar_outline` | colour | Prism: white at 16 %; the others: `panel_line` |
| `bar_outline_width` | number, 0 to 3 (0 draws no outline) | 1 |
| `bar_line` | `spectrum`, `accent`, `colors` or `none` | Prism `spectrum`, Eclipse `accent`, the others `none`; `panel_hairline = false` still means `none` |
| `bar_line_colors` | 1 to 3 colours, left to right, used with `bar_line = "colors"` | none |
| `bar_line_width` | number, 0.5 to 4 | 1.5 |
| `bar_line_edge` | `top`, or `all` for the gradient all round the edge, in place of the outline | `top` |
| `bar_radius` | number, 0 to 32 | `panel_radius` |
| `bar_selection` | `fill`, or `edge` (Eclipse's 2 px accent bar) | Eclipse `edge`, the others `fill` |

   The rule for a Space's own colours holds here too. Where a Space has colours of its own (from the theme editor, Shuffle or an Arc import), the theme's colour tokens (`bar_outline`, `bar_line_colors`) do not apply to it, and the numbers and words still do. The Space's own choices come from item 3.
3. **The Space's theme editor gets a "Command bar" group.**
   - **Border:** Theme's, Accent, or a colour.
   - **Line:** Theme's, Spectrum, Accent, Your colours (up to three) or None.
   - **Where:** Along the top, or All round.

   They are stored with the rest of the Space's look, and **Save as Theme…** writes them as the keys above. A small preview of the bar in the editor shows the result. When the editor is open on the active Space, the open bar repaints at once.
4. **Readability.** The outline must reach 3 : 1 against the sidebar colour behind the bar. When it does not, Crescent uses the theme's default outline and says why in the editor and in `config-status.json`, as it does for text contrast. Increase contrast doubles the outline width. Reduce transparency makes a see-through outline colour opaque.
5. **Where else it shows.**
   - The `crescent-make-theme` skill and `docs/manual/themes.md` list the keys.
   - `crescent config check` validates them through the same theme reader, with no separate code.
   - A1 exports `--crescent-bar-outline` and `--crescent-bar-line-1` to `-3`, so a page or mod can match the bar. **They come with this part, not with A1's first list of 39 names:** the tokens they say (`bar_outline`, `bar_line_colors`) do not exist until A0 builds them. A0 adds the four names to `native/core/config/theme_css_names.lock` (append only), to the core's table and to the adapter in `theme_vars_policy.h`, in the same change. The page script checks only the shape of a name (digits allowed), so it needs no change, and a test holds every name of the lock to that shape.

### Not in this part

- A glow or shadow outside the bar. The bar is a borderless bubble and paints only inside its bounds, so a glow needs a margin around it and work on its placement. Possible later as `bar_glow`.
- Fonts and sizes of the field and the rows. Those are layout, and the Start Page shares them (**F** `start_page_policy.h`).

### Tests

- `theme_files_smoke`:
  - every key with a good value, out-of-range values and wrong types, each ignored with one warning;
  - `panel_hairline = false` together with `bar_line`;
  - the shipped themes parse to today's defaults.
- `command_bar_smoke`:
  - the palette of a window whose active Space has its own look equals `SpaceThemeTokens` for that Space;
  - a private window keeps the Profile's look;
  - each `bar_line` kind gives the expected paint inputs;
  - the 3 : 1 outline fallback.
- A pixel check of the painted edge for the default Prism, `bar_line = "colors"` with `all`, and `none` with `bar_outline_width = 0`, compared against references made from the same build.
- Live, in a `.dev` copy with its own config folder: two Spaces with different looks, then Cmd+T in each; a theme file edit with a colour line all round; the editor controls; Save as Theme.

## A1. Theme variables

### What exists

- A look is resolved per Space into `ThemeTokens` (**F** `chromium/crescent/themes.h:654`): 32 colours, a few sizes, and a few words and switches. `SpaceThemeTokens(profile, space_id)` and `CurrentThemeTokens(profile)` return them (**F** `theme_apply.cc:264`, `:272`).
- The empty page already receives two colours through a WebUI message: `PageInfo` picks the tab's own Space with `SpaceForTab`, and `StartPageHandler::OnColorProviderChanged` and `OnVisibilityChanged` send `start-page-changed` (**F** `start_page_ui.cc`). `StartPageLookFor` makes the page's own colours: an opaque top and bottom, and text held to 4.5 : 1 against both (**F** `start_page_policy.h`).
- Accessibility adjustments (Increase contrast, Reduce transparency) are already inside the tokens (**F** `docs/manual/themes.md`, "apply after your tokens").

### The variables

One pure header, `chromium/crescent/theme_css.h`, is the single table from `ThemeTokens` to names. Everything else calls it.

```cpp
struct ThemeVariable { std::string name; std::string value; };       // "--crescent-accent", "#5b8fd6"
std::vector<ThemeVariable> ThemeVariables(const ThemeTokens& tokens);  // fixed order
std::string ThemeVariablesCss(const ThemeTokens& tokens);              // ":root{--crescent-...}"
base::DictValue ThemeVariablesDict(const ThemeTokens& tokens);         // for WebUI and chrome.crescent
inline constexpr int kThemeVariablesVersion = 1;
```

| Group | Names | From |
| --- | --- | --- |
| Colour tokens | `--crescent-<token>`, underscores written as hyphens: `sidebar-top`, `sidebar-bottom`, `sidebar-middle`, `frame`, `toolbar`, `omnibox`, `omnibox-hover`, `text`, `text-dim`, `icon`, `separator`, `page-bar`, `page-bar-text`, `page-bar-dim`, `page-bar-hover`, `page-bar-danger`, `page-bar-line`, `tab-selected`, `tab-selected-text`, `tab-hover`, `tab-text`, `accent`, `accent-ink`, `panel`, `panel-line`, `panel-text`, `panel-dim`, `panel-selected`, `panel-selected-text`, `panel-button` | the token of that name. `#rrggbb`, or `rgba(...)` where it is see-through (`StartPageCss`, **F**) |
| Page colours | `--crescent-page-top`, `--crescent-page-bottom`, `--crescent-page-text`, `--crescent-page-dim` | `StartPageLookFor`: opaque, readable. A full page should paint with these, not with the sidebar colours, which may be see-through |
| Sizes | `--crescent-panel-radius`, `--crescent-content-radius`, `--crescent-content-inset` | the numbers, with `px` |
| Words | `--crescent-scheme` (`dark` or `light`), `--crescent-theme` (the rule set's name) | `tokens.dark`, `tokens.theme` |

`sidebar-middle` is left out when the look has no middle stop. `seed`, `glow`, `grain_alpha`, `texture` and the panel switches are not exported: they describe how Crescent paints its own window. The test `theme_css_smoke` fails when a colour field is added to `ThemeTokens` without a row here or an entry in an explicit "not exported" list, so the table cannot drift.

Names are a contract: a name is never removed or given another meaning within version 1. New names may be added.

### Who gets them, and how they stay live

| Reader | How | Live update |
| --- | --- | --- |
| Internal pages (`chrome://crescent-start`, the page renderer of B4, later web UIs) | A shared `ThemeVariablesHandler` (`chromium/crescent/theme_vars_handler.{h,cc}`): a `content::WebUIMessageHandler` and `content::WebContentsObserver`. The page's `theme_vars.js` (one shared file, embedded with each page's resources) asks `crescentThemeReady` and sets each variable on `:root`. Each data source also serves `theme.css`, linked in `<head>`: a **fixed** file, the default look's values, the same text for every Profile and Space (a request filter sees only the path, so any trusted page could load it and read a person's colours). It gives the first paint colours before the message is answered. Live values, the Space's look and the colours of the Profile, come only through the page's message handler, which sends them to that page's own contents; a later page never serves them at a path | `OnColorProviderChanged` and `OnVisibilityChanged` fire `crescent-theme-changed`, exactly where `start-page-changed` fires today |
| The start page | The same handler. `start.js` keeps its two colours as aliases of `--crescent-page-top` and `--crescent-page-bottom`, so its look does not change | the same |
| Mods (extension pages: panels, pages) | `chrome.crescent.theme.get()` returns `{version, scheme, variables}`; no permission beyond `crescent`. `crescent mods new` puts a 30-line `crescent-theme.js` in the mod that applies them to `:root` | `chrome.crescent.theme.onChanged` |
| SuperBoosts (web pages) | A `:root{…}` block inserted as a user-origin stylesheet, only into pages a switched-on boost matches (A3). A page with no boost never sees a variable | re-inserted by the browser into open boosted tabs when the tab's Space look changes |

**Which look.** Always the look of the tab's own Space (`SpaceForTab`), as the empty page does. A side panel has no tab: it follows the window's active Space (`ActiveSpace`, **F** `workspace_commands.h:381`). A private or Guest window uses `CurrentThemeTokens`.

**Why web pages get them only through a boost.** A site could read the variables with `getComputedStyle` and tell which theme a person uses. So they are never injected into a page the person has not boosted.

### Tests

- `theme_css_smoke.cc` (pure): every exported token of every shipped theme and shade has the expected text; the completeness check above; see-through colours; the "no middle" case; the dict equals the CSS.
- `theme_live_smoke` gains: a theme file edit reaches an open `chrome://crescent-start` as `crescent-theme-changed` within the debounce.
- Live: a `.dev` copy, edit `themes/harbor/crescent.toml`, watch the start page and a boosted page repaint.

### Risks

- A `ThemeTokens` field renamed later would rename a variable. The completeness test plus a locked list of names (`theme_css_names.lock`, append only, as `command_ids.lock` is) prevents it.
- The first paint of a page in a Space that is not the Profile's current one may show the wrong colours for one frame (the served `theme.css` is the fixed default look and knows no tab). Accepted; the message corrects it.

## A2. Templates

### What a template is

A text file whose name ends in `.tpl`. Its output name is the file name without `.tpl`: `themed/obsidian.css.tpl` renders `obsidian.css`.

- Shipped templates: `Contents/Resources/defaults/themed/` (new; the defaults folder exists, **F** `chromium/crescent/defaults/`). Version 1 ships none that write anywhere; it ships two as examples: `colors.css.tpl` (every variable of A1) and `colors.json.tpl`.
- A person's: `<config>/themed/<name>.tpl`. **A template of the person's with the same file name wins** over the shipped one, whole file, no merging.

### Placeholders

The syntax follows Omarchy's templates as the owner's brief gives it. **U**: checked against the brief only; before building, compare with Omarchy at commit 8351a14 (`default/themed/`), and where they differ, Omarchy's syntax wins for the names both have.

| Written | Gives | Example |
| --- | --- | --- |
| `{{ background }}` | the colour, `#rrggbb` | `#1a1b26` |
| `{{ background_strip }}` | without the `#` | `1a1b26` |
| `{{ background_rgb }}` | decimal channels | `26,27,38` |
| `{{ mix background foreground 15% }}` | the first colour moved 15% of the way to the second | `#3b3d4f` |
| `{{ mix_strip a b 15% }}`, `{{ mix_rgb a b 15% }}` | the same, in the other two forms | |
| `{{ mode }}` | `dark` or `light` | |
| `{{ name }}` | the theme's name | `Harbor` |
| `\{{` | a literal `{{` | |

Colour names, all always defined:

- **The palette names** of `colors.toml` (**F** the list in `native/core/config/README.md`, "colors.toml"): `background`, `dark_background`, `darker_background`, `lighter_background`, `foreground`, `dark_foreground`, `light_foreground`, `bright_foreground`, `accent`, `selection`, `muted`, the hues `red yellow orange green cyan blue magenta brown` and their `bright_` forms, `cursor`, `color0` to `color15`.
  - For a palette theme (and Follow Omarchy) they are the palette's own colours after filling in, in the mode on screen (`PaletteInMode`, **F** `theme_palette.h`).
  - For the five rule themes they are worked out from the tokens: `background` = page top, `dark_background` = page bottom, `lighter_background` = `panel`, `foreground` = `text`, `dark_foreground` = `text_dim`, `muted` = `separator`, `selection` = `tab_selected`, `accent` = `accent`. The hues have no source in a rule theme, so they come from one fixed table for dark and one for light (`kTemplateHues`, in the portable library). This is the one place the output is not derived from the theme; the manual says so.
- **The tokens**, as `crescent_<token>`: `{{ crescent_sidebar_top }}`, `{{ crescent_accent_ink }}`, and the four page colours `crescent_page_top` and so on.

Rules of the renderer (`native/core/config/theme_template.{h,cc}`, portable, no file system):

- `RenderTemplate(text, TemplateColours) -> {ok, output, error{line, column, message}}`.
- An unknown name, a bad percentage or an unclosed `{{` fails the whole template with the position. Nothing is written for it and its last good output stays.
- A template is at most 256 KiB, its output at most 1 MiB. At most 64 templates are read (the first by name), as themes are.
- Input must be UTF-8. Line ends and a byte order mark are kept.
- Colours are always opaque in the output.

### Where the output goes

1. **Always** to `<config>/themed/out/<output name>`. Crescent creates `themed/out/` (0700) and is the only writer there.
2. **Also to a target**, only where this computer names one, in `local/themed.toml`:

```toml
# local/themed.toml: never syncs
[themed]
follow = "profile"        # "profile" (default): the default Profile's theme. "space": the active Space's look.

[target.obsidian]
template = "obsidian.css"                          # an output name
path = "~/Notes/.obsidian/snippets/crescent.css"   # absolute, or starting with ~/
```

The template is data and may sync later (tier A); the target is a binding and never does (tier C), as sync-design 2.3 row 13 says.

**The writing rules. Nothing is written outside the config folder or a target the person named.**

- A target path must be absolute after `~` is expanded. It is refused when it lies inside the app bundle, the browser's data folder, or the config folder outside `themed/out/`.
- The parent folder must exist. Crescent never creates a folder outside the config folder.
- A target that is a symbolic link, has a hard link, or is not a regular file is refused (the rule every Crescent write follows, **F** `docs/manual/themes.md`, "Sync your themes").
- **Atomic.** The file is written to a temporary file made exclusively in the destination folder, through its handle, flushed, then renamed over the target, and removed on any failure. This is the method of `user_file_save.h` (**F**), which also avoids `ImportantFileWriter`'s clean-up in a folder that is not ours.
- **Crescent replaces only what it wrote.** It remembers the SHA-256 of what it last wrote to each target (Local State, `crescent.themed.targets.<name>`). A target that exists and does not have that hash (first use over an existing file, or edited since) is not replaced: Settings › Appearance shows "*path* was changed by something else" with **Replace** and **Leave**. Replace keeps the old file once as `<file>.crescent-bak`.
- Unchanged output is not written again (same hash), so other apps' watchers are not woken for nothing.
- Files are 0600 in `themed/out/`. A target keeps the mode it had, or 0644 when new.

### When it runs

On a theme change of the followed look, on an edit of a theme file that changes it, on a change to a template or to `local/themed.toml`, and at startup. Runs are collected for 2 seconds. With `follow = "space"`, switching Space re-renders; that is why it is not the default (open question 4).

After the files are written, the existing `theme-changed` hook runs (**F** `config-folder.md` lists it), so a person's hook can tell another app to reload. Today editing a theme file does not run that hook (**F** `themes.md`: "the choice is the same"). That stays; a new event `themed-written` is added to the hook list and runs after every pass that wrote at least one file.

### Status and tools

- `config-status.json` gains `themed`: each template with `source` (`shipped` or `user`), `ok`, `error`, the output path, and for each target `written`, `reason` (`TARGET_CHANGED`, `TARGET_LINK`, `NO_PARENT`, `REFUSED_PATH`).
- `crescent theme render [--check] [<template>]` prints what would be written and exits 1 on an error. `--check` writes nothing.

### Tests

- `native/core/config/test/theme_template_test.cc`: every placeholder form, mixing against `themecolor::Mix`, errors with positions, limits, CRLF and BOM, a fuzz loop, the hue table, and every shipped template against every shipped theme.
- `themed_smoke.cc` (browser half): same-name override, `themed/out/`, each refusal, the hash rule (a hand-edited target is left), atomicity (a failure injected between write and rename leaves the old file), no write when unchanged, the hook order.
- Live: an Obsidian snippet target in a scratch folder; change the theme; edit the target by hand and see the question.

### Risks

- Other apps reload on every write. The unchanged-hash rule and the 2-second collection limit this.
- A wrong target path could overwrite a file the person cares about. The "only what it wrote" rule and the one-time backup are the guard.
- The hue table for rule themes is a design choice, not the theme's own data.

## A3. SuperBoost

### What Chromium 160 gives us (verified)

| Fact | Where |
| --- | --- |
| `chrome.userScripts` exists: `register`, `update`, `unregister`, `getScripts`, `execute`, `configureWorld`, `getWorldConfigurations`, `resetWorldConfiguration` | **F** `extensions/common/api/user_scripts.webidl` |
| Two worlds: `MAIN` (shared with the page) and `USER_SCRIPT`, which "is exempt from the page's CSP". A script may name a `worldId`; each world has its own `csp` and a `messaging` switch | **F** same file, lines 9 to 15, 74, 133 to 145 |
| It registers JavaScript only. There is no CSS in `RegisteredUserScript` | **F** same file |
| It is gated per extension by the pref `user_scripts_enabled`; `UserScriptManager::SetUserScriptPrefEnabled(id, bool)` sets it | **F** `extensions/browser/user_script_manager.h:47`, `:78`; `user_script_manager.cc:106` |
| Messages from a user-script world arrive as `runtime.onUserScriptMessage` and `onUserScriptConnect` | **F** `extensions/common/api/runtime.json:817`, `:892` |
| Browser code can register dynamic scripts on an extension's loader directly: `ExtensionUserScriptLoader::AddPendingDynamicScriptIDs`, `AddDynamicScripts`, `UpdateDynamicScripts`, `RemoveDynamicScripts`, `ClearDynamicScripts` | **F** `extensions/browser/extension_user_script_loader.h:68` to `:116` |
| A `UserScript` holds `js_scripts` and `css_scripts`, and a content may be inline code (`UserScript::Content::CreateInlineCode`), which the loader handles | **F** `extensions/common/user_script.h:84` to `:99`, `:237`; `extension_user_script_loader.cc:517` |
| Injected CSS may be author or user origin, with a key so it can be removed again (`CSSInjection`, `kAdd`/`kRemove`), through `ScriptExecutor::ExecuteScript` | **F** `extensions/common/mojom/code_injection.mojom:58`, `extensions/browser/script_executor.h:119`, `extensions/renderer/script_injection.cc:426` |
| A component extension is added from a folder in the browser's resources with `ComponentLoader::Add(manifest, directory, skip_allowlist)`; Crescent Blocking is loaded this way | **F** `chromium/patches/0008-…patch` (`component_loader.cc`, `AddCrescentBlockingExtension`) |
| The browser tells Crescent Blocking what to do by writing into its `chrome.storage.local` | **F** `chromium/crescent/content_blocking_mirror.h` |
| Any limit on the number of user-script worlds per extension | **U** not found by search |
| The `sender` field that names the world a user-script message came from | **U** not read |

### Decision: one component extension, scripts registered by the browser

A new built-in extension, **Crescent SuperBoost** (`chromium/crescent/superboost/extension/`: `manifest.json`, `service_worker.js`, `shim.js`, `zap.js`), loaded like Crescent Blocking by `ComponentLoader::AddCrescentSuperBoostExtension()` from `chrome::DIR_RESOURCES/crescent_superboost`, with its own `key` and so a fixed id. Manifest: MV3, `permissions: ["userScripts", "scripting", "storage"]`, `host_permissions: ["http://*/*", "https://*/*"]`, no network code of its own.

The browser, not the extension's service worker, registers the scripts: `chromium/crescent/superboost_service.{h,cc}` reads the boost folders and calls the extension's `ExtensionUserScriptLoader`. Scripts are registered as not persistent and rebuilt from the config folder at every start and every change, so the folder is the only truth.

| What | Registered as |
| --- | --- |
| `style.css`, `zap.css` | one `UserScript` per boost, source `kDynamicContentScript`, inline `css_scripts`, at document start. No flash, not removable by the page, not subject to the page's CSP |
| `script.js` | one `UserScript` per boost, source `kDynamicUserScript`, world `kUserScript` with `worldId` = the boost's id (or `kMain` when the boost asks), at the boost's `run_at`. Before it, in the same world, `shim.js` |
| The theme variables | not registered: inserted per tab by the browser through `ScriptExecutor` as user-origin CSS with the key `crescent-theme`, into tabs that a switched-on boost matches, and replaced when the tab's Space look changes |

Why not the alternatives:

| Alternative | Why not |
| --- | --- |
| The service worker calls `chrome.userScripts.register`, fed through storage (the Crescent Blocking pattern) | No CSS. A second copy of the truth in the extension's script store. The worker must wake before the first page. It stays as the fallback if registering from C++ proves unreliable in the build |
| `chrome.scripting.registerContentScripts` | Takes files inside the extension only; the app bundle is signed and read-only |
| `chrome.scripting.insertCSS` on each navigation | The CSS arrives after the first paint |
| One generated extension per boost | Many extensions in the list, an id per boost, a reload for every edit |
| Blink user style sheets or a renderer patch | A new injection path to carry across every Chromium rebase |

The browser sets `UserScriptManager::SetUserScriptPrefEnabled(<id>, true)` for this extension when it attaches, because the per-extension switch has no UI for a component extension.

### The folder

```
superboosts/mail.google.com/
  boost.toml     optional
  style.css      optional: your CSS
  zap.css        optional: written by Zap, one rule per zapped element
  script.js      optional: runs in the page (code)
```

The folder's name is the boost's id: 1 to 64 of `a-z`, `0-9`, `.` and `-`, starting with a letter or digit. With no `boost.toml`, or one without `sites`, the name is also the site. So the smallest boost is a folder named after a host with a `style.css` in it.

```toml
# superboosts/mail.google.com/boost.toml
v = 1
name = "Compact Gmail"
enabled = true                       # the page-bar switch writes this key

sites = ["mail.google.com"]          # hosts. "*.google.com" covers subdomains. https only unless http = true
paths = ["/mail/*"]                  # optional globs on the path; default: every page
exclude = ["/mail/u/*/popout*"]      # optional
frames = "top"                       # "top" (default) or "all"

run_at = "idle"                      # script.js: "start", "end" or "idle" (default). CSS is always at start
world = "isolated"                   # "isolated" (default: a world of its own) or "main" (the page's own)
permissions = ["tabs.open"]          # chrome.crescent permissions script.js may use (B2)

[command.snooze-monday]              # its own keys
title = "Snooze to Monday"
key = "Mod+Shift+M"                  # optional default; keybindings.toml can change it

[vars]                               # constants: --boost-density in CSS, crescent.vars.density in JS
density = "compact"
```

Rules (`native/core/config/boost_files.{h,cc}`, portable; the browser's reader is `chromium/crescent/superboost_files.{h,cc}`, modelled on `theme_files`):

- At most 200 boosts are read (first by name), 1,024 folder entries looked at. `boost.toml` at most 64 KiB, each CSS file 256 KiB, `script.js` 512 KiB.
- `sites` entries are host patterns only: no scheme, path or port. They become match patterns `https://<host>/*` (and `http://` with `http = true`). `*` alone and a bare top-level domain (`*.com`) are refused.
- `paths` and `exclude` are globs matched against the path (and query) as `include_globs` and `exclude_globs`.
- A mistake inside a file that parses is a warning and that key is ignored. A file that does not parse keeps the boost's last good version while Crescent runs, as themes do. A linked folder or file is read and never written.
- A boost never applies to `chrome://`, `chrome-extension://`, the Web Store, or a private or Guest window in version 1.
- **Commands.** Each `[command.<name>]` becomes the command `boost.<boost id>.<name>`: listed in the command bar while a page the boost matches is in front, bindable in `keybindings.toml`. Running it sends `crescent.onCommand` to the boost's script in the active tab. `key` is a default the person's keybindings override. This needs step 3's user commands and step 5's key triggers.

### CSS is data, JS is code

| File | Class | Locally | From elsewhere (sync, a bundle, git) |
| --- | --- | --- | --- |
| `boost.toml`, `style.css`, `zap.css` with nothing remote | data, tier A | applies when the folder appears | an entry like any other |
| CSS with a remote `url()` or `@import` | code, tier B (sync-design 5.5) | applies; `config check` warns that it loads from a named host | quarantine and approval |
| `script.js` | code, tier B, strictest prompt | **runs only after the person turns on Scripts for that boost, once, in Crescent's window** (below) | quarantine, then the approval prompt of B5 ("Runs inside pages on **mail.google.com** while you are signed in there"); approval turns Scripts on for that content |

**The Scripts switch for a local boost.** Writing a file into the config folder must not be enough to run code inside a signed-in page: a file writer cannot read cookies today, and this would hand it every session. So each boost has a switch, **Scripts**, off at first, in the page-bar popover and in Settings › SuperBoosts. It is kept in the Profile's preferences (`crescent.superboost.scripts.<id>`), outside the config folder, with a hash of the boost's `sites`, `paths`, `exclude`, `frames`, `world` and `permissions`. Edits to `script.js` then run live, which is what an agent iterating needs. A change to any hashed key turns Scripts off again with a line saying why. Only a click sets it: no CLI verb, no `chrome.crescent` method, no file. Safe mode ignores it and runs no boost script. See open question 2.

### Worlds, CSP, and what the script may call

| | `world = "isolated"` (default) | `world = "main"` |
| --- | --- | --- |
| Runs in | a user-script world of its own, id = the boost's id; other boosts and the page cannot see its variables | the page's own JavaScript world |
| Page CSP | does not apply to the script (Chromium's rule for `USER_SCRIPT`) | the script itself is injected; anything it adds to the page (inline scripts, remote scripts) is held to the page's CSP |
| World CSP | Crescent sets `script-src 'self'; object-src 'none'` on each boost world: no `eval`, no remote script | none of its own |
| DOM | full | full |
| `fetch`, XHR | as the page: same origin, the page's cookies, the page's CORS | the same |
| `crescent` object (the shim) | yes | no: messaging is not offered to the page's world. A boost that needs both uses the isolated world and talks to the page through DOM events |
| `chrome.*` | none | none |

The shim (`shim.js`, injected before `script.js`) defines one object:

| Call | What it does | Needs |
| --- | --- | --- |
| `crescent.theme` , `crescent.onThemeChanged(fn)` | the variables of A1 | nothing |
| `crescent.vars` | `[vars]` from `boost.toml` | nothing |
| `crescent.onCommand(fn)` | called with the command's name when one of the boost's commands runs | nothing |
| `crescent.storage.get/set/remove` | a small store for this boost only, 1 MiB, on this computer | nothing |
| `crescent.spaces.list()`, `crescent.tabs.open()`, … | the methods of `chrome.crescent` (B2) | the boost's `permissions`, each granted by the person as for a mod |

The shim sends each call to the extension's service worker with `chrome.runtime.sendMessage` (messaging is switched on for boost worlds, off by default). The worker names the boost by the world the message came from, never by anything in the message, and calls an internal API, `crescentBoosts.call(boostId, method, args)`, that only this extension may use (allowlisted by its hashed id in `_api_features.json`). The browser-side handler checks the Scripts switch and the boost's own permissions before running the same code a mod's call runs. History methods are not offered to boosts in version 1.

### The page-bar switch

A SuperBoost button in the page bar, shown only on a page that some boost matches (as the blocking shield shows only where it applies: `BlockingShieldShownFor`, **F** `content_blocking_site.h`). It is drawn by the page bar (`chromium/crescent/page_bar.cc`, `page_bar_view.h`, **F**), with its rules in a new pure `superboost_policy.h`.

- A click opens a popover: one row per matching boost with a switch (writes `enabled` in that boost's `boost.toml` through a one-key edit, creating the file with a header when there is none), a **Scripts** switch where the boost has a `script.js`, **Zap…**, **Edit CSS…** (opens the folder), and the status line of a boost that did not load.
- A switch is disabled, with the reason, where the file cannot be written (a linked folder, a read-only file, a run that may not change the person's files: `ConfigService::may_change_files()`, **F**).
- Turning a boost off removes its CSS from the open tab at once (the browser removes it by key) and stops its script on the next load; the popover offers **Reload**.
- A command, `superboost.toggle_site`, does the same from the command bar and the CLI.
- `ConfigService` gains `WriteBoostValue(id, path, value, callback)`, which reuses `PrepareWrite` and the same file checks as `WriteValue` (**F** `native/core/config/README.md`, "A write").

### Zap

1. **Zap…** puts the page in picking mode. The browser injects `zap.js` into the tab through `ScriptExecutor`, in the SuperBoost extension's own isolated world. The element under the pointer is outlined; a click picks it; Escape leaves.
2. `zap.js` returns a selector to the browser as the script's result. No page script sees it.
3. The browser appends one rule to `superboosts/<site>/zap.css`, creating the folder and file when needed, and the element disappears at once:

```css
/* zapped 2026-12-13 */
[data-testid="meet-sidebar"] { display: none !important; }
```

How the selector is chosen, in order: a stable `id`; a stable attribute (`data-testid`, `data-test`, `aria-label`, `role` with a name); a chain of classes, at most four levels, skipping classes that look generated (six or more characters mixing cases and digits, or a hash-like suffix). The selector must match exactly the picked element at pick time; **Zap similar** in the picker widens it to the element's siblings of the same shape. A selector is at most 512 bytes, and may contain only what the CSS selector grammar allows: it is serialized by `CSS.escape`, then checked again in the browser before it is written (no `{`, `}`, `;`, `@`, comment or newline), so a hostile page cannot write a rule body.

Zaps are listed in the popover with a remove button each; **Undo** in picking mode removes the last. `zap.css` is Crescent's file: one rule per line pair, rewritten whole on each change, at most 500 rules. A person's own CSS belongs in `style.css`, which Zap never touches.

### Import from Arc

**Not verified, so not promised.** The repository's Arc research records the Boosts dialog and editor bundles inside Arc.app and nothing about where Boosts are stored (**F** `research/arc/desktop.evidence.json`); `plan.json` says "Boost storage (location to be confirmed: profile data or synced store)" and "no automatic execution of imported JavaScript" (**F** `importMap`). `native/core/arc_import*` and `chromium/crescent/arc_import.cc` read no Boost (**F**, by search).

So the PR has two halves:

1. A read-only research step on an Arc data folder (the owner's permission is needed to read it): where Boosts live, their format, and whether Zaps are stored as selectors. The result goes into `research/arc/` as the other evidence files do.
2. If they can be read: each Arc Boost becomes `superboosts/<host>/` with its CSS in `style.css`, its Zaps in `zap.css`, its colour and font choices written as CSS, and its JavaScript copied to `script.js` with Scripts **off**. The import review lists them ("3 Boosts, 1 with a script that stays off until you turn it on"). Nothing is imported in place; Arc's files are only read.

If Arc keeps Boosts only in its cloud store, there is nothing to import and the manual says so.

### Tests

- `native/core/config/test/boost_files_test.cc`: ids, every key and limit, host patterns and the refused ones, globs, the remote-CSS classifier (every `url()` and `@import` form, comments, escapes), the hashed keys of the Scripts switch, command names, the shipped example.
- `superboost_smoke.cc`: folders through the browser's startup; the registered scripts for each boost (patterns, world, run-at); last good version; the switch writes one key and keeps comments; refused writes.
- `superboost_inject_smoke` (a browser test with a local HTTPS test server): CSS present at first paint; a page with a strict CSP still gets CSS and an isolated-world script; a main-world script's inline injection is blocked by that CSP; two boosts cannot read each other's globals; the shim is absent in the main world; a script does not run with Scripts off; turning a boost off removes its CSS without a reload; no variable on a page without a boost.
- `zap_smoke`: selector choice on fixture pages, hostile ids and class names, the write check.
- Live, in a `.dev` copy with its own `--user-data-dir` and `CRESCENT_CONFIG_DIR`: a real site, an agent editing `style.css` while the page is open, Zap, the switch, a command key.

### Risks

- **Registering from C++.** `AddDynamicScripts` is written for the scripting API's callers. If it resists (script ids, the persistent-store helper), fall back to the worker calling `chrome.userScripts.register` for JS and the browser inserting CSS at commit. The PR starts with a spike of exactly this.
- **Restored tabs** may commit before the boosts are registered. After the first registration the browser applies CSS to already-loaded matching tabs through `ScriptExecutor`.
- **A script inside a signed-in page can do anything the person can do there.** That is the feature and the danger (Arc's CVE-2024-45489 was Boost JS arriving from the cloud, **F** `plan.json` sources). Hence the Scripts switch, the trust path, no standing trust, and no boost scripts in safe mode.
- **A page can fight a boost** (rebuild the DOM, override styles with `!important`). Zap uses `!important`; the rest is the author's job.
- Chromium may change the user-scripts gate again (it moved from developer mode to a per-extension switch). Re-check at every rebase, with the MV2 note already in the patch.

---

# Part B. Step 7

## B1. Mods

A mod is an ordinary MV3 extension with one extra manifest key. There is no new plugin framework: everything a mod can do is an extension API, and what Crescent adds is `chrome.crescent`, three slots, and a way to load a folder safely.

### The manifest

```json
{
  "manifest_version": 3,
  "name": "Pomodoro",
  "version": "0.1.0",
  "description": "A timer in a side panel that switches you to your Focus Space.",
  "permissions": ["crescent", "sidePanel", "storage", "alarms"],
  "side_panel": { "default_path": "panel.html" },
  "background": { "service_worker": "worker.js" },

  "crescent": {
    "v": 1,
    "id": "alex.pomodoro",
    "kinds": ["panel", "sidebar_widget"],
    "entries": {
      "panel":          { "title": "Pomodoro", "icon": "icons/timer.svg" },
      "sidebar_widget": [{ "id": "timer", "title": "Pomodoro", "on_click": "panel" }],
      "start_page":     { "path": "start.html" },
      "page":           [{ "id": "stats", "path": "stats.html", "title": "Focus stats" }]
    },
    "permissions": ["spaces.read", "spaces.switch", "widgets"],
    "optional_permissions": ["history.visited"],
    "history_hosts": []
  }
}
```

| Key | Meaning |
| --- | --- |
| `v` | 1. A later number this build does not know: the mod is listed as "needs a newer Crescent" and not loaded |
| `id` | `<user>.<name>`; each part 1 to 32 of `a-z`, `0-9`, `-`, starting with a letter or digit. `crescent.*` is reserved for mods that ship with Crescent. It must equal the folder's name |
| `kinds` | which slots it fills: `panel`, `sidebar_widget`, `start_page`, `page`. Each kind named needs its entry |
| `entries.panel` | Crescent's title and icon for the panel. The page itself is MV3's own `side_panel.default_path`, with the `sidePanel` permission: Chromium's side panel does the showing |
| `entries.sidebar_widget` | one or more widgets, each a line of text in the sidebar that the mod's worker fills (B3). No HTML |
| `entries.start_page` | a page of the mod that can be chosen as the start page (B4) |
| `entries.page` | pages of the mod that can be opened and pinned |
| `permissions` | `chrome.crescent` permissions asked for when the mod is turned on (B2) |
| `optional_permissions` | asked for at first use, by Crescent's own prompt |
| `history_hosts` | the sites whose history the mod may ask about (B2) |

A mod may not use, in version 1: `chrome_url_overrides` (the start page slot and its schedule decide, not the manifest), `externally_connectable`, `nativeMessaging`, `debugger`, `update_url`, `key`, `oauth2`, remote code of any kind. `crescent mods validate` refuses them and the loader does not load a mod that has them.

### Where mods live and how they load

**`mods/<id>/` holds what the person has; what runs is a copy Crescent made of it.**

1. `chromium/crescent/mods_service.{h,cc}` (one per Profile) lists `mods/` through the config service's watcher: at most 64 mods, 2,000 files and 20 MiB each. A hidden file is passed over. A symbolic link, a hard link, `node_modules`, or a native binary makes the mod "can't be loaded", with the reason.
2. For a mod that is switched on, it builds the **code item** of B5 (every file's SHA-256, the permission set) and copies the files to `<Profile>/Crescent Mods/<id>/<content hash>/`. It writes one generated key into the copy's manifest: `"key"`, a value derived from the mod's id, so the extension id is the same on every computer and does not change when files do. (**U**: that Chromium accepts an arbitrary base64 value as an unpacked extension's `key`; the PR's first test. Without it the id would follow the staged path, and a mod's storage would be lost at every edit.)
3. It loads the copy with `extensions::UnpackedInstaller` (**F** `chrome/browser/extensions/unpacked_installer.h`, `Create`, `Load`, `set_completion_callback`), so the location is `kUnpacked`.
4. **No developer mode.** Chromium 160 disables an unpacked extension while developer mode is off: `ExtensionManagement::IsAllowedByUnpackedDeveloperModePolicy` returns the developer-mode pref for `kUnpacked` (**F** `chrome/browser/extensions/extension_management.cc:454`), giving `DISABLE_UNSUPPORTED_DEVELOPER_EXTENSION` (**F** `standard_management_policy_provider.cc:280`). The patch adds one line there: an extension whose path is inside this Profile's `Crescent Mods/` folder is allowed (`crescent::IsStagedMod(extension)`). Only Crescent writes that folder, so the exception cannot be reached by loading an arbitrary folder from `chrome://extensions`.
5. **Live reload.** When a switched-on local mod's files change, they are read 1 second after the last change, staged again and reloaded, **while the permission set is the same**. If it grew (any new entry in the permission set: an MV3 permission, a host permission, a content-script match, a `chrome.crescent` permission, a `history_hosts` entry, and each of these when it is only optional), the mod is switched off and Settings says "*name* asks for more: …". The old staged copy is removed after the new one loads; three are kept at most.
6. A mod that is switched off is not staged and not loaded. Removing the folder unloads it and removes its staged copies; its extension storage goes with it. (It was to be kept for 30 days in case the folder comes back; nothing keeps it.)

Why a copy: what runs is exactly what was hashed when the person agreed, so approval by content hash (B5) means something; links and stray files never reach the extension system; and the developer-mode exception is tied to a folder nothing else can write.

### Installed switched off; turned on in Settings

- A folder that appears in `mods/` is **listed and off**. Nothing of it is parsed beyond its manifest.
- **Settings › Mods** (a new page in the native Settings window, `chromium/crescent/settings_view.cc`, **F**; its rules in a pure `mods_policy.h`): each mod with its name, id, kinds, where it came from, and a switch. The switch is **per Profile**, as extensions are (open question 5).
- Turning one on shows Crescent's own prompt:

```
Turn on “Pomodoro”?
alex.pomodoro · written on this computer · 6 files

It can:
  • See the names of your Spaces
  • Switch between your Spaces
  • Show a line in your sidebar
  • Open a side panel
It asks later, when it needs to:
  • See which pages on a site you choose you have visited

                                      [ Cancel ]   [ Turn on ]
```

  The first list is the mod's `chrome.crescent` permissions (B2's sentences) followed by Chromium's own permission messages for its MV3 permissions and hosts (`PermissionsData::GetPermissionMessages`, **U** name not read), so one prompt shows everything.
- Only this click turns a mod on. There is no `crescent mods enable`, no `chrome.crescent` method and no file that does it. The state is in the Profile's preferences (`crescent.mods.<id>`: `{on, grant: <hash of the permission set>, staged: <content hash>}`), never in the config folder, and never synced (sync-design 2.3 row 2: "enabled state **D**").
- Turning a mod on offers its slots: "Add Pomodoro's timer to the sidebar?" writes `[widget.<id>]` into `layout.toml`; a `start_page` mod is offered in the schedule. A mod never places itself.
- Mods do not run in private or Guest windows. Safe mode loads none.

### `crescent mods validate`

`crescent mods validate <folder> [--json]` runs the loader's own checks from the portable library (`native/core/config/mod_manifest.{h,cc}`), so the tool and the browser cannot disagree. Exit 1 on any error.

| Check | Error |
| --- | --- |
| `manifest.json` parses, `manifest_version` is 3 | `MANIFEST` |
| `crescent.v`, `id` shape, id equals folder name, not `crescent.*` | `ID` |
| every kind has its entry; every entry's file exists; `panel` has `side_panel.default_path` and `sidePanel` | `ENTRY` |
| every `chrome.crescent` permission is known; `"crescent"` is in `permissions` | `PERMISSION` |
| none of the refused keys; no remote script or `eval` allowed by its CSP | `REFUSED_KEY` |
| no links, no `node_modules`, no binaries, size and count limits | `FILES` |
| `history_hosts` are hosts, not `*`; with history, the limits of B2 | `HISTORY` |

Other verbs: `crescent mods list --json` (id, state, kinds, origin, problems), `crescent mods new <id> --kind panel` (a working skeleton with `crescent-theme.js`), `crescent mods add <git url | folder | file>` (into quarantine, B5), `crescent mods update <id>`, `crescent mods remove <id> --yes` (moves the folder to `config-backups/`; the mod's saved data goes for good, so without `--yes` it only says so).

### Tests

- `native/core/config/test/mod_manifest_test.cc`: every key, id rules, each refusal, the permission-set extraction and its ordering, the validate report word for word.
- `mods_smoke.cc`: a config folder's mods through startup: listed and off; staged copy equals the folder minus what is left out; the generated key gives the same id twice; live restage; a grown permission set switches off; a removed folder unloads.
- A browser test: a staged mod loads with developer mode off; the same folder loaded from `chrome://extensions` with developer mode off stays disabled; `chrome.crescent` is undefined in an unpacked extension that is not a mod.
- Live: `crescent mods new alex.hello --kind panel`, turn it on, edit a file, watch it reload.

### Risks

- The patch to `extension_management.cc` and the `key` assumption are the two places this depends on Chromium's internals. Both have a test that fails loudly.
- Chromium's own extensions page lists mods, where a person could toggle or remove one. Crescent's state follows the extension registry (an observer), so the two cannot disagree for long; a mod turned on there without Crescent's grant is turned off again.
- Staging doubles disk use for big mods. The limits keep it small.

## B2. `chrome.crescent`, version 1

### How it is built

One API permission, `crescent`, makes the namespaces exist; the fine-grained permissions live in the mod's `crescent` key and are checked by Crescent in every call.

| Piece | File | Note |
| --- | --- | --- |
| Permission id `kCrescent` | `extensions/common/mojom/api_permission_id.mojom` (the last entry today is `kMimeTypesHandlerPdf = 275`, **F**) | one line; a conflict at each rebase when upstream appends |
| Its name | `chrome/common/extensions/permissions/chrome_api_permissions.cc` (**F**, the table with `{APIPermissionID::kSidePanel, "sidePanel"}`) | |
| Its message | `chrome/common/extensions/permissions/chrome_permission_message_rules.cc` (**F** exists) and a string in `chrome/app/generated_resources.grd` | "Work with your Spaces, pins and pages in Crescent" |
| Who may have it | `chrome/common/extensions/api/_permission_features.json`: `{"channel":"stable","extension_types":["extension"],"min_manifest_version":3,"location":"unpacked"}`, and a second entry `"location":"component"` allowlisting Crescent SuperBoost | `location` accepts `component`, `external_component`, `policy`, `unpacked` (**F** `_features.md:265`) |
| The namespaces | `chrome/common/extensions/api/_api_features.json`: `"crescent.theme"`, `"crescent.spaces"`, `"crescent.tabs"`, `"crescent.pins"`, `"crescent.folders"`, `"crescent.widgets"`, `"crescent.pages"`, `"crescent.history"`, each `{"dependencies":["permission:crescent"],"contexts":["privileged_extension"]}` | the shape `sidePanel` has (**F** line 732) |
| The manifest key | `chrome/common/extensions/api/_manifest_features.json` (`"crescent"`), a handler registered in `chrome/common/extensions/chrome_manifest_handlers.cc` (**F** exists), implemented in `chromium/crescent/mod_manifest_handler.{h,cc}` over the portable parser | without it Chromium warns "unrecognized manifest key" |
| Schemas | `chrome/common/extensions/api/crescent_theme.json`, `crescent_spaces.json`, … added to `schema_sources_` in `api_sources.gni` (**F** lists `side_panel.idl`, `reading_list.webidl`), each with `"compiler_options": {"implemented_in": "crescent/mod_api_<name>.h"}` (**F** the option exists: `extensions/common/api/events.json:10`) | keeps the handlers in the overlay |
| Handlers | `chromium/crescent/mod_api_theme.{h,cc}`, `mod_api_spaces.{h,cc}`, `mod_api_tabs.{h,cc}`, `mod_api_pins.{h,cc}`, `mod_api_widgets.{h,cc}`, `mod_api_pages.{h,cc}`, `mod_api_history.{h,cc}`: `ExtensionFunction` subclasses (`DECLARE_EXTENSION_FUNCTION`, **F** `extensions/browser/extension_function.h:105`) | each calls the same Crescent functions the UI calls |
| The permission check | `chromium/crescent/mod_api_permissions.h` (pure): one table of every permission string, its sentence, whether it may be optional. `ModApiGate::Check(function, "spaces.read")` runs first in every handler | the portable validator reads the same table |
| Events | `chromium/crescent/mod_api_events.{h,cc}`: observes Spaces, the theme and widget clicks, and sends through `extensions::EventRouter` (**F** `extensions/browser/event_router.h`) only to mods that hold the permission | |
| Histogram values | `extensions/browser/extension_function_histogram_value.h` and `extension_event_histogram_value.h` want one value per function and event. To avoid a conflict in two append-only enums at every rebase, use `UNKNOWN` | **U**: that nothing checks against `UNKNOWN` at run time. If something does, append real values and accept the rebase cost |

All upstream edits belong to patch `0008-browser-services-and-features.patch` ("Extensions, …", **F** `chromium/patches/README.md`).

**Who may call.** The gate allows a call only from (a) a staged mod that is switched on in this Profile, or (b) Crescent SuperBoost on behalf of a boost. An unpacked extension loaded by hand from `chrome://extensions` gets `chrome.crescent` defined and every call refused with "Add this extension as a mod: put it in mods/". This keeps the one prompt, the one switch and the one trust path (open question 6).

**Actor.** Every change a mod makes enters the command layer as a `script` actor (**F** `native/core/command/README.md`: `user`, `import`, `sync`, `script`; `agent` reserved), with the mod's id as the name, so it shows in undo as "Pomodoro" and the grant table is the same one the CLI uses. The mod's granted permissions are its grants.

### The surface

Ids are strings. A Space id is the registry's own (**F** `SwitchSpace(browser, std::string_view id)`, `workspace_commands.h:384`). Tab and window ids are Chromium's, so `chrome.tabs` and `chrome.crescent.tabs` speak of the same tab.

| Method or event | Returns or does | Permission | Sentence in the prompt |
| --- | --- | --- | --- |
| `theme.get()` | `{version, scheme, variables}` (A1) | none beyond `crescent` | (none) |
| `theme.onChanged` | nothing: no argument. It says that the look of at least one of the extension's pages (or of its service worker) may have changed; each listener calls `theme.get()` and gets the look of its own page. One event reaches every page of an extension, and its pages can be in differently themed Spaces, also within one window, so no single object would be right for all of them. At most one event for one change | none | |
| `spaces.list()` | `[{id, name, icon, profile}]` | `spaces.read` | See the names of your Spaces |
| `spaces.getActive(windowId?)` | the active Space's id, or no value. Only for a regular window of the Profile: a Private or Guest window is never named, and never changes the answer or an event. With no id, the regular window used last. A draft Space (the panel that makes one) is the Space the window showed before; when that Space was deleted meanwhile, there is no value | `spaces.read` | |
| `spaces.onChanged`, `spaces.onActiveChanged` | the list; `{windowId, spaceId}`, `spaceId` empty for a window that is in none now | `spaces.read` | |
| `tabs.list({space?, windowId?})` | `[{tabId, windowId, spaceId, pinned, folderId, split}]`. No address or title: those come from `chrome.tabs` under Chromium's own `tabs` permission and its own warning | `tabs.read` | See which tabs are in which Space |
| `tabs.getSpace(tabId)` | the Space's id | `tabs.read` | |
| `pins.list({space?})` | `[{id, title, url, spaceId, folderId, favorite}]` | `pins.read` | See your pins and Favorites, with their addresses |
| `folders.list({space?})` | `[{id, name, spaceId, parentId}]` | `folders.read` | See the names of your folders |
| `tabs.open({url, space?, active?})` | opens an `http` or `https` address; returns the tab id | `tabs.open` | Open pages |
| `pins.add({tabId, folder?})` | pins an open tab, as Cmd+D would, into the folder named | `pins.write` | Pin tabs |
| `spaces.switch(id, windowId?)` | switches the window's Space | `spaces.switch` | Switch between your Spaces |
| `widgets.set(id, {text, badge?, tooltip?, tone?})` | fills one of the mod's own widgets (B3) | `widgets` | Show a line in your sidebar |
| `widgets.onClicked` | `{id}` | `widgets` | |
| `pages.list()` | `[{name, title, sections: [{id, kind}]}]`, only sections of kind `mod` that name this mod | `pages` | Fill sections of your pages |
| `pages.setSection(page, section, data)` | gives a `mod` section its data (B4's shape) | `pages` | |
| `pages.onShown` | `{page}`: a page with one of the mod's sections was opened; refresh | `pages` | |
| `history.visited({urls})` | `[bool]`, at most 200 addresses, each on one of the mod's `history_hosts` | `history.visited`, optional only | See which pages on **youtube.com** you have visited |
| `history.search({host, text?, since?, max?})` | `[{url, title, lastVisit}]`, at most 100, `host` among `history_hosts` | `history.search`, optional only | See the pages on **youtube.com** you have visited, with their titles |

Not in version 1, on purpose: closing or deleting anything, moving or renaming pins and folders, hiding a Space (use case 2's example asks for `spaces.hide`; it comes when Modes do), page content, downloads, anything about Profiles, sync or the account, and command-bar entries (step 3's providers cover those). Issue #280 lists closing, deleting and Profile verbs as "off until the user grants them"; here they do not exist yet.

**Refusals.** A refused call fails with an error whose text is the contract: `CODE: sentence`, and for a missing permission `PERMISSION(spaces.read): sentence`, read by `^([A-Z_]+)(?:\(([a-z.]+)\))?: ` (`kModApiRefusalPattern`, `native/core/config/mod_api_gate.h`). The sentence is for a person and may change; the code and the permission do not. A call from a mod that is not switched on, or in a private window, fails with `NOT_AVAILABLE`. An extension that is not a mod gets `NOT_AVAILABLE: Add this extension as a mod: put it in mods/`. The browser keeps the last 10 refusals of each mod (method, code, permission, time) in memory (`ModApiGate::RecentRefusals`, `native/core/config/mod_api_refusals.h`). **They are not in `config-status.json` yet:** the status document has no `mods` section today (row 14 writes the list of mods, with their state, and adds `mods[].refused` from these records, so an agent can read why). Until then a refusal is only told to its caller.

### History

The owner's rule: history-derived data never leaves the computer.

- **Local.** The handlers read `history::HistoryService` of the mod's Profile (`QueryURL`, `QueryHistory`, **F** `components/history/core/browser/history_service.h:306`, `:341`), on this computer. Nothing is cached outside the Profile, nothing goes into a sync record, a hook or an event.
- **Scoped to sites.** A mod names `history_hosts`. `*` is refused in version 1. The prompt names the sites.
- **Optional only, asked at first use**, in Crescent's own window, never at turn-on:

```
“Cheeky Pint” wants to see which pages on youtube.com you have visited.

It gets this from this computer only. Crescent does not send it anywhere,
but a mod is a program: Crescent cannot promise what a mod does with
what it reads.
                                   [ Don't allow ]   [ Allow ]
```

- **Kept away from the network as far as an extension can be.** A mod that names `history_hosts` may not have host permissions, content scripts, `tabs.open`, `pins.write`, `webRequest` or `declarativeNetRequest`, and its staged manifest gets `content_security_policy.extension_pages` of `default-src 'self'; connect-src 'none'; img-src 'self' data:; frame-src 'none'; form-action 'none'`. `validate` reports the combination.
- **This narrows the channel; it does not close it.** An extension can still navigate a tab it creates (`chrome.tabs.create` needs no permission). The prompt therefore says what it says, and the design steers the common need elsewhere: the built-in `unwatched` section (B4) answers "what have I not seen yet" inside the browser, with no mod reading history at all. See open question 7.
- Clearing browsing history removes nothing a mod already read. The manual says so.

### Tests

- `mod_api_permissions_smoke.cc` (pure): the table, every sentence, optional rules, the history combination rule.
- API browser tests, one per namespace, in the style of `side_panel_apitest.cc` (**F**): each method with and without its permission; events reach only holders; ids agree with `chrome.tabs`; `tabs.open` refuses `javascript:`, `file:`, `chrome:`; `pins.add` lands where Cmd+D would; history is refused outside `history_hosts`, over the limits, and in a private window.
- A test that an unpacked extension that is not a mod is refused, and that a mod is refused after it is switched off.
- Live: the Pomodoro example end to end; undo shows the mod's name.

### Risks

- Three upstream files gain a line that upstream also appends to (the permission enum, the permission table, the features files). One small conflict per rebase.
- The API is a promise. Version 1 is small on purpose; each method added later is cheap, each one removed is a break.
- `tabs.read` plus Chromium's `tabs` gives a mod every address in every Space. The prompt shows both lines.

## B3. Slots

A slot is a place in Crescent's window a mod or a script may fill. The person decides what sits in a slot; a mod only offers.

### Side panel

- The slot is Chromium's own side panel, which Crescent's window layout already makes room for on either side of the sidebar (**F** `0006-…patch`, `browser_view_tabbed_layout_impl.cc`, "with the sidebar on the right it is the side panel's far limit"). Extension panels are Chromium's `ExtensionSidePanelManager` and `ExtensionSidePanelCoordinator` (**F** `chrome/browser/ui/extensions/`).
- Today nothing opens it: "this build has no menu entry to open one" (**F** `docs/implementation-status.md:1644`). This step adds the ways in, in `chromium/crescent/mod_panels.{h,cc}` with rules in `mod_panels_policy.h`:
  - a command per switched-on panel mod, `mods.panel.<id>` ("Pomodoro panel"), in the command bar and bindable;
  - `mods.panel.close` and `mods.panel.toggle_last`;
  - they call `SidePanelUI::Toggle(SidePanelEntryKey(SidePanelEntryId::kExtension, <extension id>), …)` (**F** `chrome/browser/ui/side_panel/side_panel_ui.h:72`).
- `layout.toml` holds where it sits, as data:

```toml
[panel.alex-pomodoro]
mod = "alex.pomodoro"
side = "right"            # "left" or "right" of the page
key = "Mod+Shift+P"       # optional default
```

- One panel shows at a time in a window (Chromium's model). The panel keeps Chromium's header (title, close). Its colours come from `chrome.crescent.theme`.
- A panel entry whose mod is missing or off is inert, with the reason in Settings ("Pomodoro panel is on Mac mini. **Install here…**", sync-design 2.2).

### Sidebar widget

- The slot is native: a column of one-line rows under Favorites and above the tabs, built in step 5 for script widgets. This step gives it a second source. If step 5 did not separate source from view, this PR does: `chromium/crescent/sidebar_widgets.{h,cc}` (the view, in the vertical strip's top container, **F** `0006-…patch` patches `vertical_tab_strip_top_container.cc`) and a `WidgetSource` interface with two implementations, `ScriptWidgetSource` (step 5) and `ModWidgetSource` (here).
- A widget is data, never HTML: `text` (80 characters), `badge` (4), `tooltip` (200), `tone` (`normal`, `accent`, `warn`). Text is drawn as plain text with the limits and character rules theme names have (no control or invisible characters, **F** `native/core/config/README.md`, "Theme folders").
- `layout.toml` places it:

```toml
[widget.timer]
source = "mod:alex.pomodoro/timer"     # or step 5's: run = "scripts/prs", every = "5m"
after = "prs"
```

- A click runs what the mod's entry says: `"panel"` opens its panel, `{"open": "https://…"}` opens a page, `"event"` sends `widgets.onClicked`.
- A mod's worker may sleep; the last text stays on screen. A widget whose mod is off shows nothing and takes no room.

### Start page

- A new tab's address is decided in one place: `NewTabURLDetails::ForProfile`, which today returns `kStartPageBlankURL` (**F** `0008-…patch`, `chrome/browser/search/search.cc`). It will ask `crescent::StartPageUrlFor(profile)`, which answers from the schedule (B4): one of your own pages, a mod's `start_page` entry, or the empty page.
- A mod's start page is its own extension page. So that the command bar, an emptied window and Chromium's new-tab checks treat it as a new tab page, `IsNewTabPageURL` (**F** `start_page.h`) also accepts an address that `StartPageRegistry` (a small process-wide set, kept by `mods_service`) lists.
- A private or Guest window always gets the empty page. A policy's or an extension's own new-tab override still wins before any of this, as today (**F** the comment in `search.cc`); a mod may not declare one.

### Tests

- `mod_panels_policy` and `sidebar_widgets_policy` cases in the pure smokes: command names, inert entries, text limits, click actions.
- Browser tests: the command opens and closes the panel with the sidebar on either side; a widget row appears, updates and clears; a new tab goes where the schedule says, and to the empty page in a private window.
- Live: the Pomodoro mod with both slots; a mod start page; typing on it opens the command bar.

### Risks

- The side panel was laid out and clipped for Crescent's sidebar but has never been opened by a person in this build. Expect layout fixes (page bar, split views, the floating sidebar) in the PR.
- Chromium may add its own entries to the side panel (reading list, bookmarks). They stay unreachable unless Crescent adds a command for them; that is a separate decision.

## B4. Your own pages

A page is an information sheet made of sections. An agent writes it as a folder; Crescent draws it. It can be the start page, a pinned tab, or both.

### `pages/<name>/page.toml`

The folder's name is the page's id (the rule theme ids follow: 1 to 32 of `a-z`, `0-9`, `-`).

```toml
# pages/morning/page.toml
v = 1
title = "Morning"
columns = 2                 # 1 to 3
refresh = "15m"             # default for sections that fetch; at least 5m

[[section]]
id = "pint"
kind = "unwatched"          # the newest items of a feed that are not in your history
title = "Cheeky Pint"
feed = "https://www.youtube.com/@cheekypint"
show = 1                    # 1 to 10

[[section]]
id = "stocks"
kind = "quotes"
symbols = ["AAPL", "NVDA", "TSM"]
source = "script:quotes"    # scripts/quotes prints the section's JSON; or "mod:alex.stocks"

[[section]]
id = "today"
kind = "calendar"
ics = "{secret:CALENDAR_ICS}"   # a private calendar address, kept in the keychain
days = 1

[[section]]
id = "hn"
kind = "feed"
feed = "https://news.ycombinator.com/rss"
show = 5

[[section]]
id = "ci"
kind = "script"
run = "ci-status"           # scripts/ci-status
every = "5m"

[[section]]
id = "note"
kind = "html"
file = "note.html"          # in this folder; static, no scripts

[[section]]
id = "focus"
kind = "mod"
mod = "alex.pomodoro"       # the mod fills it with chrome.crescent.pages.setSection
```

A page syncs as one entry, so `[[section]]` inside it is fine: the keyed-table rule of the sync design is about files edited entry by entry.

| Kind | Source | Network | Reads history | Code |
| --- | --- | --- | --- | --- |
| `unwatched` | a feed, compared with history in the browser | yes: the feed's host | yes, in the browser only | no |
| `quotes` | a script or a mod that returns rows (`symbol`, `price`, `change`); the kind is the layout | whatever the script or mod does | no | the script or mod |
| `calendar` | an `.ics` address | yes: the calendar's host | no | no |
| `feed` | RSS, Atom or JSON Feed | yes: the feed's host | no | no |
| `script` | a program in `scripts/` that prints JSON | whatever the script does | no | yes (step 3's rules and trust) |
| `html` | a file in the page's folder | no | no | no: scripts never run |
| `mod` | `chrome.crescent.pages.setSection` | whatever the mod does | only with the mod's own history permission | the mod |

Limits: 16 pages, 24 sections a page, `page.toml` 64 KiB, an `html` file 256 KiB. A mistake in one section leaves that section out with a warning; the page still draws. A page that does not parse keeps its last good version while Crescent runs.

**Section data**, what a script prints and a mod sets (at most 64 KiB, checked by the portable `page_data` validator):

```json
{ "v": 1, "layout": "list", "updated": "2026-12-13T08:00:00Z",
  "items": [ { "title": "Deploy #412 passed", "subtitle": "main · 4 min ago",
               "url": "https://ci.example.com/412", "badge": "ok", "tone": "normal" } ] }
```

Layouts: `list` (up to 50 items), `table` (`columns`, up to 50 `rows`), `stat` (up to 12 of `label`, `value`, `delta`), `text` (one paragraph, plain). All text is plain and drawn as text. An address must be `http` or `https`.

### How a page is drawn

- **One built-in renderer**, a WebUI page whose files are in `chromium/crescent/pages/` (`page.html`, `page.css`, `page.js`), embedded at build time by `onboarding/embed_resources.py` as the start page's are (**F** `chromium/crescent/BUILD.gn:132`). `chromium/crescent/pages_ui.cc` registers it in `RegisterCrescentWebUIConfigs` (**F** `onboarding_ui.cc:1770`) under two addresses:
  - `chrome://crescent-start/?page=<name>`: as the start page. It stays on the start page's host, so every new-tab check keeps working (**F** the reason given in `start_page_urls.h`).
  - `chrome://crescent-page/<name>`: as an ordinary tab, which can be pinned.
- The page asks `pageReady` and gets `{title, columns, sections: [{id, kind, title, state, data}]}`; `page-section-changed` updates one section. `state` is `ok`, `loading`, `waiting` (for approval or consent), `off` (its mod is off) or `error` with a sentence.
- It paints with the variables of A1 through `ThemeVariablesHandler`.
- Its CSP allows nothing from the network: `connect-src 'none'`, `img-src 'self'`, `script-src 'self'`. Everything a section shows was fetched by the browser and handed over as data.
- **`html` sections** are shown in a sandboxed frame from a separate origin, `chrome-untrusted://crescent-page-html/<page>/<section>`, with `default-src 'none'; style-src 'unsafe-inline'; img-src data:` and no script. The page's folder is never served as a whole.
- **Mod sections are data**, drawn by the renderer in the layouts above. A mod that wants its own interface is a `page` or `start_page` mod: its own extension page, opened as a tab or chosen in the schedule. A mod's frame is never embedded in a page of yours in version 1 (open question 9).
- `chromium/crescent/pages_service.{h,cc}` (per Profile) holds the pages read from the config folder, the section cache, the refresh timers and the fetcher. Sections refresh only while a page is open or was open in the last hour; a closed page costs nothing.
- A page that is missing (its folder is gone, or it is on another computer) draws "Morning isn't on this computer" with the folder's path, and a pin or a schedule entry that names it is kept.

### Pinning a page

- The page's tab has a real address, `chrome://crescent-page/<name>`, and a pin may keep a `chrome` address (**F** `IsSavablePinURL`, `pin_state.h:22`). So Cmd+D, **Pin** in the page's own menu and the command `pages.pin` work as for any tab, in any Space. The pin shows the page's title and icon.
- A phone's pin may hold only `http` or `https` (**F** `InboundPinAddress`, `pin_state.h:37`), and another computer may not have the page. Whether a page pin is sent to the Hub at all today was not checked (**U**: `phone_sync_collect*`). The PR makes page pins stay on the computer they were made on (open question 10).
- "Both": the same page pinned and named in the schedule. They share one section cache.

### `pages.toml`: which page opens when

```toml
# pages.toml
tz = "local"              # "local" (default), or an IANA name such as "Europe/London"
default = ""              # the page when nothing matches; "" is Crescent's own start page

[[open]]
page = "morning"
days = "mon-fri"
from = "06:00"
to = "11:00"

[[open]]
page = "weekend"
days = "sat-sun"

[[open]]
page = "mod:alex.dashboard"     # a mod's start page
days = ["mon", "wed"]
from = "22:00"
to = "02:00"                    # past midnight
on = ["new_tab"]                # "launch", "new_tab"; default both
```

Semantics (`native/core/config/pages_schedule.{h,cc}`, a pure function of the file, a time and a zone):

| Question | Answer |
| --- | --- |
| Time zone | The computer's own, as wall-clock time. `tz` names another zone; an unknown name is a warning and `local` is used |
| `days` | `mon` to `sun`; a range `mon-fri` (may wrap: `fri-mon`); a list; `daily`. Missing means every day |
| `from`, `to` | 24-hour `HH:MM`. `from` is included, `to` is not. Both missing means all day. Only one given: `from` alone runs to midnight, `to` alone starts at midnight |
| Past midnight | `to` earlier than `from` runs into the next day and belongs to the day it starts on: Monday 22:00 to 02:00 covers Tuesday 01:00 |
| Overlaps | The first entry in the file that matches wins. There is no most-specific rule to learn |
| An entry whose page cannot be shown | Skipped (missing, does not parse, a mod that is off or waiting for approval), and the next matching entry is tried |
| Nothing matches | `default`, if it names a page that can be shown; otherwise Crescent's own start page |
| Daylight saving | Wall-clock: an hour that does not exist matches nothing new; an hour that happens twice matches both times |
| When it is asked | Each time a new tab opens, and once at launch. An open tab never changes page because the clock moved |
| Private and Guest windows | Always Crescent's own start page |
| Safe mode | Always Crescent's own start page |

**At launch**, the scheduled page takes the place of the empty page where startup would have shown one. It never adds a tab to a restored session (open question 8).

The owner's format is `[[open]]`. The existing editor cannot change an array of tables (**F** `native/core/config/README.md`: "Refused (`kUnsupported`)… any key inside `[[arrays of tables]]`"), and the sync design syncs keyed tables only. So `[[open]]` entries are hand-written, stay on this computer, and Settings cannot edit them. The reader also accepts `[open.<id>]` tables with the same keys, in file order after the `[[open]]` entries; those are what Settings writes and what step 9 syncs. See open question 3.

### Data sources, network and privacy

**Fetching** (`chromium/crescent/pages_fetch.{h,cc}`):

- Only `https`. No cookies, no credentials, no referrer, a fixed user agent, at most 2 MiB a response, three redirects (each `https`), a 20-second limit. Addresses on the loopback or a private network are refused unless the page is under `local/`.
- Through the Profile's network settings, so its proxy and route rules apply. Requests the browser itself makes are listed in `request_policy.h` (**F** the file exists; **U** its contents were not read), and these are added there.
- A feed address that is not a feed is read once for a `<link rel="alternate">` to one (first 256 KiB), and the answer is remembered. A YouTube `@handle` page may answer with a consent page in some countries; then the section says "Give the channel's feed address" (the `feeds/videos.xml?channel_id=…` form always works).
- **Consent per page.** A page that would fetch is `waiting` until the person allows it once, in the page itself: "Morning loads from youtube.com, news.ycombinator.com and one calendar address. **Allow**". The answer is kept in Local State with the page's id and its set of hosts; a new host asks again. This matters because a page is data and will sync: a page that arrives from another computer must not make this one call out unasked.
- `{secret:NAME}` (step 5) is filled in at fetch time and never shown, logged or put in a status file. A calendar address is a secret by nature.

**History** (`unwatched`):

- Everything happens in the browser process: the feed is fetched, `HistoryService::QueryHistory` is asked once for the feed's host, and each item is matched locally. Only the items left over reach the renderer.
- "Watched" means "its page is in your history". For YouTube the match is by video id across `youtube.com`, `m.youtube.com` and `youtu.be`; elsewhere it is the item's address without its fragment. It cannot tell an episode you finished from one you opened; the manual says so.
- **The fetch never depends on history.** The same feed request is made whatever you have watched, and item pictures are fetched for the first ten items of the feed, not for the unwatched ones, so no server can learn what you have seen.
- The result is not written to disk, not synced, not put in a hook, an event, `config-status.json` or a log. Clearing history changes the section at its next refresh.
- No mod, script or `html` section can read an `unwatched` section's result: sections do not see each other.

**What needs which permission:**

| Section | Asked of the person |
| --- | --- |
| `feed`, `calendar`, `unwatched` | the page's network consent, naming hosts |
| `unwatched` | also, once per Profile: "Let your pages compare feeds with your history on this computer?" |
| `script` | whatever step 3 asks for a script; approval if it came from elsewhere |
| `mod`, `quotes` from a mod | the mod's own switch and permissions |
| `html` | nothing |

### Tests

- `native/core/config/test/pages_test.cc`: `page.toml` (every kind and key, limits, one bad section), section data validation, and the schedule as a table of cases: each row of the semantics above, zones, both daylight-saving edges, wrap-around days, skipped entries, `default`.
- `pages_smoke.cc`: pages through startup; last good version; a missing page; the address for a new tab under a schedule with a faked clock; private windows.
- Browser tests with a local test server: `feed` and `calendar` parse fixtures; no cookie is sent; redirects to `http` are refused; consent gates every fetch; `unwatched` against a seeded history, and the request log is identical with and without history; an `html` section's script does not run; the renderer makes no network request.
- Live: the Morning page of use case 14 in a `.dev` copy, as the start page and as a pin; the clock moved across a boundary.

### Risks

- **Feeds differ.** Version 1 reads RSS 2.0, Atom and JSON Feed, and iCalendar events without recurrence exceptions; a section says plainly when it cannot read its source.
- **A page is quiet network traffic the person may forget.** Refresh only while open, the consent line, and a list in Settings › Pages of what each page loads.
- **`quotes` has no built-in source.** No keyless quote service was verified, so the kind is a layout over a script or a mod (open question 11).
- **Local addresses.** The private-network refusal must be checked after DNS resolution, not on the name.

## B5. The code trust path

This is sync phase 4's trust half, built here because mods and SuperBoost scripts are the first code that can arrive from elsewhere. It follows sync-design 5.2 exactly; this section fixes the details that design left open.

### What counts as code, and what is quarantined

| Kind | The item | Its files |
| --- | --- | --- |
| `mod` | one mod | every file under `mods/<id>/` |
| `boost` | one boost's code | `script.js`, plus `style.css` or `zap.css` when they load something remote, plus `boost.toml` (it holds the sites) |
| `script` | one file in `scripts/` | that file (step 3 and 5 use the same path) |
| `hook` | one hook | that file |

**Quarantine.** Code from sync, a bundle or git is written to `<data folder>/Crescent Sync/incoming/<kind>.<id>/<hash>/`, with an `origin.json` beside it (`{from: "sync" | "bundle" | "git", device?, url?, commit?, file?, at}`). The folder is outside the config folder; the loaders, the staging step, the hook runner and the watcher never look there. Files there are 0600, never executable. At most five versions of an item are kept; 64 MiB in all.

Data that comes with code (a mod's panel entry in `layout.toml`, a boost's `sites`) is not quarantined: it is an ordinary entry, inert until its code is there (sync-design rule 3).

### The content hash

A code item is described by a manifest, and its hash is the SHA-256 of that manifest's canonical JSON (keys sorted, no spaces, UTF-8, as `CJSON` in the sync protocol):

```json
{ "v": 1, "kind": "mod", "id": "alex.pomodoro",
  "files": [ { "path": "manifest.json", "sha256": "9c1f…", "bytes": 912, "exec": false },
             { "path": "panel.html",    "sha256": "51ab…", "bytes": 2210, "exec": false } ],
  "match": null,
  "permissions": { "chrome": ["alarms", "sidePanel", "storage"], "hosts": [],
                   "crescent": ["spaces.read", "spaces.switch", "widgets"],
                   "optional": ["history.visited"], "history_hosts": [] } }
```

- `files`: sorted by path, bytewise. Paths are relative, `/`-separated, valid UTF-8 in NFC, no `..`, no leading dot. A link, a path that differs only by case from another, or a file outside the limits makes the item invalid; it cannot be approved.
- `match`: for a boost, its `sites`, `paths`, `exclude`, `frames`, `world`, `run_at`. Null for the others.
- `permissions`: for a mod, read from its manifest (MV3 permissions, host permissions and content-script matches as separate lists, optional ones too, the `crescent` key); for a boost, its `permissions`; for a script, the `secrets` it declares.
- So any change, to a byte of any file, to the sites a boost runs on, or to a permission, is a new hash. Approval names the hash and nothing else.
- Built by the portable `native/core/config/code_item.{h,cc}` (SHA-256 is already in the library for migrations, **F** `native/core/config/README.md`), so the browser, the CLI and a later phone-free verifier agree.

### The approval prompt

Shown only in Crescent's own window (Settings › Mods, Settings › SuperBoosts, or a notice that leads there), for one item at a time:

```
“Pomodoro” from Mac mini
A mod · written on macOS · 6 files, 14 KB

It asks to:
  • See the names of your Spaces
  • Switch between your Spaces
  • Show a line in your sidebar
  + See which pages on a site you choose you have visited        (new)

  manifest.json            3 lines changed
  worker.js                new file, 42 lines
  [ Show files ]

Signed by Mac mini (device 7Hq2…) · version 4; you approved version 3 on 2 Dec
After this it is on this computer, switched off.

                      [ Not now ]   [ Use on this computer ]
```

- A first version shows whole files; a later one shows the change against the approved version. Permissions that are new are marked.
- For a boost with a script, the header reads "Runs inside pages on **mail.google.com** while you are signed in there", and the button is enabled only after the script has been scrolled to its end (sync-design 5.4).
- From a bundle: "From the file *setup.crescent-bundle* · not signed". From git: "From github.com/alex/pomodoro at 3f9c2ab · not signed".
- **Not now** keeps whatever was approved before running and keeps the new version in quarantine.

**What approval does.** It records `{hash, n, author, origin, approvedAt}` under `<kind>.<id>` in `<data folder>/Crescent Sync/code-trust`, in the sealed store the sync keys use (**F** `chromium/crescent/sync_sealed_store.h`); never synced, never in the config folder. Then it copies the quarantined files into the config folder (`mods/<id>/`, `superboosts/<site>/`, `scripts/<id>`), keeping what was there in `config-backups/`. After that:

- a **mod** is installed and **off**: turning it on is the second, ordinary step (the owner's rule, and sync-design 5.2 point 6);
- a **boost script** and a **script** are on: the approval was about running them.

**Who may approve.** A click in that window. Not the CLI (`crescent mods add` ends with "Open Crescent to approve it"), not a script actor, not a mod, not an agent chat. The prompt is not reachable through the control socket or `chrome.crescent`, and its buttons do not answer to accessibility actions sent by another of Crescent's own automation paths (the page automation of step 4 cannot reach native Settings).

**Signatures.** A sync record carries `author` and `sig` over `"crescent/v2/code" 0x00 ‖ CJSON({vault, key, hash, n})` (sync-design 5.2 point 3). That needs the core's sign-and-verify call (ABI version 2), which belongs to the transport half in step 9. The trust store, the prompt and the origin line are built now with `author` empty for bundles and git; the signature check plugs into the same prompt later. A record whose signature does not verify is never shown as approvable. The counter `n`, revocation and "no standing trust" are as sync-design 5.2 points 7 to 9.

### Local, sync, bundle, git

| | Written on this computer | Sync | Bundle | Git |
| --- | --- | --- | --- | --- |
| How it gets here | a person or their agent writes files in the config folder | a record from one of the person's computers (step 9) | the person opens a `.crescent-bundle` (step 8) | `crescent mods add <url>`, or **Add from git…** in Settings |
| Lands in | `mods/<id>/`, `superboosts/<site>/` | quarantine | quarantine | quarantine: a shallow clone with hooks and submodules off, then `.git` removed |
| Who vouches | nobody; it is the person's own folder | the author computer's signature, checked against the membership chain | nobody | nobody; the address and commit are shown |
| Before it can run | a mod: the turn-on prompt (permissions). A boost script: the Scripts switch | the approval prompt, then for a mod the turn-on prompt | the same | the same |
| What the person sees | permissions | files or the change, permissions, the signer, the version | files, permissions, "not signed" | files, permissions, address and commit |
| Later changes | run live while the permission set (or a boost's hashed keys) is the same; otherwise off again | a new record: a new prompt; **Not now** keeps the old | open the newer bundle: a new prompt | `crescent mods update <id>` fetches into quarantine: a new prompt with the change |
| After the person edits an approved item here | it is local from then on: the trust record no longer matches, and the rules of the first column apply | | | |
| What the CLI, a script or a mod can do | write files, validate, list | nothing | put it in quarantine | put it in quarantine |

The line that matters: **the config folder holds only what the person put there or approved; quarantine holds everything else; nothing moves from one to the other without a click in Crescent's window.** Something copied into `mods/` behind Crescent's back is, by the sync design's threat model, local malware as the same user, which is out of scope; even then it is listed off and needs the turn-on click with its permissions on screen.

### Tests

- `native/core/config/test/code_item_test.cc`: the manifest for each kind, canonical JSON byte for byte against vectors, every invalid tree (links, case collisions, `..`, limits), that each kind of change gives a new hash, the permission and change summaries the prompt shows.
- `code_trust_smoke.cc`: quarantine paths and modes; the store through the sealed store; approval copies exactly the hashed files and backs up what was there; **Not now** changes nothing; an approved mod is off and an approved boost script is on; an edited approved item becomes local.
- A browser test that the watcher, the mod staging and the script registration never read `incoming/`, with a mod planted there.
- A test that no CLI verb, command id or `chrome.crescent` method reaches approval (the list of verbs and methods is searched for it).
- Live: `crescent mods add` from a local git repository; approve; turn on; `mods update` with an added permission.

### Risks

- The prompt is the whole defence against a compromised member device. It has to be readable: plain sentences, changes first, no wall of JSON.
- Review fatigue. There is no "always trust" (sync-design 5.2 point 9); the size limits and the one-item-at-a-time rule keep each prompt small.
- A bundle or a git clone is unsigned. The prompt says so each time.

---

# Pull requests, in order

Each is one PR into `next/v0.2`, branch `v0.2/<topic>`, built and reviewed as `customization-v0.2.md` says, live tested in a `.dev` copy. The manual is updated in the PR that adds the feature. "Needs" lists PRs of this document and earlier steps.

| # | Branch | What | Lines | Needs |
| --- | --- | --- | --- | --- |
| 1 | `v0.2/theme-vars` | `theme_css.h`, `ThemeVariablesHandler`, `theme_vars.js`, `theme.css`; the start page uses it; the names lock; `theme_css_smoke` | 700 | none |
| 2 | `v0.2/theme-templates-core` | Portable `theme_template`: placeholders, `_strip`, `_rgb`, `mix`, the palette for rule themes, the hue table; tests | 900 | none |
| 3 | `v0.2/theme-templates` | The browser half: `themed/`, same-name override, `themed/out/`, `local/themed.toml` targets, atomic writes, the hash rule, status, the `themed-written` hook, `crescent theme render` | 1,300 | 2; steps 1, 5 (`local/`) |
| 4 | `v0.2/superboost-files` | Portable `boost_files`: `boost.toml`, host patterns, globs, the remote-CSS classifier, the hashed keys; tests | 1,000 | none |
| 5 | `v0.2/superboost-css` | Crescent SuperBoost component extension; `superboost_service` registering CSS from C++ (after a spike); theme variables in boosted tabs; last good version; smokes | 1,400 | 1, 4 |
| 6 | `v0.2/superboost-switch` | The page-bar button and popover, `WriteBoostValue`, `superboost.toggle_site`, Settings › SuperBoosts list | 1,100 | 5 |
| 7 | `v0.2/superboost-zap` | Picking mode, selector choice, `zap.css`, undo and the list | 1,000 | 6 |
| 8 | `v0.2/code-items` | Portable `code_item`: the manifest, canonical JSON, the hash, permission sets, change summaries; vectors | 900 | none |
| 9 | `v0.2/code-trust` | Quarantine, the trust store in the sealed store, the approval prompt and file view, `origin.json`; no transport yet except a local folder | 1,400 | 8 |
| 10 | `v0.2/superboost-js` | `script.js`: worlds, world CSP, the shim, `crescentBoosts.call`, boost commands and keys, the Scripts switch, safe mode | 1,400 | 5, 6, 9; steps 3, 5 (commands, keys) |
| 11 | `v0.2/superboost-arc-import` | Research on Arc's Boost storage, then the importer with scripts off. Dropped if Arc's data cannot be read | 800 | 4, 10 |
| 12 | `v0.2/mod-manifest` | Portable `mod_manifest` and the permission table; `crescent mods validate`, `list`, `new` | 1,100 | 8; step 1 |
| 13 | `v0.2/mods-load` | `mods_service`: staging, the generated key, `UnpackedInstaller`, the developer-mode exception, live restage, the registry observer; smokes | 1,400 | 12 |
| 14 | `v0.2/mods-settings` | Settings › Mods, the turn-on prompt, per-Profile state, the approval entry point, `crescent mods add` (git, folder) and `update` into quarantine | 1,400 | 9, 13 |
| 15 | `v0.2/chrome-crescent-base` | The `crescent` permission, features, the manifest handler, the gate, `crescent.theme`, `crescent.spaces` (read and events) | 1,400 | 1, 13 |
| 16 | `v0.2/chrome-crescent-act` | `crescent.tabs`, `crescent.pins`, `crescent.folders`; `tabs.open`, `pins.add`, `spaces.switch`; the command-layer actor | 1,300 | 15; step 4 shares the handlers |
| 17 | `v0.2/mod-panels` | The side panel slot: commands, `[panel.<id>]`, keys, layout fixes | 900 | 14, 15; step 5 (`layout.toml`) |
| 18 | `v0.2/mod-widgets` | `WidgetSource`, `ModWidgetSource`, `crescent.widgets` | 900 | 15; step 5 (widget slot) |
| 19 | `v0.2/pages-core` | Portable `pages`: `page.toml`, section data, `pages.toml`, the schedule function; tests | 1,300 | none |
| 20 | `v0.2/pages-renderer` | `pages_ui`, `pages_service`, both addresses, `html`, `script` and `mod` sections, `crescent.pages`, pinning (kept local) | 1,500 | 1, 15, 19; step 3 (scripts) |
| 21 | `v0.2/pages-start` | The start page slot: `StartPageUrlFor`, the schedule in the browser, mod start pages, `StartPageRegistry`, Settings › Pages | 900 | 14, 20 |
| 22 | `v0.2/pages-network` | The fetcher and its limits, consent, `feed`, `calendar`, `quotes` over a script or mod | 1,400 | 20; step 5 (secrets) |
| 23 | `v0.2/pages-unwatched` | `unwatched`, the history consent, `crescent.history` with `history_hosts` and its prompt and limits | 1,200 | 16, 22 |
| 24 | `v0.2/make-skills` | The skills `crescent-make-boost`, `crescent-make-mod`, `crescent-make-page`; the manual chapters; `crescent agent look` hooks where step 8 has them | 800 | all above; step 1 (skills) |

Notes on the order:

- PRs 8 and 9 sit inside step 6 on purpose. The sync design says the trust half "should land before widgets, providers and SuperBoost JS ship at all, even locally". Step 6 can ship CSS, Zap, the switch, variables and templates without them; only PR 10 waits.
- PRs 1, 2, 4, 8, 12 and 19 are portable or self-contained and can be built in parallel worktrees. The Chromium builds and live tests stay one at a time.
- PR 5 starts with a spike: register one inline CSS script and one user-world script from C++ in a test. If it fails, PR 5 uses the fallback in A3 and says so in its description.
- PR 13 starts with the `key` test. If Chromium refuses the generated key, the design changes to a key pair kept per mod in the Profile, and the PR grows.
- Row 13 notes (what was built, and what rows 14 and 15 rely on):
  - The key test passed: Chromium takes the generated key, and `alex.pomodoro` is `gnkfapckcmdnpimoappaaanlfefgeoff` on every computer. No key pair is kept.
  - A mod loads with developer mode off because the engine has a live record for it, not because of a rule about paths. The record is (the original Profile, the extension id, the exact staged folder, the staged copy's content hash, the mod's generation); it exists from the read-back of the copy until the mod is turned off, changes, is removed or is uninstalled, and every question that matches it exactly is answered yes. Crescent's own management-policy provider asks where Chromium acts (the install check, before any preference is written, and every must-remain-disabled question); the patch's hook is what lets an authorized copy be active with developer mode off, and refuses a staged extension at Chromium's start.
  - The staging folder is closed both ways, by the shape of the path (any component named `Crescent Mods`, for every Profile, before any engine has started). Any extension inside it needs a live record, with developer mode on or off, and an id that Crescent installed. Without one it is refused: Chromium's startup loader (the engine loads a remembered mod again after it has read the copy back), an enable, a link or `..` into the folder, a plain extension put there by hand.
  - The staged copy is read-only (files 0444, folders 0555, no links), and is read back and compared with the approved hash immediately before each load and again after it. A same-user process that changes permissions or files after a load is out of scope: it could change the browser itself.
  - The engine keeps a generation per mod and keys what runs by (mod, staged folder, content hash, generation). One operation at a time runs for a mod, and a load that completes for an older generation is removed and never enabled. Row 14's "turn off" and "turn on" go through the engine, so they start new generations.
  - The engine keeps the extension ids it installed in the Profile (`crescent.mods_installed`). It never loads over, disables or removes an id that is not in that record, and refuses to turn a mod on when Chromium already knows its id. Two packages with the same mod id share an id and its storage by design. Row 14's approval must say "this replaces the mod with the same id" when one is already on. Who published a mod, and whether the same publisher made the next version, is left to rows 9 and 14.

# Open questions for the owner

1. **Folder name: `superboosts/` or `boosts/`?** The sync design says `boosts/<id>/`; the brief and the map say `superboosts/<site>/`.
   *Recommendation:* `superboosts/`, named after the feature. The sync collection stays `boosts`.
2. **Does a SuperBoost script written on this computer run as soon as the file exists, or after one click?**
   *Recommendation:* one click per boost (the Scripts switch), kept outside the config folder, reset when the boost's sites or permissions change. Without it, anything that can write a file can run code inside a signed-in page. Edits to the script still run live, so an agent's loop is not slowed.
3. **`pages.toml`: only `[[open]]`, or keyed tables too?** `[[open]]` cannot be edited by Settings or synced per entry.
   *Recommendation:* read both. `[[open]]` stays hand-written and local; Settings writes `[open.<id>]`, and step 9 syncs those.
4. **Which look do templates follow?** A person with a different look in each Space would have other apps re-themed at every Space switch.
   *Recommendation:* the default Profile's theme; `follow = "space"` for those who want it.
5. **Is a mod turned on per Profile, or once for every Profile?**
   *Recommendation:* per Profile, as extensions are. A mod that reads pins should not reach the Work Profile because it was turned on in Personal.
6. **May an unpacked extension loaded by hand from `chrome://extensions` use `chrome.crescent`?** Issue #280 says "unpacked and user-folder extensions".
   *Recommendation:* no, mods only in version 1. It keeps one prompt and one trust path. The permission name is the same, so widening later is a policy change.
7. **History for mods.** The rule "history-derived data never leaves the computer" holds for Crescent's own code, but Crescent cannot fully stop a mod that was given history from sending it somewhere.
   *Recommendation:* ship history for mods only scoped to named sites (`history_hosts`, no `*`), optional, asked at first use with wording that says this plainly, and barred from being combined with host permissions or `tabs.open`. Or leave it out of version 1 entirely and rely on the built-in `unwatched` section; that is the safer choice if the rule is meant to be absolute.
8. **At launch, does the scheduled page open even when a session is restored?**
   *Recommendation:* no. It replaces the empty page where one would have shown, and never adds a tab.
9. **May a mod draw its own interface inside one of your pages?**
   *Recommendation:* not in version 1. Mod sections are data drawn by Crescent; a mod that wants its own interface is a `page` or `start_page` mod.
10. **Is a pinned page synced as a pin?** The phone cannot open it, and another computer may not have the page.
    *Recommendation:* keep page pins on the computer they were made on, until page sync (step 9) can carry the page with them.
11. **`quotes` and `calendar` sources.** No keyless stock-quote service was verified, and the Mac's own calendar needs a system permission.
    *Recommendation:* in version 1, `quotes` is a layout fed by a script or a mod, and `calendar` reads a private `.ics` address kept as a secret. A built-in quote source and the Mac's calendar come later.
12. **Arc Boost import.** Where Arc keeps Boosts is not in the repository's research.
    *Recommendation:* allow a read-only look at an Arc data folder for PR 11. Import CSS and Zaps; copy scripts with Scripts off; drop the PR if Arc keeps Boosts only in its cloud.
13. **`spaces.hide`**, which use case 2's Pomodoro example asks for, is not in version 1.
    *Recommendation:* add it with Modes (step 5's `modes.toml`), so hiding a Space is one mechanism, not two.

# Not verified

- Omarchy's exact template syntax (taken from the brief; to be checked against commit 8351a14 before PR 2).
- That Chromium accepts an arbitrary base64 `key` for an unpacked extension (PR 13's first test).
- That dynamic scripts can be registered from browser code on a component extension without the scripting API's own bookkeeping (PR 5's spike).
- Any cap on the number of user-script worlds, and the `sender` field naming a message's world.
- That `UNKNOWN` may be used as an extension function's and an event's histogram value.
- The name of the call that lists an extension's permission messages.
- What `request_policy.h` requires of a new browser-made request.
- Whether a pin with a `chrome://` address is sent to the Hub today.
- Arc's Boost storage.
- The `layout.toml` and widget-slot shapes of step 5, which are not on the branch yet; the examples here follow the sync design's `[widget.<id>]` and `[panel.<id>]`.
