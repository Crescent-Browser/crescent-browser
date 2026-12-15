#!/usr/bin/env python3
"""Render the import research/design artifact, not the browser import UI."""
import html
import json
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1]
plan = json.loads((root / 'import-plan.json').read_text())


def esc(value):
    return html.escape(str(value), quote=True)


def paragraphs(values):
    return ''.join('<p>' + esc(value) + '</p>' for value in values)


def link(href, title):
    # A source that is not distributed with the repository has no target: show its title and say so.
    if re.fullmatch(r'[\w:./?#=&%~+@-]+', href):
        return '<a href="' + esc(href) + '">' + esc(title) + '</a>'
    return esc(title) + ' <small>(' + esc(href) + ')</small>'


sources = {source['id']: source for source in plan['sources']}
parts = ['''<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Crescent · Import plan</title>
<style>
:root{color-scheme:light dark;--bg:#f6f5f1;--paper:#fff;--ink:#1b2932;--muted:#52636b;--line:#dce1dd;--accent:#116e63;--tint:#e9f4ef}
@media(prefers-color-scheme:dark){:root{--bg:#111c21;--paper:#19272d;--ink:#e8efec;--muted:#b0c2c5;--line:#33474e;--accent:#8ce0c9;--tint:#243b38}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.65 system-ui,sans-serif}a{color:var(--accent);text-underline-offset:3px}header,main,footer{max-width:1180px;margin:auto;padding:32px}header{padding-top:64px}.eyebrow{letter-spacing:.12em;text-transform:uppercase;font-size:12px;font-weight:750;color:var(--accent)}h1{font-size:clamp(34px,6vw,62px);line-height:1.08;letter-spacing:-.04em;max-width:850px;margin:18px 0}h2{font-size:27px;line-height:1.25;margin:0 0 20px}h3{font-size:17px;margin:0 0 8px}p{max-width:94ch;margin:12px 0}.lede{font-size:20px;color:var(--muted);max-width:880px}.badge{display:inline-block;border:1px solid var(--line);border-radius:30px;padding:5px 12px;font-size:12px;margin:8px 8px 0 0}nav{display:flex;flex-wrap:wrap;gap:8px 18px;margin-top:24px;font-size:14px}section{background:var(--paper);padding:28px;border:1px solid var(--line);border-radius:16px;margin:0 0 22px;scroll-margin-top:20px}.notice{border-left:4px solid var(--accent);padding:16px 20px;background:var(--tint);margin:24px 0}.flow{display:grid;grid-template-columns:repeat(4,1fr);gap:10px;margin-top:28px}.flow span{padding:14px;border:1px solid var(--line);border-radius:10px;background:var(--paper);font-size:14px}.steps{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:18px}.step{border-top:1px solid var(--line);padding-top:16px}.step p{font-size:15px}.table-wrap{overflow:auto}table{border-collapse:collapse;width:100%;min-width:680px;font-size:14px}th{text-align:left;color:var(--muted);font-size:12px;text-transform:uppercase;letter-spacing:.035em}th,td{padding:14px 12px;border-bottom:1px solid var(--line);vertical-align:top}td:first-child{font-weight:650;width:20%}td{min-width:160px}li{margin:10px 0}.refs{font-size:13px;color:var(--muted);margin-top:20px}.source{padding:16px 0;border-top:1px solid var(--line)}.source small{color:var(--muted)}footer{color:var(--muted);font-size:13px}button{background:var(--paper);color:var(--ink);border:1px solid var(--line);padding:8px 14px;border-radius:8px;cursor:pointer}code{overflow-wrap:anywhere}@media(max-width:720px){header,main,footer{padding:22px}header{padding-top:38px}section{padding:20px}.steps{grid-template-columns:1fr}.flow{grid-template-columns:repeat(2,1fr)}}@media print{body{background:white;color:black}header,main{padding:15px}section{break-inside:auto;border-color:#ccc}.step{break-inside:avoid}nav,button{display:none}a{color:inherit}table{min-width:0;font-size:10px}td{min-width:0}.table-wrap{overflow:visible}}
</style></head><body><header><div class="eyebrow">Crescent Browser · migration design</div>''']
parts += ['<h1>' + esc(plan['title']) + '</h1><p class="lede">' + esc(plan['summary']) + '</p>',
          '<span class="badge">' + esc(plan['version']) + '</span><span class="badge">' + esc(plan['date']) + '</span><span class="badge">Arc · Chrome · Zen · Dia</span>',
          '<div class="notice"><strong>' + esc(plan['status']) + '</strong><p>Review: ' + esc(plan['review']['status']) + '</p></div>',
          '<p><a href="plan.html">Main project plan</a> · <a href="import-plan.json">Machine-readable plan</a></p>']
if plan['review'].get('evidence'):
    parts.append('<p><a href="' + esc(plan['review']['evidence']) + '">Fable review and disposition</a></p>')
parts.append('<div class="flow" aria-label="Import pipeline"><span>01 · Discover & snapshot</span><span>02 · Normalize & validate</span><span>03 · Commit & recover</span><span>04 · Install & report</span></div><nav aria-label="Plan sections">')
for section in plan['sections']:
    parts.append('<a href="#' + esc(section['id']) + '">' + esc(section['title']) + '</a>')
parts.append('</nav></header><main><section id="principles"><h2>The promise</h2><ul>')
parts.extend('<li>' + esc(item) + '</li>' for item in plan['principles'])
parts.append('</ul></section>')
for section in plan['sections']:
    parts.append('<section id="' + esc(section['id']) + '"><h2>' + esc(section['title']) + '</h2>')
    parts.append(paragraphs(section.get('paragraphs', [])))
    if section.get('steps'):
        parts.append('<div class="steps">')
        for title, body in section['steps']:
            parts.append('<article class="step"><h3>' + esc(title) + '</h3><p>' + esc(body) + '</p></article>')
        parts.append('</div>')
    if section.get('rows'):
        parts.append('<div class="table-wrap"><table><thead><tr>' + ''.join('<th scope="col">' + esc(c) + '</th>' for c in section['columns']) + '</tr></thead><tbody>')
        for row in section['rows']:
            parts.append('<tr>' + ''.join('<td>' + esc(c) + '</td>' for c in row) + '</tr>')
        parts.append('</tbody></table></div>')
    if section.get('references'):
        parts.append('<p class="refs">Evidence: ' + ' · '.join('<a href="#' + esc(key) + '">' + esc(key) + '</a>' for key in section['references']) + '</p>')
    parts.append('</section>')
parts.append('<section id="sources"><h2>Evidence and sources</h2>')
for source in plan['sources']:
    parts.append('<article class="source" id="' + esc(source['id']) + '"><h3>' + link(source['href'], source['title']) + '</h3><small>' + esc(source['id'] + ' · ' + source['kind']) + '</small><p>' + esc(source['detail']) + '</p></article>')
parts.append('</section></main><footer>Proposals are acceptance targets, not shipped capabilities. Static evidence does not prove runtime behavior. Source browser data stays untouched.</footer>')
data = json.dumps(plan, indent=2, ensure_ascii=False).replace('<', '\\u003c')
parts.append('<script type="application/json" id="import-plan-data">\n' + data + '\n</script></body></html>')
(root / 'import-plan.html').write_text('\n'.join(parts) + '\n')
print('Rendered import plan: ' + str(len(plan['sections'])) + ' sections; embedded JSON agrees by construction.')
