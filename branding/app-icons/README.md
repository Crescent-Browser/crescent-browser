# App icons

One list of app icons for the desktop browser, Crescent Mobile for iOS and the future Android app. The same fifteen icons, in the same order, with the same names and meanings, on every platform.

| File | What it is |
|---|---|
| `icons.json` | The list, in shelf order: `id`, `name`, `meaning`, `ios`, `desktopCode`, `androidBackground`, and `default` (Prism only). |
| `masters/<id>.png` | The artwork: 1024 × 1024, opaque, full-bleed square. The only artwork; every platform file is derived from it. |
| `sources/` | The programs that drew the masters (`icon-<id>.swift`, `render-alternate-icons.swift`, `make-icon.swift`). Not run by the build. |
| `derived.lock.json` | sha256 of every master and every derived file. Written by `sync`, never by hand. |

The tool is `tools/app-icons.mjs` (Node, no dependencies).

## Add or change an icon

1. Draw the master and put it at `masters/<id>.png` (1024 × 1024, no alpha channel). Keep the program that drew it in `sources/`.
2. Add or edit its entry in `icons.json`, in the place it should have on the shelf:
   - `id` is lowercase and is the file name; `name` is one word; `meaning` is one plain sentence a user would relate to (ASCII, ends with a full stop, no quotes, `<`, `>` or `&`);
   - `ios` is `Icon<Name>`, and `null` only for the default icon (Prism, the `AppIcon` asset);
   - `desktopCode` is the integer the browser stores in Local State. It is **never reused or changed**: Prism is 1, Mono is 2, and a new icon takes the next number nobody has had (the highest in the file plus one; keep a removed icon's number out of use);
   - `androidBackground` is the adaptive icon's background colour, `#RRGGBB`, the colour of the master's edge.
3. On macOS, run `node tools/app-icons.mjs sync`. Commit everything it changes.

That is all: no other file is edited by hand. `sync` writes:

- **iOS.** `ios/CrescentMobile/Resources/Assets.xcassets/<Asset>.appiconset` (a byte-for-byte copy of the master, plus `Contents.json`) and `<Asset>Preview.imageset` (240 px, the size the shelf uses), `ios/CrescentMobile/UI/AppIconCatalog.swift` (the shelf: names, meanings, previews) and the `ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES` line of `ios/project.yml`. The asset names of icons that already shipped (`AppIcon`, `IconMono`, …) are kept, so people who chose one keep it.
- **Desktop.** `chromium/crescent/app_icons/<id>.png` (512 px: the master inside the macOS plate, 824 of 1024, continuous corners, a transparent margin, no shadow, the same geometry as the Dock icon), `app_icon_catalog.h` (codes, ids, names, meanings, resource names), `app_icons.gni` (the list `BUILD.gn` embeds) and the matching entries of `chromium/crescent/PROVENANCE.json`.
- **Android**, when asked (below).
- `derived.lock.json`.

The images are drawn with CoreGraphics (`tools/app-icons-image.swift`), so `sync` needs macOS. `sync` also removes derived files of an icon the list no longer has.

## Check

`node tools/app-icons.mjs check` runs on any system with Node and no image tools, and runs in `npm test` and in the pull request CI. It fails when:

- a master is missing, is not a 1024 × 1024 opaque PNG, or changed since the last `sync`;
- a derived file is missing, differs from the lock, is the wrong size, or (for the iOS icons) is not a byte copy of its master;
- the generated Swift, C++ header, `.gni`, `Contents.json` files, `project.yml` line or provenance entries differ from what `icons.json` generates;
- an `.appiconset`, `…Preview.imageset`, `masters/*.png` or `app_icons/*.png` exists that `icons.json` does not list.

## Android

There is no Android app yet, so nothing is written for it unless you ask:

```
node tools/app-icons.mjs sync --android-res <the app's res directory>
```

For every icon this writes, into that directory:

- `mipmap-{mdpi,hdpi,xhdpi,xxhdpi,xxxhdpi}/ic_launcher_<id>.png` and `ic_launcher_<id>_round.png`: the legacy launcher icon at 48 dp (48, 72, 96, 144, 192 px), cut to a rounded square and to a circle;
- `mipmap-*/ic_launcher_<id>_foreground.png`: the adaptive foreground layer at 108 dp. **The master scaled to the 72 dp visible area (two thirds of the layer), centred**, transparent around it;
- `mipmap-anydpi-v26/ic_launcher_<id>.xml` and `…_round.xml`: the adaptive icon, its background the colour `ic_launcher_<id>_background`, its foreground the layer above;
- `values/crescent_app_icons.xml`: one `ic_launcher_<id>_background` colour per icon (`androidBackground`), and the arrays `crescent_app_icon_ids`, `crescent_app_icon_names` and `crescent_app_icon_meanings` in shelf order.

The Android app declares one launcher alias per icon, named by `id`, and enables the one the person chose. Once an `android/` project folder exists, `check` demands that these resources are synced into it (the lock records where) and verifies them like the other platforms. After the first `--android-res`, `sync` keeps using that directory, or `android/app/src/main/res`.
