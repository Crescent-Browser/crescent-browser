// Rules of Settings > Mods that live in Chromium-only sources, which this checkout cannot compile without Chromium: each is a wiring that was wrong once.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";

const read = (path) => readFileSync(new URL(`../${path}`, import.meta.url), "utf8");
// The text of the function or block that starts with `opening`, up to the first line that closes it at `indent`.
function block(text, opening, indent = "") {
  const start = text.indexOf(opening);
  assert.notEqual(start, -1, `missing: ${opening}`);
  const end = text.indexOf(`\n${indent}}`, start);
  assert.notEqual(end, -1, `unclosed: ${opening}`);
  return text.slice(start, end);
}

test("an approval's worker is handed the file runner and asks for no config service", () => {
  const prompt = read("chromium/crescent/code_trust_prompt.cc");
  const worker = block(prompt, "void PrepareNow(");
  assert.doesNotMatch(worker, /FileRunner\(\)|ConfigService/);
  assert.match(worker, /if \(!files->PostTask\(/);
  assert.match(block(prompt, "void StartApproval("), /const scoped_refptr<base::SequencedTaskRunner> files = FileRunner\(\);/);
});

test("the mods engine names the file layer it includes", () => {
  const gn = read("chromium/crescent/BUILD.gn");
  assert.match(block(gn, 'source_set("mods_engine")', "  "), /deps = \[[^\]]*":fs_core"/);
});

test("what waits is listed again after each change, and every version has a row", () => {
  const settings = read("chromium/crescent/settings_view.cc");
  const card = block(settings, "void CodeFromElsewhereCard()", "  ");
  assert.match(card, /AddQuarantineChangedCallback\(/);
  assert.doesNotMatch(card, /shown > \d+/);
  assert.match(settings, /if \(moved && section == kPageMods\) code_waiting_requested_ = false;/);
  const prompt = read("chromium/crescent/code_trust_prompt.cc");
  for (const opening of ["void AddModFromElsewhere(", "void OnApproved("]) assert.match(block(prompt, opening), /QuarantineListeners\(\)\.Notify\(\);/);
});

test("an unloaded Profile takes its rows out of config-status.json", () => {
  assert.match(block(read("chromium/crescent/mods_service.cc"), "void ModsService::Shutdown()"), /SetModStatuses\([^;]*, \{\}\);/);
});
