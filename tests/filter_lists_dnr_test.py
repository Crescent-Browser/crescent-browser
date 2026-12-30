#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Tests of tools/filter_lists_dnr.py: the converter to declarativeNetRequest (format chromium-dnr-1) and its 30,000-rule ceiling.

  python3 -B tests/filter_lists_dnr_test.py

The real lists are converted once for the tests that need them (about a second). No network, no key, no browser.
"""
import collections
import functools
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools'))
import filter_lists_dnr as dnr  # noqa: E402

SOURCES = root / 'ios/Tools/blocklists'
PHONE = root / 'ios/CrescentMobile/Resources/ContentBlocking'
COMMITTED = root / 'chromium/crescent/content_blocking/extension'


def one(line):
    """The rule for one network filter, or None; and the stats."""
    stats = collections.Counter()
    return dnr.convert_network(line, stats), stats


def merged(*lines):
    stats = collections.Counter()
    rules = [r for r in (dnr.convert_network(line, stats) for line in lines) if r]
    return dnr.merge(rules, stats), stats


# A small matcher for the rules this converter writes: what Chromium does with urlFilter, requestDomains, initiatorDomains, resourceTypes and domainType.
@functools.lru_cache(maxsize=None)
def url_regex(url_filter, case_sensitive=False):
    text = url_filter
    left_host = text.startswith('||')
    left = text.startswith('|') and not left_host
    if left_host:
        text = text[2:]
    elif left:
        text = text[1:]
    right = text.endswith('|')
    if right:
        text = text[:-1]
    out = ''
    for char in text:
        if char == '*':
            out += '.*'
        elif char == '^':
            out += r'(?:[^a-zA-Z0-9_.%-]|$)'
        else:
            out += re.escape(char)
    if left_host:
        out = r'^[a-z][a-z0-9+.-]*://(?:[^/?#]*\.)?' + out
    elif left:
        out = '^' + out
    if right:
        out += '$'
    return re.compile(out, 0 if case_sensitive else re.I)


@functools.lru_cache(maxsize=None)
def re_compiled(pattern):
    return re.compile(pattern)


def re_search(pattern, text):
    return re_compiled(pattern).search(text)


def host_of(url):
    return re.match(r'^[a-z][a-z0-9+.-]*://([^/:?#]+)', url, re.I).group(1).lower()


def in_domains(host, listed):
    return any(host == d or host.endswith('.' + d) for d in listed)


def registrable(host):
    # The last two labels. This is the matcher's own model for "third party", enough to compare the unmerged rules with the merged ones (both are asked the same
    # thing); it is not the public-suffix list, so `a.co.uk` and `b.co.uk` count as the same site here. Nothing in the shipped rules depends on it: Chromium decides.
    parts = host.split('.')
    return '.'.join(parts[-2:])


def matches(rule, request):
    """Does the rule apply to the request {url, type, initiator}? (not priority: only the condition.)"""
    c = rule['condition']
    host = host_of(request['url'])
    if 'urlFilter' in c and not url_regex(c['urlFilter'], c.get('isUrlFilterCaseSensitive', False)).search(request['url']):
        return False
    if 'regexFilter' in c and not re_search(c['regexFilter'], request['url']):
        return False
    if 'requestDomains' in c and not in_domains(host, c['requestDomains']):
        return False
    if 'excludedRequestDomains' in c and in_domains(host, c['excludedRequestDomains']):
        return False
    initiator = request.get('initiator')
    if 'initiatorDomains' in c and not (initiator and in_domains(initiator, c['initiatorDomains'])):
        return False
    if 'excludedInitiatorDomains' in c and initiator and in_domains(initiator, c['excludedInitiatorDomains']):
        return False
    if 'domainType' in c:
        third = bool(initiator) and registrable(initiator) != registrable(host)
        if (c['domainType'] == 'thirdParty') != third:
            return False
    if 'resourceTypes' in c:
        if request['type'] not in c['resourceTypes']:
            return False
    elif 'excludedResourceTypes' in c:
        if request['type'] in c['excludedResourceTypes']:
            return False
    elif request['type'] == 'main_frame':
        return False
    return True


def decision(rules, request, index=None):
    """What Chromium would do: the highest priority wins; at one priority allowAllRequests, then allow, then block."""
    order = {'allowAllRequests': 3, 'allow': 2, 'block': 1}
    candidates = rules if index is None else index.candidates(request)
    hits = [r for r in candidates if matches(r, request)]
    if not hits:
        return None
    best = max(hits, key=lambda r: (r['priority'], order[r['action']['type']]))
    return best['action']['type']


class Index:
    """Rules by the host they name (a rule that names none is checked for every request), so the equivalence test is not rules x requests."""

    def __init__(self, rules):
        self.by_host, self.anywhere = collections.defaultdict(list), []
        for rule in rules:
            c = rule['condition']
            if 'requestDomains' in c:
                for domain in c['requestDomains']:
                    self.by_host[domain].append(rule)
                continue
            match = re.match(r'^\|\|([a-z0-9_-]+(?:\.[a-z0-9_-]+)+)(?:[/^:?]|$)', c.get('urlFilter', ''))
            if match:
                self.by_host[match.group(1)].append(rule)
            else:
                self.anywhere.append(rule)

    def candidates(self, request):
        parts = host_of(request['url']).split('.')
        found = list(self.anywhere)
        for i in range(len(parts)):
            found.extend(self.by_host.get('.'.join(parts[i:]), ()))
        return found


class NetworkFilters(unittest.TestCase):
    def test_a_host_filter_becomes_a_url_filter_with_the_default_types(self):
        rule, _ = one('||ads.example.com^')
        self.assertEqual(rule, {'action': {'type': 'block'}, 'condition': {'urlFilter': '||ads.example.com^'}, 'priority': 1})

    def test_types_party_and_domains(self):
        rule, _ = one('||t.example^$third-party,script,domain=a.com|~b.com')
        self.assertEqual(rule['condition'], {'urlFilter': '||t.example^', 'resourceTypes': ['script'], 'domainType': 'thirdParty',
                                             'initiatorDomains': ['a.com'], 'excludedInitiatorDomains': ['b.com']})
        rule, _ = one('||t.example^$~third-party')
        self.assertEqual(rule['condition']['domainType'], 'firstParty')

    def test_type_aliases(self):
        for option, name in (('xhr', 'xmlhttprequest'), ('subdocument', 'sub_frame'), ('stylesheet', 'stylesheet'), ('ping', 'ping'), ('other', 'other')):
            rule, _ = one(f'||t.example^${option}')
            self.assertEqual(rule['condition']['resourceTypes'], [name], option)

    def test_a_negated_type_excludes_it_and_never_the_page_itself(self):
        rule, _ = one('||t.example^$~script')
        self.assertEqual(rule['condition']['excludedResourceTypes'], ['main_frame', 'script'])
        rule, _ = one('||t.example^$script,~script')
        self.assertIsNone(rule)

    def test_important_wins_over_exceptions_and_exceptions_over_blocks(self):
        block, _ = one('||t.example^')
        important, _ = one('||t.example^$important')
        allow, _ = one('@@||t.example^$script')
        self.assertLess(block['priority'], allow['priority'])
        self.assertLess(allow['priority'], important['priority'])
        self.assertEqual(allow['action'], {'type': 'allow'})

    def test_a_document_exception_lifts_everything_a_page_loads(self):
        rule, _ = one('@@||site.example^$document')
        self.assertEqual(rule['action'], {'type': 'allowAllRequests'})
        self.assertEqual(rule['condition']['resourceTypes'], ['main_frame', 'sub_frame'])
        self.assertGreater(rule['priority'], one('||t.example^$important')[0]['priority'])

    def test_a_document_block_stops_the_page_itself(self):
        rule, _ = one('||bad.example^$document')
        self.assertEqual(rule['condition']['resourceTypes'], ['main_frame'])

    def test_the_default_never_stops_a_top_level_page_load(self):
        rule, _ = one('/ads/')
        request = {'url': 'https://site.example/ads/', 'type': 'main_frame', 'initiator': None}
        self.assertFalse(matches(rule, request))
        self.assertTrue(matches(rule, {**request, 'type': 'image', 'initiator': 'site.example'}))

    def test_what_cannot_be_said_is_dropped_and_counted(self):
        for line, reason in (('||a.example^$popup', 'drop:popup-only'), ('||a.example^$redirect=noopjs', 'drop:option-redirect'),
                             ('||a.example^$removeparam=x', 'drop:option-removeparam'), ('||a.example^$csp=script-src', 'drop:option-csp'),
                             ('||a.example^$rewrite=abp-resource:blank-js', 'drop:option-rewrite'), ('||a.example^$method=post', 'drop:option-method'),
                             ('||é.example^', 'drop:non-ascii-pattern'), ('/(?=x)y/', 'drop:regex-unsupported'), (r'/a(b)\1/', 'drop:regex-unsupported'),
                             (r'/[a-f0-9]{45,}\/x/', 'drop:regex-too-large'), (r'/\/[0-9a-f]{32}\/invoke\.js/', 'drop:regex-too-large'), (r'/(https?:\/\/)1\.2\..{100,}/', 'drop:regex-too-large'),
                             ('$third-party,ping', 'drop:too-broad'), ('||a.example^$domain=/g[a-z]+\\.example/', 'drop:no-usable-domain'),
                             ('||a.example^$somethingnew', 'drop:unknown-option-somethingnew')):
            rule, stats = one(line)
            self.assertIsNone(rule, line)
            self.assertEqual(stats[reason], 1, (line, dict(stats)))

    def test_popup_with_other_types_keeps_the_other_types(self):
        rule, _ = one('||a.example^$popup,script')
        self.assertEqual(rule['condition']['resourceTypes'], ['script'])

    def test_a_regular_expression_stays_a_regular_expression(self):
        rule, _ = one(r'/\/banner\d+\.gif/$image')
        self.assertEqual(rule['condition']['regexFilter'], r'\/banner\d+\.gif')

    def test_a_counted_repetition_that_chromium_can_run_is_kept(self):
        rule, _ = one(r'/^https?:\/\/x\.example\/[a-z0-9]{13,18}\.js/')
        self.assertEqual(rule['condition']['regexFilter'], r'^https?:\/\/x\.example\/[a-z0-9]{13,18}\.js')
        rule, _ = one(r'/[a-z]{19}/')
        self.assertIsNotNone(rule)
        rule, _ = one(r'/[a-z]{20}/')
        self.assertIsNone(rule)

    def test_a_regular_expression_chromium_has_been_seen_to_refuse_is_dropped_and_counted(self):
        result = dnr.convert_list('x', [r'/ab[cd]+\/e/', r'||keep.example^'], refused=frozenset({r'ab[cd]+\/e'}))
        self.assertEqual([r['condition'].get('urlFilter') for r in result.rules], ['||keep.example^'])
        self.assertEqual(result.stats['drop:regex-refused-by-chromium'], 1)
        self.assertEqual(result.stats['kept:block'], 1)

    def test_the_options_of_a_regex_filter_are_not_cut_at_a_dollar_in_the_expression(self):
        pattern, options = dnr.split_options(r'/a$b/$script')
        self.assertEqual((pattern, options), (r'/a$b/', 'script'))

    def test_match_case(self):
        rule, _ = one('/Banner/$match-case')
        self.assertTrue(rule['condition']['isUrlFilterCaseSensitive'])   # Chromium reads it for a regexFilter too
        rule, _ = one('||t.example/Ad^$match-case')
        self.assertTrue(rule['condition']['isUrlFilterCaseSensitive'])

    def test_wildcards_at_the_edges_are_dropped_and_a_wildcard_after_a_host_anchor_is_refused(self):
        rule, _ = one('*banner*')
        self.assertEqual(rule['condition']['urlFilter'], 'banner')
        rule, _ = one('||*banner')
        self.assertEqual(rule['condition']['urlFilter'], '||banner')

    def test_badfilter_lines_switch_off_the_filter_they_name(self):
        result = dnr.convert_list('x', ['||a.example^$script', '||b.example^', '||a.example^$script,badfilter'])
        self.assertEqual([r['condition']['urlFilter'] for r in result.rules], ['||b.example^'])
        self.assertEqual(result.stats['drop:badfiltered'], 1)
        self.assertEqual(result.stats['drop:badfilter'], 1)

    def test_a_filter_with_no_address_that_names_sites_is_kept(self):
        rule, _ = one('$script,domain=news.example')
        self.assertEqual(rule['condition'], {'resourceTypes': ['script'], 'initiatorDomains': ['news.example']})

    def test_domains_are_lowercase_ascii(self):
        rule, _ = one('||t.example^$domain=Bücher.example|EXAMPLE.org')
        self.assertEqual(rule['condition']['initiatorDomains'], ['example.org', 'xn--bcher-kva.example'])


    def test_an_entity_domain_is_written_out_under_the_bounded_suffixes(self):
        rule, stats = one('@@/otBannerSdk.js$script,domain=a.example|vinted.*')
        initiators = rule['condition']['initiatorDomains']
        for name in ('a.example', 'vinted.fr', 'vinted.de', 'vinted.com', 'vinted.co.uk', 'vinted.com.br'):
            self.assertIn(name, initiators)
        self.assertNotIn('vinted.xyz', initiators)      # a suffix outside the set is not covered: the limit is documented in ENTITY_SUFFIXES
        self.assertEqual(len(initiators), 1 + len(dnr.ENTITY_SUFFIXES))
        self.assertEqual(stats['entity-domain-entries-expanded'], 1)
        self.assertEqual(stats['entity-domain-names-written'], len(dnr.ENTITY_SUFFIXES))

    def test_a_negated_entity_domain_is_excluded_under_the_same_suffixes(self):
        rule, _ = one('||t.example^$domain=~sony.*')
        self.assertNotIn('initiatorDomains', rule['condition'])
        self.assertIn('sony.de', rule['condition']['excludedInitiatorDomains'])
        self.assertIn('sony.co.jp', rule['condition']['excludedInitiatorDomains'])

    def test_a_filter_that_names_only_an_entity_is_kept(self):
        rule, stats = one('||c.evidon.com/sitenotice/$script,domain=shell.*')
        self.assertIn('shell.com', rule['condition']['initiatorDomains'])
        self.assertEqual(stats['drop:no-usable-domain'], 0)

    def test_the_other_domain_options_take_entities_too(self):
        rule, _ = one('||t.example^$to=cdn.*,denyallow=x.*')
        self.assertIn('cdn.com', rule['condition']['requestDomains'])
        self.assertIn('x.com', rule['condition']['excludedRequestDomains'])

    def test_a_regular_expression_domain_is_still_left_out_and_an_exception_that_loses_one_is_counted(self):
        rule, stats = one('@@||x.example^$script,domain=a.example|/b[a-z]+\\.example/')
        self.assertEqual(rule['condition']['initiatorDomains'], ['a.example'])
        self.assertEqual(stats['note:domain-entry-left-out'], 1)
        self.assertEqual(stats['warn:allow-filter-lost-a-domain-entry'], 1)
        _, block_stats = one('||x.example^$script,domain=a.example|/b[a-z]+\\.example/')
        self.assertEqual(block_stats['warn:allow-filter-lost-a-domain-entry'], 0)

    def test_an_exception_that_cannot_be_written_is_counted_with_its_reason(self):
        converted = dnr.convert_list('t', ['@@||a.example^$popup', '||b.example^$popup', '@@||c.example^', '@@||d.example^$csp=x'])
        self.assertEqual(converted.stats['warn:allow-filter-dropped'], 2)
        self.assertEqual(converted.stats['warn:allow-filter-dropped-for-popup-only'], 1)
        self.assertEqual(converted.stats['warn:allow-filter-dropped-for-option-csp'], 1)
        self.assertEqual(len(converted.rules), 1)       # only the exception that can be written


    def test_a_page_scope_exception_that_cannot_be_applied_is_counted_with_its_reason(self):
        converted = dnr.convert_list('t', ['@@||a.example/some/path$generichide', '@@$generichide,domain=b.example|c.example', '@@||d.example^$generichide', '@@||e.example^$elemhide',
                                           '@@||f.example^$specifichide', '@@||g.example^$specifichide,generichide'])
        stats = converted.stats
        self.assertEqual(stats['warn:allow-filter-dropped'], 3)
        self.assertEqual(stats['warn:allow-filter-dropped-for-page-exception-specifichide-has-no-dnr-equivalent'], 1)     # a bare host with only $specifichide: no rule, no hiding data
        self.assertEqual(stats['warn:allow-filter-dropped-for-page-exception-with-path'], 1)
        self.assertEqual(stats['warn:allow-filter-dropped-for-page-exception-with-domain-option-has-no-dnr-equivalent'], 1)
        data = converted.hiding.data()
        self.assertEqual(data['noGeneric'], ['d.example', 'g.example'])         # a bare host is applied, and is not counted as lost (g.example also says $specifichide)
        self.assertEqual(data['noHiding'], ['e.example'])
        self.assertEqual(converted.rules, [])                      # none of them is a network rule


class Merging(unittest.TestCase):
    def test_host_filters_that_differ_only_in_the_host_share_a_rule(self):
        rules, stats = merged('||b.example^', '||a.example^', '||c.example^$script')
        shapes = sorted((r['condition'].get('resourceTypes', []), r['condition']['requestDomains']) for r in rules)
        self.assertEqual(shapes, [([], ['a.example', 'b.example']), (['script'], ['c.example'])])
        self.assertEqual(stats['merged:host-filters'], 3)

    def test_rules_equal_but_for_the_initiators_share_the_union(self):
        rules, _ = merged('/ads/x.js$domain=a.com', '/ads/x.js$domain=b.com')
        self.assertEqual(len(rules), 1)
        self.assertEqual(rules[0]['condition']['initiatorDomains'], ['a.com', 'b.com'])

    def test_exact_duplicates_are_dropped(self):
        rules, stats = merged('||a.example/x^', '||a.example/x^')
        self.assertEqual(len(rules), 1)
        self.assertEqual(stats['merged:duplicates-dropped'], 1)

    def test_rules_that_differ_in_more_than_the_initiators_are_not_joined(self):
        rules, _ = merged('/ads/x.js$script,domain=a.com', '/ads/x.js$image,domain=b.com')
        self.assertEqual(sorted(r['condition']['initiatorDomains'][0] for r in rules), ['a.com', 'b.com'])

    def test_blocks_and_exceptions_are_never_merged_together(self):
        rules, _ = merged('||a.example^', '@@||b.example^')
        self.assertEqual(sorted(r['action']['type'] for r in rules), ['allow', 'block'])

    def test_a_case_sensitive_filter_is_not_merged(self):
        rules, _ = merged('||a.example^$match-case', '||b.example^$match-case')
        self.assertEqual(len(rules), 2)


class Hiding(unittest.TestCase):
    def convert(self, *lines):
        return dnr.convert_list('cookie-banners', list(lines)).hiding

    def test_generic_site_and_excepted_selectors(self):
        hiding = self.convert('##.cookie-banner', 'a.com,b.com###consent', '~c.com##.gdpr', 'a.com#@#.cookie-banner', 'x.com##div:has(> .x)')
        data = hiding.data()
        self.assertEqual(data['genericByToken'], {'.cookie-banner': ['.cookie-banner'], '.gdpr': ['.gdpr']})
        self.assertEqual(data['genericAlways'], [])
        self.assertEqual(data['sites'], {'a.com': ['#consent'], 'b.com': ['#consent'], 'x.com': ['div:has(> .x)']})
        self.assertEqual(data['exceptions'], {'a.com': ['.cookie-banner'], 'c.com': ['.gdpr']})

    def test_procedural_and_unsafe_selectors_and_scriptlets_are_dropped(self):
        hiding = self.convert('##div:has-text(cookie)', '##.a:xpath(//div)', '##.b:style(display:none)', '##.c{x:y}', 'a.com##+js(set, x, 1)', 'a.com#$#body{x:y}',
                              '##.ok', '##div:not(.x)')
        self.assertEqual(hiding.data()['genericByToken'], {'.ok': ['.ok']})
        self.assertEqual(hiding.data()['genericAlways'], ['div:not(.x)'])
        self.assertEqual(hiding.stats['drop:procedural-or-unsafe-selector'], 4)
        self.assertEqual(hiding.stats['drop:scriptlet'], 1)
        self.assertEqual(hiding.stats['drop:css-injection'], 1)

    def test_entity_domains_are_written_out_under_the_bounded_suffixes(self):
        hiding = self.convert('google.*##.a', 'a.com,google.*##.b', 'tesco.*#@#.c')
        sites = hiding.data()['sites']
        self.assertEqual(sites['a.com'], ['.b'])
        self.assertEqual(sites['google.de'], ['.a', '.b'])
        self.assertEqual(sites['google.co.uk'], ['.a', '.b'])
        self.assertNotIn('google.xyz', sites)
        self.assertEqual(hiding.data()['exceptions']['tesco.sk'], ['.c'])
        self.assertEqual(hiding.stats['entity-domain-entries-expanded'], 3)
        self.assertEqual(hiding.stats['drop:no-usable-domain'], 0)

    def test_a_hiding_exception_that_loses_a_domain_is_counted(self):
        hiding = self.convert('a.com,/x/#@#.c', '/x/#@#.d')
        self.assertEqual(hiding.stats['note:domain-entry-left-out'], 2)
        self.assertEqual(hiding.stats['warn:allow-filter-lost-a-domain-entry'], 2)
        self.assertEqual(hiding.stats['warn:allow-filter-dropped'], 1)       # the second had no domain left at all

    def test_a_generic_selector_is_indexed_by_the_id_or_class_its_element_must_have(self):
        for selector, token in (('#cookie-banner', '#cookie-banner'), ('div.cookie > .notice', '.notice'), ('.a:not(.b)', '.a'), ('a#x.y', '#x'),
                                ('body > div#Banner span.close', '.close'), ('.\u0441ookie', '.\u0441ookie'), ('div:is(.a, .b)', None), ('[class*=cookie]', None),
                                ('#\\5f CookieText', None), ('.\\31 abc', None), ('div:not(#a)', None), ('COOKIE-HEADER', None)):
            self.assertEqual(dnr.token_of(selector), token, selector)

    def test_a_selector_list_is_split_where_the_commas_are_outside_brackets(self):
        data = self.convert('##.a, .b:is(.c, .d), [x="1,2"]').data()
        self.assertEqual(sorted(data['genericByToken']), ['.a', '.b'])
        self.assertEqual(data['genericAlways'], ['[x="1,2"]', ])
        self.assertEqual(data['genericByToken']['.b'], ['.b:is(.c, .d)'])

    def test_page_exceptions_for_bare_hosts_only(self):
        result = dnr.convert_list('cookie-banners', ['@@||a.example^$generichide', '@@||b.example^$elemhide', '@@||c.example/path^$elemhide'])
        data = result.hiding.data()
        self.assertEqual(data['noGeneric'], ['a.example'])
        self.assertEqual(data['noHiding'], ['b.example'])
        self.assertEqual(result.stats['drop:page-exception-with-path'], 1)


class Ceiling(unittest.TestCase):
    def test_the_rules_of_all_lists_and_the_room_for_sites_must_fit_30000(self):
        self.assertEqual(dnr.check_ceiling({'ads': 20_000, 'trackers': 9_000, 'cookie-banners': 0}, 0), 29_000)
        with self.assertRaises(dnr.CeilingError):
            dnr.check_ceiling({'ads': 20_000, 'trackers': 9_001, 'cookie-banners': 0}, 0)

    def test_30001_rules_fail_even_with_no_room_kept(self):
        with self.assertRaises(dnr.CeilingError):
            dnr.check_ceiling({'ads': 30_001}, 0, reserve=0)
        self.assertEqual(dnr.check_ceiling({'ads': 30_000}, 0, reserve=0), 30_000)

    def test_the_regular_expressions_of_the_lists_and_of_the_sites_together_fit_1000(self):
        # every per-site rule is a regular expression and the list of sites holds 500: the lists may hold 500, not 1,000
        self.assertEqual(dnr.SITE_REGEX_RESERVE, 500)
        with self.assertRaises(dnr.CeilingError):
            dnr.check_ceiling({'ads': 10}, 501)
        self.assertEqual(dnr.check_ceiling({'ads': 10}, 500), 10)
        with self.assertRaises(dnr.CeilingError):
            dnr.check_ceiling({'ads': 10}, 1_001, site_regex_reserve=0)
        self.assertEqual(dnr.check_ceiling({'ads': 10}, 1_000, site_regex_reserve=0), 10)

    def test_the_entity_expansion_has_a_bound(self):
        self.assertEqual(dnr.check_ceiling({'ads': 10}, 0, entity_names=dnr.MAX_ENTITY_NAMES), 10)
        with self.assertRaises(dnr.CeilingError):
            dnr.check_ceiling({'ads': 10}, 0, entity_names=dnr.MAX_ENTITY_NAMES + 1)

    def test_a_list_cannot_outgrow_its_range_of_ids(self):
        with self.assertRaises(dnr.CeilingError):
            dnr.check_ceiling({'ads': 100_000}, 0, limit=1_000_000)

    def test_the_command_line_fails_and_writes_nothing_above_a_ceiling(self):
        with tempfile.TemporaryDirectory() as out:
            run = subprocess.run([sys.executable, '-I', str(root / 'tools/filter_lists_dnr.py'), '--out', out, '--limit', '10000'], capture_output=True, text=True)
            self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
            self.assertIn('over the ceiling of 10000', run.stderr)
            self.assertEqual(os.listdir(out), [])

    def test_ids_come_from_each_lists_own_range(self):
        rules = dnr.numbered('trackers', [{'action': {'type': 'block'}, 'condition': {'urlFilter': 'b'}, 'priority': 1},
                                          {'action': {'type': 'block'}, 'condition': {'urlFilter': 'a'}, 'priority': 1}])
        self.assertEqual([r['id'] for r in rules], [100_001, 100_002])
        self.assertEqual([r['condition']['urlFilter'] for r in rules], ['a', 'b'])
        self.assertLess(max(dnr.ID_BASE.values()) + 99_999, dnr.SITE_ID_BASE)


class RealLists(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files, cls.report = dnr.build(SOURCES, PHONE, refused=dnr.read_refused(root / 'chromium/crescent/content_blocking/regex-refused.txt'))

    def rules(self, name):
        return json.loads(self.files[f'rules-{name}.json'])

    def test_the_output_is_the_same_twice(self):
        again, _ = dnr.build(SOURCES, PHONE, refused=dnr.read_refused(root / 'chromium/crescent/content_blocking/regex-refused.txt'))
        self.assertEqual(self.files, again)

    def test_the_two_shipped_exceptions_with_a_wildcard_suffix_keep_their_domain(self):
        """`@@/otBannerSdk.js$domain=...|vinted.*` and `@@||usercentrics.eu^...|zalando.*` once lost the wildcard entry, so a block rule won on vinted.fr and zalando.de."""
        rules = self.rules('cookie-banners')
        banner = 'https://cdn.cookielaw.org/scripttemplates/otBannerSdk.js'
        loader = 'https://web.cmp.usercentrics.eu/ui/loader.js'
        for url, allowed, control in ((banner, ('www.vinted.fr', 'www.vinted.co.uk', 'www.sony.de', 'a.vinted.pl'), 'www.unrelated.example'),
                                      (loader, ('www.zalando.de', 'www.zalando.fr', 'www.zalando.co.uk'), 'www.unrelated.example')):
            self.assertEqual(decision(rules, {'url': url, 'type': 'script', 'initiator': control}), 'block', f'{control}: the block rule still stands where no exception is')
            for initiator in allowed:
                self.assertEqual(decision(rules, {'url': url, 'type': 'script', 'initiator': initiator}), 'allow', f'{initiator} on {url}')
        # the documented limit: a suffix outside ENTITY_SUFFIXES is not covered
        self.assertNotIn('xyz', dnr.ENTITY_SUFFIXES)
        self.assertEqual(decision(rules, {'url': loader, 'type': 'script', 'initiator': 'www.zalando.xyz'}), 'block')

    def test_gmail_can_save_what_was_done_to_a_mail(self):
        """EasyList's `||mail-ads.google.com^` stops a request Gmail needs before it sends any change: deleted mail came back (crescent-exceptions.txt)."""
        # (Chromium asks all three lists together: they are one extension's rules)
        rules = [rule for name in dnr.LIST_NAMES for rule in self.rules(name)]
        ask = lambda url, kind='xmlhttprequest', initiator='mail.google.com': decision(rules, {'url': url, 'type': kind, 'initiator': initiator})
        for account in ('0', '1', '12'):
            self.assertEqual(ask(f'https://mail-ads.google.com/mail/u/{account}/adsfe/main_jspb?rt=r&client=25&pt=ji'), 'allow')
        self.assertEqual(ask('https://mail-ads.google.com/mail/u/0/adsfe/main_jspb'), 'allow')
        # Nothing else is let through: not that request of another site's page, no other address and no other kind of request.
        self.assertEqual(ask('https://mail-ads.google.com/mail/u/0/adsfe/main_jspb', initiator='www.unrelated.example'), 'block')
        self.assertEqual(ask('https://mail-ads.google.com/mail/u/0/adsfe/main_jspb', kind='script'), 'block')
        self.assertEqual(ask('https://mail-ads.google.com/mail/u/0/other'), 'block')

    def test_the_report_counts_the_entity_names_and_every_exception_that_was_dropped(self):
        entity = self.report['entityDomains']
        self.assertEqual(entity['suffixes'], list(dnr.ENTITY_SUFFIXES))
        self.assertGreater(entity['namesWritten'], 0)
        self.assertLessEqual(entity['namesWritten'], dnr.MAX_ENTITY_NAMES)
        self.assertGreaterEqual(self.report['lists']['cookie-banners']['stats']['entity-domain-entries-expanded'], 5)
        self.assertEqual(self.report['lists']['cookie-banners']['hiding']['stats']['entity-domain-entries-expanded'], 33)
        # nothing is dropped without a count, and each dropped exception has its reason beside it
        for name, item in self.report['lists'].items():
            stats = item['stats']
            reasons = sum(v for k, v in stats.items() if k.startswith('warn:allow-filter-dropped-for-'))
            self.assertEqual(stats.get('warn:allow-filter-dropped', 0), reasons, name)
        self.assertEqual(self.report['lists']['cookie-banners']['stats'].get('warn:allow-filter-dropped', 0), 0)
        self.assertEqual(self.report['ceiling']['regexKeptForSites'], 500)
        self.assertGreaterEqual(self.report['ceiling']['regexFree'], 0)

    def test_the_committed_files_are_what_the_sources_convert_to(self):
        result = subprocess.run([sys.executable, '-I', str(root / 'tools/filter_lists_dnr.py'), '--check'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_the_total_is_under_the_ceiling_and_only_safe_rules_are_written(self):
        total = sum(len(self.rules(n)) for n in dnr.LIST_NAMES)
        self.assertLessEqual(total + dnr.SITE_RESERVE, dnr.MAX_DYNAMIC_RULES)
        self.assertEqual(total, self.report['totalRules'])
        for name in dnr.LIST_NAMES:
            for rule in self.rules(name):
                self.assertIn(rule['action']['type'], ('block', 'allow', 'allowAllRequests'))
        regex = sum('regexFilter' in r['condition'] for n in dnr.LIST_NAMES for r in self.rules(n))
        self.assertLessEqual(regex, dnr.MAX_REGEX_RULES)

    def test_every_regular_expression_chromium_refuses_is_dropped_and_each_listed_one_is_still_in_the_lists(self):
        refused = dnr.read_refused(root / 'chromium/crescent/content_blocking/regex-refused.txt')
        self.assertGreaterEqual(len(refused), 3)
        written = {r['condition'].get('regexFilter') for n in dnr.LIST_NAMES for r in self.rules(n)}
        self.assertEqual(refused & written, set(), 'a refused expression is still in a ruleset')
        dropped = sum(item['stats'].get('drop:regex-refused-by-chromium', 0) for item in self.report['lists'].values())
        self.assertEqual(dropped, len(refused), 'each listed expression must be one the lists produce (or the file has gone stale)')

    def test_ids_are_unique_and_inside_each_lists_range(self):
        seen = set()
        for name in dnr.LIST_NAMES:
            for rule in self.rules(name):
                self.assertTrue(dnr.ID_BASE[name] <= rule['id'] < dnr.ID_BASE[name] + 100_000, rule['id'])
                self.assertNotIn(rule['id'], seen)
                seen.add(rule['id'])

    def test_every_rule_is_something_chromium_accepts(self):
        for name in dnr.LIST_NAMES:
            for rule in self.rules(name):
                c = rule['condition']
                self.assertFalse('urlFilter' in c and 'regexFilter' in c)
                self.assertTrue(c.get('urlFilter', 'x') != '' and c.get('urlFilter', 'x').isascii())
                self.assertFalse(c.get('urlFilter', '').startswith('||*'))
                for key in ('requestDomains', 'initiatorDomains', 'excludedInitiatorDomains', 'excludedRequestDomains'):
                    self.assertTrue(c.get(key, ['x']), key)
                    for domain in c.get(key, []):
                        self.assertTrue(domain.isascii() and domain == domain.lower(), domain)
                if rule['action']['type'] == 'allowAllRequests':
                    self.assertTrue(set(c['resourceTypes']) <= {'main_frame', 'sub_frame'})
                if 'resourceTypes' in c:
                    self.assertTrue(set(c['resourceTypes']) <= set(dnr.RESOURCE_TYPES))
                self.assertFalse({'resourceTypes', 'excludedResourceTypes'} <= set(c))

    def test_the_manifest_is_the_bundled_shape_of_the_list_channel_plan(self):
        manifest = json.loads(self.files['lists-manifest.json'])
        self.assertEqual((manifest['format'], manifest['type'], manifest['schemaVersion']), ('chromium-dnr-1', 'crescent-filter-lists', 1))
        self.assertIsInstance(manifest['sequence'], int)
        self.assertGreaterEqual(manifest['sequence'], 1)
        by_file = {entry['file']: entry for entry in manifest['lists']}
        self.assertEqual(sorted(by_file), ['hiding-cookie-banners.json', 'rules-ads.json', 'rules-cookie-banners.json', 'rules-trackers.json'])
        import hashlib
        for name, entry in by_file.items():
            self.assertEqual(entry['sha256'], hashlib.sha256(self.files[name]).hexdigest())
            self.assertEqual(entry['size'], len(self.files[name]))
            self.assertEqual(entry['sources'][0]['licence'], 'CC-BY-SA-4.0')
        self.assertEqual(sum(e['ruleCount'] for n, e in by_file.items() if n.startswith('rules-')), self.report['totalRules'])

    def test_the_command_line_writes_the_licence_and_the_notice_beside_the_data(self):
        with tempfile.TemporaryDirectory() as out:
            run = subprocess.run([sys.executable, '-I', str(root / 'tools/filter_lists_dnr.py'), '--out', out], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            names = sorted(os.listdir(out))
            self.assertEqual(names, ['LICENSE.txt', 'NOTICE.txt', 'conversion-report.json', 'hiding-cookie-banners.json', 'lists-manifest.json',
                                     'rules-ads.json', 'rules-cookie-banners.json', 'rules-trackers.json'])
            self.assertEqual((Path(out) / 'LICENSE.txt').read_bytes(), (PHONE / 'LICENSE.txt').read_bytes())
            self.assertIn(b'The EasyList authors (https://easylist.to/)', (Path(out) / 'NOTICE.txt').read_bytes())

    def test_the_licence_and_the_notice_with_the_credit_travel_with_the_data(self):
        notice = (root / 'chromium/crescent/content_blocking/extension/NOTICE.txt').read_text()
        self.assertIn('The EasyList authors (https://easylist.to/)', notice)
        self.assertIn('CC BY-SA 4.0', notice)
        self.assertNotIn('WebKit', notice)
        licence = (root / 'chromium/crescent/content_blocking/extension/LICENSE.txt').read_text()
        self.assertTrue(licence.startswith('Attribution-ShareAlike 4.0 International'))

    def test_merging_does_not_change_what_the_rules_do(self):
        """The same requests, asked of the unmerged and the merged rules of each real list, get the same answer (the check the measurement made in the browser)."""
        sources = json.loads((SOURCES / 'sources.json').read_text())
        own = dnr.convert_list('own', [])
        for entry in sources['lists']:
            name = entry['name']
            lines = (SOURCES / 'sources' / f'{name}.txt').read_text(encoding='utf-8').splitlines()
            lines = lines[::3] if name != 'cookie-banners' else lines      # every third line: the same code path, in seconds
            converted = dnr.convert_list(name, lines)
            plain = converted.rules + own.rules
            stats = collections.Counter()
            merged_rules = dnr.merge([json.loads(json.dumps(r)) for r in plain], stats)
            self.assertLess(len(merged_rules), len(plain))
            requests = self.requests_from(plain)
            self.assertGreater(len(requests), 500)
            plain_numbered = [{**r, 'id': i} for i, r in enumerate(plain)]
            merged_numbered = [{**r, 'id': i} for i, r in enumerate(merged_rules)]
            plain_index, merged_index = Index(plain_numbered), Index(merged_numbered)
            different = [r for r in requests if decision(plain_numbered, r, plain_index) != decision(merged_numbered, r, merged_index)]
            self.assertEqual(different[:3], [], f'{name}: {len(different)} of {len(requests)} requests differ')

    @staticmethod
    def requests_from(rules):
        """Requests made up from the rules: a URL each rule would match, on its own host and on a neighbour that must not match."""
        requests = []
        step = max(1, len(rules) // 400)
        for index, rule in enumerate(rules):
            if index % step:
                continue
            c = rule['condition']
            host = (c.get('requestDomains') or [None])[0]
            url_filter = c.get('urlFilter')
            if host is None and url_filter:
                match = re.match(r'^\|\|([a-z0-9_.-]+)', url_filter)
                host = match.group(1) if match else 'example.net'
            if host is None:
                continue
            path = re.sub(r'[|^*]', '', (url_filter or '')[len('||' + host):] if url_filter and url_filter.startswith('||') else '') or '/x'
            if not path.startswith('/'):
                path = '/' + path
            types = c.get('resourceTypes') or ['script', 'image']
            initiator = (c.get('initiatorDomains') or ['page.example'])[0]
            for kind in types[:1]:
                for target in (host, 'sub.' + host, 'not' + host):
                    requests.append({'url': f'https://{target}{path}', 'type': kind, 'initiator': initiator})
                    requests.append({'url': f'https://{target}{path}', 'type': kind, 'initiator': host})
        return requests


if __name__ == '__main__':
    unittest.main(verbosity=1)
