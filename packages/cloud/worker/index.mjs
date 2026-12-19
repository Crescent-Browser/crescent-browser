// Copyright 2026 Crescent Authors. MIT License.
import { WorkerEntrypoint } from 'cloudflare:workers';
import { Buffer } from 'node:buffer';
import { route, unsigned } from './transport.mjs';
import { ID22 } from '../../protocol/src/ids.mjs';
import { unb64 } from '../../protocol/src/b64.mjs';
import { validPublicKey, verify } from '../../protocol/src/crypto.mjs';
import { encode, encodeBytes } from '../../protocol/src/cjson.mjs';
import { verifyChain, ZERO_HASH } from '../../protocol/src/membership.mjs';
import { MAX_HUB_MOVES, verifyHubMoves } from '../../protocol/src/hubmove.mjs';
import { validateBillingUpdate } from '../plans.mjs';

export { HostedVault } from './vault.mjs';

const ORIGINS = new Set(['https://sync.crescentbrowser.com', 'https://sync-dev.crescentbrowser.com']);
const validAccount = (id) => typeof id === 'string' && /^[A-Za-z0-9_-]{1,128}$/.test(id);
const validId = (id) => typeof id === 'string' && ID22.test(id);
const validUuid = (id) => typeof id === 'string' && /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(id);
const DIRECTIONS = ['to-cloud', 'to-personal'];
// Why a move was stopped, for the record: a short lowercase word (Sync itself says `stalled` and `purge`).
const validReason = (reason) => typeof reason === 'string' && /^[a-z][a-z-]{0,31}$/.test(reason);
// The hosting a call is about: how many times Crescent Cloud has hosted the vault (the accounts service's hosting
// generation). A call without one is about the first hosting.
function generationOf(value) {
  if (value === undefined) return 1;
  if (!Number.isSafeInteger(value) || value < 1) throw new TypeError('invalid hosting generation');
  return value;
}
// The one argument of the two verification calls, which never throw: anything but a plain object is denied.
const argumentObject = (input) => input !== null && typeof input === 'object' && !Array.isArray(input);
// Every malformed argument is a TypeError, a malformed pin's encoding too.
function checkedPin(value) {
  let key;
  try {
    key = unb64(value, { exact: 65 });
  } catch {
    throw new TypeError('invalid transport public key');
  }
  if (!validPublicKey(key)) throw new TypeError('invalid transport public key');
  return value;
}

// Only a caller with this named service binding can invoke these methods.
export class AccountProvisioning extends WorkerEntrypoint {
  fetch() {
    return unsigned(404, 'NOT_FOUND');
  }

  async provision({ accountId, vault, founder, entitlement, generation }) {
    if (!validAccount(accountId) || !validId(vault) || !validId(founder)) throw new TypeError('invalid hosted identity');
    const verified = validateBillingUpdate(entitlement);
    return this.env.VAULTS.getByName(vault).provision({
      accountId, vault, founder, entitlement: verified, generation: generationOf(generation),
    });
  }

  async updateEntitlement({ accountId, vault, entitlement, generation }) {
    if (!validAccount(accountId) || !validId(vault)) throw new TypeError('invalid hosted identity');
    const verified = validateBillingUpdate(entitlement);
    return this.env.VAULTS.getByName(vault).updateEntitlement(accountId, vault, verified, generationOf(generation));
  }

  async announceJoin({ accountId, vault, generation }) {
    if (!validAccount(accountId) || !validId(vault)) throw new TypeError('invalid hosted identity');
    return this.env.VAULTS.getByName(vault).announceJoin(accountId, vault, generationOf(generation));
  }

  // reason 'moved' (with the move home's moveId): the vault left this generation with that move. reason 'purge': the
  // day-90 deletion of an unmoved vault, or the account's erasure (vault.mjs, retire).
  async retire({ accountId, vault, generation, reason, moveId }) {
    if (!validAccount(accountId) || !validId(vault)) throw new TypeError('invalid hosted identity');
    if (!['moved', 'purge'].includes(reason) || (reason === 'moved' ? !validUuid(moveId) : moveId !== undefined))
      throw new TypeError('invalid retirement reason');
    return this.env.VAULTS.getByName(vault).retire(accountId, vault, generationOf(generation), reason, moveId);
  }

  // previousReceipt: on a to-cloud move that makes a new hosting of a vault whose earlier hosting was retired, the last
  // host.transfer receipt the accounts service published for the vault (its move home). The vault checks it.
  // member: on a move home, the ordinary member device verifyMoveMember verified for it. It alone pauses Cloud for the
  // move, and while lapsed it alone may write the export checkpoint and repair a missing Recovery Kit.
  async prepareTransfer({ accountId, vault, moveId, sourcePublicKey, destinationPublicKey, direction, entitlement, founder,
    generation, previousReceipt, member }) {
    if (!validAccount(accountId) || !validId(vault) || !validId(founder) || !validUuid(moveId) ||
        !DIRECTIONS.includes(direction)) throw new TypeError('invalid hosted transfer registration');
    const source = checkedPin(sourcePublicKey);
    const destination = destinationPublicKey === undefined ? undefined : checkedPin(destinationPublicKey);
    if (direction === 'to-personal' && !destination) throw new TypeError('missing destination public key');
    if (direction === 'to-personal' ? !validId(member) : member !== undefined) throw new TypeError('invalid move member');
    const verified = direction === 'to-cloud' ? validateBillingUpdate(entitlement) : undefined;
    return this.env.VAULTS.getByName(vault).prepareTransfer({
      accountId, vault, founder, moveId, source, destination, direction, entitlement: verified,
      generation: generationOf(generation), previousReceipt, member,
    });
  }

  // Closes a move unless it already ended, and answers its outcome (vault.mjs, stop).
  async stop({ accountId, vault, generation, moveId, direction, reason }) {
    if (!validAccount(accountId) || !validId(vault) || !validUuid(moveId) || !DIRECTIONS.includes(direction) ||
        !validReason(reason)) throw new TypeError('invalid hosted transfer stop');
    return this.env.VAULTS.getByName(vault).stop({
      accountId, vault, generation: generationOf(generation), moveId, direction, reason,
    });
  }

  // A move's outcome by its id, across later bookings, retirement, the purge and the account's erasure.
  async outcome({ accountId, vault, moveId }) {
    if (!validAccount(accountId) || !validId(vault) || !validUuid(moveId)) throw new TypeError('invalid hosted transfer outcome');
    return this.env.VAULTS.getByName(vault).outcome({ accountId, vault, moveId });
  }

  // The accounts service recorded a move's outcome.
  async ack({ accountId, vault, moveId }) {
    if (!validAccount(accountId) || !validId(vault) || !validUuid(moveId)) throw new TypeError('invalid hosted transfer ack');
    return this.env.VAULTS.getByName(vault).ack({ accountId, vault, moveId });
  }

  // A personal Hub may have acquired authority in a desktop-to-desktop move (hub.move records). Prove that terminal
  // authority before Accounts binds the vault. Never throws: a malformed argument answers UNAUTHORIZED, a missing or
  // null one too.
  verifyPlacementClaim(input) {
    const denied = { ok: false, error: 'UNAUTHORIZED' };
    if (!argumentObject(input)) return denied;
    const { accountId, vault, installation, sourcePublicKey, record, membership, moves, proof, lastMoveId } = input;
    if (!validAccount(accountId) || !validId(vault) || !validUuid(lastMoveId) ||
        !validUuid(installation) ||
        !Array.isArray(membership) || !Array.isArray(moves) || moves.length < 1 || moves.length > MAX_HUB_MOVES ||
        moves[0]?.prev !== ZERO_HASH || moves.some((move, i) => move?.index !== i + 1) ||
        moves.at(-1).moveId !== lastMoveId) return denied;
    try {
      if (record?.type !== 'vault.create' || record.vault !== vault || encode(record) !== encode(membership[0])) return denied;
      const chain = verifyChain(membership);
      if (chain.vault !== vault) return denied;
      const founderKey = unb64(record.publicKey, { exact: 65 });
      const source = unb64(checkedPin(sourcePublicKey), { exact: 65 });
      const current = verifyHubMoves({ membership, pinned: founderKey, moves });
      if (!current.ok || current.index !== moves.length || moves[0].from !== record.device || !current.hubKey.equals(source))
        return denied;
      const challenge = Buffer.concat([Buffer.from('crescent/v2/hosted-claim\0'), encodeBytes({ account: accountId, installation, vault })]);
      if (!verify(source, challenge, unb64(proof, { exact: 64 }))) return denied;
      return { ok: true, founder: record.device };
    } catch {
      return denied;
    }
  }

  // Generation-scoped: names the hosting the move is booked in. Never throws: a malformed argument answers UNAUTHORIZED,
  // a missing or null one too.
  async verifyMoveMember(input) {
    const denied = { ok: false, error: 'UNAUTHORIZED' };
    if (!argumentObject(input)) return denied;
    const { accountId, vault, moveId, installation, sourcePublicKey, destinationPublicKey, device, proof, generation } = input;
    if (!validAccount(accountId) || !validId(vault) || !validUuid(moveId) || !validUuid(installation) || !validId(device))
      return denied;
    let hosting;
    try {
      hosting = generationOf(generation);
      checkedPin(sourcePublicKey);
      checkedPin(destinationPublicKey);
      unb64(proof, { exact: 64 });
    } catch {
      return denied;
    }
    if (sourcePublicKey === destinationPublicKey) return denied;
    return this.env.VAULTS.getByName(vault).verifyMoveMember({
      accountId, vault, moveId, installation, sourcePublicKey, destinationPublicKey, device, proof, generation: hosting,
    });
  }
}

export default {
  fetch(request, env) {
    const url = new URL(request.url);
    if (!ORIGINS.has(env.SYNC_ORIGIN) || url.origin !== env.SYNC_ORIGIN) return unsigned(404, 'NOT_FOUND');
    const target = route(url);
    if (!target) return unsigned(404, 'NOT_FOUND');
    return env.VAULTS.getByName(target.vault).fetch(request);
  },
};
