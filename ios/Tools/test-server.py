#!/usr/bin/env python3
"""A tiny local web server for Crescent's UI tests and manual checks.

  /            a short page
  /long        a tall page (to scroll the bottom bar away)
  /page/<n>    page titled "Page <n>"
  /links       a page with a link and a linked picture (for the menu a long press shows)
  /set?k=v     sets a cookie
  /echo        shows the cookies it received (the title too)
  /demo/<name> a styled article, for screenshots (slow-reading, design-notes, trail-map, pasta, field-guide)
  /media/clip.mp4  a "video" (type video/mp4), and /feed.xml an RSS feed: pages a Snapshot refuses
  /slow        a page that takes 12 seconds to answer (still loading)
  /probe       a script from a path EasyList blocks and a banner the Cookie List hides; says whether the script was stopped (for the per-site blocking switch)
  /blocking    loads scripts from real ad and tracker hosts and shows a cookie banner, then says which were stopped (needs the internet to tell "stopped" from "loaded")
  /fixtures/<file>  a page of the repository's tests/snapshot-pages (the Snapshot extractor's fixtures), when it has them
  /img/<w>x<h>.png  a picture of that size (up to 8000 a side), which those fixtures use; a name may carry more after the size: /img/640x360-100%done.png

Usage: python3 -I test-server.py [port [address]]   (default 8765 on 127.0.0.1)
"""
import base64
import http.server
import mimetypes
import re
import struct
import zlib
import pathlib
import sys
import time
import urllib.parse

# the extractor's fixtures: <repo>/tests/snapshot-pages (ios/Tools/test-server.py is two levels down)
FIXTURES = pathlib.Path(__file__).resolve().parents[2] / "tests" / "snapshot-pages"


DEMO = {
    "slow-reading": ("The case for slow reading", "Essay", "#6d4cff", "#ffd9c2",
                     ["Some of the best ideas begin without a plan. Follow a link, keep a note, and leave a little room for the unexpected.",
                      "A page read slowly stays with you longer than ten skimmed in a hurry. The trick is to make slowing down easy."]),
    "design-notes": ("Notes on a calmer interface", "Design", "#0f8f7a", "#d4f3ea",
                     ["A calm interface does less at once. It keeps the thing you are doing in front and everything else one gesture away.",
                      "Colour belongs to places, not to decoration: each space gets its own, so you always know where you are."]),
    "trail-map": ("A weekend on the coast path", "Travel", "#d4572b", "#ffe3d1",
                  ["Two days, forty kilometres, and a pack light enough to forget. The path hugs the cliff and drops to a cove every few hours.",
                   "Start early, carry water, and book the last night in the village at the end of the line."]),
    "pasta": ("Brown butter and sage, no hurry", "Kitchen", "#a8681b", "#fbeccc",
              ["Melt the butter slowly until it smells like toasted nuts, then add the sage and let it crisp for a minute.",
               "Toss the pasta in the pan with a ladle of its water. The sauce should coat it, not pool under it."]),
    "field-guide": ("A field guide to small birds", "Nature", "#2d6fd6", "#dbe8ff",
                    ["Most small birds are identified by what they do, not what they look like: how they perch, how they fly, how they sing.",
                     "Watch for ten minutes before you reach for the book. The bird will tell you more than the page."]),
}


def demo_page(slug):
    title, kicker, accent, tint, paragraphs = DEMO[slug]
    body = "".join(f"<p>{p}</p>" for p in paragraphs)
    hero = (f"<svg viewBox='0 0 400 180' width='100%' style='border-radius:20px;display:block'>"
            f"<rect width='400' height='180' fill='{tint}'/><circle cx='292' cy='62' r='30' fill='{accent}' opacity='.55'/>"
            f"<path d='M0 140 Q90 70 190 120 T400 100 V180 H0Z' fill='{accent}' opacity='.35'/>"
            f"<path d='M0 160 Q110 110 220 150 T400 135 V180 H0Z' fill='{accent}' opacity='.6'/></svg>")
    html = (f"<h6 style='color:{accent}'>{kicker}</h6><h1>{title}</h1>{hero}{body}"
            f"<style>body{{font:19px/1.5 Georgia,serif;background:#fffaf3;color:#2b2118;margin:0;padding:28px 24px}}"
            f"h1{{font:700 34px/1.1 Georgia,serif;margin:6px 0 20px}}h6{{font:600 13px -apple-system;letter-spacing:.12em;"
            f"text-transform:uppercase;margin:0}}p{{margin:18px 0}}</style>")
    return title, html


def png(w, h):
    """A PNG of any size, as the extractor's fixtures ask for /img/<w>x<h>.png. Up to 2000 a side it is a gradient across and down; larger ones (the
    picture-page limit is 50 megapixels, so a test needs 7100 x 7100) change only down the page, written a row at a time, so they cost no memory."""
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)
    packer = zlib.compressobj(6)
    parts = []
    if w <= 2000 and h <= 2000:
        for y in range(h):
            row = bytearray([0])
            for x in range(w):
                row += bytes((x * 255 // w, y * 255 // h, 160))
            parts.append(packer.compress(bytes(row)))
    else:
        for y in range(h):
            parts.append(packer.compress(b"\x00" + bytes((90, y * 255 // h, 160)) * w))
    parts.append(packer.flush())
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", b"".join(parts)) + chunk(b"IEND", b""))


def sample_pdf(pages):
    """A small PDF of text pages ("Chapter N" and two paragraphs), built by hand: a Snapshot of a PDF reads its text."""
    objects = []
    kids = []
    font_id = 3 + 2 * pages
    for n in range(1, pages + 1):
        page_id, content_id = 3 + 2 * (n - 1), 4 + 2 * (n - 1)
        kids.append(f"{page_id} 0 R")
        lines = [(54, 720, 26, f"Chapter {n}"),
                 (54, 680, 12, f"Paragraph one of chapter {n}. The quick brown fox jumps over the lazy dog."),
                 (54, 660, 12, "It keeps running through the long grass until the end of the line."),
                 (54, 620, 12, f"Paragraph two of chapter {n}. A second paragraph, a little further down.")]
        stream = "BT " + " ".join(f"/F1 {size} Tf 1 0 0 1 {x} {y} Tm ({text}) Tj" for x, y, size, text in lines) + " ET"
        objects.append((page_id, f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents {content_id} 0 R /Resources << /Font << /F1 {font_id} 0 R >> >> >>"))
        objects.append((content_id, f"<< /Length {len(stream)} >>\nstream\n{stream}\nendstream"))
    objects.append((1, "<< /Type /Catalog /Pages 2 0 R >>"))
    objects.append((2, f"<< /Type /Pages /Kids [{' '.join(kids)}] /Count {pages} >>"))
    objects.append((font_id, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"))
    objects.append((font_id + 1, "<< /Title (Sample report) >>"))
    body = b"%PDF-1.4\n"
    offsets = {}
    for number, text in sorted(objects):
        offsets[number] = len(body)
        body += f"{number} 0 obj\n{text}\nendobj\n".encode()
    xref = len(body)
    count = max(offsets) + 1
    body += f"xref\n0 {count}\n0000000000 65535 f \n".encode()
    for number in range(1, count):
        body += f"{offsets[number]:010d} 00000 n \n".encode()
    body += f"trailer\n<< /Size {count} /Root 1 0 R /Info {font_id + 1} 0 R >>\nstartxref\n{xref}\n%%EOF\n".encode()
    return body


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        parts = urllib.parse.urlsplit(self.path)
        path, query = parts.path, parts.query
        headers = {"Content-Type": "text/html; charset=utf-8"}
        cookie = self.headers.get("Cookie", "")
        if path == "/set":
            headers["Set-Cookie"] = f"{query}; Path=/; Max-Age=3600"
            title, body = "set", f"<h1>cookie set</h1><p>{query}</p>"
        elif path == "/visited-icon":
            icon = base64.b64encode(png(20, 20)).decode("ascii")
            title = "Visited icon"
            body = f"<link rel='icon' href='data:image/png;base64,{icon}'><h1>Visited icon</h1>"
        elif path == "/echo":
            title, body = f"cookies:{cookie}", f"<h1>cookies</h1><p id=c>{cookie or '(none)'}</p>"
        elif path == "/long":
            title = "Long page"
            body = "<h1>Long page</h1>" + "".join(f"<p>Paragraph {i}. " + "The quick brown fox jumps over the lazy dog. " * 6 + "</p>" for i in range(200))
        elif path.startswith("/file/"):
            # a file to save: Content-Disposition: attachment with the name in the path (Settings > Downloads)
            name = urllib.parse.unquote(path[len("/file/"):]) or "file.txt"
            data = (f"A file from the Crescent test server: {name}\n" * 400).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Disposition", f'attachment; filename="{name}"')
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        elif path in ("/media/clip.mp4", "/feed.xml"):
            data = b"\x00\x00\x00\x18ftypmp42" if path.endswith(".mp4") else (
                b"<?xml version='1.0'?><rss version='2.0'><channel><title>Feed</title><item><title>One</title></item></channel></rss>")
            self.send_response(200)
            self.send_header("Content-Type", "video/mp4" if path.endswith(".mp4") else "application/rss+xml")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        elif path == "/media/sample.pdf":
            data = sample_pdf(3)
            self.send_response(200)
            self.send_header("Content-Type", "application/pdf")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        elif re.fullmatch(r"/img/\d+x\d+(?:-[^/]*)?\.png", path):      # (a name may carry more after the size: "640x360-100%done.png")
            size = re.match(r"/img/(\d+)x(\d+)", path)
            data = png(min(int(size.group(1)), 8000), min(int(size.group(2)), 8000))
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        elif path == "/slow":
            time.sleep(12)
            title, body = "Slow page", "<h1>Slow page</h1><p>This page took a while.</p>"
        elif path.startswith("/fixtures/"):
            # a file of the extractor's fixtures, byte for byte (no wrapper), with the type its name gives
            target = (FIXTURES / urllib.parse.unquote(path[len("/fixtures/"):])).resolve()
            if FIXTURES.resolve() not in target.parents or not target.is_file():
                self.send_error(404)
                return
            data = target.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", mimetypes.guess_type(target.name)[0] or "application/octet-stream")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        elif path.startswith("/demo/") and path.split("/")[-1] in DEMO:
            title, body = demo_page(path.split("/")[-1])
        elif path == "/blocking":
            # Manual check of Block Ads, Block Trackers and Block Cookie Banners with the app's own lists (Settings > Global Site Settings). Each script comes from a
            # host the bundled lists name; "loaded" means the request was made and answered, "stopped" that it was refused. "net" is a control that no list names:
            # if it says offline, a "stopped" proves nothing.
            title = "Blocking check"
            body = """<h1>Blocking check</h1>
<div id="onetrust-banner-sdk" style="background:#fbd5e5;padding:14px;border-radius:10px;margin:10px 0">A cookie banner. With Block Cookie Banners on you do not see this.</div>
<table id="r" style="font-size:15px;border-collapse:collapse;width:100%"></table>
<p id="summary" style="font:700 22px -apple-system;margin-top:18px">checking…</p>
<script>
const checks = [
  ["ad", "https://securepubads.g.doubleclick.net/tag/js/gpt.js"],
  ["ad", "https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js"],
  ["tracker", "https://www.google-analytics.com/analytics.js"],
  ["tracker", "https://www.googletagmanager.com/gtag/js?id=G-CRESCENT"],
];
const rows = document.getElementById("r");
const results = {ad: [], tracker: []};
function show(kind, url, state) {
  const tr = document.createElement("tr");
  tr.innerHTML = "<td style='padding:4px 10px 4px 0'>" + kind + "</td><td style='padding:4px 10px 4px 0'>" + new URL(url).hostname + "</td><td><b>" + state + "</b></td>";
  rows.appendChild(tr);
}
function load(kind, url) {
  return new Promise(done => {
    const s = document.createElement("script");
    s.src = url;
    s.onload = () => { results[kind].push("loaded"); show(kind, url, "loaded"); done(); };
    s.onerror = () => { results[kind].push("stopped"); show(kind, url, "stopped"); done(); };
    document.head.appendChild(s);
  });
}
async function run() {
  let net = "offline";
  try { await fetch("https://example.com/", {mode: "no-cors", cache: "no-store"}); net = "ok"; } catch (e) {}
  for (const [kind, url] of checks) await Promise.race([load(kind, url), new Promise(r => setTimeout(r, 8000))]);
  const banner = getComputedStyle(document.getElementById("onetrust-banner-sdk")).display === "none" ? "hidden" : "shown";
  const word = list => !list.length ? "no answer" : list.every(x => x === "stopped") ? "stopped" : list.every(x => x === "loaded") ? "loaded" : "mixed";
  const text = "ads " + word(results.ad) + ", trackers " + word(results.tracker) + ", banner " + banner + ", net " + net;
  document.getElementById("summary").textContent = text;
  document.title = "Blocking: " + text;
}
run();
</script>"""
        elif path == "/probe":
            # For the per-site blocking switch: a script from a path EasyList blocks (/jquery.popunder.js) and a banner the Cookie List hides; the page says what happened.
            title = "Probe"
            body = """<h1>Probe</h1><p id="r">checking…</p>
<div id="onetrust-banner-sdk" style="background:#fbd5e5;padding:14px;border-radius:10px">A cookie banner</div>
<script>
window.__adRan = false;
const s = document.createElement("script");
s.src = "/jquery.popunder.js";
s.onload = () => { document.getElementById("r").textContent = "ad: loaded"; };
s.onerror = () => { document.getElementById("r").textContent = "ad: stopped"; };
document.head.appendChild(s);
</script>"""
        elif path == "/jquery.popunder.js":
            self.send_response(200)
            self.send_header("Content-Type", "application/javascript")
            data = b"window.__adRan = true;"
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        elif path == "/links":
            title, body = "Links", ("<h1>Links</h1><p><a href='/page/9' style='font-size:28px'>Open page nine</a></p>"
                                    "<p><a href='/page/10'><img src='/img/240x120.png' width=240 height=120 alt='Linked picture'></a></p>")
        elif path.startswith("/page/"):
            n = path.split("/")[-1]
            title, body = f"Page {n}", f"<h1>Page {n}</h1><p>This is page {n} of the Crescent test server.</p>"
        else:
            title, body = "Crescent test home", "<h1>Crescent test home</h1><p>Served from your own computer.</p>"
        html = (f"<!doctype html><html><head><meta name=viewport content='width=device-width,initial-scale=1'>"
                f"<title>{title}</title><style>body{{font:18px -apple-system;margin:24px;line-height:1.4}}</style></head>"
                f"<body>{body}</body></html>").encode()
        self.send_response(200)
        for k, v in headers.items():
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(html)))
        self.end_headers()
        self.wfile.write(html)


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
    # A second argument is the address to listen on. EasyList turns generic element hiding off on 127.0.0.1, localhost and private addresses itself
    # (`@@://127.0.0.1$generichide`), so to see the real lists hide a banner on /blocking, reach the server at an address they do not name (the Mac's
    # tailnet address, or http://[::1]:PORT with "::1" here). The ad and tracker blocks apply on any address.
    host = sys.argv[2] if len(sys.argv) > 2 else "127.0.0.1"
    http.server.ThreadingHTTPServer((host, port), Handler).serve_forever()
