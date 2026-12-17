// Copyright 2026 Crescent Authors. MIT License.
// The accounts service's side of a move of the whole Hub, played for the interop tests against the real sync Worker (native-interop.test.mjs and
// phone-interop.test.mjs): what POST /api/hosted-hub/move does, on the Worker's service binding. It books a move, stops it, and publishes its receipt.
// `cloud.rpc(path, input)` calls that binding; `accountId` owns the vault and `installation` is the computer that moves it.
import assert from 'node:assert/strict';

export const paid = () => ({ revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: Date.now() + 3600000 });

export function accountsService(cloud, { accountId, installation }) {
  const moves = new Map();    // move id -> {vault, direction}
  const founders = new Map(); // vault -> the device that founded it
  const retired = new Map();  // vault -> what its next hosting starts from: a move home retires the one before
  const published = [];
  const answer = (status, body) => ({ status, body });
  const outcomeOf = async (move, moveId) => (await cloud.rpc('/outcome', { accountId, vault: move.vault, moveId })).outcome;
  async function ask(request) {
    const { action, moveId } = request;
    if (action === 'prepare') {
      const { vault, direction, device, sourcePublicKey, destinationPublicKey } = request;
      const home = direction === 'to-personal';
      if (!founders.has(vault)) founders.set(vault, device);
      if (home) {
        const member = await cloud.rpc('/verifyMoveMember', { accountId, vault, moveId, installation, sourcePublicKey,
          destinationPublicKey, device, proof: request.memberProof });
        if (!member.ok) return answer(403, { error: 'member_proof_required' });
      }
      const booked = await cloud.rpc('/prepareTransfer', { accountId, vault, founder: founders.get(vault), moveId, sourcePublicKey, direction,
        ...(home ? { destinationPublicKey, member: device } : { entitlement: paid(), ...retired.get(vault) }) });
      if (!booked.ok) return answer(409, { error: booked.error === 'MOVE_CANCELLED' ? 'move_cancelled' : 'move_retry', sync: booked.error });
      moves.set(moveId, { vault, direction });
      return answer(200, { phase: 'prepared', hubPublicKey: booked.hubPublicKey });
    }
    const move = moves.get(moveId) ?? { vault: request.vault, direction: 'to-cloud' };
    if (action === 'cancel') {
      const stopped = await cloud.rpc('/stop', { accountId, vault: move.vault, moveId, direction: move.direction, reason: request.reason });
      if (!stopped.ok) return answer(409, { error: 'move_retry', sync: stopped.error });
      return stopped.outcome.result === 'committed' ? answer(409, { error: 'move_finished' }) : answer(200, { phase: 'cancelled' });
    }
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
  // What GET /api/hosted-hub/handover?after=<index> answers the account's devices: the published receipts after that index, eight to a page. The phone
  // reads `moves` and `more`.
  function handover(after = 0) {
    if (!published.length) return answer(404, { error: 'not_found' });
    const last = published.at(-1).payload;
    const later = published.filter(receipt => receipt.payload.index > after);
    return answer(200, { hosting: 'cloud', relationship: 'owner', vault: last.vault, hubPublicKey: last.destination, moves: later.slice(0, 8),
      more: later.length > 8 });
  }
  return { ask, handover, published, founders };
}
