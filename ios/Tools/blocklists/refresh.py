#!/usr/bin/env python3
"""Refreshes Crescent's bundled blocking lists: one command, reviewable output.

    python3 -I ios/Tools/blocklists/refresh.py            fetch the sources, convert, write everything
    python3 -I ios/Tools/blocklists/refresh.py --offline  convert the sources already in sources/ (no network)

Writes (all deterministic, so a refresh is a diff a person can read):
    ios/Tools/blocklists/sources/<name>.txt                    the source lists as fetched
    ios/CrescentMobile/Resources/ContentBlocking/<name>.json   the WKContentRuleLists (ads, trackers, cookie-banners)
    ios/CrescentMobile/Resources/ContentBlocking/manifest.json where each came from, its SHA-256, rule counts and sizes
Nothing is fetched at build time. Standard library only.
"""
import hashlib
import json
import pathlib
import re
import sys
import time
import urllib.error
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))         # (-I leaves the script's own folder off the path; this is our folder, not a downloaded one)
import convert  # noqa: E402
SOURCES = HERE / "sources"
RESOURCES = HERE.parent.parent / "CrescentMobile" / "Resources" / "ContentBlocking"
MAX_BUNDLED_BYTES = 20 * 1024 * 1024         # the app-size budget for the converted lists, together


MAX_FETCH_BYTES = 40 * 1024 * 1024           # one source list (EasyList is about 3 MB)
FETCH_SECONDS = 300                          # one source list, all of it
MAX_BUNDLED_RULES = 140_000                  # the lists together: well under what WebKit takes in all (see ios/docs/content-blocking.md)
# the least a list that is real has: a response that is empty, or an error page that happens to be text, is refused instead of becoming a list with nothing in it
MIN_RULES = {"ads": 10_000, "trackers": 10_000, "cookie-banners": 1_000}


class HTTPSOnly(urllib.request.HTTPRedirectHandler):
    """A redirect to anything but https is refused: a list taken over a downgraded address could be anything."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if not newurl.lower().startswith("https://"):
            raise urllib.error.URLError(f"refusing a redirect to {newurl}")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def fetch(url):
    if not url.lower().startswith("https://"):
        raise urllib.error.URLError(f"refusing {url}: not https")
    request = urllib.request.Request(url, headers={"User-Agent": "Crescent-refresh/1"})
    deadline = time.monotonic() + FETCH_SECONDS
    data = bytearray()
    with urllib.request.build_opener(HTTPSOnly).open(request, timeout=60) as response:
        while True:
            chunk = response.read(1 << 20)
            if not chunk:
                break
            data += chunk
            if len(data) > MAX_FETCH_BYTES:
                raise urllib.error.URLError(f"{url} is over {MAX_FETCH_BYTES} bytes")
            if time.monotonic() > deadline:
                raise urllib.error.URLError(f"{url} took longer than {FETCH_SECONDS} s")
    return bytes(data).decode("utf-8")


def expand_template(source):
    """The cookie list is built from a template that includes files of the EasyList repository; take them at the pinned commit."""
    base = f"https://raw.githubusercontent.com/{source['repository']}/{source['commit']}/"
    template = fetch(base + source["template"])

    def include(match):
        return fetch(base + match.group(1)).rstrip("\n") + "\n"
    expanded = re.sub(r"^%include easylist:(.+?)%$", include, template, flags=re.M)
    return expanded.replace("%timestamp%", f"pinned at {source['commit'][:12]}")


def header_line(text, key):
    match = re.search(rf"^! {key}: (.*)$", text, flags=re.M)
    return match.group(1).strip() if match else None


def main(argv):
    offline = "--offline" in argv
    config = json.loads((HERE / "sources.json").read_text())
    own = (HERE / "crescent-exceptions.txt").read_text().splitlines()
    SOURCES.mkdir(exist_ok=True)
    RESOURCES.mkdir(parents=True, exist_ok=True)
    manifest = {"converterVersion": convert.CONVERTER_VERSION, "licence": config["licence"], "credit": config["credit"], "lists": []}
    total_bytes = total_rules = 0
    staged = []                                   # (source path, source text to write or None, json name, json bytes): nothing is written until all of them are good
    for source in config["lists"]:
        path = SOURCES / f"{source['name']}.txt"
        fetched = None
        if not offline:
            fetched = fetch(source["url"]) if source["kind"] == "url" else expand_template(source)
            text = fetched
        else:
            text = path.read_text(encoding="utf-8")
        rules, stats = convert.convert(text.splitlines(), own)
        if len(rules) > convert.MAX_RULES:
            print(f"{source['name']}: {len(rules)} rules is over the cap of {convert.MAX_RULES}", file=sys.stderr)
            return 1
        if len(rules) < MIN_RULES.get(source["name"], 1):
            print(f"{source['name']}: {len(rules)} rules is under {MIN_RULES.get(source['name'], 1)}: not a list (the old one is kept)", file=sys.stderr)
            return 1
        data = convert.dump(rules)
        staged.append((path, fetched, source["name"], data))
        total_bytes += len(data)
        total_rules += len(rules)
        source_bytes = (fetched.encode("utf-8") if fetched is not None else path.read_bytes())
        entry = {"name": source["name"], "title": source["title"],
                 "source": source.get("url") or f"https://github.com/{source['repository']}/blob/{source['commit']}/{source['template']}",
                 "commit": source.get("commit"), "sourceVersion": header_line(text, "Version"), "sourceLastModified": header_line(text, "Last modified"),
                 "sourceSha256": hashlib.sha256(source_bytes).hexdigest(), "sourceLines": len(text.splitlines()),
                 "rules": len(rules), "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
                 "dropped": {k[5:]: v for k, v in sorted(stats.items()) if k.startswith("drop:")}}
        manifest["lists"].append({k: v for k, v in entry.items() if v is not None})
        print(f"{source['name']}: {len(rules)} rules, {len(data)} bytes")
    if total_bytes > MAX_BUNDLED_BYTES:
        print(f"{total_bytes} bytes is over the budget of {MAX_BUNDLED_BYTES}", file=sys.stderr)
        return 1
    if total_rules > MAX_BUNDLED_RULES:
        print(f"{total_rules} rules is over the budget of {MAX_BUNDLED_RULES}", file=sys.stderr)
        return 1
    manifest["totalRules"], manifest["totalBytes"] = total_rules, total_bytes
    for path, fetched, name, data in staged:     # every list is good: now write
        if fetched is not None:
            path.write_text(fetched, encoding="utf-8", newline="\n")
        (RESOURCES / f"{name}.json").write_bytes(data)
    (RESOURCES / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    print(f"total: {total_rules} rules, {total_bytes} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
