// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/sweep_report.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "native/core/sync/bytes.h"

namespace crescent::sync {
namespace {
constexpr char kState[] = "state";
constexpr char kWatch[] = "watch";

std::string StrOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t IntOf(const Json& o, const char* key, int64_t fallback = -1) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : fallback; }
bool True(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_bool() && v->as_bool(); }

template <typename F>
void Transaction(Store& store, F write) {
  store.Begin();
  try {
    write();
    store.Commit();
  } catch (...) {
    store.Rollback();
    throw;
  }
}

Json RecordState(const std::string& journal, int64_t from, int64_t up_to) {
  Json o = Json::MakeObject();
  o.Set("v", 1); o.Set("journal", journal); o.Set("from", from); o.Set("upTo", up_to);
  return o;
}

// The cursor the record is complete from. Read after Level, so the record is there.
int64_t CompleteFrom(const Store& store) {
  const std::optional<Json> state = store.GetJson(kSweepRecordSpace, kState);
  return state ? IntOf(*state, "from", INT64_MAX) : INT64_MAX;
}

// A record that is not of this journal at this cursor (a replica from before there was one, a store that lost it) starts here.
void Level(Store& store, const std::string& journal, int64_t cursor) {
  SweepRecord nothing_applied;
  Transaction(store, [&] { nothing_applied.Save(store, journal, cursor); });
}

// Drops what was recorded for entries up to `through`, which the vault's last sweep has used; the record is then complete only from there.
void Forget(Store& store, int64_t through) {
  std::vector<std::string> used;
  for (const auto& [hash, seq] : store.Scan(kSweepNamesSpace)) {
    if (std::stoll(seq) <= through) used.push_back(hash);
  }
  std::optional<Json> state = store.GetJson(kSweepRecordSpace, kState);
  const bool raise = state && IntOf(*state, "from") < through;
  if (used.empty() && !raise) return;
  Transaction(store, [&] {
    for (const std::string& hash : used) store.Del(kSweepNamesSpace, hash);
    if (raise) {
      state->Set("from", through);
      store.PutJson(kSweepRecordSpace, kState, *state);
    }
  });
}

void StopWatching(Store& store) {
  if (!store.Get(kSweepRecordSpace, kWatch)) return;
  Transaction(store, [&] { store.Del(kSweepRecordSpace, kWatch); });
}

// This look found the sweep due, with `since` its last head: how long it has stayed that way while this member was looking.
int64_t Watch(Store& store, int64_t since, int64_t now) {
  const std::optional<Json> kept = store.GetJson(kSweepRecordSpace, kWatch);
  int64_t watched = 0;
  if (kept && IntOf(*kept, "since") == since) {
    const int64_t gap = now - IntOf(*kept, "at", now);
    watched = IntOf(*kept, "watched", 0) + (gap > 0 && gap <= kSweepWatchGapMs ? gap : 0);
  }
  Json o = Json::MakeObject();
  o.Set("since", since); o.Set("watched", watched); o.Set("at", now);
  Transaction(store, [&] { store.PutJson(kSweepRecordSpace, kWatch, o); });
  return watched;
}

// Every string in a command that could be a file's hash. A command that waits to be sent is read this broadly: whatever it may come to name is kept.
void Hashes(const Json& value, std::set<std::string>* out) {
  if (value.is_string()) {
    const std::string& s = value.as_string();
    if (s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) out->insert(s);
  } else if (value.is_array()) {
    for (const Json& item : value.items()) Hashes(item, out);
  } else if (value.is_object()) {
    for (const auto& member : value.members()) Hashes(member.second, out);
  }
}

Json Later(const std::string& reason, int64_t again_ms) {
  Json r = Json::MakeObject();
  r.Set("ok", true); r.Set("reported", false); r.Set("reason", reason); r.Set("againInMs", again_ms);
  return r;
}

// What the vault said instead of what was asked. Every refusal is an ordinary answer: nothing about sync stops for it.
Json Refused(Store& store, const Json& answer) {
  const Json* body = answer.Get("body");
  std::string code = body ? StrOf(*body, "error") : StrOf(answer, "error");
  if (code.empty()) code = "UNAVAILABLE";
  if (code == "NOT_DUE") StopWatching(store);  // another member swept
  if (code == "CHANGED") return Later(code, kSweepSoonMs);
  const bool lasts = code == "NOT_DUE" || code == "MOVING" || code == "HUB_MOVED" || code == "ENTITLEMENT_INACTIVE" || code == "DEVICE_REVOKED" || code == "UNAUTHORIZED" || code == "NOT_FOUND";
  return Later(code, lasts ? kSweepRestMs : kSweepRetryMs);
}
}  // namespace

void SweepRecord::Changed(const Node& node, int64_t seq) {
  if (const std::string hash = NamedFile(node); !hash.empty()) named_[hash] = seq;
}

void SweepRecord::Applied(int64_t after, int64_t through) {
  if (after != through_ || through_ < 0) after_ = after;
  through_ = through;
}

void SweepRecord::Save(Store& store, const std::string& journal, int64_t cursor) {
  // Taken first: if anything below fails the entries are forgotten, and a later save finds the cursor moved over entries it was not told of.
  const std::map<std::string, int64_t> named = std::exchange(named_, {});
  const int64_t after = std::exchange(after_, -1), through = std::exchange(through_, -1);
  const std::optional<Json> state = store.GetJson(kSweepRecordSpace, kState);
  const bool same = state && IntOf(*state, "v") == 1 && StrOf(*state, "journal") == journal && IntOf(*state, "from") >= 0 && IntOf(*state, "upTo") >= 0;
  if (same && IntOf(*state, "upTo") == cursor) return;  // the cursor did not move
  const bool told = through == cursor && after >= 0;
  int64_t from = cursor;
  if (told && same && IntOf(*state, "upTo") == after) {
    from = IntOf(*state, "from");
  } else {
    for (const auto& [hash, seq] : store.Scan(kSweepNamesSpace)) store.Del(kSweepNamesSpace, hash);
    if (told) from = after;  // complete from where the recording starts
  }
  if (told) for (const auto& [hash, seq] : named) store.Put(kSweepNamesSpace, hash, std::to_string(seq));
  store.PutJson(kSweepRecordSpace, kState, RecordState(journal, from, cursor));
}

Json SweepRound(const SweepRoundInput& input) {
  DeviceCore& core = *input.core;
  Store& store = *input.store;
  // Only a replica that has applied all it was given reports (duty (c)): one stopped at an entry it cannot read, or waiting for a snapshot, knows nothing of what is past its cursor.
  const Json status = core.Status();
  if (True(status, "needsBootstrap") || core.rebase_after_move() || !core.replica()) return Later("behind", kSweepSoonMs);
  if (const Json* blocked = status.Get("blocked"); blocked && !blocked->is_null()) return Later("blocked", kSweepRestMs);
  const int64_t cursor = core.cursor();
  Level(store, core.JournalName(), cursor);

  const Json answer = input.client->Call("GET", "/v2/sweep", nullptr);
  const Json* body = answer.Get("body");
  if (IntOf(answer, "status") != 200 || !body) return Refused(store, answer);
  const int64_t head = IntOf(*body, "head"), since = IntOf(*body, "lastSweepHead"), next_due = IntOf(*body, "nextDueInMs");
  const Json* due = body->Get("due");
  if (head < 0 || since < 0 || next_due < 0 || !due || !due->is_bool()) return Later("UNAVAILABLE", kSweepRetryMs);
  Forget(store, std::min(since, cursor));
  if (True(*body, "moving") || !due->as_bool()) {
    StopWatching(store);  // it did not stay due
    return Later(True(*body, "moving") ? "moving" : "notDue", std::clamp(next_due + 60 * 1000, kSweepNotDueFloorMs, kSweepRestMs));
  }
  if (head != cursor) return Later("behind", kSweepSoonMs);

  // The record cannot account for every entry after the last sweep (duty (b)): every file is to be counted as named, once nobody better has reported for a while (duty (e)).
  const bool touched_all = CompleteFrom(store) > since;
  if (!touched_all) StopWatching(store);
  else if (Watch(store, since, input.now_ms) < kSweepWatchMs) return Later("waiting", kSweepWatchLookMs);

  std::set<std::string> confirmed_names, stored;
  Json unnamed = Json::MakeArray();
  if (!touched_all) {
    const Json listed = input.client->ListFiles();
    if (!True(listed, "ok")) return Refused(store, listed);
    // What is named (duty (d)): every node of the confirmed tree at this cursor, in whatever container, and every entry since the last sweep. What this computer has not sent yet is added (a node
    // can only come to name a file that a waiting command spells out): a file it is about to name stays, and leaving a file out of the report only keeps it.
    for (const auto& [id, node] : core.replica()->confirmed().nodes) {
      if (const std::string hash = NamedFile(node); !hash.empty()) confirmed_names.insert(hash);
    }
    std::set<std::string> named = confirmed_names;
    for (const Replica::Pending& pending : core.replica()->pending()) Hashes(pending.command, &named);
    for (const auto& [hash, seq] : store.Scan(kSweepNamesSpace)) {
      if (std::stoll(seq) > since) named.insert(hash);
    }
    for (const Json& file : listed.Get("blobs")->items()) {  // in hash order
      const std::string hash = StrOf(file, "hash");
      stored.insert(hash);
      if (!named.count(hash) && unnamed.items().size() < kSweepListed) unnamed.Push(hash);
    }
  }

  Json report = Json::MakeObject();
  report.Set("since", since); report.Set("head", cursor); report.Set("unnamed", std::move(unnamed));
  if (touched_all) report.Set("touchedAll", true);
  Json sent = input.client->Call("POST", "/v2/sweep", &report);
  if (const Json* refusal = sent.Get("body"); refusal && StrOf(*refusal, "error") == "NOT_SYNCED") {
    // The vault did not get this member's acknowledgement of the head (lost, or not sent yet). The cursor is saved, so it may be acknowledged now.
    Json ack = Json::MakeObject();
    ack.Set("seq", cursor);
    input.client->Call("POST", "/v2/ack", &ack);
    sent = input.client->Call("POST", "/v2/sweep", &report);
  }
  const Json* result = sent.Get("body");
  if (IntOf(sent, "status") != 200 || !result || IntOf(*result, "head") != cursor) return Refused(store, sent);
  StopWatching(store);
  Forget(store, cursor);

  // A file that is named and that the vault does not keep, which this computer still has, goes back (SPEC 8.8). After the report: a slow upload must not stop the sweep.
  int put_back = 0;
  size_t put_bytes = 0;
  if (input.files && !touched_all) {
    for (const std::string& hash : confirmed_names) {
      if (stored.count(hash) || put_back >= kSweepPutBackFiles || put_bytes >= kSweepPutBackBytes) continue;
      const std::optional<Bytes> sealed = input.files->Get(hash);
      if (!sealed || Hex(core.crypto().Sha256(*sealed)) != hash) continue;
      const Json put = input.client->PutFile(hash, *sealed);
      if (!True(put, "ok")) break;  // full, lapsed or unreachable: the next report tries again
      ++put_back;
      put_bytes += sealed->size();
    }
  }

  Json r = Json::MakeObject();
  r.Set("ok", true); r.Set("reported", true); r.Set("touchedAll", touched_all);
  for (const char* key : {"stored", "named", "unnamed", "deleted", "head", "allNamed"}) {
    if (const Json* v = result->Get(key)) r.Set(key, *v);
  }
  r.Set("putBack", put_back); r.Set("againInMs", kSweepRestMs);
  return r;
}

}  // namespace crescent::sync
