// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/envelope.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>

#include "native/core/sync/model.h"

namespace crescent::sync {
namespace {

const char* const kEnvelopeFields[] = {"v", "vault", "device", "deviceSeq", "commandId", "keyEpoch", "baseSeq", "minReaderVersion", "nonce", "ciphertext", "signature"};
const char* const kHeaderFields[] = {"v", "vault", "device", "deviceSeq", "commandId", "keyEpoch", "baseSeq", "minReaderVersion"};
const char* const kSnapshotFields[] = {"v", "vault", "device", "upTo", "keyEpoch", "membershipIndex", "minReaderVersion", "deviceSeqs", "nonce", "ciphertext", "signature"};
const char* const kSnapshotHeader[] = {"v", "vault", "device", "upTo", "keyEpoch", "membershipIndex", "minReaderVersion", "deviceSeqs"};

template <size_t N>
bool OnlyFields(const Json& obj, const char* const (&fields)[N]) {
  if (!obj.is_object() || obj.members().size() != N) return false;
  for (const auto& m : obj.members()) {
    if (std::find_if(std::begin(fields), std::end(fields), [&](const char* f) { return m.first == f; }) == std::end(fields)) return false;
  }
  return true;
}
template <size_t N>
Json Pick(const Json& obj, const char* const (&fields)[N]) {
  Json out = Json::MakeObject();
  for (const char* f : fields) { const Json* v = obj.Get(f); if (v) out.Set(f, *v); }
  return out;
}
Bytes Prefixed(const char* label, const Json& body) {
  Bytes out = ToBytes(label);
  out.push_back(0);
  Append(&out, CanonicalJson(body));
  return out;
}
Json WithoutSignature(const Json& obj) {
  Json copy = obj;
  copy.Erase("signature");
  return copy;
}
Bytes DecodeOrFail(const std::string& text, size_t min, size_t max, const char* code) {
  try { return DecodeBase64(text, min, max); } catch (const ProtocolError&) { throw ProtocolError(code, "bad encoding"); }
}
bool IsIntAtLeast(const Json* v, int64_t min) { return v && v->is_int() && v->as_int() >= min; }

}  // namespace

bool Id22Ok(const std::string& s) {
  if (s.size() != 22) return false;
  for (unsigned char c : s) if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  return true;
}
bool CommandIdOk(const std::string& s) {
  if (s.empty() || s.size() > 128) return false;
  for (unsigned char c : s) if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  return true;
}

VaultKeys DeriveKeys(const Crypto& crypto, const Bytes& vault_key, const std::string& vault) {
  const Bytes salt = ToBytes(vault);
  return {crypto.Hkdf(vault_key, salt, ToBytes("crescent/v2/op"), 32), crypto.Hkdf(vault_key, salt, ToBytes("crescent/v2/snapshot"), 32)};
}

Bytes AadBytes(const Json& envelope) { return Prefixed("crescent/v2/aad", Pick(envelope, kHeaderFields)); }
Bytes SigningBytes(const Json& envelope) { return Prefixed("crescent/v2/envelope", WithoutSignature(envelope)); }

void CheckEnvelope(const Json& e) {
  auto bad = [](const char* why) { throw ProtocolError("BAD_ENVELOPE", why); };
  if (!e.is_object()) bad("not an object");
  const Json* ct = e.Get("ciphertext");
  if (ct && ct->is_string() && ct->as_string().size() > 4 * ((kMaxCiphertextBytes + 2) / 3)) throw ProtocolError("TOO_LARGE", "ciphertext");
  if (!OnlyFields(e, kEnvelopeFields)) bad("fields");
  const Json* v = e.Get("v");
  if (!v || !v->is_int() || v->as_int() != kProtocolVersion) throw ProtocolError("VERSION_UNSUPPORTED", "v");
  const Json* vault = e.Get("vault");
  const Json* device = e.Get("device");
  if (!vault->is_string() || !Id22Ok(vault->as_string()) || !device->is_string() || !Id22Ok(device->as_string())) bad("ids");
  if (!IsIntAtLeast(e.Get("deviceSeq"), 1)) bad("deviceSeq");
  const Json* command_id = e.Get("commandId");
  if (!command_id->is_string() || !CommandIdOk(command_id->as_string())) bad("commandId");
  if (!IsIntAtLeast(e.Get("keyEpoch"), 1)) bad("keyEpoch");
  if (!IsIntAtLeast(e.Get("baseSeq"), 0)) bad("baseSeq");
  if (!IsIntAtLeast(e.Get("minReaderVersion"), 2)) bad("minReaderVersion");
  const Json* nonce = e.Get("nonce");
  const Json* signature = e.Get("signature");
  if (!nonce->is_string() || !signature->is_string() || !ct->is_string()) bad("encoding");
  DecodeOrFail(nonce->as_string(), 12, 12, "BAD_ENVELOPE");
  DecodeOrFail(signature->as_string(), 64, 64, "BAD_ENVELOPE");
  DecodeOrFail(ct->as_string(), 17, kMaxCiphertextBytes, "BAD_ENVELOPE");
  if (CanonicalJson(e).size() > kMaxEnvelopeBytes) throw ProtocolError("TOO_LARGE", "envelope");
}

Json SealCommand(const Crypto& crypto, const SealParams& p) {
  if (!p.unchecked && !ValidateCommand(p.command)) throw ProtocolError("BAD_COMMAND", "command shape");
  const std::string text = CanonicalJson(p.command);
  if (text.size() > kMaxCommandBytes) throw ProtocolError("TOO_LARGE", "command");
  Json header = Json::MakeObject();
  header.Set("v", kProtocolVersion); header.Set("vault", p.vault); header.Set("device", p.device); header.Set("deviceSeq", p.device_seq);
  header.Set("commandId", p.command.Get("id")->as_string()); header.Set("keyEpoch", p.key_epoch); header.Set("baseSeq", p.base_seq);
  // a command that uses captures (SPEC 6.9) needs reader version 3, whatever the caller asked: an older reader must stop at it
  header.Set("minReaderVersion", p.unchecked ? p.min_reader_version : std::max(p.min_reader_version, RequiredReaderVersion(p.command)));
  const Bytes nonce = p.nonce.empty() ? crypto.Random(12) : p.nonce;
  const VaultKeys keys = DeriveKeys(crypto, p.vault_key, p.vault);
  const Bytes ciphertext = crypto.AeadSeal(keys.op, nonce, AadBytes(header), ToBytes(text));
  Json envelope = header;
  envelope.Set("nonce", Base64(nonce));
  envelope.Set("ciphertext", Base64(ciphertext));
  envelope.Set("signature", "");
  envelope.Set("signature", Base64(crypto.Sign(p.key.handle, SigningBytes(envelope))));
  return envelope;
}

bool VerifyEnvelope(const Crypto& crypto, const Json& envelope, const Bytes& device_public) {
  try { return crypto.Verify(device_public, SigningBytes(envelope), DecodeBase64(envelope.Get("signature")->as_string(), 64, 64)); }
  catch (const ProtocolError&) { return false; }
}

Json OpenCommand(const Crypto& crypto, const Bytes& vault_key, const Json& envelope, int64_t reader_version) {
  CheckEnvelope(envelope);
  if (envelope.Get("minReaderVersion")->as_int() > reader_version) throw ProtocolError("UPDATE_REQUIRED", "needs a newer reader");
  const VaultKeys keys = DeriveKeys(crypto, vault_key, envelope.Get("vault")->as_string());
  Bytes plaintext;
  try {
    plaintext = crypto.AeadOpen(keys.op, DecodeBase64(envelope.Get("nonce")->as_string()), AadBytes(envelope), DecodeBase64(envelope.Get("ciphertext")->as_string()));
  } catch (const ProtocolError&) { throw ProtocolError("BAD_CIPHERTEXT", "authentication failed"); }
  Json command;
  try { command = ParseJson(ToString(plaintext)); } catch (const ProtocolError&) { throw ProtocolError("INVALID_COMMAND", "not canonical JSON"); }
  const Json* id = command.Get("id");
  if (!ValidateCommand(command) || !id || id->as_string() != envelope.Get("commandId")->as_string()) throw ProtocolError("INVALID_COMMAND", "command shape or id");
  return command;
}

// ---- a snapshot's file ----
Bytes FileAad(const std::string& vault) {
  Bytes out = ToBytes("crescent/v2/blob");
  out.push_back(0);
  Append(&out, vault);
  return out;
}

SealedFile SealFile(const Crypto& crypto, const std::string& vault, const Bytes& file, const Bytes& key_in, const Bytes& nonce_in) {
  if (!Id22Ok(vault) || (!key_in.empty() && key_in.size() != 32) || (!nonce_in.empty() && nonce_in.size() != 12)) throw ProtocolError("BAD_REQUEST", "vault, key or nonce");
  if (file.size() + 28 > static_cast<size_t>(kBlobBytes)) throw ProtocolError("TOO_LARGE", "file");
  const Bytes key = key_in.empty() ? crypto.Random(32) : key_in;
  const Bytes nonce = nonce_in.empty() ? crypto.Random(12) : nonce_in;
  SealedFile out;
  out.sealed = nonce;
  Append(&out.sealed, crypto.AeadSeal(key, nonce, FileAad(vault), file));
  out.hash = Hex(crypto.Sha256(out.sealed));
  out.bytes = static_cast<int64_t>(out.sealed.size());
  out.key = Base64(key);
  return out;
}

Bytes OpenFile(const Crypto& crypto, const std::string& vault, const Json& capture, const Bytes& sealed) {
  if (!Id22Ok(vault) || !ValidCapture(&capture)) throw ProtocolError("BAD_REQUEST", "vault or capture");
  if (static_cast<int64_t>(sealed.size()) != capture.Get("bytes")->as_int() || Hex(crypto.Sha256(sealed)) != capture.Get("hash")->as_string())
    throw ProtocolError("BLOB_MISMATCH", "not the file this capture names");
  if (sealed.size() < 12 + 16) throw ProtocolError("BAD_CIPHERTEXT", "file too short");
  const Bytes nonce(sealed.begin(), sealed.begin() + 12);
  const Bytes body(sealed.begin() + 12, sealed.end());
  try { return crypto.AeadOpen(DecodeBase64(capture.Get("key")->as_string(), 32, 32), nonce, FileAad(vault), body); }
  catch (const ProtocolError&) { throw ProtocolError("BAD_CIPHERTEXT", "file authentication failed"); }
}

// ---- snapshots ----
void CheckSnapshot(const Json& s) {
  auto bad = [](const char* why) { throw ProtocolError("BAD_SNAPSHOT", why); };
  if (!s.is_object()) bad("not an object");
  if (!OnlyFields(s, kSnapshotFields)) bad("fields");
  const Json* v = s.Get("v");
  if (!v->is_int() || v->as_int() != kProtocolVersion) throw ProtocolError("VERSION_UNSUPPORTED", "v");
  if (!s.Get("vault")->is_string() || !Id22Ok(s.Get("vault")->as_string()) || !s.Get("device")->is_string() || !Id22Ok(s.Get("device")->as_string())) bad("ids");
  if (!IsIntAtLeast(s.Get("upTo"), 1)) bad("upTo");
  if (!IsIntAtLeast(s.Get("keyEpoch"), 1)) bad("keyEpoch");
  if (!IsIntAtLeast(s.Get("membershipIndex"), 1)) bad("membershipIndex");
  if (!IsIntAtLeast(s.Get("minReaderVersion"), 2)) bad("minReaderVersion");
  const Json* seqs = s.Get("deviceSeqs");
  if (!seqs->is_object()) bad("deviceSeqs");
  if (seqs->members().size() > kMaxSnapshotDevices) bad("deviceSeqs too long");
  for (const auto& m : seqs->members()) if (!Id22Ok(m.first) || !m.second.is_int() || m.second.as_int() < 0) bad("deviceSeqs entry");
  if (!s.Get("nonce")->is_string() || !s.Get("signature")->is_string() || !s.Get("ciphertext")->is_string()) bad("encoding");
  DecodeOrFail(s.Get("nonce")->as_string(), 12, 12, "BAD_SNAPSHOT");
  DecodeOrFail(s.Get("signature")->as_string(), 64, 64, "BAD_SNAPSHOT");
  DecodeOrFail(s.Get("ciphertext")->as_string(), 17, kMaxSnapshotBytes, "BAD_SNAPSHOT");
}

Bytes SnapshotAad(const Json& s) { return Prefixed("crescent/v2/snapshot-aad", Pick(s, kSnapshotHeader)); }
Bytes SnapshotSigningBytes(const Json& s) { return Prefixed("crescent/v2/snapshot", WithoutSignature(s)); }

Json SealSnapshot(const Crypto& crypto, const SnapshotParams& p) {
  Json header = Json::MakeObject();
  header.Set("v", kProtocolVersion); header.Set("vault", p.vault); header.Set("device", p.device); header.Set("upTo", p.up_to);
  const int64_t reader = p.unchecked ? p.min_reader_version : std::max(p.min_reader_version, RequiredStateReaderVersion(p.state));
  header.Set("keyEpoch", p.key_epoch); header.Set("membershipIndex", p.membership_index); header.Set("minReaderVersion", reader); header.Set("deviceSeqs", p.device_seqs);
  const Bytes nonce = p.nonce.empty() ? crypto.Random(12) : p.nonce;
  const VaultKeys keys = DeriveKeys(crypto, p.vault_key, p.vault);
  const Bytes ciphertext = crypto.AeadSeal(keys.snapshot, nonce, SnapshotAad(header), ToBytes(CanonicalJson(p.state)));
  Json snapshot = header;
  snapshot.Set("nonce", Base64(nonce));
  snapshot.Set("ciphertext", Base64(ciphertext));
  snapshot.Set("signature", "");
  snapshot.Set("signature", Base64(crypto.Sign(p.key.handle, SnapshotSigningBytes(snapshot))));
  return snapshot;
}

Json OpenSnapshot(const Crypto& crypto, const Bytes& vault_key, const Json& snapshot) {
  const VaultKeys keys = DeriveKeys(crypto, vault_key, snapshot.Get("vault")->as_string());
  Json state;
  try {
    const Bytes plain = crypto.AeadOpen(keys.snapshot, DecodeBase64(snapshot.Get("nonce")->as_string()), SnapshotAad(snapshot), DecodeBase64(snapshot.Get("ciphertext")->as_string()));
    state = ParseJson(ToString(plain));
  } catch (const ProtocolError&) { throw ProtocolError("BAD_CIPHERTEXT", "snapshot authentication failed"); }
  const Json* reader = snapshot.Get("minReaderVersion");
  if (!reader || !reader->is_int() || reader->as_int() < RequiredStateReaderVersion(state)) throw ProtocolError("BAD_SNAPSHOT", "the state needs a newer reader than the snapshot says");
  return state;
}

bool VerifySnapshot(const Crypto& crypto, const Json& snapshot, const Bytes& device_public) {
  try { return crypto.Verify(device_public, SnapshotSigningBytes(snapshot), DecodeBase64(snapshot.Get("signature")->as_string(), 64, 64)); }
  catch (const ProtocolError&) { return false; }
}

}  // namespace crescent::sync
