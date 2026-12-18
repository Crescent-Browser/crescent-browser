// Copyright 2026 Crescent Authors. MIT License.
// The accounts service's side of a move of the whole Hub, played for the interop tests against the real sync Worker (native-interop.test.mjs and
// phone-interop.test.mjs): what POST /api/hosted-hub/move does, on the Worker's service binding. It books a move, stops it, and publishes its receipt.
// `lookup` is the part of POST /api/hub-setup that says where the account is placed, which every booking and every cancel has to name.
// `cloud.rpc(path, input)` calls that binding; `accountId` owns the vault and `installation` is the computer that moves it.
import assert from 'node:assert/strict';
import { randomUUID } from 'node:crypto';
import { unb64 } from '../../protocol/src/b64.mjs';
import { encodeBytes } from '../../protocol/src/cjson.mjs';
import { verify } from '../../protocol/src/crypto.mjs';

export const paid = () => ({ revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: Date.now() + 3600000 });

export function accountsService(cloud, { accountId, installation }) {
  const moves = new Map();    // move id -> {vault, direction, relationship, sequence}
  const founders = new Map(); // vault -> the device that founded it
  const retired = new Map();  // vault -> what its next hosting starts from: a move home retires the one before
  const published = [];
  const relationship = randomUUID();
  let unbooked = 0;           // moves cancelled before they were booked: each advances the placement
  const sequence = () => published.length + unbooked;
  const lookup = () => ({ status: 200, body: { role: 'host', hosting: 'local', relationship, ready: true, initialized: true, canRelease: false,
    moveSeq: sequence(), move: null } });
  // That the account founded a vault it has not hosted: the founder's claim. For a Hub that took over from another computer the Worker's own check of its chain and moves.
  const founded = async ({ vault, sourcePublicKey, record, membership, moves, proof }) => {
    if (record?.type !== 'vault.create' || record.vault !== vault || typeof proof !== 'string') return null;
    if (moves) {
      const claim = await cloud.rpc('/verifyPlacementClaim', { accountId, vault, installation, sourcePublicKey, record, membership, moves, proof,
        lastMoveId: moves.at(-1)?.moveId });
      return claim.ok ? claim.founder : null;
    }
    const claim = Buffer.concat([Buffer.from('crescent/v2/hosted-claim\0'), encodeBytes({ account: accountId, installation, vault })]);
    return record.publicKey === sourcePublicKey && verify(unb64(sourcePublicKey), claim, unb64(proof)) ? record.device : null;
  };
  // GET /api/hosted-hub/handover?after=<index>: the published receipts, eight to a page.
  const handover = (after = 0) => {
    if (!published.length) return answer(404, { error: 'not_found' });
    const last = published.at(-1).payload;
    const later = published.filter(receipt => receipt.payload.index > after);
    return answer(200, { hosting: 'cloud', relationship, vault: last.vault, hubPublicKey: last.destination, moves: later.slice(0, 8), more: later.length > 8 });
  };
  const names = request => typeof request.relationship === 'string' && Number.isSafeInteger(request.sequence) && request.sequence >= 0;
  // The Worker's own check that a member of the vault asks to take it.
  const member = async ({ vault, moveId, sourcePublicKey, destinationPublicKey, device, memberProof }) =>
    (await cloud.rpc('/verifyMoveMember', { accountId, vault, moveId, installation, sourcePublicKey, destinationPublicKey, device, proof: memberProof })).ok;
  const answer = (status, body) => ({ status, body });
  const outcomeOf = async (move, moveId) => (await cloud.rpc('/outcome', { accountId, vault: move.vault, moveId })).outcome;
  async function ask(request) {
    const { action, moveId } = request;
    if (action === 'prepare') {
      const { vault, direction, device, sourcePublicKey, destinationPublicKey } = request;
      const home = direction === 'to-personal';
      if (!names(request)) return answer(400, { error: 'invalid_move' });
      const kept = moves.get(moveId) ?? { relationship, sequence: sequence() };
      if (kept.relationship !== request.relationship || kept.sequence !== request.sequence) return answer(409, { error: 'move_conflict' });
      if (!home && !founders.has(vault)) {
        const founder = await founded(request);
        if (!founder) return answer(403, { error: 'founder_proof_required' });
        founders.set(vault, founder);
      }
      if (home && !await member(request)) return answer(403, { error: 'member_proof_required' });
      const booked = await cloud.rpc('/prepareTransfer', { accountId, vault, founder: founders.get(vault), moveId, sourcePublicKey, direction,
        ...(home ? { destinationPublicKey, member: device } : { entitlement: paid(), ...retired.get(vault) }) });
      if (!booked.ok) return answer(409, { error: booked.error === 'MOVE_CANCELLED' ? 'move_cancelled' : 'move_retry', sync: booked.error });
      moves.set(moveId, { vault, direction, relationship: request.relationship, sequence: request.sequence });
      return answer(200, { phase: 'prepared', hubPublicKey: booked.hubPublicKey });
    }
    let move = moves.get(moveId);
    if (action === 'cancel') {
      if (!move) {
        const { direction } = request;
        if (!direction || !names(request) || request.relationship !== relationship || request.sequence !== sequence()) return answer(409, { error: 'move_conflict' });
        if (direction === 'to-personal') {
          if (!['vault', 'device', 'sourcePublicKey', 'destinationPublicKey'].every(field => typeof request[field] === 'string'))
            return answer(409, { error: 'move_conflict' });
          if (!await member(request)) return answer(403, { error: 'member_proof_required' });
        }
        move = { vault: request.vault, direction, relationship, sequence: request.sequence };
        moves.set(moveId, move);
        unbooked++;
      }
      const stopped = await cloud.rpc('/stop', { accountId, vault: move.vault, moveId, direction: move.direction, reason: request.reason });
      if (!stopped.ok) return answer(409, { error: 'move_retry', sync: stopped.error });
      return stopped.outcome.result === 'committed' ? answer(409, { error: 'move_finished' }) : answer(200, { phase: 'cancelled' });
    }
    if (!move) return answer(409, { error: 'move_conflict' });
    const outcome = await outcomeOf(move, moveId);
    if (action === 'progress') return outcome?.result === 'open' ? answer(200, { phase: 'prepared' }) : answer(409, { error: 'move_conflict' });
    if (outcome?.result !== 'committed') return answer(409, { error: 'receipt_unconfirmed' });
    if (outcome.receipt) {
      published.push(outcome.receipt);
      if (move.direction === 'to-personal')
        retired.set(move.vault, { generation: (retired.get(move.vault)?.generation ?? 1) + 1, previousReceipt: outcome.receipt });
      assert.equal((await cloud.rpc('/ack', { accountId, vault: move.vault, moveId })).ok, true);
    }
    return answer(200, { phase: 'committed' });
  }
  return { ask, lookup, handover, published, founders, unbooked: () => unbooked };
}
