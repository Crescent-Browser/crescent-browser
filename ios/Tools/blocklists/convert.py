#!/usr/bin/env python3
"""Crescent's Adblock Plus -> WKContentRuleList converter (MIT, standard library only).

Turns a filter list in Adblock Plus / uBlock syntax into the JSON that WebKit compiles into a `WKContentRuleList`. It supports the part of the syntax that WebKit can
act on and DROPS the rest (procedural cosmetic filters, scriptlets, `$redirect`, `$csp`, `$removeparam`, regular expressions outside WebKit's small subset, non-ASCII
patterns). The rules of what is kept, and the order they are written in, are in ios/docs/content-blocking.md.

Order inside a list (WebKit's `ignore-previous-rules` works only inside its own list, and only on rules written before it):
  1. network blocks
  2. one rule that un-blocks top-level page loads, so a page whose address contains "/ads/" still opens (Adblock Plus does not block the page itself unless a
     filter says `$document`)
  3. `@@` network exceptions
  4. `$document` blocks (a whole site: an exception without `$document` does not lift them, as in Adblock Plus)
  5. `$important` blocks (they win over exceptions)
  6. element hiding (`css-display-none`), generic first, then per site; `#@#` exceptions through `unless-domain`
  7. `@@...$document` exceptions (for the pages named: everything on them is lifted, blocks and hides alike)
  8. Crescent's own exceptions (only `@@` lines count; they are written as bare exceptions and never repeat the rules above)

`@@...$generichide` names pages where the generic hiding rules are off: those rules get `unless-top-url` for the pages (WebKit takes only one of
if-domain, unless-domain, if-top-url and unless-top-url in a rule, so the few selectors that also have a `#@#` exception keep only that). It never lifts anything else: a
page-wide `ignore-previous-rules` there would switch the whole list off on YouTube, Reddit and a hundred more sites (a review found exactly that).
`$elemhide` and `$specifichide` exceptions are dropped (counted): there is no way to say them that does not also lift the blocks.

The first rule of every list is an inert notice rule; JSON has no comments, so the attribution is in manifest.json and NOTICE.txt.
"""
import collections
import hashlib
import json
import re
import sys

CONVERTER_VERSION = "2"
MAX_RULES = 75_000                       # per list: well under WebKit's hard limit of 150,000, and what keeps one compile short
SELECTORS_PER_RULE = 250

# Every type a `~type` filter can still apply to, once the negated ones are taken out (not popups). A filter with no type option at all names no types: WebKit then
# applies it to everything, including the page itself, which TOP_FRAME_UNBLOCK takes back for the top frame. (`raw` is WebKit's name for fetch, XHR, ping, WebSocket
# and the rest, and is the one that every iOS version has.)
ALL_TYPES = ["document", "font", "image", "media", "raw", "script", "style-sheet", "svg-document"]
TYPE_MAP = {
    "script": "script", "image": "image", "stylesheet": "style-sheet", "font": "font", "media": "media",
    "xmlhttprequest": "raw", "xhr": "raw", "websocket": "raw", "other": "raw", "object": "raw",
    "object-subrequest": "raw", "fetch": "raw",
}
# `ping` (a beacon) is not a type WebKit's rules can name on every iOS version: written as `raw` it would block ordinary fetch and XHR of the same address, first-party
# ones included (`/_blazor/*$ping` would have blocked a Blazor application's own connection). A filter for pings alone is dropped; one with other types keeps those.
PING_OPTIONS = {"ping"}
# options that change what a request is or does beyond what WebKit can express: the filter is dropped
DROP_OPTIONS = {"removeparam", "redirect", "redirect-rule", "csp", "rewrite", "replace", "header", "permissions", "denyallow", "to", "method",
                "urltransform", "uritransform", "urlskip", "cname", "strict1p", "strict3p", "genericblock", "sitekey", "webrtc", "popup", "inline-script",
                "inline-font", "content", "jsinject", "extension", "stealth"}
IGNORED_OPTIONS = {"match-case", "~match-case", "all"}
COSMETIC_EXCEPTION_OPTIONS = {"elemhide", "ehide", "generichide", "ghide", "specifichide", "shide"}
PROCEDURAL = re.compile(r":(-abp-|has-text|has\(|xpath|upward|remove|style|matches-|min-text|watch-attr|contains|properties|matches-path|others|is\(|where\(|has\b)")
NON_ASCII = re.compile(r"[^\x00-\x7f]")
SEPARATOR = "[^a-zA-Z0-9_.%-]"
HOST_START = r"^[^:]+://+([^:/]+\.)?"
COSMETIC = re.compile(r"^([^#$]*?)(##\+js|#@#\+js|#\$#|#@\$#|#%#|#@%#|#\?#|#@\?#|#\$\?#|##\^|#@#\^|#@#|##)(.*)$")

NOTICE_RULE = {"trigger": {"url-filter": "^crescent-notice:"}, "action": {"type": "ignore-previous-rules"}}
TOP_FRAME_UNBLOCK = {"trigger": {"url-filter": ".*", "resource-type": ["document"], "load-context": ["top-frame"]}, "action": {"type": "ignore-previous-rules"}}


def escape(text):
    return re.sub(r"([.?+(){}\[\]\\$|])", r"\\\1", text)


def pattern_to_regex(pattern):
    """The WebKit regular expression for an Adblock Plus address pattern, and a note of its kind; (None, why) if WebKit's regular expressions cannot say it."""
    if pattern.startswith("/") and pattern.endswith("/") and len(pattern) > 2:
        body = pattern[1:-1]
        if re.search(r"\\[dwsbDWSB]|\{|\||\(\?|\\u|[^\x00-\x7f]", body):
            return None, "regex-unsupported"
        return body, "regex"
    if NON_ASCII.search(pattern):
        return None, "non-ascii"
    host = pattern.startswith("||")
    start = pattern.startswith("|") and not host
    body = pattern[2:] if host else (pattern[1:] if start else pattern)
    end = body.endswith("|")
    if end:
        body = body[:-1]
    out = ""
    for index, char in enumerate(body):
        if char == "*":
            out += ".*"
        elif char == "^":
            out += SEPARATOR if index < len(body) - 1 else "\0END"
        else:
            out += escape(char)
    out = out.replace("\0END", SEPARATOR if not end else "")
    # a trailing ^ on a host: the host is followed by ":" or "/" (an address always has a path)
    if out.endswith(SEPARATOR) and host and "/" not in body:
        out = out[: -len(SEPARATOR)] + "[:/]"
    while out.startswith(".*"):
        out = out[2:]
    if host:
        out = HOST_START + out
    elif start:
        out = "^" + out
    if end:
        out += "$"
    if not out or out == ".*":
        return ".*", "plain"
    return out, "host" if host else ("anchored" if start else "plain")


def ascii_domain(domain):
    if not NON_ASCII.search(domain):
        return domain
    try:
        return domain.encode("idna").decode()
    except UnicodeError:
        return None


def parse_domains(value, separator="|"):
    """(included, excluded) as WebKit writes them ("*example.com" covers subdomains), or (None, None) if one cannot be written."""
    included, excluded = [], []
    for item in value.split(separator):
        negated = item.startswith("~")
        item = item.lstrip("~").lower().strip()
        if not item or "*" in item or item.startswith("/"):
            return None, None
        item = ascii_domain(item)
        if not item:
            return None, None
        (excluded if negated else included).append("*" + item)
    return included, excluded


def safe_selector(selector):
    return not (PROCEDURAL.search(selector) or NON_ASCII.search(selector) or "{" in selector or "}" in selector or selector.strip() == "")


def top_url_regex(pattern):
    """The regular expression for pages named by a `$document` or `$elemhide` exception (a host pattern or a substring), for `if-top-url`."""
    regex, kind = pattern_to_regex(pattern or "*")
    return None if regex is None else regex


class Result:
    def __init__(self):
        self.stats = collections.Counter()
        self.blocks, self.document_blocks, self.exceptions, self.important = [], [], [], []
        self.generic_selectors, self.specific = [], collections.defaultdict(list)
        self.generic_exceptions = collections.defaultdict(set)
        self.page_exceptions = []
        self.generic_hide_exceptions = []

    def page_rules(self):
        """`@@...$document` exceptions: one rule per page pattern, in the order first seen."""
        pages, seen = [], set()
        for regex in self.page_exceptions:
            if regex not in seen:
                seen.add(regex)
                pages.append({"trigger": {"url-filter": ".*", "if-top-url": [regex]}, "action": {"type": "ignore-previous-rules"}})
        return pages

    def own_rules(self):
        """What Crescent's own exception lines add at the end of a list: exceptions only, never the rules every list already has."""
        return self.exceptions + self.page_rules()

    def rules(self, own_exceptions=()):
        generic_off = sorted(set(self.generic_hide_exceptions))
        hides = []
        plain = [s for s in self.generic_selectors if s not in self.generic_exceptions]
        for i in range(0, len(plain), SELECTORS_PER_RULE):
            trigger = {"url-filter": ".*"}
            if generic_off:
                trigger["unless-top-url"] = list(generic_off)
            hides.append({"trigger": trigger, "action": {"type": "css-display-none", "selector": ", ".join(plain[i:i + SELECTORS_PER_RULE])}})
        excepted = collections.defaultdict(list)
        for selector in self.generic_selectors:
            if selector in self.generic_exceptions:
                excepted[tuple(sorted(self.generic_exceptions[selector]))].append(selector)
        for domains in sorted(excepted):
            sels = excepted[domains]
            for i in range(0, len(sels), SELECTORS_PER_RULE):
                # (a selector that has a `#@#` exception keeps only that: repeating the generichide pages in each of these rules would add megabytes for the few
                # selectors that are in both)
                trigger = {"url-filter": ".*", "unless-domain": list(domains)}
                hides.append({"trigger": trigger, "action": {"type": "css-display-none", "selector": ", ".join(sels[i:i + SELECTORS_PER_RULE])}})
        for (included, excluded) in sorted(self.specific):
            sels = self.specific[(included, excluded)]
            trigger = {"url-filter": ".*"}
            if included:
                trigger["if-domain"] = list(included)
            elif excluded:
                trigger["unless-domain"] = list(excluded)
            for i in range(0, len(sels), SELECTORS_PER_RULE):
                hides.append({"trigger": dict(trigger), "action": {"type": "css-display-none", "selector": ", ".join(sels[i:i + SELECTORS_PER_RULE])}})
        return ([NOTICE_RULE] + self.blocks + [TOP_FRAME_UNBLOCK] + self.exceptions + self.document_blocks + self.important + hides + self.page_rules() + list(own_exceptions))


def split_options(body):
    """(address pattern, [options]) of a network filter's text (no leading `@@`): the options are what follows the last `$`, unless the filter is a regular expression."""
    if "$" in body and not (body.startswith("/") and body.endswith("/")):
        index = body.rfind("$")
        return body[:index], [option.strip() for option in body[index + 1:].split(",") if option.strip()]
    return body, []


def filter_key(line, without=None):
    """What identifies a filter for `$badfilter`: its exception mark, address pattern and options, in any order, `without` (an option) left out. None for a cosmetic filter."""
    if COSMETIC.match(line) and not (line.startswith("/") and "#" not in line.split("$")[0]):
        return None
    exception = line.startswith("@@")
    pattern, options = split_options(line[2:] if exception else line)
    return (exception, pattern, tuple(sorted(option for option in options if option.split("=")[0].lower() != without)))


def convert_lines(lines, result=None):
    result = result or Result()
    stats = result.stats
    badfiltered = set()
    for line in lines:
        if "badfilter" in line and "$" in line:
            key = filter_key(line.strip(), without="badfilter")
            if key is not None:
                badfiltered.add(key)
    for raw in lines:
        line = raw.strip()
        if not line or line.startswith("!") or line.startswith("["):
            stats["comment"] += 1
            continue
        if "badfilter" not in line and "$" in line and filter_key(line) in badfiltered:
            stats["drop:badfiltered"] += 1
            continue
        if "badfilter" in line:
            stats["drop:badfilter"] += 1
            continue
        match = COSMETIC.match(line)
        if match and not (line.startswith("/") and "#" not in line.split("$")[0]):
            domain, separator, selector = match.groups()
            if separator in ("##+js", "#@#+js", "#%#", "#@%#"):
                stats["drop:scriptlet"] += 1
            elif separator in ("#$#", "#@$#", "#$?#"):
                stats["drop:css-injection"] += 1
            elif separator in ("##^", "#@#^"):
                stats["drop:html-filter"] += 1
            elif separator in ("#?#", "#@?#") or not safe_selector(selector):
                stats["drop:procedural-or-unsafe-selector"] += 1
            elif separator == "#@#":
                included, _ = parse_domains(domain, ",") if domain else ([], [])
                if included is None:
                    stats["drop:bad-domain"] += 1
                else:
                    stats["hide-exception"] += 1
                    result.generic_exceptions[selector].update(included)
            elif not domain:
                stats["hide-generic"] += 1
                result.generic_selectors.append(selector)
            else:
                included, excluded = parse_domains(domain, ",")
                if included is None:
                    stats["drop:bad-domain"] += 1
                else:
                    if included and excluded:
                        excluded = []             # WebKit takes one of the two: keep where it applies
                    stats["hide-specific"] += 1
                    result.specific[(tuple(sorted(included)), tuple(sorted(excluded)))].append(selector)
            continue
        convert_network(line, result)
    return result


def convert_network(line, result):
    stats = result.stats
    exception = line.startswith("@@")
    body = line[2:] if exception else line
    options = {}
    pattern, option_list = split_options(body)
    for option in option_list:
        key, _, value = option.partition("=")
        options[key.strip().lower()] = value
    keys = set(options)
    bad = sorted(k for k in keys if k.lstrip("~") in DROP_OPTIONS)
    if bad:
        stats["drop:option-" + bad[0].lstrip("~")] += 1
        return
    if keys & COSMETIC_EXCEPTION_OPTIONS or ("document" in keys and exception) or ("doc" in keys and exception):
        # `@@||site^$document` names pages where nothing is blocked or hidden; `$generichide` pages where the generic hiding is off; `$elemhide` and
        # `$specifichide` cannot be said without also lifting the blocks, so they are dropped.
        if exception and keys <= {"generichide", "ghide", "domain"} and "domain" in keys and pattern in ("", "*"):
            # `@@$generichide,domain=a.com|b.com`: the generic hiding is off on those sites (a page of the site or of its subdomains)
            included, excluded = parse_domains(options["domain"])
            if not included or excluded or not (keys & {"generichide", "ghide"}):
                stats["drop:page-exception-with-other-options"] += 1
                return
            stats["exception:generichide"] += 1
            for domain in included:
                result.generic_hide_exceptions.append(HOST_START + escape(domain[1:]) + "[:/]")
            return
        if not exception or "domain" in keys or (keys - COSMETIC_EXCEPTION_OPTIONS - {"document", "doc"}):
            stats["drop:page-exception-with-other-options"] += 1
            return
        regex = top_url_regex(pattern)
        if regex is None:
            stats["drop:page-exception-pattern"] += 1
        elif keys & {"document", "doc"}:
            stats["exception:page"] += 1
            result.page_exceptions.append(regex)
        elif keys & {"generichide", "ghide"}:
            stats["exception:generichide"] += 1
            result.generic_hide_exceptions.append(regex)
        else:
            stats["drop:elemhide-exception"] += 1
        return
    regex, kind = pattern_to_regex(pattern or "*")
    if regex is None:
        stats["drop:" + kind] += 1
        return
    trigger = {"url-filter": regex}
    if "match-case" in keys:
        trigger["url-filter-is-case-sensitive"] = True
    types, negated = [], []
    document_block = False
    subdocument = False
    ping = False
    for key in sorted(keys):
        base = key.lstrip("~")
        negative = key.startswith("~")
        if base in PING_OPTIONS:
            ping = ping or not negative             # (`~ping` names nothing else: the rest is what it applies to anyway)
        elif base in TYPE_MAP:
            (negated if negative else types).append(TYPE_MAP[base])
        elif base in ("document", "doc"):
            if negative:
                stats["drop:~document"] += 1
                return
            document_block = True
        elif base == "subdocument":
            if negative:
                negated.append("document")
            else:
                subdocument = True
        elif base in ("third-party", "3p"):
            trigger["load-type"] = ["first-party"] if negative else ["third-party"]
        elif base in ("first-party", "1p"):
            trigger["load-type"] = ["third-party"] if negative else ["first-party"]
        elif base in ("domain", "from"):
            included, excluded = parse_domains(options[key])
            if included is None:
                stats["drop:bad-domain-option"] += 1
                return
            if included:
                trigger["if-domain"] = included
            elif excluded:
                trigger["unless-domain"] = excluded
        elif base in IGNORED_OPTIONS or base == "important":
            pass
        else:
            stats["drop:unknown-option-" + base] += 1
            return
    if document_block:
        if exception:
            return
        trigger["resource-type"] = ["document"]
        trigger["load-context"] = ["top-frame"]
        stats["block:document"] += 1
        result.document_blocks.append({"trigger": trigger, "action": {"type": "block"}})
        return
    if ping and not types and not subdocument:
        stats["drop:ping-only"] += 1
        return
    if ping:
        stats["note:ping-dropped"] += 1
    frame_trigger = None
    if subdocument and not types:
        trigger["resource-type"] = ["document"]
        trigger["load-context"] = ["child-frame"]
    else:
        if types:
            chosen = sorted(set(types))
        elif negated:
            chosen = [t for t in ALL_TYPES if t not in negated]
        else:
            chosen = None
        if chosen is not None and not chosen:
            stats["drop:no-types-left"] += 1
            return
        if chosen is not None:
            trigger["resource-type"] = chosen
        if subdocument:
            # a filter for a child frame and other types (`$subdocument,xmlhttprequest`) is two rules: one for the other types and one for the frame
            stats["note:subdocument-with-types"] += 1
            frame_trigger = {key: value for key, value in trigger.items() if key != "resource-type"}
            frame_trigger["resource-type"] = ["document"]
            frame_trigger["load-context"] = ["child-frame"]
    if not exception and regex == ".*":
        # A filter with no address pattern, only types (`$third-party,ping`, `$websocket,domain=...`): in WebKit `raw` is fetch, XHR, ping and WebSocket together, so
        # this would block every third-party request of that kind on every page (or on a whole site). Found by a live check; never write one.
        chosen = trigger.get("resource-type")
        if (chosen and "raw" in chosen) or (not chosen and "if-domain" not in trigger):
            stats["drop:too-broad"] += 1
            return
    for each in ([trigger] + ([frame_trigger] if frame_trigger else [])):
        rule = {"trigger": each, "action": {"type": "ignore-previous-rules" if exception else "block"}}
        if exception:
            stats["exception:network"] += 1
            result.exceptions.append(rule)
        elif "important" in keys:
            stats["block:important"] += 1
            result.important.append(rule)
        else:
            stats["block:" + kind] += 1
            result.blocks.append(rule)


def convert(lines, own_exceptions=()):
    """(rules, stats) for a list's lines."""
    result = convert_lines(lines)
    own = convert_lines(own_exceptions).own_rules() if own_exceptions else []
    return result.rules(own), result.stats


def dump(rules):
    """The bytes written to disk: no spaces, sorted keys, so a refresh is a reviewable diff."""
    return json.dumps(rules, separators=(",", ":"), sort_keys=True, ensure_ascii=True).encode()


def main(argv):
    if len(argv) < 3:
        print("usage: convert.py <list.txt> <out.json> [own-exceptions.txt]")
        return 2
    lines = open(argv[1], encoding="utf-8").read().splitlines()
    own = open(argv[3], encoding="utf-8").read().splitlines() if len(argv) > 3 else []
    rules, stats = convert(lines, own)
    if len(rules) > MAX_RULES:
        print(f"{len(rules)} rules is over the cap of {MAX_RULES}", file=sys.stderr)
        return 1
    data = dump(rules)
    open(argv[2], "wb").write(data)
    print(f"{len(rules)} rules, {len(data)} bytes, sha256 {hashlib.sha256(data).hexdigest()[:16]}")
    for key, value in sorted(stats.items()):
        print(f"  {key:44s} {value}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
