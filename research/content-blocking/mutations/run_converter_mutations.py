#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Break each rule of tools/filter_lists_dnr.py once and check that tests/filter_lists_dnr_test.py fails.

  python3 -I research/content-blocking/mutations/run_converter_mutations.py [out.json]

Each mutation is a text replacement made in a temporary copy of the converter; the tests run against that copy (the data and the lists are linked, not copied).
The repository is never changed. A mutation that no test notices is reported as NOT CAUGHT and the exit code is 1.
"""
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[3]
CONVERTER = ROOT / "tools/filter_lists_dnr.py"
TEST = ROOT / "tests/filter_lists_dnr_test.py"

MUTATIONS = [
    ("ceiling not checked (the total may exceed 30,000)", "    if total + reserve > limit:", "    if False:"),
    ("ceiling forgets the room kept for per-site rules", "    if total + reserve > limit:", "    if total > limit:"),
    ("regular-expression limit not checked", "    if regex_count + site_regex_reserve > regex_limit:", "    if False:"),
    ("regular-expression limit forgets the per-site rules, which are regular expressions too", "    if regex_count + site_regex_reserve > regex_limit:", "    if regex_count > regex_limit:"),
    ("entity domains (vinted.*) are left out again, as the first build did", "        entity = ENTITY_DOMAIN.match(item)\n        if entity:", "        entity = None\n        if entity:"),
    ("an entity domain is written out under one suffix only", 'names = [entity.group(1) + "." + suffix for suffix in ENTITY_SUFFIXES]', 'names = [entity.group(1) + "." + suffix for suffix in ENTITY_SUFFIXES[:1]]'),
    ("a negated entity domain (~sony.*) is included instead of excluded", "(excluded if negated else included).extend(names)", "included.extend(names)"),
    ("the entity expansion has no bound", "    if entity_names > MAX_ENTITY_NAMES:", "    if False:"),
    ("an exception that cannot be written is not counted", '            stats["warn:allow-filter-dropped"] += 1\n            for key in local:', '            for key in local:'),
    ("an exception that loses a domain entry is not counted (network filters)", '                if exception:\n                    stats["warn:allow-filter-lost-a-domain-entry"] += 1', '                pass'),
    ("an element-hiding exception that loses a domain entry is not counted", '            if separator == "#@#":\n                stats["warn:allow-filter-lost-a-domain-entry"] += 1', '            pass'),
    ("a page-scope exception that cannot be applied (a path, a domain= option) is not counted", "        elif page_scope and page_scope_reason:\n", "        elif False:\n"),
    ("a page-scope exception is taken for applied whatever it names", "            page_scope_reason = result.hiding.page_exception(pattern_and_options[0], option_keys, stats)", "            result.hiding.page_exception(pattern_and_options[0], option_keys, stats)\n            page_scope_reason = None"),
    ("a bare-host $specifichide exception is taken for applied (no rule, no data, no count)", '        return "page-exception-specifichide-has-no-dnr-equivalent"\n', '        return None\n'),
    ("an element-hiding exception with no domain left is not counted", '            stats["drop:no-usable-domain"] += 1\n            if separator == "#@#":\n                stats["warn:allow-filter-dropped"] += 1\n            return', '            stats["drop:no-usable-domain"] += 1\n            return'),
    ("a list may outgrow its range of ids", "        if count > 99_999:", "        if False:"),
    ("output order depends on memory addresses", "ordered = sorted(rules, key=lambda rule: rule_key(rule))", "ordered = sorted(rules, key=lambda rule: id(rule))"),
    ("exceptions no longer beat blocks", 'PRIORITY = {"block": 1, "allow": 2, "important": 3, "allowAllRequests": 4}', 'PRIORITY = {"block": 1, "allow": 1, "important": 3, "allowAllRequests": 4}'),
    ("important no longer beats exceptions", 'PRIORITY = {"block": 1, "allow": 2, "important": 3, "allowAllRequests": 4}', 'PRIORITY = {"block": 1, "allow": 2, "important": 2, "allowAllRequests": 4}'),
    ("a document exception no longer lifts everything", 'PRIORITY = {"block": 1, "allow": 2, "important": 3, "allowAllRequests": 4}', 'PRIORITY = {"block": 1, "allow": 2, "important": 3, "allowAllRequests": 2}'),
    ("popup-only filters are kept", '    if popup and not types:\n        stats["drop:popup-only"] += 1\n        return None\n', ""),
    ("$redirect filters are kept as plain blocks", '"removeparam", "redirect", "redirect-rule",', '"removeparam", "redirect-rule",'),
    ("$csp filters are kept as plain blocks", '"redirect-rule", "csp", "rewrite"', '"redirect-rule", "rewrite"'),
    ("a negated type may match the page itself", 'condition["excludedResourceTypes"] = sorted(set(negated) | {"main_frame"})', 'condition["excludedResourceTypes"] = sorted(set(negated))'),
    ("~third-party means third party", 'condition["domainType"] = "firstParty" if negative else "thirdParty"', 'condition["domainType"] = "thirdParty" if negative else "firstParty"'),
    ("merging ignores every other condition of a host filter", 'key = rule_key(rule, ("urlFilter",))\n            if key not in groups:', 'key = rule_key(rule, ("urlFilter", "resourceTypes", "domainType", "initiatorDomains"))\n            if key not in groups:'),
    ("merging joins initiator domains of different rules", 'key = rule_key(rule, ("initiatorDomains",))\n            if key in joined:', 'key = rule_key(rule, ("initiatorDomains", "resourceTypes"))\n            if key in joined:'),
    ("a case-sensitive host filter is merged", 'and not condition.get("isUrlFilterCaseSensitive"):\n            key = rule_key(rule, ("urlFilter",))', ':\n            key = rule_key(rule, ("urlFilter",))'),
    ("a filter with no address and no site is kept", '        if not (condition.get("initiatorDomains") or condition.get("requestDomains")):\n            stats["drop:too-broad"] += 1\n            return None\n    if not where and action["type"] == "allow"', '        pass\n    if not where and action["type"] == "allow"'),
    ("regular expressions with look-around are kept", 'if UNSUPPORTED_REGEX.search(regex):', 'if False:'),
    ("a regular expression Chromium leaves out is kept", '        if any(int(bound) > MAX_REPETITION for match in COUNTED_REPETITION.finditer(regex) for bound in match.groups() if bound):', '        if False:'),
    ("the repetition limit is one too high", 'MAX_REPETITION = 19', 'MAX_REPETITION = 20'),
    ("a regular expression Chromium refuses is kept", '        if rule and rule["condition"].get("regexFilter") in refused:', '        if False:'),
    ("non-ASCII patterns are kept", '    if not pattern.isascii():\n        stats["drop:non-ascii-pattern"] += 1\n        return None\n    text = pattern', '    text = pattern'),
    ("a filter switched off by $badfilter stays on", '        if filter_identity(line) in badfiltered:', '        if False:'),
    ("every list starts its rule ids at 1", 'ID_BASE = {"ads": 1, "trackers": 100_001, "cookie-banners": 200_001}', 'ID_BASE = {"ads": 1, "trackers": 1, "cookie-banners": 1}'),
    ("procedural selectors are kept in the hiding data", 'return bool(selector) and not PROCEDURAL.search(selector) and', 'return bool(selector) and'),
    ("selector exceptions (#@#) are forgotten", '            stats["hide-exception"] += 1\n            for domain in included:\n                self.exceptions[domain].append(selector)\n            return', '            return'),
    ("a selector excluded for a site (~site##) is hidden there", '        for domain in excluded:\n            self.exceptions[domain].append(selector)', '        pass'),
    ("generic selectors are never indexed by id or class", '    return match.group(1) + match.group(2)', '    return None'),
    ("a selector list is not split at its commas", '        if len(parts) > 1:\n            for part in parts:', '        if False:\n            for part in parts:'),
    ("the id or class inside :not() is taken for the element's own", 'TOKENLESS_PSEUDOS = ("not", "is", "where", "has", "matches", "any")', 'TOKENLESS_PSEUDOS = ("zzz",)'),
    ("the notice still says WebKit", 'text = text.replace("converted from Adblock Plus syntax to WebKit content-rule-list JSON"', 'text = text.replace("zzz"'),
    ("the licence of the lists is not copied", '    for name in ("LICENSE.txt", "NOTICE.txt"):\n        text = (args.phone_resources / name).read_bytes()', '    for name in ("NOTICE.txt",):\n        text = (args.phone_resources / name).read_bytes()'),
    ("the converter writes files even above the ceiling", '    except CeilingError as error:\n        print(f"filter_lists_dnr: {error}", file=sys.stderr)\n        return 1', '    except CeilingError as error:\n        print(f"filter_lists_dnr: {error}", file=sys.stderr)\n        args.out.mkdir(parents=True, exist_ok=True)\n        (args.out / "partial.json").write_text("{}")\n        return 1'),
]


def run(source):
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        (tmp / "tools").mkdir()
        (tmp / "tests").mkdir()
        (tmp / "tools/filter_lists_dnr.py").write_text(source)
        shutil.copy(TEST, tmp / "tests/filter_lists_dnr_test.py")
        (tmp / "ios").symlink_to(ROOT / "ios")
        (tmp / "chromium").symlink_to(ROOT / "chromium")
        result = subprocess.run([sys.executable, "-B", str(tmp / "tests/filter_lists_dnr_test.py")], capture_output=True, text=True, cwd=tmp)
        failing = [line.split(" ")[1] for line in result.stderr.splitlines() if line.startswith(("FAIL:", "ERROR:"))]
        return result.returncode, failing, result.stderr.splitlines()[-1] if result.stderr else ""


def main(argv):
    original = CONVERTER.read_text()
    code, failing, last = run(original)
    if code != 0:
        print("the tests fail on the unchanged converter:", failing, last)
        return 2
    results, uncaught = [], 0
    for name, old, new in MUTATIONS:
        if original.count(old) != 1:
            print(f"BAD MUTATION (text found {original.count(old)} times): {name}")
            return 2
        code, failing, last = run(original.replace(old, new))
        caught = code != 0
        uncaught += not caught
        results.append({"mutation": name, "caught": caught, "failingTests": failing[:6], "failingCount": len(failing)})
        print(("caught    " if caught else "NOT CAUGHT ") + name + (f"  ({len(failing)} failing: {', '.join(failing[:2])})" if caught else ""))
    summary = {"converterSha256": __import__("hashlib").sha256(original.encode()).hexdigest(), "mutations": len(MUTATIONS), "caught": len(MUTATIONS) - uncaught, "results": results}
    if len(argv) > 1:
        pathlib.Path(argv[1]).write_text(json.dumps(summary, indent=1) + "\n")
    print(f"{summary['caught']} of {summary['mutations']} caught")
    return 1 if uncaught else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
