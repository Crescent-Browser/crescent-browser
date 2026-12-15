#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Break each rule of the cookie-banner content script once and check that tests/content_blocking_script.test.mjs fails.

  python3 -I research/content-blocking/mutations/run_script_mutations.py [out.json]

Each mutation is a text replacement made in a temporary copy of the script, which the tests read through CRESCENT_CONTENT_SCRIPT. The repository is never changed.
"""
import json, os, pathlib, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parents[3]
SCRIPT = ROOT / "chromium/crescent/content_blocking/extension/content_script.js"
TEST = ROOT / "tests/content_blocking_script.test.mjs"

MUTATIONS = [
    ("unlocks without checking that our marker is on the hidden element", " && style.getPropertyValue(MARKER).trim() === '1'", ""),
    ("unlocks for an element that does not read display none", "if (style.display === 'none' && ", "if ("),
    ("treats every page as locked", "const locked = style.overflow === 'hidden' || style.overflowY === 'hidden' || style.position === 'fixed';", "const locked = true;"),
    ("unlocks without a banner of ours", "if (newBanner(candidates)) undoScrollLock();", "undoScrollLock();"),
    ("sets overflow to visible, not auto", "element.style.setProperty('overflow', 'auto', 'important');", "element.style.setProperty('overflow', 'visible', 'important');"),
    ("sets position to relative, not static", "element.style.setProperty('position', 'static', 'important');", "element.style.setProperty('position', 'relative', 'important');"),
    ("does not restore the scroll position", "        if (top < 0) window.scrollTo(0, -top);\n", ""),
    ("scrolls even for a top that is not negative", "if (top < 0) window.scrollTo(0, -top);", "window.scrollTo(0, -top);"),
    ("the inline overrides are not !important", "element.style.setProperty('overflow', 'auto', 'important');", "element.style.setProperty('overflow', 'auto', '');"),
    ("runs in every frame", "if (window.top !== window || (location.protocol", "if ((location.protocol"),
    ("runs on pages that are not http or https", "(location.protocol !== 'http:' && location.protocol !== 'https:')", "false"),
    ("keeps sending the page's ids and classes while blocking is off for the page (both guards removed)",
     [("  function documentDone() {\n    if (!on) return;", "  function documentDone() {"), ("    timer = 0;\n    if (!on) return;", "    timer = 0;")]),
    ("sends the page's whole address", "ask({t: 'page'})", "ask({t: 'page', url: location.href})"),
    ("clicks something", "    for (const element of [document.documentElement, document.body]) {\n      if (!element) continue;\n      const style = getComputedStyle(element);\n      const locked", "    for (const element of [document.documentElement, document.body]) {\n      if (!element) continue;\n      element.click();\n      const style = getComputedStyle(element);\n      const locked"),
    ("hides without our marker", "${MARKER}:1}`).join", "}`).join"),
    ("one overflow lock is missed: only overflow hidden counts", "style.overflow === 'hidden' || style.overflowY === 'hidden' || style.position === 'fixed'", "style.overflow === 'hidden' || style.overflowY === 'hidden'"),
    ("a fixed position alone is missed", "style.overflow === 'hidden' || style.overflowY === 'hidden' || style.position === 'fixed'", "style.position === 'fixed'"),
    # the scroll fix is for the banner it hid (M2)
    ("a banner seen before counts as new again (the page's own later lock is unlocked)", "if (hid.has(element) || !element.isConnected) continue;", "if (!element.isConnected) continue;"),
    ("a banner is not remembered once it is seen", "        hid.add(element);\n", ""),
    ("the first look is the only one that reads the whole document, but every look rescans it (candidates)", "    if (work.full) {\n      candidates.push(...matching(document, valid));", "    if (true) {\n      candidates.push(...matching(document, valid));"),
    ("every look reads the ids and classes of the whole document", "    if (work.full) {\n      for (const element of document.querySelectorAll('[id],[class]'))", "    if (true) {\n      for (const element of document.querySelectorAll('[id],[class]'))"),
    ("a banner that arrives later is not looked at (added elements ignored)", "        if (matchesAny(element, valid)) candidates.push(element);\n        candidates.push(...matching(element, valid));\n", ""),
    ("a banner whose class changes into one of ours is not looked at (changed elements ignored)", "      for (const element of work.changed) { if (read++ >= MAX_PER_LOOK) break; if (matchesAny(element, valid)) candidates.push(element); }\n", ""),
    ("a marker attribute is left on the style sheet in the page", "    const style = document.createElement('style');\n", "    const style = document.createElement('style');\n    style.setAttribute('data-crescent-blocking', '');\n"),
    ("the page's inline styles are watched too", "attributeFilter: ['id', 'class']", "attributeFilter: ['id', 'class', 'style']"),
    ("it never stops watching",
     [("    setTimeout(stop, WATCH_MS + TICK_MS);\n", ""), ("    if (Date.now() >= deadline) stop();\n", ""), ("    if (!timer && Date.now() < deadline + TICK_MS) timer", "    if (!timer) timer")]),
    ("a selector the browser rejects is kept in the combined queries", "    const usable = fresh.filter(accepted);", "    const usable = fresh;"),
    ("tokens of a changed element are not read", "    for (const element of work.changed) { if (scope.length >= MAX_PER_LOOK) break; scope.push(element); }\n", ""),
    # the index (selectors read from chrome.storage.local, 2026-12-15)
    ("a noHiding host still hides", "if (chain.some(domain => generic.h.includes(domain))) {", "if (false) {"),
    ("a noGeneric host still gets the generic selectors", "const withTokens = !chain.some(domain => generic.n.includes(domain));", "const withTokens = true;"),
    ("genericAlways is never hidden", "const found = withTokens ? [...generic.a] : [];", "const found = [];"),
    ("a noGeneric host loses its own selectors too", "    for (const entry of entries) found.push(...entry.s);", "    if (withTokens) for (const entry of entries) found.push(...entry.s);"),
    ("the exceptions are not applied to the page's own selectors", "return {on: true, selectors: [...new Set(found)].filter(selector => !excluded.has(selector))};", "return {on: true, selectors: [...new Set(found)]};"),
    ("the exceptions of ch:x are not read", "      for (const selector of exceptions) excluded.add(selector);", "      void exceptions;"),
    ("a site value that is not selectors is used", "      if (!entry || typeof entry !== 'object' || !selectorList(entry.s)) return null;     // damage: not used", "      if (!entry || typeof entry !== 'object') return null;"),
    ("a token value that is not selectors is used", "      if (!selectorList(value)) return null;\n", "      if (!Array.isArray(value)) return null;\n"),
    ("a generic key whose selectors are not strings is believed", "selectorList(value.a) && selectorList(value.h) && selectorList(value.n)", "Array.isArray(value.a) && selectorList(value.h) && selectorList(value.n)"),
    ("names like constructor are looked up in the exceptions table's prototype", "if (!has(table.d, domain)) continue;", "if (table.d[domain] === undefined) continue;"),
    ("the exceptions are not applied to the selectors of tokens", "return [...new Set(found)].filter(selector => !indexed.excluded.has(selector));", "return [...new Set(found)];"),
    ("only the first domain's exceptions count", "    for (const domain of chain) {\n      if (!has(table.d, domain)) continue;", "    for (const domain of chain.slice(0, 1)) {\n      if (!has(table.d, domain)) continue;"),
    ("the domain chain stops at the host (no parent domains)", "for (let i = 0; i < parts.length; i++) chain.push(parts.slice(i).join('.'));", "for (let i = 0; i < 1; i++) chain.push(parts.slice(i).join('.'));"),
    ("a duplicate selector is kept (the tokens' selectors are not made unique)", "return [...new Set(found)].filter(selector => !indexed.excluded.has(selector));", "return found.filter(selector => !indexed.excluded.has(selector));"),
    ("www. is not folded into the list of sites", "includes(host.startsWith('www.') ? host.slice(4) : host);", "includes(host);"),
    ("the list of sites is not capped at 500", ".sort().slice(0, MAX_SITES)", ".sort()"),
    ("the list of sites is not filtered for valid host names", "list(state.sitesOff).filter(site => typeof site === 'string' && HOST.test(site))", "list(state.sitesOff)"),
    ("the switch of the cookie banners is ignored", "    if (state.cookieBanners === false) return true;\n", ""),
    ("a page that is off still hides what the index names", "    if (blockingOff(got[STATE_KEY], host)) return {on: false, selectors: []};\n", ""),
    ("a look at tokens ignores a switch turned off meanwhile", "    if (blockingOff(got[STATE_KEY], hostOf())) return [];\n", ""),
    ("an index of another version is accepted by a look at tokens", " || got[INDEX_KEY].version !== indexed.version) return null;", ") return null;"),
    ("a look at tokens that finds no index hides nothing instead of asking", "    if (!usableIndex(got[INDEX_KEY]) || got[INDEX_KEY].version !== indexed.version) return null;", "    if (!usableIndex(got[INDEX_KEY]) || got[INDEX_KEY].version !== indexed.version) return [];"),
    ("an index of another format is accepted", "index.format === FORMAT && ", ""),
    ("an index with no version is accepted", " && typeof index.version === 'string' && index.version !== ''", ""),
    ("a missing generic key is accepted", "if (!usableIndex(got[INDEX_KEY]) || !usableGeneric(generic) || !usableExceptions(table)) return null;", "if (!usableIndex(got[INDEX_KEY]) || !usableExceptions(table)) return null;"),
    ("a missing exceptions key is accepted", "if (!usableIndex(got[INDEX_KEY]) || !usableGeneric(generic) || !usableExceptions(table)) return null;", "if (!usableIndex(got[INDEX_KEY]) || !usableGeneric(generic)) return null;"),
    ("a page that has the index still messages the worker", "      if (reply) return reply;\n    } catch", "      ask({t: 'page'});\n      if (reply) return reply;\n    } catch"),
    ("the tokens of an indexed page are still asked of the worker", "    if (indexed) {\n      try {", "    if (false) {\n      try {"),
    ("a failing read throws instead of asking the worker", "(found => resolve(found && typeof found === 'object' ? found : null), () => resolve(null))", "(found => resolve(found && typeof found === 'object' ? found : null))"),
    ("the whole storage is read instead of the keys of the page", "chrome.storage.local.get(keys)", "chrome.storage.local.get(null)"),
    ("tokens of 120 characters or more are looked up", "token.length < MAX_TOKEN_LENGTH).slice(0, MAX_TOKENS)", "true).slice(0, MAX_TOKENS)"),
    ("there is no cap on the tokens of one look", "token.length < MAX_TOKEN_LENGTH).slice(0, MAX_TOKENS)", "token.length < MAX_TOKEN_LENGTH)"),
    ("a reference that is not an integer is believed", "if (!Number.isInteger(at) || at < 0 || at >= table.l.length || !selectorList(table.l[at])) return null;", "if (at < 0 || at >= table.l.length || !selectorList(table.l[at])) return null;"),
    ("the list a reference points at is not checked", "|| !selectorList(table.l[at])) return null;", ") return null;"),
]

# Mutations that change nothing a page can show, and so cannot be caught by any test: listed so that nothing is hidden. They are not counted as caught.
NOT_MEANINGFUL = [
    ("a reference below zero or past the lists is believed (the two bounds of a ch:x reference removed)", "if (!Number.isInteger(at) || at < 0 || at >= table.l.length || !selectorList(table.l[at])) return null;", "if (!Number.isInteger(at) || !selectorList(table.l[at])) return null;",
     "the page refuses a reference that points nowhere either way (the list it reads is undefined, which is not a list of strings); the bounds say it in the worker's words and are kept to match the worker's rule"),
    ("a banner that is already gone counts as a banner (the connected check removed)", "if (hid.has(element) || !element.isConnected) continue;", "if (hid.has(element)) continue;",
     "getComputedStyle of an element that is not in the document has no display, so the check is belt and braces; a stand-in that said otherwise would not model the browser"),
]

def run(source):
    with tempfile.TemporaryDirectory() as tmp:
        path = pathlib.Path(tmp) / "content_script.js"
        path.write_text(source)
        result = subprocess.run(["node", "--test", str(TEST)], capture_output=True, text=True, env={**os.environ, "CRESCENT_CONTENT_SCRIPT": str(path)}, cwd=ROOT)
        failing = [line.split(" - ", 1)[1] for line in result.stdout.splitlines() if line.startswith("not ok")]
        return result.returncode, failing

def main(argv):
    original = SCRIPT.read_text()
    code, failing = run(original)
    if code != 0:
        print("the tests fail on the unchanged script:", failing); return 2
    results, uncaught = [], 0
    for entry in MUTATIONS:
        name = entry[0]
        pairs = entry[1] if isinstance(entry[1], list) else [(entry[1], entry[2])]
        mutated = original
        for old, new in pairs:
            if mutated.count(old) != 1:
                print(f"BAD MUTATION (text found {mutated.count(old)} times): {name}"); return 2
            mutated = mutated.replace(old, new)
        code, failing = run(mutated)
        caught = code != 0
        uncaught += not caught
        results.append({"mutation": name, "caught": caught, "failingTests": failing[:4]})
        print(("caught     " if caught else "NOT CAUGHT ") + name + (f"  <- {failing[0][:70]}" if caught else ""))
    summary = {"mutations": len(MUTATIONS), "caught": len(MUTATIONS) - uncaught, "notMeaningful": [{"mutation": n, "why": why} for n, _o, _n, why in NOT_MEANINGFUL], "results": results}
    if len(argv) > 1:
        pathlib.Path(argv[1]).write_text(json.dumps(summary, indent=1) + "\n")
    print(f"{summary['caught']} of {summary['mutations']} caught")
    return 1 if uncaught else 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
