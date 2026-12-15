# Snapshot core

The shared half of Snapshots (`docs/page-snapshots.md`): the writer that turns a page, read by the extractor, into a Crescent Snapshot HTML 1.0 file, and the WebP encoder it uses. Both apps build it: the desktop through `chromium/crescent/BUILD.gn` (`snapshot_core`, smoke `snapshot_smoke`), the phone through the `CrescentCore` package with the C interface `crescent_snapshot.h`.

| File | What |
|---|---|
| `snapshot.h`, `snapshot.cc` | The writer (`Write`), the reader's check (`Inspect`), base64. Standard library and `native/core/sync/json.h` only. |
| `webp.h`, `webp.cc` | `WebpEncoder`, over libwebp. Built where libwebp is present: the phone (vendored at Chromium's revision) and CMake (Homebrew `webp`, Debian `libwebp-dev`). The desktop encodes with Skia's libwebp instead, with the same settings. |
| `crescent_snapshot.h`, `crescent_snapshot.cc` | The C interface for the phone: write with `WebpEncoder`, inspect, free. |
| `extract.js` | The extractor: one script both apps run on the page, in a world the page can't see (below). |
| `sources.txt` | The library sources the phone's package compiles. |
| `tools/snapshot_cli.cc` | `crescent_snapshot_cli`: the writer on an extractor JSON file, without pictures, for checking the extractor (CMake only). |
| `test/` | `snapshot_test.cc` (the smoke: fixed encoder, goldens, hostile input, the size budget, random trees) and `webp_test.cc` (real libwebp and the C interface; CMake only). |

Build alone: `cmake -S . -B build/core -DCRESCENT_CORE_ONLY=ON && cmake --build build/core && ctest --test-dir build/core -R snapshot`.

## The extractor

`extract.js` is evaluated in an isolated world (desktop: `ExecuteJavaScriptInIsolatedWorld`; phone: a `WKContentWorld`). It defines `__crescentSnapshot` there, and the page never sees it.

- `precheck()` returns `{"ok", "code", "message", "readerAvailable"}` at once: whether to enable Take Snapshot and the Reader choice.
- `run({mode: "page" | "reader"})` returns a promise of the writer's input (below) with two additions the writer ignores, or a refusal:
  - `assets`: what the app supplies, in order: `{"id": "i1", "type": "image", "kind": "photo" | "graphic", "url", "rect": [x, y, w, h], "natural": [w, h]}` for a page image (read its bytes from what the page loaded: the desktop's cache, the phone's loaded image), and `{"id": "s1", "type": "shot", "kind", "rect"}` for a screenshot of that area of the page. Rectangles are CSS pixels from the top left of the document. A shot is at most 2400 pixels tall at 1000 wide (a taller part keeps its top).
  - `readerAvailable`, and `timing` (milliseconds per stage, for tuning).
  - `{"v": 1, "refused": {"code", "message"}}` when the page can't be saved. The codes: `game`, `map`, `app`, `feed`, `changing`, `video` (mostly video), `empty`, `no-article` (Reader on a page without one), `scheme`, `error`. The app shows its own words for each code; `message` is the English default.
- `start(options)` and `poll()`: `run()` for a host that can't wait for a promise (the desktop: Chromium's isolated-world call returns at once). `poll()` is `null` until the JSON is ready; an exception comes back as the refusal `error`.
- `hideFixed(true)` hides the page's fixed and sticky elements while the app takes the screenshots; `hideFixed(false)` shows them again.

What it does, in order (about 3 to 15 seconds). Every step that looks at the whole page is bounded (60,000 elements, a time budget for the feed and layer
checks, text measured once), so a hostile page can't make it hang; a run that `start()` replaced stops at its next wait, and the page's scroll position
and lazy pictures are put back whatever happens.
1. Settles: the load (5 s at most), fonts, then a quiet moment (3 s at most: pages with ads never go quiet).
2. Loads lazy pictures: `loading=lazy` made eager, one scroll through the page and back (5 s at most).
3. The quick check (`precheck`'s rules), on what the page shows once settled, open shadow roots included, hidden elements not: Flash or Ruffle, editable
   pages and `role=application` over half the view, maps, a canvas or a video filling the view with little text, a `role=feed` that is most of the page,
   very large pages with little text (open shadow roots counted for both). Hidden means hidden through an ancestor too: display, opacity, `aria-hidden`,
   or a screen-reader-only box.
4. A feed is refused: groups of ten or more alike teaser cards (the same tag and classes, numbered classes aside), each with a headline that
   leads to another web page, not to a person (an author's, a user's or a profile's link): a link in the card's heading, or one that reads as a
   headline (four words or more, or a CJK line) and is a good part of the card or 30 characters long. Together with the short rows between them
   (a story's line of points and comments), the cards must be most of the page's own text (less its menus, header, footer and asides) and
   outweigh the prose around them; or the page grew as it was scrolled, the cards are a good part of it, and it has little prose besides (in
   paragraphs or not). An article's sections, whose headings are places on the page that something links to, are not cards.
5. Two looks 2 s apart: refused when over 30% of the text blocks are gone or new.
6. Leaves out cookie banners, dialogs and fixed layers over 30% of the view, and a layer drawn over the text that asks to subscribe (either adds the
   `preview` note), ads, forms, buttons, hidden elements and text parked off the page.
7. Walks the page, including open shadow roots and slots: text, the elements of the input format, MathML (KaTeX's and MathJax's too), pictures, and
   screenshots of video, canvas, frames, embeds and large SVG. A table used for layout is read as blocks (a header in a table inside it doesn't make it a
   data table). Nesting stays within the writer's parser (128 elements). Full Page walks the body; Reader walks the article, chosen as on the phone's
   Reader Mode (comment threads, named as such by a word of a class or id, don't count), without its navigation, sharing, related links, comments and
   title (each named by a whole word of a class or id: "comments", not "commentary").

Pictures: a picture used twice is one asset at its larger place; one that failed to load is its alt text, as the page shows it; one not readable as
bytes (still loading, a drawing, an address over 8,192 characters) is a screenshot. Asset rectangles are cut to the page (nothing off its top or left),
a screenshot to 2,400 pixels tall at the width it is taken, a picture to 12 times its width. They are measured at the scroll position the run
leaves the page at, which the app keeps while it captures (an element fixed to the view is then where it is drawn).
Pictures in the page's furniture (a fixed layer, or a sticky header or navigation: a logo in a header bar), loaded or not, are left out; a
sticky figure in an article is kept; a picture entirely off the page is not read. `hideFixed(true)` hides the page's fixed and sticky layers and
shows again what a screenshot is of inside them (a chart in a fixed rail), across shadow roots; `hideFixed(false)` puts everything back.

Known limits (heuristics, kept simple on purpose): Reader looks for the article in the light tree only, so a document drawn inside a shadow root
is saved as Full Page but offers no Reader; a person's name linked from a heading without a profile address or class still reads as a headline;
a feed whose cards don't link their headlines (a timeline that marks itself `role=feed` is caught by its role) is saved as a page.

`tools/snapshot-extract-check.mjs` (`npm run test:snapshot-extract`) runs it in the desktop build on the pages in `tests/snapshot-pages` and checks each result, the strict JSON and the writer's acceptance; `--url <address>` prints what it reads from any page.

## Input: the extractor's JSON, version 1

`extract.js` returns one JSON object. It must be strict JSON as the sync core parses it: integers only (no fractions), well-formed strings (no lone surrogates: use `String.prototype.toWellFormed`), keys of letters, digits and `_ . : -`, and at most 128 nested elements.

```json
{
  "v": 1,
  "mode": "page",
  "url": "https://example.com/posts/rss",
  "title": "The quiet return of RSS",
  "site": "Example",
  "byline": "Sam Lee",
  "published": "2026-11-20",
  "capturedAt": 1764151200000,
  "lang": "en",
  "dir": "ltr",
  "notes": ["preview"],
  "blocks": [
    {"t": "p", "c": ["Feeds never went away. ", {"t": "a", "href": "https://example.com/feeds", "c": ["A new wave"]}, " of readers…"]},
    {"t": "figure", "c": [{"t": "img", "src": "i1", "alt": "A feed reader"}, {"t": "figcaption", "c": ["The reader in 2026"]}]},
    {"t": "shot", "src": "s1", "kind": "video", "alt": "Interview", "href": "https://video.example/watch/1"}
  ]
}
```

| Key | Required | Meaning |
|---|---|---|
| `v` | yes | `1`. A larger number is refused with `BAD_VERSION`. |
| `mode` | no | `page` (Full Page, the default) or `reader`. |
| `url` | yes | The page's address, `http` or `https`. |
| `title` | yes | May be empty; cut at 1,000 characters. |
| `site`, `byline` | no | Shown in the header. |
| `published` | no | Shown as written (64 characters at most); when it looks like ISO 8601, shown as its day (`2026-11-20`) in a `<time datetime>` that keeps all of it. |
| `capturedAt` | yes | Milliseconds since 1970, UTC. |
| `lang`, `dir` | no | The page's language tag and direction (`ltr`, `rtl`, `auto`). |
| `notes` | no | `preview` (the page showed part of the article), `pages:<shown>:<of>` (a long PDF), `images-only` (a PDF without text), `shortened`. Other codes are ignored. |
| `blocks` | yes | The content: an array of nodes. |

A **node** is a string (text) or an object `{"t": <name>, "c": [<node>…], …attributes}`.

- **Blocks:** `p h1 h2 h3 h4 h5 h6 blockquote section pre hr ul ol li dl dt dd table caption thead tbody tfoot tr th td figure figcaption details summary`.
- **Inline:** `a em strong b i s sub sup small mark del ins kbd cite q time abbr code br`. `b`, `i` and `s` are written as `strong`, `em` and `del`.
- **Special:**
  - `{"t": "img", "src": "<image id>", "alt": "…"}`: a page image, one of the decoded images passed with the JSON.
  - `{"t": "shot", "src": "<image id>", "kind": "<kind>", "alt": "…", "href": "…"}`: a screenshot of a part that isn't text. `kind` is `video`, `canvas`, `frame`, `svg`, `embed`, `widget`, `chart`, `map`, `pdf` (a PDF page) or `image` (a picture that couldn't be read, shot instead). `href` is where "Open original" goes (default: the page).
  - `{"t": "math", "display": "block", "c": [...]}`: MathML, with children named as MathML elements (`mrow mi mn mo …`, `semantics`, `annotation` with `encoding: "application/x-tex"`).
- **Any other name** is left out, and its children are kept in its place.
- **Attributes:** `lang`, `dir` and `id` on any element (`id` is the target of in-page links; the writer renames it), `href` on `a`, `start` on `ol`, `open` on `details`, `datetime` on `time`, `title` on `abbr`, `colspan`, `rowspan` and `scope` on cells, `syntax` (the language) on `pre`, and on MathML elements the presentation attributes (`mathvariant`, `stretchy`, `linethickness` and the like). Anything else is ignored.
- Text is written as given (escaped). Outside `pre`, white space is the page's: the extractor collapses it.
- Links: `http`, `https` and `mailto` only. An `http` or `https` address is written as a browser reads it, so the host the copy shows is the host its link opens: the authority ends at `/`, `\`, `?` or `#`, the host follows the last `@` (a user name or password before it is never written, in a link or in the page's own address, and a reader leaves it off a source an older writer kept), escapes of letters, digits, `-`, `.` and `_` in it are decoded and it is lower-cased (any other escape, or a character outside ASCII, refuses the address); a host that ends in a number must be a plain dotted IPv4 address (`127.0.0.1`, not `127.1`, `0x7f.0.0.1` or `0127.0.0.1`, which open another address than they show), an IPv6 literal must be well formed, and the port is written as a browser writes it (no leading zeros, the scheme's default left out, nothing above 65535). The extractor sends what the browser serialized, which always passes; and `\` is `/` in the path but not in the query or fragment; a `mailto` with an encoded line break (`%0A`, `%0D`) or NUL is dropped. A link to `#name` on the same page stays in the copy when an element has `id: "name"`; otherwise its text is kept without the link.

Images are passed beside the JSON, decoded, by id: straight RGBA, any shape up to 50 megapixels. A picture the caller has no room to hold is passed with `left_out` set and no pixels: its words stand in, and the copy says pictures were left out. The writer encodes them at most 1000 pixels wide (and narrower when WebP's 16,383-pixel side or a picture's own byte cap needs it): lossy for photos (`ImageKind::kPhoto`), lossless for graphics unless that is over three times the lossy size. A picture used twice is written twice (a copy has no script or stylesheet to share it), and counted twice against the cap. The same id may serve a picture and a screenshot.

## Output: Crescent Snapshot HTML 1.0

```html
<!doctype html>
<html lang="en" dir="ltr">
<head>
<meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'">
<meta name="crescent-snapshot" content="1.0">
<meta name="crescent-source" content="https://example.com/posts/rss">
<meta name="crescent-captured" content="2026-11-26T10:00:00Z">
<meta name="crescent-mode" content="page">
<meta name="crescent-site" content="Example">
…viewport, color-scheme, referrer, <title>, the fixed <style>…
</head>
<body><div class="cs">
<header class="cs-head">site link, title, byline and date, notes</header>
<main><article>the blocks</article></main>
<footer class="cs-foot">Saved … from …</footer>
</div></body></html>
```

- **Elements written:** the structure above, the blocks and inline elements listed for the input, `img`, `figure class="shot" data-kind="…"`, MathML, and two wrappers of the writer's own: `div class="cs"` (the column) and `div class="cs-table"` (a scrolling table).
- **Attributes written:** `lang`, `dir`, writer-made `id`s (`a1`, `a2`, …), `href`, `target="_blank"` and `rel="noopener noreferrer"` on links to other pages (the copy is shown in a sandboxed frame that may open tabs and nothing else), `src` (a `data:` image only), `alt`, `width`, `height`, `start`, `open`, `datetime`, `title` (on `abbr`), `colspan`, `rowspan`, `scope`, `data-lang` (on `code`), `data-kind` (on shots), the MathML presentation attributes, and the writer's own classes. Never `style` or `on…`.
- **A reader** checks `crescent-snapshot` first (`Inspect`): it shows major version 1 and refuses a newer major version ("needs a newer Crescent"). A newer minor version only adds what an older reader may ignore.

## The limits and the size cap

`Limits` holds the plan's starting values: 10 MB a file, 250,000 characters, 60 images of 500 KB, 8 screenshots of 1 MB (each at most 1000 × 2400, 16 megapixels in all), tables of 200 rows by 20 columns (a row's own cells and colspans; a rowspan from a row above adds at most as many again).

Over the cap, the writer gives up quality in this order, and the copy says what it lost:
1. lower image quality, from 80 down to 55 (graphics become lossy);
2. narrower images, down to 800 pixels;
3. leave out the images lowest on the page;
4. cut the text.

What the copy leaves out is text too: a missing picture's "Picture: …" line and a screenshot's caption count against the 250,000 characters (a break or a rule counts one), so step 4 cuts them like any text.

`Result` reports the notes as codes (`shortened`, `images-left-out` and the extractor's, which the file's header also shows; `images-reduced`, which it doesn't, since nothing is missing), and the counts, for the app's Settings › Snapshots list.
