/* Copyright 2026 Crescent Authors. MIT License.
 *
 * The public C interface of the Crescent sync core (protocol v2, see packages/protocol/SPEC.md).
 *
 * Built for Swift (C++ interop is NOT needed to call it), Objective-C++, Chromium and tests:
 *   - plain C types only; no C++ exceptions cross this boundary, no raw pointers into the core's memory;
 *   - every call returns a crescent_status (misuse, crypto or storage failure) and, where there is a result,
 *     fills a crescent_buffer with UTF-8 JSON that the caller frees with crescent_buffer_free();
 *   - what the PROTOCOL decides (a refused command, STALE_CURSOR, a bad pairing code) is not a status: it is in
 *     the result JSON as {"ok":false,"error":"<CODE>",...} with the codes of SPEC 10.5, so a host can switch on it;
 *   - the host supplies crypto (BoringSSL in Chromium, CryptoKit on iOS) and a transactional key-value store
 *     (SQLite) through two small function tables, so this directory needs nothing but the C++ standard library.
 *
 * Contract: the signatures here and the JSON shapes in packages/protocol are the contract; changes to either are PRs. A function that cannot
 * run yet returns CRESCENT_ERR_UNIMPLEMENTED (none, at the moment). Calls on one core or hub object must not overlap (serialize them in the host).
 */
#ifndef CRESCENT_SYNC_H_
#define CRESCENT_SYNC_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define CRESCENT_API __declspec(dllexport)
#else
#define CRESCENT_API __attribute__((visibility("default")))
#endif

/* Bumped when a struct or function of this header changes incompatibly. */
#define CRESCENT_SYNC_ABI_VERSION 1
#define CRESCENT_PROTOCOL_MIN 2
#define CRESCENT_PROTOCOL_MAX 2

typedef enum crescent_status {
  CRESCENT_OK = 0,
  CRESCENT_ERR_INVALID_ARGUMENT = 1, /* null pointer, bad length, malformed JSON for the call */
  CRESCENT_ERR_UNIMPLEMENTED = 2,
  CRESCENT_ERR_CRYPTO = 3,           /* the host's crypto callback failed */
  CRESCENT_ERR_STORAGE = 4,          /* the host's store callback failed; nothing was committed */
  CRESCENT_ERR_OUT_OF_MEMORY = 5,
  CRESCENT_ERR_NOT_READY = 6,        /* e.g. no device key or no vault yet */
  CRESCENT_ERR_INTERNAL = 7          /* a bug; the core caught an exception or a broken invariant */
} crescent_status;

/* Bytes owned by the core, released with crescent_buffer_free. JSON results are UTF-8 without a trailing NUL
 * (data[size] is a NUL anyway, so the buffer can be used as a C string). */
typedef struct crescent_buffer {
  uint8_t* data;
  size_t size;
} crescent_buffer;

/* [implemented] */
CRESCENT_API void crescent_buffer_free(crescent_buffer* buffer);
/* [implemented] The ABI version this library was built with (compare with CRESCENT_SYNC_ABI_VERSION). */
CRESCENT_API int crescent_sync_abi_version(void);
/* [implemented] Highest protocol version both sides speak: 0 and VERSION_UNSUPPORTED details in `out`
 * when there is none. out may be NULL. SPEC 10.3. */
CRESCENT_API crescent_status crescent_protocol_negotiate(int client_min, int client_max, int hub_min, int hub_max,
                                                         int* version, crescent_buffer* out);

/* ---- host-supplied crypto -------------------------------------------------------------------------------
 * All callbacks return 0 on success. A struct_size field lets the table grow without breaking callers.
 * P-256 private keys are opaque 64-bit handles: the host may keep them in the Secure Enclave. Algorithms:
 * SHA-256, HMAC-SHA-256, AES-GCM (16- or 32-byte key, 12-byte nonce, 16-byte tag appended), ECDSA P-256/SHA-256
 * with raw r||s signatures, ECDH P-256 (x coordinate), 65-byte SEC1 uncompressed public keys. The core builds
 * HKDF and HPKE (RFC 9180, DHKEM(P-256), AES-128-GCM) on these. */
typedef struct crescent_crypto {
  size_t struct_size;
  void* user;
  int (*random_bytes)(void* user, uint8_t* out, size_t len);
  int (*sha256)(void* user, const uint8_t* data, size_t len, uint8_t out[32]);
  int (*hmac_sha256)(void* user, const uint8_t* key, size_t key_len, const uint8_t* data, size_t len, uint8_t out[32]);
  /* out has room for pt_len + 16 bytes. */
  int (*aead_seal)(void* user, const uint8_t* key, size_t key_len, const uint8_t nonce[12], const uint8_t* aad,
                   size_t aad_len, const uint8_t* pt, size_t pt_len, uint8_t* out);
  /* out has room for ct_len - 16 bytes; returns non-zero if authentication fails. */
  int (*aead_open)(void* user, const uint8_t* key, size_t key_len, const uint8_t nonce[12], const uint8_t* aad,
                   size_t aad_len, const uint8_t* ct, size_t ct_len, uint8_t* out);
  int (*p256_generate)(void* user, uint64_t* key_handle, uint8_t public_key[65]);
  /* Software keys only (tests, the Recovery Kit key). */
  int (*p256_import_scalar)(void* user, const uint8_t scalar[32], uint64_t* key_handle, uint8_t public_key[65]);
  int (*p256_sign)(void* user, uint64_t key_handle, const uint8_t* msg, size_t len, uint8_t signature[64]);
  int (*p256_ecdh)(void* user, uint64_t key_handle, const uint8_t peer_public[65], uint8_t shared[32]);
  /* Returns 0 only for a valid signature. */
  int (*p256_verify)(void* user, const uint8_t public_key[65], const uint8_t* msg, size_t len, const uint8_t signature[64]);
  void (*p256_release)(void* user, uint64_t key_handle);
  /* Returns 0 only when the 65 bytes are an uncompressed (0x04) point on the curve. Membership records are refused otherwise. */
  int (*p256_validate_public)(void* user, const uint8_t public_key[65]);
} crescent_crypto;

/* ---- host-supplied storage ------------------------------------------------------------------------------
 * A transactional key-value store (SQLite in practice). The core wraps every change of state and outbox in
 * begin/commit so that a UI change and its outgoing command commit together or not at all (ARCH-LOCAL).
 * `space` names a namespace ("meta", "outbox", "confirmed", ...). Scans visit keys with the prefix in ascending order. */
typedef int (*crescent_scan_fn)(void* ctx, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len);
typedef struct crescent_store {
  size_t struct_size;
  void* user;
  int (*begin)(void* user);
  int (*commit)(void* user);
  int (*rollback)(void* user);
  int (*put)(void* user, const char* space, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len);
  /* out->data is NULL when the key is absent. The core frees nothing the host allocated; the host allocates with
   * malloc and the core frees with free. */
  int (*get)(void* user, const char* space, const uint8_t* key, size_t key_len, crescent_buffer* out);
  int (*del)(void* user, const char* space, const uint8_t* key, size_t key_len);
  int (*scan)(void* user, const char* space, const uint8_t* prefix, size_t prefix_len, crescent_scan_fn fn, void* ctx);
} crescent_store;

/* ---- the device core (desktop, phone) -------------------------------------------------------------------- */
typedef struct crescent_core crescent_core;

CRESCENT_API crescent_status crescent_core_open(const crescent_crypto* crypto, const crescent_store* store, crescent_core** out);
CRESCENT_API void crescent_core_close(crescent_core* core);

/* Which key handle is this device's key. Returns {"ok":true,"device":<id>,"publicKey":<b64>}. */
CRESCENT_API crescent_status crescent_core_set_device_key(crescent_core* core, uint64_t key_handle, const uint8_t public_key[65],
                                                          crescent_buffer* out);
/* {"ok":true,"vault":…|null,"device":…,"role":"member|recovery|none","epoch":n,"cursor":n,"pending":n,"outbox":n,"membershipIndex":n} */
CRESCENT_API crescent_status crescent_core_status(crescent_core* core, crescent_buffer* out);

/* Local command (SPEC 7.1). `command_json` is {"id"?:…,"actor":{"type":…},"cause"?:…,"ops":[…]}. The caller MAY supply the
 * durable `id` (the iOS Share extension passes OutboxCommand.id, SPEC 6.6a); the core generates a UUID v4 only when it is absent. A
 * command id the outbox or the replica already holds is NOT made twice: the call answers {"ok":true,"commandId":…,"deviceSeq":n,
 * "existing":true} and changes nothing, so a retry after a crash between the core's commit and the caller's own cleanup is harmless.
 * `at` (ms) is kept when the caller gives it and left out otherwise: the core has no clock. The core applies the command to the view, seals it and stores
 * the envelope in the outbox, all in one store transaction.
 * -> {"ok":true,"commandId":…,"deviceSeq":n} or {"ok":false,"error":"BAD_COMMAND",...}. */
CRESCENT_API crescent_status crescent_core_command(crescent_core* core, const char* command_json, crescent_buffer* out);
/* Up to `max` sealed envelopes not yet acknowledged, in deviceSeq order, as stored (resend these exact bytes):
 * {"ok":true,"envelopes":[…]}. */
CRESCENT_API crescent_status crescent_core_outbox_next(crescent_core* core, int max, crescent_buffer* out);
/* What the Hub answered for one envelope: `receipt_json` is the body (a receipt or an error). -> {"ok":true,"action":
 * "done"|"retry"|"reseal"|"pull"|"stop"}. "reseal" (EPOCH_STALE) is carried out by the next crescent_core_apply_journal. */
CRESCENT_API crescent_status crescent_core_outbox_result(crescent_core* core, const char* command_id, const char* receipt_json,
                                                         crescent_buffer* out);
/* Pulled entries ({"entries":[{seq,kind,…}]}, SPEC 8): applies them in order (membership entries advance the cursor and update the
 * chain), rebases pending commands, reseals after an epoch change. A pending command is confirmed only by an entry of this device.
 * -> {"ok":true,"cursor":n,"applied":n,"changed":[ids…],"conflicts":[…],"blocked":null|{"seq":n,"code":"UPDATE_REQUIRED"|…}}. When
 * `blocked` is set the replica stopped at that entry (SPEC 3, 12): nothing at or after it was applied, the cursor is below it, and the
 * caller MUST NOT acknowledge past `cursor` until the app is updated. A protocol error answer means nothing was changed. */
CRESCENT_API crescent_status crescent_core_apply_journal(crescent_core* core, const char* entries_json, crescent_buffer* out);
/* Bootstrap answer of the Hub (SPEC 8.5). The core does not trust it: it verifies the chain (from its first record, containing this device's own join
 * record), takes the vault keys from wraps inside the verified records, refuses a snapshot above its reader version (UPDATE_REQUIRED) or not
 * signed by an ordinary member at its checkpoint, and then loads the snapshot. */
CRESCENT_API crescent_status crescent_core_bootstrap(crescent_core* core, const char* bootstrap_json, crescent_buffer* out);
/* A sealed snapshot of the confirmed state, ready for PUT /v2/snapshot. It carries the replica's reader floor (SPEC 3.5), the counters at its
 * upTo, and is written by an ordinary member only. {"ok":true,"snapshot":{…}} */
CRESCENT_API crescent_status crescent_core_snapshot(crescent_core* core, crescent_buffer* out);
/* The backup bundle of the latest snapshot this device wrote or installed (SPEC 11): {"ok":true,"backup":{v,type,vault,membership,snapshot}}
 * or {"ok":false,"error":"NOT_FOUND"} when there is none yet. A device keeps one next to every snapshot it writes. */
CRESCENT_API crescent_status crescent_core_export_backup(crescent_core* core, crescent_buffer* out);

/* Position keys (SPEC 5), pure functions. before/after are whole neighbouring positions or NULL at an end; `suffix` is 4-8 characters of
 * [0-9a-z] the caller draws at random. -> {"ok":true,"pos":…} or {"ok":false,"error":"POS_EXHAUSTED"} (reindex the parent). */
CRESCENT_API crescent_status crescent_pos_between(const char* before, const char* after, const char* suffix, crescent_buffer* out);
/* For a client that met POS_EXHAUSTED: the node.move ops that give ALL children of `parent` (in their current order) evenly spaced positions,
 * computed once and cut into commands of at most 256 ops (apply them in order, SPEC 5): {"ok":true,"commands":[[ops…],…]}. */
CRESCENT_API crescent_status crescent_core_reindex_commands(crescent_core* core, const char* parent, crescent_buffer* out);

/* Reading state: the serialized view (SPEC 6.7, confirmed + pending), one node, or the children of a container in order. */
CRESCENT_API crescent_status crescent_core_view_json(crescent_core* core, crescent_buffer* out);
CRESCENT_API crescent_status crescent_core_node(crescent_core* core, const char* id, crescent_buffer* out);
CRESCENT_API crescent_status crescent_core_children(crescent_core* core, const char* parent, crescent_buffer* out);
/* {"ok":true,"hash":<hex>} of the confirmed state or of the view (view != 0). */
CRESCENT_API crescent_status crescent_core_state_hash(crescent_core* core, int view, crescent_buffer* out);

/* ---- vault, Recovery Kit, pairing (SPEC 4, 9, 11) -------------------------------------------------------- */
/* Desktop: a new vault with this device as its founder. -> {"ok":true,"vault":…,"record":{vault.create}}. */
CRESCENT_API crescent_status crescent_core_create_vault(crescent_core* core, crescent_buffer* out);
/* Desktop: makes the recovery member. -> {"ok":true,"code":"CRKIT2-…","file":{…},"record":{member.add}} (the record goes to the Hub). */
CRESCENT_API crescent_status crescent_core_create_recovery_kit(crescent_core* core, crescent_buffer* out);
/* Desktop: a one-time pairing code. options {"routes":[…],"ttlMs"?:n,"now":ms}. -> {"ok":true,"url":"crescent-pair://v2?d=…","expires":ms}. */
CRESCENT_API crescent_status crescent_pairing_begin(crescent_core* core, const char* options_json, crescent_buffer* out);
/* Desktop: a phone's request arrived. -> {"ok":true,"state":"pending","pairingId":…,"checkNumber":"123 456","response":{…}} or an error
 * (BAD_REQUEST, UNAUTHORIZED when the MAC or the secret is wrong or spent). */
CRESCENT_API crescent_status crescent_pairing_request(crescent_core* core, const char* request_json, int64_t now_ms, crescent_buffer* out);
/* Desktop: what the phone's poll gets now (the pending, approved or denied answer). -> {"ok":true,"state":…,"response":{…}} or NOT_FOUND. */
CRESCENT_API crescent_status crescent_pairing_status(crescent_core* core, const char* pairing_id, crescent_buffer* out);
/* Desktop: after the Hub journaled the approved record (crescent_hub_call "appendMember"), let the phone read the approval. Until then the phone keeps
 * getting the pending answer: an approval that the Hub then refuses must not leave the phone trusting a record that is not in the vault. */
CRESCENT_API crescent_status crescent_pairing_publish(crescent_core* core, const char* pairing_id, crescent_buffer* out);
/* Desktop: after a restart, publish every staged approval whose record the journal has delivered. -> {"ok":true,"published":[pairing ids]}. */
CRESCENT_API crescent_status crescent_pairing_publish_journaled(crescent_core* core, crescent_buffer* out);
/* Desktop: membership work that survives a crash. A record the journal has not delivered yet (made by create_vault, create_recovery_kit, revoke_device or
 * pairing_decide), the approval waiting on it, and a Recovery Kit the person has not confirmed saving:
 * {"ok":true,"record":{…}|null,"pairingId":id|null,"kit":{"code","file"}|null}. Resubmit the record to the Hub (a "vault.create" record with createVault,
 * any other with appendMember), then pairing_publish / pairing_publish_journaled; or cancel it (a cancelled Kit whose record never reached the journal is
 * dropped). Confirm once the person has saved the Kit. */
CRESCENT_API crescent_status crescent_core_pending_membership(crescent_core* core, crescent_buffer* out);
CRESCENT_API crescent_status crescent_core_confirm_kit_saved(crescent_core* core, crescent_buffer* out);
CRESCENT_API crescent_status crescent_core_cancel_membership(crescent_core* core, crescent_buffer* out);
/* Desktop: the person approved or refused. An approval after the code's deadline (`now_ms` > its expiry) is UNAUTHORIZED.
 * -> {"ok":true,"response":{approved|denied},"record":{member.add}|null}. */
CRESCENT_API crescent_status crescent_pairing_decide(crescent_core* core, const char* pairing_id, int approve, int64_t now_ms, crescent_buffer* out);
/* Desktop: revoke a device and rotate the key. -> {"ok":true,"record":{member.revoke}}. */
CRESCENT_API crescent_status crescent_core_revoke_device(crescent_core* core, const char* device_id, crescent_buffer* out);

/* Phone: from a scanned or typed code to the request to send. -> {"ok":true,"request":{…},"hubPublicKey":…,"routes":[…]}. */
CRESCENT_API crescent_status crescent_pairing_make_request(crescent_core* core, const char* qr_text, const char* device_name,
                                                           const char* platform, crescent_buffer* out);
/* Phone: the Hub's answer. Verifies it (SPEC 9.3), stores the chain and vault key. -> {"ok":true,"state":"approved"|"pending"|"denied"}. */
CRESCENT_API crescent_status crescent_pairing_accept(crescent_core* core, const char* response_json, crescent_buffer* out);
/* Phone: the first enrolment in a vault on Crescent Cloud. The HOST first checks that the pinned service key signed a current bootstrap of this vault;
 * `enrollment_json` is {"vault":…,"hubPublicKey":<that key, b64>,"record":{this device's member.add},"membership":[the whole chain of that bootstrap]}.
 * The core verifies the chain and that the record is this device's own, takes the vault key from it, and pins the service key. The next sync
 * bootstraps. -> {"ok":true}, or {"ok":false,"error":"BAD_MEMBERSHIP"|"NOT_READY"} with nothing stored. */
CRESCENT_API crescent_status crescent_core_accept_hosted_membership(crescent_core* core, const char* enrollment_json, crescent_buffer* out);
/* Restore with a Recovery Kit (code or file JSON) and a backup bundle (SPEC 11) on a new device. Checks the Kit against the bundle, installs
 * the state and chain at the snapshot's checkpoint, and makes the record that adds THIS device, signed by the Kit key.
 * -> {"ok":true,"record":{member.add},"seed":{"membership":[…],"snapshot":{…}}} ("seed" is what crescent_hub_call "seed" takes when
 * the Hub must be rebuilt first) or a protocol error (BAD_REQUEST, UNAUTHORIZED, BAD_SIGNATURE, BAD_MEMBERSHIP). */
CRESCENT_API crescent_status crescent_core_restore_with_kit(crescent_core* core, const char* kit, const char* backup_json, crescent_buffer* out);
/* ---- moving the whole Hub (native/core/sync/README.md, "Moving the whole Hub to Crescent Cloud and back") -
 * For a device that follows a Hub, after the vault moved to Crescent Cloud or to a computer (the Hub it asked answers HUB_MOVED, or serves the vault no
 * more). `receipts_json` is an array of the vault's receipts, oldest first, which may start before the ones this device saw; `membership_json` the whole
 * chain (an array), extending the one this device knows, or [] for that very chain. Only receipts that verify from the Hub key this device pinned move the pin:
 * nothing else does. BAD_HOSTING_TRANSFER with [] may mean the chain grew before the move: ask the place the last receipt names (GET /v2/handover).
 * The commands waiting stay queued for the new Hub. -> {"ok":true,"moved":false} or {"ok":true,"moved":true,"to":"cloud"|"computer",
 * "hubPublicKey":<base64>,"index":n}; {"ok":false,"error":CODE} changes nothing. After a move the host reaches the new Hub its own way. */
CRESCENT_API crescent_status crescent_core_accept_hosting_move(crescent_core* core, const char* receipts_json, const char* membership_json, crescent_buffer* out);

/* ---- a snapshot's file (SPEC 6.9, reader version 3) ------------------------------------------------------
 * A pin's or tab's `capture` names a file on the Hub: nonce (12) || AES-256-GCM(key, nonce, aad = "crescent/v2/blob" 0x00 || vault, file), sealed
 * with a key of its own that travels only inside the capture. The file goes up (PUT /v2/blob/<hash>, the sealed bytes as the body) before the command
 * that names it; crescent_core_command seals a command that sets a capture with minReaderVersion 3 by itself. */
/* Seals `file` for `vault` (the core's vault id) with a fresh random key and nonce. `sealed` gets the bytes to upload; `out` gets
 * {"ok":true,"hash":<64 hex>,"bytes":n,"key":<base64 of 32 bytes>}, the capture's fields (the caller adds "capturedAt" and "mode"), or
 * {"ok":false,"error":"TOO_LARGE"} (over 12 MiB sealed) / "BAD_REQUEST" (not a vault id). Free both buffers. */
CRESCENT_API crescent_status crescent_file_seal(const crescent_crypto* crypto, const char* vault, const uint8_t* file, size_t file_len,
                                                crescent_buffer* sealed, crescent_buffer* out);
/* Opens a file the Hub returned for `capture_json` (the node's capture object). It checks the length and hash against the capture before it decrypts.
 * `file` gets the page; `out` gets {"ok":true}, or {"ok":false,"error":"BLOB_MISMATCH"} (not the file this capture names: ask again, or put yours back),
 * "BAD_CIPHERTEXT" (it does not open with this key in this vault) or "BAD_REQUEST" (not a capture or not a vault id). Free both buffers. */
CRESCENT_API crescent_status crescent_file_open(const crescent_crypto* crypto, const char* vault, const char* capture_json, const uint8_t* sealed,
                                                size_t sealed_len, crescent_buffer* file, crescent_buffer* out);

/* ---- the Hub (desktop browser process, tests, the fake phone's counterpart) ------------------------------ */
typedef struct crescent_hub crescent_hub;
CRESCENT_API crescent_status crescent_hub_open(const crescent_crypto* crypto, const crescent_store* store, crescent_hub** out);
CRESCENT_API void crescent_hub_close(crescent_hub* hub);
/* One entry point for the calls of SPEC 8.3, with the arguments of vectors/hub.json: call is one of "createVault",
 * "appendMember", "append", "pull", "ack", "putSnapshot", "compact", "bootstrap", "seed"; args_json is the JSON array of
 * arguments (without `now`); now_ms is the caller's clock. -> the result object of the vectors ({"ok":…}). This Hub keeps no files (SPEC 8.8):
 * "putBlob", "getBlob", "deleteBlob" and "listBlobs" answer UNAVAILABLE here; the desktop's Hub keeps them in the host's files. */
CRESCENT_API crescent_status crescent_hub_call(crescent_hub* hub, const char* call, const char* args_json, int64_t now_ms,
                                               crescent_buffer* out);

/* ---- utilities for conformance (implemented in the real core) ------------------------------------------- */
/* Canonical JSON (SPEC 2.1) of `json`, or {"ok":false,"error":"BAD_REQUEST"}. */
CRESCENT_API crescent_status crescent_canonical_json(const char* json, crescent_buffer* out);
/* Runs one reducer vector scenario (vectors/reducer.json `scenarios[i]`) and returns {"stateHash":…,"state":…,"conflicts":[…]}. */
CRESCENT_API crescent_status crescent_reduce_scenario(const crescent_crypto* crypto, const char* scenario_json, crescent_buffer* out);

#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif /* CRESCENT_SYNC_H_ */
