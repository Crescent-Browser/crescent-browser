import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'vectors');
export const vectors = (name) => JSON.parse(readFileSync(join(dir, name), 'utf8'));
export const unhex = (h) => Buffer.from(h, 'hex');
