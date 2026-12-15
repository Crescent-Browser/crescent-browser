#!/usr/bin/env python3
"""Normalize the current-Arc-shape fixture and check what each Profile gets.

Uses only the synthetic fixture in fixtures/import/arc-current-snapshot.json.
"""
import copy
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / '.cache/chromium/src/out/Crescent/browser_import_smoke'
FIXTURE = ROOT / 'fixtures/import/arc-current-snapshot.json'


def normalize(snapshot):
    with tempfile.NamedTemporaryFile('w', suffix='.json', delete=False) as f:
        json.dump(snapshot, f)
        path = f.name
    out = subprocess.run([str(BINARY), path, '--dump'], capture_output=True,
                         text=True, timeout=60, check=True).stdout
    Path(path).unlink()
    return json.loads(out)


def organize(snapshot):
    with tempfile.NamedTemporaryFile('w', suffix='.json', delete=False) as f:
        json.dump(snapshot, f)
        path = f.name
    out = subprocess.run([str(BINARY), path, '--organization'], capture_output=True,
                         text=True, timeout=60, check=True).stdout
    Path(path).unlink()
    return json.loads(out)


def add_item(pairs, items, key, parent, data, title=None):
    record = {'id': key, 'data': data, 'childrenIds': [], 'parentID': parent, 'title': title,
              'createdAt': 0, 'isUnread': False, 'originatingDevice': 'fixture'}
    items.extend([key, record])
    pairs[key] = record
    if parent:
        pairs[parent]['childrenIds'].append(key)


def tab(url, title):
    return {'tab': {'savedURL': url, 'savedMuteStatus': 'allowed', 'savedTitle': title}}


def by_key(profile):
    return {n['source_key']: n for n in profile['nodes']}


def main():
    snapshot = json.loads(FIXTURE.read_text())
    doc = normalize(snapshot)
    profiles = {p['source_profile']: p for p in doc['profiles']}
    assert set(profiles) == {'Default', 'Profile 1'}, profiles.keys()
    default, work = profiles['Default'], profiles['Profile 1']
    assert default['name'] == 'Personal' and work['name'] == 'Work'

    spaces = {s['name']: s for s in default['spaces']}
    assert list(spaces) == ['Alpha', 'Beta'], list(spaces)
    assert spaces['Alpha']['icon'] == '🚀'
    assert spaces['Alpha']['color'] == '#336699' and spaces['Alpha']['color2'] == '#E6801A'
    assert spaces['Beta']['icon'] == '🗂️' and 'color' not in spaces['Beta']
    assert work['spaces'][0]['icon'] == '⚾' and work['spaces'][0]['color'] == '#1A994D'

    # Each Arc Space keeps its look, as an Afterglow look of its own: its colours (top, bottom),
    # light or dark, and its noise as grain. The look is marked as writing every value out, so the
    # browser lets go of those that are Afterglow's own.
    work_spaces = {s['name']: s for s in work['spaces']}
    assert list(work_spaces) == ['Gamma', 'Dawn', 'Dusk'], list(work_spaces)
    assert spaces['Alpha']['look'] == {'theme': 'afterglow', 'custom1': '#336699', 'custom2': '#e6801a',
                                       'scheme': 'dark'}, spaces['Alpha']['look']
    assert spaces['Alpha']['old_theme_defaults'] == 1
    assert 'look' not in spaces['Beta'] and 'old_theme_defaults' not in spaces['Beta']
    assert work_spaces['Gamma']['look'] == {'theme': 'afterglow', 'custom1': '#1a994d', 'custom2': '#1a4d99',
                                            'scheme': 'dark'}, work_spaces['Gamma']['look']
    # A light pastel gradient with no noise.
    dawn = work_spaces['Dawn']
    assert dawn['icon'] == '☀️' and dawn['color'] == '#F5D9CC' and dawn['color2'] == '#D9E0F7', dawn
    assert dawn['look'] == {'theme': 'afterglow', 'custom1': '#f5d9cc', 'custom2': '#d9e0f7',
                            'scheme': 'light', 'grain': 0}, dawn['look']
    # One dark colour with noise: Afterglow with one colour.
    dusk = work_spaces['Dusk']
    assert dusk['icon'] == '🌙' and dusk['color'] == '#733399' and 'color2' not in dusk, dusk
    assert dusk['look'] == {'theme': 'afterglow', 'custom1': '#733399', 'scheme': 'dark', 'grain': 10}, dusk['look']

    nodes = by_key(default)
    # Object-kind roots are read (the old parser dropped every one of them).
    assert nodes['t-docs']['category'] == 'saved'
    assert nodes['t-docs']['title'] == 'My docs' and nodes['t-docs']['custom_name'] == 'My docs'
    assert nodes['t-paper']['title'] == 'example.org', nodes['t-paper']['title']
    assert 'custom_name' not in nodes['t-deep']
    # Nesting: Research > Deep dive > Deep page.
    assert nodes['t-deep']['parent_id'] == nodes['f-nested']['id']
    assert nodes['f-nested']['parent_id'] == nodes['f-research']['id']
    assert nodes['s-compare']['kind'] == 'split'
    assert nodes['t-left']['parent_id'] == nodes['s-compare']['id']
    # A pinned pair of pages at the top of a Space stays a split view, so the
    # review has nothing to say about it (port plan U10 gate).
    assert nodes['s-compare']['category'] != 'today'
    assert not any(i['reason'] == 'split-view-imported-as-folder' and i['source_key'] == 's-compare'
                   for i in default['issues']), default['issues']
    assert nodes['t-today']['category'] == 'today'
    assert nodes['t-b2']['openable'] is False
    assert 'e-board' not in nodes and 't-d1' not in nodes
    favorites = [n for n in default['nodes'] if n['category'] == 'favorite']
    assert [n['source_key'] for n in favorites] == ['t-fav1', 't-fav2']
    assert [n['source_key'] for n in work['nodes'] if n['category'] == 'favorite'] == ['t-fav3']
    reasons = {i['reason'] for i in default['issues']}
    assert {'arc-easel-not-supported', 'arc-space-profile-missing',
            'unsupported-url-retained-inert'} <= reasons, reasons

    # Identity: moving a pin to another Space keeps its id (no duplicates).
    moved = copy.deepcopy(snapshot)
    items = moved['arc']['sidebar']['containers'][1]['items']
    pairs = {items[i]: items[i + 1] for i in range(0, len(items), 2)}
    pairs['a-pinned']['childrenIds'].remove('t-docs')
    pairs['b-pinned']['childrenIds'].append('t-docs')
    again = {p['source_profile']: p for p in normalize(moved)['profiles']}
    moved_nodes = by_key(again['Default'])
    assert moved_nodes['t-docs']['id'] == nodes['t-docs']['id']
    assert moved_nodes['t-docs']['space_id'] == spaces['Beta']['id']

    # Native organization and pin creation order.
    org = {o['source_profile']: o for o in organize(snapshot)}['Default']
    assert [s['name'] for s in org['registry']['spaces']] == ['Alpha', 'Beta']
    assert org['registry']['spaces'][0]['icon'] == '🚀' and org['registry']['spaces'][0]['color'] == '#336699'
    assert org['profile_icon'] == '🚀' and org['profile_color'] == '#336699'
    # The Spaces made keep their looks; what is Afterglow's own (none here) would go.
    assert org['registry']['spaces'][0]['look'] == spaces['Alpha']['look'], org['registry']['spaces'][0]
    assert 'look' not in org['registry']['spaces'][1]
    work_org = {o['source_profile']: o for o in organize(snapshot)}['Profile 1']
    made = {s['name']: s for s in work_org['registry']['spaces']}
    assert made['Dawn']['look'] == dawn['look'] and made['Dusk']['look'] == dusk['look'], made
    # Noise of 0.2 is Afterglow's own grain (20): the Space follows the theme's grain.
    noisy = copy.deepcopy(snapshot)
    noisy_spaces = noisy['arc']['sidebar']['containers'][1]['spaces']
    noisy_dusk = noisy_spaces[noisy_spaces.index('space-f') + 1]
    noisy_dusk['customInfo']['windowTheme']['background']['single']['_0']['style']['color']['_0'][
        'blendedSingleColor']['_0']['modifiers']['noiseFactor'] = 0.2
    noisy_made = {s['name']: s for s in {o['source_profile']: o for o in organize(noisy)}['Profile 1']['registry']['spaces']}
    assert noisy_made['Dusk']['look'] == {'theme': 'afterglow', 'custom1': '#733399', 'scheme': 'dark'}, noisy_made['Dusk']
    folders = {f['name']: f for f in org['folders']['folders']}
    assert set(folders) == {'Research', 'Deep dive'}, folders.keys()
    # Compare stays a split view: its panes become loose pins, joined natively.
    assert org['pinned_splits'] == [nodes['s-compare']['id']], org['pinned_splits']
    assert folders['Deep dive']['parent_id'] == folders['Research']['id']
    assert all(f['collapsed'] for f in folders.values())
    # Folders keep their place among the pins, as in Arc (sidebar_outline.h):
    # Research before the loose pin, and Deep dive before Research's own pin.
    assert folders['Research']['before_pin'] == nodes['t-docs']['id'], folders['Research']
    assert folders['Research']['slot'] == 0, folders['Research']
    assert folders['Deep dive']['before_pin'] == nodes['t-paper']['id'], folders['Deep dive']
    assert folders['Deep dive']['slot'] == 0, folders['Deep dive']
    key_of = {n['id']: n['source_key'] for n in default['nodes']}
    order = [key_of[p['id']] for p in org['pins']]
    assert order == ['t-fav1', 't-fav2', 't-deep', 't-paper', 't-docs', 't-left', 't-right', 't-b1'], order
    pins = {key_of[p['id']]: p for p in org['pins']}
    assert pins['t-deep']['folder_id'] == folders['Deep dive']['id']
    assert pins['t-paper']['folder_id'] == folders['Research']['id']
    assert pins['t-left']['folder_id'] == '' and pins['t-right']['folder_id'] == ''
    assert pins['t-docs']['folder_id'] == '' and pins['t-docs']['custom_name'] == 'My docs'
    assert pins['t-fav1']['favorite'] and pins['t-fav1']['folder_id'] == ''
    assert org['pending_after_mark'] == 0
    # Once pins and folders are native, the imported list keeps what can
    # never be a pin: the Today tab, and the inert page.
    listed = {key_of[r['id']] for rows in org['catalog'].values() for r in rows}
    assert listed == {'t-today', 't-b2'}, listed
    # Re-importing the same source adds nothing and recreates nothing.
    assert org['merge_added'] == 0 and org['pending_after_merge'] == 0, org

    # Edge shapes, on a copy of the fixture.
    edge = copy.deepcopy(snapshot)
    container = edge['arc']['sidebar']['containers'][1]
    items = container['items']
    pairs = {items[i]: items[i + 1] for i in range(0, len(items), 2)}
    # A folder of Today tabs is not a native folder; its tab stays a Today tab.
    add_item(pairs, items, 'f-today', 'a-today', {'list': {}}, 'Today folder')
    add_item(pairs, items, 't-today2', 'f-today', tab('https://example.com/t2', 'Today 2'))
    # An inert page inside a native folder stays listed (it never becomes a pin).
    add_item(pairs, items, 't-inert', 'f-research', tab('javascript:void(0)', 'Inert in folder'))
    # A pair inside a folder stays a split view too; a split of three pages is
    # no folder: its first two pages stay a split view and the third is a pin
    # beside it (Chromium makes only two-pane split views), and the review says so.
    add_item(pairs, items, 's-nested', 'f-research', {'splitView': {'layoutOrientation': 'horizontal'}}, 'Nested split')
    add_item(pairs, items, 't-n1', 's-nested', tab('https://example.com/n1', 'N1'))
    add_item(pairs, items, 't-n2', 's-nested', tab('https://example.com/n2', 'N2'))
    add_item(pairs, items, 's-three', 'a-pinned', {'splitView': {'layoutOrientation': 'horizontal'}}, 'Three pages')
    for key in ('t-x1', 't-x2', 't-x3'):
        add_item(pairs, items, key, 's-three', tab(f'https://example.com/{key}', key))
    # A stale root only the legacy list still has is not read while the
    # current list exists.
    add_item(pairs, items, 'stale-root', '', {'itemContainer': {'containerType': {'spaceItems': {'_0': 'space-a'}}}})
    add_item(pairs, items, 't-stale', 'stale-root', tab('https://example.com/stale', 'Stale'))
    spaces_list = container['spaces']
    space_a = spaces_list[spaces_list.index('space-a') + 1]
    space_a['containerIDs'] += ['pinned', 'stale-root']
    edge_doc = {p['source_profile']: p for p in normalize(edge)['profiles']}['Default']
    edge_nodes = by_key(edge_doc)
    assert 't-stale' not in edge_nodes and 'stale-root' not in edge_nodes
    assert edge_nodes['t-today2']['category'] == 'today'
    assert edge_nodes['t-inert']['openable'] is False
    edge_org = {o['source_profile']: o for o in organize(edge)}['Default']
    edge_folders = {f['name'] for f in edge_org['folders']['folders']}
    assert edge_folders == {'Research', 'Deep dive'}, edge_folders
    split_issues = {i['source_key'] for i in edge_doc['issues'] if i['reason'] == 'split-view-first-two-kept'}
    assert split_issues == {'s-three'}, split_issues
    assert not any(i['reason'] == 'split-view-imported-as-folder' for i in edge_doc['issues']), edge_doc['issues']
    assert edge_nodes['s-nested']['id'] in edge_org['pinned_splits'], edge_org['pinned_splits']
    assert edge_nodes['s-three']['id'] in edge_org['pinned_splits'], edge_org['pinned_splits']
    edge_research = next(f for f in edge_org['folders']['folders'] if f['name'] == 'Research')
    edge_pins = {n['source_key']: p for p in edge_org['pins'] for n in edge_doc['nodes'] if n['id'] == p['id']}
    assert edge_pins['t-n1']['folder_id'] == edge_research['id'] == edge_pins['t-n2']['folder_id'], edge_pins['t-n1']
    edge_key = {n['id']: n['source_key'] for n in edge_doc['nodes']}
    edge_listed = {edge_key[r['id']] for rows in edge_org['catalog'].values() for r in rows}
    assert edge_listed == {'t-today', 't-b2', 'f-today', 't-today2', 't-inert'}, edge_listed
    # (the three-page split: all three pages are pins, in the source's order, the first two its split view)
    three = [edge_key[p['id']] for p in edge_org['pins'] if edge_key[p['id']] in ('t-x1', 't-x2', 't-x3')]
    assert three == ['t-x1', 't-x2', 't-x3'], three
    # A Space with only the legacy list (Beta) is still read.
    assert edge_nodes['t-b1']['space_id'] == spaces['Beta']['id']

    # Zen: workspace emoji icon and first gradient colour become the Space's.
    zen = json.loads((ROOT / 'fixtures/import/zen-snapshot.json').read_text())
    for profile in zen['profiles']:
        for space in (profile.get('session') or {}).get('spaces', []):
            space['icon'] = '🧪'
            # Zen stores channels as numbers that may be fractional.
            space['theme'] = {'gradientColors': [{'c': [51.0, 102.2, 153]}]}
    zen_doc = normalize(zen)
    zen_spaces = [s for p in zen_doc['profiles'] for s in p['spaces'] if s.get('icon')]
    assert zen_spaces and all(s['icon'] == '🧪' and s['color'] == '#336699' for s in zen_spaces), zen_spaces

    print('ARC_CURRENT_SHAPES_PASS: object/legacy roots, nesting, splits, '
          'Favorites per Profile, icons, colours, Space looks, titles, identity, Today folders, '
          'inert pages in folders, stale legacy roots, re-import merge')


if __name__ == '__main__':
    main()
