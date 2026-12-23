#!/usr/bin/env python3
"""Tests for tools/portability_audit.py on a synthetic tree."""
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import portability_audit as audit  # noqa: E402


def tree(files, patches=None):
    temp = tempfile.TemporaryDirectory(prefix='crescent-portability-test-')
    root = Path(temp.name)
    (root / 'chromium/crescent').mkdir(parents=True)
    (root / 'chromium/patches').mkdir(parents=True)
    for name, text in files.items():
        (root / 'chromium/crescent' / name).parent.mkdir(exist_ok=True)
        (root / 'chromium/crescent' / name).write_text(text, encoding='utf-8')
    for name, text in (patches or {}).items():
        (root / 'chromium/patches' / name).write_text(text, encoding='utf-8')
    return temp, root


class AuditTests(unittest.TestCase):
    def test_classes(self):
        temp, root = tree({
            'plain.cc': 'int Add(int a, int b) { return a + b; }\n',
            'mac_api.cc': '#if BUILDFLAG(IS_MAC)\nNSString* s;\n#endif\n',
            'shell.mm': '// objective-c++\n',
            'keys.cc': 'if (event.flags() & ui::EF_COMMAND_DOWN) {}\n',
            'paths.cc': 'const char kP[] = "~/Library/Application Support/X";\n',
            'posix.cc': '#include <unistd.h>\n',
            'both.cc': '#if BUILDFLAG(IS_WIN)\n#elif BUILDFLAG(IS_MAC)\n#endif\n',
        })
        self.addCleanup(temp.cleanup)
        report = audit.audit(root)
        classes = report['classes']
        self.assertEqual(classes['mac_source'], ['shell.mm'])
        self.assertEqual(sorted(classes['mac_api']), ['both.cc', 'mac_api.cc'])
        self.assertEqual(classes['mac_keys'], ['keys.cc'])
        self.assertEqual(classes['mac_paths'], ['paths.cc'])
        self.assertEqual(classes['posix_only'], ['posix.cc'])
        self.assertEqual(classes['windows_ready'], ['both.cc'])
        self.assertEqual(report['totals'], {'files': 7, 'with_no_marker': 1})

    def test_other_file_kinds_are_read_and_unknown_ones_skipped(self):
        temp, root = tree({'page.js': 'const key = "⌘";\n', 'notes.txt': 'NSString', 'data.png': 'x'})
        self.addCleanup(temp.cleanup)
        report = audit.audit(root)
        self.assertEqual(report['totals']['files'], 1)
        self.assertEqual(report['classes']['mac_keys'], ['page.js'])

    def test_files_are_named_and_ordered_the_same_on_every_system(self):
        temp, root = tree({name: 'NSString* s;\n' for name in ('sub/inner.cc', 'a.cc', 'B.cc')})
        self.addCleanup(temp.cleanup)
        self.assertEqual(audit.audit(root)['classes']['mac_api'], ['B.cc', 'a.cc', 'sub/inner.cc'])

    def test_patches_are_counted_by_added_lines(self):
        temp, root = tree({}, {'0007-macos-shell-integration.patch': '+++ b/x\n+#import "x.h"\n+int y;\n unchanged\n-removed\n',
                               '0004-other.patch': '+one\n+two\n'})
        self.addCleanup(temp.cleanup)
        patches = audit.audit(root)['patches']
        self.assertEqual(patches['0007-macos-shell-integration.patch']['added_lines'], 2)
        self.assertEqual(patches['0007-macos-shell-integration.patch']['mac_markers'], 1)
        self.assertEqual(patches['0004-other.patch'], {'added_lines': 2, 'mac_markers': 0, 'note': ''})

    def test_the_real_tree_has_macos_files_and_portable_ones(self):
        report = audit.audit()
        self.assertGreater(len(report['classes']['mac_source']), 0)
        self.assertGreater(report['totals']['with_no_marker'], 50)


if __name__ == '__main__':
    unittest.main()
