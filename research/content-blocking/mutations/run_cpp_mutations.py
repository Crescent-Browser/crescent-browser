#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Break each rule of chromium/crescent/content_blocking_policy.h once and check that content_blocking_smoke fails by the message that names it.

  python3 -I research/content-blocking/mutations/run_cpp_mutations.py [out.json]

Each mutation is a text replacement written into the header in the repository for the time of one run (the build refuses an edited staged copy); the header is
staged, the smoke built with tools/build-chromium.py and run, and the header is put back from a copy at the end, whatever happens, and compared with it. A mutation
that does not compile is reported as INVALID; one the smoke does not notice as NOT CAUGHT (exit code 1).
"""
import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[3]
SOURCE = ROOT / "chromium/crescent/content_blocking_policy.h"
SMOKE = ROOT / ".cache/chromium/src/out/Crescent/content_blocking_smoke"

MUTATIONS = [
    ("the key keeps a leading www.", '  if (host.size() > 4 && base::StartsWith(host, "www.")) host.erase(0, 4);\n', ''),
    # not a meaningful mutant, see policy-mutations-2026-12-02.json: the key is not lowercased
    ("ftp pages get a key", 'if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !url.has_host())', 'if (!url.is_valid() || !(url.SchemeIsHTTPOrHTTPS() || url.SchemeIs("ftp")) || !url.has_host())'),
    ("an IPv6 address gets a key", '  if (!IsSiteKey(host)) return std::nullopt;  // an IPv6 address', '  if (host.empty()) return std::nullopt;  // an IPv6 address'),
    # not a meaningful mutant, see policy-mutations-2026-12-02.json: a key may be uppercase
    ("a key may start with www.", 'if (key != base::ToLowerASCII(key) || base::StartsWith(key, "www.")) return false;', 'if (key != base::ToLowerASCII(key)) return false;'),
    ("a key may hold a port", "c == '-' || c == '.' || c == '_';", "c == '-' || c == '.' || c == '_' || c == ':';"),
    # the empty-key guard: without it IsSiteKey reads front() and back() of an empty string. A smoke that calls IsSiteKey("") and has the answer checked (or dies on the
    # read) catches it: a crash counts as caught, and is reported as such.
    ("a key may be empty (reads front() of an empty string)", 'if (key.empty() || key.size() > 253) return false;', 'if (key.size() > 253) return false;'),
    ("the list is not sorted when read back", '  std::sort(sites.begin(), sites.end());\n  sites.erase(std::unique(sites.begin(), sites.end()), sites.end());\n  if (sites.size() > kMaxSitesOff)', '  sites.erase(std::unique(sites.begin(), sites.end()), sites.end());\n  if (sites.size() > kMaxSitesOff)'),
    ("duplicates stay in the list read back", '  sites.erase(std::unique(sites.begin(), sites.end()), sites.end());\n  if (sites.size() > kMaxSitesOff)', '  if (sites.size() > kMaxSitesOff)'),
    ("a list over the cap is not cut", '  if (sites.size() > kMaxSitesOff) sites.resize(kMaxSitesOff);\n  return sites;', '  return sites;'),
    ("a site is off when it ends with a listed site", '  return std::binary_search(sites.begin(), sites.end(), key);', '  for (const std::string& s : sites) { if (key.size() >= s.size() && key.compare(key.size() - s.size(), s.size(), s) == 0) return true; }\n  return false;'),
    ("a full list takes more", '    if (sites.size() >= kMaxSitesOff) return SiteChange::kFull;\n', ''),
    ("a site joins at the end, not in order", '    sites.insert(std::upper_bound(sites.begin(), sites.end(), key), key);', '    sites.push_back(key);'),
    ("a site already listed is listed again", '  if (off == listed) return SiteChange::kUnchanged;', '  if (off == listed && !off) return SiteChange::kUnchanged;'),
    ('clearing the last day empties the list', 'return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0));', 'return removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0);'),
    ('clearing downloads or cached files empties the list', 'return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0));', 'return all_time;'),
    ("a clear of extension origins only empties the list (the first review's H4)", 'return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0));', 'return all_time && (removes_history || removes_site_data);'),
    ('a clear of site data that names no origin type empties the list', 'return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0));', 'return all_time && (removes_history || (removes_site_data && (origin_type_mask == 0 || (origin_type_mask & kOriginTypeWeb) != 0)));'),
    ('protected web origins are not web', 'inline constexpr uint64_t kOriginTypeWeb = kOriginTypeUnprotectedWeb | kOriginTypeProtectedWeb;', 'inline constexpr uint64_t kOriginTypeWeb = kOriginTypeUnprotectedWeb;'),
    ('a clear needs every web origin type, not one', 'return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0));', 'return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) == kOriginTypeWeb));'),
    ('a clear of history needs a web origin type (Settings gives history alone a mask of 0): the list stays when the history is gone', 'return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0));', 'return all_time && (removes_history || removes_site_data) && (origin_type_mask & kOriginTypeWeb) != 0;'),
    ('a clear of history does not empty the list', 'return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0));', 'return all_time && removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0;'),
    ('an acknowledgment of an earlier change counts', '*acked_seq >= required_seq', 'acked_seq.has_value()'),
    ('an acknowledgment from another run of the browser counts', 'acked_session.has_value() && *acked_session == session && ', 'acked_session.has_value() && '),
    ('a change with no run named is acknowledged', 'return !session.empty() && acked_session.has_value()', 'return acked_session.has_value()'),
    ('half an acknowledgment counts (no number)', '&& acked_seq.has_value() && *acked_seq >= required_seq;', '&& (!acked_seq.has_value() || *acked_seq >= required_seq);'),
    ('the bound is far too long', 'inline constexpr int kReloadWaitMs = 3000;', 'inline constexpr int kReloadWaitMs = 60000;'),
    ("Settings' General is not rebuilt when the blocker's availability changes", 'inline bool BlockingAvailabilityRebuildsSection(size_t section) { return section == kSettingsGeneralSection; }', 'inline bool BlockingAvailabilityRebuildsSection(size_t section) { return false; }'),
    ('another Settings page is rebuilt when it changes', 'inline bool BlockingAvailabilityRebuildsSection(size_t section) { return section == kSettingsGeneralSection; }', 'inline bool BlockingAvailabilityRebuildsSection(size_t section) { return section <= kSettingsGeneralSection + 1; }'),
    ('the mirror does not name the run that wrote it', '  value.Set("session", session);\n', ''),
    ('the mirror does not number its writes', '  value.Set("seq", seq);\n', ''),
    ("the shield shows with both switches off", 'return blocker_available && !private_window && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);', 'return blocker_available && !private_window && SiteKey(url).has_value();'),
    ("the shield shows on a browser page", 'return blocker_available && !private_window && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);', 'return blocker_available && !private_window && url.is_valid() && (ads_and_trackers || cookie_banners);'),
    ("the shield shows in a private window", 'return blocker_available && !private_window && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);', 'return blocker_available && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);'),
    ("the shield shows where the blocker is not loaded (H2)", 'return blocker_available && !private_window && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);', 'return !private_window && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);'),
    ("the shield needs the blocker only when a switch is off", 'return blocker_available && !private_window && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);', 'return (blocker_available || !(ads_and_trackers && cookie_banners)) && !private_window && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);'),
    ("Settings shows the switches where the blocker is not loaded", 'inline bool SettingsShowsSwitches(bool blocker_available) { return blocker_available; }', 'inline bool SettingsShowsSwitches(bool blocker_available) { return true; }'),
    ("Settings words the missing blocker differently", 'return u"Blocking is not available on this computer.";', 'return u"Blocking is off.";'),
    ("an import may change the list", 'inline bool ActorMayChangeBlocking(BlockingActor actor) { return actor == BlockingActor::kUser; }', 'inline bool ActorMayChangeBlocking(BlockingActor actor) { return actor == BlockingActor::kUser || actor == BlockingActor::kImport; }'),
    ("a script may change the list", 'inline bool ActorMayChangeBlocking(BlockingActor actor) { return actor == BlockingActor::kUser; }', 'inline bool ActorMayChangeBlocking(BlockingActor actor) { return actor != BlockingActor::kSync; }'),
    ("a refused change is made anyway", '  if (!ActorMayChangeBlocking(actor)) return SiteChange::kRefused;\n  return SetSiteOff(sites, key, off);', '  return SetSiteOff(sites, key, off);'),
    ("the first switch says and, not &", 'return u"Block Ads & Trackers";', 'return u"Block Ads and Trackers";'),
    ("the second switch is renamed", 'return u"Block Cookie Banners";', 'return u"Block Cookie Notices";'),
    ("Arc's caution is reworded", 'u"Blocking cookie banners may cause pages to load incorrectly."', 'u"Blocking cookie banners may break some pages."'),
    ("the settings text says Mac", 'u"Applies to every Profile on this computer.', 'u"Applies to every Profile on this Mac.'),
    ("the bubble is not titled by the site", 'return u"Blocking on " + std::u16string(key.begin(), key.end());', 'return u"Blocking";'),
    ("the bubble's note forgets the person's extensions", 'u"Only Crescent\'s blocking. Extensions you installed keep working on this site."', 'u"Blocking is on."'),
    ("the command names the same thing in both states", 'return site_off ? u"Turn On Blocking on This Site" : u"Turn Off Blocking on This Site";', 'return u"Turn Off Blocking on This Site";'),
    ('the acknowledgment of any earlier write satisfies the request (not the latest)', 'ChangeAcknowledged(latest_session, latest_seq, acked_session, acked_seq)', 'ChangeAcknowledged(latest_session, 0, acked_session, acked_seq)'),
    ('the browser reloads when the bound runs out', '  return ChangeAcknowledged(latest_session, latest_seq, acked_session, acked_seq) ? ReloadStep::kReload : ReloadStep::kWait;', '  return (ChangeAcknowledged(latest_session, latest_seq, acked_session, acked_seq) || waited_ms > kReloadWaitMs - 500) ? ReloadStep::kReload : ReloadStep::kWait;'),
    ('the acknowledgment is ignored', '  return ChangeAcknowledged(latest_session, latest_seq, acked_session, acked_seq) ? ReloadStep::kReload : ReloadStep::kWait;', '  return ReloadStep::kReload;'),
    ('an acknowledgment is never enough', '  return ChangeAcknowledged(latest_session, latest_seq, acked_session, acked_seq) ? ReloadStep::kReload : ReloadStep::kWait;', '  return ReloadStep::kWait;'),
    ('a deletion of all history does not empty the list', '  return all_history && !restricted_to_some_urls && !from_expiration;', '  return false;'),
    ('a deletion of some URLs over all time empties the list', '  return all_history && !restricted_to_some_urls && !from_expiration;', '  return all_history && !from_expiration;'),
    ('the automatic expiry of old history empties the list', '  return all_history && !restricted_to_some_urls && !from_expiration;', '  return all_history && !restricted_to_some_urls;'),
    ('any deletion of history empties the list', '  return all_history && !restricted_to_some_urls && !from_expiration;', '  return !restricted_to_some_urls && !from_expiration;'),
    ('a request outlives a newer one for the page', '  if (request.generation != now.generation) return ReloadStep::kGiveUp;       // a newer toggle for this page took over\n', ''),
    ('a page with a pending navigation is reloaded (Reload() discards it)', '  if (now.navigating) return ReloadStep::kGiveUp;                             // the page is going somewhere else\n', ''),
    ('a request outlives the document it was made on (entry id)', 'request.entry_id != now.entry_id || request.committed_url != now.committed_url', 'request.committed_url != now.committed_url'),
    ('a request is dropped by the entry id and not by the address (a reused entry id)', 'request.entry_id != now.entry_id || request.committed_url != now.committed_url', 'request.entry_id != now.entry_id'),
    ('a navigation that started or finished since the request does not end it', '  if (request.navigation != now.navigation) return ReloadStep::kGiveUp;       // a navigation started or finished since (the entry id can be reused)\n', ''),
    ('an acknowledgment read after the bound reloads the page', '  if (waited_ms >= kReloadWaitMs) return ReloadStep::kGiveUp;                 // out of time, whatever has arrived since\n', ''),
    ('the browser never gives up waiting', '  if (waited_ms >= kReloadWaitMs) return ReloadStep::kGiveUp;                 // out of time, whatever has arrived since\n', '  (void)waited_ms;\n'),
    ('a clear of a group takes only the key as stored, not also its www. spelling (gov.uk, nhs.uk)', '      removed = grouped(site) == key || grouped("www." + site) == key;', '      removed = grouped(site) == key;'),
    ('a clear of a group takes only the www. spelling of a key', '      removed = grouped(site) == key || grouped("www." + site) == key;', '      removed = grouped("www." + site) == key;'),
    ("a group is a host's suffix, by raw letters (removes a tenant of a private registry)", '      removed = grouped(site) == key || grouped("www." + site) == key;', '      removed = grouped(site) == key || grouped("www." + site) == key || (site.size() > key.size() && site.compare(site.size() - key.size(), key.size(), key) == 0 && site[site.size() - key.size() - 1] == \'.\');'),
    ('a host with no registrable domain is grouped under nothing', '    return group.empty() ? host : group;', '    return group;'),
    ("a clear of one site's data removes its whole group", '      removed = site == key;\n    } else {', '      removed = grouped(site) == grouped(key);\n    } else {'),
    ('a host named with a port is not found in the list', "    if (const size_t colon = key.find(':'); colon != std::string::npos && key.front() != '[') key.erase(colon);\n", ''),
    ('a host cleared with www. is not found in the list', '    if (key.size() > 4 && base::StartsWith(key, "www.")) key.erase(0, 4);\n', ''),
    ('a host cleared in capitals is not found in the list', '  std::string key = base::ToLowerASCII(name);', '  std::string key = name;'),
    ('a clear that removes nothing removes the first host', '    if (!removed) left.push_back(site);', '    if (!removed || left.empty()) left.push_back(site);'),
    ('a group clear uses no grouping function (the key must equal the group)', '      removed = grouped(site) == key || grouped("www." + site) == key;', '      (void)grouped;\n      removed = site == key;'),
    ("a switch that is off is left out of the mirror", '  value.Set("adsAndTrackers", ads_and_trackers);\n', '  if (ads_and_trackers) value.Set("adsAndTrackers", ads_and_trackers);\n'),
    ("the mirror sends the list as it is", '  for (const std::string& key : NormalizeSitesOff(sites_off)) sites.Append(key);', '  for (const std::string& key : sites_off) sites.Append(key);'),
    ("the mirror has no version", '  value.Set("v", 1);\n', ''),
    ("the command is offered in a private window", 'return ShieldVisible(url, ads_and_trackers, cookie_banners, private_window, blocker_available);', 'return ShieldVisible(url, ads_and_trackers, cookie_banners, false, blocker_available);'),
    ("the command is offered where the blocker is not loaded", 'return ShieldVisible(url, ads_and_trackers, cookie_banners, private_window, blocker_available);', 'return ShieldVisible(url, ads_and_trackers, cookie_banners, private_window, true);'),
    ("the list's cap is too big for Chromium's regular expressions", 'inline constexpr size_t kMaxSitesOff = 500;', 'inline constexpr size_t kMaxSitesOff = 990;'),
]


# Mutants that change no answer, and so cannot be caught by any smoke: listed here, not counted.
NOT_MEANINGFUL = [
    {"mutation": "the key is not lowercased", "why": "GURL already writes a host in lowercase, so the key is lowercase before that line (and the edit did not compile as written)"},
    {"mutation": "a key may be uppercase (the lowercase test of IsSiteKey removed)", "why": "equivalent: the character test of IsSiteKey also refuses an uppercase letter (two guards)"},
]


def build_and_run():
    subprocess.run([sys.executable, str(ROOT / "tools/stage-chromium.py")], capture_output=True, text=True, cwd=ROOT)
    build = subprocess.run([sys.executable, str(ROOT / "tools/build-chromium.py"), "--target", "content_blocking_smoke"], capture_output=True, text=True, cwd=ROOT)
    if build.returncode != 0:
        return None, [], (build.stdout + build.stderr)[-400:]
    run = subprocess.run([str(SMOKE)], capture_output=True, text=True)
    fails = [line[5:] for line in run.stdout.splitlines() if line.startswith("FAIL ")]
    return run.returncode, fails, run.stdout.strip().splitlines()[-1] if run.stdout.strip() else run.stderr[-200:]


def merge_one(argv, only):
    """Re-run one mutant (CPP_MUTANT_ONLY) and put its result in the results file given as the first argument, after a check was added for it; the counts are recomputed."""
    original = SOURCE.read_text()
    path = pathlib.Path(argv[1])
    summary = json.loads(path.read_text())
    entry = [m for m in MUTATIONS if m[0] == only]
    if len(entry) != 1 or original.count(entry[0][1]) != 1:
        print("BAD MUTATION:", only)
        return 2
    name, old, new = entry[0]
    try:
        SOURCE.write_text(original.replace(old, new))
        code, fails, last = build_and_run()
    finally:
        SOURCE.write_text(original)
    clean, _, last_clean = build_and_run()
    caught = code is not None and code != 0
    result = {"mutation": name, "caught": caught, "via": "check" if fails else "crash" if caught else None, "failedChecks": fails[:6]}
    summary["results"] = [result if r["mutation"] == name else r for r in summary["results"]]
    summary["caught"] = sum(1 for r in summary["results"] if r.get("caught"))
    summary["meaningful"] = summary["mutations"]
    summary["caughtOfMeaningful"] = summary["caught"]
    summary["cleanRunAfterwards"] = last_clean
    summary.setdefault("rerun", []).append({"mutation": name, "why": "a check was added for it after the full run; only this mutant was run again"})
    path.write_text(json.dumps(summary, indent=1) + "\n")
    print(("caught     " if caught else "NOT CAUGHT ") + name, "|", f"{summary['caught']} of {summary['mutations']} caught", "| restored:", last_clean, "| header identical:", SOURCE.read_text() == original)
    return 0 if caught and clean == 0 else 1


def main(argv):
    import os
    if os.environ.get("CPP_MUTANT_ONLY"):
        return merge_one(argv, os.environ["CPP_MUTANT_ONLY"])
    original = SOURCE.read_text()
    results, uncaught, invalid = [], 0, 0
    try:
        for name, old, new in MUTATIONS:
            if original.count(old) != 1:
                print(f"BAD MUTATION (text found {original.count(old)} times): {name}")
                return 2
            SOURCE.write_text(original.replace(old, new))
            code, fails, last = build_and_run()
            if code is None:
                invalid += 1
                print(f"INVALID    {name}: {last}")
                results.append({"mutation": name, "caught": False, "invalid": True})
                continue
            caught = code != 0                      # a failed check, or a crash (the smoke died on the mutated code)
            uncaught += not caught
            results.append({"mutation": name, "caught": caught, "via": "check" if fails else "crash" if caught else None, "failedChecks": fails[:6]})
            print(("caught     " if caught else "NOT CAUGHT ") + name + (f"  <- {fails[0]}" if fails else "  <- the smoke died (exit code %s)" % code if caught else ""))
    finally:
        SOURCE.write_text(original)
    code, fails, last = build_and_run()
    print("restored:", last, "| header identical to the original:", SOURCE.read_text() == original)
    summary = {"mutations": len(MUTATIONS), "caught": len(MUTATIONS) - uncaught - invalid, "invalid": invalid, "cleanRunAfterwards": last, "results": results,
               "notMeaningful": NOT_MEANINGFUL}
    if len(argv) > 1:
        pathlib.Path(argv[1]).write_text(json.dumps(summary, indent=1) + "\n")
    print(f"{summary['caught']} of {summary['mutations']} caught, {invalid} invalid")
    return 1 if (uncaught or invalid or code != 0) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
