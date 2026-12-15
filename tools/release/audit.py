"""The auditable log the release tools share.

Every step, command and result is one JSON line in the log file (when one is
given) and one short line on the console. Values registered as secrets (a
notarization profile, an API key path or id) are replaced by `<redacted>`
everywhere before anything is written or printed, including the output of the
commands run, so a tool that echoes its arguments cannot leak them.
"""
import json
import shlex
import subprocess
import sys
import time
from pathlib import Path

REDACTED = '<redacted>'


class Log:
    def __init__(self, tool, path=None, stream=None):
        self.tool = tool
        self.path = Path(path) if path else None
        self.stream = stream or sys.stdout
        self.secrets = []
        self.events = []

    def child(self, tool):
        """A log for a sub-tool: same file, console and secrets, shared events."""
        other = Log(tool, self.path, self.stream)
        other.secrets = self.secrets
        other.events = self.events
        return other

    def secret(self, value):
        """Never write or print `value` (nor its JSON-escaped form)."""
        if value:
            value = str(value)
            # As written, JSON-escaped, and shell-quoted (a command line shows it quoted, with its own escapes).
            for form in (value, json.dumps(value)[1:-1], shlex.quote(value), json.dumps(shlex.quote(value))[1:-1]):
                if form and form not in self.secrets:
                    self.secrets.append(form)
            self.secrets.sort(key=len, reverse=True)
        return value

    def redact(self, text):
        text = str(text)
        for value in self.secrets:
            text = text.replace(value, REDACTED)
        return text

    def event(self, step, status, **details):
        record = {'time': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()), 'tool': self.tool,
                  'step': step, 'status': status, **details}
        line = self.redact(json.dumps(record, sort_keys=True, default=str))
        self.events.append(json.loads(line))
        if self.path:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            with self.path.open('a') as stream:
                stream.write(line + '\n')
        summary = details.get('message') or details.get('command') or ''
        print(self.redact(f'[{self.tool}] {step}: {status}' + (f' — {summary}' if summary else '')),
              file=self.stream, flush=True)
        return record

    def run(self, step, argv, execute=True, timeout=None, env=None, input=None):
        """Run `argv` (or, when not executing, only record it). Returns the
        CompletedProcess (text output) or None for a dry run. Never raises for a
        non-zero exit: the caller decides."""
        # Each argument is redacted before the line is quoted: shlex.join rewrites a value with a quote in it,
        # and the rewritten form is not the value.
        command = ' '.join(REDACTED if self.redact(str(a)) == REDACTED else shlex.quote(self.redact(str(a)))
                           for a in argv)
        if not execute:
            self.event(step, 'dry-run', command=command)
            return None
        try:
            result = subprocess.run([str(a) for a in argv], capture_output=True, text=True,
                                    timeout=timeout, env=env, input=input)
        except subprocess.TimeoutExpired:
            self.event(step, 'timeout', command=command, timeout=timeout)
            raise
        self.event(step, 'ok' if result.returncode == 0 else 'failed', command=command,
                   exitCode=result.returncode, stdout=result.stdout[-4000:], stderr=result.stderr[-4000:])
        return result
