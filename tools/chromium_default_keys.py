#!/usr/bin/env python3
"""Reads Chromium's own default keys out of the browser sources, and keeps them in tests/fixtures/chromium_default_keys.json.

    python3 tools/chromium_default_keys.py            # write the file from the checkout
    python3 tools/chromium_default_keys.py --check    # fail (exit 1) when the file is out of date
    python3 tools/chromium_default_keys.py --android  # record Android's table, in order (see below)

Crescent's default keys come from the command registry (native/core/config/command_registry_table.h). The browser puts them into Chromium's three accelerator
tables when it starts (chromium/crescent/default_keys.h), so what stands in those tables in the sources is Chromium's own. This file keeps a copy of it, so that
tests/command_registry_defaults_test.py can say, without a checkout, what Crescent changes (and that keybindings.toml's preset "chrome" gives it all back).
After a move to a new Chromium, run this: a key Chromium added or moved shows up as a difference, which the registry or the preset then has to answer.

The file also keeps the commands of the main menu's items ("menu_items"), Crescent's among them, for the test that each item shows its command's first key.

Android's table is not the registry's: its rows stay in the patch to accelerator_table.cc, and tests/fixtures/android_accelerators.json records the whole table,
in order, as it was before the registry filled the desktop tables. Only --android writes it, for a new Chromium or a deliberate change to Android's keys.

The checkout is $CRESCENT_CHROMIUM_SRC, else .cache/chromium/src, with Crescent's patches applied: they add no desktop row to these tables, but they add menu
items.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'tests/fixtures/chromium_default_keys.json'
ANDROID = ROOT / 'tests/fixtures/android_accelerators.json'

SHARED = 'chrome/browser/ui/accelerator_table.cc'
COCOA = 'chrome/browser/ui/cocoa/accelerators_cocoa.mm'
HIDDEN = 'chrome/browser/global_keyboard_shortcuts_mac.mm'
MENU = 'chrome/browser/ui/cocoa/main_menu_builder.mm'

KEYS = {'OEM_MINUS': 'Minus', 'OEM_PLUS': 'Equal', 'OEM_2': 'Slash', 'OEM_COMMA': 'Comma', 'OEM_PERIOD': 'Period', 'OEM_4': 'BracketLeft',
        'OEM_6': 'BracketRight', 'TAB': 'Tab', 'NEXT': 'PageDown', 'PRIOR': 'PageUp', 'LEFT': 'Left', 'RIGHT': 'Right', 'UP': 'Up', 'DOWN': 'Down',
        'HOME': 'Home', 'ESCAPE': 'Escape', 'BACK': 'Backspace', 'DELETE': 'Delete'}
MAC_KEYS = {'ANSI_RightBracket': 'BracketRight', 'ANSI_LeftBracket': 'BracketLeft', 'ANSI_Equal': 'Equal', 'ANSI_Minus': 'Minus',
            'PageDown': 'PageDown', 'PageUp': 'PageUp', 'RightArrow': 'Right', 'LeftArrow': 'Left', 'DownArrow': 'Down', 'UpArrow': 'Up'}
# Not listed in the registry: the number pad, media and browser keys, a modifier alone, and AltGr's repeat of Alt.
UNLISTED_KEY = re.compile(r'VKEY_(NUMPAD\d|ADD|SUBTRACT|BROWSER_\w+|CLOSE|NEW|PRINT|[LR]?MENU)$')
ORDER = ('Mod', 'Ctrl', 'Alt', 'Shift', 'Fn')

HIDDEN_ROW = re.compile(r'\{\s*(true|false),\s*(true|false),\s*(true|false),\s*(true|false),\s*kVK_(\w+),\s*([\w:]+(?:\s*\+\s*\d+)?)\s*\}')
SHARED_ROW = re.compile(r'\{\s*ui::(VKEY_\w+),\s*([^,{}]+?),\s*((?:crescent::)?\w+)\s*\}')
COCOA_ROW = re.compile(r'\{\s*((?:crescent::)?\w+),\s*((?:ui::EF_\w+[\s|]*)+),\s*ui::(VKEY_\w+)\s*\}')


def chord(modifiers, key):
    return '+'.join([name for name in ORDER if name in modifiers] + [key])


def flags_chord(flags, key, system):
    names = {'EF_PLATFORM_ACCELERATOR': 'Mod', 'EF_COMMAND_DOWN': 'Mod', 'EF_CONTROL_DOWN': 'Ctrl' if system == 'macos' else 'Mod',
             'EF_ALT_DOWN': 'Alt', 'EF_SHIFT_DOWN': 'Shift', 'EF_FUNCTION_DOWN': 'Fn'}
    modifiers = {names[flag] for flag in re.findall(r'EF_\w+', flags) if flag != 'EF_NONE'}
    name = key[len('VKEY_'):]
    if not re.fullmatch(r'[A-Z0-9]|F\d\d?', name):
        name = KEYS[name]
    return chord(modifiers, name)


def preprocess(text, system):
    """The lines a build for `system` compiles, with comments gone."""
    on = {'IS_MAC': system == 'macos', 'IS_LINUX': system == 'linux', 'IS_WIN': system == 'windows', 'IS_ANDROID': system == 'android',
          'ENABLE_PRINTING': True}

    def value(expression):
        expression = re.sub(r'BUILDFLAG\((\w+)\)', lambda m: str(on.get(m.group(1), False)), expression)
        expression = expression.replace('DCHECK_IS_ON()', 'False').replace('&&', ' and ').replace('||', ' or ').replace('!', ' not ')
        return eval(expression.strip(), {'__builtins__': {}})  # only True, False, and, or, not, parentheses

    out, stack = [], []
    for line in re.sub(r'//[^\n]*', '', text).replace('\\\n', ' ').split('\n'):
        directive = re.match(r'\s*#\s*(if|ifdef|ifndef|else|elif|endif)\b(.*)', line)
        if not directive:
            if all(stack):
                out.append(line)
            continue
        word, rest = directive.groups()
        if word == 'if':
            stack.append(bool(value(rest)))
        elif word in ('ifdef', 'ifndef'):
            stack.append(True)
        elif word == 'else':
            stack[-1] = not stack[-1]
        elif word == 'elif':
            raise ValueError('#elif is not handled; teach tools/chromium_default_keys.py about it')
        else:
            stack.pop()
    return '\n'.join(out)


def shared_table(text, system):
    """accelerator_table.cc: [(chord, command)] for one system, in the tables' order."""
    pairs = []
    for name, body in re.findall(r'constexpr AcceleratorMapping (k\w+)\[\] = \{(.*?)\n\};', preprocess(text, system), re.S):
        if name == 'kUIDebugAcceleratorMap':
            continue
        rows = SHARED_ROW.findall(body)
        if len(rows) != body.count('ui::VKEY_'):
            raise ValueError(f'{name}: a row that cannot be read')
        pairs += [(flags_chord(flags, key, system), command.replace('crescent::', '')) for key, flags, command in rows
                  if not UNLISTED_KEY.match(key) and 'EF_ALTGR_DOWN' not in flags]
    return pairs


def android_table(text):
    """accelerator_table.cc: every row Android compiles, in the file's order: [(key, modifiers, command)]."""
    return [(key, ' '.join(flags.split()), command) for key, flags, command in SHARED_ROW.findall(preprocess(text, 'android'))]


def android_tables(text):
    """accelerator_table.cc: the tables GetAcceleratorList() joins on Android, in its order (the first row for a key wins)."""
    body = re.search(r'kAcceleratorTables\[\] = \{(.*?)\n\s*\};', preprocess(text, 'android'), re.S)
    if not body:
        raise ValueError('GetAcceleratorList() has no kAcceleratorTables list')
    return re.findall(r'\b(k\w*AcceleratorMap)\b', body.group(1))


def render_android(rows, tables):
    revision = json.loads((ROOT / 'tools/chromium-target.json').read_text(encoding='utf-8'))['revision']
    lines = ['{', '  "about": "Android\'s accelerator table, Chromium\'s rows and Crescent\'s, in order (BSD-style license, Chromium\'s LICENSE). '
             'Written by tools/chromium_default_keys.py --android.",',
             f'  "revision": "{revision}",', f'  "tables": {json.dumps(tables)},', '  "rows": [']
    lines += [f'    {json.dumps(list(row))}{"," if index + 1 < len(rows) else ""}' for index, row in enumerate(rows)]
    return '\n'.join(lines + ['  ]', '}']) + '\n'


def menu_keys(text):
    """accelerators_cocoa.mm's table and the two keys it makes in code: [(chord, command)]."""
    text = preprocess(text, 'macos')
    body = re.search(r'kAcceleratorMap\[\] = \{(.*?)\n\};', text, re.S).group(1)
    rows = COCOA_ROW.findall(body)
    if len(rows) != body.count('ui::VKEY_'):
        raise ValueError('a menu key row that cannot be read')
    pairs = [(flags_chord(flags, key, 'macos'), command.replace('crescent::', '')) for command, flags, key in rows]
    for needed in ('int modifiers = ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN;', 'ui::Accelerator(ui::VKEY_W, modifiers)',
                   'ui::Accelerator(ui::VKEY_F, ui::EF_FUNCTION_DOWN)'):
        if needed not in text:
            raise ValueError(f'Close Window or Full Screen is made differently now: {needed} is gone')
    return pairs + [('Mod+Shift+W', 'IDC_CLOSE_WINDOW'), ('Fn+F', 'IDC_FULLSCREEN')]


def _hidden_rows(body):
    pairs = []
    for *held, key, command in HIDDEN_ROW.findall(body):
        if key.startswith('ANSI_Keypad'):
            continue
        modifiers = {name for name, on in zip(('Mod', 'Shift', 'Ctrl', 'Alt'), held) if on == 'true'}
        name = MAC_KEYS.get(key) or re.fullmatch(r'(?:ANSI_)?([A-Z0-9]|F\d\d?)', key).group(1)
        pairs.append((chord(modifiers, name), command.replace('crescent::', '')))
    return pairs


def hidden_keys(text):
    """global_keyboard_shortcuts_mac.mm: (the keys no menu has, the keys a page gets first), each [(chord, command)] in the order the browser looks."""
    text = preprocess(text, 'macos')
    delayed = re.search(r'GetDelayedShortcutsNotPresentInMainMenu\(\) \{(.*?)\n\}', text, re.S).group(1)
    hidden = re.search(r'\nconst std::vector<KeyboardShortcutData>& GetShortcutsNotPresentInMainMenu\(\) \{(.*?)\n\}\n', text, re.S).group(1)
    pairs = [pair for pair in _hidden_rows(hidden) if not pair[1].startswith('IDC_DEBUG_')]
    if len(pairs) < 20:
        raise ValueError('the hidden shortcuts cannot be read')
    return pairs, _hidden_rows(delayed)


def menu_literals(text):
    """The one key main_menu_builder.mm writes itself for a command: the View menu's second Full Screen item."""
    if not re.search(r'toggleFullScreen:\)\)\s*\.is_alternate\(\)\s*\.key_equivalent\(@"f", NSEventModifierFlagCommand \|\s*'
                     r'NSEventModifierFlagControl\)', text):
        raise ValueError('the View menu\'s second Full Screen item is written differently now')
    return [('Mod+Ctrl+F', 'IDC_FULLSCREEN')]


def menu_items(text):
    """main_menu_builder.mm: [(command, the key the builder itself writes for it, or '')] for every item that has a command, in the menus' order."""
    if 'crescent::' not in text:
        raise ValueError('the menu items are read with Crescent\'s patches applied')
    items = []
    for chunk in re.split(r'\bItem\(', preprocess(text, 'macos'))[1:]:
        command = re.search(r'\.(?:command_id|tag)\(\s*((?:crescent::)?\w+)\s*\)', chunk)
        if '.is_separator()' in chunk or not command:
            continue
        literal = ''
        written = re.search(r'\.key_equivalent\(@"([^"]*)",\s*([^)]*)\)', chunk)
        if written and written.group(1):
            key = written.group(1)
            held = {name for flag, name in (('Command', 'Mod'), ('Control', 'Ctrl'), ('Option', 'Alt'), ('Shift', 'Shift'))
                    if f'NSEventModifierFlag{flag}' in written.group(2)}
            literal = chord(held | ({'Shift'} if key.isalpha() and key.isupper() else set()), key.upper())
        items.append((command.group(1).replace('crescent::', ''), literal))
    if len(items) < 60:
        raise ValueError('the menu items cannot be read')
    return items


def extract(source):
    """Every table of one checkout, as tests/fixtures/chromium_default_keys.json holds them."""
    read = lambda name: (source / name).read_text(encoding='utf-8')
    hidden, delayed = hidden_keys(read(HIDDEN))
    return {'macos_menu': menu_keys(read(COCOA)), 'macos_menu_literals': menu_literals(read(MENU)), 'macos_hidden': hidden, 'macos_delayed': delayed,
            'macos_shared': shared_table(read(SHARED), 'macos'), 'linux': shared_table(read(SHARED), 'linux'),
            'windows': shared_table(read(SHARED), 'windows'), 'menu_items': menu_items(read(MENU))}


def render(tables):
    revision = json.loads((ROOT / 'tools/chromium-target.json').read_text(encoding='utf-8'))['revision']
    lines = ['{', '  "about": "Chromium\'s own default keys, and the main menu\'s items with Crescent\'s (BSD-style license, Chromium\'s LICENSE). '
             'Written by tools/chromium_default_keys.py.",',
             f'  "revision": "{revision}",']
    for index, (name, pairs) in enumerate(tables.items()):
        lines.append(f'  "{name}": [')
        lines += [f'    {json.dumps(list(pair))}{"," if row + 1 < len(pairs) else ""}' for row, pair in enumerate(pairs)]
        lines.append('  ]' + (',' if index + 1 < len(tables) else ''))
    return '\n'.join(lines + ['}']) + '\n'


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--check', action='store_true', help='change nothing; fail when the file is out of date')
    parser.add_argument('--android', action='store_true', help="record Android's accelerator table instead")
    args = parser.parse_args()
    source = Path(os.environ.get('CRESCENT_CHROMIUM_SRC') or ROOT / '.cache/chromium/src')
    if not (source / SHARED).is_file():
        print(f'No Chromium sources in {source}; set CRESCENT_CHROMIUM_SRC.', file=sys.stderr)
        return 2
    if args.android:
        table = (source / SHARED).read_text(encoding='utf-8')
        text = render_android(android_table(table), android_tables(table))
        if args.check:
            if not ANDROID.is_file() or ANDROID.read_text(encoding='utf-8') != text:
                print(f'{ANDROID.relative_to(ROOT)} differs from the sources: Android\'s table changed', file=sys.stderr)
                return 1
            return 0
        ANDROID.write_bytes(text.encode())
        print(f'Wrote {ANDROID.relative_to(ROOT)}')
        return 0
    text = render(extract(source))
    if args.check:
        if not OUTPUT.is_file() or OUTPUT.read_text(encoding='utf-8') != text:
            print(f'{OUTPUT.relative_to(ROOT)} is out of date: run python3 tools/chromium_default_keys.py', file=sys.stderr)
            return 1
        return 0
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_bytes(text.encode())
    print(f'Wrote {OUTPUT.relative_to(ROOT)}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
