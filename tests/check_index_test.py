#!/usr/bin/env python3
"""Tests tools/check-index.py against a throwaway repository."""
import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("check_index", ROOT / "tools" / "check-index.py")
check_index = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_index)

# Built at run time so this file itself holds no secret-shaped strings.
FAKE_KEY = "-----BEGIN " + "PRIVATE KEY-----\nAAAA\n-----END " + "PRIVATE KEY-----\n"
FAKE_TOKEN = "gh" + "p_" + "a" * 36


def json_text(path):
    return '{"app": "' + path + '/Crescent Browser.app"}\n'


class CheckIndexTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.repo = self.dir.name
        self.git("init", "-q")
        self.git("config", "user.email", "test@example.invalid")
        self.git("config", "user.name", "Test")

    def tearDown(self):
        self.dir.cleanup()

    def git(self, *args):
        subprocess.run(["git", "-C", self.repo, *args], check=True, capture_output=True)

    def stage(self, path, content="x\n"):
        p = Path(self.repo, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(content if isinstance(content, bytes) else content.encode())
        self.git("add", "-f", path)

    def rejected(self):
        return dict(check_index.check(self.repo))

    def test_clean_index_passes(self):
        self.stage("src/main.cc", "int main() {}\n")
        self.stage(".env.example", "API_KEY=\n")
        self.stage("fixtures/arc/Local State", "{}\n")
        self.stage("docs/cert.pem", "-----BEGIN CERTIFICATE-----\n")
        self.assertEqual(self.rejected(), {})

    def test_paths_rejected(self):
        for path in (".env", "config/.env.local", "sign/dev.p12", "AuthKey_ABC.p8",
                     "build/out.txt", "output/shot.png", "assets/logo.png",
                     "home/Login Data", "profile/Cookies"):
            self.stage(path)
        got = self.rejected()
        self.assertEqual(got[".env"], "environment file")
        self.assertEqual(got["config/.env.local"], "environment file")
        self.assertEqual(got["sign/dev.p12"], "signing or credential file")
        self.assertEqual(got["AuthKey_ABC.p8"], "signing or credential file")
        self.assertEqual(got["build/out.txt"], "private local state")
        self.assertEqual(got["home/Login Data"], "browser profile data outside fixtures")
        self.assertEqual(len(got), 9)

    def test_content_rejected_without_printing_it(self):
        self.stage("notes/key.txt", FAKE_KEY)
        self.stage("tools/config.py", f"TOKEN = '{FAKE_TOKEN}'\n")
        got = self.rejected()
        self.assertEqual(got["notes/key.txt"], "private key")
        self.assertEqual(got["tools/config.py"], "GitHub token")
        out = subprocess.run([sys.executable, str(ROOT / "tools" / "check-index.py"), "--repo", self.repo],
                             capture_output=True, text=True)
        self.assertEqual(out.returncode, 1)
        self.assertNotIn(FAKE_TOKEN, out.stdout)
        self.assertNotIn("AAAA", out.stdout)

    def test_renames_checked_and_deletions_allowed(self):
        self.stage("keep.txt", "ok\n")
        self.stage("old/Cookies.txt", "ok\n")
        self.git("commit", "-qm", "base")
        Path(self.repo, "sign").mkdir()
        self.git("mv", "keep.txt", "sign/release.p12")
        self.git("rm", "-q", "old/Cookies.txt")
        self.assertEqual(self.rejected(), {"sign/release.p12": "signing or credential file"})

    # Built at run time so this file itself holds no home-directory path.
    HOME = "/" + "Users" + "/" + "alice"
    WINDOWS_HOME = "C:" + "\\" + "Users" + "\\" + "alice"

    def test_a_home_directory_path_is_rejected_without_printing_it(self):
        self.stage("research/receipt.json", json_text(self.HOME + "/Downloads/dev/x"))
        self.stage("notes/windows.txt", "see " + self.WINDOWS_HOME + "\\Desktop\n")
        self.stage("notes/bare.txt", "cd " + self.HOME + "/\n")
        self.stage("notes/url.txt", "file://" + self.HOME + "/a.html\n")
        got = self.rejected()
        self.assertEqual({path: got.get(path) for path in ("research/receipt.json", "notes/windows.txt", "notes/bare.txt",
                                                            "notes/url.txt")},
                         dict.fromkeys(("research/receipt.json", "notes/windows.txt", "notes/bare.txt", "notes/url.txt"),
                                       "home-directory path"))
        out = subprocess.run([sys.executable, str(ROOT / "tools" / "check-index.py"), "--repo", self.repo],
                             capture_output=True, text=True)
        self.assertEqual(out.returncode, 1)
        self.assertNotIn("alice", out.stdout)

    def test_the_forms_a_path_takes_in_json_and_in_urls_are_found_too(self):
        users, name = "Users", "alice"  # built at run time: this file holds no such path itself
        forms = {
            "json_windows.json": '{"p": "C:' + "\\\\" + users + "\\\\" + name + "\\\\Desktop" + '"}\n',
            "json_windows_one_slash.json": '{"p": "C:/' + users + "/" + name + '/Desktop"}\n',
            "json_mac.json": '{"p": "' + "\\/" + users + "\\/" + name + "\\/x" + '"}\n',
            "url_mac.txt": "https://example.invalid/?path=%2F" + users + "%2F" + name + "%2Fx\n",
            "url_windows.txt": "file:///C%3A%5C" + users + "%5C" + name + "%5Cx\n",
            "lowercase_drive.txt": "c:\\" + users.lower() + "\\" + name + "\\x\n",
            "plain_windows.txt": "C:\\" + users + "\\" + name + "\\x\n",
        }
        for filename, content in forms.items():
            self.stage("notes/" + filename, content)
        self.assertEqual(self.rejected(), {"notes/" + filename: "home-directory path" for filename in forms})

    def test_uppercase_windows_users_and_the_data_volume_spelling_are_found(self):
        users, name = "Users", "alice"  # built at run time: this file holds no such path itself
        forms = {
            "upper_windows.txt": "C:\\" + users.upper() + "\\" + name + "\\x\n",
            "upper_windows_json.json": '{"p": "C:' + "\\\\" + users.upper() + "\\\\" + name + "\\\\x" + '"}\n',
            "mixed_windows.txt": "d:/" + "uSeRs" + "/" + name + "/x\n",
            "extended_windows.txt": "\\\\?\\C:\\" + users + "\\" + name + "\\x\n",
            "data_volume.txt": "/System/Volumes/Data/" + users + "/" + name + "/Library\n",
            "data_volume_json.json": '{"p": "' + "\\/System\\/Volumes\\/Data\\/" + users + "\\/" + name + "\\/x" + '"}\n',
            "data_volume_url.txt": "?p=%2FSystem%2FVolumes%2FData%2F" + users + "%2F" + name + "%2Fx\n",
        }
        for filename, content in forms.items():
            self.stage("notes/" + filename, content)
        self.assertEqual(self.rejected(), {"notes/" + filename: "home-directory path" for filename in forms})

    def test_the_new_spellings_leave_placeholders_and_other_volumes_alone(self):
        users = "Users"
        for filename, content in {
            "a.txt": "/System/Volumes/Data/" + users + "/Shared/x and /System/Volumes/Data/" + users + "/me/x\n",
            "b.txt": "C:\\" + users.upper() + "\\PUBLIC\\x and c:/" + users.upper() + "/Default/x\n",
            "c.txt": "/System/Volumes/VM/swap and /System/Volumes/Data/private/var and /" + users.lower() + "/alice/x\n",
        }.items():
            self.stage("notes/" + filename, content)
        self.assertEqual(self.rejected(), {})

    def test_placeholders_in_those_forms_are_still_fine(self):
        users = "Users"
        for filename, content in {
            "a.json": '{"p": "C:' + "\\\\" + users + "\\\\Public\\\\x" + '"}\n',
            "b.json": '{"p": "' + "\\/" + users + "\\/me\\/x" + '"}\n',
            "c.txt": "?path=%2F" + users + "%2Fsomeone%2Fx and C%3A%5C" + users + "%5CDefault\n",
            "d.txt": "/users/track?id=1 and /users/alexandra and C:/Program Files/x\n",
        }.items():
            self.stage("notes/" + filename, content)
        self.assertEqual(self.rejected(), {})

    def test_placeholders_and_other_paths_are_not_home_directories(self):
        for name, content in {
            "a.txt": "<home>/Downloads/dev/x and ~/Library and $HOME/x\n",
            "b.txt": "/Users/me/notes.txt /Users/someone/private /Users/USER/x /Users/Shared/x /Users/runner/work\n",
            "c.txt": "C:\\Users\\Public\\x C:\\Users\\Default\\x\n",
            "d.txt": "urlFilter /users/track? and href=\"/users/alexandra-smith\" and /Usersfoo\n",
            "e.txt": "/home/stats /home/js and /private/var/folders/xx/T/x\n",
            "f.txt": "relative Users/alice/x and prefixUsers/alice\n",
        }.items():
            self.stage("notes/" + name, content)
        self.assertEqual(self.rejected(), {})

    def test_a_route_or_an_id_is_not_a_home_directory(self):
        # `GET /Users/42` is an API route, not a person's folder: a home has a separator after the login, and a login has a letter.
        users = "/" + "Users" + "/"  # built at run time: this file holds no such path itself
        for filename, content in {
            "route.txt": "GET " + users + "42 HTTP/1.1\nGET " + users + "profile\nPOST " + users + "42\n",
            "ids.txt": users + "42/x " + users + "2024-01/x " + users + "12.5/x " + users + "007/profile\n",
            "windows_ids.txt": "C:\\" + "Users" + "\\42\\x and C:/Users/12345/x and C:\\USERS\\7\n",
            "json_ids.json": '{"a": "' + "\\/Users\\/42\\/x" + '", "b": "' + "\\/Users\\/42" + '"}\n',
            "url_ids.txt": "?p=%2FUsers%2F42%2Fx&q=%2FUsers%2F42\n",
            "data_volume_id.txt": "/System/Volumes/Data" + users + "42/x\n",
        }.items():
            self.stage("notes/" + filename, content)
        self.assertEqual(self.rejected(), {})

    def test_a_login_with_a_letter_and_a_separator_after_it_is_a_home_directory(self):
        users = "/" + "Users" + "/"  # built at run time: this file holds no such path itself
        forms = {
            "digits_and_letters.txt": users + "alice42/x\n",
            "single_letter.txt": users + "a/x\n",
            "dotted.txt": users + "alice.smith/x\n",
            "with_a_number_first.txt": users + "42alice/x\n",
            "trailing_slash_only.txt": users + "alice/\n",
            "windows_letters.txt": "C:\\" + "Users" + "\\a1\\\n",
        }
        for filename, content in forms.items():
            self.stage("notes/" + filename, content)
        self.assertEqual(self.rejected(), {"notes/" + filename: "home-directory path" for filename in forms})

    def test_a_login_at_the_end_with_nothing_after_it_is_not_matched(self):
        """The limit of the rule, written down so it is a decision: a bare login at the end of a line, a quote or a sentence has no
        separator after it, and is not matched (a route such as `GET /Users/profile` is not a home either)."""
        users = "/" + "Users" + "/"
        self.stage("notes/bare.txt", "cd " + users + "alice\nGET " + users + "profile\nsee C:\\" + "Users" + "\\alice\n")
        self.assertEqual(self.rejected(), {})

    def test_a_placeholder_name_that_only_starts_a_login_is_not_a_placeholder(self):
        users = "/" + "Users" + "/"  # built at run time: this file holds no such path itself
        self.stage("notes/near.txt", f"{users}meghan/x {users}someone-else/x {users}user1/x\n")
        self.assertEqual(self.rejected(), {"notes/near.txt": "home-directory path"})

    def test_tracked_mode_finds_every_committed_file_with_a_home_path(self):
        self.stage("clean.txt", "nothing here\n")
        self.stage("deep/receipt.json", json_text(self.HOME + "/x"))
        self.stage("big.txt", "x" * (3 * 1024 * 1024) + "\n" + self.HOME + "/y\n")  # larger than the staged scan reads
        self.stage("image.bin", b"\x89PNG\0\0" + self.HOME.encode() + b"/z")
        self.stage("ok.txt", "/Users/me/x\n")
        self.git("commit", "-qm", "base")
        self.assertEqual(sorted(check_index.tracked_home_paths(self.repo)), ["big.txt", "deep/receipt.json"])
        out = subprocess.run([sys.executable, str(ROOT / "tools" / "check-index.py"), "--repo", self.repo, "--tracked"],
                             capture_output=True, text=True)
        self.assertEqual(out.returncode, 1)
        self.assertIn("rejected: deep/receipt.json (home-directory path)", out.stdout)
        self.assertNotIn("alice", out.stdout)
        self.git("rm", "-q", "deep/receipt.json", "big.txt")
        self.git("commit", "-qm", "scrubbed")
        out = subprocess.run([sys.executable, str(ROOT / "tools" / "check-index.py"), "--repo", self.repo, "--tracked"],
                             capture_output=True, text=True)
        self.assertEqual((out.returncode, out.stdout.strip()), (0, "check-index: no home-directory path in a tracked file"))

    def test_this_repository_holds_no_home_directory_path_in_a_tracked_file(self):
        """The rule that keeps the receipts publishable: a new occurrence anywhere fails here (and in check-index.py --tracked)."""
        try:
            subprocess.run(["git", "-C", str(ROOT), "rev-parse", "--git-dir"], check=True, capture_output=True)
        except (OSError, subprocess.CalledProcessError):
            self.skipTest("not a git checkout")
        self.assertEqual(check_index.tracked_home_paths(str(ROOT)), [])

    def test_binary_files_use_path_rules_only(self):
        self.stage("images/a.png", b"\x89PNG\0\0" + FAKE_KEY.encode())
        self.assertEqual(self.rejected(), {})


if __name__ == "__main__":
    unittest.main()
