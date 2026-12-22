// Copyright 2026 Crescent Authors. MIT License.
import test from 'node:test';
import assert from 'node:assert/strict';
import {mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {spawnSync} from 'node:child_process';
import {tmpdir} from 'node:os';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {headerText} from '../tools/check-provenance.mjs';

const repo = join(dirname(fileURLToPath(import.meta.url)), '..');
const tool = join(repo, 'tools', 'check-provenance.mjs');

const MIT = '// Copyright 2026 Crescent Authors. MIT License.';
const OLD = "// Copyright 2026 Crescent Authors. BSD-style license in Chromium's LICENSE.";
const CHROMIUM_ENTRY = {provenance: 'chromium', upstream: 'chrome/browser/ui/views/frame/browser_view.h', year: 2015};
const CHROMIUM = "// Derived from chrome/browser/ui/views/frame/browser_view.h. Copyright 2015 The Chromium Authors. BSD-style license in Chromium's LICENSE.";

/** Builds a fixture tree in a temp directory; `manifest` may be an object or a ready-made string. */
function fixture(files, manifest) {
  const root = mkdtempSync(join(tmpdir(), 'crescent-provenance-'));
  for (const [path, content] of Object.entries(files)) {
    mkdirSync(dirname(join(root, path)), {recursive: true});
    writeFileSync(join(root, path), typeof content === 'string' ? Buffer.from(content, 'latin1') : content);
  }
  if (manifest !== undefined) {
    writeFileSync(join(root, 'PROVENANCE.json'), typeof manifest === 'string' ? manifest : JSON.stringify({schemaVersion: 1, files: manifest}));
  }
  return root;
}
const run = (root, ...args) => {
  const result = spawnSync(process.execPath, [tool, '--root', root, ...args], {encoding: 'utf8'});
  return {status: result.status, out: result.stdout, err: result.stderr};
};
const withTree = (files, manifest, body) => {
  const root = fixture(files, manifest);
  try {
    return body(root);
  } finally {
    rmSync(root, {recursive: true, force: true});
  }
};
const read = (root, path) => readFileSync(join(root, path), 'latin1');

test('a tree whose headers match every provenance passes', () => {
  const files = {
    'a.h': `${MIT}\n#pragma once\n`,
    'sub/b.cc': `${MIT}\n#include "a.h"\n`,
    'derived.h': `${CHROMIUM}\n#pragma once\n`,
    'port.cc': '// Derived from https://example.test/zigzag/Tab.swift. Copyright 2024 Example Author. Licensed under the Apache License, Version 2.0.\nint x;\n',
    'tool.py': `#!/usr/bin/env python3\n# Copyright 2026 Crescent Authors. MIT License.\nprint(1)\n`,
    'BUILD.gn': '# Copyright 2026 Crescent Authors. MIT License.\nimport("//x")\n',
    'style.css': '/* Copyright 2026 Crescent Authors. MIT License. */\nbody{}\n',
    'multi.css': '/* Copyright 2026 Crescent Authors. MIT License.\n   Describes the page. */\nbody{}\n',
    'page.html': '<!doctype html>\n<!-- Copyright 2026 Crescent Authors. MIT License. -->\n<html></html>\n',
    'fonts/Font.woff2': Buffer.from([0x77, 0x4f, 0x46, 0x32, 0xff, 0x00]),
    'fonts/OFL.txt': 'Copyright (c) 2023 Someone\n',
  };
  const manifest = {
    'a.h': {provenance: 'crescent'}, 'sub/b.cc': {provenance: 'crescent', note: 'reviewed'},
    'derived.h': CHROMIUM_ENTRY,
    'port.cc': {provenance: 'apache', source: 'https://example.test/zigzag/Tab.swift', copyright: 'Copyright 2024 Example Author'},
    'tool.py': {provenance: 'crescent'}, 'BUILD.gn': {provenance: 'crescent'},
    'style.css': {provenance: 'crescent'}, 'multi.css': {provenance: 'crescent'}, 'page.html': {provenance: 'crescent'},
    'fonts/Font.woff2': {provenance: 'third-party', license: 'OFL-1.1', source: 'https://example.test/font'},
    'fonts/OFL.txt': {provenance: 'third-party', license: 'OFL-1.1', source: 'https://example.test/font'},
  };
  withTree(files, manifest, root => {
    const result = run(root);
    assert.equal(result.status, 0, result.err);
    assert.match(result.out, /ok, 11 file\(s\)/);
  });
});

test('a file that is not in the manifest fails', () => {
  withTree({'a.h': `${MIT}\n`, 'b.h': `${MIT}\n`}, {'a.h': {provenance: 'crescent'}}, root => {
    const result = run(root);
    assert.equal(result.status, 1);
    assert.match(result.err, /^b\.h: not-in-manifest:/m);
    assert.doesNotMatch(result.err, /^a\.h:/m);
  });
});

test('a manifest entry without a file fails, also for an unsafe path', () => {
  withTree({'a.h': `${MIT}\n`}, {'a.h': {provenance: 'crescent'}, 'gone.h': {provenance: 'crescent'}, '../escape.h': {provenance: 'crescent'}}, root => {
    const result = run(root);
    assert.equal(result.status, 1);
    assert.match(result.err, /^gone\.h: no-such-file:/m);
    assert.match(result.err, /^\.\.\/escape\.h: invalid-entry:/m);
  });
});

test('a header that is not the one the provenance requires fails, and so does a missing header', () => {
  const files = {
    'old.h': `${OLD}\n#pragma once\n`,
    'none.cc': '#include "x.h"\n',
    'chromium-with-mit.h': `${MIT}\n`,
    'mit-with-chromium.h': `${CHROMIUM}\n`,
    'wrong-year.h': CHROMIUM.replace('2015', '2016') + '\n',
    'three-line.h': `// Copyright 2026 Crescent Authors\n// Use of this source code is governed by a BSD-style license that can be\n// found in the LICENSE file.\n`,
    'late.h': `\n${MIT}\n`,
  };
  const manifest = {
    'old.h': {provenance: 'crescent'}, 'none.cc': {provenance: 'crescent'},
    'chromium-with-mit.h': CHROMIUM_ENTRY, 'mit-with-chromium.h': {provenance: 'crescent'},
    'wrong-year.h': CHROMIUM_ENTRY, 'three-line.h': {provenance: 'crescent'}, 'late.h': {provenance: 'crescent'},
  };
  withTree(files, manifest, root => {
    const result = run(root);
    assert.equal(result.status, 1);
    for (const file of ['old.h', 'chromium-with-mit.h', 'mit-with-chromium.h', 'wrong-year.h', 'three-line.h']) {
      assert.match(result.err, new RegExp(`^${file.replace('.', '\\.')}: wrong-header:`, 'm'), file);
    }
    assert.match(result.err, /^none\.cc: missing-header:/m);
    assert.match(result.err, /^late\.h: missing-header:/m);
    assert.match(result.err, /7 problem\(s\) in 7 file\(s\)/);
    assert.match(result.err, /requires "Copyright 2026 Crescent Authors\. MIT License\."/);
  });
});

test('malformed manifest entries fail: bad kind, missing upstream, unknown field, bad year, unsupported file type', () => {
  const files = {'a.h': `${MIT}\n`, 'b.h': `${MIT}\n`, 'c.h': `${MIT}\n`, 'd.h': `${MIT}\n`, 'e.h': `${MIT}\n`, 'f.h': `${MIT}\n`, 'data.json': '{}\n'};
  const manifest = {
    'a.h': {provenance: 'mine'}, 'b.h': {provenance: 'chromium'}, 'c.h': {provenance: 'crescent', upstream: 'x.h'},
    'd.h': {provenance: 'chromium', upstream: '../x.h'}, 'e.h': {provenance: 'chromium', upstream: 'x.h', year: '2015'},
    'f.h': {provenance: 'apache'}, 'data.json': {provenance: 'crescent'},
  };
  withTree(files, manifest, root => {
    const result = run(root);
    assert.equal(result.status, 1);
    for (const file of ['a.h', 'b.h', 'c.h', 'd.h', 'e.h', 'f.h']) assert.match(result.err, new RegExp(`^${file.replace('.', '\\.')}: invalid-entry:`, 'm'), file);
    assert.match(result.err, /^data\.json: unsupported-type:/m);
  });
});

test('third-party files are not given a header and need their license named', () => {
  withTree({'font.ttf': 'binary', 'lib.cc': '// Copyright 2020 Someone Else. BSD-2-Clause.\n'}, {
    'font.ttf': {provenance: 'third-party', license: 'OFL-1.1'},
    'lib.cc': {provenance: 'third-party', license: 'BSD-2-Clause', source: 'https://example.test/lib'},
  }, root => {
    const result = run(root);
    assert.equal(result.status, 1);
    assert.match(result.err, /^font\.ttf: invalid-entry: .*"source"/m);
    assert.doesNotMatch(result.err, /lib\.cc/);
    const fixed = run(root, '--fix');
    assert.equal(read(root, 'lib.cc'), '// Copyright 2020 Someone Else. BSD-2-Clause.\n');
    assert.equal(fixed.status, 1);
  });
});

test('--fix rewrites only the license comment and keeps every other byte', () => {
  const body = 'int  main() {\r\n\treturn 0; // trailing  \r\n}\r\n\xe9\xff';
  const files = {
    'old.h': `${OLD}\n#pragma once\n\nint  a;\n`,
    'none.cc': '#include "x.h"\n\n  int b;  \n',
    'crlf.cc': `${OLD}\r\n${body}`,
    'to-chromium.h': `${MIT}\n#pragma once\n`,
    'three-line.h': `// Copyright 2015 The Chromium Authors\n// Use of this source code is governed by a BSD-style license that can be\n// found in the LICENSE file.\n\n#pragma once\n`,
    'tool.py': '#!/usr/bin/env python3\n"""Doc."""\n',
    'page.html': '<!doctype html>\n<html></html>\n',
    'multi.css': `/* Copyright 2026 Crescent Authors. BSD-style license in Chromium's LICENSE.\n   Describes the page. */\nbody{}\n`,
    'bare.css': 'body{}\n',
    'empty.h': '',
    'fine.h': `${MIT}\n#pragma once\n`,
  };
  const manifest = {
    'old.h': {provenance: 'crescent'}, 'none.cc': {provenance: 'crescent'}, 'crlf.cc': {provenance: 'crescent'},
    'to-chromium.h': CHROMIUM_ENTRY, 'three-line.h': {provenance: 'crescent'}, 'tool.py': {provenance: 'crescent'},
    'page.html': {provenance: 'crescent'}, 'multi.css': {provenance: 'crescent'}, 'bare.css': {provenance: 'crescent'},
    'empty.h': {provenance: 'crescent'}, 'fine.h': {provenance: 'crescent'},
  };
  withTree(files, manifest, root => {
    const manifestBefore = read(root, 'PROVENANCE.json');
    const fineBefore = read(root, 'fine.h');
    assert.equal(run(root).status, 1);
    const fix = run(root, '--fix');
    assert.equal(fix.status, 0, fix.err);
    assert.match(fix.out, /ok, 11 file\(s\), 10 fixed/);
    assert.equal(read(root, 'old.h'), `${MIT}\n#pragma once\n\nint  a;\n`);
    assert.equal(read(root, 'none.cc'), `${MIT}\n#include "x.h"\n\n  int b;  \n`);
    assert.equal(read(root, 'crlf.cc'), `${MIT}\r\n${body}`, 'CRLF endings and non-UTF-8 bytes are kept');
    assert.equal(read(root, 'to-chromium.h'), `${CHROMIUM}\n#pragma once\n`);
    assert.equal(read(root, 'three-line.h'), `${MIT}\n\n#pragma once\n`, "Chromium's stock three-line header is replaced as a whole");
    assert.equal(read(root, 'tool.py'), '#!/usr/bin/env python3\n# Copyright 2026 Crescent Authors. MIT License.\n"""Doc."""\n');
    assert.equal(read(root, 'page.html'), '<!doctype html>\n<!-- Copyright 2026 Crescent Authors. MIT License. -->\n<html></html>\n');
    assert.equal(read(root, 'multi.css'), '/* Copyright 2026 Crescent Authors. MIT License.\n   Describes the page. */\nbody{}\n');
    assert.equal(read(root, 'bare.css'), '/* Copyright 2026 Crescent Authors. MIT License. */\nbody{}\n');
    assert.equal(read(root, 'empty.h'), `${MIT}\n`);
    assert.equal(read(root, 'fine.h'), fineBefore, 'a correct file is not rewritten');
    assert.equal(read(root, 'PROVENANCE.json'), manifestBefore, 'the manifest is never edited');
    const again = run(root);
    assert.equal(again.status, 0, again.err);
    assert.doesNotMatch(run(root, '--fix').out, /fixed/, 'a second --fix changes nothing');
  });
});

test('Markdown carries an HTML comment, after the YAML front matter when the file opens with one', () => {
  const MD = '<!-- Copyright 2026 Crescent Authors. MIT License. -->';
  const files = {
    'skill/SKILL.md': '---\nname: example\ndescription: An example.\n---\n\n# Example\n',
    'skill/crlf.md': '---\r\nname: crlf\r\n---\r\nBody\r\n',
    'skill/page.md': '# A page\n\nText.\n',
    'skill/unclosed.md': '---\nnot front matter\n',
    'skill/rule.md': 'Intro\n\n---\n\nAfter a rule.\n',
    'skill/done.md': `---\nname: done\n---\n${MD}\nBody\n`,
    'skill/top.md': `${MD}\n---\nname: top\n---\n`,
    'skill/note.md': '<!-- a note -->\n---\nname: note\n---\n',
  };
  const manifest = Object.fromEntries(Object.keys(files).map(path => [path, {provenance: 'crescent'}]));
  withTree(files, manifest, root => {
    const before = run(root);
    assert.equal(before.status, 1);
    assert.doesNotMatch(before.err, /unsupported-type/);
    assert.doesNotMatch(before.err, /done\.md/, 'a header right after the front matter is accepted');
    assert.match(before.err, /^skill\/top\.md: misplaced-header:/m, 'a header above the front matter is not accepted: the front matter must open the file');
    const fix = run(root, '--fix');
    assert.equal(fix.status, 0, fix.err);
    assert.equal(read(root, 'skill/SKILL.md'), `---\nname: example\ndescription: An example.\n---\n${MD}\n\n# Example\n`, 'the front matter still opens the file');
    assert.equal(read(root, 'skill/crlf.md'), `---\r\nname: crlf\r\n---\r\n${MD}\r\nBody\r\n`);
    assert.equal(read(root, 'skill/page.md'), `${MD}\n# A page\n\nText.\n`);
    assert.equal(read(root, 'skill/unclosed.md'), `${MD}\n---\nnot front matter\n`, 'an opening line with no closing one is not front matter');
    assert.equal(read(root, 'skill/rule.md'), `${MD}\nIntro\n\n---\n\nAfter a rule.\n`, 'a rule later in the file is not front matter');
    assert.equal(read(root, 'skill/top.md'), `---\nname: top\n---\n${MD}\n`, 'a comment above the front matter is moved below it');
    assert.equal(read(root, 'skill/note.md'), `${MD}\n<!-- a note -->\n---\nname: note\n---\n`, 'another comment is left where it is');
    assert.equal(run(root).status, 0);
  });
});

test('--fix cannot repair the manifest: it still fails for a missing file or entry', () => {
  withTree({'a.h': `${OLD}\n`, 'extra.h': `${OLD}\n`}, {'a.h': {provenance: 'crescent'}, 'gone.h': {provenance: 'crescent'}}, root => {
    const result = run(root, '--fix');
    assert.equal(result.status, 1);
    assert.equal(read(root, 'a.h'), `${MIT}\n`);
    assert.equal(read(root, 'extra.h'), `${OLD}\n`, 'a file without an entry is left alone');
    assert.match(result.err, /^extra\.h: not-in-manifest:/m);
    assert.match(result.err, /^gone\.h: no-such-file:/m);
    assert.match(result.out, /^fixed a\.h$/m);
  });
});

test('patch files are recorded: an unlisted or a missing patch fails and none are edited', () => {
  const manifest = (files) => JSON.stringify({schemaVersion: 1, files: {'a.h': {provenance: 'crescent'}}, patches: {dir: '../patches', files}});
  const root = mkdtempSync(join(tmpdir(), 'crescent-provenance-'));
  try {
    const tree = join(root, 'crescent');
    mkdirSync(tree);
    mkdirSync(join(root, 'patches'));
    writeFileSync(join(tree, 'a.h'), `${MIT}\n`);
    writeFileSync(join(root, 'patches', '0001-one.patch'), 'patch one\n');
    writeFileSync(join(root, 'patches', 'README.md'), 'not a patch\n');
    writeFileSync(join(tree, 'PROVENANCE.json'), manifest(['0001-one.patch']));
    assert.equal(run(tree).status, 0);
    writeFileSync(join(root, 'patches', '0002-two.patch'), 'patch two\n');
    const unlisted = run(tree, '--fix');
    assert.equal(unlisted.status, 1);
    assert.match(unlisted.err, /^\.\.\/patches\/0002-two\.patch: patch-not-listed:/m);
    writeFileSync(join(tree, 'PROVENANCE.json'), manifest(['0001-one.patch', '0002-two.patch', '0003-gone.patch']));
    const missing = run(tree);
    assert.equal(missing.status, 1);
    assert.match(missing.err, /^\.\.\/patches\/0003-gone\.patch: patch-missing:/m);
    assert.equal(readFileSync(join(root, 'patches', '0001-one.patch'), 'utf8'), 'patch one\n');
  } finally {
    rmSync(root, {recursive: true, force: true});
  }
});

test('an unreadable manifest is a usage error, not a pass', () => {
  withTree({'a.h': `${MIT}\n`}, undefined, root => {
    const absent = run(root);
    assert.equal(absent.status, 2);
    assert.match(absent.err, /cannot read manifest/);
  });
  withTree({'a.h': `${MIT}\n`}, '{"schemaVersion": 2, "files": {}}', root => assert.equal(run(root).status, 2));
  withTree({'a.h': `${MIT}\n`}, '{"schemaVersion": 1, "files": [], }', root => assert.equal(run(root).status, 2));
});

test('header texts per provenance', () => {
  assert.equal(headerText({provenance: 'crescent'}), 'Copyright 2026 Crescent Authors. MIT License.');
  assert.equal(headerText(CHROMIUM_ENTRY), CHROMIUM.slice(3));
  assert.equal(headerText({provenance: 'chromium', upstream: 'base/x.h'}), "Derived from base/x.h. Copyright The Chromium Authors. BSD-style license in Chromium's LICENSE.");
  assert.equal(headerText({provenance: 'apache', source: 'zigzag/Tab.swift'}), 'Derived from zigzag/Tab.swift. Licensed under the Apache License, Version 2.0.');
  assert.equal(headerText({provenance: 'third-party', license: 'OFL-1.1', source: 'x'}), null);
});

test('a crescent file that cannot hold a comment is named headerless, with its reason', () => {
  assert.equal(headerText({provenance: 'crescent', headerless: 'its text is written out as it is'}), null);
  withTree({'a.tpl': 'x\n', 'b.tpl': 'y\n'}, {
    'a.tpl': {provenance: 'crescent', headerless: 'output text'},
    'b.tpl': {provenance: 'crescent', headerless: 5},
  }, root => {
    const result = run(root);
    assert.equal(result.status, 1);
    assert.match(result.err, /^b\.tpl: invalid-entry: .*headerless/m);
    assert.doesNotMatch(result.err, /a\.tpl/);
  });
});

test('every file under chromium/crescent is in the manifest and carries its header', () => {
  const result = spawnSync(process.execPath, [tool], {cwd: repo, encoding: 'utf8'});
  assert.equal(result.status, 0, result.stderr);
  assert.match(result.stdout, /check-provenance: ok, \d+ file\(s\)/);
});
