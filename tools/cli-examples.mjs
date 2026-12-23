// Copyright 2026 Crescent Authors. MIT License.
// Takes the examples of the `crescent` tool out of the skill and the manual, as they are written there: for tests/skill_examples.test.mjs, which runs them with a
// stand-in for `crescent`, and tools/chromium-cli-examples-live-smoke.mjs, which runs them with a browser.

// The whole scripts of a guide: {name: text}. The second line of each names it ("# read-table.sh <address>: …").
export function exampleScripts(markdown) {
  const scripts = {};
  for (const [, text] of markdown.matchAll(/^```sh\n(#!\/bin\/sh\n[\s\S]*?)^```$/gm)) {
    const name = /^#!\/bin\/sh\n# ([a-z-]+\.sh) /.exec(text)?.[1];
    if (!name || scripts[name]) throw new Error('a script with no name of its own: ' + text.slice(0, 80));
    scripts[name] = text;
  }
  return scripts;
}

// The `sh` blocks under one heading, up to the next heading of any level.
export function shellBlocks(markdown, heading) {
  const parts = markdown.split(/^(#{1,6} .*)$/m);
  const at = parts.findIndex((part, index) => index % 2 === 1 && part.replace(/^#+ /, '') === heading);
  if (at < 0) throw new Error('no heading "' + heading + '"');
  return [...parts[at + 1].matchAll(/^```sh\n([\s\S]*?)^```$/gm)].map(match => match[1]);
}
