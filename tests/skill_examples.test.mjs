// Copyright 2026 Crescent Authors. MIT License.
// The scripts and program in the skills and the manual, which the C++ test of the examples (native/core/cli/test) cannot run: the JavaScript compiles and calls only
// what exists, and the shell program prints what the guide says it prints.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync, readdirSync} from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const root = new URL('..', import.meta.url);
const read = path => readFileSync(new URL(path, root), 'utf8');
const skills = 'chromium/crescent/defaults/agents/skills';
const skillGuides = readdirSync(new URL(skills, root)).flatMap(name => readdirSync(new URL(`${skills}/${name}`, root)).map(file => `${skills}/${name}/${file}`));
const guides = [...skillGuides, ...readdirSync(new URL('docs/manual', root)).map(file => `docs/manual/${file}`)].filter(path => path.endsWith('.md'));
// Also a fence inside a list, which is indented.
const blocks = guides.flatMap(path => [...read(path).matchAll(/^[ \t]*```(\S+)[^\n]*\n([\s\S]*?)^[ \t]*```[ \t]*$/gm)].map(match => ({path, language: match[1], text: match[2]})));
const scripts = blocks.filter(block => block.language === 'js' || block.language === 'javascript');
// Permission to methods, as mod_permissions.h has it.
const unlocks = new Map([...read('native/core/config/mod_permissions.h').matchAll(/\{"([a-z._]+)", "[^"]*", "([^"]+)"/g)].map(match => [match[1], match[2].split(', ')]));
// What the guide's own boost.toml or manifest.json allows.
const allowedBy = (path, language, pattern) => {
  const found = blocks.filter(block => block.path === path && block.language === language).map(block => pattern.exec(block.text)).find(Boolean);
  return new Set(found ? [...found[1].matchAll(/"([a-z._]+)"/g)].flatMap(match => unlocks.get(match[1]) ?? []) : []);
};

test('every script in a guide compiles', () => {
  assert.ok(scripts.length >= 4, 'the guides have scripts');
  for (const {path, text} of scripts) assert.doesNotThrow(() => new vm.Script(text, {filename: path}), path);
});

test('a boost script calls only what the shim gives it and its boost.toml allows', () => {
  const shim = read('chromium/crescent/superboost_shim.cc');
  const given = new Set([...shim.matchAll(/call\('([a-z]+\.[a-zA-Z]+)'/g)].map(match => match[1]));
  given.add('onCommand.addListener').add('onCommand.removeListener');
  const free = /^(theme|storage|onCommand)\./;
  let calls = 0;
  for (const {path, text} of scripts) {
    const allowed = allowedBy(path, 'toml', /^permissions = \[(.*)\]$/m);
    for (const [, call] of text.matchAll(/(?<![.\w])crescent\.((?:theme|storage|spaces|tabs|pins|folders|onCommand)\.[a-zA-Z]+)\(/g)) {
      ++calls;
      assert.ok(given.has(call), `${path}: crescent.${call}`);
      assert.ok(free.test(call) || allowed.has(call), `${path}: crescent.${call} without its permission`);
    }
  }
  assert.ok(calls > 0);
});

test('a mod script calls only what its manifest allows', () => {
  let calls = 0;
  for (const {path, text} of scripts) {
    // The manifest's "crescent" object is the one that holds "v".
    const allowed = allowedBy(path, 'json', /"crescent": \{[\s\S]*?"permissions": \[([^\]]*)\]/);
    for (const [, call] of text.matchAll(/chrome\.crescent\.([a-z]+\.[a-zA-Z]+)/g)) {
      ++calls;
      assert.ok(call === 'theme.get' || call === 'theme.onChanged' || allowed.has(call), `${path}: chrome.crescent.${call} without its permission`);
    }
  }
  assert.ok(calls > 0);
});

test('the program of a page guide prints the data the guide shows', {skip: process.platform === 'win32'}, () => {
  const programs = blocks.filter(block => block.language === 'sh' && /crescent-make-page|manual\/pages\.md/.test(block.path) && block.text.includes('# scripts/'));
  assert.ok(programs.length >= 2, 'the page skill has its two programs');
  for (const {path, text} of programs) {
    const printed = JSON.parse(execFileSync('/bin/sh', ['-c', text], {encoding: 'utf8'}));
    const shown = blocks.filter(block => block.path === path && block.language === 'json').map(block => JSON.parse(block.text));
    assert.ok(shown.some(data => JSON.stringify(data) === JSON.stringify(printed)), path);
  }
});
