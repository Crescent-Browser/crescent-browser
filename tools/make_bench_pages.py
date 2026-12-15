#!/usr/bin/env python3
"""Write the benchmark's static page set: tests/fixtures/bench-pages/page0 ... page9.

  python3 tools/make_bench_pages.py            rewrite the committed set
  python3 tools/make_bench_pages.py --check    exit 1 if the committed set differs from what this script writes

Each page is an HTML document with a stylesheet, a little script and one PNG image, 50 KiB (page0) to 300 KiB (page9) in
total. tools/benchmark_browser.py serves page N % 10 to the site benchN.test, so ten tabs are ten registrable domains.

The output is byte-for-byte deterministic on every Python version: the text comes from a fixed word list and a fixed
linear congruential generator, and the PNG uses stored (uncompressed) deflate blocks written here, so it does not depend
on the zlib library's compressor. The script never touches the title, the favicon, timers, audio or notifications after
load, because each of those makes Chromium refuse a proactive discard (`discard_eligibility_policy.cc`).
"""
import argparse
from pathlib import Path
import struct
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'tests' / 'fixtures' / 'bench-pages'
PAGES = 10
FILES = ('index.html', 'style.css', 'app.js', 'image.png')
MIN_BYTES = 50 * 1024
MAX_BYTES = 300 * 1024
IMAGE_WIDTH = 256
WORDS = ('alpha bravo cedar delta ember fable grove harbor island juniper kettle lumen meadow north orbit prairie quartz '
         'river summit timber umber valley willow xenon yonder zephyr').split()


def target_bytes(index):
    """The page's total size: evenly spaced from 50 KiB to 300 KiB."""
    return MIN_BYTES + round(index * (MAX_BYTES - MIN_BYTES) / (PAGES - 1))


def words(seed, count):
    """`count` words from a fixed generator (not `random`, whose algorithms may change between versions)."""
    state, out = seed * 2654435761 % 2 ** 32 or 1, []
    for _ in range(count):
        state = (1103515245 * state + 12345) % 2 ** 31
        out.append(WORDS[state % len(WORDS)])
    return out


def stored_deflate(data):
    """A zlib stream of stored blocks: no compressor, so the bytes are the same everywhere."""
    out = bytearray(b'\x78\x01')
    blocks = [data[i:i + 65535] for i in range(0, len(data), 65535)] or [b'']
    for number, block in enumerate(blocks):
        out.append(1 if number == len(blocks) - 1 else 0)
        out += struct.pack('<HH', len(block), len(block) ^ 0xFFFF)
        out += block
    out += struct.pack('>I', zlib.adler32(data) & 0xFFFFFFFF)
    return bytes(out)


def png(width, height, index):
    """An RGB PNG with a per-page block pattern."""
    rows = bytearray()
    for y in range(height):
        rows.append(0)  # filter: none
        for x in range(width):
            # 32-pixel blocks: the same decoded size as noise, but the committed file stays small in git.
            bx, by = x // 32, y // 32
            rows += bytes(((bx * 37 + by * 59 + index * 29) % 256, ((bx ^ by) * 41) & 255, (by * 23 + index * 11) % 256))

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xFFFFFFFF)
    header = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', stored_deflate(bytes(rows))) + chunk(b'IEND', b'')


def png_size(width, height):
    rows = height * (1 + 3 * width)
    blocks = max(1, -(-rows // 65535))
    return 8 + (12 + 13) + (12 + 2 + 5 * blocks + rows + 4) + 12


def stylesheet(index):
    hue = index * 36
    rules = [f':root {{ --accent: hsl({hue} 60% 40%); --paper: hsl({hue} 30% 97%); }}',
             'body { margin: 0; font: 16px/1.5 -apple-system, system-ui, sans-serif; background: var(--paper); '
             'color: #222; }',
             'header { padding: 24px 32px; background: var(--accent); color: white; }',
             'main { display: grid; grid-template-columns: 2fr 1fr; gap: 24px; padding: 24px 32px; max-width: 1100px; }',
             'article p { margin: 0 0 12px; }',
             'aside { border-left: 4px solid var(--accent); padding-left: 16px; }',
             'figure { margin: 0 0 16px; } figure img { width: 100%; image-rendering: pixelated; }',
             '.ready article { opacity: 1; } article { opacity: .98; }']
    for n in range(40):
        rules.append(f'.c{index}-{n} {{ color: hsl({(hue + n * 9) % 360} 40% 30%); padding: {n % 7}px; }}')
    return ('\n'.join(rules) + '\n').encode()


def script(index):
    return (f"""// Bench page {index}: a little work at load, nothing afterwards.
document.addEventListener('DOMContentLoaded', () => {{
  const paragraphs = document.querySelectorAll('article p');
  let count = 0;
  for (const p of paragraphs) count += p.textContent.split(/\\s+/).length;
  document.body.dataset.words = String(count);
  document.body.classList.add('ready');
  const list = document.getElementById('toc');
  paragraphs.forEach((p, n) => {{
    if (n % 4) return;
    const item = document.createElement('li');
    item.textContent = p.textContent.slice(0, 24);
    list.appendChild(item);
  }});
  document.getElementById('more').addEventListener('click', () => {{
    document.body.classList.toggle('expanded');
  }});
}});
""").encode()


def html(index, paragraphs, height):
    body = []
    for n in range(paragraphs):
        text = ' '.join(words(index * 1000 + n, 90)).capitalize()
        body.append(f'<p class="c{index}-{n % 40}">{text}.</p>')
    return (f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Bench page {index}</title>
<link rel="icon" href="data:,">
<link rel="stylesheet" href="style.css">
<script src="app.js" defer></script>
</head>
<body>
<header><h1>Bench page {index}</h1><p>A static page of the benchmark's page set.</p></header>
<main>
<article>
<figure><img src="image.png" width="{IMAGE_WIDTH}" height="{height}" alt="A generated pattern"></figure>
{chr(10).join(body)}
</article>
<aside><h2>Contents</h2><ul id="toc"></ul><button id="more" type="button">More</button></aside>
</main>
</body>
</html>
""").encode()


def page_files(index):
    """{file name: bytes} for page `index`, sized so the four files add up to target_bytes(index)."""
    css, js = stylesheet(index), script(index)
    paragraphs = 12 + 3 * index
    probe = html(index, paragraphs, 100)
    remaining = target_bytes(index) - len(css) - len(js) - len(probe)
    height = 1
    while png_size(IMAGE_WIDTH, height + 1) <= remaining:
        height += 1
    document = html(index, paragraphs, height)
    # The height attribute's digit count can differ from the probe's: pad the document with a comment to land exactly.
    shortfall = target_bytes(index) - len(css) - len(js) - len(document) - png_size(IMAGE_WIDTH, height)
    if shortfall >= len('<!---->\n'):
        document = document.replace(b'</body>', b'<!--' + b'.' * (shortfall - len('<!---->\n')) + b'-->\n</body>')
    files = {'index.html': document, 'style.css': css, 'app.js': js, 'image.png': png(IMAGE_WIDTH, height, index)}
    assert len(files['image.png']) == png_size(IMAGE_WIDTH, height)
    return files


def all_pages():
    return {f'page{index}': page_files(index) for index in range(PAGES)}


def differences(out=OUT):
    """Paths under `out` that do not match what this script writes (missing, changed or extra)."""
    expected = {f'{page}/{name}': data for page, files in all_pages().items() for name, data in files.items()}
    found = {str(p.relative_to(out)): p for p in out.rglob('*') if p.is_file()} if out.is_dir() else {}
    wrong = [name for name, data in expected.items() if name not in found or found[name].read_bytes() != data]
    return sorted(wrong + [name for name in found if name not in expected])


def write(out=OUT):
    for page, files in all_pages().items():
        (out / page).mkdir(parents=True, exist_ok=True)
        for name, data in files.items():
            (out / page / name).write_bytes(data)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', help='only compare the committed set with what would be written')
    parser.add_argument('--out', default=str(OUT))
    args = parser.parse_args(argv)
    out = Path(args.out)
    if args.check:
        wrong = differences(out)
        for name in wrong:
            print(f'differs: {name}')
        return 1 if wrong else 0
    write(out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
