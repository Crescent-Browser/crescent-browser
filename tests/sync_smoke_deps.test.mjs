// The sync smokes reach every Crescent header they include through their GN
// dependencies (what `gn check` asks), so that a header cannot move or change
// its own needs without the build knowing.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

const read = (path) => readFileSync(new URL(`../chromium/crescent/${path}`, import.meta.url), 'utf8');

const targets = new Map();
for (const [, name, body] of read('BUILD.gn').replaceAll('\r\n', '\n').matchAll(/^\s*\w+\("(\w+)"\) \{\n([\s\S]*?)^\}/gm)) {
  const list = (key) => [...body.matchAll(new RegExp(`\\b${key} \\+?= \\[([^\\]]*)\\]`, 'g'))]
    .flatMap(([, items]) => [...items.matchAll(/"([^"]+)"/g)].map((item) => item[1]));
  targets.set(name, {
    files: [...list('sources'), ...list('public')],
    deps: [...list('deps'), ...list('public_deps')].filter((dep) => dep.startsWith(':')).map((dep) => dep.slice(1)),
  });
}

for (const smoke of ['mac_sync_smoke', 'phone_sync_collect_smoke', 'prefs_on_disk_smoke']) {
  test(`${smoke} depends on the headers it includes`, () => {
    const reached = new Set([smoke]);
    for (const name of reached) for (const dep of targets.get(name)?.deps ?? []) reached.add(dep);
    const listed = (names) => names.flatMap((name) => targets.get(name)?.files ?? []);
    for (const source of targets.get(smoke).files) {
      for (const [, header] of read(source).matchAll(/^#include "crescent\/([^"]+\.h)"/gm)) {
        // A header no target lists is one GN does not check.
        if (listed([...targets.keys()]).includes(header)) {
          assert.ok(listed([...reached]).includes(header), `${source} includes ${header}`);
        }
      }
    }
  });
}
