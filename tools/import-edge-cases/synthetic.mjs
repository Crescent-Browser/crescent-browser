// node synthetic.mjs <data dir>: writes the scenario's bookmarks and Profile
// names as Chrome-format files (no session; no browser runs).
import {mkdir, writeFile} from 'node:fs/promises';
import {join} from 'node:path';
import {scenario} from './scenario.mjs';
const dir = process.argv[2];
const node = n => n.children ? {type: 'folder', name: n.title, children: n.children.map(node)} : {type: 'url', name: n.title, url: n.url};
const info = {};
for (const p of scenario().profiles) {
  await mkdir(join(dir, p.dir), {recursive: true});
  await writeFile(join(dir, p.dir, 'Preferences'), '{}');
  const root = (key, name) => ({type: 'folder', name, children: (p.bookmarks[key] || []).map(node)});
  await writeFile(join(dir, p.dir, 'Bookmarks'), JSON.stringify({version: 1, roots: {
    bookmark_bar: root('bar', 'Bookmarks bar'), other: root('other', 'Other bookmarks'), synced: root('mobile', 'Mobile bookmarks')}}));
  info[p.dir] = {name: p.name};
}
await writeFile(join(dir, 'Local State'), JSON.stringify({profile: {info_cache: info}}));
