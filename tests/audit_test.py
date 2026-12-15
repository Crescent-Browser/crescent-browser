"""The shared audit log never writes or prints a registered secret, however it is quoted or escaped."""
import io
import json
import shlex
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/release'))
from audit import Log, REDACTED  # noqa: E402

SECRETS = ["plain-profile", "team's-profile", 'say "hello"', "back\\slash", "mix'd \"both\" \\ and $dollar", 'ünïcode-ключ']


class Redaction(unittest.TestCase):
    def check(self, secret):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'log.jsonl'
            stream = io.StringIO()
            log = Log('test', path, stream)
            log.secret(secret)
            # In an argument (the command line is shown quoted), echoed back by the tool, and in a message.
            result = log.run('echo', ['/bin/echo', '--keychain-profile', secret, '--flag=' + secret])
            log.event('note', 'ok', message=f'using {secret}')
            self.assertEqual(result.returncode, 0)
            everything = stream.getvalue() + path.read_text() + json.dumps(log.events)
            self.assertNotIn(secret, everything)
            # The command line shows an argument shell-quoted, and the log is JSON: neither form may carry it.
            for form in (shlex.quote(secret), json.dumps(shlex.quote(secret))[1:-1], json.dumps(secret)[1:-1]):
                self.assertNotIn(form, everything)
            # Nor the pieces of a value a quote splits ("team's-profile" becomes 'team'"'"'s-profile).
            if "'" in secret:
                tail = secret.split("'")[-1]
                self.assertNotIn("'\"'\"'" + tail, everything)
            self.assertIn(REDACTED, everything)
            # The log is still one JSON object per line.
            for line in path.read_text().splitlines():
                json.loads(line)

    def test_every_kind_of_secret(self):
        for secret in SECRETS:
            with self.subTest(secret=secret):
                self.check(secret)

    def test_a_child_log_shares_the_secrets(self):
        stream = io.StringIO()
        parent = Log('parent', stream=stream)
        parent.secret("it's-a-secret")
        parent.child('child').event('step', 'ok', message="it's-a-secret")
        self.assertNotIn("it's-a-secret", stream.getvalue())


if __name__ == '__main__':
    unittest.main()
