// Copyright 2026 Crescent Authors. MIT License.
import { readFileSync, readdirSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { join, dirname } from 'node:path';
import { validate } from './validate.mjs';

const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'schema');
export const registry = Object.fromEntries(readdirSync(dir).filter((f) => f.endsWith('.json')).map((f) => [f, JSON.parse(readFileSync(join(dir, f), 'utf8'))]));
// check('envelope.json', value) or check('transport.json#/$defs/receipt', value) -> list of error strings ([] when valid)
export function check(ref, value) {
  const [file, pointer] = ref.split('#');
  const doc = registry[file];
  if (!doc) throw new Error(`unknown schema ${file}`);
  const target = pointer ? doc.$defs[pointer.replace(/^\/\$defs\//, '')] : doc;
  return validate(target, value, registry, doc);
}
