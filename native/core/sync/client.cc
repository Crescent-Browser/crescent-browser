// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/client.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/envelope.h"

namespace crescent::sync {

Joined BootstrapClient(const Crypto& crypto, const HubApi& hub, const std::string& device, const KeyPair& own, int64_t reader_version, const Anchor& anchor,
                       const std::map<int64_t, Bytes>& known_keys) {
  Joined out;
  auto fail = [&](const std::string& code, const std::string& message) { out.ok = false; out.error = code; out.message = message; return std::move(out); };
  const Json b = hub.bootstrap();
  if (!b.Get("ok") || !b.Get("ok")->as_bool()) { out.answer = b; return fail(b.Get("error") ? b.Get("error")->as_string() : "BAD_REQUEST", "the Hub refused"); }
  if (!b.Get("membership") || !b.Get("membership")->is_array() || !b.Get("after") || !b.Get("after")->is_int()) return fail("BAD_REQUEST", "not a bootstrap answer");
  std::vector<Json> membership = b.Get("membership")->items();
  const size_t bootstrap_length = membership.size();
  Chain chain;
  try { chain = VerifyChain(crypto, membership); } catch (const ProtocolError& e) { return fail(e.code(), e.what()); }
  const std::string vault = chain.vault;
  if (anchor.index < 1 || static_cast<size_t>(anchor.index) > membership.size() || RecordHash(crypto, membership[anchor.index - 1]) != anchor.hash)
    return fail("BAD_MEMBERSHIP", "the chain does not contain the trusted record");
  // keys: from wraps inside the verified records, plus what this device persisted itself
  auto keys = std::make_shared<std::map<int64_t, Bytes>>(known_keys);
  auto learn = [&]() {
    for (const Json& r : membership) {
      const std::string type = r.Get("type")->as_string();
      if (type != "member.add" && type != "member.revoke") continue;
      const int64_t epoch = r.Get("epoch")->as_int();
      if (keys->count(epoch)) continue;
      const std::optional<std::string> wrap = WrapFor(membership, device, epoch);
      if (wrap) (*keys)[epoch] = UnwrapVaultKey(crypto, vault, epoch, device, own, *wrap);
    }
  };
  try { learn(); } catch (const ProtocolError& e) { return fail(e.code(), e.what()); }
  auto key_for = [keys](int64_t epoch) -> const Bytes& {
    auto it = keys->find(epoch);
    if (it == keys->end()) throw ProtocolError("BAD_CIPHERTEXT", "no key for epoch " + std::to_string(epoch));
    return it->second;
  };
  out.replica = std::make_unique<Replica>(device);
  size_t k = 0;
  std::map<std::string, int64_t> counters;
  const Json* snapshot = b.Get("snapshot");
  if (snapshot && !snapshot->is_null()) {
    try { CheckSnapshot(*snapshot); } catch (const ProtocolError& e) { return fail(e.code(), e.what()); }
    if (snapshot->Get("minReaderVersion")->as_int() > reader_version) return fail("UPDATE_REQUIRED", "the snapshot needs a newer reader");
    // the checkpoint must lie inside the verified chain, in this vault, at the epoch the chain has there
    const size_t index = static_cast<size_t>(snapshot->Get("membershipIndex")->as_int());
    if (snapshot->Get("vault")->as_string() != vault || index > membership.size()) return fail("BAD_SNAPSHOT", "the snapshot does not match the verified chain");
    try {
      const Chain at = VerifyChain(crypto, std::vector<Json>(membership.begin(), membership.begin() + index));
      if (at.epoch != snapshot->Get("keyEpoch")->as_int()) return fail("BAD_SNAPSHOT", "the snapshot epoch is not the chain epoch at its checkpoint");
      auto author = at.members.find(snapshot->Get("device")->as_string());
      if (author == at.members.end() || !author->second.active || author->second.role != "member" || !VerifySnapshot(crypto, *snapshot, author->second.public_key)) return fail("BAD_SIGNATURE", "snapshot");
      const Json state = OpenSnapshot(crypto, key_for(snapshot->Get("keyEpoch")->as_int()), *snapshot);
      out.replica->LoadSnapshot(state, snapshot->Get("upTo")->as_int(), snapshot->Get("minReaderVersion")->as_int());
    } catch (const ProtocolError& e) { return fail(e.code(), e.what()); }
    k = index;
    for (const auto& m : snapshot->Get("deviceSeqs")->members()) counters[m.first] = m.second.as_int();
  }
  std::optional<Chain> state;
  if (k) state = VerifyChain(crypto, std::vector<Json>(membership.begin(), membership.begin() + k));
  const Replica::MemberFn on_member = [&](const Json& record, int64_t) {
    if (k < membership.size()) {
      if (RecordHash(crypto, record) != RecordHash(crypto, membership[k])) throw ProtocolError("BAD_MEMBERSHIP", "a membership entry that is not the next record of the verified chain");
      state = ApplyRecord(crypto, state ? &*state : nullptr, record);
    } else {
      // appended after the bootstrap copy was made: verified against the chain head, its key learned from its wraps
      state = ApplyRecord(crypto, state ? &*state : nullptr, record);
      membership.push_back(record);
    }
    ++k;
    learn();
  };
  const Replica::Opener open = [&](const Json& envelope) -> Json {
    CheckEnvelope(envelope);  // the shape first: nothing below reads a field that is not there
    const std::string author = envelope.Get("device")->as_string();
    auto m = state ? state->members.find(author) : std::map<std::string, Member>::iterator();
    const int64_t seq = envelope.Get("deviceSeq")->as_int();
    auto counter = counters.find(author);
    if (!state || m == state->members.end() || !m->second.active || m->second.role != "member" || envelope.Get("vault")->as_string() != vault ||
        envelope.Get("keyEpoch")->as_int() != state->epoch || seq != (counter == counters.end() ? 0 : counter->second) + 1 || !VerifyEnvelope(crypto, envelope, m->second.public_key))
      throw ProtocolError("BAD_SIGNATURE", "an entry that is not the next command of an ordinary member of this vault in the current epoch");
    try {
      Json command = OpenCommand(crypto, key_for(envelope.Get("keyEpoch")->as_int()), envelope, reader_version);
      counters[author] = seq;  // advanced only when the entry is consumed
      return command;
    } catch (const ProtocolError& e) {
      if (e.code() == "INVALID_COMMAND") counters[author] = seq;  // consumed too: it uses its seq and its counter
      throw;
    }
  };
  // a page may hold fewer entries than asked for (a response byte limit): continue until the journal head, and refuse a page that makes no progress
  for (;;) {
    const Json page = hub.pull(out.replica->cursor(), 1000);
    if (!page.Get("ok") || !page.Get("ok")->as_bool()) { out.answer = page; return fail(page.Get("error") ? page.Get("error")->as_string() : "BAD_REQUEST", "the Hub refused to pull"); }
    if (!page.Get("entries") || !page.Get("entries")->is_array() || !page.Get("head") || !page.Get("head")->is_int()) return fail("BAD_REQUEST", "not a pull answer");
    const int64_t before = out.replica->cursor();
    try { out.replica->Remote(*page.Get("entries"), open, on_member); } catch (const ProtocolError& e) { return fail(e.code(), e.what()); }
    if (out.replica->blocked() || out.replica->cursor() >= page.Get("head")->as_int()) break;
    if (out.replica->cursor() == before) return fail("BAD_REQUEST", "the Hub returned a page that makes no progress before its head");
  }
  (void)bootstrap_length;
  out.ok = true;
  out.membership = membership;
  return out;
}

}  // namespace crescent::sync
