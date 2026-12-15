# Prism applied to Crescent Browser (2026-11-13)

Evidence for the owner-approved design system v0.2 "Prism". Synthetic data
only: the onboarding QA uses a temporary Profile and fake Arc/Chrome folders
built from `fixtures/import`, passed with `--crescent-import-source-root`.

| Path | What it is | Produced by |
| --- | --- | --- |
| `icons/` | App icons (1024, both modes), icns, tiles, favicons, vector logo, overview sheet, and macOS's own rendering of the built bundle icon (`finder-icon-of-built-app.png`) | `node tools/render-prism-icons.mjs` (+ `--install` for the branding patch) |
| `onboarding/step-N-*-{spectrum,mono}.png` | Each of the seven onboarding steps in both modes, captured from the real `chrome://crescent-welcome` in the built browser | `node tools/chromium-onboarding-qa.mjs` |
| `onboarding-qa.json` | The 49 QA checks (DOM state, keyboard, persisted prefs, second launch, import-off path, native crash smoke) | same |
| `native/native-surfaces-*.png` | Painter preview of the native Skia surfaces (command bar panel, facet-split row, hairline, toast, sidebar wash). Not a live UI capture. | `out/Crescent/settings_icon_smoke --write-surfaces=<dir>` |

Live native command bar, toast, sidebar and Settings → Appearance were not
captured: headless runs cannot screenshot native Views, and foreground GUI
automation was out of scope for this pass.
