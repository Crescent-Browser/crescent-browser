// Copyright 2026 Crescent Authors. MIT License.
import { encode } from './cjson.mjs';
import { sha256 } from './crypto.mjs';
import { ProtocolError } from './envelope.mjs';
import { verifyHostingCheckpoint, verifyHostingOffer, verifyHostingReceipt } from './hosting-transfer.mjs';
import { MAX_BLOB_BYTES } from './refhub.mjs';

const HASH = /^[a-f0-9]{64}$/;
const PAGE_SIZE = 256;
const RECHECK_FILES = new Set(['BAD_HOSTING_TRANSFER', 'BLOB_MISMATCH', 'NOT_READY', 'UNAVAILABLE']);
const refusal = (phase, error) => ({ ok: false, phase, error });
const matches = (a, b) => encode(a) === encode(b);

// Each adapter authenticates every call and verifies its pinned transport response.
// The caller persists intent, membership, checkpoint and the optional copy cursor
// before starting. The cursor is an optimization: all durable steps accept retries.
export async function copyAndSwitchHosting({ source, target, intent, membership, checkpoint, previous, progress }) {
  let phase = 'freeze';
  const { moveId } = intent.payload;
  const expected = { source: source.publicKey, destination: target.publicKey, previous };
  try {
    if (target.preflight) {
      phase = 'preflight';
      const ready = await target.preflight({ intent, membership, checkpoint });
      if (!ready.ok) return refusal(phase, ready.error);
      phase = 'freeze';
    }
    const frozen = await source.transfer('freeze', { intent });
    if (!frozen.ok) return refusal(phase, frozen.error);
    const { offer } = frozen;
    verifyHostingOffer(offer, membership, expected);
    verifyHostingCheckpoint(offer, membership, checkpoint);
    if (!matches(offer.payload, intent.payload) || offer.memberSignature !== intent.memberSignature)
      return refusal(phase, 'BAD_HOSTING_TRANSFER');

    phase = 'prepare';
    const prepared = await target.transfer('prepare', { offer, membership, checkpoint });
    if (!prepared.ok) return refusal(phase, prepared.error);
    let receipt = prepared.receipt;
    if (!receipt) {
      phase = 'copy';
      let after = (await progress?.read(moveId)) ?? '';
      if (after !== '' && (typeof after !== 'string' || !HASH.test(after))) return refusal(phase, 'BAD_REQUEST');
      for (;;) {
        const page = await source.listBlobs(after, PAGE_SIZE);
        if (!page.ok) return refusal(phase, page.error);
        if (!Array.isArray(page.blobs) || page.blobs.length > PAGE_SIZE ||
            typeof page.more !== 'boolean' || (page.more && !page.blobs.length))
          return refusal(phase, 'BAD_HOSTING_TRANSFER');
        for (const entry of page.blobs) {
          const { hash, bytes } = entry ?? {};
          if (typeof hash !== 'string' || !HASH.test(hash) || hash <= after ||
              !Number.isSafeInteger(bytes) || bytes < 1 || bytes > MAX_BLOB_BYTES)
            return refusal(phase, 'BAD_HOSTING_TRANSFER');
          const file = await source.getBlob(hash);
          if (!file.ok) return refusal(phase, file.error);
          if (!Buffer.isBuffer(file.bytes) || file.bytes.length !== bytes || sha256(file.bytes).toString('hex') !== hash)
            return refusal(phase, 'BLOB_MISMATCH');
          const staged = await target.transfer('stage', { moveId, hash, bytes: file.bytes });
          if (!staged.ok) return refusal(phase, staged.error);
          after = hash;
          await progress?.write(moveId, after);
        }
        if (!page.more) break;
      }

      phase = 'activate';
      const activated = await target.transfer('activate', { moveId });
      if (!activated.ok) {
        // Acknowledged bytes can disappear before activation verifies the physical store.
        if (RECHECK_FILES.has(activated.error)) await progress?.write(moveId, '');
        return refusal(phase, activated.error);
      }
      receipt = activated.receipt;
    }
    phase = 'complete';
    verifyHostingReceipt(receipt, membership, expected);
    if (!matches(receipt.payload, offer.payload) || receipt.memberSignature !== offer.memberSignature ||
        receipt.sourceSignature !== offer.sourceSignature) return refusal(phase, 'BAD_HOSTING_TRANSFER');
    let completed;
    try {
      completed = await source.transfer('complete', { receipt });
    } catch {
      return { ...refusal(phase, 'UNAVAILABLE'), receipt };
    }
    // The target receipt already establishes authority. Present it to the caller
    // even if the old source needs another attempt to store its final receipt.
    return completed.ok ? { ok: true, receipt } : { ...refusal(phase, completed.error), receipt };
  } catch (error) {
    if (error instanceof ProtocolError) return refusal(phase, error.code);
    throw error;
  }
}
