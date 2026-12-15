// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/hub_move.h"

#include <cstddef>
#include <set>

#include "native/core/sync/membership.h"

namespace crescent::sync {
namespace {

std::string StrAt(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t IntAt(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : 0; }
[[noreturn]] void Bad(const std::string& message) { throw ProtocolError("BAD_HUB_MOVE", message); }
bool Id22(const std::string& s) {
  if (s.size() != 22) return false;
  for (char c : s) if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  return true;
}
bool Hex64(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
bool Uuid4(const std::string& s) {
  if (s.size() != 36) return false;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return false; continue; }
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return s[14] == '4' && (s[19] == '8' || s[19] == '9' || s[19] == 'a' || s[19] == 'b');
}
const char* const kFields[] = {"v", "type", "vault", "index", "prev", "from", "to", "toPublicKey", "membershipIndex", "membershipHead", "upTo", "epoch", "moveId", "signer", "signature"};
}  // namespace

Bytes HubMoveSigningBytes(const Json& record) {
  Json copy = record;
  copy.Erase("signature");
  Bytes out = ToBytes("crescent/v2/hub-move");
  out.push_back(0);
  Append(&out, CanonicalJson(copy));
  return out;
}

std::string HubMoveHash(const Crypto& crypto, const Json& record) { return Hex(crypto.Sha256(ToBytes(CanonicalJson(record)))); }

Json MakeHubMove(const Crypto& crypto, const KeyPair& signer, const HubMoveFields& f) {
  Json r = Json::MakeObject();
  const std::string from = DeviceIdOf(crypto, signer.public_key);
  r.Set("v", 2); r.Set("type", "hub.move"); r.Set("vault", f.vault); r.Set("index", f.index); r.Set("prev", f.prev);
  r.Set("from", from); r.Set("to", DeviceIdOf(crypto, f.to_public_key)); r.Set("toPublicKey", Base64(f.to_public_key));
  r.Set("membershipIndex", f.membership_index); r.Set("membershipHead", f.membership_head); r.Set("upTo", f.up_to); r.Set("epoch", f.epoch);
  r.Set("moveId", f.move_id); r.Set("signer", from); r.Set("signature", "");
  r.Set("signature", Base64(crypto.Sign(signer.handle, HubMoveSigningBytes(r))));
  CheckHubMoveShape(crypto, r);
  return r;
}

void CheckHubMoveShape(const Crypto& crypto, const Json& r) {
  if (!r.is_object() || StrAt(r, "type") != "hub.move") Bad("type");
  const size_t n = sizeof(kFields) / sizeof(kFields[0]);
  if (r.members().size() != n) Bad("fields");
  for (const char* k : kFields) if (!r.Has(k)) Bad("fields");
  const Json* v = r.Get("v");
  if (!v || !v->is_int() || v->as_int() != 2) Bad("version");
  for (const char* k : {"vault", "from", "to", "signer"}) if (!Id22(StrAt(r, k))) Bad("ids");
  if (!Hex64(StrAt(r, "prev")) || !Hex64(StrAt(r, "membershipHead"))) Bad("hashes");
  for (const char* k : {"index", "membershipIndex", "epoch", "upTo"}) {
    const Json* x = r.Get(k);
    if (!x || !x->is_int() || x->as_int() < (std::string(k) == "upTo" ? 0 : 1) || x->as_int() > kMaxSafeInteger) Bad("numbers");
  }
  if (!Uuid4(StrAt(r, "moveId"))) Bad("moveId");
  try {
    DecodeBase64(StrAt(r, "signature"), 64, 64);
    const Bytes to = DecodeBase64(StrAt(r, "toPublicKey"), 65, 65);
    if (!crypto.ValidPublicKey(to)) Bad("toPublicKey");
    if (DeviceIdOf(crypto, to) != StrAt(r, "to")) Bad("to is not the device id of toPublicKey");
  } catch (const ProtocolError& e) {
    if (e.code() == "BAD_HUB_MOVE") throw;
    Bad("encoding");
  }
}

HubMoveAccepted VerifyHubMoves(const Crypto& crypto, const std::vector<Json>& membership, const Bytes& pinned, int64_t last_index, const std::string& last_hash,
                               const std::vector<Json>& moves) {
  const Chain chain = VerifyChain(crypto, membership);
  const std::string pinned_id = DeviceIdOf(crypto, pinned);
  size_t start = moves.size();
  for (size_t i = 0; i < moves.size(); ++i) {
    if (moves[i].is_object() && StrAt(moves[i], "from") == pinned_id && IntAt(moves[i], "index") > last_index) { start = i; break; }
  }
  if (start == moves.size()) throw ProtocolError("NOT_THIS_HUB", "no record starts at the pinned key");
  const Json* before = nullptr;
  for (size_t i = start; i < moves.size(); ++i) {
    const Json& r = moves[i];
    CheckHubMoveShape(crypto, r);
    if (StrAt(r, "vault") != chain.vault) Bad("another vault");
    const int64_t index = IntAt(r, "index");
    if (before) {
      if (index != IntAt(*before, "index") + 1) Bad("a gap in index");
      if (StrAt(r, "prev") != HubMoveHash(crypto, *before)) Bad("prev is not the hash of the record before");
      if (StrAt(r, "from") != StrAt(*before, "to")) Bad("from is not the Hub the record before handed over to");
    } else {
      if (StrAt(r, "from") != pinned_id) throw ProtocolError("NOT_THIS_HUB", "the first record does not start at the pinned key");
      if (index == last_index + 1 && StrAt(r, "prev") != last_hash) Bad("prev is not the hash of the last accepted record");
      if (index == 1 && StrAt(r, "prev") != kZeroHash) Bad("the first record of a vault has no previous record");
    }
    if (StrAt(r, "signer") != StrAt(r, "from")) Bad("signer is not the Hub being left");
    const int64_t mi = IntAt(r, "membershipIndex");
    if (mi > static_cast<int64_t>(membership.size()) || RecordHash(crypto, membership[static_cast<size_t>(mi - 1)]) != StrAt(r, "membershipHead")) Bad("membershipHead is not the chain record at membershipIndex");
    const Chain at = VerifyChain(crypto, std::vector<Json>(membership.begin(), membership.begin() + mi));
    const auto signer = at.members.find(StrAt(r, "signer"));
    if (signer == at.members.end() || !signer->second.active || signer->second.role != "member") Bad("the signer was not an active ordinary member at membershipIndex");
    if (!crypto.Verify(signer->second.public_key, HubMoveSigningBytes(r), DecodeBase64(StrAt(r, "signature"), 64, 64))) Bad("signature");
    const auto target = chain.members.find(StrAt(r, "to"));
    if (target == chain.members.end() || target->second.role != "member" || target->second.public_key != DecodeBase64(StrAt(r, "toPublicKey"), 65, 65)) Bad("to is not an ordinary member of the chain with that key");
    before = &r;
  }
  const auto target = chain.members.find(StrAt(*before, "to"));
  if (!target->second.active) throw ProtocolError("HUB_REVOKED", "the new Hub was revoked");
  HubMoveAccepted out;
  out.index = IntAt(*before, "index"); out.hash = HubMoveHash(crypto, *before); out.to = StrAt(*before, "to");
  out.hub_key = target->second.public_key; out.up_to = IntAt(*before, "upTo"); out.epoch = IntAt(*before, "epoch");
  return out;
}

}  // namespace crescent::sync
