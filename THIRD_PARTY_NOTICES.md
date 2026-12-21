# Third-party notices

The files in `native/bootstrap` with Chromium Embedded Framework copyright headers,
and its initial CMake/bootstrap structure, derive from CEF's `tests/cefsimple` example.
Their BSD license is retained in `native/bootstrap/CEF-LICENSE.txt` and in source headers.
The downloaded CEF/Chromium runtime is unmodified engine code, pinned in
`tools/cef-runtime.json`; its own license and `CREDITS.html` must accompany any distribution.
The runtime and built bundles are ignored development artifacts, not a release.

The selected production foundation is the full Chromium browser source, pinned in
`tools/chromium-target.json` and downloaded into `.cache/chromium/src`. Chromium's
BSD-style LICENSE and dependency-specific notices remain authoritative; the BSD
license text of the pinned revision is kept in `chromium/LICENSE.chromium`. Prepared
patches preserve existing copyright headers, and the files they modify keep the
licenses described under "Chromium patches" below. Release packaging must include the
generated Chromium credits and all required third-party notices; this short index
does not replace them.

Arc, Dia and Zen research guided the import behavior and the data model; no Arc or Dia
code, resources or binaries and no Zen source code were copied into Crescent, and no Zen
source code or release-note text is kept in `research/zen/` (its files hold structure
summaries, hashes and a link to the upstream release). Observations of the closed-source
Arc and Dia apps are summarized in `plan.html` and `import-plan.html` as written notes;
the ledgers and captures taken from those apps are not part of this repository. Where a
file here describes behavior that was adapted from another project, the file names its
source and keeps that project's notice. Synthetic fixture URLs/titles are public examples,
not the owner's browsing content.

The Arc and Zigzag reference screenshots and clips that the plan describes are not part
of this repository and must not be shipped as Crescent product assets. The CEF sample icon
is not a Crescent asset.

## Chromium patches

The files in `chromium/patches/` are unified diffs against the Chromium revision pinned in
`tools/chromium-target.json`. A patch is a modification of the Chromium files it names, so
**each of those files stays under the license it carries upstream**; the patches add no
license of their own to them. Crescent's own new files that a patch adds are written by the
Crescent authors: `ui/views/crescent_native_tooltip.h` (patch 0006) is under the MIT License,
like the rest of Crescent, and `chrome/browser/ui/tabs/crescent_stash.cc` and `.h` (patch 0004)
carry a BSD-style header ("Copyright 2026 Crescent Authors. Use of this source code is governed
by a BSD-style license that can be found in the LICENSE file"), the LICENSE file being
Chromium's (`chromium/LICENSE.chromium`) once they are in the Chromium tree. The upstream
licenses are:

- **Chromium BSD** (`chromium/LICENSE.chromium`; "Copyright The Chromium Authors", "Use of
  this source code is governed by a BSD-style license that can be found in the LICENSE
  file"). Most files carry it, and so do the files that have no per-file header (the `.grd`
  and `.grdp` string resources, `app-Info.plist` and the icon resources), which fall under the
  repository's `LICENSE`.
- **Blink files with other BSD-style notices.** `third_party/blink/` files that patch 0009
  changes keep their own copyright holders: Google Inc. (3-clause BSD), Apple Inc. (2-clause
  BSD) and Igalia S.L. (2-clause BSD, with Apple). The notices stay at the top of those files,
and their full texts are copied below under [Notices of the Blink files patch 0009
changes](#notices-of-the-blink-files-patch-0009-changes).
- **LGPL-2.0-or-later.** `third_party/blink/renderer/core/clipboard/data_transfer.h`, changed
  by patch 0009, is licensed under the GNU Library General Public License, version 2 or (at
  your option) any later version (Copyright 2001 Peter Kelly, 2001 Tobias Anton, 2006 Samuel
  Weinig, 2003, 2004, 2005, 2006 and 2008 Apple Inc.). Its notice reads: "This library is free software; you can
  redistribute it and/or modify it under the terms of the GNU Library General Public License
  as published by the Free Software Foundation; either version 2 of the License, or (at your
  option) any later version. This library is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
  FOR A PARTICULAR PURPOSE." The full text is in `chromium/LICENSE.LGPL-2.0` (also at
  https://www.gnu.org/licenses/old-licenses/lgpl-2.0.html). The changed file is part of the
  Chromium engine and is distributed with it under that license.

| Patch | Files it modifies | Upstream licenses of those files |
| --- | --- | --- |
| 0001 native vertical tabs | 1 (`chrome/browser/ui/tabs`) | Chromium BSD |
| 0002 brand and data directory | 2 (`chrome/app`) | Chromium BSD; `app-Info.plist` has no per-file header (repository `LICENSE`) |
| 0003 product strings | 3 `.grd`/`.grdp` string resources | Chromium BSD (no per-file header; repository `LICENSE`) |
| 0004 pinned stash lifecycle | 111, plus 2 new Crescent files under a BSD-style header (`chrome/browser`, `components`, `chrome/app`) | Chromium BSD (108 files carry it; 3 resource/plist files have no per-file header) |
| 0005 Prism brand assets | 43 (35 changed, 8 removed; `chrome/app/theme/chromium`: logos and icons), plus 1 new Crescent image | Chromium BSD (resources, no per-file header). The patch replaces Chromium's logos with Crescent's own artwork (MIT) |
| 0006 sidebar and window views | 90, plus 1 new Crescent file under MIT (`chrome/browser/ui`, `ui/views`) | Chromium BSD |
| 0007 macOS shell integration | 16 (`chrome`, `ui`) | Chromium BSD |
| 0008 browser services and features | 67 (`chrome`, `components`, `extensions`, `tools`) | Chromium BSD |
| 0009 engine, media and network | 28 (`content`, `components`, `services`, `third_party/blink`) | 22 Chromium BSD; `context_menu_data.h`, `web_element.h`, `web_element.cc` Google Inc. BSD; `data_transfer.cc` Apple Inc. BSD; `context_menu_controller.cc` Apple Inc. and Igalia S.L. BSD; `data_transfer.h` **LGPL-2.0-or-later** |
| 0010 desktop Hub client | 1 | Chromium BSD |

### Notices of the Blink files patch 0009 changes

Copied unchanged from the top of each file at the pinned Chromium revision
(`96c4a2734b92dc38701c139d3e5a720c44528e91`). Patch 0009 changes these files; the notices
stay in them, and are repeated here because the patch shows only the changed lines.

### `third_party/blink/public/common/context_menu_data/context_menu_data.h`

```text
/*
 * Copyright (C) 2009, 2012 Google Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *     * Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following disclaimer
 * in the documentation and/or other materials provided with the
 * distribution.
 *     * Neither the name of Google Inc. nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
```

### `third_party/blink/public/web/web_element.h`

```text
/*
 * Copyright (C) 2009 Google Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *     * Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following disclaimer
 * in the documentation and/or other materials provided with the
 * distribution.
 *     * Neither the name of Google Inc. nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
```

### `third_party/blink/renderer/core/exported/web_element.cc`

```text
/*
 * Copyright (C) 2009 Google Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *     * Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following disclaimer
 * in the documentation and/or other materials provided with the
 * distribution.
 *     * Neither the name of Google Inc. nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
```

### `third_party/blink/renderer/core/clipboard/data_transfer.cc`

```text
/*
 * Copyright (C) 2006, 2007, 2008 Apple Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE COMPUTER, INC. ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL APPLE COMPUTER, INC. OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
```

### `third_party/blink/renderer/core/page/context_menu_controller.cc`

```text
/*
 * Copyright (C) 2006, 2007 Apple Inc. All rights reserved.
 * Copyright (C) 2010 Igalia S.L
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE COMPUTER, INC. ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL APPLE COMPUTER, INC. OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
```

### `third_party/blink/renderer/core/clipboard/data_transfer.h`

```text
/*
 * Copyright (C) 2001 Peter Kelly (pmk@post.com)
 * Copyright (C) 2001 Tobias Anton (anton@stud.fbi.fh-darmstadt.de)
 * Copyright (C) 2006 Samuel Weinig (sam.weinig@gmail.com)
 * Copyright (C) 2003, 2004, 2005, 2006, 2008 Apple Inc. All rights reserved.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public License
 * along with this library; see the file COPYING.LIB.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 *
 */
```


## Lucide icons (the Snoozed lists and the Welcome screen)

The alarm clock and the alarm clock with a slash that the Snoozed entry of the tab strip and the rows of the All Snoozed lists draw (`chromium/crescent/snooze_icon.h`: `kAlarmClockIcon`, `kAlarmClockOffIcon`) are Lucide's `alarm-clock` and `alarm-clock-off`, redrawn as stroked vector paths from the same geometry. The Welcome screen's route rows, sync-route guide and buttons (`chromium/crescent/onboarding/welcome.html`, one inline sprite) use Lucide's `wifi`, `shield-check`, `laptop`, `monitor`, `refresh-cw`, `copy`, `check`, `bot`, `circle-dashed`, `loader-circle`, `circle-alert` and `network`, copied unchanged from the `lucide-static` package (version 1.88.0). Lucide is licensed under the ISC licence, which must accompany a distribution:

```
ISC License

Copyright (c) 2026 Lucide Icons and Contributors

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```

Two of the Welcome icons, `check` and `monitor`, are derived from the Feather project, whose MIT licence also applies to them:

```
The MIT License (MIT)

Copyright (c) 2013-present Cole Bemis

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Filter lists (the iPhone's ad, tracker and cookie-banner blocking)

Crescent's content-blocking rule lists (`ios/CrescentMobile/Resources/ContentBlocking/ads.json`, `trackers.json`, `cookie-banners.json`) are adapted from EasyList, EasyPrivacy and the EasyList Cookie List by The EasyList authors (https://easylist.to/), used under the Creative Commons Attribution-ShareAlike 4.0 International licence (https://creativecommons.org/licenses/by-sa/4.0/), as permitted by the "3.0 or later" terms at https://easylist.to/pages/licence.html. Changes: converted from Adblock Plus syntax to WebKit content-rule-list JSON; unsupported filters removed; Crescent exceptions appended. **These adapted lists are licensed under CC BY-SA 4.0. They are not covered by Crescent's MIT License.** The licence text (`LICENSE.txt`), the notice (`NOTICE.txt`) and the source versions with their SHA-256 hashes (`manifest.json`) are in that folder; the source lists as fetched are in `ios/Tools/blocklists/sources/`, and the converter (`ios/Tools/blocklists/convert.py`, MIT) is Crescent's own. The decision and its reasoning are in `ios/docs/content-blocking.md`. If a rights holder objects, the source is dropped from `ios/Tools/blocklists/sources.json`, the lists are regenerated and an update is shipped.

## Filter lists (the computer's ad, tracker and cookie-banner blocking)

The computer's built-in blocking extension (`chromium/crescent/content_blocking/extension/`) is made from the same three lists as the iPhone's, by the same credit and under the same licence: `rules-ads.json`, `rules-trackers.json`, `rules-cookie-banners.json` and `hiding-cookie-banners.json`, and `chromium/crescent/content_blocking/regex-refused.txt` (the regular expressions of those filters that Chromium refuses for size, copied from them verbatim), are adapted from EasyList, EasyPrivacy and the EasyList Cookie List by The EasyList authors (https://easylist.to/), used under the Creative Commons Attribution-ShareAlike 4.0 International licence (https://creativecommons.org/licenses/by-sa/4.0/), as permitted by the "3.0 or later" terms at https://easylist.to/pages/licence.html. Changes: converted from Adblock Plus syntax to `declarativeNetRequest` rules (format `chromium-dnr-1`, `docs/plans/filter-list-updates.md`) and to element-hiding data; rules for the same kind of request merged; filters that cannot be expressed removed (popups, redirects, header and query-string changes, scriptlets, procedural selectors, patterns that are not ASCII); Crescent exceptions appended. **These adapted files, and `regex-refused.txt`, are licensed under CC BY-SA 4.0. They are not covered by Crescent's MIT License.** The licence text (`LICENSE.txt`), the notice (`NOTICE.txt`) and the source versions with their SHA-256 hashes and what was dropped (`lists-manifest.json`, `conversion-report.json`) are in that folder; the source lists as fetched are in `ios/Tools/blocklists/sources/`, shared with the iPhone, and the converter (`tools/filter_lists_dnr.py`, MIT) is Crescent's own. The extension's own code (`manifest.json`, `service_worker.js`, the content script) is MIT. The decision and its reasoning are in `docs/plans/content-blocking-desktop.md`. If a rights holder objects, the source is dropped from `ios/Tools/blocklists/sources.json`, the lists are regenerated and an update is shipped.

## Sign-in provider marks

Crescent Browser's Welcome screen uses the same provider marks as the Crescent
Cloud sign-in page. The Apple mark comes from SVGL and the Google mark comes
from Devicon v2.17.0. Their MIT license texts ship in
`chromium/crescent/onboarding/brands/`. The four-square Microsoft mark uses
the colors in Microsoft's published sign-in button guidance. The marks
identify sign-in providers, and trademark rights remain with their owners.

## libwebp (the iPhone's snapshot encoder)

`ios/Packages/CrescentCore/Sources/CWebP/` holds unmodified files of libwebp 1.6.0 (revision `68dd1c3040d500f56fe7ffb754b1813fb64b5887` of https://chromium.googlesource.com/webm/libwebp, the revision Chromium ships), Copyright (c) 2010, Google Inc. It is licensed under the BSD 3-Clause License; the licence (`LICENSE`), the patent grant (`PATENTS`) and the authors (`AUTHORS`) are in that folder, and what is vendored and why is in its `README.crescent.md`. The licence is also listed in the app's Settings › Licences.

## Unicode case folding data

`native/core/config/unicode/CaseFolding.txt` is the unmodified `CaseFolding.txt` of Unicode 17.0.0 (https://www.unicode.org/Public/17.0.0/ucd/CaseFolding.txt), Copyright (c) 1991-2026 Unicode, Inc., under the Unicode License v3. `native/core/config/case_fold.cc`, which the browser and the `crescent` tool compile, is a table generated from it. The copyright and permission notice is in `native/core/config/unicode/LICENSE.txt`.

## Unicode default ignorable data

`native/core/config/unicode/DefaultIgnorable.txt` is the lines of `DerivedCoreProperties.txt` 17.0.0 that give Default_Ignorable_Code_Point, unchanged, with a header (https://www.unicode.org/Public/17.0.0/ucd/DerivedCoreProperties.txt). `native/core/config/default_ignorable_table.h` is a table generated from it. Copyright (c) 1991-2026 Unicode, Inc., under the Unicode License v3; the copyright and permission notice is in `native/core/config/unicode/LICENSE.txt`.

## Unicode normalization data

`native/core/config/unicode/CompositionExclusions.txt` is the unmodified file of Unicode 17.0.0. `native/core/config/unicode/NormalizationData.txt` is the lines of `UnicodeData.txt` 17.0.0 that give a combining class or a canonical decomposition, and `native/core/config/test/normalization_cases.txt` is lines of `NormalizationTest.txt` 17.0.0 without their comments (all from https://www.unicode.org/Public/17.0.0/ucd/). `native/core/config/normalization_table.h` is a table generated from the first two. Copyright (c) 1991-2026 Unicode, Inc., under the Unicode License v3; the copyright and permission notice is in `native/core/config/unicode/LICENSE.txt`.

## Sync-route and import-source marks

The Welcome screen shows each VPN provider it can set up (Tailscale, ZeroTier, WireGuard, Cloudflare for WARP, NetBird), each browser it can import from (Arc, Chrome, Microsoft Edge, Zen, Firefox) and the eight web apps of its Favorites page (Gmail, Google Calendar, Slack, Notion, GitHub, Figma, Spotify, YouTube) with that product's own mark, so a person can recognise it. They are in `chromium/crescent/onboarding/brands/`, were found with Open Brand Assets (https://github.com/lxf82dev/open-brand-assets, `logos.py`), and are used unmodified. The file-by-file source (a commit where the collection has one, otherwise the retrieval URL) and SHA-256 are in `chromium/crescent/PROVENANCE.json`.

| Marks | Collection | Licence of the collection |
| --- | --- | --- |
| Tailscale, ZeroTier, WireGuard, Cloudflare, NetBird, Arc, Zen Browser, Microsoft Edge | theSVG (https://github.com/glincker/thesvg, commit dffdcce695da) | MIT, text in `THESVG-LICENSE.txt` |
| Gmail, Google Calendar, Slack, Notion, GitHub, Figma, Spotify, YouTube (the Favorites page) | theSVG (https://github.com/glincker/thesvg, commit 888443e6a9da; its LICENSE is byte-identical to the one above) | MIT, text in `THESVG-LICENSE.txt` |
| Chrome, Firefox | SVGL (https://github.com/pheralb/svgl) | MIT, text in `SVGL-LICENSE.txt` |
| The five VPN marks of Settings (`chromium/crescent/settings_brands/vpn-*.png`) | The same theSVG files as above, rasterized to 56 px | MIT, text in `THESVG-LICENSE.txt` |

These collections' licences cover their files, not the brands: the names and marks belong to their owners, are shown only to identify the product they name (nominative use), and imply no affiliation, sponsorship or endorsement. There is no WARP-specific mark in the collections, so the Cloudflare mark stands for Cloudflare WARP. Dia and Comet are import sources too, but they publish no brand kit and their app icons are not licensed for redistribution, so Crescent ships no mark for them: their options show a lettered badge.

## Bundled fonts (Prism design system)

The onboarding page (`chrome://crescent-welcome`) embeds these unmodified font
files from `chromium/crescent/onboarding/fonts/`. Both are licensed under the
SIL Open Font License 1.1, which permits bundling them with software; the full
licence texts ship beside them and must accompany any distribution. The fonts
are not sold on their own and their names are not used for modified versions.

| File | Font | Copyright | Source | Licence text |
| --- | --- | --- | --- | --- |
| `Geist-Variable.woff2` | Geist (variable) | © 2023 Vercel, in collaboration with basement.studio | npm `geist` 1.9.2 (`dist/fonts/geist-sans`) | `Geist-OFL.txt` |
| `GeistMono-Variable.woff2` | Geist Mono (variable) | © 2023 Vercel, in collaboration with basement.studio | npm `geist` 1.9.2 (`dist/fonts/geist-mono`) | `Geist-OFL.txt` |
| `InstrumentSerif-Regular.ttf`, `InstrumentSerif-Italic.ttf` | Instrument Serif | © 2022 The Instrument Serif Project Authors | google/fonts `ofl/instrumentserif` | `InstrumentSerif-OFL.txt` |

Native Views UI uses the system fonts (SF Pro, SF Mono); the fallbacks named in
`design/tokens.json` apply wherever these files are not loaded.

The Prism logo, app icons and product logos are original Crescent artwork,
rendered from the mesh in `design/prism-engine.js` by
`tools/render-prism-icons.mjs`. They replace the Chromium logos in the
`chrome/app/theme/chromium` branding directory through
`chromium/patches/0005-crescent-prism-brand-assets.patch`.
