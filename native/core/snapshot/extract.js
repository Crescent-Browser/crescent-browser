// Copyright 2026 Crescent Authors. MIT License.
// The snapshot extractor (docs/page-snapshots.md section 4): one script for both apps. It runs in a world the page can't see or change (an isolated
// world on the desktop, a WKContentWorld on the phone), reads the visible page into the typed blocks the writer takes (native/core/snapshot/README.md),
// and lists the pictures and the parts that aren't text, by place on the page, for the app to read or screenshot. It never fetches anything.
//
// Evaluating this file defines globalThis.__crescentSnapshot (in that world) and returns "ready":
//   precheck()          -> JSON {ok, code, message, readerAvailable}: instant, for enabling the command and the Reader choice.
//   run({mode, scroll}) -> Promise of JSON: the writer's input (v, mode, url, title, …, blocks) plus "assets" (what the app must supply), "readerAvailable",
//                          or {"refused": {code, message}}. mode is "page" (Full Page) or "reader".
//   start(options), poll() -> run() for hosts that can't await a promise: poll() is null until the JSON is ready.
//   hideFixed(true|false) -> hides (or shows again) the page's fixed and sticky elements, for the screenshots.
(() => {
  'use strict';

  const LIMITS = {
    text: 250000,        // characters
    images: 60,
    shots: 8,
    depth: 100,          // nested elements; deeper content is kept as its text
    minImage: 48,        // smaller pictures are icons and spacers
    minShot: 80,
    shotWidth: 1000,     // the writer's width
    shotHeight: 2400,    // at that width
    settleMs: 10000,
    quietMs: 600,
    scrollMs: 5000,
  };

  const MESSAGES = {
    game: "Games and Flash can't be saved.",
    map: "Maps can't be saved.",
    app: "This is an app, not a page, so it can't be saved.",
    feed: 'This is a feed. Open one post to save it.',
    changing: "This page keeps changing, so it can't be saved.",
    video: 'This page is mostly video.',
    empty: "There's nothing on this page to save.",
    'no-article': 'No article found on this page.',
    scheme: "Browser pages can't be saved.",
    'image-large': 'This picture is too large to save a small copy of.',
    error: "This page couldn't be read.",
  };
  // A picture opened as a page (docs/page-snapshots.md, section 2): kept when it is at most 25 MB and 50 megapixels.
  const PICTURE = { bytes: 25 * 1024 * 1024, pixels: 50 * 1000 * 1000 };

  // ---- Text ----

  const LONE_SURROGATE = /[\uD800-\uDBFF](?![\uDC00-\uDFFF])|(?<![\uD800-\uDBFF])[\uDC00-\uDFFF]/g;
  const wellFormed = (s) => (typeof s.toWellFormed === 'function' ? s.toWellFormed() : s.replace(LONE_SURROGATE, '�'));
  const clean = (s) => wellFormed(String(s || '')).replace(/[\u0000-\u0008\u000B\u000C\u000E-\u001F\u007F]/g, '');
  const collapse = (s) => clean(s).replace(/\s+/g, ' ').trim();
  // At most n UTF-16 units, never half of a pair: a lone surrogate makes the writer's parser refuse the whole file.
  const cut = (s, n) => {
    if (s.length <= n) return s;
    const kept = s.slice(0, Math.max(0, n));
    return /[\uD800-\uDBFF]$/.test(kept) ? kept.slice(0, -1) : kept;
  };

  // ---- Geometry and style ----

  const viewArea = () => Math.max(1, window.innerWidth * window.innerHeight);
  const rectOf = (el) => {
    const r = el.getBoundingClientRect();
    return { x: r.left + window.scrollX, y: r.top + window.scrollY, w: r.width, h: r.height, vx: r.left, vy: r.top };
  };
  const visibleArea = (el) => {
    const r = el.getBoundingClientRect();
    const w = Math.max(0, Math.min(r.right, window.innerWidth) - Math.max(r.left, 0));
    const h = Math.max(0, Math.min(r.bottom, window.innerHeight) - Math.max(r.top, 0));
    return w * h;
  };
  const styleOf = (el) => {
    try {
      return getComputedStyle(el);
    } catch (e) {
      return null;
    }
  };
  const BLOCK_DISPLAY = /^(block|flex|grid|list-item|table|flow-root|table-row|table-cell|table-caption|table-row-group|table-header-group|table-footer-group)/;

  // Is the element shown? (display, visibility, opacity, the "visually hidden" pattern, the hidden attribute)
  const shown = (el, style) => {
    if (!style) return false;
    if (style.display === 'none' || style.visibility === 'hidden' || style.visibility === 'collapse') return false;
    if (Number(style.opacity) === 0) return false;
    if (el.getAttribute('aria-hidden') === 'true') return false;
    if (style.position === 'absolute' || style.position === 'fixed') {
      const r = el.getBoundingClientRect();
      if (r.width <= 1 && r.height <= 1) return false;  // screen-reader text
      if (style.clip === 'rect(0px, 0px, 0px, 0px)' || style.clipPath === 'inset(50%)') return false;
      if (r.right + window.scrollX <= 0 || r.bottom + window.scrollY <= 0) return false;  // parked off the page (left: -9999px)
    }
    if (style.overflow === 'hidden' || style.overflow === 'clip') {
      const r = el.getBoundingClientRect();
      if (r.width <= 1 && r.height <= 1) return false;  // a box of a pixel that clips what it holds (a screen-reader-only box)
    }
    return true;
  };
  // Shown, and not inside something hidden or transparent (opacity isn't inherited, visibility is).
  // The element's parent in the composed tree: out of a shadow root, its host.
  const up = (el) => el.assignedSlot || el.parentElement || (el.parentNode && el.parentNode.host) || null;
  // In the page's furniture: a fixed layer (a header bar, a toolbar), or a sticky header or navigation, itself or through an ancestor, across
  // shadow roots. A sticky figure inside an article is the article's.
  const floating = (el) => {
    for (let at = el, i = 0; at && at.nodeType === Node.ELEMENT_NODE && i < 40; i++, at = up(at)) {
      const style = styleOf(at);
      if (style && style.position === 'fixed') return at;
      if (style && style.position === 'sticky' && at.matches('header,nav,[role=banner],[role=navigation]')) return at;
    }
    return null;
  };
  // a holds b, across shadow roots
  const holds = (a, b) => {
    for (let at = b, i = 0; at && i < 200; i++, at = up(at)) if (at === a) return true;
    return false;
  };
  const visible = (el) => {
    let at = el;
    for (let i = 0; at && at.nodeType === Node.ELEMENT_NODE && i < 40; i++, at = up(at)) {
      const style = styleOf(at);
      if (at === el ? !shown(at, style) : !style || style.display === 'none' || Number(style.opacity) === 0 || at.getAttribute('aria-hidden') === 'true') return false;
      if (at !== el && (style.clip === 'rect(0px, 0px, 0px, 0px)' || style.clipPath === 'inset(50%)')) return false;
      if (at !== el && (style.overflow === 'hidden' || style.overflow === 'clip')) {
        const r = at.getBoundingClientRect();
        if (r.width <= 1 && r.height <= 1) return false;  // the screen-reader-only box clips what it holds
      }
    }
    return true;
  };

  // Every element of the page, open shadow roots included, up to `limit` (the page decides how many there are).
  function* elements(limit = 60000) {
    const stack = document.body ? [document.body] : [];
    let n = 0;
    while (stack.length && n < limit) {
      const el = stack.pop();
      n++;
      yield el;
      if (el.shadowRoot) for (let i = el.shadowRoot.children.length - 1; i >= 0; i--) stack.push(el.shadowRoot.children[i]);
      for (let i = el.children.length - 1; i >= 0; i--) stack.push(el.children[i]);
    }
  }
  // closest(), climbing out of shadow roots to their hosts: a sidebar drawn by a component inside an <aside> is still in the aside.
  const closestDeep = (el, selector) => {
    for (let at = el, i = 0; at && i < 60; i++) {
      const hit = at.closest(selector);
      if (hit) return hit;
      const rootNode = at.getRootNode();
      at = rootNode && rootNode.host ? rootNode.host : null;
    }
    return null;
  };
  // querySelectorAll over the document and its open shadow roots.
  const deepAll = (selector) => {
    const out = [...document.querySelectorAll(selector)];
    for (const el of elements()) if (el.shadowRoot) out.push(...el.shadowRoot.querySelectorAll(selector));
    return out;
  };
  // A short piece of an element's text, without laying it out (innerText of a big subtree costs a layout walk each time).
  const textStart = (el, n = 4000) => collapse(String(el.textContent || '').slice(0, n));

  // ---- Elements ----

  const SKIP = new Set(['SCRIPT', 'STYLE', 'NOSCRIPT', 'TEMPLATE', 'HEAD', 'META', 'LINK', 'BUTTON', 'INPUT', 'SELECT', 'TEXTAREA', 'OPTION',
    'DATALIST', 'FORM', 'DIALOG', 'MAP', 'AREA', 'AUDIO', 'SOURCE', 'TRACK', 'PARAM', 'MENU', 'SEARCH']);
  const SAME = new Set(['P', 'H1', 'H2', 'H3', 'H4', 'H5', 'H6', 'BLOCKQUOTE', 'HR', 'UL', 'OL', 'LI', 'DL', 'DT', 'DD', 'FIGURE', 'FIGCAPTION',
    'DETAILS', 'SUMMARY', 'EM', 'STRONG', 'B', 'I', 'S', 'DEL', 'INS', 'SUB', 'SUP', 'SMALL', 'MARK', 'KBD', 'CITE', 'Q', 'TIME', 'ABBR', 'CODE', 'BR']);
  const INLINE = new Set(['em', 'strong', 'b', 'i', 's', 'del', 'ins', 'sub', 'sup', 'small', 'mark', 'kbd', 'cite', 'q', 'time', 'abbr', 'code']);
  const ALIAS = { STRIKE: 's', VAR: 'em', DFN: 'em', SAMP: 'code', TT: 'code', U: null, BIG: null, CENTER: 'div', ADDRESS: 'div' };
  const MATH = new Set(['math', 'annotation', 'maction', 'menclose', 'merror', 'mfrac', 'mi', 'mmultiscripts', 'mn', 'mo', 'mover', 'mpadded',
    'mphantom', 'mprescripts', 'mroot', 'mrow', 'ms', 'mspace', 'msqrt', 'mstyle', 'msub', 'msubsup', 'msup', 'mtable', 'mtd', 'mtext', 'mtr',
    'munder', 'munderover', 'none', 'semantics']);
  const MATH_ATTRIBUTES = ['accent', 'accentunder', 'columnspan', 'depth', 'displaystyle', 'fence', 'form', 'height', 'largeop', 'linethickness',
    'lspace', 'mathvariant', 'maxsize', 'minsize', 'movablelimits', 'notation', 'rowspan', 'rspace', 'scriptlevel', 'separator', 'stretchy',
    'symmetric', 'voffset', 'width'];
  const VIDEO_FRAME = /(youtube(-nocookie)?\.com\/embed|player\.vimeo\.com|dailymotion\.com\/embed|player\.twitch\.tv|loom\.com\/embed|wistia|brightcove|jwplayer)/i;
  const MAP_FRAME = /(google\.[a-z.]+\/maps|maps\.google\.|openstreetmap\.org|map\.baidu|bing\.com\/maps|mapbox)/i;
  const MAP_SELECTOR = '.leaflet-container,.mapboxgl-map,.maplibregl-map,.gm-style,.ol-viewport,.esri-view';
  const AD = /(^|[\s_-])(ad|ads|advert|advertisement|sponsor(ed)?|dfp|gpt-ad|adsbygoogle|taboola|outbrain)([\s_-]|$)/i;
  const READER_NOISE = /(^|[-_])(comments?|share|sharing|social|related|recommend(ed|ations)?|newsletter|subscribe|promo|sidebar|footer|nav|navigation|menu|breadcrumbs?|banner|cookies?|popup|modal|signup|author-bio|byline|tags?-list)([-_]|$)/i;
  const noiseName = (el) => READER_NOISE.test(el.id || '') || [...(el.classList || [])].some((c) => READER_NOISE.test(c));
  const READER_SKIP = 'nav,footer,aside,form,button,[aria-hidden=true],[role=navigation],[role=banner],[role=contentinfo],[role=complementary],[role=search]';
  // The page's controls, not its content: left out of Full Page too.
  const CHROME = 'nav,[role=navigation],[role=search],[role=tablist],[role=toolbar],[role=menubar],[role=menu]';
  // Code editors draw each line as an element: read as one code block.
  const EDITOR = '.cm-editor,.CodeMirror,.monaco-editor,.ace_editor';

  // ---- The page as a whole ----

  const textOf = (el) => (el ? el.innerText || el.textContent || '' : '');

  function meta() {
    const content = (selector) => {
      const el = document.querySelector(selector);
      return el ? collapse(el.getAttribute('content') || el.getAttribute('datetime') || el.textContent) : '';
    };
    let ld = {};
    for (const script of document.querySelectorAll('script[type="application/ld+json"]')) {
      try {
        let data = JSON.parse(script.textContent);
        if (Array.isArray(data)) data = data[0];
        if (data && data['@graph']) data = data['@graph'].find((g) => /Article|Posting/.test(String(g['@type']))) || data['@graph'][0];
        if (data && /Article|Posting|Report|WebPage/.test(String(data['@type']))) {
          ld = data;
          break;
        }
      } catch (e) {
        // not JSON: ignored
      }
    }
    const author = (() => {
      const a = ld.author;
      const name = Array.isArray(a) ? a.map((x) => (x && x.name) || x).join(', ') : (a && a.name) || (typeof a === 'string' ? a : '');
      return collapse(name) || content('meta[name="author"]') || collapse(textOf(document.querySelector('[rel=author],[itemprop=author],.byline,.author')));
    })();
    const published = content('meta[property="article:published_time"]') || collapse(ld.datePublished || '') ||
                      content('time[datetime][pubdate],article time[datetime],time[itemprop=datePublished]');
    // The site's own name; a JSON-LD publisher is a company ("Vox Media"), not the site, so the writer's host name stands in instead.
    const siteName = content('meta[property="og:site_name"]') || content('meta[name="application-name"]') || content('meta[name="apple-mobile-web-app-title"]');
    let title = content('meta[property="og:title"]') || collapse(document.title);
    const h1 = document.querySelector('h1');
    // the page's own h1 when the document title is that h1, or that h1 and the site's name ("RSS - Wikipedia", "Site | Article"); not when the
    // h1 is a word of it ("Note" in "Notes from the field")
    const heading = h1 ? collapse(textOf(h1)) : '';
    const whole = collapse(document.title);
    const at = heading ? whole.indexOf(heading) : -1;
    const before = at >= 0 ? whole.slice(0, at) : '';
    const after = at >= 0 ? whole.slice(at + heading.length) : '';
    // a site's separator stands between spaces ("RSS - Wikipedia", "Site | Article"); a colon ("Enzymes: a guide") or a hyphen in a word
    // ("COVID-19") belongs to the title
    const SEPARATOR = /^\s+[-|\u2013\u2014\u00B7\u2022\u00BB]\s+\S/;
    const titled = at >= 0 && ((before === '' && (after === '' || SEPARATOR.test(after))) || (after === '' && /\S\s+[-|\u2013\u2014\u00B7\u2022\u00AB]\s+$/.test(before)));
    if (heading && (!title || titled)) title = heading;
    const free = ld.isAccessibleForFree;
    return {
      title: cut(title, 1000),
      site: cut(siteName, 200),
      byline: cut(author, 300),
      published: cut(published, 64),
      lang: cut(clean(document.documentElement.lang), 35),
      dir: document.documentElement.dir || '',
      paywalled: free === false || free === 'False' || free === 'false',
    };
  }

  // Fixed and sticky layers: cookie banners and pop-ups (left out of the copy), paywalls (a "Preview only" note), and what the screenshots hide.
  const PAYWALL = /subscribe|subscription|sign in to (read|continue)|log in to (read|continue)|create (a )?(free )?account|already a (subscriber|member)|register to (read|continue)/i;
  const COOKIES = /cookie|consent|gdpr|privacy (choices|settings|preferences)|we use cookies/i;
  function layers(deadline = Date.now() + 1500) {
    const out = { skip: new Set(), paywall: false, fixed: [] };
    for (const el of elements()) {
      if (Date.now() > deadline) break;  // a page of tens of thousands of elements: what was seen so far
      const style = styleOf(el);
      if (!style) continue;
      const modal = el.getAttribute('aria-modal') === 'true' || el.getAttribute('role') === 'dialog' || el.getAttribute('role') === 'alertdialog';
      const floating = style.position === 'fixed' || style.position === 'sticky';
      // an absolute layer over the text (a paywall drawn over the article): large, above it, and short
      const over = style.position === 'absolute' && style.zIndex !== 'auto' && Number(style.zIndex) > 0;
      if (!floating && !modal && !over) continue;
      if (floating) out.fixed.push(el);
      if (!shown(el, style)) continue;
      const area = visibleArea(el) / viewArea();
      if (over && area <= 0.3) continue;
      const words = textStart(el, 2000);
      if (over) {
        if (words.length < 1500 && (PAYWALL.test(words) || COOKIES.test(words))) {
          out.skip.add(el);
          if (PAYWALL.test(words)) out.paywall = true;
        }
        continue;
      }
      const content = style.position === 'sticky' && !modal && !el.matches('header,nav,aside,[role=banner],[role=navigation],[role=complementary]');
      if (COOKIES.test(words)) out.skip.add(el);
      else if (!content && (modal || area > 0.3)) {
        out.skip.add(el);
        if (area > 0.5 && PAYWALL.test(words)) out.paywall = true;
      }
    }
    return out;
  }

  // The article, for Reader: the article, main or body candidate with the most paragraph text (the first <article> is often a teaser card).
  // The same rule as the phone's Reader Mode, then a check that it reads as an article.
  // Comment threads are prose too, but not the article's.
  // a class or id that names a comment thread ("comments", "comment-list", "post-replies", "disqus_thread"), not one that only contains the word
  // ("commentary")
  const COMMENT_NAME = /(^|[-_])(comments?|replies|disqus)([-_]|$)/i;
  const isComments = (el) => COMMENT_NAME.test(el.id || '') || [...(el.classList || [])].some((c) => COMMENT_NAME.test(c));
  const inComments = (el) => {
    for (let at = el, i = 0; at && at.nodeType === Node.ELEMENT_NODE && i < 40; i++, at = up(at)) if (isComments(at)) return true;
    return false;
  };
  function findArticle() {
    // each paragraph is measured once (5,000 at most), and paragraphs in a comment thread count for nothing
    const length = new Map();
    let measured = 0;
    for (const p of document.querySelectorAll('p')) {
      if (measured++ >= 5000) break;
      length.set(p, inComments(p) ? 0 : collapse(textOf(p)).length);
    }
    const prose = (el) => {
      let n = 0;
      for (const p of el.querySelectorAll('p')) n += length.get(p) || 0;
      return n;
    };
    const candidates = [...document.querySelectorAll('article,main,[role=main],[itemprop=articleBody]')].filter((c) => !isComments(c)).slice(0, 200);
    if (document.body) candidates.push(document.body);
    let root = null;
    let best = -1;
    const scores = new Map();
    for (const c of candidates) {
      const n = prose(c);
      scores.set(c, n);
      if (n > best * 1.2) {
        root = c;
        best = n;
      }
    }
    if (!root) return null;
    // the innermost candidate inside it that holds most of its prose: the article itself rather than the main (or the page) around it
    const outer = best;
    for (const c of candidates) {
      if (c !== root && root.contains(c) && scores.get(c) >= outer * 0.6) root = c;
    }
    let paragraphs = 0;
    let chars = 0;
    for (const p of root.querySelectorAll('p,blockquote')) {
      if (p.closest(READER_SKIP) || inComments(p)) continue;
      const t = collapse(textOf(p));
      if (t.length < 25) continue;
      paragraphs++;
      chars += t.length;
    }
    return paragraphs >= 2 && chars >= 400 ? root : null;
  }

  // ---- The capture check ----

  const largest = (list) => {
    let area = 0;
    let el = null;
    for (const e of list) {
      if (!visible(e)) continue;  // a hidden canvas or player isn't what the page shows
      const a = visibleArea(e);
      if (a > area) {
        area = a;
        el = e;
      }
    }
    return { el, share: area / viewArea() };
  };

  function quickCheck() {
    const scheme = location.protocol;
    if (scheme !== 'http:' && scheme !== 'https:') return 'scheme';
    const body = document.body;
    if (!body) return 'empty';
    // the page's text, open shadow roots included (a document drawn by a component is still a document)
    let text = collapse(body.innerText || '').length;
    for (const el of elements()) {
      if (!el.shadowRoot) continue;
      for (const child of el.shadowRoot.children) if (visible(child)) text += collapse(String(child.innerText || '').slice(0, 1000000)).length;
    }
    // a feed role counts when the feed is what the page shows: most of the view, or most of its text (not a small "related" box)
    for (const feed of deepAll('[role=feed]')) {
      if (visible(feed) && (visibleArea(feed) / viewArea() > 0.5 || collapse(feed.innerText || '').length > text * 0.5)) return 'feed';
    }
    if (deepAll('ruffle-player,ruffle-object,object[type*="flash"],embed[type*="flash"],embed[src$=".swf"],object[data$=".swf"]').some(visible)) return 'game';
    if (document.designMode === 'on' || body.isContentEditable) return 'app';
    const app = largest(deepAll('[role=application]'));
    if (app.share > 0.5) return 'app';
    const frames = deepAll('iframe');
    const map = largest([...deepAll(MAP_SELECTOR), ...frames.filter((f) => MAP_FRAME.test(f.src))]);
    if (map.share > 0.5) return 'map';
    const canvas = largest(deepAll('canvas'));
    if (canvas.share > 0.5 && text < 300) return deepAll('[contenteditable=true],[role=textbox]').length ? 'app' : 'game';
    const video = largest([...deepAll('video'), ...frames.filter((f) => VIDEO_FRAME.test(f.src))]);
    if (video.share > 0.4 && text < 500) return 'video';
    let nodes = 0;
    for (const el of elements(60001)) nodes += el ? 1 : 0;  // open shadow roots included
    if (nodes > 15000 && text / nodes < 3) return 'app';
    return null;
  }

  // Ten or more alike siblings that are teasers (a headline link and a little text each), with little prose around them: a timeline, a front page,
  // search results. An article's reference list or a sidebar of links has the article's prose around it, so it isn't one.
  const PAGE_CHROME = 'nav,footer,aside,header,[role=navigation],[role=contentinfo],[role=complementary],[role=banner]';
  function looksLikeFeed(grew, deadline = Date.now() + 1500) {
    // the page's own text: all of it, less its menus, header, footer and asides
    let total = collapse(textOf(document.body)).length;
    for (const chrome of document.body.querySelectorAll(PAGE_CHROME)) {
      if (chrome.parentElement && chrome.parentElement.closest(PAGE_CHROME)) continue;  // counted with the one around it
      total -= collapse(textOf(chrome)).length;
    }
    total = Math.max(1, total);
    // the page's prose paragraphs, measured once (3,000 at most)
    const paragraphs = [];
    for (const p of document.body.querySelectorAll('p')) {
      if (paragraphs.length >= 3000) break;
      const n = textStart(p, 2000).length;
      if (n >= 25) paragraphs.push([p, n]);
    }
    // every group of teaser cards on the page (a front page has several), and their text
    const inCards = new Set();
    let text = 0;
    for (const parent of elements()) {
      if (Date.now() > deadline) break;  // decided on what was seen
      if (parent.children.length < 10) continue;
      if (closestDeep(parent, PAGE_CHROME + ',.references,.reflist')) continue;
      // alike: the same tag and the same classes, leaving out numbered ones ("post-17"), which every card has its own of
      const groups = new Map();
      const children = parent.children;
      for (let i = 0; i < children.length && i < 2000; i++) {  // the first 2,000 children stand for the rest
        const child = children[i];
        const key = child.tagName + '.' + [...child.classList].filter((c) => !/\d/.test(c)).sort().join('.');
        const group = groups.get(key);
        if (group) group.push(child);
        else groups.set(key, [child]);
      }
      if (Date.now() > deadline) break;
      for (const items of groups.values()) {
        if (items.length < 10) continue;
        // a sample of 60 decides what the group is, and stands for the rest
        const sample = items.slice(0, 60);
        // a teaser: a headline that leads to another page (a link to a place on this page, or to a mail address, is not one), and a little text
        const here = location.href.split('#')[0];
        const elsewhere = (a) => {
          try {
            return /^https?:/i.test(a.href) && a.href.split('#')[0] !== here;  // a page: not a mail address, a phone number or a script
          } catch (e) {
            return false;
          }
        };
        // the headline is the card's heading, a good part of its text, or as long as a headline is, and reads as one (a reply that links to its
        // author's name or profile is not a teaser; a short post that links to a story's title is)
        const person = (a) => {
          if (/(^|\s)author(\s|$)/i.test(a.rel || '')) return true;
          for (let at = a, i = 0; at && i < 6; i++, at = at.parentElement) {
            // a class that names the person: the word itself, or ending in it ("post-author"), or a known name ("user-name"); not "user-story"
            if ([...(at.classList || [])].some((c) => /(^|[-_])(author|byline|user|username|profile|avatar)$|^(user|author|profile)[-_]?(name|link|info)$/i.test(c))) return true;
          }
          try {
            return /\/(u|user|users|profile|profiles|people|person|author|authors|member|members|contributors?)(\/|$)|\/@[^/]+\/?$/i.test(new URL(a.href).pathname);
          } catch (e) {
            return false;
          }
        };
        const cards = sample.filter((item) => {
          const t = textStart(item, 3000).length;
          if (t < 40 || t > 1500) return false;
          let headline = 0;
          const links = item.querySelectorAll('a[href]');
          for (let i = 0; i < links.length && i < 20; i++) {
            const a = links[i];
            if (!elsewhere(a)) continue;
            const n = textStart(a, 300).length;
            if (n < 12 || person(a)) continue;
            const words = textStart(a, 300).split(' ').filter(Boolean).length;
            const reads = words >= 4 || /[\u3040-\u30ff\u3400-\u9fff\uac00-\ud7af]/.test(textStart(a, 60));  // a name is two or three words
            // in a heading it is the card's headline; elsewhere it must read as one and stand out: a good part of the card, or a headline's length
            if (a.closest('h1,h2,h3,h4,h5,h6') || (reads && (n >= t * 0.25 || n >= 30))) headline = Math.max(headline, n);
          }
          return headline >= 12;
        });
        // an article's sections are siblings with links too, but not teasers: their heading is a place on this page, linked to by the heading
        // itself or from elsewhere on the page ("#attributes"); an id on a teaser's headline that nothing links to doesn't make it a section
        const section = (item) => {
          const heading = item.querySelector('h1,h2,h3,h4');
          if (!heading) return false;
          if (heading.querySelector('a[href^="#"]')) return true;
          const id = heading.id || (heading.parentElement && heading.parentElement.id) || '';
          return !!id && !!document.querySelector('a[href="#' + CSS.escape(id) + '"]');
        };
        if (cards.filter(section).length * 2 > cards.length) continue;
        if (cards.length < 10) continue;
        let group = 0;
        for (const card of cards) group += textStart(card, 3000).length;
        text += group * (items.length / sample.length);
        for (const item of items) inCards.add(item);
        // the short rows between the cards are theirs too (a story's line of points and comments, in a row of its own); prose between them is not
        const members = new Set(items);
        let first = -1, last = -1;
        for (let i = 0; i < children.length && i < 2000; i++) {
          if (!members.has(children[i])) continue;
          if (first < 0) first = i;
          last = i;
        }
        for (let i = first + 1; i < last; i++) {
          const child = children[i];
          if (members.has(child) || inCards.has(child)) continue;
          const n = textStart(child, 400).length;
          if (n > 160 || child.matches('p') || child.querySelector('p') || !child.querySelector('a[href]')) continue;  // a line of links, not prose
          text += n;
          inCards.add(child);
        }
      }
    }
    if (!inCards.size) return false;
    let outside = 0;
    for (const [p, n] of paragraphs) {
      let inside = false;
      for (let at = p.parentElement, i = 0; at && i < 40; at = at.parentElement, i++) {
        if (inCards.has(at)) {
          inside = true;
          break;
        }
      }
      if (!inside) outside += n;
    }
    // the cards are most of the page's own text and outweigh the prose around them (an intro above a front page), or the page grew as it was
    // scrolled, has little prose besides, and the cards are a good part of it; an article with a list of related links has its own prose (in
    // paragraphs or not), which outweighs the list
    const besides = Math.max(outside, total - text);  // prose in divs and lists too
    return (text / total > 0.5 && text >= outside * 1.5) || (grew && besides < 1000 && text / total > 0.3);
  }

  function signature() {
    const blocks = new Set();
    for (const el of document.querySelectorAll('p,li,h1,h2,h3,h4,td,dd,blockquote')) {
      const t = collapse(textOf(el));
      if (t.length >= 3) blocks.add(t.slice(0, 200));
      if (blocks.size >= 400) break;
    }
    return blocks;
  }

  const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

  // A run that start() replaced stops at its next wait.
  let runs = 0;
  class Replaced extends Error {}
  const sleepFor = async (ms, token) => {
    await sleep(ms);
    if (token !== undefined && token !== runs) throw new Replaced('replaced');
  };

  async function settle(deadline, token) {
    // loaded, or 5 s at most: the person is looking at the page already
    const loaded = Math.min(deadline, Date.now() + 5000);
    while (document.readyState !== 'complete' && Date.now() < loaded) await sleepFor(100, token);
    try {
      await Promise.race([document.fonts && document.fonts.ready, sleep(1500)]);
    } catch (e) {
      // fonts are optional
    }
    // then quiet for a moment, or 3 s at most: pages with ads and live parts never go quiet
    const until = Math.min(deadline, Date.now() + 3000);
    let last = Date.now();
    const observer = new MutationObserver(() => {
      last = Date.now();
    });
    observer.observe(document.documentElement, { subtree: true, childList: true, characterData: true });
    try {
      while (Date.now() - last < LIMITS.quietMs && Date.now() < until) await sleepFor(100, token);
    } finally {
      observer.disconnect();
    }
  }

  // Loads lazy pictures: asks for them now, then scrolls through the page once and back.
  // The page is put back whatever happens: its scroll position, and the pictures it asked to load lazily.
  async function loadLazy(deadline, token) {
    const lazy = [...document.querySelectorAll('img[loading=lazy]')];
    for (const img of lazy) img.loading = 'eager';
    const start = { x: window.scrollX, y: window.scrollY };
    const before = document.documentElement.scrollHeight;
    const step = Math.max(200, window.innerHeight * 0.9);
    try {
      for (let y = 0; y < document.documentElement.scrollHeight && y < 60000 && Date.now() < deadline; y += step) {
        window.scrollTo({ left: 0, top: y, behavior: 'instant' });
        await sleepFor(120, token);
      }
      window.scrollTo({ left: start.x, top: start.y, behavior: 'instant' });
      const pending = [...document.images].filter((img) => !img.complete);
      while (pending.some((img) => !img.complete) && Date.now() < deadline) await sleepFor(100, token);
    } finally {
      window.scrollTo({ left: start.x, top: start.y, behavior: 'instant' });
      for (const img of lazy) img.loading = 'lazy';  // already asked for: putting the attribute back doesn't cancel them
    }
    return document.documentElement.scrollHeight > before * 1.25 + 400;
  }

  // ---- The walk ----

  class Walker {
    constructor(skip, reader) {
      this.skip = skip;
      this.reader = reader;
      this.targets = [];  // the elements screenshots are of: hideFixed leaves them (and what holds them) in sight
      this.visited = 0;
      this.text = 0;
      this.cut = false;
      this.assets = [];
      this.imageIds = new Map();
      this.images = 0;
      this.shots = 0;
      this.docWidth = Math.max(document.documentElement.scrollWidth, window.innerWidth);
      this.docHeight = Math.max(document.documentElement.scrollHeight, window.innerHeight);
    }

    addText(s, out) {
      if (this.cut || !s) return;
      if (this.text + s.length > LIMITS.text) {
        s = cut(s, Math.max(0, LIMITS.text - this.text));
        this.cut = true;
      }
      this.text += s.length;
      if (s) out.push(s);
    }

    // Children of an element in the composed tree: an open shadow root's content, a slot's assigned nodes.
    childrenOf(el) {
      if (el.shadowRoot) return [...el.shadowRoot.childNodes];
      if (el.tagName === 'SLOT') return el.assignedNodes({ flatten: true });
      return [...el.childNodes];
    }

    nodes(list, depth, inPre) {
      const out = [];
      for (const node of list) {
        if (this.cut) break;
        if (node.nodeType === Node.ELEMENT_NODE && ++this.visited > 60000) {  // a page of hundreds of thousands of elements: what was read
          this.cut = true;
          break;
        }
        this.node(node, depth, inPre, out);
      }
      return out;
    }

    node(item, depth, inPre, out) {
      if (item.nodeType === Node.TEXT_NODE) {
        const raw = clean(item.data);
        if (inPre) this.addText(raw, out);
        else {
          const text = raw.replace(/\s+/g, ' ');
          if (text) this.addText(text, out);
        }
        return;
      }
      if (item.nodeType !== Node.ELEMENT_NODE) return;
      const el = item;
      const tag = el.tagName.toUpperCase();
      if (SKIP.has(tag) || this.skip.has(el)) return;
      if (el.namespaceURI === 'http://www.w3.org/1998/Math/MathML') {
        if (tag === 'MATH' || el.localName === 'math') {
          const math = this.math(el, depth);
          if (math) out.push(math);
        }
        return;
      }
      const style = styleOf(el);
      if (!shown(el, style)) {
        // KaTeX keeps its MathML in a part hidden from sight; the drawn part is aria-hidden.
        const math = el.classList && el.classList.contains('katex-mathml') ? el.querySelector('math') : null;
        if (math) {
          const node = this.math(math, depth);
          if (node) out.push(node);
        }
        return;
      }
      if (this.reader && el.matches(READER_SKIP)) return;
      if (this.reader && isComments(el)) return;  // a comment thread inside the article isn't the article
      if (el.matches(CHROME)) return;
      if (el.matches(EDITOR)) {
        // the lines without the gutter of line numbers
        const lines = el.querySelectorAll('.CodeMirror-line');
        const content = el.querySelector('.cm-content,.view-lines,.ace_text-layer');
        const raw = lines.length ? [...lines].map((l) => l.innerText || l.textContent || '').join('\n') : content ? content.innerText || content.textContent || '' : el.innerText || el.textContent || '';
        const text = clean(raw).replace(/^\n+|\s+$/g, '');
        const c = [];
        this.addText(text, c);
        if (c.length) out.push({ t: 'pre', c });
        return;
      }
      if (this.reader && noiseName(el) && !el.matches('article,main,[role=main]') &&
          collapse(textOf(el)).length < 2000)
        return;
      if (AD.test(String(el.className || '') + ' ' + el.id)) return;
      if (depth >= LIMITS.depth) {
        this.addText(collapse(textOf(el)) + ' ', out);
        return;
      }
      if (el.classList && el.classList.contains('katex')) {
        const math = el.querySelector('.katex-mathml math');
        if (math) {
          const node = this.math(math, depth);
          if (node) out.push(node);
          return;
        }
      }
      if (tag === 'MJX-CONTAINER') {
        const math = el.querySelector('mjx-assistive-mml math');
        if (math) {
          const node = this.math(math, depth);
          if (node) out.push(node);
          return;
        }
        this.shot(el, 'svg', out);
        return;
      }

      switch (tag) {
        case 'IMG':
          this.image(el, out);
          return;
        case 'PICTURE': {
          const img = el.querySelector('img');
          if (img) this.image(img, out);
          return;
        }
        case 'SVG':
        case 'svg':
          this.shot(el, 'svg', out, LIMITS.minShot);
          return;
        case 'CANVAS':
          this.shot(el, el.closest(MAP_SELECTOR) ? 'map' : /chart|graph|plot/i.test(el.className + ' ' + (el.parentElement && el.parentElement.className)) ? 'chart' : 'canvas', out);
          return;
        case 'VIDEO':
          this.shot(el, 'video', out);
          return;
        case 'IFRAME':
        case 'FRAME': {
          const src = el.src || '';
          if (AD.test(el.id + ' ' + el.className + ' ' + src)) return;
          // "Open original" goes to the player or the map; an embedded page's own address is rarely useful alone, so it goes to the page
          const kind = VIDEO_FRAME.test(src) ? 'video' : MAP_FRAME.test(src) ? 'map' : 'frame';
          this.shot(el, kind, out, 100, kind === 'frame' ? '' : src);
          return;
        }
        case 'OBJECT':
        case 'EMBED':
          this.shot(el, 'embed', out, 100);
          return;
        case 'PRE': {
          const node = { t: 'pre' };
          const syntax = this.syntax(el);
          if (syntax) node.syntax = syntax;
          const text = clean(el.innerText || el.textContent || '').replace(/^\n+|\s+$/g, '');
          const c = [];
          this.addText(text, c);
          if (c.length) {
            node.c = c;
            this.common(el, node);
            out.push(node);
          }
          return;
        }
        case 'A': {
          const c = this.nodes(this.childrenOf(el), depth + 1, inPre);
          if (!c.length) return;
          const href = el.href && typeof el.href === 'string' ? el.href : '';
          const boxed = style && (BLOCK_DISPLAY.test(style.display) || /^inline-(block|flex|grid)/.test(style.display));
          if (boxed) out.push(' ');
          if (/^(https?|mailto):/i.test(href)) out.push(this.common(el, { t: 'a', href: cut(href, 4096), c }));
          else out.push(...c);
          if (boxed) out.push(' ');
          return;
        }
        case 'TABLE':
          if (this.layoutTable(el)) break;
          out.push(this.table(el, depth));
          return;
        default:
          break;
      }

      let name = SAME.has(tag) ? tag.toLowerCase() : tag in ALIAS ? ALIAS[tag] : undefined;
      if (tag === 'TABLE' || (tag.startsWith('T') && ['THEAD', 'TBODY', 'TFOOT', 'TR', 'TD', 'TH', 'CAPTION'].includes(tag) && this.layoutTable(el.closest('table')))) name = 'div';
      const c = this.nodes(this.childrenOf(el), depth + 1, inPre);
      if (name === undefined) {
        // A generic element: a block keeps its children together (the writer makes paragraphs of them); an inline one is spliced in.
        if (!c.length) return;
        if (style && BLOCK_DISPLAY.test(style.display)) out.push({ t: 'div', c });
        else if (style && /^inline-(block|flex|grid)/.test(style.display)) out.push(' ', ...c, ' ');
        else out.push(...c);
        return;
      }
      if (name === null) {
        out.push(...c);
        return;
      }
      if (!c.length && name !== 'br' && name !== 'hr') return;
      // An inline element laid out as a block or a box (links in a menu bar, tags in a row) is set apart by spaces, or its text runs into the next.
      const boxed = style && (BLOCK_DISPLAY.test(style.display) || /^inline-(block|flex|grid)/.test(style.display)) && INLINE.has(name);
      if (boxed) out.push(' ');
      const node = { t: name };
      if (c.length) node.c = c;
      if (name === 'ol') {
        const start = parseInt(el.getAttribute('start'), 10);
        if (Number.isInteger(start) && start !== 1 && Math.abs(start) <= 1000000) node.start = start;
      } else if (name === 'details') {
        if (el.open) node.open = true;
      } else if (name === 'time') {
        const dt = el.getAttribute('datetime');
        if (dt) node.datetime = cut(clean(dt), 40);
      } else if (name === 'abbr') {
        const t = el.getAttribute('title');
        if (t) node.title = cut(collapse(t), 200);
      } else if (name === 'code') {
        // inline code keeps its text only
      }
      out.push(this.common(el, node));
      if (boxed) out.push(' ');
    }

    common(el, node) {
      if (el.id && el.id.length <= 256) node.id = clean(el.id);
      if (el.hasAttribute('lang') && el.lang) node.lang = cut(clean(el.lang), 35);
      const dir = el.getAttribute('dir');
      if (dir === 'ltr' || dir === 'rtl' || dir === 'auto') node.dir = dir;
      return node;
    }

    syntax(pre) {
      const classes = [pre.className, pre.querySelector('code') && pre.querySelector('code').className].join(' ');
      const m = /(?:^|\s)(?:language|lang|highlight-source|brush:?)-?([A-Za-z0-9+#._-]{1,24})/.exec(classes);
      if (m) return m[1].toLowerCase();
      const lang = clean(pre.getAttribute('data-lang') || '');
      return /^[A-Za-z0-9+#._-]{1,24}$/.test(lang) ? lang.toLowerCase() : '';
    }

    // A table used for layout (no headers or caption, nested tables, rows of one cell, role=presentation) is read as blocks.
    layoutTable(table) {
      if (!table) return false;
      if (table.__crescentLayout !== undefined) return table.__crescentLayout;
      const role = table.getAttribute('role');
      let layout = role === 'presentation' || role === 'none';
      if (!layout) {
        // this table's own headers: a header in a table nested inside doesn't make this one a data table
        const headed = [...table.querySelectorAll('th,caption,thead')].some((x) => x.closest('table') === table);
        const nested = table.querySelector('table');
        const rows = table.rows ? [...table.rows] : [];
        const single = rows.length > 0 && rows.every((r) => r.cells.length <= 1);
        layout = !headed && (nested !== null || single);
      }
      table.__crescentLayout = layout;
      return layout;
    }

    table(el, depth) {
      const node = this.common(el, { t: 'table', c: [] });
      if (el.caption) {
        const c = this.nodes(this.childrenOf(el.caption), depth + 2, false);
        if (c.length) node.c.push({ t: 'caption', c });
      }
      const cells = (row) => {
        const out = [];
        for (const cell of row.cells) {
          const c = this.nodes(this.childrenOf(cell), depth + 4, false);  // table, section, row, cell: four elements down
          const n = { t: cell.tagName === 'TH' ? 'th' : 'td', c };
          if (cell.colSpan > 1) n.colspan = Math.min(cell.colSpan, 1000);
          if (cell.rowSpan > 1) n.rowspan = Math.min(cell.rowSpan, 1000);
          const scope = cell.getAttribute('scope');
          if (cell.tagName === 'TH' && /^(row|col|rowgroup|colgroup)$/.test(scope || '')) n.scope = scope;
          out.push(n);
          if (this.cut) break;
        }
        return { t: 'tr', c: out };
      };
      const section = (group, name) => {
        const rows = [];
        for (const row of group.rows) {
          const style = styleOf(row);
          if (!shown(row, style)) continue;
          rows.push(cells(row));
          if (rows.length >= 200 || this.cut) break;
        }
        if (rows.length) node.c.push({ t: name, c: rows });
      };
      if (el.tHead) section(el.tHead, 'thead');
      for (const body of el.tBodies) section(body, 'tbody');
      if (el.tFoot) section(el.tFoot, 'tfoot');
      return node;
    }

    math(el, depth) {
      if (this.cut) return null;
      let budget = 5000;  // elements of one formula
      let room = LIMITS.text - this.text;  // characters: what is copied is what is counted
      const convert = (n, d) => {
        if (n.nodeType === Node.TEXT_NODE) {
          const t = clean(n.data).replace(/\s+/g, ' ');
          if (!t.trim() || room <= 0) return null;
          const kept = cut(t, room);
          room -= kept.length;
          return kept;
        }
        if (n.nodeType !== Node.ELEMENT_NODE || d > 120 || --budget < 0) return null;  // the writer's parser takes 128 nested elements
        const name = n.localName;
        if (!MATH.has(name)) return null;
        if (name === 'annotation' && n.getAttribute('encoding') !== 'application/x-tex') return null;
        const out = { t: name };
        if (name === 'annotation') out.encoding = 'application/x-tex';
        if (name === 'math' && n.getAttribute('display') === 'block') out.display = 'block';
        for (const a of MATH_ATTRIBUTES) {
          const v = n.getAttribute(a);
          if (v && v.length <= 32) out[a] = clean(v);
        }
        const c = [];
        for (const child of n.childNodes) {
          const x = convert(child, d + 1);
          if (x !== null) c.push(x);
        }
        if (c.length) out.c = c;
        return out;
      };
      const node = convert(el, depth);
      this.text = LIMITS.text - room;
      if (room <= 0) this.cut = true;
      return node;
    }

    image(img, out) {
      const r = rectOf(img);
      const alt = cut(collapse(img.getAttribute('alt') || ''), 500);
      const url = img.currentSrc || img.src || '';
      const svg = /\.svg(\?|#|$)/i.test(url) || /^data:image\/svg/i.test(url);
      // a picture that failed to load: the page shows its text (drawn as text, whatever size was asked), and so does the copy
      if (img.complete && !img.naturalWidth && !svg) {
        if (alt) this.addText(' ' + alt + ' ', out);
        return;
      }
      if (r.w < LIMITS.minImage || r.h < LIMITS.minImage) return;
      // A picture in the page's furniture (a logo in a header bar) is not the page's, loaded or not.
      if (floating(img)) return;
      if (img.naturalWidth && (img.naturalWidth < LIMITS.minImage || img.naturalHeight < LIMITS.minImage)) return;  // an icon drawn large
      if (!img.complete || !img.naturalWidth || !/^(https?|data):/i.test(url) || svg || url.length > 8192) {
        // not readable as bytes (still loading, a drawing, an address too long to pass): its area, shot
        this.shot(img, 'image', out, LIMITS.minImage, '', alt);
        return;
      }
      // At most twelve times as tall as wide, and 20,000 pixels: what is read of a picture is its area on the page.
      const box = this.box(r);
      if (!box) return;  // all of it off the page
      box[3] = Math.min(box[3], box[2] * 12, 20000);
      let id = this.imageIds.get(url);
      if (!id) {
        if (this.images >= LIMITS.images) return;
        id = 'i' + ++this.images;
        this.imageIds.set(url, id);
        const kind = /\.(png|gif)(\?|#|$)/i.test(url) || /^data:image\/(png|gif)/i.test(url) ? 'graphic' : 'photo';
        this.assets.push({ id, type: 'image', kind, url, rect: box, natural: [img.naturalWidth, img.naturalHeight] });
        this.targets.push(img);
      } else {
        // the same picture again, larger (a thumbnail, then the picture itself): its larger place is where it is read
        const asset = this.assets.find((a) => a.id === id);
        if (asset && box[2] * box[3] > asset.rect[2] * asset.rect[3]) {
          asset.rect = box;
          this.targets.push(img);
        }
      }
      const node = { t: 'img', src: id };
      if (alt) node.alt = alt;
      out.push(node);
    }

    shot(el, kind, out, min = LIMITS.minShot, href = '', alt = '') {
      const r = rectOf(el);
      if (r.w < min || r.h < min) return;
      if (this.shots >= LIMITS.shots) return;
      const box = this.box(r);
      if (!box) return;  // all of it off the page
      const id = 's' + ++this.shots;
      // At most shotHeight tall at the writer's width, for the width that is captured: a taller part keeps its top.
      const scale = Math.min(1, LIMITS.shotWidth / Math.max(1, box[2]));
      box[3] = Math.min(box[3], Math.floor(LIMITS.shotHeight / scale));
      this.assets.push({ id, type: 'shot', kind: kind === 'image' || kind === 'video' ? 'photo' : 'graphic', rect: box });
      this.targets.push(el);
      const label = alt || collapse(el.getAttribute('aria-label') || el.getAttribute('title') || '');
      const node = { t: 'shot', src: id, kind };
      if (label) node.alt = cut(label, 300);
      if (/^https?:/i.test(href)) node.href = cut(href, 4096);
      out.push(node);
    }

    // The area to capture, in CSS pixels of the document at the scroll position the run leaves the page at (the app captures without scrolling, so
    // an element fixed to the view is captured where it is now: its place in the view plus the scroll). The part off the page's top or left is cut,
    // and so is the part past its right.
    box(r) {
      let x = Math.round(r.x);
      let y = Math.round(r.y);
      let w = Math.round(r.w);
      let h = Math.round(r.h);
      if (x < 0) {
        w += x;
        x = 0;
      }
      if (y < 0) {
        h += y;
        y = 0;
      }
      w = Math.min(w, Math.round(this.docWidth) - x);
      h = Math.min(h, Math.round(this.docHeight) - y);  // a box moved past the page's end (a transform of 1e21px) is cut to it, or dropped
      if (!(w >= 1 && h >= 1) || ![x, y, w, h].every(Number.isSafeInteger)) return null;  // all of it off the page
      return [x, y, w, h];
    }
  }

  // Drops the article's own leading title (the header shows it) when it repeats the title.
  function dropLeadingTitle(blocks, title) {
    for (let i = 0; i < blocks.length; i++) {
      const b = blocks[i];
      if (typeof b === 'string') {
        if (b.trim()) return;
        continue;
      }
      if (b.t === 'div' && b.c) return dropLeadingTitle(b.c, title);
      if (b.t === 'h1' || b.t === 'h2') {
        const plain = (t) => collapse(t).toLowerCase().replace(/[^\p{L}\p{N} ]+/gu, '').trim();
        const text = plain(JSON.stringify(b.c || []).replace(/"[a-z]+":|[{}[\],"]/g, ' '));
        const whole = plain(title);
        // the title itself, or most of it (a site's name after it): not a word that happens to be in it
        if (text && (text === whole || (whole.includes(text) && text.length >= whole.length * 0.6))) blocks.splice(i, 1);
      }
      return;
    }
  }

  // A picture opened as a page: the picture itself, as the app reads any picture (from what the page loaded, or its area on the screen).
  async function picture(refuse) {
    const img = document.images[0];
    const deadline = Date.now() + 10000;
    while (img && !img.complete && Date.now() < deadline) await sleep(100);
    if (!img || !img.naturalWidth) return refuse('error');
    // The file's size when the browser reports it. When it doesn't (0), the pixel limit decides: the copy is a picture of what is shown, so the
    // pixels, not the file, are what it costs.
    const entry = (performance.getEntriesByType && performance.getEntriesByType('navigation')[0]) || null;
    const bytes = entry ? entry.decodedBodySize || entry.encodedBodySize || 0 : 0;
    if (bytes > PICTURE.bytes || img.naturalWidth * img.naturalHeight > PICTURE.pixels) return refuse('image-large');
    const url = img.currentSrc || img.src || location.href;
    const file = location.pathname.split('/').pop() || '';
    let decoded = file;
    try {
      decoded = decodeURIComponent(file);
    } catch (e) {
      decoded = file;  // a "%" that isn't an escape ("100%done.png"): the name as written
    }
    const name = cut(collapse(decoded) || location.hostname, 300);
    const walker = new Walker(new Set(), false);
    const blocks = [];
    walker.image(img, blocks);
    if (!walker.assets.length) {  // too small to be a picture, or an address too long: its area
      walker.shot(img, 'image', blocks, 1, '', name);
    }
    if (!walker.assets.length) return refuse('empty');
    targets = walker.targets;
    return JSON.stringify({
      v: 1, mode: 'page', url: location.href, title: name, capturedAt: Date.now(),
      blocks: [{ t: 'figure', c: [...blocks, { t: 'figcaption', c: [name] }] }], assets: walker.assets, readerAvailable: false,
    });
  }

  // ---- The interface ----

  function precheck() {
    const code = quickCheck();
    let readerAvailable = false;
    try {
      readerAvailable = !code && findArticle() !== null;
    } catch (e) {
      readerAvailable = false;
    }
    return JSON.stringify({ ok: !code, code: code || '', message: code ? MESSAGES[code] : '', readerAvailable });
  }

  async function run(options) {
    options = options || {};
    const token = ++runs;
    const mode = options.mode === 'reader' ? 'reader' : 'page';
    const started = Date.now();
    const refuse = (code) => JSON.stringify({ v: 1, refused: { code, message: MESSAGES[code] } });
    const timing = {};
    let mark = Date.now();
    const lap = (name) => {
      const now = Date.now();
      timing[name] = now - mark;
      mark = now;
    };
    if (location.protocol !== 'http:' && location.protocol !== 'https:') return refuse('scheme');
    if (/^image\//i.test(document.contentType || '')) return picture(refuse);
    // the page as it settles (a loading screen is not the page), then the checks
    await settle(started + LIMITS.settleMs, token);
    lap('settle');
    const grew = options.scroll === false ? false : await loadLazy(Date.now() + LIMITS.scrollMs, token);
    lap('scroll');
    const code = quickCheck();
    if (code) return refuse(code);
    lap('check');
    const feed = looksLikeFeed(grew);
    lap('feed');
    if (feed) return refuse('feed');
    // two looks 2 s apart once it has settled: blocks gone or new in over 30% of them is a page that keeps changing
    const first = signature();
    await sleepFor(2000, token);
    const second = signature();
    if (Math.max(first.size, second.size) >= 8) {
      let changed = 0;
      for (const t of first) if (!second.has(t)) changed++;
      for (const t of second) if (!first.has(t)) changed++;
      if (changed / Math.max(first.size, second.size) > 0.3) return refuse('changing');
    }

    lap('changing');
    const info = meta();
    const layer = layers();
    lap('layers');
    const article = findArticle();
    lap('article');
    if (mode === 'reader' && !article) return refuse('no-article');
    const walker = new Walker(layer.skip, mode === 'reader');
    const root = mode === 'reader' ? article : document.body;
    let blocks = walker.nodes(walker.childrenOf(root), 0, false);
    targets = walker.targets;
    if (mode === 'reader') dropLeadingTitle(blocks, info.title);
    lap('walk');
    const hasText = walker.text > 0;
    if (!hasText && !walker.assets.length) return refuse('empty');
    const notes = [];
    if (layer.paywall || info.paywalled) notes.push('preview');
    if (walker.cut) notes.push('shortened');
    const result = {
      v: 1,
      mode,
      url: location.href,
      title: info.title,
      capturedAt: Date.now(),
      blocks,
      assets: walker.assets,
      readerAvailable: article !== null,
      timing,
    };
    if (info.site) result.site = info.site;
    if (info.byline) result.byline = info.byline;
    if (info.published) result.published = info.published;
    if (info.lang) result.lang = info.lang;
    if (info.dir === 'ltr' || info.dir === 'rtl' || info.dir === 'auto') result.dir = info.dir;
    if (notes.length) result.notes = notes;
    return JSON.stringify(result);
  }

  const hidden = [];
  let targets = [];  // what the last run's screenshots are of
  function hideFixed(hide) {
    if (hide) {
      const shownAgain = new Set();
      for (const el of layers().fixed) {
        // a layer that is a screenshot's element, or inside one, stays as it is
        if (targets.some((t) => t === el || holds(t, el))) continue;
        hidden.push([el, el.style.getPropertyValue('visibility'), el.style.getPropertyPriority('visibility')]);
        el.style.setProperty('visibility', 'hidden', 'important');
        // what a screenshot is of inside it (a chart in a fixed rail, a player in its frame) is shown again: a child's visibility beats its parent's
        for (const t of targets) {
          if (shownAgain.has(t) || !holds(el, t)) continue;
          shownAgain.add(t);
          hidden.push([t, t.style.getPropertyValue('visibility'), t.style.getPropertyPriority('visibility')]);
          t.style.setProperty('visibility', 'visible', 'important');
        }
      }
    } else {
      while (hidden.length) {
        const [el, value, priority] = hidden.pop();
        if (value) el.style.setProperty('visibility', value, priority);
        else el.style.removeProperty('visibility');
      }
    }
    return hidden.length;
  }

  // For hosts that can't wait for a promise (Chromium's isolated-world call returns at once): start() begins a run, poll() returns null until its
  // JSON is ready. A new start() replaces the run before it.
  let current = 0;
  let done = null;
  function start(options) {
    const run_id = ++current;
    done = null;
    run(options).then(
      (json) => {
        if (run_id === current) done = json;
      },
      (error) => {
        if (error instanceof Replaced) return;
        if (run_id === current) done = JSON.stringify({ v: 1, refused: { code: 'error', message: MESSAGES.error, detail: cut(clean(String((error && error.message) || error)), 300) } });
      });
    return 'started';
  }
  function poll() {
    return done;
  }

  globalThis.__crescentSnapshot = Object.freeze({ version: 1, precheck, run, start, poll, hideFixed });
  return 'ready';
})();
