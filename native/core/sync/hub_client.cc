// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/hub_client.h"

#include <algorithm>

#include "native/core/sync/bytes.h"
#include "native/core/sync/model.h"
#include "native/core/sync/pairing.h"
#include "native/core/sync/transport.h"

namespace crescent::sync {
namespace {
bool IsOk(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
std::string StrOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t IntOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : 0; }
Json Fail(const std::string& code, const std::string& message) { Json r = Json::MakeObject(); r.Set("ok", false); r.Set("error", code); r.Set("message", message); return r; }
std::map<std::string, std::string> Lower(const std::map<std::string, std::string>& in) {
  std::map<std::string, std::string> out;
  for (const auto& kv : in) { std::string k = kv.first; for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); out[k] = kv.second; }
  return out;
}
}  // namespace

Json HubClient::Call(const std::string& method, const std::string& target, const Json* body) {
  return Signed(method, target, body ? CanonicalJson(*body) : std::string(), nullptr);
}

HttpRequest HubClient::MakeSignedRequest(const std::string& method, const std::string& target, std::string body) {
  HttpRequest req;
  req.method = method; req.target = route_prefix_ + target;
  req.body = std::move(body);
  RequestParts parts;
  parts.method = method; parts.path = req.target; parts.body = ToBytes(req.body); parts.timestamp = clock_(); parts.nonce = Base64(crypto_->Random(16)); parts.device = core_->device_id();
  const std::string signature = SignRequest(*crypto_, core_->key_handle(), parts);
  req.headers["Crescent-Protocol"] = "2"; req.headers["Crescent-Device"] = parts.device; req.headers["Crescent-Timestamp"] = std::to_string(parts.timestamp);
  req.headers["Crescent-Nonce"] = parts.nonce; req.headers["Crescent-Signature"] = signature;
  return req;
}

bool HostedWatchRequest::VerifyUpgrade(const Crypto& crypto, int status,
                                       const std::string& hub_signature) const {
  const auto proof = request.headers.find("Crescent-Signature");
  return status == 101 && proof != request.headers.end() &&
         VerifyResponse(crypto, hub_key, ResponseParts{proof->second, status, {}}, hub_signature);
}

std::optional<HostedWatchRequest> HubClient::PrepareHostedWatch() {
  if (route_prefix_.empty() || hub_key_.empty()) return std::nullopt;
  return HostedWatchRequest{MakeSignedRequest("GET", "/v2/watch", {}), hub_key_};
}

Json HubClient::Signed(const std::string& method, const std::string& target, std::string body, std::string* raw) {
  Json out = Json::MakeObject();
  HttpRequest req = MakeSignedRequest(method, target, std::move(body));
  const std::string& signature = req.headers.at("Crescent-Signature");
  HttpResponse res = transport_(req);
  if (res.status == 0) { out.Set("status", 0); out.Set("error", "UNAVAILABLE"); return out; }
  // a file answer over the largest file a Hub keeps is refused before anything reads it, its signature included
  if (raw && res.status == 200 && res.body.size() > static_cast<size_t>(kBlobBytes)) {
    out.Set("status", 0); out.Set("error", "TOO_LARGE"); out.Set("message", "the Hub answered more than a file can be");
    return out;
  }
  const auto headers = Lower(res.headers);
  const Bytes& hub_key = core_->hub_public_key().empty() ? hub_key_ : core_->hub_public_key();
  auto sig = headers.find("crescent-hub-signature");
  // a signed answer from the pinned Hub key, or nothing: an unsigned or wrongly signed answer is not believed
  if (hub_key.empty() || sig == headers.end() || !VerifyResponse(*crypto_, hub_key, ResponseParts{signature, res.status, ToBytes(res.body)}, sig->second)) {
    if (res.status == 401 || res.status == 426) {  // the Hub could not sign: show what it said, but never act on it as an authenticated answer
      out.Set("status", res.status); out.Set("error", "UNAUTHORIZED"); out.Set("unsigned", true);
      return out;
    }
    out.Set("status", 0); out.Set("error", "UNAVAILABLE"); out.Set("message", "the answer is not signed by the Hub this device paired with");
    return out;
  }
  out.Set("status", res.status);
  // a file route's answer is the file when it succeeds, whatever its Content-Type says (the header is not signed; the bytes are)
  if (raw && res.status == 200) {
    *raw = std::move(res.body);
    return out;
  }
  try { out.Set("body", ParseJson(res.body)); } catch (const ProtocolError&) { out.Set("status", 0); out.Set("error", "UNAVAILABLE"); }
  return out;
}

namespace {
Json Answer(const Json& r) {  // a signed answer as the Hub's {"ok":…}: a refusal keeps its code, a failed network is UNAVAILABLE
  if (IntOf(r, "status") == 0) return Fail(StrOf(r, "error").empty() ? "UNAVAILABLE" : StrOf(r, "error"), StrOf(r, "message"));
  const Json* body = r.Get("body");
  if (IntOf(r, "status") != 200) return Fail(body ? StrOf(*body, "error") : "UNAVAILABLE", body ? StrOf(*body, "message") : std::string());
  Json out = body && body->is_object() ? *body : Json::MakeObject();
  out.Set("ok", true);
  return out;
}
}  // namespace

Json HubClient::PutFile(const std::string& hash, const Bytes& sealed) {
  return Answer(Signed("PUT", "/v2/blob/" + hash, ToString(sealed), nullptr));
}

Json HubClient::GetFile(const std::string& hash, Bytes* sealed) {
  std::string raw;
  const Json r = Signed("GET", "/v2/blob/" + hash, std::string(), &raw);
  if (IntOf(r, "status") != 200 || r.Has("body")) return Answer(r);
  if (raw.empty() || raw.size() > static_cast<size_t>(kBlobBytes)) return Fail("BLOB_MISMATCH", "the Hub answered no file, or more than a file can be");
  Bytes bytes = ToBytes(raw);
  if (Hex(crypto_->Sha256(bytes)) != hash) return Fail("BLOB_MISMATCH", "the Hub answered other bytes than that file");  // the Hub is not trusted with them
  if (sealed) *sealed = std::move(bytes);
  Json ok = Json::MakeObject();
  ok.Set("ok", true);
  return ok;
}

Json HubClient::DeleteFile(const std::string& hash) { return Answer(Signed("DELETE", "/v2/blob/" + hash, std::string(), nullptr)); }
// Every file, a page at a time (SPEC 8.8): each page must list hashes in order after the last one, and make progress while `more` is true.
Json HubClient::ListFiles(int64_t page) {
  if (page < 1 || page > 1000) return Fail("BAD_REQUEST", "a page lists 1 to 1000 files");
  auto is_hash = [](const std::string& h) {
    if (h.size() != 64) return false;
    for (char c : h) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
  };
  Json all = Json::MakeArray();
  std::string after;
  for (;;) {
    const Json r = Answer(Signed("GET", "/v2/blobs?after=" + after + "&limit=" + std::to_string(page), std::string(), nullptr));
    if (!IsOk(r)) return r;
    const Json* blobs = r.Get("blobs");
    const Json* more = r.Get("more");
    if (!blobs || !blobs->is_array() || !more || !more->is_bool() || static_cast<int64_t>(blobs->items().size()) > page) return Fail("UNAVAILABLE", "the list of files is not well formed");
    for (const Json& b : blobs->items()) {
      const std::string hash = StrOf(b, "hash");
      const Json* bytes = b.Get("bytes");
      if (!is_hash(hash) || hash <= after || !bytes || !bytes->is_int()) return Fail("UNAVAILABLE", "the list of files is not in order");
      after = hash;
      all.Push(b);
    }
    if (!more->as_bool()) break;
    if (blobs->items().empty()) return Fail("UNAVAILABLE", "the Hub listed no files but said more remain");
  }
  Json out = Json::MakeObject();
  out.Set("ok", true);
  out.Set("blobs", std::move(all));
  return out;
}

Json HubClient::PairStart(const std::string& qr_text, const std::string& name, const std::string& platform) {
  const Json made = core_->PairingMakeRequest(qr_text, name, platform);
  if (!IsOk(made)) return made;
  hub_key_ = DecodeBase64(StrOf(made, "hubPublicKey"), 65, 65);
  HttpRequest req;
  req.method = "POST"; req.target = "/v2/pair/request"; req.body = CanonicalJson(*made.Get("request"));
  const HttpResponse res = transport_(req);
  if (res.status == 0) return Fail("UNAVAILABLE", "the desktop did not answer");
  Json body;
  try { body = ParseJson(res.body); } catch (const ProtocolError&) { return Fail("UNAVAILABLE", "not JSON"); }
  if (res.status != 200) return Fail(StrOf(body, "error"), StrOf(body, "message"));
  const Json accepted = core_->PairingAccept(body);
  if (!IsOk(accepted)) return accepted;
  pairing_id_ = StrOf(accepted, "pairingId");
  Json r = Json::MakeObject();
  r.Set("ok", true); r.Set("state", StrOf(accepted, "state")); r.Set("checkNumber", *made.Get("checkNumber"));
  return r;
}

// A signed call that did not come back as an authenticated answer with a body (status 0, or an unsigned 401/426: usually a clock the Hub will not accept).
Json HubClient::Unanswered(const Json& answer, const std::string& what) {
  const int64_t status = IntOf(answer, "status");
  if (status == 401 || status == 426) return Fail("UNAUTHORIZED", what + ": the Hub did not accept this device's request (is the clock right?)");
  return Fail("UNAVAILABLE", StrOf(answer, "message").empty() ? what + ": the Hub did not answer" : StrOf(answer, "message"));
}

void HubClient::AckCursor() {
  Json ack = Json::MakeObject();
  const int64_t cursor = core_->cursor();
  ack.Set("seq", cursor);
  const Json answer = Call("POST", "/v2/ack", &ack);
  if (IntOf(answer, "status") == 200) acked_ = cursor;  // otherwise the next sync asks again: the Hub holds compaction behind a device that never acknowledges
}

Json HubClient::BootstrapNow() {
  const Json answer = Call("GET", "/v2/bootstrap", nullptr);
  const Json* body = answer.Get("body");
  if (!body || !body->is_object()) return Unanswered(answer, "bootstrap");
  if (IntOf(answer, "status") != 200) return Fail(StrOf(*body, "error").empty() ? "UNAVAILABLE" : StrOf(*body, "error"), "bootstrap");
  const Json* head = body->Get("head");
  if (!head || !head->is_int() || head->as_int() < 0) return Fail("UNAVAILABLE", "the bootstrap has no valid journal head");
  if (head->as_int() < core_->cursor()) return Fail("HUB_MISMATCH", "the Hub's journal is older than this device's");
  const Json* after = body->Get("after");
  const Json* snapshot = body->Get("snapshot");
  const bool has_snapshot = snapshot && !snapshot->is_null();
  const Json* up_to = has_snapshot ? snapshot->Get("upTo") : nullptr;
  if (!after || !after->is_int() || after->as_int() < core_->cursor() || after->as_int() > head->as_int() ||
      (has_snapshot ? !up_to || !up_to->is_int() || up_to->as_int() != after->as_int() : after->as_int() != 0))
    return Fail("UNAVAILABLE", "the bootstrap checkpoint disagrees with the journal head or cursor");
  Json b = *body;
  b.Set("ok", true);
  const Json done = core_->Bootstrap(b);
  if (IsOk(done)) AckCursor();  // a bootstrap that lands on the head has no entries to acknowledge afterwards
  return done;
}

Json HubClient::PairPoll() {
  std::string id = pairing_id_;
  if (id.empty()) id = core_->PairingIdInProgress();
  if (id.empty()) return Fail("NOT_READY", "no pairing in progress");
  HttpRequest req;
  req.method = "GET"; req.target = "/v2/pair/status?id=" + id;
  const HttpResponse res = transport_(req);
  if (res.status == 0) return Fail("UNAVAILABLE", "the desktop did not answer");
  Json body;
  try { body = ParseJson(res.body); } catch (const ProtocolError&) { return Fail("UNAVAILABLE", "not JSON"); }
  if (res.status != 200) return Fail(StrOf(body, "error"), StrOf(body, "message"));
  const Json accepted = core_->PairingAccept(body);
  if (!IsOk(accepted)) return accepted;
  Json r = Json::MakeObject();
  r.Set("ok", true); r.Set("state", StrOf(accepted, "state"));
  if (StrOf(accepted, "state") == "approved") {
    // the device is enrolled and says so durably (Status "needsBootstrap"): whatever fails from here, the next Sync starts the bootstrap again
    hub_key_.clear();
    pairing_id_.clear();
    const Json synced = Sync();
    r.Set("synced", IsOk(synced) && synced.Get("complete") && synced.Get("complete")->as_bool());
    if (!IsOk(synced)) r.Set("syncError", StrOf(synced, "error"));
  } else if (StrOf(accepted, "state") == "denied") {
    pairing_id_.clear();
  }
  return r;
}

Json HubClient::Sync(bool push) {
  Json result = Json::MakeObject();
  int64_t sent = 0, applied = 0;
  bool caught_up = false, drained = false, retry = false;
  if (IsOk(core_->Status()) && core_->Status().Get("needsBootstrap") && core_->Status().Get("needsBootstrap")->as_bool()) {
    const Json boot = BootstrapNow();  // a phone that has paired and has not bootstrapped (yet, or after a restart) starts here
    if (!IsOk(boot)) return boot;
  }
  for (int round = 0; round < limits.rounds && !drained; ++round) {
    // pull first: the journal is applied (and our pending commands rebased) before anything is sent, and nothing is sent until the Hub's head is reached
    caught_up = false;
    for (int page = 0; page < limits.pages && !caught_up; ++page) {
      const Json status = core_->Status();
      const Json answer = Call("GET", "/v2/ops?after=" + std::to_string(IntOf(status, "cursor")) + "&limit=1000", nullptr);
      const int64_t code = IntOf(answer, "status");
      const Json* body = answer.Get("body");
      if (!body || !body->is_object()) return Unanswered(answer, "pull");
      if (code == 410) {  // STALE_CURSOR: the Hub compacted past us: start again from its snapshot
        const Json boot = BootstrapNow();
        if (!IsOk(boot)) return boot;
        continue;
      }
      if (code != 200) {
        const std::string error = StrOf(*body, "error");
        if (error == "DEVICE_REVOKED") core_->OutboxResult("", *body);  // the role is kept: edits stop being accepted
        return Fail(error.empty() ? "UNAVAILABLE" : error, "pull");
      }
      const Json* entries = body->Get("entries");
      const Json* head = body->Get("head");
      if (!entries || !entries->is_array() || !head || !head->is_int() || head->as_int() < 0) return Fail("UNAVAILABLE", "the answer to a pull is not well formed");
      if (head->as_int() < core_->cursor()) return Fail("HUB_MISMATCH", "the Hub's journal is older than this device's");
      if (entries->items().empty()) {
        if (head->as_int() != core_->cursor()) return Fail("UNAVAILABLE", "the Hub returned no entries before its head");
        caught_up = true;  // nothing after our cursor (a page always holds at least one entry): the Hub has nothing more for us
        break;
      }
      if (entries->items().size() > static_cast<uint64_t>(head->as_int() - core_->cursor()))
        return Fail("UNAVAILABLE", "the Hub returned entries beyond its head");
      Json in = Json::MakeObject();
      in.Set("entries", *entries);
      const Json got = core_->ApplyJournal(in);
      if (!IsOk(got)) return got;
      applied += IntOf(got, "applied");
      if (!got.Get("blocked")->is_null()) {  // an entry this version cannot read or verify: report it and send nothing
        if (acked_ < core_->cursor()) AckCursor();
        result.Set("blocked", *got.Get("blocked"));
        result.Set("ok", true); result.Set("complete", false); result.Set("sent", sent); result.Set("applied", applied);
        return result;
      }
      if (core_->cursor() >= head->as_int()) caught_up = true;
    }
    // The cursor is durable after ApplyJournal. One receipt covers every page in this round.
    if (acked_ < core_->cursor()) AckCursor();
    if (!caught_up) break;  // the page budget ran out before the head: report incomplete, send nothing yet
    if (!push) {
      drained = true;  // a pull only: the outbox is not looked at
      break;
    }
    // then send the outbox in deviceSeq order, without what must not have its effect any more after this pull
    core_->SettleOutbox();
    const Json out = core_->OutboxNext(limits.batch);
    if (out.Get("envelopes")->items().empty()) { drained = true; break; }
    for (const Json& e : out.Get("envelopes")->items()) {
      const Json answer = Call("POST", "/v2/ops", &e);
      const Json* body = answer.Get("body");
      if (!body || !body->is_object()) return Unanswered(answer, "send");
      const Json outcome = core_->OutboxResult(StrOf(e, "commandId"), *body);
      ++sent;
      const std::string action = StrOf(outcome, "action");
      if (action == "done") continue;
      if (action == "stop") result.Set("stopped", *body);
      else if (action == "retry") retry = true;
      break;  // "pull" or "reseal": the journal or the epoch moved; the next round starts from there
    }
    if (result.Has("stopped") || retry) break;
    // the next round pulls again (our own entries come back and leave `pending`) and finds the outbox empty, or sends the next hundred
  }
  result.Set("ok", true); result.Set("sent", sent); result.Set("applied", applied);
  result.Set("complete", caught_up && drained && !retry && !result.Has("stopped"));
  return result;
}

Json HubClient::Watch(int wait_seconds) {
  const int wait = std::clamp(wait_seconds, 1, 3);
  const Json status = core_->Status();
  if (IsOk(status) && status.Get("needsBootstrap") && status.Get("needsBootstrap")->as_bool()) {
    Json r = Json::MakeObject();
    r.Set("ok", true); r.Set("changed", true);  // not bootstrapped yet: a pull is what to do
    return r;
  }
  const Json answer = Call("GET", "/v2/ops?after=" + std::to_string(IntOf(status, "cursor")) + "&limit=1&wait=" + std::to_string(wait), nullptr);
  const int64_t code = IntOf(answer, "status");
  const Json* body = answer.Get("body");
  if (!body || !body->is_object()) return Unanswered(answer, "watch");
  Json r = Json::MakeObject();
  if (code == 410) { r.Set("ok", true); r.Set("changed", true); return r; }  // STALE_CURSOR: the next pull bootstraps
  if (code != 200) {
    const std::string error = StrOf(*body, "error");
    return Fail(error.empty() ? "UNAVAILABLE" : error, "watch");
  }
  const Json* entries = body->Get("entries");
  const Json* head = body->Get("head");
  if (!entries || !entries->is_array() || !head || !head->is_int() || head->as_int() < 0)
    return Fail("UNAVAILABLE", "the answer to a watch is not well formed");
  if (head->as_int() < core_->cursor()) return Fail("HUB_MISMATCH", "the Hub's journal is older than this device's");
  if (entries->items().empty() != (head->as_int() == core_->cursor()))
    return Fail("UNAVAILABLE", "the watch entries disagree with the journal head");
  r.Set("ok", true); r.Set("changed", !entries->items().empty());
  return r;
}

Json HubClient::PutSnapshot() {
  const Json snap = core_->Snapshot();
  if (!IsOk(snap)) return snap;
  const Json answer = Call("PUT", "/v2/snapshot", snap.Get("snapshot"));
  Json r = Json::MakeObject();
  r.Set("ok", IntOf(answer, "status") == 200);
  if (IntOf(answer, "status") != 200) r.Set("error", answer.Has("body") ? Json(StrOf(*answer.Get("body"), "error")) : Json("UNAVAILABLE"));
  return r;
}

}  // namespace crescent::sync
