#!/usr/bin/env python3
"""A static check: nothing under chromium/crescent/ paints a scroll bar through NativeTheme.

views::ScrollBarViews (and anything else that draws scroll parts with NativeTheme::Paint) aborts on
macOS: NativeThemeMac does not handle those parts. Crescent's own bar (subtle_scroll.cc) is used instead.
"""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1] / 'chromium/crescent'
banned = [re.compile(r'\bScrollBarViews\b'), re.compile(r'scroll_bar_views\.h'),
          re.compile(r'NativeTheme::(kScrollbar|ScrollbarPart)|ScrollbarTrackExtraParams|ScrollbarThumbExtraParams')]
bad = []
for path in sorted(root.glob('*.cc')) + sorted(root.glob('*.h')) + sorted(root.glob('*.mm')):
    if path.name.endswith('smoke.cc'):
        continue
    for number, line in enumerate(path.read_text(errors='replace').splitlines(), 1):
        if line.lstrip().startswith('//'):
            continue
        if any(pattern.search(line) for pattern in banned):
            bad.append(f'{path.name}:{number}: {line.strip()}')
if bad:
    sys.exit('Scroll bars painted through NativeTheme (aborts on macOS):\n' + '\n'.join(bad))
print('NO_NATIVE_SCROLLBARS_PASS')
