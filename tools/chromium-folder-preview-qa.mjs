// Loopback-only native folder-preview fixture. All UI input belongs to Cua.
import assert from 'node:assert/strict';
import {createServer} from 'node:http';
import {mkdtemp, mkdir, readFile, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import {randomUUID} from 'node:crypto';
const receipt = 'build/folder-preview-fixture.json';
if (process.argv[2] === 'assert') {
  const mode = process.argv[3];
  assert.ok(['on', 'off'].includes(mode));
  const fixture = JSON.parse(await readFile(receipt, 'utf8'));
  assert.ok(fixture.root.startsWith(resolve(tmpdir(), 'crescent-folder-preview-')));
  assert.equal(fixture.data, resolve(fixture.root, 'profile'));
  assert.equal(await readFile(resolve(fixture.root, '.crescent-folder-preview-fixture'), 'utf8'), 'Synthetic Crescent folder preview QA\n');
  for (const [directory, name, enabled] of [['Default', 'QA Folder Previews', mode === 'on'], ['Profile 1', 'QA Preview Peer', false]]) {
    const prefs = JSON.parse(await readFile(resolve(fixture.data, directory, 'Preferences'), 'utf8'));
    assert.equal(prefs.profile.name, name);
    assert.equal(prefs.profile.exit_type, "Normal", "Both exercised QA Profiles must have a clean shutdown");
    assert.equal(prefs.crescent?.folder_previews ?? true, enabled);
    assert.deepEqual(prefs.crescent.sidebar_folders, fixture.folders);
  }
  console.log('FOLDER_PREVIEW_PREF_PROFILE_ISOLATION_AND_COLLAPSE_PERSISTENCE_PASS');
} else {
  assert.ok(!process.argv[2] || process.argv[2] === 'serve');
  const root = await mkdtemp(resolve(tmpdir(), 'crescent-folder-preview-'));
  const data = resolve(root, 'profile');
  await writeFile(resolve(root, '.crescent-folder-preview-fixture'), 'Synthetic Crescent folder preview QA\n');
  const home = randomUUID(), work = randomUUID(), folder = randomUUID(), nested = randomUUID();
  const spaces = {version:1, spaces:[{id:home, name:'Home'}, {id:work, name:'Other Space'}]};
  const folders = {version:1, folders:[
    {id:folder, name:'Preview Lab', space_id:home, parent_id:'', collapsed:true},
    {id:nested, name:'Nested Notes', space_id:home, parent_id:folder, collapsed:true},
  ]};
  for (const [directory, name] of [['Default', 'QA Folder Previews'], ['Profile 1', 'QA Preview Peer']]) {
    await mkdir(resolve(data, directory), {recursive:true});
    await writeFile(resolve(data, directory, 'Preferences'), JSON.stringify({profile:{name, using_default_name:false},
      crescent:{workspace_registry:spaces, sidebar_folders:folders, auto_archive_hours:0,
        folder_previews:directory === 'Default', sound_effects:false}}));
  }
  await writeFile(resolve(data, 'Local State'), JSON.stringify({browser:{confirm_to_quit:false}, profile:{info_cache:{
    Default:{name:'QA Folder Previews', is_using_default_name:false}, 'Profile 1':{name:'QA Preview Peer', is_using_default_name:false}}}}));
  const titles = {'/alpha':'Alpha Design', '/notes':'Straße Notes', '/outside':'Outside Folder'};
  const requests = {};
  const server = createServer((req, res) => {
    if (req.url === '/favicon.ico') {res.writeHead(204).end(); return;}
    if (req.url === '/__stats') {res.writeHead(200, {'content-type':'application/json'}).end(JSON.stringify(requests)); return;}
    const title = titles[req.url] ?? 'Folder Preview QA';
    requests[req.url] = (requests[req.url] ?? 0) + 1;
    res.writeHead(200, {'content-type':'text/html;charset=utf-8', 'cache-control':'no-store'});
    res.end(`<!doctype html><meta charset="utf-8"><title>${title}</title><style>body{font:20px system-ui;margin:60px;background:#f1edfa;color:#292038}a{display:block;margin:24px 0}</style><small>SYNTHETIC CRESCENT QA</small><h1>${title}</h1><p>Folder previews must search saved pins without loading their pages.</p><a href="/alpha">Alpha Design</a><a href="/notes">Straße Notes</a><a href="/outside">Outside Folder</a>`);
  });
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  const origin = `http://127.0.0.1:${server.address().port}`;
  const fixture = {root, data, origin, spaces, folders,
    launchArguments:[`--user-data-dir=${data}`, '--profile-directory=Default', '--use-mock-keychain',
      '--no-first-run', '--no-default-browser-check', '--disable-background-networking', origin + '/alpha']};
  await writeFile(receipt, JSON.stringify(fixture, null, 2) + '\n');
  console.log(JSON.stringify(fixture, null, 2));
  for (const signal of ['SIGINT', 'SIGTERM']) process.on(signal, () => {server.closeAllConnections(); server.close(() => process.exit(0));});
}
