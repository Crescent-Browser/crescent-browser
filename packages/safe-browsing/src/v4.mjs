// Copyright 2026 Crescent Authors. MIT License.
// The Safe Browsing v4 messages Chromium sends and reads (components/safe_browsing/core/browser/db/
// safebrowsing.proto): threatListUpdates:fetch and fullHashes:find. Field numbers are that file's.
import { ProtoError, Writer, all, decode, first, varints } from './proto.mjs';

export const ThreatType = Object.freeze({
  MALWARE_THREAT: 1,
  SOCIAL_ENGINEERING_PUBLIC: 2,
  UNWANTED_SOFTWARE: 3,
  SOCIAL_ENGINEERING: 5,
  MALICIOUS_BINARY: 7,
});
export const ThreatEntryType = Object.freeze({ URL: 1 });
export const ResponseType = Object.freeze({ PARTIAL_UPDATE: 1, FULL_UPDATE: 2 });
export const CompressionType = Object.freeze({ RAW: 1, RICE: 2 });

// FetchThreatListUpdatesRequest: list_update_requests = 3 { threat_type = 1, platform_type = 2,
// state = 3, threat_entry_type = 5 }. Client info and constraints are not needed here.
export function decodeUpdateRequest(bytes) {
  const request = decode(bytes);
  return all(request, 3).map((raw) => {
    if (!(raw instanceof Uint8Array)) throw new ProtoError('bad list request');
    const list = decode(raw);
    const state = first(list, 3);
    return {
      threatType: varintOf(list, 1),
      platformType: varintOf(list, 2),
      threatEntryType: varintOf(list, 5),
      state: state instanceof Uint8Array ? state : new Uint8Array(0),
    };
  });
}

// FindFullHashesRequest: threat_info = 3 { threat_types = 1, platform_types = 2,
// threat_entries = 3 { hash = 1 }, threat_entry_types = 4 }.
export function decodeFindFullHashesRequest(bytes) {
  const request = decode(bytes);
  const info = first(request, 3);
  if (!(info instanceof Uint8Array)) throw new ProtoError('no threat info');
  const fields = decode(info);
  return {
    threatTypes: varints(fields, 1),
    platformTypes: varints(fields, 2),
    threatEntryTypes: varints(fields, 4),
    prefixes: all(fields, 3).map((entry) => {
      if (!(entry instanceof Uint8Array)) throw new ProtoError('bad threat entry');
      const hash = first(decode(entry), 1);
      if (!(hash instanceof Uint8Array)) throw new ProtoError('threat entry without a hash');
      return hash;
    }),
  };
}

function varintOf(fields, field) {
  const value = first(fields, field);
  if (value !== undefined && typeof value !== 'number') throw new ProtoError('expected a varint');
  return value ?? 0;
}

// Whole seconds, rounded down: nothing is cached past the time Web Risk gave.
const duration = (seconds) => new Writer().varint(1, Math.max(0, Math.floor(seconds)));

// ThreatEntrySet: compression_type = 1, raw_hashes = 2 { prefix_size = 1, raw_hashes = 2 },
// raw_indices = 3 { indices = 1 }, rice_hashes = 4, rice_indices = 5.
function entrySet(set) {
  const out = new Writer();
  if (set.rawHashes) {
    out.varint(1, CompressionType.RAW)
      .message(2, new Writer().varint(1, set.rawHashes.prefixSize).bytes(2, set.rawHashes.hashes));
  } else if (set.rawIndices) {
    const indices = new Writer();
    for (const index of set.rawIndices) indices.varint(1, index);
    out.varint(1, CompressionType.RAW).message(3, indices);
  } else if (set.riceHashes || set.riceIndices) {
    const rice = set.riceHashes ?? set.riceIndices;
    const encoding = new Writer()
      .varint(1, rice.firstValue)
      .varint(2, rice.riceParameter)
      .varint(3, rice.entryCount)
      .bytes(4, rice.encodedData);
    out.varint(1, CompressionType.RICE).message(set.riceHashes ? 4 : 5, encoding);
  } else {
    throw new ProtoError('empty entry set');
  }
  return out;
}

// FetchThreatListUpdatesResponse: list_update_responses = 1 { threat_type = 1,
// threat_entry_type = 2, platform_type = 3, response_type = 4, additions = 5, removals = 6,
// new_client_state = 7, checksum = 8 { sha256 = 1 } }, minimum_wait_duration = 2.
export function encodeUpdateResponse({ lists, minimumWaitSeconds }) {
  const out = new Writer();
  for (const list of lists) {
    const entry = new Writer()
      .varint(1, list.threatType)
      .varint(2, list.threatEntryType)
      .varint(3, list.platformType)
      .varint(4, list.responseType);
    for (const set of list.additions) entry.message(5, entrySet(set));
    for (const set of list.removals) entry.message(6, entrySet(set));
    entry.bytes(7, list.newClientState);
    if (list.checksum) entry.message(8, new Writer().bytes(1, list.checksum));
    out.message(1, entry);
  }
  if (minimumWaitSeconds !== undefined) out.message(2, duration(minimumWaitSeconds));
  return out.finish();
}

// FindFullHashesResponse: matches = 1 { threat_type = 1, platform_type = 2, threat = 3 { hash = 1 },
// cache_duration = 5, threat_entry_type = 6 }, minimum_wait_duration = 2,
// negative_cache_duration = 3 (always set: Chromium expects it).
export function encodeFindFullHashesResponse({ matches, negativeCacheSeconds, minimumWaitSeconds }) {
  const out = new Writer();
  for (const match of matches) {
    out.message(1, new Writer()
      .varint(1, match.threatType)
      .varint(2, match.platformType)
      .message(3, new Writer().bytes(1, match.hash))
      .message(5, duration(match.cacheSeconds))
      .varint(6, match.threatEntryType));
  }
  if (minimumWaitSeconds !== undefined) out.message(2, duration(minimumWaitSeconds));
  out.message(3, duration(negativeCacheSeconds));
  return out.finish();
}
