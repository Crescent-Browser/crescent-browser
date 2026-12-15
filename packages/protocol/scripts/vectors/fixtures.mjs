// Copyright 2026 Crescent Authors. MIT License.
// Deterministic keys and ids for the vectors. Every secret here is a TEST value derived from a label.
import { keypairFromScalar, sha256 } from '../../src/crypto.mjs';
import { deviceIdOf, vaultIdOf } from '../../src/ids.mjs';
import { b64url } from '../../src/b64.mjs';

export const label = (s) => sha256(Buffer.from('crescent-vector:' + s));
export function key(name) {
  const k = keypairFromScalar(label('key:' + name));
  return { ...k, device: deviceIdOf(k.publicKey), name };
}
// The vault id is derived from the founder's key and a nonce carried by the founding record (SPEC 4.4).
export const VAULT_NONCE = label('vault-nonce').subarray(0, 16);
export const VAULT = vaultIdOf(key('desktop').publicKey, VAULT_NONCE);
export const vaultKey = (epoch) => label(`vault-key:${epoch}`);
export const fixedNonce = (s) => label('nonce:' + s).subarray(0, 12);
export const ephemeral = (s) => keypairFromScalar(label('ephemeral:' + s));
export const hexOf = (b) => Buffer.from(b).toString('hex');

export const cmd = (id, ops, actor = 'user') => ({ v: 2, id, actor: { type: actor }, cause: 'cause-' + id, ops });
export const create = (id, type, parent, pos, extra = {}) => ({ op: 'node.create', id, type, parent, pos, ...extra });
export const move = (id, parent, pos) => ({ op: 'node.move', id, parent, pos });
export const profile = (id, name = 'Personal') => create(id, 'profile', 'root', 'i', { meta: { name } });
export const space = (id, parent, name = 'Home', pos = 'i') => create(id, 'space', parent, pos, { meta: { name } });
export const folder = (id, parent, name, pos = 'i') => create(id, 'folder', parent, pos, { meta: { name } });
export const pin = (id, parent, url, title, pos = 'i') => create(id, 'pin', parent, pos, { content: { url, title } });
export const tab = (id, parent, url, title, pos = 'i') => create(id, 'tab', parent, pos, { content: { url, title } });
export const splitOf = (id, parent, children, ratios, pos = 'i', orientation = 'horizontal') =>
  create(id, 'split', parent, pos, { layout: { orientation, children, ratios, focus: children[0] ?? null } });
