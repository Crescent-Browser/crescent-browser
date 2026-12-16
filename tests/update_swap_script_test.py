"""The in-app updater's swap script (chromium/crescent/updater/swap_app.sh) on synthetic app folders: it waits for the browser to quit, puts the
staged app in place of the running one, restores the running one when it cannot, and never opens anything under test (no-open)."""
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / 'chromium/crescent/updater/swap_app.sh'


class SwapScript(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix='swap-test-')).resolve()
        self.apps = self.dir / 'Apps'
        self.current = self.apps / 'Crescent Browser.app'
        self.stage = self.apps / '.CrescentUpdate-0.1.2'
        self.staged = self.stage / 'Crescent Browser.app'
        self.backup = self.stage / 'previous.app'
        self.log = self.dir / 'swap.log'
        for path, text in ((self.current, 'old'), (self.staged, 'new')):
            (path / 'Contents').mkdir(parents=True)
            (path / 'Contents/version').write_text(text)

    def tearDown(self):
        for path in (self.apps, self.stage):
            if path.exists():
                os.chmod(path, 0o755)
        shutil.rmtree(self.dir, ignore_errors=True)

    def run_script(self, pid, staged=None, backup=None, timeout=30):
        return subprocess.run(['/bin/sh', str(SCRIPT), str(pid), str(self.current), str(staged or self.staged), str(backup or self.backup), str(self.log), 'no-open'],
                              capture_output=True, text=True, timeout=timeout)

    def version(self):
        return (self.current / 'Contents/version').read_text()

    def dead_pid(self):
        process = subprocess.Popen(['/bin/sh', '-c', 'exit 0'])
        process.wait()
        return process.pid

    def test_swaps_and_cleans_up(self):
        result = self.run_script(self.dead_pid())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.version(), 'new')
        self.assertFalse(self.backup.exists())
        self.assertFalse(self.staged.exists())
        self.assertIn('swapped', self.log.read_text())

    def test_waits_for_the_browser_to_quit(self):
        browser = subprocess.Popen(['/bin/sleep', '2'])
        threading.Thread(target=browser.wait, daemon=True).start()  # a real browser's parent reaps it; a zombie still answers kill -0
        start = time.time()
        script = subprocess.Popen(['/bin/sh', str(SCRIPT), str(browser.pid), str(self.current), str(self.staged), str(self.backup), str(self.log), 'no-open'])
        time.sleep(0.8)
        self.assertEqual(self.version(), 'old', 'nothing moves while the browser runs')
        self.assertIsNone(script.poll())
        self.assertEqual(script.wait(timeout=30), 0)
        self.assertGreaterEqual(time.time() - start, 1.5)
        self.assertEqual(self.version(), 'new')

    def test_missing_staged_bundle_changes_nothing(self):
        shutil.rmtree(self.staged)
        result = self.run_script(self.dead_pid())
        self.assertEqual(result.returncode, 1)
        self.assertEqual(self.version(), 'old')

    def test_backup_in_the_way_changes_nothing(self):
        self.backup.mkdir()
        result = self.run_script(self.dead_pid())
        self.assertEqual(result.returncode, 1)
        self.assertEqual(self.version(), 'old')
        self.assertTrue(self.staged.exists())

    @unittest.skipIf(os.geteuid() == 0, 'root ignores directory permissions')
    def test_restores_the_running_app_when_the_staged_one_cannot_move_in(self):
        os.chmod(self.stage, 0o555)  # the staged bundle cannot be renamed out of a read-only folder
        backup = self.apps / 'previous.app'  # in a writable folder, so only the second move fails
        result = self.run_script(self.dead_pid(), backup=backup)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(self.version(), 'old')
        self.assertFalse(backup.exists())
        self.assertIn('putting the previous one back', self.log.read_text())

    def test_arguments_with_spaces_and_quotes_are_literal(self):
        odd = self.dir / "Apps 2" / "Crescent 'Browser'.app"
        (odd / 'Contents').mkdir(parents=True)
        (odd / 'Contents/version').write_text('odd')
        stage = self.dir / "Apps 2" / ".stage" / "new $(echo x).app"
        (stage / 'Contents').mkdir(parents=True)
        (stage / 'Contents/version').write_text('newer')
        result = subprocess.run(['/bin/sh', str(SCRIPT), str(self.dead_pid()), str(odd), str(stage), str(stage.parent / 'old.app'), str(self.log), 'no-open'],
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((odd / 'Contents/version').read_text(), 'newer')

    def test_usage(self):
        result = subprocess.run(['/bin/sh', str(SCRIPT)], capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 1)
        self.assertIn('usage', result.stderr)


if __name__ == '__main__':
    unittest.main()
