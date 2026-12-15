import json,sys
r=json.load(sys.stdin)
for p in r['profiles']:
  b=p.get('bookmarks',{})
  print('==', p['profile'], repr(p.get('name')), '| bookmarks missing', len(b.get('missing',[])), 'extra', len(b.get('extra',[])), 'order-same', b.get('order'), '| prefix', repr(p.get('bookmarkPrefix')))
  for k in ('missing','extra'):
    for l in b.get(k,[]): print('   bm', k, l)
  w=p.get('windows') or {}
  if w: print('   windows expected', w.get('expected'), 'got', w.get('got'))
  for d in w.get('diffs',[]):
    print('   window', d['first'])
    for k in ('missing','extra'):
      for l in d[k]: print('      ', k, l)
    if d['order'] is False: print('       (same items, different order)')
  for u in w.get('unmatched',[]): print('   unmatched window', json.dumps(u,ensure_ascii=False)[:600])
  print('   issues', p.get('issues'), '| extensions', p.get('extensions'))
