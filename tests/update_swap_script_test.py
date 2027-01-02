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
        return subprocess.run(['/bin/sh', str(SCRIPT), str(pid), str(self.current), str(staged or self.staged), str(backup or self.backup), str(self.log), 'no-open', 'skip'],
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
        script = subprocess.Popen(['/bin/sh', str(SCRIPT), str(browser.pid), str(self.current), str(self.staged), str(self.backup), str(self.log), 'no-open', 'skip'])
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
        (self.dir / 'Backups').mkdir()
        backup = self.dir / 'Backups' / 'previous.app'  # in a writable folder, so only the second move fails
        result = self.run_script(self.dead_pid(), backup=backup)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(self.version(), 'old')
        self.assertFalse(backup.exists())
        self.assertIn('putting the previous one back', self.log.read_text())

    def test_arguments_with_spaces_and_quotes_are_literal(self):
        odd = self.dir / "Apps 2" / "Crescent 'Browser'.app"
        (odd / 'Contents').mkdir(parents=True)
        (odd / 'Contents/version').write_text('odd')
        stage = self.dir / "Apps 2" / ".CrescentUpdate-9" / "new $(echo x).app"
        (stage / 'Contents').mkdir(parents=True)
        (stage / 'Contents/version').write_text('newer')
        result = subprocess.run(['/bin/sh', str(SCRIPT), str(self.dead_pid()), str(odd), str(stage), str(stage.parent / 'previous.app'), str(self.log), 'no-open', 'skip'],
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((odd / 'Contents/version').read_text(), 'newer')

    def run_with(self, mode, requirement='skip', env=None, relaunch=False, pid=None):
        if relaunch:
            (self.stage / 'relaunch').write_text(relaunch if isinstance(relaunch, str) else '')
        return subprocess.run(['/bin/sh', str(SCRIPT), str(pid or self.dead_pid()), str(self.current), str(self.staged), str(self.backup),
                               str(self.log), mode, requirement], capture_output=True, text=True, timeout=60, env={**os.environ, **(env or {})})

    def opener(self, starts):
        """A stand-in for `open`: appends the call to a file and, when `starts`, leaves a process running from the new app."""
        script = self.dir / 'opener.sh'
        launched = self.dir / 'launched.txt'
        body = ('#!/bin/sh\necho "$1 $*" >> "%s"\n' % launched)
        if starts:
            body += ('mkdir -p "$1/Contents/MacOS"\nprintf "#!/bin/sh\\n/bin/sleep 30\\n" > "$1/Contents/MacOS/Crescent-test-sleep"\n'
                     'chmod +x "$1/Contents/MacOS/Crescent-test-sleep"\n"$1/Contents/MacOS/Crescent-test-sleep" >/dev/null 2>&1 &\n')
        script.write_text(body)
        script.chmod(0o755)
        return script, launched

    def test_an_ordinary_quit_swaps_and_does_not_open(self):
        script, launched = self.opener(starts=True)
        result = self.run_with('test-open', env={'CRESCENT_SWAP_TEST_OPEN': str(script)})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.version(), 'new')
        self.assertFalse(launched.exists(), 'an ordinary quit opens nothing')
        self.assertFalse(self.stage.exists(), 'the staging folder is removed')

    def test_restart_to_update_opens_exactly_once(self):
        script, launched = self.opener(starts=True)
        try:
            result = self.run_with('test-open', env={'CRESCENT_SWAP_TEST_OPEN': str(script), 'CRESCENT_SWAP_STAY_UP': '1'}, relaunch=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(self.version(), 'new')
            self.assertEqual(len(launched.read_text().splitlines()), 1)
            self.assertFalse(self.backup.exists())
        finally:
            subprocess.run(['/usr/bin/pkill', '-f', 'Crescent-test-sleep'])

    def test_restart_passes_the_requested_switches_once(self):
        script, launched = self.opener(starts=True)
        try:
            text = '--user-data-dir=/tmp/some profile\n--restore-last-session\nhttps://example.com\n--use-mock-keychain'
            result = self.run_with('test-open', env={'CRESCENT_SWAP_TEST_OPEN': str(script), 'CRESCENT_SWAP_STAY_UP': '1'}, relaunch=text)
            self.assertEqual(result.returncode, 0, result.stderr)
            line, = launched.read_text().splitlines()
            self.assertTrue(line.endswith(' --restore-last-session --user-data-dir=/tmp/some profile --use-mock-keychain'), line)
            self.assertNotIn('example.com', line, 'only switches are passed')
        finally:
            subprocess.run(['/usr/bin/pkill', '-f', 'Crescent-test-sleep'])

    def test_a_new_app_that_does_not_start_is_rolled_back(self):
        script, launched = self.opener(starts=False)
        result = self.run_with('test-open', env={'CRESCENT_SWAP_TEST_OPEN': str(script), 'CRESCENT_SWAP_STAY_UP': '1', 'CRESCENT_SWAP_LAUNCH_POLLS': '10'}, relaunch=True)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(self.version(), 'old')
        self.assertIn('putting the previous one back', self.log.read_text())
        self.assertEqual(len(launched.read_text().splitlines()), 2, 'the new app, then the old one')

    def test_the_lock_names_the_script_while_it_waits(self):
        browser = subprocess.Popen(['/bin/sleep', '2'])
        threading.Thread(target=browser.wait, daemon=True).start()
        script = subprocess.Popen(['/bin/sh', str(SCRIPT), str(browser.pid), str(self.current), str(self.staged), str(self.backup), str(self.log), 'no-open', 'skip'])
        time.sleep(0.6)
        self.assertEqual((self.stage / '.swap.pid').read_text().strip(), str(script.pid))
        self.assertEqual(script.wait(timeout=30), 0)

    def test_a_requirement_the_staged_bundle_does_not_satisfy_changes_nothing(self):
        result = self.run_with('no-open', requirement='plain')  # a synthetic folder is no signed app
        self.assertEqual(result.returncode, 1)
        self.assertEqual(self.version(), 'old')
        self.assertIn('nothing changed', self.log.read_text())
        result = self.run_with('no-open', requirement='=anchor apple')
        self.assertEqual(result.returncode, 1)
        self.assertEqual(self.version(), 'old')
        result = self.run_with('no-open', requirement='bogus')
        self.assertEqual(result.returncode, 1)

    def test_a_staged_bundle_that_is_a_link_is_refused(self):
        real = self.dir / 'real.app'
        self.staged.rename(real)
        self.staged.symlink_to(real)
        result = self.run_with('no-open')
        self.assertEqual(result.returncode, 1)
        self.assertEqual(self.version(), 'old')

    def test_a_folder_that_is_not_a_staging_folder_is_refused(self):
        other = self.apps / 'elsewhere'
        shutil.move(str(self.stage), str(other))
        result = subprocess.run(['/bin/sh', str(SCRIPT), str(self.dead_pid()), str(self.current), str(other / 'Crescent Browser.app'), str(other / 'previous.app'), str(self.log), 'no-open', 'skip'],
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(self.version(), 'old')

    def running_app(self, seconds):
        """The app's own executable running from the current bundle, as after a click on the Dock."""
        process = subprocess.Popen(['/bin/sh', '-c', '/bin/sleep %s; true' % seconds, str(self.current / 'Contents/MacOS/Crescent')])
        threading.Thread(target=process.wait, daemon=True).start()
        time.sleep(0.3)
        return process

    def test_the_app_opened_again_keeps_the_update_and_gets_it_at_its_quit(self):
        # In the release (v0.1.5 to v0.1.6) a click on the Dock between the quit and the swap threw the finished update away: it was downloaded again.
        script, launched = self.opener(starts=False)
        running = self.running_app(4)
        (self.stage / 'relaunch').write_text('')
        helper = subprocess.Popen(['/bin/sh', str(SCRIPT), str(self.dead_pid()), str(self.current), str(self.staged), str(self.backup), str(self.log), 'test-open', 'skip'],
                                  env={**os.environ, 'CRESCENT_SWAP_TEST_OPEN': str(script)})
        try:
            time.sleep(2)
            self.assertIsNone(helper.poll(), 'the helper goes on waiting')
            self.assertEqual(self.version(), 'old', 'nothing moves under the browser that runs')
            self.assertTrue(self.staged.exists(), 'the update stays')
            self.assertEqual((self.stage / '.staging.pid').read_text().strip(), str(running.pid), 'the browser that runs now is the one it waits for')
            self.assertFalse((self.stage / 'relaunch').exists(), 'the restart is asked for anew, or not at all')
            self.assertEqual(helper.wait(timeout=20), 0, self.log.read_text())
            self.assertEqual(self.version(), 'new')
            self.assertFalse(launched.exists(), 'that browser just quit: nothing is opened')
            self.assertFalse(self.stage.exists())
        finally:
            running.kill()
            helper.kill()

    def leftover(self, seconds):
        """A process of the quit browser that outlives it, as chrome_crashpad_handler does for a few seconds: started from the bundle's Frameworks."""
        process = subprocess.Popen(['/bin/sh', '-c', '/bin/sleep %s; true' % seconds, str(self.current / 'Contents/Frameworks/chrome_crashpad_handler'), '--monitor-self'])
        time.sleep(0.3)
        return process

    def test_a_restart_does_not_wait_for_what_the_quit_browser_left(self):
        # The crash reporter outlives the browser, in the release by more than the 30 seconds the script then waited: the person looked at nothing for 44.
        script, launched = self.opener(starts=True)
        crashpad = self.leftover(30)
        try:
            (self.stage / 'relaunch').write_text('')
            start = time.time()
            helper = subprocess.Popen(['/bin/sh', str(SCRIPT), str(self.dead_pid()), str(self.current), str(self.staged), str(self.backup), str(self.log), 'test-open', 'skip'],
                                      env={**os.environ, 'CRESCENT_SWAP_TEST_OPEN': str(script), 'CRESCENT_SWAP_STAY_UP': '1'})
            while not launched.exists() and time.time() - start < 20:
                time.sleep(0.05)
            opened = time.time() - start
            self.assertLess(opened, 2, 'the new app is opened at once: ' + self.log.read_text())
            self.assertEqual(self.version(), 'new')
            self.assertEqual(helper.wait(timeout=60), 0, self.log.read_text())
            self.assertEqual(len(launched.read_text().splitlines()), 1, 'once')
            self.assertIsNone(crashpad.poll(), 'the left process was not disturbed')
        finally:
            crashpad.kill()
            crashpad.wait()
            subprocess.run(['/usr/bin/pkill', '-f', 'Crescent-test-sleep'])

    def test_an_ordinary_quit_does_not_wait_for_it_either(self):
        crashpad = self.leftover(30)
        try:
            start = time.time()
            result = self.run_with('no-open')
            self.assertLess(time.time() - start, 3)
            self.assertEqual(result.returncode, 0, result.stderr + self.log.read_text())
            self.assertEqual(self.version(), 'new')
        finally:
            crashpad.kill()
            crashpad.wait()

    def test_a_restart_asked_for_after_days_is_noticed_within_a_second_or_so(self):
        browser = subprocess.Popen(['/bin/sleep', '60'])
        threading.Thread(target=browser.wait, daemon=True).start()
        script, launched = self.opener(starts=False)
        helper = subprocess.Popen(['/bin/sh', str(SCRIPT), str(browser.pid), str(self.current), str(self.staged), str(self.backup), str(self.log), 'test-open', 'skip'],
                                  env={**os.environ, 'CRESCENT_SWAP_TEST_OPEN': str(script), 'CRESCENT_SWAP_LAUNCH_POLLS': '1'})
        try:
            time.sleep(8)  # past the quick polls: the slow ones
            (self.stage / 'relaunch').write_text('')
            time.sleep(0.2)
            browser.kill()
            start = time.time()
            while not launched.exists() and time.time() - start < 20:
                time.sleep(0.05)
            self.assertLess(time.time() - start, 2.5)
        finally:
            browser.kill()
            helper.kill()

    @unittest.skipUnless(any(os.access(p, os.X_OK) for p in ('/usr/sbin/lsof', '/usr/bin/lsof')), 'needs lsof')
    def test_the_previous_app_stays_while_a_process_has_its_files_open(self):
        # The holder keeps the old executable open under its old argv: only the open file shows that the renamed bundle is in use.
        executable = self.current / 'Contents/MacOS/Crescent'
        executable.parent.mkdir(parents=True)
        executable.write_text('#!/bin/sh\n')
        holder = subprocess.Popen(['/bin/sh', '-c', 'exec 3<"$HELD"; exec /bin/sleep 30'], env={**os.environ, 'HELD': str(executable)})
        try:
            time.sleep(0.5)
            result = self.run_with('no-open', env={'CRESCENT_SWAP_BACKUP_POLLS': '3'})
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(self.version(), 'new')
            self.assertTrue((self.backup / 'Contents/MacOS/Crescent').exists(), 'the previous bundle stays')
            self.assertIn('still runs from the previous bundle', self.log.read_text())
        finally:
            holder.kill()
            holder.wait()

    def test_timing_knobs_are_ignored_in_normal_mode(self):
        text = SCRIPT.read_text()
        self.assertIn('if [ "$MODE" = normal ]; then\n  LAUNCH_POLLS=150; STAY_UP=5; BACKUP_POLLS=150\nelse', text)
        self.assertEqual(text.count('CRESCENT_SWAP_LAUNCH_POLLS:-'), 1)
        self.assertEqual(text.count('CRESCENT_SWAP_STAY_UP:-'), 1)
        self.assertNotIn('QUIET_POLLS', text)  # nothing is waited for but the browser

    def test_the_helpers_own_folder_goes_after_a_success_only(self):
        # The name base::CreateNewTempDirectory("CrescentSwap") gives on macOS (found in the live test: the plain prefix never matched it).
        self.check_own_folder_cleanup(self.dir / 'com.crescentbrowser.macos.dev.CrescentSwap.Abc123')

    def test_a_folder_not_made_for_the_helper_stays(self):
        home = self.dir / 'Downloads'
        home.mkdir()
        copy = home / 'swap_app.sh'
        shutil.copy(SCRIPT, copy)
        log = home / 'swap.log'
        result = subprocess.run(['/bin/sh', str(copy), str(self.dead_pid()), str(self.current), str(self.staged), str(self.backup), str(log), 'no-open', 'skip'],
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0)
        self.assertTrue(copy.exists(), 'an ordinary folder is never removed')

    def check_own_folder_cleanup(self, home):
        home.mkdir()
        copy = home / 'swap_app.sh'
        shutil.copy(SCRIPT, copy)
        log = home / 'swap.log'
        def run(staged):
            return subprocess.run(['/bin/sh', str(copy), str(self.dead_pid()), str(self.current), str(staged), str(self.backup), str(log), 'no-open', 'skip'],
                                  capture_output=True, text=True, timeout=30)
        shutil.rmtree(self.staged)
        self.assertEqual(run(self.staged).returncode, 1)
        self.assertTrue(log.exists(), 'a failure keeps the log')
        (self.staged / 'Contents').mkdir(parents=True)
        self.assertEqual(run(self.staged).returncode, 0)
        self.assertFalse(home.exists(), 'a success removes the folder')

    def test_usage(self):
        result = subprocess.run(['/bin/sh', str(SCRIPT)], capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 1)
        self.assertIn('usage', result.stderr)


if __name__ == '__main__':
    unittest.main()
