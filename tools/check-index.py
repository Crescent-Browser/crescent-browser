#!/usr/bin/env python3
"""Rejects staged files that must never be committed.

Checks what `git commit` would record: added, copied, modified and renamed paths
(deletions are always fine). It rejects signing material, environment files,
private local state and well-known secret formats. It prints the path and the
rule that matched, never the matching content.

    python3 tools/check-index.py            # check the index of this repository
    python3 tools/check-index.py --repo DIR # check another repository
    python3 tools/check-index.py --tracked  # check every tracked file for home-directory paths

A home-directory path (`/Users/<login>/...`, `/System/Volumes/Data/Users/<login>/...`, `C:\\Users\\<login>\\...` in any case) names the person who ran a tool, and receipts that
are ever published must not carry it: write `<home>` instead. Obvious placeholders (`/Users/me`, `/Users/someone`,
`/Users/Shared`, `/Users/runner`, ...) are fine, and so is a route or an id: the login must have a separator after it and a letter
in it (`GET /Users/42` and `/Users/42/x` are not homes; a bare `/Users/<login>` with nothing after it is not matched either). `--tracked` is how tests and CI keep the whole tree clean; the staged check
keeps a new occurrence from being committed. It prints the path, never the content.

Exit status 0 means nothing matched; 1 means at least one path was rejected.
"""
from __future__ import annotations

import argparse
import fnmatch
import re
import subprocess
import sys
from pathlib import PurePosixPath

# Synthetic browser data used by tests lives here and is allowed.
FIXTURE_ROOTS = ("fixtures/", "tests/", "chromium/crescent/testdata/")

# Paths that hold local or private state in this project.
PRIVATE_PREFIXES = (
    ".cache/", ".data/", "build/", "output/", "assets/", "node_modules/",
)
PRIVATE_PATHS = ("research/arc/library-parity/archive-filters.png",)

# Signing and credential files, by name.
SECRET_NAME_PATTERNS = (
    "*.p12", "*.pfx", "*.p8", "*.mobileprovision", "*.provisionprofile",
    "*.keychain", "*.keychain-db", "*.jks", "*.keystore", "*.ppk",
    "id_rsa", "id_rsa.*", "id_ed25519", "id_ed25519.*", "id_ecdsa", "id_ecdsa.*",
    ".netrc", ".npmrc", ".pypirc", "credentials.json", "service-account*.json",
)
ENV_ALLOWED = (".env.example", ".env.sample", ".env.template")

# Browser profile files that hold real cookies, passwords or history.
PROFILE_DATA_NAMES = (
    "Cookies", "Login Data", "Login Data For Account", "Web Data", "History",
    "Local State", "Safe Storage", "key4.db", "logins.json", "cookies.sqlite",
    "places.sqlite", "StorableSidebar.json", "StorableSpaces.json",
)

# A home-directory path: macOS `/Users/<login>/` (also as the Data volume spells it, `/System/Volumes/Data/Users/<login>/`) or Windows
# `C:\Users\<login>\` (in any case: `C:\USERS\<login>\` is the same folder), unless <login> is an obvious placeholder, in the
# forms they take in text, in JSON strings (`C:\\Users\\<login>\\`, `\/Users\/<login>\/`) and in URLs (`%2FUsers%2F<login>%2F`, `%5C`).
# What makes it a home and not a route or an id: a separator AFTER the login (`/Users/<login>/...`: `GET /Users/42` and `/Users/profile`
# at the end of a line are not paths of a person), and a login that has a letter in it (not an id such as `/Users/42/`).
# `Users` is matched exactly for a macOS path, so URL paths in filter lists (/users/track/x) are not homes; only the placeholder
# names ignore case there.
_SLASH = rb"(?:/|\\/|%2[Ff])"  # `/`, `\/` (JSON-escaped), `%2F`
_SEPARATOR = rb"(?:\\\\|\\/|[/\\]|%2[Ff]|%5[Cc])"  # `\\`, `\/`, `/`, `\`, `%2F`, `%5C`
_NAME = (rb"(?!(?i:me|someone|user|you|name|username|example|shared|guest|runner|public|default)(?![A-Za-z0-9._-]))"
         rb"(?=[A-Za-z0-9._-]*[A-Za-z])[A-Za-z0-9._-]+")
HOME_PATH_NAME = "home-directory path"
HOME_PATH = re.compile(
    rb"(?<![A-Za-z0-9_.-])(?:" + _SLASH + rb"System" + _SLASH + rb"Volumes" + _SLASH + rb"Data)?" + _SLASH + rb"Users" + _SLASH + _NAME + _SLASH
    + rb"|(?<![A-Za-z0-9_])[A-Za-z](?::|%3[Aa])" + _SEPARATOR + rb"(?i:users)" + _SEPARATOR + _NAME + _SEPARATOR,
)

# Content rules for text files: (name, regex).
CONTENT_RULES = (
    ("private key", re.compile(rb"-----BEGIN (?:RSA |EC |DSA |OPENSSH |ENCRYPTED )?PRIVATE KEY-----")),
    ("AWS access key", re.compile(rb"\bAKIA[0-9A-Z]{16}\b")),
    ("GitHub token", re.compile(rb"\b(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{40,})\b")),
    ("Anthropic key", re.compile(rb"\bsk-ant-[A-Za-z0-9_-]{20,}")),
    ("OpenAI-style key", re.compile(rb"\bsk-(?:proj-)?[A-Za-z0-9]{32,}\b")),
    ("Slack token", re.compile(rb"\bxox[abprs]-[A-Za-z0-9-]{10,}")),
    ("Stripe secret key", re.compile(rb"\b[rs]k_live_[A-Za-z0-9]{20,}")),
    ("Google API key", re.compile(rb"\bAIza[0-9A-Za-z_-]{35}\b")),
    (HOME_PATH_NAME, HOME_PATH),
)
MAX_SCAN_BYTES = 2 * 1024 * 1024


def git(repo: str, *args: str) -> bytes:
    return subprocess.run(["git", "-C", repo, *args], check=True, capture_output=True).stdout


def staged_paths(repo: str) -> list[str]:
    out = git(repo, "diff", "--cached", "--name-status", "-z", "--find-renames", "--diff-filter=ACMR")
    fields = out.split(b"\0")
    paths, i = [], 0
    while i < len(fields) and fields[i]:
        status = fields[i].decode()
        if status[0] in "RC":
            paths.append(fields[i + 2].decode("utf-8", "surrogateescape"))
            i += 3
        else:
            paths.append(fields[i + 1].decode("utf-8", "surrogateescape"))
            i += 2
    return paths


def path_reason(path: str) -> str | None:
    name = PurePosixPath(path).name
    in_fixtures = path.startswith(FIXTURE_ROOTS)
    if path in PRIVATE_PATHS or path.startswith(PRIVATE_PREFIXES):
        return "private local state"
    if (name == ".env" or name.startswith(".env.")) and name not in ENV_ALLOWED:
        return "environment file"
    if any(fnmatch.fnmatchcase(name, p) for p in SECRET_NAME_PATTERNS):
        return "signing or credential file"
    if name in PROFILE_DATA_NAMES and not in_fixtures:
        return "browser profile data outside fixtures"
    return None


def content_reason(repo: str, path: str) -> str | None:
    blob = git(repo, "show", f":{path}")
    if len(blob) > MAX_SCAN_BYTES or b"\0" in blob[:8192]:
        return None  # Binary or very large: path rules only.
    for name, rule in CONTENT_RULES:
        if rule.search(blob):
            return name
    return None


def has_home_path(blob: bytes) -> bool:
    """Whether a text blob holds a home-directory path (binary files are not looked into)."""
    return b"\0" not in blob[:8192] and HOME_PATH.search(blob) is not None


def tracked_home_paths(repo: str) -> list[str]:
    """Tracked files (as the index holds them) that hold a home-directory path. One `git cat-file --batch` reads every blob."""
    entries = git(repo, "ls-files", "-s", "-z").split(b"\0")
    wanted = []  # (blob id, path) of each ordinary file; links and submodules are not files to look into
    for entry in entries:
        if not entry:
            continue
        meta, _, path = entry.partition(b"\t")
        mode, blob_id, _stage = meta.split()
        if mode in (b"100644", b"100755"):
            wanted.append((blob_id, path.decode("utf-8", "surrogateescape")))
    batch = subprocess.run(["git", "-C", repo, "cat-file", "--batch"], input=b"".join(blob_id + b"\n" for blob_id, _ in wanted),
                           check=True, capture_output=True).stdout
    found, at = [], 0
    for _blob_id, path in wanted:
        end = batch.index(b"\n", at)
        size = int(batch[at:end].split()[2])
        content = batch[end + 1:end + 1 + size]
        at = end + 1 + size + 1
        if has_home_path(content):
            found.append(path)
    return found


def check(repo: str) -> list[tuple[str, str]]:
    rejected = []
    for path in staged_paths(repo):
        reason = path_reason(path) or content_reason(repo, path)
        if reason:
            rejected.append((path, reason))
    return rejected


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repo", default=".")
    parser.add_argument("--tracked", action="store_true", help="check every tracked file for home-directory paths, not the index")
    args = parser.parse_args()
    if args.tracked:
        found = tracked_home_paths(args.repo)
        for path in found:
            print(f"rejected: {path} ({HOME_PATH_NAME})")
        if found:
            print(f"{len(found)} tracked file(s) hold a home-directory path; write <home> in its place.")
            return 1
        print("check-index: no home-directory path in a tracked file")
        return 0
    rejected = check(args.repo)
    for path, reason in rejected:
        print(f"rejected: {path} ({reason})")
    if rejected:
        print(f"{len(rejected)} staged path(s) must not be committed; unstage them with `git restore --staged`.")
        return 1
    print("check-index: no staged secrets or private state")
    return 0


if __name__ == "__main__":
    sys.exit(main())
