#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Crescent's Adblock Plus -> `declarativeNetRequest` converter, format `chromium-dnr-1` (standard library only).

Turns the filter lists in `ios/Tools/blocklists/sources` (EasyList, EasyPrivacy, the EasyList Cookie List, the same text the phone's converter reads) and
Crescent's own exceptions into what the computer's built-in extension needs:

  rules-<list>.json            declarativeNetRequest rules for one list, merged, with ids from the list's own range
  hiding-cookie-banners.json   the cookie list's element-hiding filters, for the extension's content script (not a network rule)
  lists-manifest.json          the bundled manifest (`docs/plans/filter-list-updates.md`: format, sequence, files, sizes, hashes, sources)
  conversion-report.json       what was kept and what was dropped, and why (not shipped in the app)
  LICENSE.txt, NOTICE.txt      the licence of the lists and the notice that goes with the converted files

The converted files are made from CC BY-SA 4.0 lists and are CC BY-SA 4.0 themselves. This script is MIT.

What is kept: network filters, as `block`, `allow` (an `@@` exception) and `allowAllRequests` (`@@...$document`). What is dropped, counted by reason in the
report: popup-only filters (there is no popup type), `$redirect`, `$redirect-rule`, `$removeparam`, `$csp`, `$rewrite`, `$replace`, `$header`, `$method` and the
other options that change a request instead of stopping it (the phone drops the same), regular expressions Chromium's engine cannot run, patterns that are not
ASCII, regular-expression domains, scriptlets and procedural cosmetic filters. Every rule written is a *safe* rule, so the count is limited by the
30,000 dynamic rules the browser allows, not by the 5,000 unsafe ones.

Entity domains (`vinted.*`, uBlock Origin's "this name under any public suffix") cannot be one declarativeNetRequest domain. They are written out under the bounded set
ENTITY_SUFFIXES (below), in `domain=`, `from=`, `to=` and `denyallow=` and in the element-hiding filters' domain lists; a site under a suffix outside the set is not
covered. What is written, and what is still left out (and every exception that is dropped or loses a domain), is counted in the report: an allow rule is never lost
without a number saying so.

Merging (what makes about 110,000 filters into about 15,000 rules): `||host^` filters that differ only in the host become one rule with `requestDomains`;
rules equal but for `initiatorDomains` become one rule with the union; exact duplicates are dropped. Both merges keep what a request does the same
(tests/filter_lists_dnr_test.py checks the converted lists with a small matcher).

The ceiling: the rules of all lists together, plus the room kept for the per-site rules, must not exceed 30,000 (the dynamic-rule limit, and the number of
static rules a built-in extension is guaranteed). Above it the script fails and writes nothing. Regular expressions are limited to 1,000 in all, and every per-site rule
is one (the person's list holds at most 500 sites), so the lists may hold 500; above that it fails too. It fails as well if the entity expansion writes more than
MAX_ENTITY_NAMES names.

Output is deterministic: no times, sorted keys, ids from sorted rules. Run it twice and the bytes are equal.
"""
import argparse
import collections
import datetime
import hashlib
import json
import pathlib
import re
import sys

CONVERTER_VERSION = "1"
FORMAT = "chromium-dnr-1"
SEQUENCE = 1                      # the bundled manifest's sequence: raise it whenever the lists change in a release
MIN_APP_VERSION = "1.0.0"

MAX_DYNAMIC_RULES = 30_000        # the dynamic-rule limit, and the number of static rules every extension is guaranteed
SITE_RESERVE = 1_000              # room kept for the per-site `allowAllRequests` rules (the person's list holds at most this many sites)
MAX_REGEX_RULES = 1_000           # Chromium's limit of regular-expression rules, for the lists and the per-site rules together
SITE_REGEX_RESERVE = 500          # every per-site rule is a regular expression, and the person's list holds at most 500 sites (kMaxSitesOff)
LIST_NAMES = ("ads", "trackers", "cookie-banners")
ID_BASE = {"ads": 1, "trackers": 100_001, "cookie-banners": 200_001}   # each list's own range of rule ids; the per-site rules start at SITE_ID_BASE
SITE_ID_BASE = 900_001
PRIORITY = {"block": 1, "allow": 2, "important": 3, "allowAllRequests": 4}

RESOURCE_TYPES = ["main_frame", "sub_frame", "stylesheet", "script", "image", "font", "object", "xmlhttprequest", "ping", "csp_report", "media",
                  "websocket", "webtransport", "webbundle", "other"]
TYPE_OPTIONS = {
    "script": "script", "image": "image", "stylesheet": "stylesheet", "css": "stylesheet", "font": "font", "media": "media",
    "xmlhttprequest": "xmlhttprequest", "xhr": "xmlhttprequest", "fetch": "xmlhttprequest", "ping": "ping", "beacon": "ping",
    "websocket": "websocket", "other": "other", "object": "object", "object-subrequest": "object",
    "subdocument": "sub_frame", "frame": "sub_frame", "document": "main_frame", "doc": "main_frame",
}
# options that change what a request is or does instead of stopping it, or that this converter cannot express: the filter is dropped
DROP_OPTIONS = {"removeparam", "redirect", "redirect-rule", "csp", "rewrite", "replace", "header", "permissions", "method", "cname", "webrtc",
                "genericblock", "sitekey", "inline-script", "inline-font", "content", "jsinject", "extension", "stealth", "strict1p", "strict3p",
                "urltransform", "uritransform", "urlskip", "empty", "mp4", "ipaddress", "from-redirect"}
IGNORED_OPTIONS = {"important", "match-case", "badfilter", "all"}
PAGE_COSMETIC_OPTIONS = {"elemhide", "ehide", "generichide", "ghide", "specifichide", "shide"}

COSMETIC = re.compile(r"^([^#$]*?)(##\+js|#@#\+js|#\$#|#@\$#|#%#|#@%#|#\?#|#@\?#|#\$\?#|##\^|#@#\^|#@#|##)(.*)$")
HOST_FILTER = re.compile(r"^\|\|([a-z0-9_-]+(?:\.[a-z0-9_-]+)+)\^$")
# RE2 (what Chromium runs) has no look-around and no back-references; everything else is left to the browser, which says so for each rule
UNSUPPORTED_REGEX = re.compile(r"\(\?[=!<]|\\[1-9]")
# Chromium compiles a regular expression within 2 KB and leaves one that does not fit out of the ruleset without a word (isRegexSupported still says yes). A counted
# repetition of 20 or more is where that happens in the real lists (a live check of 27 expressions: all with {20,} to {100,} were left out, all up to {18} were kept).
COUNTED_REPETITION = re.compile(r"\{(\d+)(?:,(\d*))?\}")
MAX_REPETITION = 19
# selectors that are not CSS: uBlock Origin's and Adblock Plus' procedural filters
PROCEDURAL = re.compile(r":(-abp-[a-z-]+|has-text|xpath|upward|remove|style|matches-[a-z-]+|min-text-length|watch-attr|contains|nth-ancestor|others|"
                        r"if-not|if|not-has|-js-[a-z-]+)\(")
BAD_SELECTOR_CHARS = re.compile(r"[{};<]")
DOMAIN_NAME = re.compile(r"^[a-z0-9_-]+(\.[a-z0-9_-]+)*$")
ENTITY_DOMAIN = re.compile(r"^([a-z0-9_-]+(?:\.[a-z0-9_-]+)*)\.\*$")
# The public suffixes an entity domain (`name.*`) is written out under: the generic ones, the country codes of the places the lists' sites are used, and the common
# second-level ones. It is bounded on purpose: every name is written in every rule that names the entity. A site on a suffix outside this set is not covered, by an
# exception or by a block. (The lists' own wildcard-suffix entries are about 40: tests/filter_lists_dnr_test.py names the shipped ones.)
ENTITY_SUFFIXES = tuple(sorted(set(
    "com net org eu info io "
    "ae ar at au be bg br ca ch cl cn co cz de dk ee es fi fr gr hk hr hu id ie il in is it jp kr lt lu lv mt mx my nl no nz pe ph pl pt ro rs ru sa se sg si sk th tr tw ua uk us vn za "
    "co.uk org.uk co.nz co.za co.jp co.kr co.il co.id co.th co.in com.au com.br com.mx com.ar com.tr com.sg com.hk com.tw com.my com.ph com.vn com.pe com.co com.ua com.cn com.gr".split())))
MAX_ENTITY_NAMES = 8_000          # the most names one conversion may write for entity domains, in all lists


# ----------------------------------------------------------------------------------------------------------------------------------- network filters

def split_options(body):
    """(address pattern, option text) of a network filter without its `@@`: the options follow the last `$`, unless the filter is a regular expression."""
    if len(body) > 2 and body.startswith("/"):
        end = body.rfind("/")
        if end == len(body) - 1:
            return body, ""
        if end > 0 and body[end + 1:end + 2] == "$":
            return body[:end + 1], body[end + 2:]
    index = body.rfind("$")
    if index < 0:
        return body, ""
    return body[:index], body[index + 1:]


def domains(value, separator="|", stats=None):
    """(included, excluded, left_out) of a `domain=` value. An entity entry (`vinted.*`) is written out under ENTITY_SUFFIXES; regular-expression entries and names that
    cannot be written are counted in left_out, not kept. `stats` (a Counter) takes the number of entity entries and names written."""
    included, excluded, left_out = [], [], 0
    for item in value.split(separator):
        negated = item.startswith("~")
        item = item.lstrip("~").strip().lower()
        if not item:
            continue
        entity = ENTITY_DOMAIN.match(item)
        if entity:
            names = [entity.group(1) + "." + suffix for suffix in ENTITY_SUFFIXES]
            (excluded if negated else included).extend(names)
            if stats is not None:
                stats["entity-domain-entries-expanded"] += 1
                stats["entity-domain-names-written"] += len(names)
            continue
        if "*" in item or item.startswith("/"):
            left_out += 1
            continue
        if not item.isascii():
            try:
                item = item.encode("idna").decode()
            except UnicodeError:
                left_out += 1
                continue
        if not DOMAIN_NAME.match(item):
            left_out += 1
            continue
        (excluded if negated else included).append(item)
    return sorted(set(included)), sorted(set(excluded)), left_out


def url_condition(pattern, case_sensitive, stats):
    """The condition keys for an address pattern, or None (counted) when declarativeNetRequest cannot say it. A pattern with nothing in it returns {}."""
    if len(pattern) > 2 and pattern.startswith("/") and pattern.endswith("/"):
        regex = pattern[1:-1]
        if not regex.isascii():
            stats["drop:non-ascii-pattern"] += 1
            return None
        if UNSUPPORTED_REGEX.search(regex):
            stats["drop:regex-unsupported"] += 1
            return None
        if any(int(bound) > MAX_REPETITION for match in COUNTED_REPETITION.finditer(regex) for bound in match.groups() if bound):
            stats["drop:regex-too-large"] += 1
            return None
        return {"regexFilter": regex}
    if not pattern.isascii():
        stats["drop:non-ascii-pattern"] += 1
        return None
    text = pattern
    while text.startswith("*"):
        text = text[1:]
    if text.startswith("||*"):
        text = "||" + text[2:].lstrip("*")
    if text.endswith("*") and not text.endswith("|*"):
        text = text.rstrip("*")
    if text in ("", "|", "||"):
        return {}
    if text.startswith("||") and text[2:3] == "*":
        stats["drop:wildcard-after-host-anchor"] += 1
        return None
    return {"urlFilter": text}


def convert_network(line, stats):
    """One network filter -> a rule without an id (a dict), or None. Everything dropped is counted in `stats`."""
    exception = line.startswith("@@")
    pattern, option_text = split_options(line[2:] if exception else line)
    options = []
    for option in (o for o in option_text.split(",") if o.strip()):
        key, _, value = option.partition("=")
        options.append((key.strip().lower(), value))
    keys = {key.lstrip("~") for key, _ in options}
    dropped = sorted(keys & DROP_OPTIONS)
    if dropped:
        stats["drop:option-" + dropped[0]] += 1
        return None
    if keys & PAGE_COSMETIC_OPTIONS:
        stats["not-network:cosmetic-scope-exception"] += 1
        return None
    case_sensitive = "match-case" in keys
    condition = {}
    types, negated = [], []
    popup = False
    for key, value in options:
        base, negative = key.lstrip("~"), key.startswith("~")
        if base in TYPE_OPTIONS:
            (negated if negative else types).append(TYPE_OPTIONS[base])
        elif base == "popup":
            popup = popup or not negative
        elif base == "all":
            types.extend(RESOURCE_TYPES)
        elif base in ("third-party", "3p"):
            condition["domainType"] = "firstParty" if negative else "thirdParty"
        elif base in ("first-party", "1p"):
            condition["domainType"] = "thirdParty" if negative else "firstParty"
        elif base in ("domain", "from", "to", "denyallow"):
            included, excluded, left_out = domains(value, stats=stats)
            if left_out:
                stats["note:domain-entry-left-out"] += 1
                if exception:
                    stats["warn:allow-filter-lost-a-domain-entry"] += 1
            if base in ("domain", "from"):
                if not included and not excluded:
                    stats["drop:no-usable-domain"] += 1
                    return None
                if included:
                    condition["initiatorDomains"] = included
                if excluded:
                    condition["excludedInitiatorDomains"] = excluded
            elif base == "to":
                if not included and not excluded:
                    stats["drop:no-usable-domain"] += 1
                    return None
                if included:
                    condition["requestDomains"] = included
                if excluded:
                    condition["excludedRequestDomains"] = excluded
            elif included:
                condition["excludedRequestDomains"] = included
        elif base in IGNORED_OPTIONS:
            pass
        else:
            stats["drop:unknown-option-" + base] += 1
            return None
    if popup and not types:
        stats["drop:popup-only"] += 1
        return None
    important = "important" in keys
    document_exception = exception and "main_frame" in types
    if document_exception:
        action, priority = {"type": "allowAllRequests"}, PRIORITY["allowAllRequests"]
        chosen = ["main_frame", "sub_frame"]
        negated = []
    else:
        action = {"type": "allow" if exception else "block"}
        priority = PRIORITY["allow" if exception else ("important" if important else "block")]
        chosen = sorted(set(types) - set(negated)) if types else None
        if types and not chosen:
            stats["drop:no-types-left"] += 1
            return None
    if chosen:
        condition["resourceTypes"] = chosen
    elif negated:
        condition["excludedResourceTypes"] = sorted(set(negated) | {"main_frame"})
    where = url_condition(pattern, case_sensitive, stats)
    if where is None:
        return None
    condition.update(where)
    if case_sensitive and where:
        condition["isUrlFilterCaseSensitive"] = True
    if not where and action["type"] != "allow":
        # no address at all: only a rule bounded by sites may stand, or it would stop every request of its types
        if not (condition.get("initiatorDomains") or condition.get("requestDomains")):
            stats["drop:too-broad"] += 1
            return None
    if not where and action["type"] == "allow" and not (condition.get("initiatorDomains") or condition.get("requestDomains") or condition.get("resourceTypes")):
        stats["drop:too-broad"] += 1
        return None
    stats["kept:" + action["type"]] += 1
    return {"action": action, "condition": condition, "priority": priority}


def rule_key(rule, without=()):
    condition = {key: value for key, value in rule["condition"].items() if key not in without}
    return json.dumps([rule["priority"], rule["action"], condition], sort_keys=True, separators=(",", ":"))


def merge(rules, stats):
    """Exact duplicates dropped; `||host^` rules that differ only in the host share `requestDomains`; rules that differ only in `initiatorDomains` share a union."""
    seen, unique = set(), []
    for rule in rules:
        key = rule_key(rule)
        if key not in seen:
            seen.add(key)
            unique.append(rule)
    stats["merged:duplicates-dropped"] = len(rules) - len(unique)
    groups, rest = collections.OrderedDict(), []
    for rule in unique:
        condition = rule["condition"]
        match = HOST_FILTER.match(condition.get("urlFilter", "").lower()) if condition.get("urlFilter", "") == condition.get("urlFilter", "").lower() else None
        if match and "requestDomains" not in condition and "excludedRequestDomains" not in condition and not condition.get("isUrlFilterCaseSensitive"):
            key = rule_key(rule, ("urlFilter",))
            if key not in groups:
                rest_condition = {k: v for k, v in condition.items() if k != "urlFilter"}
                groups[key] = {"action": rule["action"], "condition": {**rest_condition, "requestDomains": []}, "priority": rule["priority"]}
            groups[key]["condition"]["requestDomains"].append(match.group(1))
        else:
            rest.append(rule)
    stats["merged:host-filters"] = sum(len(g["condition"]["requestDomains"]) for g in groups.values())
    stats["merged:host-rules"] = len(groups)
    joined, out = collections.OrderedDict(), []
    for rule in list(groups.values()) + rest:
        if "initiatorDomains" in rule["condition"]:
            key = rule_key(rule, ("initiatorDomains",))
            if key in joined:
                union = set(joined[key]["condition"]["initiatorDomains"]) | set(rule["condition"]["initiatorDomains"])
                joined[key]["condition"]["initiatorDomains"] = sorted(union)
                stats["merged:initiator-rules-joined"] += 1
                continue
            joined[key] = rule
        out.append(rule)
    for rule in out:
        if "requestDomains" in rule["condition"]:
            rule["condition"]["requestDomains"] = sorted(set(rule["condition"]["requestDomains"]))
    return out


# --------------------------------------------------------------------------------------------------------------------------------- element hiding

def safe_selector(selector):
    selector = selector.strip()
    return bool(selector) and not PROCEDURAL.search(selector) and not BAD_SELECTOR_CHARS.search(selector) and selector.count("(") == selector.count(")") \
        and selector.count("[") == selector.count("]")



IDENT = r"-?(?:[_a-zA-Z]|[^\x00-\x7f])(?:[_a-zA-Z0-9-]|[^\x00-\x7f])*"
TOKEN = re.compile(r"([#.])(" + IDENT + r")")
TOKENLESS_PSEUDOS = ("not", "is", "where", "has", "matches", "any")


def split_top_level(selector, separator):
    """The parts of a selector text at a separator that is outside brackets, parentheses and quotes."""
    parts, depth, quote, start = [], 0, "", 0
    for index, char in enumerate(selector):
        if quote:
            if char == quote and selector[index - 1] != "\\":
                quote = ""
        elif char in "\"'":
            quote = char
        elif char in "([":
            depth += 1
        elif char in ")]":
            depth -= 1
        elif char == separator and depth == 0:
            parts.append(selector[start:index])
            start = index + 1
    parts.append(selector[start:])
    return [part.strip() for part in parts if part.strip()]


def rightmost_compound(selector):
    """The part of a selector after its last combinator (space, >, + or ~) that is outside brackets, parentheses and quotes."""
    depth, quote, cut = 0, "", 0
    for index, char in enumerate(selector):
        if quote:
            if char == quote and selector[index - 1] != "\\":
                quote = ""
        elif char in "\"'":
            quote = char
        elif char in "([":
            depth += 1
        elif char in ")]":
            depth -= 1
        elif depth == 0 and char in " >+~":
            cut = index + 1
    return selector[cut:].strip()


def without_pseudo_arguments(compound):
    """The compound without the arguments of :not(), :is(), :where() and :has() (what is inside them does not have to be on the element itself)."""
    out, index = "", 0
    while index < len(compound):
        match = re.compile(r":(" + "|".join(TOKENLESS_PSEUDOS) + r")\(").match(compound, index)
        if not match:
            out += compound[index]
            index += 1
            continue
        depth, index = 1, match.end()
        while index < len(compound) and depth:
            depth += {"(": 1, ")": -1}.get(compound[index], 0)
            index += 1
    return out


def token_of(selector):
    """"#id" or ".class" that an element must have for the selector to match it, or None (the selector then has to be tried on every page)."""
    compound = without_pseudo_arguments(rightmost_compound(selector))
    match = TOKEN.search(compound)
    if not match or compound[match.end():match.end() + 1] == "\\" or compound[:match.start()].endswith("\\"):
        return None
    return match.group(1) + match.group(2)


class Hiding:
    """The element-hiding filters of one list as data the content script looks up by host."""

    def __init__(self):
        self.generic, self.sites, self.exceptions = [], collections.defaultdict(list), collections.defaultdict(list)
        self.no_generic, self.no_hiding = set(), set()
        self.stats = collections.Counter()

    def add(self, domain_text, separator, selector):
        stats = self.stats
        if separator in ("##+js", "#@#+js", "#%#", "#@%#"):
            stats["drop:scriptlet"] += 1
            return
        if separator in ("#$#", "#@$#", "#$?#"):
            stats["drop:css-injection"] += 1
            return
        if separator in ("##^", "#@#^"):
            stats["drop:html-filter"] += 1
            return
        if separator in ("#?#", "#@?#") or not safe_selector(selector):
            stats["drop:procedural-or-unsafe-selector"] += 1
            return
        parts = split_top_level(selector, ",")
        if len(parts) > 1:
            for part in parts:
                self.add(domain_text, separator, part)
            return
        included, excluded, left_out = domains(domain_text, ",", stats) if domain_text else ([], [], 0)
        if left_out:
            stats["note:domain-entry-left-out"] += 1
            if separator == "#@#":
                stats["warn:allow-filter-lost-a-domain-entry"] += 1
        if domain_text and not included and not excluded:
            stats["drop:no-usable-domain"] += 1
            if separator == "#@#":
                stats["warn:allow-filter-dropped"] += 1
            return
        selector = selector.strip()
        if separator == "#@#":
            stats["hide-exception"] += 1
            for domain in included:
                self.exceptions[domain].append(selector)
            return
        if included:
            stats["hide-specific"] += 1
            for domain in included:
                self.sites[domain].append(selector)
        else:
            stats["hide-generic"] += 1
            self.generic.append(selector)
        for domain in excluded:
            self.exceptions[domain].append(selector)

    def page_exception(self, pattern, kinds, stats):
        """`@@||example.com^$generichide` and `$elemhide`: pages where the generic hiding, or all hiding, is off. Only a bare host can be said, and only generichide and elemhide
        have a place in the hiding data (`$specifichide` has none: the data names the hiding that stays off, not the specific hiding that stays on). Returns None when it was
        applied, else the reason it was not (the caller counts it among the exceptions that are lost)."""
        match = HOST_FILTER.match(pattern.lower())
        if not match:
            stats["drop:page-exception-with-path"] += 1
            return "page-exception-with-path"
        domain = match.group(1)
        applied = False
        if kinds & {"elemhide", "ehide"}:
            self.no_hiding.add(domain)
            applied = True
        if kinds & {"generichide", "ghide"}:
            self.no_generic.add(domain)
            applied = True
        if kinds & {"specifichide", "shide"}:
            stats["drop:specifichide"] += 1
        if applied:
            stats["hide-page-exception"] += 1
            return None
        return "page-exception-specifichide-has-no-dnr-equivalent"

    def data(self):
        def unique(items):
            return sorted(set(items))
        by_token, always = collections.defaultdict(list), []
        for selector in unique(self.generic):
            token = token_of(selector)
            if token is None:
                always.append(selector)
            else:
                by_token[token].append(selector)
        return {
            "format": "crescent-hiding-1",
            "genericAlways": always,
            "genericByToken": {token: sels for token, sels in sorted(by_token.items())},
            "sites": {domain: unique(sels) for domain, sels in sorted(self.sites.items())},
            "exceptions": {domain: unique(sels) for domain, sels in sorted(self.exceptions.items())},
            "noGeneric": sorted(self.no_generic),
            "noHiding": sorted(self.no_hiding),
        }


# -------------------------------------------------------------------------------------------------------------------------------------------- lists

class Converted:
    def __init__(self, name):
        self.name = name
        self.rules = []
        self.hiding = Hiding()
        self.stats = collections.Counter()


def filter_identity(line, without=None):
    exception = line.startswith("@@")
    pattern, option_text = split_options(line[2:] if exception else line)
    options = sorted(o.strip().lower() for o in option_text.split(",") if o.strip() and o.split("=")[0].strip().lower() != without)
    return (exception, pattern, tuple(options))


def convert_list(name, lines, refused=frozenset()):
    """Convert the lines of one list. Returns a `Converted` whose rules are not merged yet. `refused` are regular expressions Chromium's engine has been seen to
    refuse for size (isRegexSupported says "memoryLimitExceeded"); a filter with one of them is dropped and counted."""
    result = Converted(name)
    stats = result.stats
    badfiltered = set()
    for raw in lines:
        line = raw.strip()
        if "badfilter" in line and "$" in line and not COSMETIC.match(line):
            badfiltered.add(filter_identity(line, without="badfilter"))
    for raw in lines:
        line = raw.strip()
        if not line or line.startswith("!") or line.startswith("["):
            stats["comment"] += 1
            continue
        cosmetic = COSMETIC.match(line)
        if cosmetic and not (line.startswith("/") and "#" not in line.split("$")[0]):
            result.hiding.add(*cosmetic.groups())
            continue
        stats["network-filters"] += 1
        if "badfilter" in line.lower().split("$")[-1]:
            stats["drop:badfilter"] += 1
            continue
        if filter_identity(line) in badfiltered:
            stats["drop:badfiltered"] += 1
            continue
        pattern_and_options = split_options(line[2:] if line.startswith("@@") else line)
        option_keys = {o.split("=")[0].strip().lower().lstrip("~") for o in pattern_and_options[1].split(",") if o.strip()}
        # A page-scope exception (`$generichide`, `$elemhide`) is not a network rule: it becomes hiding data only when it names one bare host. The others have no equivalent in
        # this format (a path; a `domain=` option) and are counted, with the reason, among the exceptions that are lost.
        page_scope = line.startswith("@@") and bool(option_keys & PAGE_COSMETIC_OPTIONS)
        page_scope_other = option_keys - PAGE_COSMETIC_OPTIONS - {"document", "doc"}
        page_scope_reason = "page-exception-with-domain-option-has-no-dnr-equivalent" if page_scope_other else None
        if page_scope and not page_scope_other:
            page_scope_reason = result.hiding.page_exception(pattern_and_options[0], option_keys, stats)
        local = collections.Counter() if line.startswith("@@") else stats
        rule = convert_network(line, local)
        if rule and rule["condition"].get("regexFilter") in refused:
            local["kept:" + rule["action"]["type"]] -= 1
            local["drop:regex-refused-by-chromium"] += 1
            rule = None
        if local is not stats:
            stats.update(local)
        if rule:
            result.rules.append(rule)
        elif line.startswith("@@") and not page_scope:
            # an exception that is lost stops protecting a page: it is always counted, with the reason
            stats["warn:allow-filter-dropped"] += 1
            for key in local:
                if key.startswith("drop:"):
                    stats["warn:allow-filter-dropped-for-" + key[len("drop:"):]] += 1
        elif page_scope and page_scope_reason:
            stats["warn:allow-filter-dropped"] += 1
            stats["warn:allow-filter-dropped-for-" + page_scope_reason] += 1
    return result


def numbered(name, rules):
    """Sorted by content, then numbered from the list's own range: the same input always gives the same bytes."""
    ordered = sorted(rules, key=lambda rule: rule_key(rule))
    return [{"id": ID_BASE[name] + index, **rule} for index, rule in enumerate(ordered)]


def dump(value):
    """The bytes written to disk: no spaces, sorted keys, ASCII only."""
    return (json.dumps(value, separators=(",", ":"), sort_keys=True, ensure_ascii=True) + "\n").encode()


class CeilingError(Exception):
    pass


def check_ceiling(counts, regex_count, limit=MAX_DYNAMIC_RULES, reserve=SITE_RESERVE, regex_limit=MAX_REGEX_RULES, site_regex_reserve=SITE_REGEX_RESERVE, entity_names=0):
    """Raise unless the rules of every list together, plus the room for the per-site rules, fit the limit, the regular expressions of the lists plus those of the
    per-site rules fit theirs, and the entity expansion is within its bound. `counts` is {list: rules}."""
    total = sum(counts.values())
    if total + reserve > limit:
        raise CeilingError(f"{total} rules ({', '.join(f'{k} {v}' for k, v in sorted(counts.items()))}) and {reserve} kept for per-site rules are over the ceiling of {limit}")
    if regex_count + site_regex_reserve > regex_limit:
        raise CeilingError(f"{regex_count} regular-expression rules and {site_regex_reserve} kept for per-site rules (each one is a regular expression) are over the limit of {regex_limit}")
    for name, count in counts.items():
        if count > 99_999:
            raise CeilingError(f"{name} has {count} rules: more than its range of ids holds")
    if entity_names > MAX_ENTITY_NAMES:
        raise CeilingError(f"{entity_names} names written for entity domains are over the bound of {MAX_ENTITY_NAMES}")
    return total


def latest_source_time(manifest_path):
    """The newest source version recorded by the phone's list manifest, as a time. (A fixed input, so the output has no clock in it.)"""
    try:
        data = json.loads(manifest_path.read_text())
    except (OSError, ValueError):
        return datetime.datetime(2026, 11, 28, tzinfo=datetime.timezone.utc)
    newest = max((entry.get("sourceVersion", "") for entry in data.get("lists", [])), default="")
    if re.fullmatch(r"\d{12}", newest):
        return datetime.datetime.strptime(newest, "%Y%m%d%H%M").replace(tzinfo=datetime.timezone.utc)
    return datetime.datetime(2026, 11, 28, tzinfo=datetime.timezone.utc)


def zulu(moment):
    return moment.strftime("%Y-%m-%dT%H:%M:%SZ")


def read_refused(path):
    """The regular expressions listed in the file (one a line; `#` lines are comments)."""
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError:
        return frozenset()
    return frozenset(line for line in lines if line and not line.startswith("#"))


def build(source_dir, phone_resources, limit=MAX_DYNAMIC_RULES, reserve=SITE_RESERVE, refused=frozenset()):
    """Convert every list. Returns {filename: bytes} for the extension's data folder, and the report (a dict)."""
    sources = json.loads((source_dir / "sources.json").read_text())
    own_lines = [line for line in (source_dir / "crescent-exceptions.txt").read_text(encoding="utf-8").splitlines() if line.strip().startswith("@@")]
    own = convert_list("own", own_lines, refused)
    files, report, counts, regex_count, entity_names = {}, {"converterVersion": CONVERTER_VERSION, "format": FORMAT, "lists": {}}, {}, 0, 0
    manifest_lists = []
    for entry in sources["lists"]:
        name = entry["name"]
        lines = (source_dir / "sources" / f"{name}.txt").read_text(encoding="utf-8").splitlines()
        source_bytes = (source_dir / "sources" / f"{name}.txt").read_bytes()
        converted = convert_list(name, lines, refused)
        before = len(converted.rules) + len(own.rules)
        stats = converted.stats
        merged = merge(converted.rules + [dict(rule) for rule in own.rules], stats)
        rules = numbered(name, merged)
        counts[name] = len(rules)
        regex_count += sum("regexFilter" in rule["condition"] for rule in rules)
        data = dump(rules)
        files[f"rules-{name}.json"] = data
        manifest_lists.append({
            "file": f"rules-{name}.json", "name": name, "ruleCount": len(rules), "sha256": hashlib.sha256(data).hexdigest(), "size": len(data),
            "sources": [{"licence": sources["licence"], "name": entry["title"], "url": entry.get("url") or f"https://github.com/{entry['repository']}/blob/{entry['commit']}/{entry['template']}"}],
        })
        item = {"title": entry["title"], "sourceSha256": hashlib.sha256(source_bytes).hexdigest(), "sourceLines": len(lines),
                "filtersBeforeMerge": before, "rules": len(rules), "regexRules": sum("regexFilter" in rule["condition"] for rule in rules),
                "stats": dict(sorted(stats.items()))}
        if name == "cookie-banners":
            hiding = converted.hiding.data()
            hiding_bytes = dump(hiding)
            files["hiding-cookie-banners.json"] = hiding_bytes
            manifest_lists.append({"file": "hiding-cookie-banners.json", "name": "cookie-banners-hiding",
                                   "ruleCount": len(hiding["genericAlways"]) + sum(len(v) for v in hiding["genericByToken"].values()) + sum(len(v) for v in hiding["sites"].values()),
                                   "sha256": hashlib.sha256(hiding_bytes).hexdigest(), "size": len(hiding_bytes),
                                   "sources": manifest_lists[-1]["sources"]})
            item["hiding"] = {"genericByToken": sum(len(v) for v in hiding["genericByToken"].values()), "genericTokens": len(hiding["genericByToken"]),
                              "genericAlways": len(hiding["genericAlways"]), "siteDomains": len(hiding["sites"]),
                              "siteSelectors": sum(len(v) for v in hiding["sites"].values()), "exceptionDomains": len(hiding["exceptions"]),
                              "noGenericPages": len(hiding["noGeneric"]), "noHidingPages": len(hiding["noHiding"]),
                              "stats": dict(sorted(converted.hiding.stats.items()))}
        else:
            hiding_stats = dict(sorted(converted.hiding.stats.items()))
            item["elementHidingNotShipped"] = {"generic": len(converted.hiding.generic), "site": sum(len(v) for v in converted.hiding.sites.values()), "stats": hiding_stats}
        # what is shipped: every list's network rules, and the cookie list's element hiding (the other lists' hiding is counted in the report, not written)
        entity_names += stats["entity-domain-names-written"] + (converted.hiding.stats["entity-domain-names-written"] if name == "cookie-banners" else 0)
        report["lists"][name] = item
    total = check_ceiling(counts, regex_count, limit, reserve, entity_names=entity_names)
    report["entityDomains"] = {"suffixes": list(ENTITY_SUFFIXES), "namesWritten": entity_names}
    report["totalRules"] = total
    report["regexRules"] = regex_count
    report["ceiling"] = {"limit": limit, "keptForSites": reserve, "free": limit - reserve - total,
                         "regexLimit": MAX_REGEX_RULES, "regexKeptForSites": SITE_REGEX_RESERVE, "regexFree": MAX_REGEX_RULES - SITE_REGEX_RESERVE - regex_count}
    issued = latest_source_time(phone_resources / "manifest.json")
    manifest = {"expiresAt": zulu(issued + datetime.timedelta(days=30)), "format": FORMAT, "issuedAt": zulu(issued), "lists": manifest_lists,
                "minAppVersion": MIN_APP_VERSION, "schemaVersion": 1, "sequence": SEQUENCE, "type": "crescent-filter-lists"}
    files["lists-manifest.json"] = dump(manifest)
    files["conversion-report.json"] = (json.dumps(report, indent=1, sort_keys=True) + "\n").encode()
    return files, report


def main(argv=None):
    root = pathlib.Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--sources", type=pathlib.Path, default=root / "ios/Tools/blocklists", help="the folder with sources.json, sources/ and crescent-exceptions.txt")
    parser.add_argument("--phone-resources", type=pathlib.Path, default=root / "ios/CrescentMobile/Resources/ContentBlocking")
    parser.add_argument("--out", type=pathlib.Path, default=root / "chromium/crescent/content_blocking/extension", help="the extension's folder")
    parser.add_argument("--check", action="store_true", help="write nothing; fail if the files in --out are not what the sources convert to")
    parser.add_argument("--limit", type=int, default=MAX_DYNAMIC_RULES, help="the rule ceiling (for testing the check)")
    parser.add_argument("--refused", type=pathlib.Path, default=root / "chromium/crescent/content_blocking/regex-refused.txt",
                        help="regular expressions Chromium refuses for size, one a line (found with the live check, tools/chromium-content-blocking-smoke.mjs)")
    args = parser.parse_args(argv)
    try:
        files, report = build(args.sources, args.phone_resources, args.limit, refused=read_refused(args.refused))
    except CeilingError as error:
        print(f"filter_lists_dnr: {error}", file=sys.stderr)
        return 1
    # the licence files belong to the converted lists and are copied from the phone's, which keeps them as the single source
    for name in ("LICENSE.txt", "NOTICE.txt"):
        text = (args.phone_resources / name).read_bytes()
        if name == "NOTICE.txt":
            text = notice_for_desktop(text.decode()).encode()
        files[name] = text
    if args.check:
        wrong = [name for name, data in sorted(files.items()) if not (args.out / name).is_file() or (args.out / name).read_bytes() != data]
        if wrong:
            print("filter_lists_dnr: these files are not what the sources convert to: " + ", ".join(wrong), file=sys.stderr)
            return 1
        print(f"filter_lists_dnr: {len(files)} files match; {report['totalRules']} rules")
        return 0
    args.out.mkdir(parents=True, exist_ok=True)
    for name, data in sorted(files.items()):
        (args.out / name).write_bytes(data)
    print(f"filter_lists_dnr: wrote {len(files)} files to {args.out}; {report['totalRules']} rules (ceiling {args.limit}, {report['ceiling']['free']} free after {SITE_RESERVE} for sites)")
    for name, item in report["lists"].items():
        print(f"  {name}: {item['filtersBeforeMerge']} filters -> {item['rules']} rules")
    return 0


def notice_for_desktop(text):
    """The phone's notice names its own file types and format; the computer's names its own."""
    text = text.replace("(ads.json, trackers.json, cookie-banners.json)", "(rules-ads.json, rules-trackers.json, rules-cookie-banners.json, hiding-cookie-banners.json)")
    text = text.replace("converted from Adblock Plus syntax to WebKit content-rule-list JSON", "converted from Adblock Plus syntax to declarativeNetRequest rules (format chromium-dnr-1) and element-hiding data")
    text = text.replace("Source versions and SHA-256 hashes: manifest.json.", "Source versions and SHA-256 hashes: ios/Tools/blocklists/sources.json and conversion-report.json.")
    text = "\n".join(line for line in text.split("\n") if not line.startswith("The files in this folder named *-seed.json"))
    return text.rstrip("\n") + "\n"


if __name__ == "__main__":
    sys.exit(main())
