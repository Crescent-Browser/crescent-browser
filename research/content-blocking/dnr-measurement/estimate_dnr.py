#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Estimate how many declarativeNetRequest rules a faithful conversion of the shared lists needs (research, not product code).

  python3 -I estimate_dnr.py <folder with ads.txt, trackers.txt, cookie-banners.txt> <out folder> [--own crescent-exceptions.txt]

It converts the network filters of each list twice and writes both as rule files for the browser to check:
  <list>.naive.json    one rule per filter (as the phone's WebKit converter does)
  <list>.merged.json   filters that differ only in their host (`||host^`) share one rule with `requestDomains`, and filters that
                       differ only in `domain=` share one rule with the union of the initiator domains; duplicates dropped
Element hiding (`##`) has no declarativeNetRequest form (a content script does it), so it is only counted. Counts go to
<out folder>/counts.json. The converted files are CC BY-SA data made from the lists: keep them out of the repository.
"""
import collections
import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[3] / 'ios' / 'Tools' / 'blocklists'))
import convert as phone  # noqa: E402  (the phone's converter, for its cosmetic-filter syntax)

LISTS = ['ads', 'trackers', 'cookie-banners']
TYPES = {'script': 'script', 'image': 'image', 'stylesheet': 'stylesheet', 'css': 'stylesheet', 'font': 'font', 'media': 'media',
         'xmlhttprequest': 'xmlhttprequest', 'xhr': 'xmlhttprequest', 'ping': 'ping', 'websocket': 'websocket', 'other': 'other',
         'object': 'object', 'object-subrequest': 'object', 'subdocument': 'sub_frame', 'frame': 'sub_frame', 'document': 'main_frame',
         'doc': 'main_frame'}
ALL = ['main_frame', 'sub_frame', 'stylesheet', 'script', 'image', 'font', 'object', 'xmlhttprequest', 'ping', 'csp_report', 'media',
       'websocket', 'webtransport', 'webbundle', 'other']
COSMETIC_SCOPE = {'elemhide', 'ehide', 'generichide', 'ghide', 'specifichide', 'shide'}
UNSUPPORTED = {'header', 'permissions', 'rewrite', 'replace', 'cname', 'webrtc', 'genericblock', 'sitekey', 'inline-script', 'inline-font',
               'content', 'jsinject', 'extension', 'stealth', 'strict1p', 'strict3p', 'urltransform', 'uritransform', 'urlskip', 'empty', 'mp4'}
HOSTNAME = re.compile(r'^\|\|([a-z0-9_-]+(?:\.[a-z0-9_-]+)+)\^$')
REGEX_BAD = re.compile(r'\(\?[=!<]|\\[1-9]')


def split_options(body):
    if body.startswith('/'):
        end = body.rfind('/')
        if end > 0 and (end == len(body) - 1):
            return body, ''
        if end > 0 and body[end + 1:end + 2] == '$':
            return body[:end + 1], body[end + 2:]
    index = body.rfind('$')
    if index < 0 or body[index:].startswith('$/'):
        return body, ''
    return body[:index], body[index + 1:]


def domains(value, separator='|'):
    included, excluded, entity = [], [], 0
    for item in value.split(separator):
        negated = item.startswith('~')
        item = item.lstrip('~').strip().lower()
        if not item:
            continue
        if '*' in item or item.startswith('/'):
            entity += 1
            continue
        if not item.isascii():
            try:
                item = item.encode('idna').decode()
            except UnicodeError:
                entity += 1
                continue
        (excluded if negated else included).append(item)
    return sorted(set(included)), sorted(set(excluded)), entity


def convert_network(line, stats):
    """One network filter -> (rule without id, or None), counting why."""
    exception = line.startswith('@@')
    body = line[2:] if exception else line
    pattern, option_text = split_options(body)
    options = []
    for option in filter(None, option_text.split(',')):
        key, _, value = option.partition('=')
        options.append((key.strip().lower(), value))
    keys = {k.lstrip('~') for k, _ in options}
    if keys & UNSUPPORTED:
        stats['drop:option-' + sorted(keys & UNSUPPORTED)[0]] += 1
        return None
    if keys & COSMETIC_SCOPE:
        stats['not-dnr:cosmetic-scope-exception'] += 1
        return None
    condition, action, priority = {}, {'type': 'block'}, 1
    types, negated = [], []
    popup = False
    for key, value in options:
        base, negative = key.lstrip('~'), key.startswith('~')
        if base in TYPES:
            (negated if negative else types).append(TYPES[base])
        elif base == 'popup':
            popup = not negative
        elif base == 'all':
            types.extend(ALL)
        elif base in ('third-party', '3p'):
            condition['domainType'] = 'firstParty' if negative else 'thirdParty'
        elif base in ('first-party', '1p'):
            condition['domainType'] = 'thirdParty' if negative else 'firstParty'
        elif base in ('domain', 'from', 'to', 'denyallow'):
            included, excluded, dropped = domains(value)
            if dropped:
                stats['note:entity-or-regex-domain-entry-dropped'] += 1
            if base in ('domain', 'from'):
                if not included and dropped and not excluded:
                    stats['drop:only-entity-domains'] += 1
                    return None
                if included:
                    condition['initiatorDomains'] = included
                if excluded:
                    condition['excludedInitiatorDomains'] = excluded
            elif base == 'to':
                if included:
                    condition['requestDomains'] = included
                if excluded:
                    condition['excludedRequestDomains'] = excluded
            else:
                condition['excludedRequestDomains'] = included
        elif base == 'method':
            methods = [m for m in value.lower().split('|') if not m.startswith('~')]
            if methods:
                condition['requestMethods'] = methods
        elif base == 'important':
            priority = 3
        elif base == 'match-case':
            condition['isUrlFilterCaseSensitive'] = True
        elif base in ('redirect', 'redirect-rule'):
            if base == 'redirect-rule' or exception:
                stats['drop:redirect-rule-or-exception'] += 1
                return None
            stats['note:redirect-written-as-block'] += 1
        elif base == 'removeparam':
            if exception or not value or value.startswith(('/', '~')):
                stats['drop:removeparam-form'] += 1
                return None
            action = {'type': 'redirect', 'redirect': {'transform': {'queryTransform': {'removeParams': [value]}}}}
        elif base == 'csp':
            if exception or not value:
                stats['drop:csp-exception'] += 1
                return None
            action = {'type': 'modifyHeaders', 'responseHeaders': [{'header': 'content-security-policy', 'operation': 'append', 'value': value}]}
        elif base == 'badfilter':
            pass
        else:
            stats['drop:unknown-option-' + base] += 1
            return None
    if popup and not types:
        stats['drop:popup-only'] += 1
        return None
    document_exception = exception and 'main_frame' in types
    if exception:
        action = {'type': 'allow'}
        priority = 2 if priority == 1 else priority
    if document_exception:
        action, priority = {'type': 'allowAllRequests'}, 4
        types = ['main_frame', 'sub_frame']
        negated = []
    if action['type'] == 'modifyHeaders' and not types:
        types = ['main_frame', 'sub_frame']
    if types:
        chosen = sorted(set(types) - set(negated))
        if not chosen:
            stats['drop:no-types-left'] += 1
            return None
        condition['resourceTypes'] = chosen
    elif negated:
        condition['excludedResourceTypes'] = sorted(set(negated) | {'main_frame'})
    if len(pattern) > 2 and pattern.startswith('/') and pattern.endswith('/'):
        regex = pattern[1:-1]
        if not regex.isascii() or REGEX_BAD.search(regex):
            stats['drop:regex-unsupported'] += 1
            return None
        condition['regexFilter'] = regex
    else:
        if not pattern.isascii():
            stats['drop:non-ascii-pattern'] += 1
            return None
        filter_text = pattern
        while filter_text.startswith('*'):
            filter_text = filter_text[1:]
        if filter_text.startswith('||*'):
            filter_text = filter_text[2:].lstrip('*')
        if filter_text.endswith('*') and not filter_text.endswith('|*'):
            filter_text = filter_text.rstrip('*')
        if filter_text and filter_text not in ('|', '||'):
            condition['urlFilter'] = filter_text
        elif not (condition.get('initiatorDomains') or condition.get('requestDomains') or condition.get('resourceTypes') or condition.get('domainType')):
            stats['drop:too-broad'] += 1
            return None
        elif action['type'] == 'block' and not condition.get('initiatorDomains') and not condition.get('requestDomains'):
            stats['drop:too-broad'] += 1
            return None
    stats['kept:' + action['type']] += 1
    return {'priority': priority, 'action': action, 'condition': condition}


def key_of(rule, without=()):
    condition = {k: v for k, v in rule['condition'].items() if k not in without}
    return json.dumps([rule['priority'], rule['action'], condition], sort_keys=True)


def merge(rules, stats):
    seen, unique = set(), []
    for rule in rules:
        k = key_of(rule)
        if k not in seen:
            seen.add(k)
            unique.append(rule)
    stats['merged:duplicates'] = len(rules) - len(unique)
    # 1. Hosts: `||host^` with otherwise equal conditions share one rule.
    groups, rest = collections.OrderedDict(), []
    for rule in unique:
        url = rule['condition'].get('urlFilter', '')
        match = HOSTNAME.match(url.lower())
        if match and 'requestDomains' not in rule['condition'] and not rule['condition'].get('isUrlFilterCaseSensitive'):
            k = key_of(rule, ('urlFilter',))
            if k not in groups:
                condition = {c: v for c, v in rule['condition'].items() if c != 'urlFilter'}
                groups[k] = {'priority': rule['priority'], 'action': rule['action'], 'condition': {**condition, 'requestDomains': []}}
            groups[k]['condition']['requestDomains'].append(match.group(1))
        else:
            rest.append(rule)
    stats['merged:host-filters'] = sum(len(g['condition']['requestDomains']) for g in groups.values())
    stats['merged:host-rules'] = len(groups)
    # 2. Initiators: equal rules but for `initiatorDomains` share one rule with all of them.
    joined, out = collections.OrderedDict(), []
    for rule in list(groups.values()) + rest:
        if 'initiatorDomains' in rule['condition']:
            k = key_of(rule, ('initiatorDomains',))
            if k in joined:
                joined[k]['condition']['initiatorDomains'] = sorted(set(joined[k]['condition']['initiatorDomains']) | set(rule['condition']['initiatorDomains']))
                continue
            joined[k] = rule
        out.append(rule)
    for rule in out:
        if 'requestDomains' in rule['condition']:
            rule['condition']['requestDomains'] = sorted(set(rule['condition']['requestDomains']))
    return out


def convert_list(lines):
    stats = collections.Counter()
    cosmetic_selectors = collections.Counter()
    badfiltered = {re.sub(r',badfilter|\$badfilter', '', l.strip()) for l in lines if 'badfilter' in l}
    rules = []
    for raw in lines:
        line = raw.strip()
        if not line or line.startswith('!') or line.startswith('['):
            stats['comment'] += 1
            continue
        match = phone.COSMETIC.match(line)
        if match and not (line.startswith('/') and '#' not in line.split('$')[0]):
            domain, separator, selector = match.groups()
            if separator in ('##+js', '#@#+js', '#%#', '#@%#'):
                stats['not-dnr:scriptlet'] += 1
            elif separator == '##' and not domain:
                stats['not-dnr:hide-generic'] += 1
                cosmetic_selectors['generic'] += len(selector)
            elif separator == '##':
                stats['not-dnr:hide-per-site'] += 1
                cosmetic_selectors['per-site'] += len(selector) + len(domain)
            elif separator == '#@#':
                stats['not-dnr:hide-exception'] += 1
            else:
                stats['not-dnr:other-cosmetic'] += 1
            continue
        stats['network'] += 1
        if 'badfilter' in line or line in badfiltered:
            stats['drop:badfilter'] += 1
            continue
        rule = convert_network(line, stats)
        if rule:
            rules.append(rule)
    return rules, stats, cosmetic_selectors


def numbered(rules):
    return [{'id': i, **rule} for i, rule in enumerate(rules, 1)]


def main(argv):
    source, out = pathlib.Path(argv[1]), pathlib.Path(argv[2])
    own = pathlib.Path(argv[argv.index('--own') + 1]).read_text().splitlines() if '--own' in argv else []
    own_rules = convert_list(own)[0]
    out.mkdir(parents=True, exist_ok=True)
    counts = {}
    for name in LISTS:
        rules, stats, selectors = convert_list((source / f'{name}.txt').read_text(encoding='utf-8').splitlines())
        rules += own_rules
        merged = merge(rules, stats)
        naive_data = json.dumps(numbered(rules), separators=(',', ':'))
        merged_data = json.dumps(numbered(merged), separators=(',', ':'))
        (out / f'{name}.naive.json').write_text(naive_data)
        (out / f'{name}.merged.json').write_text(merged_data)
        shape = lambda rs: {'rules': len(rs), 'regex': sum('regexFilter' in r['condition'] for r in rs),
                            'unsafe': sum(r['action']['type'] in ('redirect', 'modifyHeaders') for r in rs),
                            'requestDomainsEntries': sum(len(r['condition'].get('requestDomains', [])) for r in rs)}
        counts[name] = {'naive': {**shape(rules), 'bytes': len(naive_data)}, 'merged': {**shape(merged), 'bytes': len(merged_data)},
                        'cosmeticSelectorBytes': dict(selectors), 'stats': dict(sorted(stats.items()))}
    total = {kind: {field: sum(counts[n][kind][field] for n in LISTS) for field in counts[LISTS[0]][kind]} for kind in ('naive', 'merged')}
    counts['total'] = total
    (out / 'counts.json').write_text(json.dumps(counts, indent=2, sort_keys=True) + '\n')
    print(json.dumps(counts, indent=1, sort_keys=True))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
