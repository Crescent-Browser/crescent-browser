"""The command registry's default keys, against Chromium's own (issue #282).

The registry (native/core/config/command_registry_table.h) is where Crescent's default keys are: the browser puts them into Chromium's three accelerator tables
when it starts (chromium/crescent/default_keys.h). So there is no second hand-written copy to compare with. What is checked instead:

* RegistryCoversTheRepository runs the registry's own checks (tools/keybindings_reference.py --check), so that a change under chromium/ alone gets them in CI.
* AgainstChromium holds the registry against tests/fixtures/chromium_default_keys.json, Chromium's own keys: every Chromium command with a key has an id, the
  keys that stay hand-written agree with the registry, and keybindings.toml's preset "chrome" gives back exactly what Crescent changes.
* Patches holds the patches to their calls into chromium/crescent/default_keys.h, with no desktop key written into a table or a menu, and Android's rows to
  the ones it had before the registry filled the desktop tables, in their order (tests/fixtures/android_accelerators.json).
* Sources reads the patched Chromium sources: the fixture is up to date, Android's whole table is the recorded one, and priorities are Chromium's.
  tools/build-chromium.py runs it before a build, naming the sources in CRESCENT_CHROMIUM_SRC, which then have to be there. Without that variable it looks in
  .cache/chromium/src and skips when there is none, as in hosted CI.

The first three read only this repository.
"""
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import chromium_default_keys  # noqa: E402

TABLE = (ROOT / 'native/core/config/command_registry_table.h').read_text(encoding='utf-8')
FIXTURE = json.loads(chromium_default_keys.OUTPUT.read_text(encoding='utf-8'))
ANDROID = json.loads(chromium_default_keys.ANDROID.read_text(encoding='utf-8'))
ANDROID_ROWS = [tuple(row) for row in ANDROID['rows']]
SYSTEMS = ('macos', 'linux', 'windows')

ENTRY = re.compile(r'^CRESCENT_(COMMAND|ACTION)\("([^"]+)", ([^,]+), "([^"]+)", (k\w+), "([^"]+)", "([^"]*)", "([^"]*)", "([^"]*)"\)$', re.M)

# Commands without an id: text editing, Escape's context action, the system's Hide, the web app window's Settings item, developer-only UI tools and a
# command only Google's build has.
LEFT_OUT = re.compile(r'IDC_(COPY|CUT|PASTE|CONTENT_CONTEXT_\w+|CLOSE_FIND_OR_STOP|HIDE_APP|WEB_APP_SETTINGS|FEEDBACK|DEBUG_\w+)$')
ALIASES = {'IDC_HELP_PAGE_VIA_MENU': 'IDC_HELP_PAGE_VIA_KEYBOARD'}
# AppKit also fires the Zoom In item ("+") on Cmd+=, as the comment beside its menu key says (Sources checks the comment is still there).
APPKIT = {('Mod+Equal', 'IDC_ZOOM_PLUS')}


def registry():
    entries = [dict(zip(('kind', 'id', 'target', 'group', 'priority', 'description', 'macos', 'linux', 'windows'), match))
               for match in ENTRY.findall(TABLE)]
    lines = len(re.findall(r'^CRESCENT_(?:COMMAND|ACTION)\(', TABLE, re.M))
    assert len(entries) == lines, 'a registry line is not written in the one form this test reads'
    return entries


def chromium(system):
    """{(chord, command)}: Chromium's own keys on one system."""
    pairs = {(chord, ALIASES.get(command, command)) for name, rows in FIXTURE.items()
             if isinstance(rows, list) and name.split('_')[0] == system for chord, command in rows}
    return pairs | (APPKIT if system == 'macos' else set())


def crescent(system):
    """{(chord, command)}: the registry's keys on one system."""
    return {(chord, entry['target']) for entry in registry() for chord in entry[system].split()}


def header_list(name):
    """The string literals of one array in chromium/crescent/default_keys.h."""
    text = (ROOT / 'chromium/crescent/default_keys.h').read_text(encoding='utf-8')
    return re.findall(r'"([^"]+)"', re.search(re.escape(name) + r'\[\] = \{(.*?)\};', text, re.S).group(1))


class RegistryCoversTheRepository(unittest.TestCase):
    @unittest.skipUnless(os.environ.get('CXX') or any(map(shutil.which, ('c++', 'clang++', 'g++'))), 'needs a C++ compiler')
    def test_the_registry_checks_pass(self):
        result = subprocess.run([sys.executable, str(ROOT / 'tools/keybindings_reference.py'), '--check'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


class AgainstChromium(unittest.TestCase):
    def test_the_fixture_is_of_the_pinned_chromium(self):
        pinned = json.loads((ROOT / 'tools/chromium-target.json').read_text(encoding='utf-8'))['revision']
        self.assertEqual(FIXTURE['revision'], pinned, 'run python3 tools/chromium_default_keys.py on the new checkout')
        self.assertEqual(ANDROID['revision'], pinned, 'run python3 tools/chromium_default_keys.py --android on the new checkout')

    def test_every_chromium_command_with_a_key_has_an_id(self):
        targets = {entry['target'] for entry in registry()}
        for system in SYSTEMS:
            unknown = sorted({command for _, command in chromium(system) if command not in targets and not LEFT_OUT.match(command)})
            self.assertEqual(unknown, [], f'{system}: give these an id in the registry, or leave them out here')

    def test_no_registry_key_is_one_chromium_keeps_for_itself(self):
        # Chromium's rows for commands without an id stay in the tables. Settings shares its key with the web app window's own Settings item, as upstream.
        for system in SYSTEMS:
            kept = {chord for chord, command in chromium(system) if LEFT_OUT.match(command) and command != 'IDC_WEB_APP_SETTINGS'}
            self.assertEqual(sorted(kept & {chord for chord, _ in crescent(system)}), [], system)

    def test_the_keys_that_stay_hand_written_are_in_the_registry(self):
        # Cmd+Left and Cmd+Right wait for the page in their own table, and the View menu writes its second Full Screen key itself.
        for name in ('macos_delayed', 'macos_menu_literals'):
            self.assertTrue(FIXTURE[name])
            for chord, command in FIXTURE[name]:
                self.assertIn((chord, command), crescent('macos'), name)
        # The two default_keys.h leaves to the menus are those: Full Screen's literal and AppKit's Cmd+=.
        answered = header_list('kMacKeysTheMenuAnswers')
        targets = {entry['id']: entry['target'] for entry in registry()}
        answered = {(chord, targets[command]) for command, chord in zip(answered[::2], answered[1::2])}
        self.assertEqual(answered, {tuple(pair) for pair in FIXTURE['macos_menu_literals']} | APPKIT)
        self.assertLessEqual(answered, crescent('macos'))

    def test_every_menu_item_shows_its_commands_first_key(self):
        listed = header_list('kMacMenuKeyCommands')
        self.assertEqual(len(listed), len(set(listed)))
        entries = {entry['id']: entry for entry in registry()}
        for command in listed:
            self.assertTrue(entries.get(command, {}).get('macos'), f'{command}: not a command with a macOS key')
        by_target = {entry['target']: entry for entry in registry()}
        with_an_item = set()
        for command, literal in FIXTURE['menu_items']:
            entry = by_target.get(ALIASES.get(command, command))
            if not entry:
                continue
            with_an_item.add(entry['id'])
            first = (entry['macos'].split() or [''])[0]
            # A listed command's item takes its key from AcceleratorsCocoa; another shows what the menu builder writes, if anything.
            shown = first if entry['id'] in listed else literal
            self.assertEqual(shown, first, f"{entry['id']}: its menu item shows {shown or 'no key'}, its first key is {first or 'none'}")
        # Email Page Address's item is in the Share menu, which Chromium makes as it opens, with the key it asks for.
        self.assertEqual(sorted(set(listed) - with_an_item), ['url.email'], 'a listed command has no menu item')
        only_shows = header_list('kMacMenuOnlyShows')
        self.assertEqual(only_shows, ['capture.select_area', 'extensions.open'])
        self.assertLessEqual(set(only_shows), set(listed))

    def test_a_hidden_key_a_menu_takes_has_no_fallback(self):
        # Chromium's hidden Shift+Cmd+C inspects. Copy Clean URL's item holds the key in Crescent, and Copy Clean URL runs on every page, so the key never
        # falls to Inspect Element (Option+Cmd+C): the registry has no fallback keys.
        entries = {entry['id']: entry for entry in registry()}
        listed = header_list('kMacMenuKeyCommands')
        menu = {entries[command]['macos'].split()[0]: entries[command]['target'] for command in listed}
        targets = {entry['target'] for entry in registry()}
        taken = {(chord, command) for chord, command in FIXTURE['macos_hidden'] if command in targets and menu.get(chord, command) != command}
        self.assertEqual(taken, {('Mod+Shift+C', entries['devtools.inspect']['target'])})
        self.assertNotIn('FALLBACK', TABLE)
        # And Copy URL's own keys are hidden keys too, for when its item cannot take them (greyed, or an input source that types another letter).
        self.assertEqual(header_list('kMacMenuKeysAlsoHidden'), ['url.copy_clean', 'url.copy_markdown'])
        self.assertLessEqual(set(header_list('kMacMenuKeysAlsoHidden')), set(listed))

    def test_actions_have_no_default_keys(self):
        for entry in registry():
            if entry['kind'] == 'ACTION':
                self.assertEqual([entry[system] for system in SYSTEMS], ['', '', ''], entry['id'])

    def test_no_windows_key_holds_ctrl_and_alt(self):
        # That is AltGr there, and Chromium refuses it.
        self.assertEqual(sorted(chord for chord, _ in crescent('windows') if {'Mod', 'Alt'} <= set(chord.split('+')[:-1])), [])

    def test_the_keys_picked_for_windows_are_free_there(self):
        # Inspect Element and Copy URL as Markdown moved to Ctrl+Shift on Windows. Neither may take a key of Chromium's, one that either of DevTools' keymaps
        # binds there (third_party/devtools-frontend, the *-meta.ts files: Ctrl+Shift+F is its Search), or a page's redo (Z) or plain paste (V). Both stay
        # under the left hand.
        devtools = set('ABCDEFGRS')
        entries = {entry['id']: entry for entry in registry()}
        theirs = {chord for chord, _ in chromium('windows')}
        # The owner's choice (2026-12-08).
        self.assertEqual((entries['devtools.inspect']['windows'], entries['url.copy_markdown']['windows']), ('Mod+Shift+4', 'Mod+Shift+X'))
        for command in ('devtools.inspect', 'url.copy_markdown'):
            *held, key = entries[command]['windows'].split()[0].split('+')
            self.assertEqual(held, ['Mod', 'Shift'], command)
            self.assertIn(key, set('12345QWERTASDFGZXCVB') - devtools - set('ZV'), command)
            self.assertNotIn(f'Mod+Shift+{key}', theirs, command)

    def test_the_windows_keys_of_spaces_and_splits_are_free_there(self):
        # Ctrl+digit selects tabs on Windows, so these are on Alt; none may be a key of Chromium's, or of two commands.
        entries = {entry['id']: entry for entry in registry()}
        theirs = {chord for chord, _ in chromium('windows')}
        ours = Counter(chord for chord, _ in crescent('windows'))
        picked = [f'space.select_{n}' for n in range(1, 10)] + [f'split.focus_pane_{n}' for n in range(1, 5)] + [
            'space.next', 'space.previous', 'split.add_right', 'split.close_pane', 'split.next_pane', 'split.previous_pane', 'snapshot.take',
            'window.new_blank', 'window.new_little']
        for command in picked:
            chord = entries[command]['windows']
            self.assertTrue(chord.startswith('Alt+'), command)
            self.assertNotIn(chord, theirs, command)
            self.assertEqual(ours[chord], 1, command)

    def preset(self):
        """{(system, chord): command target, or '' for a key that goes}."""
        text = (ROOT / 'native/core/config/keybindings_map.cc').read_text(encoding='utf-8')
        body = re.search(r'kChromePreset\[\] = \{(.*?)\n\};', text, re.S).group(1)
        rows = re.findall(r'\{"([^"]*)", "([^"]*)", (true|false), (true|false), (true|false)\}', body)
        self.assertEqual(len(rows), body.count('{"'), 'a preset row this test cannot read')
        targets = {entry['id']: entry['target'] for entry in registry()}
        found = {}
        for keys, command, *on in rows:
            for system, applies in zip(SYSTEMS, on):
                if applies == 'true':
                    self.assertNotIn((system, keys), found)
                    found[(system, keys)] = targets[command] if command else ''
        return found

    def test_the_chrome_preset_is_what_crescent_changes(self):
        preset = self.preset()
        for system in SYSTEMS:
            theirs, ours = chromium(system), crescent(system)
            taken = {(chord, command) for chord, command in theirs - ours if not LEFT_OUT.match(command)}
            added = {(chord, command) for chord, command in ours - theirs if command.startswith('IDC_')}
            for (where, chord), command in preset.items():
                if where != system:
                    continue
                if command:
                    self.assertIn((chord, command), taken, f'{system} {chord}: not a key Crescent took from Chromium')
                else:
                    self.assertIn(chord, {key for key, _ in ours}, f'{system} {chord}: Crescent has nothing there to take away')
            # Every key Chromium had and Crescent took from its command is given back.
            for chord, command in taken:
                self.assertEqual(preset.get((system, chord)), command, f'{system} {chord}: the preset does not give it back')
            # Every key Crescent gave a Chromium command is in the preset: what it was, or that it was nothing.
            for chord, command in added:
                self.assertIn((system, chord), preset, f'{system} {chord} ({command}): a key Crescent added stays in the chrome preset')


class Patches(unittest.TestCase):
    """What the patches do to the files that hold keys."""

    # file -> its calls into chromium/crescent/default_keys.h
    HOOKS = {'chrome/browser/ui/accelerator_table.cc': ('crescent::UseRegistryAccelerators(',),
             'chrome/browser/ui/cocoa/accelerators_cocoa.mm': ('crescent::UseRegistryMenuKeys(', 'crescent::UseRegistryWebAppMenuKeys('),
             'chrome/browser/global_keyboard_shortcuts_mac.mm': ('crescent::UseRegistryHiddenShortcuts(', 'crescent::IsShownOnlyKeyPress(',
                                                                 'crescent::ShownMenuKey('),
             'chrome/browser/ui/cocoa/main_menu_builder.mm': ('crescent::ShowDigitsInMenu(',),
             'chrome/browser/app_controller_mac.mm': ('crescent::IsShownOnlyKeyPress(',)}
    MENU = 'chrome/browser/ui/cocoa/main_menu_builder.mm'
    # Their patches name Crescent's commands, in menu items and in what runs with no window; they hold no key (test_the_menus_write_no_key).
    NO_TABLE = (MENU, 'chrome/browser/app_controller_mac.mm')
    SHARED = 'chrome/browser/ui/accelerator_table.cc'
    # What Android's table has that Chromium's does not, and the other way round: (key, modifiers, command).
    PLATFORM, SHIFT, CONTROL, ALT = 'ui::EF_PLATFORM_ACCELERATOR', 'ui::EF_SHIFT_DOWN', 'ui::EF_CONTROL_DOWN', 'ui::EF_ALT_DOWN'
    ANDROID_HAS = [('VKEY_D', PLATFORM, 'IDC_WINDOW_PIN_TAB'),
                   ('VKEY_C', f'{SHIFT} | {PLATFORM}', 'crescent::kCopyCleanURLCommand'),
                   ('VKEY_C', f'{SHIFT} | {ALT} | {PLATFORM}', 'crescent::kCopyMarkdownLinkCommand'),
                   ('VKEY_Q', f'{SHIFT} | {CONTROL}', 'crescent::kCopyQuoteCommand'),
                   ('VKEY_K', f'{SHIFT} | {PLATFORM}', 'crescent::kClearTodayCommand'),
                   ('VKEY_L', PLATFORM, 'crescent::kCommandBarCurrentURLCommand'),
                   ('VKEY_T', PLATFORM, 'crescent::kCommandBarCommand'),
                   ('VKEY_S', PLATFORM, 'crescent::kToggleSidebarCommand'),
                   ('VKEY_S', f'{PLATFORM} | {SHIFT}', 'IDC_SAVE_PAGE'),
                   ('VKEY_C', f'{ALT} | {CONTROL}', 'IDC_DEV_TOOLS_INSPECT')]
    ANDROID_LACKS = [('VKEY_D', PLATFORM, 'IDC_BOOKMARK_THIS_TAB'),
                     ('VKEY_L', PLATFORM, 'IDC_FOCUS_LOCATION'),
                     ('VKEY_T', PLATFORM, 'IDC_NEW_TAB'),
                     ('VKEY_S', PLATFORM, 'IDC_SAVE_PAGE'),
                     ('VKEY_C', f'{SHIFT} | {CONTROL}', 'IDC_DEV_TOOLS_INSPECT')]

    def sides(self, file):
        '''(the lines before, the lines after) of every hunk of one file's patches.'''
        before, after = [], []
        for patch in sorted((ROOT / 'chromium/patches').glob('*.patch')):
            current, inside = None, False
            for line in patch.read_text(errors='replace').split('\n'):
                if line.startswith('diff --git'):
                    current, inside = None, False
                elif line.startswith('+++ b/'):
                    current = line[len('+++ b/'):]
                elif line.startswith('@@'):
                    inside = True
                elif current == file and inside and line[:1] in (' ', '-', '+'):
                    if line[0] != '+':
                        before.append(line[1:])
                    if line[0] != '-':
                        after.append(line[1:])
        return '\n'.join(before), '\n'.join(after)

    def rows(self, text, system):
        """The rows one system compiles, in the text's order."""
        return [(key, ' '.join(flags.split()), command)
                for key, flags, command in chromium_default_keys.SHARED_ROW.findall(chromium_default_keys.preprocess(text, system))]

    def test_android_keeps_the_keys_it_had(self):
        before, after = self.sides(self.SHARED)
        android_before, android_after = Counter(self.rows(before, 'android')), self.rows(after, 'android')
        self.assertEqual(sorted((Counter(android_after) - android_before).elements()), sorted(self.ANDROID_HAS))
        self.assertEqual(sorted((android_before - Counter(android_after)).elements()), sorted(self.ANDROID_LACKS))
        # The order counts too: a command's first row is the key shown for it. The rows the patch's hunks leave are in the recorded table's order.
        recorded = iter(ANDROID_ROWS)
        for row in android_after:
            self.assertIn(row, recorded, 'a row Android did not have, or not in this order')
        # The desktop tables stay Chromium's, for the registry to fill.
        for system in ('macos', 'linux', 'windows'):
            self.assertEqual(self.rows(after, system), self.rows(before, system), system)
        # And the fill leaves Android's table alone.
        header = (ROOT / 'chromium/crescent/default_keys.h').read_text(encoding='utf-8')
        fill = re.search(r'void UseRegistryAccelerators\(.*?\n\}', header, re.S).group(0)
        self.assertRegex(fill, r'(?s)#if !BUILDFLAG\(IS_ANDROID\) && !BUILDFLAG\(IS_CHROMEOS\)\n.*std::erase_if.*table\.insert.*\n#endif')

    def lines(self, file):
        """(added lines, removed lines) over every patch of one file."""
        added, removed = [], []
        for patch in sorted((ROOT / 'chromium/patches').glob('*.patch')):
            current = None
            for line in patch.read_text(errors='replace').split('\n'):
                if line.startswith('diff --git'):
                    current = None
                elif line.startswith('+++ b/'):
                    current = line[len('+++ b/'):]
                elif current == file and line.startswith('+'):
                    added.append(line[1:])
                elif current == file and line.startswith('-') and not line.startswith('--- '):
                    removed.append(line[1:])
        return added, removed

    def outside_android(self, lines):
        '''`lines` without those a patch adds for Android alone.'''
        kept, android = [], False
        for line in lines:
            if line.startswith('#if BUILDFLAG(IS_ANDROID)'):
                android = True
            elif android and line.startswith(('#else', '#endif')):
                android = False
            elif not android:
                kept.append(line)
        return kept

    def test_each_table_is_handed_to_the_registry_and_has_no_row_of_its_own(self):
        for file, calls in self.HOOKS.items():
            added, removed = self.lines(file)
            for call in calls:
                self.assertEqual(sum(call in line for line in added), 1, f'{file}: {call}')
            if file in self.NO_TABLE:
                continue
            for line in self.outside_android(added) + removed:
                self.assertNotRegex(line, r'VKEY_|kVK_|crescent::k', f'{file}: keys belong in the command registry')

    def test_the_menus_write_no_key(self):
        added, removed = self.lines(self.MENU)
        self.assertTrue(added)
        self.assertEqual([line for line in added if 'key_equivalent' in line], [], 'a menu key comes from AcceleratorsCocoa')
        # Use Selection for Find gives up Cmd+E, which opens Extensions.
        self.assertEqual([line.strip() for line in removed if 'key_equivalent' in line], ['.key_equivalent(@"e", NSEventModifierFlagCommand),'])


class Sources(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        named = os.environ.get('CRESCENT_CHROMIUM_SRC')
        source = Path(named or ROOT / '.cache/chromium/src')
        table = source / chromium_default_keys.SHARED
        missing = None
        if not table.is_file():
            missing = 'needs the Chromium checkout (.cache/chromium/src), which hosted CI does not have'
        elif 'crescent/default_keys.h' not in table.read_text(encoding='utf-8'):
            missing = 'the Chromium checkout does not have the Crescent patches'
        if missing:
            if named:
                raise AssertionError(f'CRESCENT_CHROMIUM_SRC={named}: {missing}')
            raise unittest.SkipTest(missing)
        cls.source = source
        cls.table = table.read_text(encoding='utf-8')

    def test_the_fixture_is_up_to_date(self):
        self.assertEqual(chromium_default_keys.render(chromium_default_keys.extract(self.source)), chromium_default_keys.OUTPUT.read_text(encoding='utf-8'),
                         'run python3 tools/chromium_default_keys.py, then answer each difference in the registry or the preset')
        self.assertIn('Cmd =', (self.source / chromium_default_keys.COCOA).read_text(encoding='utf-8'))

    def test_android_has_the_table_it_had(self):
        self.assertEqual(chromium_default_keys.android_table(self.table), ANDROID_ROWS)
        # The first row for a key wins, so the order GetAcceleratorList() joins the tables in counts as well.
        self.assertEqual(chromium_default_keys.android_tables(self.table), ANDROID['tables'])

    def test_priorities_are_todays(self):
        text = chromium_default_keys.preprocess(self.table, 'macos')
        reserved = re.search(r'kReservedCommandIds\[\] = \{(.*?)\n\};', text, re.S).group(1)
        reserved = set(re.findall(r'IDC_\w+', reserved))
        shortcuts = (ROOT / 'chromium/crescent/settings_shortcuts.cc').read_text(encoding='utf-8')
        both = re.search(r'bool DefaultsToUseBoth\(int command\) \{(.*?)\n\}', shortcuts, re.S).group(1)
        both = set(re.findall(r'command == (\w+)', both))
        self.assertEqual(both, {'IDC_FIND', 'IDC_PRINT'})
        first = re.search(r'bool DefaultsToBrowserFirst\(int command\) \{(.*?)\n\}', shortcuts, re.S).group(1)
        first = set(re.findall(r'command == (\w+)', first))
        self.assertEqual(len(first), 6)
        for entry in registry():
            target = entry['target']
            if target in both:
                expected = 'kBoth'
            elif target in first or entry['kind'] == 'ACTION' or target.startswith('k') or target in reserved:
                expected = 'kBrowser'
            else:
                expected = 'kWebsite'
            self.assertEqual(entry['priority'], expected, entry['id'])


if __name__ == '__main__':
    unittest.main()
