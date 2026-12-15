"""Tests of the maintainer's refresh tool's safety rules (no network: nothing here fetches)."""
import pathlib
import sys
import unittest
import urllib.error
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import refresh  # noqa: E402


class FetchSafety(unittest.TestCase):
    def test_only_https_is_fetched(self):
        with self.assertRaises(urllib.error.URLError):
            refresh.fetch("http://easylist.to/easylist/easylist.txt")

    def test_a_redirect_to_anything_but_https_is_refused(self):
        handler = refresh.HTTPSOnly()
        request = urllib.request.Request("https://easylist.to/easylist/easylist.txt")
        with self.assertRaises(urllib.error.URLError):
            handler.redirect_request(request, None, 302, "Found", {}, "http://evil.example/list.txt")
        with self.assertRaises(urllib.error.URLError):
            handler.redirect_request(request, None, 302, "Found", {}, "file:///etc/passwd")
        redirected = handler.redirect_request(request, None, 302, "Found", {}, "https://cdn.example/list.txt")
        self.assertEqual(redirected.full_url, "https://cdn.example/list.txt")

    def test_a_list_must_be_a_list(self):
        self.assertEqual(set(refresh.MIN_RULES), {"ads", "trackers", "cookie-banners"})
        self.assertTrue(all(count >= 1000 for count in refresh.MIN_RULES.values()))
        self.assertLessEqual(refresh.MAX_BUNDLED_RULES, 150_000, "under what WebKit takes")


if __name__ == "__main__":
    unittest.main()
