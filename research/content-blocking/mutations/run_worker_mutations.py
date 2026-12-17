#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Break each rule of the blocker's service worker once and check that tests/content_blocking_worker.test.mjs fails.

  python3 -I research/content-blocking/mutations/run_worker_mutations.py [out.json]

Each mutation is a text replacement made in a temporary copy of the worker, which the tests read through CRESCENT_SERVICE_WORKER. The repository is never changed.
"""
import json, os, pathlib, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parents[3]
WORKER = ROOT / "chromium/crescent/content_blocking/extension/service_worker.js"
TEST = ROOT / "tests/content_blocking_worker.test.mjs"

# Not listed: counting a wait for a running check as a round (`if (indexing) { await indexing; rounds += 1; continue; }`): no test can hold enough checks back to back, in order, to use six rounds up.
# Not listed: removing the `.catch(() => false)` after markUnverified in the failed-pass handler changes nothing, because markUnverified catches everything itself (a guard twice over).
MUTATIONS = [
    ("the record is believed without looking at what is installed (the bug that was found)",
     "if (kept && kept.on && kept.fingerprint === fingerprint(have)) {\n      next[name] = kept;", "if (kept && kept.on) {\n      next[name] = kept;"),
    ("the fingerprint is only a count (a swapped rule goes unnoticed)", "function fingerprint(rules) {\n  let count = 0;", "function fingerprint(rules) {\n  return String([...rules].length);\n  let count = 0;"),
    ("the fingerprint ignores which ids", "return count + ':' + sum + ':' + added + ':' + mixed;", "return count + ':' + 0 + ':' + 0 + ':' + 0;"),
    ("a rule outside every range is kept", "if (!group) { remove.push(rule.id); continue; }", "if (!group) { continue; }"),
    ("an off list that is still installed is left", "      if (ids.length) {\n        remove.push(...ids);", "      if (ids.length) {\n        void ids;"),
    ("a list that is not in place is added without removing what is left of it", "    if (kept && kept.on) repaired += 1;\n    remove.push(...ids);", "    if (kept && kept.on) repaired += 1;"),
    ("the record of another version of the lists is believed", "applied.version === version && applied.groups", "applied.groups"),
    ("the per-site rules are compared by count only", "const sitesInPlace = JSON.stringify(haveSites.map(ruleIdentity).sort()) === JSON.stringify(sites.map(ruleIdentity).sort());",
     "const sitesInPlace = haveSites.length === sites.length;"),
    ("the per-site rules are never replaced", "  if (!sitesInPlace) {\n    remove.push(...haveSites.map(rule => rule.id));\n    add.push(...sites);\n  }", "  void sitesInPlace;"),
    ("a pass that changes nothing counts zero left-out regular expressions (the counts are not kept)", "    totals.regexLeftOut += groups[name].leftOut || 0;", "    totals.regexLeftOut += 0;"),
    ("the record is written before the rules are changed", "  const call = Boolean(remove.length || add.length);\n  const refused = call ? await updateRules([...new Set(remove)], add) : [];",
     "  const call = Boolean(remove.length || add.length);\n  await chrome.storage.local.set({[APPLIED_KEY]: {version, groups: Object.fromEntries(files.keys().map(n => [n, {on: wanted[n], fingerprint: 'x'}])), sites: state.sitesOff}});\n  const refused = call ? await updateRules([...new Set(remove)], add) : [];"),
    ("a repair is not counted", "    if (kept && kept.on) repaired += 1;\n    remove.push(...ids);", "    remove.push(...ids);"),
    ("the whole call is not retried without the rule Chromium names", "      const index = named ? add.findIndex(rule => rule.id === Number(named[1])) : -1;\n      if (index < 0) throw error;", "      throw error;"),
    ("ads and trackers follow different switches", "return {ads: state.adsAndTrackers, trackers: state.adsAndTrackers,", "return {ads: state.adsAndTrackers, trackers: state.cookieBanners,"),
    ("the regular expression Chromium cannot run is installed", "    if (await regexIsSupported(rule)) kept.push(rule);", "    if (true) kept.push(rule);"),
    ("the verified flag is not cleared when a pass begins (a stopped pass leaves the word of an earlier one)", "    await chrome.storage.session.set({[VERIFIED_KEY]: false});\n    return true;\n  } catch (error) {", "    void 0;\n    return true;\n  } catch (error) {"),
    ("a worker that wakes never reads the rules back", "if (!vouched || changed) reconcileSoon('verify');", "if (false) reconcileSoon('verify');"),
    ("a change the last pass did not apply is not looked for on a wake", "if (!vouched || changed) reconcileSoon('verify');", "if (!vouched) reconcileSoon('verify');"),
    ("a pass that ran to its end does not say so (every wake reads the rules back)", "  await revouch(vouches);\n}", "}"),
    ("the switches the last pass applied are not compared (only the sites)", "  for (const name of Object.keys(wanted)) if (Boolean(groups[name] && groups[name].on) !== wanted[name]) return true;\n", ""),
    # a change of the sites is applied alone and acknowledged (the second review's R1)
    ("a change of the sites is never applied alone (the full read-back for every change, as before)", "if (!wantFull) done = await applySitesOnly()", "if (false) done = await applySitesOnly()"),
    ("the acknowledgment is written before the rules are changed", "  const cleared = await unvouch();                    // before the rules change: a pass stopped from here on does not leave the word of an earlier one standing\n  const refused = await updateRules(remove, sites);\n  const record = {...applied, version, sites: state.sitesOff};\n  const totals = totalsOf(groups, report.regexLeftOut, refused.length, 0);\n  if (!cleared) totals.unverified = true;\n  await finish(state, record, totals, true);\n  await revouch(cleared);",
     "  const cleared = await unvouch();\n  await finish(state, {...applied, version, sites: state.sitesOff}, totalsOf(groups, report.regexLeftOut, 0, 0), true);\n  const refused = await updateRules(remove, sites);\n  await revouch(cleared);"),
    ("the acknowledgment names an older state", "{session: state.session, seq: state.seq}", "{session: state.session, seq: state.seq - 1}"),
    ("a change of a switch is applied as if only the sites changed", "if (Boolean(groups[name] && groups[name].on) !== wanted[name]) return false;", "if (false) return false;"),
    ("a change is applied alone although no pass vouches for the rules", "  if (!(await isVouched())) return false;\n", ""),
    ("the same sites are replaced all the same (a call for a write that changed nothing)", "if (JSON.stringify(applied.sites || []) === JSON.stringify(state.sitesOff)) {", "if (false) {"),
    ("a change reversed while the first is pending is forgotten", "    if (mode !== 'verify') {\n      again = true;", "    if (mode !== 'verify') {\n      again = false;"),
    ("the fingerprint covers ids only", "const text = rule.id + '|' + rule.priority + '|' + canonical(rule.action || {}) + '|' + canonical(rule.condition || {});", "const text = String(rule.id);"),
    ("the fingerprint ignores the action of a rule", "const text = rule.id + '|' + rule.priority + '|' + canonical(rule.action || {}) + '|' + canonical(rule.condition || {});", "const text = rule.id + '|' + rule.priority + '|' + canonical(rule.condition || {});"),
    ("the fingerprint ignores the condition of a rule", "const text = rule.id + '|' + rule.priority + '|' + canonical(rule.action || {}) + '|' + canonical(rule.condition || {});", "const text = rule.id + '|' + rule.priority + '|' + canonical(rule.action || {});"),
    ("an error of an earlier pass stays in the counts", "if (JSON.stringify(current) !== JSON.stringify(totals)) out[REPORT_KEY] = totals;", "if (!current) out[REPORT_KEY] = totals;"),
    ("a flag that cannot be cleared is not logged", "log('the verification flag could not be cleared', second);", "void second;"),
    # the sites-only pass and the flag (the third review's narrow high)
    ("the sites-only pass does not clear the flag before it changes the rules", "  const cleared = await unvouch();                    // before the rules change: a pass stopped from here on does not leave the word of an earlier one standing\n", "  const cleared = true;\n"),
    ("the sites-only pass sets the flag again before the record is written", "  await finish(state, record, totals, true);\n  await revouch(cleared);", "  await revouch(cleared);\n  await finish(state, record, totals, true);"),
    ("the unverified mark of the report is not read by the check of the flag", "  return flag && !(report && report.unverified === true);", "  return flag;"),
    ("a worker that could not clear the flag still believes it", "  if (unvouchedHere) return false;\n", ""),
    ("a pass that cannot clear the flag does not say it is unverified", "  if (!cleared) totals.unverified = true;\n", ""),
    # the recovery and the failed pass (the fourth review's B3)
    ("a flag that cannot be cleared still vouches (the pass does not say so, the worker forgets)", "      log('the verification flag could not be cleared', second);\n      unvouchedHere = true;\n", "      log('the verification flag could not be cleared', second);\n      unvouchedHere = false;\n"),
    ("the mark of an unverified pass is never written to the report", "    await chrome.storage.local.set({[REPORT_KEY]: {...current, ...extra, unverified: true}});\n    return true;", "    void current;\n    return true;"),
    ("a change that failed is acknowledged all the same", "        await markUnverified({error: String(error && error.message || error).slice(0, 200)}).catch(() => false);\n",
     "        await markUnverified({error: String(error && error.message || error).slice(0, 200)}).catch(() => false);\n        await readState().then(state => chrome.storage.local.set({[ACK_KEY]: {session: state.session, seq: state.seq}})).catch(() => {});\n"),
    ("a failed pass leaves an error report without the unverified mark", "        await markUnverified({error: String(error && error.message || error).slice(0, 200)}).catch(() => false);\n",
     "        await chrome.storage.local.set({[REPORT_KEY]: {error: String(error && error.message || error).slice(0, 200)}}).catch(() => {});\n"),
    ("a failed pass is not remembered by the worker that ran it", "        unvouchedHere = true;\n        await markUnverified(", "        await markUnverified("),
    ("a pass that finds its rules installed does not rewrite the record (the recovery vouches with a stale record)", "  await finish(state, {version, groups: next, sites: state.sitesOff}, totals, true);", "  await finish(state, {version, groups: next, sites: state.sitesOff}, totals, call || JSON.stringify(record) !== JSON.stringify(next) || applied.version !== version);"),
    ("the mark is not written when the report cannot be read", "    log('the report could not be read to mark the pass unverified', error);\n  }", "    log('the report could not be read to mark the pass unverified', error);\n    return false;\n  }"),
    # the hiding index (2026-12-15)
    ("the index is not taken away before the keys are written", "  await area.remove(HIDING_INDEX_KEY);\n  const fresh = new Set(names);", "  const fresh = new Set(names);"),
    ("the keys of an older list that are gone are left", "  for (let i = 0; i < stale.length; i += HIDING_CHUNK) await area.remove(stale.slice(i, i + HIDING_CHUNK));", "  void stale;"),
    ("the list's hash is not part of its version", "(entry && entry.sha256 || '')", "''"),
    ("the list's sequence is not part of its version", "HIDING_FORMAT + ':' + manifest.sequence + ':'", "HIDING_FORMAT + ':' + 0 + ':'"),
    ("an index of another format is believed", "index.format === HIDING_FORMAT && index.version === version", "index.version === version"),
    ("an index of another version is believed", "index.format === HIDING_FORMAT && index.version === version", "index.format === HIDING_FORMAT"),
    ("a whole list goes in one call", "const HIDING_CHUNK = 1000;", "const HIDING_CHUNK = 1000000;"),
    ("the tokens are not written", "    if (value) entries[HIDING_TOKEN_PREFIX + token] = value;", "    void value;"),
    ("noHiding is not written", "h: selectorList(data && data.noHiding)", "h: []"),
    ("noGeneric is not written", "n: selectorList(data && data.noGeneric)", "n: []"),
    ("genericAlways is not written", "a: selectorList(data && data.genericAlways)", "a: []"),
    ("the install event does not see to the index", "reconcileSoon('full'); ensureHidingIndex(); });", "reconcileSoon('full'); });"),
    ("the start of the browser does not see to the index", "verifyOnce(); ensureHidingIndex(); });", "verifyOnce(); });"),
    ("a worker's start does not see to the index", "verifyOnce();\nensureHidingIndex();", "verifyOnce();"),
    ("the list is parsed at every start, whatever the index says", "      if (force || !(await hidingIndexIsCurrent(version))) {", "      await hidingIndexIsCurrent(version);\n      if (true) {"),
    ("the index is written before its keys instead of being taken away", "  await area.remove(HIDING_INDEX_KEY);\n  const fresh = new Set(names);", "  await area.set({[HIDING_INDEX_KEY]: {format: HIDING_FORMAT, version, sites: 0, tokens: 0}});\n  const fresh = new Set(names);"),
    ("an index with no generic key is believed", "usableGeneric(stored[HIDING_GENERIC_KEY])\n    && HIDING", "true\n    && HIDING"),
    ("an index with no exceptions key is believed", "\n    && HIDING_EXCEPTIONS_KEYS.every(key => usableExceptions(stored[key]));", ";"),
    ("a generic key whose selectors are not strings is believed", "Array.isArray(value[key]) && value[key].every(selector => typeof selector === 'string'))", "Array.isArray(value[key]))"),
    ("the exceptions are not written", "  for (const key of HIDING_EXCEPTIONS_KEYS) entries[key] = exceptionTable(data, key);\n", ""),
    ("the exceptions of two domains with the same list are written as one list for all domains", "if (!at.has(text)) { at.set(text, lists.length); lists.push(selectors); }", "if (!at.has('x')) { at.set('x', lists.length); lists.push(selectors); }"),
    ("the selectors of a domain are not written", "  return selectors.length ? {s: selectors} : undefined;", "  return undefined;"),
    ("a failed write waits the same short time every time", "INDEX_RETRY_MS[Math.min(failures, INDEX_RETRY_MS.length - 1)]", "INDEX_RETRY_MS[0]"),
    ("a failed write is not waited for (the wait is forgotten)", "retryAt: Date.now() + INDEX_RETRY_MS[Math.min(", "retryAt: 0 * Date.now() + INDEX_RETRY_MS[Math.min("),
    ("a page that asks does not see to the index", "repairIfDamaged(host, tokens).catch(error", "Promise.resolve().catch(error"),
    ("the keys of the page are not read back after it asked", "  if (Object.keys(want).some(key => JSON.stringify(stored[key]) !== JSON.stringify(want[key]))) return true;\n", ""),
    ("the tokens of a question are not read back", "  for (const token of tokens || []) want[HIDING_TOKEN_PREFIX + token] = tokenValue(data, token);\n", ""),
    ("a damaged index is not written again when a page that found it asks (it is not forced)", "await ensureHidingIndex(true);", "await ensureHidingIndex(false);"),
    ("names like constructor are looked up in the list's prototype", "const own = (object, key) => (object && typeof object === 'object' && Object.prototype.hasOwnProperty.call(object, key) && Array.isArray(object[key]) ? object[key] : []);", "const own = (object, key) => (object && object[key]) || [];"),
    # round 3: the rule for ch:x, the wait kept in the session, concurrent repairs, names like __proto__
    ("a table whose lists are not lists of strings is believed", "  if (!value.l.every(list => Array.isArray(list) && list.every(selector => typeof selector === 'string'))) return false;\n", ""),
    ("a reference that is not an integer is believed", "Number.isInteger(value.d[domain]) && value.d[domain] >= 0", "value.d[domain] >= 0"),
    ("a reference below zero is believed", "value.d[domain] >= 0 && value.d[domain] < value.l.length", "value.d[domain] < value.l.length"),
    ("a reference past the lists is believed", "&& value.d[domain] >= 0 && value.d[domain] < value.l.length);", "&& value.d[domain] >= 0);"),
    ("a question does not look at ch:x", "    if (!usableExceptions(table)) return true;\n", "    if (!usableExceptions(table)) return false;\n"),
    ("the exceptions of a question's domains are not compared to the list", " || JSON.stringify(table.l[table.d[domain]]) !== JSON.stringify(exceptions)) return true;", ") return true;"),
    ("an entry for a domain that has no exceptions is not damage", "if (exceptions.length === 0 ? has : ", "if (exceptions.length === 0 ? false : "),
    ("ch:x is compared as a whole (its keys come back sorted)", "    if (!usableExceptions(table)) return true;\n", "    if (!usableExceptions(table) || JSON.stringify(table) !== JSON.stringify(exceptionTable(data, exceptionsKey(domain)))) return true;\n"),
    ("ch:x is not read for the comparison", "[...Object.keys(want), ...new Set(chain.map(exceptionsKey))]", "Object.keys(want)"),
    ("the exceptions are keyed in a table that has a prototype", "  const d = Object.create(null);", "  const d = {};"),
    ("the wait after a failed write is not kept in the session", "    if (record.failures > 0) await chrome.storage.session.set({[HIDING_RETRY_KEY]: record});", "    if (record.failures > 0) void record;"),
    ("a wait kept for another version of the lists is believed", "record.version === version && Number.isSafeInteger", "Number.isSafeInteger"),
    ("a worker reads the record again for every question", "  if (retry && retry.version === version) return retry;\n", ""),
    ("a wait is not cleared by a write that worked", "        if (wait.failures > 0 || wait.retryAt > 0) await keepRetry({version, failures: 0, retryAt: 0});", "        void wait;"),
    ("a question that finds a wait in the session does not respect it", "      if (Date.now() < wait.retryAt) return;\n", ""),
    ("a comparison made across a write is believed", "    if (epoch !== writeEpoch) { rounds += 1; continue; }\n", ""),
    ("a comparison is made while a write is in progress", "    if (indexing) { await indexing; continue; }\n", ""),
    ("a repair that did not put it right is tried again and again", "    if (!damaged || forced) return;", "    if (!damaged) return;"),
    ("the damage found is not rewritten at all", "    forced = true;\n    rounds += 1;\n    await ensureHidingIndex(true);", "    forced = true;"),
    # round 4 (the coordinator's fixes after the third review)
    ("a check that overlaps a comparison makes it not believed (rounds run out)", "    if (epoch !== writeEpoch) { rounds += 1; continue; }\n", "    if (indexing || epoch !== writeEpoch) { rounds += 1; continue; }\n"),
    ("a forced rewrite asked for while a check runs is dropped", "    if (force) forceQueued = true;\n", ""),
    ("the queued forced rewrite is made even after a check that wrote the index", "if (writeEpoch === startEpoch) ensureHidingIndex(true);", "ensureHidingIndex(true);"),
    ("the count is cleared by a check that finds the index in place", "        if (wait.failures > 0 || wait.retryAt > 0) await keepRetry({version, failures: 0, retryAt: 0});\n      }\n", "      }\n      if (wait.failures > 0 || wait.retryAt > 0) await keepRetry({version, failures: 0, retryAt: 0});\n"),
    ("a worker that cannot read the manifest replaces the wait kept for the version", "      if (!version) {\n", "      if (false) {\n"),
    ("a worker that cannot read the manifest does not wait", "retry = {version: '', failures: 0, retryAt: Date.now() + INDEX_RETRY_MS[0]};", "retry = {version: '', failures: 0, retryAt: 0};"),
]

def run(source):
    with tempfile.TemporaryDirectory() as tmp:
        path = pathlib.Path(tmp) / "service_worker.js"
        path.write_text(source)
        result = subprocess.run(["node", "--test", str(TEST)], capture_output=True, text=True, env={**os.environ, "CRESCENT_SERVICE_WORKER": str(path)}, cwd=ROOT)
        failing = [line.split(" - ", 1)[1] for line in result.stdout.splitlines() if line.startswith("not ok")]
        return result.returncode, failing

def main(argv):
    original = WORKER.read_text()
    code, failing = run(original)
    if code != 0:
        print("the tests fail on the unchanged worker:", failing); return 2
    results, uncaught = [], 0
    for name, old, new in MUTATIONS:
        if original.count(old) != 1:
            print(f"BAD MUTATION (text found {original.count(old)} times): {name}"); return 2
        code, failing = run(original.replace(old, new))
        caught = code != 0
        uncaught += not caught
        results.append({"mutation": name, "caught": caught, "failingTests": failing[:4]})
        print(("caught     " if caught else "NOT CAUGHT ") + name + (f"  <- {failing[0][:70]}" if caught else ""))
    summary = {"mutations": len(MUTATIONS), "caught": len(MUTATIONS) - uncaught, "results": results}
    if len(argv) > 1:
        pathlib.Path(argv[1]).write_text(json.dumps(summary, indent=1) + "\n")
    print(f"{summary['caught']} of {summary['mutations']} caught")
    return 1 if uncaught else 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
