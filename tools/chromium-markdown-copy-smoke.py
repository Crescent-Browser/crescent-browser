#!/usr/bin/env python3
"""Roundtrip actual Chromium formatter output through a pinned CommonMark parser.

Test-only dependency: commonmark==0.9.1 in build/markdown-parser-test.
No browser or clipboard is launched; all URLs and titles are synthetic.
"""
from pathlib import Path
import json
import subprocess
import sys
import importlib.metadata

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'build/markdown-parser-test'))
import commonmark
from commonmark.common import normalize_uri
assert importlib.metadata.version('commonmark') == '0.9.1'
result = subprocess.run([str(root / '.cache/chromium/src/out/Crescent/link_copy_smoke'), '--markdown-cases'], capture_output=True, text=True, check=True)
cases = [json.loads(line) for line in result.stdout.splitlines() if line.startswith('{')]
assert len(cases) == 8
for case in cases:
    ast = commonmark.Parser().parse(case['markdown'])
    nodes = [node for node, entering in ast.walker() if entering]
    links = [node for node in nodes if node.t == 'link']
    assert len(links) == 1, 'Formatter must yield exactly one Markdown link'
    assert all(node.t in ('document', 'paragraph', 'link', 'text') for node in nodes), 'Title must be literal text'
    assert links[0].destination == normalize_uri(case['target']), 'Link destination changed during parsing'
    assert ''.join(node.literal for node in nodes if node.t == 'text') == case['label'], 'Rendered title differs'
print('MARKDOWN_COPY_ROUNDTRIP_PASS (8 cases; commonmark 0.9.1)')
