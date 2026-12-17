// Copyright 2026 Crescent Authors. MIT License.
// The driver of a move of the whole Hub (hosting_move.h; README, "Moving the whole Hub", says which calls it makes and why). Its own record holds the step it is at. Every step is safe
// to make again, so a crash anywhere goes on from the record. Two notes are written before the request they are about leaves: that the activation may have been sent, and that the switch
// may have been sent. From then on only a receipt or a signed refusal that verifies changes anything, whatever else is heard.
#include "native/core/sync/hosting_move.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>

#include "native/core/sync/crypto.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hosting_transfer.h"
#include "native/core/sync/store.h"
#include "native/core/sync/transport.h"

namespace crescent::sync {
namespace {

constexpr int64_t kRecordVersion = 1;
constexpr char kRecordKey[] = "move";    // the record
constexpr char kAnswerKey[] = "intent";  // beside it, written with it: the whole answer of homeIntent (the service takes no new checkpoint once it paused)
constexpr int64_t kFirstWaitMs = 1000, kLongestWaitMs = 5 * 60 * 1000;
constexpr int64_t kHeartbeatMs = 30 * 60 * 1000;  // the accounts service stops a move nobody has named for a day
constexpr int64_t kDiskMargin = 1073741824;       // on top of the vault and a tenth of it
constexpr int64_t kInstallMs = 60 * 1000;         // with less than this before the pause ends, the copy is not installed
constexpr int kFilesPerStep = 8;
constexpr int64_t kBytesPerStep = 16 * 1024 * 1024;
constexpr int kReceiptPages = 256;                // far beyond the moves a vault can have made

const Json& At(const Json& o, const char* key) { static const Json missing; const Json* v = o.Get(key); return v ? *v : missing; }
std::string Str(const Json& o, const char* key) { const Json& v = At(o, key); return v.is_string() ? v.as_string() : std::string(); }
int64_t Int(const Json& o, const char* key) { const Json& v = At(o, key); return v.is_int() ? v.as_int() : 0; }
bool True(const Json& o, const char* key) { const Json& v = At(o, key); return v.is_bool() && v.as_bool(); }
bool Ok(const Json& o) { return True(o, "ok"); }
Json Object(std::initializer_list<std::pair<const char*, Json>> fields) {
  Json r = Json::MakeObject();
  for (const auto& f : fields) r.Set(f.first, f.second);
  return r;
}
Json Refused(const std::string& code) { return Object({{"ok", Json(false)}, {"error", Json(code)}}); }
bool Over(const std::string& step) { return step == "done" || step == "cancelled" || step == "failed"; }
// The code the screens are told when an answer sends the move to ask what became of it. The record keeps the answer's own code, which decides what is done.
const char* Shown(const std::string& why) {
  if (why == "offline" || why == "UNAVAILABLE") return "offline";
  if (why == "ENTITLEMENT_INACTIVE") return "planEnded";
  if (why == "DEVICE_LIMIT") return "deviceLimit";
  if (why == "STORAGE_FULL") return "storageFull";
  if (why == "DEVICE_REVOKED") return "notMember";
  return why == "timedOut" ? "timedOut" : "unconfirmed";
}
// The steps in which what happened is known and only has to be applied and told: nothing stops them.
bool Settled(const std::string& step) { return step == "complete" || step == "abort" || step == "open" || step == "discard" || step == "stage" || step == "ack" || step == "tell" || Over(step); }

Json ArrayOf(const std::vector<Json>& items) {
  Json r = Json::MakeArray();
  for (const Json& item : items) r.Push(item);
  return r;
}

bool IsUuid(const std::string& text) {
  if (text.size() != 36) return false;
  for (size_t i = 0; i < text.size(); ++i) {
    const char ch = text[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (ch != '-') return false;
    } else if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) {
      return false;
    }
  }
  return true;
}

std::string NewMoveId(const Crypto& crypto) {
  Bytes b = crypto.Random(16);
  b[6] = static_cast<uint8_t>((b[6] & 0x0f) | 0x40);
  b[8] = static_cast<uint8_t>((b[8] & 0x3f) | 0x80);
  const std::string hex = Hex(b);
  return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" + hex.substr(20);
}

// An answer of the sync service. status 0: nothing that can be used came back ("offline": nothing answered at all; "unconfirmed": something no key of the service signed).
struct Reply {
  int status = 0;
  Json body = Json::MakeObject();
  std::string error;  // the code of a refusal, or "offline" or "unconfirmed"
  bool ok() const { return status == 200; }
};

}  // namespace

Json HostingPlacement(const Json& answer) {
  if (Int(answer, "status") == 0) return Object({{"status", Json(0)}});
  const Json& body = At(answer, "body");
  const Json& sequence = At(body, "moveSeq");
  if (Int(answer, "status") != 200 || !IsUuid(Str(body, "relationship")) || !sequence.is_int() || sequence.as_int() < 0) return Json::MakeObject();
  return Object({{"relationship", At(body, "relationship")}, {"sequence", sequence}});
}

Json HostingReceipts(const std::function<Json(int64_t after)>& page) {
  Json all = Json::MakeArray();
  int64_t after = 0;
  for (int count = 0; count < kReceiptPages; ++count) {
    const Json answer = page(after);
    const Json& body = At(answer, "body");
    const Json& moves = At(body, "moves");
    if (Int(answer, "status") != 200 || !moves.is_array()) break;
    for (const Json& receipt : moves.items()) {
      const int64_t index = Int(At(receipt, "payload"), "index");
      if (index <= after) return Json::MakeArray();  // not oldest first: nothing of it is used
      after = index;
      all.Push(receipt);
    }
    if (!True(body, "more")) return all;
  }
  return Json::MakeArray();  // cut short: the driver takes the whole list or none
}

struct HostingMove::Impl {
  Config config;
  std::unique_ptr<Crypto> crypto;
  std::unique_ptr<Store> store;

  // What this process knows and need not keep.
  int64_t wait_ms = 0;     // the backoff
  int64_t next_delay = 0;  // what the last step asks the host to wait
  std::string problem;
  int64_t need_bytes = 0, free_disk = -1;
  Json kit;                                      // the Recovery Kit to show
  std::optional<Json> upload_copy;               // hostingUploadCopy of the frozen Hub
  std::optional<Json> files;                     // the vault's files at the service, as last listed
  std::set<std::string> staged;                  // the files of a move home this process has staged
  std::unique_ptr<PersistentHub> home;           // the Hub being received into
  const crescent_store* home_store = nullptr;

  explicit Impl(Config c) : config(std::move(c)) {}

  // ---- the record ----
  std::optional<Json> Load() const { return store->GetJson(HostingMove::kSpace, kRecordKey); }
  void Write(const Json& record, const Json* answer = nullptr) const {
    store->Begin();
    try {
      store->PutJson(HostingMove::kSpace, kRecordKey, record);
      if (answer) {
        if (answer->is_null()) store->Del(HostingMove::kSpace, kAnswerKey);
        else store->PutJson(HostingMove::kSpace, kAnswerKey, *answer);
      }
      store->Commit();
    } catch (...) {
      store->Rollback();
      throw;
    }
  }
  std::optional<Json> Answer() const { return store->GetJson(HostingMove::kSpace, kAnswerKey); }
  void Go(Json& n, const char* step, const Json* answer = nullptr) {
    n.Set("step", step);
    Write(n, answer);
  }
  void Finish(Json& n, const char* step, const std::string& why) {
    if (std::string(step) != "done" && !DropFetched(n)) return Wait("store");  // not over while its copy is here
    n.Set("step", step);
    n.Set("problem", why.empty() ? Json() : Json(why));
    const Json none;
    Write(n, &none);
    problem = why;
  }

  // ---- waiting ----
  void Wait(const std::string& code) {
    problem = code;
    wait_ms = wait_ms ? std::min(wait_ms * 2, kLongestWaitMs) : kFirstWaitMs;
    next_delay = wait_ms;
  }
  void Moved() { wait_ms = 0; next_delay = 0; }

  // ---- the answer to the host ----
  Json StateOf(const std::optional<Json>& n) const {
    Json r = Json::MakeObject();
    r.Set("ok", true);
    std::string state = "idle";
    Json direction, move_id;
    bool can_cancel = false, applied = false;
    std::string why = problem;
    Json progress = Object({{"files", Object({{"done", Json(0)}, {"total", Json(0)}})}, {"bytes", Object({{"done", Json(0)}, {"total", Json(0)}})}});
    if (n && Int(*n, "v") != kRecordVersion) {
      state = "starting";
      why = "updateRequired";
    } else if (n) {
      const std::string step = Str(*n, "step");
      const bool upload = Str(*n, "direction") == "to-cloud";
      direction = Json(upload ? "upload" : "home");
      move_id = Json(Str(*n, "moveId"));
      const bool sent = True(*n, "sent");
      if (Over(step)) { state = step; why = Str(*n, "problem"); }
      else if (step == "resolve") state = !Str(*n, "cancel").empty() && !sent ? "cancelling" : "checking";
      else if (Settled(step)) state = "finishing";
      else if (!Str(*n, "cancel").empty()) state = "cancelling";
      else if (step == "book") state = "starting";
      else if (step == "intent" || step == "freeze" || step == "receive") state = "preparing";
      else if (step == "prepare" || step == "files" || step == "fetch") state = "copying";
      else if (step == "kit") state = "kit";
      else state = "switching";
      can_cancel = !sent && !Settled(step) && Str(*n, "cancel").empty();
      // The vault is where the move ends, as far as this computer is concerned: the host may take up its new role. It keeps what it gave the driver until the move is over.
      applied = step == "done" || ((step == "ack" || step == "tell") && Str(*n, "end") == "committed");
      progress = Object({{"files", Object({{"done", Json(Int(*n, "filesDone"))}, {"total", Json(Int(*n, "filesTotal"))}})},
                         {"bytes", Object({{"done", Json(Int(*n, "bytesDone"))}, {"total", Json(Int(*n, "bytesTotal"))}})}});
    }
    r.Set("state", state); r.Set("direction", std::move(direction)); r.Set("moveId", std::move(move_id));
    r.Set("problem", why.empty() ? Json() : Json(why));
    r.Set("nextDelayMs", next_delay); r.Set("canCancel", can_cancel); r.Set("applied", applied); r.Set("progress", std::move(progress));
    if (why == "disk" && need_bytes > 0) { r.Set("needBytes", need_bytes); r.Set("freeBytes", free_disk); }
    if (state == "kit" && kit.is_object()) r.Set("kit", kit);
    return r;
  }

  // ---- the sync service ----
  HttpRequest Signed(const std::string& vault, const std::string& method, const std::string& target, std::string body, const KeyPair& key, const std::string& device) const {
    HttpRequest request;
    request.method = method;
    request.target = "/v2/vaults/" + vault + target;
    request.body = std::move(body);
    RequestParts parts;
    parts.method = method; parts.path = request.target; parts.body = ToBytes(request.body);
    parts.timestamp = config.now(); parts.nonce = Base64(crypto->Random(16)); parts.device = device;
    request.headers["Crescent-Protocol"] = "2";
    request.headers["Crescent-Device"] = device;
    request.headers["Crescent-Timestamp"] = std::to_string(parts.timestamp);
    request.headers["Crescent-Nonce"] = parts.nonce;
    request.headers["Crescent-Signature"] = SignRequest(*crypto, key.handle, parts);
    return request;
  }
  static Reply Parsed(int status, const std::string& body) {
    Reply reply;
    try {
      reply.body = ParseJson(body);
    } catch (const ProtocolError&) {
      reply.error = "unconfirmed";
      return reply;
    }
    reply.status = status;
    if (status != 200) reply.error = Str(reply.body, "error").empty() ? std::string("unconfirmed") : Str(reply.body, "error");
    return reply;
  }
  // A call of the live hosting: only an answer the service's pinned key signed for this request is one.
  Reply Call(const std::string& vault, const Bytes& pin, const std::string& method, const std::string& target, std::string body, const KeyPair& key, const std::string& device) {
    const HttpRequest request = Signed(vault, method, target, std::move(body), key, device);
    const HttpResponse response = config.service(request);
    Reply none;
    none.error = response.status == 0 ? "offline" : "unconfirmed";
    if (response.status == 0) return none;
    std::string signature;
    for (const auto& header : response.headers) {
      std::string name = header.first;
      for (char& c : name) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
      if (name == "crescent-hub-signature") signature = header.second;
    }
    if (signature.empty() || !VerifyResponse(*crypto, pin, ResponseParts{request.headers.at("Crescent-Signature"), response.status, ToBytes(response.body)}, signature)) return none;
    return Parsed(response.status, response.body);
  }
  // A move-scoped call (switch, outcome, acknowledge), signed by the computer's key of the move. The answer is not signed: what it carries is believed only when it verifies itself.
  Reply MoveCall(const std::string& vault, const char* operation, const Json& body, const KeyPair& key, const std::string& device) {
    const HttpResponse response = config.service(Signed(vault, "POST", std::string("/v2/hosting/") + operation, CanonicalJson(body), key, device));
    if (response.status == 0) { Reply none; none.error = "offline"; return none; }
    return Parsed(response.status, response.body);
  }

  // ---- proofs ----
  // A receipt of this very move: signed by both transport keys the move pinned. The Hub verifies the rest when it applies it.
  bool IsReceipt(const Json& n, const Json& receipt) const {
    try {
      const HostingAccepted accepted = VerifyHostingReceiptAuthorities(*crypto, receipt);
      const Json& payload = At(receipt, "payload");
      return Str(payload, "moveId") == Str(n, "moveId") && Str(payload, "vault") == Str(n, "vault") && Str(payload, "member") == Str(n, "device") &&
             Base64(accepted.source) == Str(n, "source") && Base64(accepted.destination) == Str(n, "destination");
    } catch (const ProtocolError& e) {
      if (e.code() == "CRYPTO") throw;
      return false;
    }
  }
  // A refusal of this very move, signed by the service's key.
  bool IsRefusal(const Json& n, const Json& refusal) const {
    try {
      const bool upload = Str(n, "direction") == "to-cloud";
      VerifyHostingRefusal(*crypto, refusal, Str(n, "vault"), Str(n, "moveId"), Str(n, "direction"), DecodeBase64(Str(n, upload ? "destination" : "source"), 65, 65));
      return true;
    } catch (const ProtocolError& e) {
      if (e.code() == "CRYPTO") throw;
      return false;
    }
  }
  void Proven(Json& n, const char* step, const Json& proof) {
    n.Set("proof", proof);
    Go(n, step);
    Moved();
  }
  // Takes up what an answer to the outcome question proves. False, and nothing changed: it proves nothing.
  bool Proof(Json& n, const Reply& reply) {
    const bool upload = Str(n, "direction") == "to-cloud";
    const Json& outcome = At(reply.body, "outcome");
    const std::string result = reply.ok() ? Str(outcome, "result") : std::string();
    if (result == "committed" && IsReceipt(n, At(outcome, "receipt"))) Proven(n, upload ? "complete" : "open", At(outcome, "receipt"));
    else if (result == "refused" && IsRefusal(n, At(outcome, "refusal"))) Proven(n, upload ? "abort" : "discard", At(outcome, "refusal"));
    else return false;
    return true;
  }
  static Json Question(const Json& n) { return Object({{"moveId", At(n, "moveId")}}); }

  // Nobody is signed in, or somebody else is. The accounts service is asked nothing and the move takes no step of its own. What the sync service proves became of it is applied
  // all the same, so that nothing stays frozen, or half received, for a move that has ended.
  void WithoutAccount(Json& n) {
    const std::string step = Str(n, "step");
    const bool upload = Str(n, "direction") == "to-cloud";
    // Applying a proof, and putting down a move nothing was asked for, are this computer's alone. Only the telling waits for the account.
    if ((Settled(step) && step != "tell") || (!True(n, "asked") && !Str(n, "cancel").empty())) return upload ? Upload(n) : Home(n);
    if (step != "tell" && True(n, "booked")) {
      Reply reply;
      if (upload) {
        const Source source = SourceOf(n);
        if (!source.hub) return Wait("store");
        reply = MoveCall(Str(n, "vault"), "outcome", Question(n), source.key, source.device);
      } else {
        if (!config.host->Replica()) return Wait("replica");
        reply = HomeMoveCall(n, "outcome", Question(n));
      }
      if (Proof(n, reply)) return;
    }
    Wait("account");
  }

  // ---- the accounts service ----
  // Every booking and every cancel name the placement the account had when the move began. It is asked for before the first booking and kept by the write that says the accounts
  // service may have heard of the move, so a retry of the same move ID repeats it. False: none came, nothing was asked of the move, and it waits.
  bool Placed(Json& n) {
    if (!Str(n, "relationship").empty()) return true;
    const Json placed = config.host->Placement();
    if (Str(placed, "relationship").empty() || !At(placed, "sequence").is_int()) {
      Wait(placed.Has("status") ? "offline" : "unavailable");
      return false;
    }
    n.Set("relationship", At(placed, "relationship"));
    n.Set("sequence", At(placed, "sequence"));
    n.Set("asked", true);
    Write(n);
    return true;
  }
  Json Ask(const Json& n, const char* action, std::initializer_list<std::pair<const char*, Json>> more = {}) {
    Json request = Object({{"action", Json(action)}, {"moveId", At(n, "moveId")}});
    for (const auto& field : more) request.Set(field.first, field.second);
    return config.host->Accounts(request);
  }
  // Its error code, with "reason" for a move it asks to try again.
  static std::string Code(const Json& answer) { return Str(At(answer, "body"), "error"); }
  static int64_t Status(const Json& answer) { return Int(answer, "status"); }

  // What proves to the accounts service that a member of the vault asks to take it: {"ok":true,"proof":..}, or why this computer cannot sign it.
  Json MemberProof(const Json& n) {
    DesktopReplica* replica = config.host->Replica();
    if (!replica) return Refused("NOT_READY");
    std::string proof;
    const Json made = replica->WithDeviceKey([&](const KeyPair& key, const std::string&) {
      std::string message = "crescent/v2/hosted-move";
      message.push_back('\0');
      message += CanonicalJson(Object({{"account", Json(config.account)}, {"destination", At(n, "destination")}, {"device", At(n, "device")},
                                       {"installation", Json(config.installation)}, {"moveId", At(n, "moveId")}, {"source", At(n, "source")}, {"vault", At(n, "vault")}}));
      proof = Base64(crypto->Sign(key.handle, ToBytes(message)));
      return Object({{"ok", Json(true)}});
    });
    return Ok(made) ? Object({{"ok", Json(true)}, {"proof", Json(proof)}}) : made;
  }

  // Asks the accounts service to stop the move. It may never have booked it (the booking was lost on the way), so the cancel names all that a booking would; a booked move
  // needs none of it. True once the service holds nothing of the move that could go on: it closed it, had closed it, finished it, or (a move home) refused the proof, so it has
  // no booking of it and would refuse a late one too. A computer removed from the vault can sign none, and ends that way.
  bool SendCancel(Json& n) {
    if (!Placed(n)) return false;
    const bool home = Str(n, "direction") == "to-personal";
    Json request = Object({{"action", Json("cancel")}, {"moveId", At(n, "moveId")}, {"reason", Json(Str(n, "cancel") == "disk" ? "disk" : "mover")}, {"vault", At(n, "vault")},
                           {"direction", At(n, "direction")}, {"relationship", At(n, "relationship")}, {"sequence", At(n, "sequence")}});
    if (home) {
      request.Set("device", At(n, "device"));
      request.Set("sourcePublicKey", At(n, "source"));
      request.Set("destinationPublicKey", At(n, "destination"));
      const Json proved = MemberProof(n);
      if (Ok(proved)) request.Set("memberProof", At(proved, "proof"));
      else if (Str(proved, "error") != "DEVICE_REVOKED" && !True(n, "booked")) {  // (a booked move is stopped without one)
        Wait("replica");
        return false;
      }
    }
    const Json answer = config.host->Accounts(request);
    const std::string code = Code(answer);
    if (Status(answer) == 200 || code == "move_cancelled" || code == "move_finished" || (home && code == "member_proof_required")) return true;
    if (code == "move_conflict") {
      // Another move of the account is open, or the account has left the placement named here. No booking of this move follows a cancel, so the next one asks where it is now.
      n.Set("relationship", Json());
      Write(n);
    }
    Wait(Status(answer) == 0 ? "offline" : "unconfirmed");
    return false;
  }

  // Stops the move at the accounts service. Only its "cancelled", or "there was nothing to stop", counts; a switch that won is found by the outcome.
  bool Stop(Json& n) {
    if (!SendCancel(n)) return false;
    n.Set("stopAnswered", "cancelled");
    Write(n);
    return true;
  }

  // At least this often while it copies, or the accounts service takes the computer for gone. It also says when the service wants the move stopped.
  void Heartbeat(Json& n) {
    const int64_t now = config.now();
    if (Int(n, "heartbeat") && now - Int(n, "heartbeat") < kHeartbeatMs) return;
    const Json answer = Ask(n, "progress");
    if (Status(answer) != 200) return;
    n.Set("heartbeat", now);
    if (True(At(answer, "body"), "stopping") && Str(n, "cancel").empty()) n.Set("cancel", "accounts");
    Write(n);
  }

  void Counters(Json& n, int64_t done, int64_t total, int64_t bytes_done, int64_t bytes_total) {
    n.Set("filesDone", done); n.Set("filesTotal", total); n.Set("bytesDone", bytes_done); n.Set("bytesTotal", bytes_total);
  }

  // An answer to a step that is not the success it expects: nothing is concluded from it. The outcome is asked next.
  void Resolve(Json& n, const std::string& from, const std::string& why) {
    n.Set("from", from); n.Set("why", why);
    Go(n, "resolve");
    Wait(Shown(why));
  }

  // ======================================================================== an upload: this computer's Hub the source
  struct Source {
    DesktopHub* hub = nullptr;
    KeyPair key;
    std::string device;
  };
  Source SourceHub() {
    Source s;
    s.hub = config.host->Hub();
    if (!s.hub || !s.hub->opened() || !s.hub->core()) return Source();
    s.key = KeyPair{s.hub->core()->key_handle(), s.hub->core()->public_key()};
    s.device = s.hub->core()->device_id();
    return s;
  }
  // The Hub the record is about, or none.
  Source SourceOf(const Json& n) {
    Source s = SourceHub();
    if (!s.hub || s.device != Str(n, "device") || s.hub->core()->vault() != Str(n, "vault")) return Source();
    return s;
  }
  static Json HubStatus(DesktopHub* hub) { return At(hub->Call("hostingStatus", Json()), "state"); }
  bool FrozenFor(const Json& n, DesktopHub* hub) const {
    const Json state = HubStatus(hub);
    return Str(state, "phase") == "frozen" && Str(At(At(state, "offer"), "payload"), "moveId") == Str(n, "moveId");
  }

  void Upload(Json& n) {
    const std::string step = Str(n, "step");
    const Source source = SourceOf(n);
    if (!source.hub) return Wait("store");
    DesktopHub* hub = source.hub;
    const std::string vault = Str(n, "vault"), move_id = Str(n, "moveId");

    if (!Str(n, "cancel").empty() && !Settled(step) && step != "resolve") {
      if (!True(n, "asked")) return Finish(n, "cancelled", std::string());  // the accounts service never heard of it
      if (Str(n, "stopAnswered").empty() && !Stop(n)) return;
      // Nothing is concluded from that either: the service that signs says what became of the move.
      if (Str(n, "destination").empty()) return Finish(n, "cancelled", std::string());  // never booked at the sync service: nothing is frozen, nothing is there to resolve
      n.Set("from", step); n.Set("why", "cancel");
      Go(n, "resolve");
      return Moved();
    }
    if (step == "book") return BookUpload(n, source);
    const Bytes pin = DecodeBase64(Str(n, "destination"), 65, 65);
    const Json destination = Object({{"destination", Json(Str(n, "destination"))}});

    if (step == "intent") {
      Json args = destination;
      args.Set("moveId", move_id);
      const Json made = hub->Call("hostingUploadIntent", args);
      if (!Ok(made)) {
        const std::string error = Str(made, "error");
        if (error == "MOVE_CANCELLED") return Resolve(n, "intent", error);
        if (error == "NOT_READY" && Str(made, "reason") == "membership") return Wait("membership");
        if (error == "MOVE_IN_PROGRESS" || error == "HUB_MOVED") return Wait("otherMove");
        return Wait(error == "NOT_READY" ? "membership" : "store");
      }
      const Json body = Object({{"intent", At(made, "intent")}, {"membership", At(made, "membership")}, {"checkpoint", At(made, "checkpoint")}});
      const Reply reply = Call(vault, pin, "POST", "/v2/hosting/preflight", CanonicalJson(body), source.key, source.device);
      if (!reply.ok() || !True(reply.body, "ready")) return Resolve(n, "intent", reply.error.empty() ? "unconfirmed" : reply.error);
      int64_t count = static_cast<int64_t>(At(made, "files").items().size()), bytes = 0;
      for (const Json& file : At(made, "files").items()) bytes += Int(file, "bytes");
      Counters(n, 0, count, 0, bytes);
      n.Set("intent", At(made, "intent"));
      Go(n, "freeze");
      return Moved();
    }

    if (step == "freeze") {
      Json args = destination;
      args.Set("intent", At(n, "intent"));
      const Json frozen = hub->Call("hostingFreeze", args);
      if (Ok(frozen)) { Go(n, "prepare"); return Moved(); }
      const std::string error = Str(frozen, "error");
      if (error == "MOVE_CANCELLED") return Resolve(n, "freeze", error);
      if (error == "MOVE_IN_PROGRESS" || error == "HUB_MOVED") return Wait("otherMove");
      if (error == "UNAVAILABLE" || error == "STORAGE") return Wait("store");
      // The Hub went on since the intent (a change, a phone, a membership record): the intent is made again.
      Go(n, "intent");
      return Wait(error == "NOT_READY" && Str(frozen, "reason") == "membership" ? "membership" : "");
    }

    if (step == "prepare" || step == "files") {
      Heartbeat(n);
      if (!Str(n, "cancel").empty()) return Moved();
      if (!upload_copy) {
        const Json copy = hub->Call("hostingUploadCopy", Json());
        if (!Ok(copy)) return Wait(Str(copy, "error") == "BAD_HOSTING_TRANSFER" ? "files" : "store");
        upload_copy = copy;
      }
      const Json& offer = At(*upload_copy, "offer");
      if (Str(At(offer, "payload"), "moveId") != move_id) return Wait("store");
      if (step == "prepare") {
        const Json body = Object({{"offer", offer}, {"membership", At(*upload_copy, "membership")}, {"checkpoint", At(*upload_copy, "checkpoint")}});
        const Reply reply = Call(vault, pin, "POST", "/v2/hosting/prepare", CanonicalJson(body), source.key, source.device);
        if (reply.ok() && reply.body.Has("receipt") && IsReceipt(n, At(reply.body, "receipt"))) return Proven(n, "complete", At(reply.body, "receipt"));
        if (!reply.ok() || !True(reply.body, "staged")) return Resolve(n, "prepare", reply.error.empty() ? "unconfirmed" : reply.error);
        n.Set("cursor", "");
        Counters(n, 0, Int(n, "filesTotal"), 0, Int(n, "bytesTotal"));
        Go(n, "files");
        return Moved();
      }
      const HostingHubStores stores = config.host->HubStores();
      int sent = 0;
      int64_t sent_bytes = 0;
      for (const Json& file : At(*upload_copy, "files").items()) {  // sorted by hash
        const std::string hash = Str(file, "hash");
        if (hash <= Str(n, "cursor")) continue;
        if (sent >= kFilesPerStep || sent_bytes >= kBytesPerStep) return Moved();
        const std::optional<Bytes> kept = stores.blobs ? stores.blobs->Get(hash) : std::nullopt;
        if (!kept || Hex(crypto->Sha256(*kept)) != hash) return Wait("files");
        const Reply reply = Call(vault, pin, "PUT", "/v2/hosting/" + move_id + "/blob/" + hash, ToString(*kept), source.key, source.device);
        if (!reply.ok() || !reply.body.Has("stored")) return Resolve(n, "files", reply.error.empty() ? "unconfirmed" : reply.error);
        ++sent;
        sent_bytes += static_cast<int64_t>(kept->size());
        n.Set("cursor", hash);
        Counters(n, Int(n, "filesDone") + 1, Int(n, "filesTotal"), Int(n, "bytesDone") + static_cast<int64_t>(kept->size()), Int(n, "bytesTotal"));
        Write(n);
      }
      Go(n, "activate");
      return Moved();
    }

    if (step == "activate") {
      if (!True(n, "sent")) {  // kept before it leaves: from here on only the service's proof ends the move
        n.Set("sent", true);
        Write(n);
      }
      const Reply reply = Call(vault, pin, "POST", "/v2/hosting/activate", CanonicalJson(Object({{"moveId", Json(move_id)}})), source.key, source.device);
      if (reply.ok() && IsReceipt(n, At(reply.body, "receipt"))) return Proven(n, "complete", At(reply.body, "receipt"));
      return Resolve(n, "activate", reply.error.empty() ? "unconfirmed" : reply.error);
    }

    if (step == "resolve") return ResolveUpload(n, source);

    if (step == "complete") {
      Json args = destination;
      args.Set("receipt", At(n, "proof"));
      const Json done = hub->Call("hostingComplete", args);
      if (!Ok(done)) return Wait(Str(done, "error") == "MOVE_IN_PROGRESS" ? "otherMove" : "store");
      Go(n, "stage");
      return Moved();
    }

    if (step == "abort") {
      Json args = destination;
      args.Set("refusal", At(n, "proof"));
      const Json done = hub->Call("hostingAbort", args);
      // A Hub frozen for another move is not cleaned up by this one: nothing was recorded, and nothing is acknowledged.
      if (!Ok(done)) return Wait(Str(done, "error") == "MOVE_IN_PROGRESS" ? "otherMove" : "store");
      upload_copy.reset();
      n.Set("end", "refused");
      Go(n, "ack");
      return Moved();
    }

    if (step == "stage") {
      const crescent_store* replica = config.host->EmptyReplicaStore(move_id);
      if (!replica) return Wait("store");
      const HostingHubStores stores = config.host->HubStores();
      Bytes scalar = config.host->HubKeyScalar();
      const Json done = DesktopReplica::StageFromUpload(config.crypto, stores.device_store, stores.hub_store, replica, scalar, config.realm, config.host->Links());
      if (!Ok(done)) return Wait(Str(done, "error") == "PENDING_MEMBERSHIP" ? "membership" : "store");
      n.Set("end", "committed");
      Go(n, "ack");
      return Moved();
    }

    if (step == "ack" || step == "tell") return Tell(n, source.key, source.device);
    Wait("store");
  }

  // A vault the accounts service never hosted has to show that this account founded it: the founding record, and a claim signed with the key this Hub serves under. A Hub that
  // took over from another computer also shows how the founder's key led to its own, by the chain and the moves between computers. The service checks whichever applies.
  void BookUpload(Json& n, const Source& source) {
    if (!Placed(n)) return;
    Json request = Object({{"action", Json("prepare")}, {"moveId", At(n, "moveId")}, {"direction", Json("to-cloud")}, {"vault", At(n, "vault")}, {"device", At(n, "device")},
                           {"sourcePublicKey", At(n, "source")}, {"relationship", At(n, "relationship")}, {"sequence", At(n, "sequence")}});
    const Hub& held = source.hub->hub()->hub();
    if (held.records().empty()) return Wait("store");
    request.Set("record", held.records().front());
    request.Set("proof", Base64(crypto->Sign(source.key.handle, HostedClaimBytes(config.account, config.installation, Str(n, "vault")))));
    if (!held.moves().empty()) {
      // A history too long to be sent can never be shown: the booking goes without it, and a service that needs it says so.
      Json handed = request;
      handed.Set("membership", ArrayOf(held.records()));
      handed.Set("moves", ArrayOf(held.moves()));
      if (CanonicalJson(handed).size() <= config.booking_limit) request = handed;
    }
    if (!Booked(n, config.host->Accounts(request), "destination")) return;
    Go(n, "intent");
    Moved();
  }

  // The answer to a prepare. True when the move is booked with the service's key in `pin` ("destination" of an upload, "source" of a move home).
  bool Booked(Json& n, const Json& answer, const char* pin) {
    const int64_t status = Status(answer);
    const std::string code = Code(answer);
    const Json& body = At(answer, "body");
    if (status == 200) {
      const std::string phase = Str(body, "phase");
      if (True(body, "conflict")) { Wait("conflict"); return false; }
      if (True(body, "stopping") && Str(n, "cancel").empty()) {
        n.Set("cancel", "accounts");
        Write(n);
        Moved();
        return false;
      }
      if (phase == "cancelled") { Finish(n, "cancelled", "refused"); return false; }
      const std::string key = Str(body, "hubPublicKey");
      if (phase != "prepared" && phase != "committed") { Wait(""); return false; }  // reserved: the sync service has not taken it yet
      if (key.empty() || !crypto->ValidPublicKey(DecodeBase64(key, 65, 65))) { Wait("unconfirmed"); return false; }
      if (!Str(n, pin).empty() && Str(n, pin) != key) { Wait("pinMismatch"); return false; }
      n.Set(pin, key);
      n.Set("booked", true);  // both services know it from here on
      return true;
    }
    if (code == "move_cancelled") Finish(n, "cancelled", "refused");
    else if (code == "move_unavailable") Finish(n, "failed", "unavailable");
    else if (code == "not_target" || code == "plan_end_changed") Finish(n, "failed", "notTarget");
    else if (code == "member_proof_required" || code == "not_owner") Finish(n, "failed", "notMember");
    else if (code == "founder_proof_required") Finish(n, "failed", "notFounder");
    else if (code == "subscription_required") Finish(n, "failed", "planEnded");
    else if (code == "move_conflict") Finish(n, "failed", "otherMove");
    else if (code == "retirement_conflict") Wait("conflict");
    else if (code == "retirement_pending") Wait("removing");  // the same move ID again, as below
    else Wait(status == 0 ? "offline" : "unavailable");  // hosted_unavailable, move_retry, billing_busy and anything else: the same move ID again
    return false;
  }

  void ResolveUpload(Json& n, const Source& source) {
    const std::string vault = Str(n, "vault"), from = Str(n, "from"), why = Str(n, "why");
    const Reply reply = MoveCall(vault, "outcome", Question(n), source.key, source.device);
    if (Proof(n, reply)) return;
    const std::string result = reply.ok() ? Str(At(reply.body, "outcome"), "result") : std::string();
    if (reply.status == 404 && !True(n, "sent") && !FrozenFor(n, source.hub)) {
      // The sync service knows of no such move and nothing here holds on to one: a stopped move is over, another is booked again.
      if (!Str(n, "cancel").empty()) return Finish(n, "cancelled", Str(n, "cancel") == "limit" ? Str(n, "problem") : std::string());
      Go(n, "book");
      return Wait("unconfirmed");
    }
    if (result != "open") return Wait(reply.status == 0 ? reply.error : "unconfirmed");

    // The move is still open. What to do depends on the answer that led here.
    if (!Str(n, "cancel").empty()) {
      // The accounts service wants it stopped: ask again, and go on only with what the sync service proves.
      if (Str(n, "stopAnswered").empty() || why != "cancel") {
        n.Set("stopAnswered", "");
        n.Set("why", "cancel");
        Write(n);
        if (!Stop(n)) return;
      }
      return Wait("unconfirmed");
    }
    if (why == "DEVICE_LIMIT" || why == "STORAGE_FULL" || why == "UNAUTHORIZED") {
      // No retry can change these: the accounts service is asked to stop the move, and the refusal that follows ends it.
      const std::string code = why == "DEVICE_LIMIT" ? "deviceLimit" : why == "STORAGE_FULL" ? "storageFull" : "unconfirmed";
      n.Set("cancel", "limit");
      n.Set("problem", code);
      Write(n);
      return Wait(code);
    }
    if (why == "ENTITLEMENT_INACTIVE") {
      Go(n, from.c_str());
      next_delay = wait_ms = kLongestWaitMs;
      problem = "planEnded";
      return;
    }
    if ((why == "NOT_READY" || why == "BAD_HOSTING_TRANSFER" || why == "BLOB_MISMATCH") && (from == "prepare" || from == "files" || from == "activate")) {
      // The staged copy is not whole: the same offer is sent again and every file with it (one the service has answers "not stored").
      upload_copy.reset();
      Go(n, "prepare");
      return Wait("unconfirmed");
    }
    Go(n, from.c_str());
    Wait(Shown(why));
  }

  // The result is applied: the sync service may let go of its evidence, and then the accounts service is told. Both until they answer.
  void Tell(Json& n, const KeyPair& key, const std::string& device) {
    const bool committed = Str(n, "end") == "committed";
    if (Str(n, "step") == "ack") {
      const Reply reply = MoveCall(Str(n, "vault"), "acknowledge", Object({{"moveId", At(n, "moveId")}}), key, device);
      // 404: it keeps nothing of this move any more.
      if (!reply.ok() && reply.status != 404) return Wait(reply.status == 0 ? reply.error : "unconfirmed");
      Go(n, "tell");
      return Moved();
    }
    // (A signed receipt or refusal is what happened, whatever the accounts service's notes still say.)
    if (committed) {
      const Json answer = Ask(n, "commit", {{"vault", At(n, "vault")}});
      const int64_t status = Status(answer);
      if (status != 200 && Code(answer) != "move_cancelled") return Wait(status == 0 ? "offline" : "unconfirmed");
    } else if (!SendCancel(n)) {
      return;
    }
    const std::string why = committed ? std::string() : !Str(n, "problem").empty() ? Str(n, "problem") : Str(n, "cancel") == "disk" ? "disk" : Str(n, "cancel") == "mover" ? "" : "refused";
    Finish(n, committed ? "done" : "cancelled", why);
    if (Over(Str(n, "step"))) Moved();
  }

  // ======================================================================== a move home: this computer the destination
  // The replica's state after a move home leaves the Hub store; `home` is opened on the store this move uses.
  PersistentHub* HomeHub(const Json& n, HostingHubStores* stores) {
    const HostingHubStores chosen = config.host->HomeStores(Str(n, "moveId"), True(n, "fresh"));
    if (!chosen.hub_store || !chosen.blobs) return nullptr;
    if (!home || home_store != chosen.hub_store) {
      home = std::make_unique<PersistentHub>(crypto.get(), chosen.hub_store, chosen.blobs);
      home_store = chosen.hub_store;
      staged.clear();
    }
    if (stores) *stores = chosen;
    return home.get();
  }
  static std::string HubPhase(PersistentHub* hub) { return Str(At(hub->hub().HostingStatus(), "state"), "phase"); }
  // A copy that was only being fetched goes with its move: until it is installed, that takes no proof. An installed one is never touched here.
  bool DropFetched(const Json& n) {
    if (Str(n, "direction") != "to-personal" || !n.Has("fresh")) return true;  // nothing was ever received
    PersistentHub* hub = HomeHub(n, nullptr);
    if (!hub) return false;
    const Json state = At(hub->hub().HostingStatus(), "state");
    if (Str(state, "phase") != "receiving" || Str(state, "moveId") != Str(n, "moveId")) return true;
    const Json dropped = hub->Hosting([&](Hub& h) {
      return h.HostingDiscard(Str(n, "moveId"), Json(), Str(n, "device"), Str(n, "vault"), Json(), Json::MakeArray(), KeyPair());
    });
    if (!Ok(dropped)) return false;
    staged.clear();
    files.reset();
    return true;
  }

  // A store can receive the vault when it is empty, or is the Hub store this computer's own moves to the service left. A Hub that was given away to another computer (SPEC 8.9)
  // keeps its old store for good: that one is never touched, and the host gives a new one.
  bool CannotReceive(const Json& n, const crescent_store* hub_store) const {
    const Store rows(hub_store);
    const Hub hub = Hub::FromStore(crypto.get(), rows);
    if (!hub.records().empty() && Str(hub.records().front(), "vault") != Str(n, "vault")) return true;
    if (!hub.hosting()) return hub.head() != 0 || hub.move().has_value();
    const std::string phase = Str(*hub.hosting(), "phase");
    if (phase == "receiving" || phase == "ready") {
      const Json& current = phase == "ready" ? At(At(*hub.hosting(), "intent"), "payload") : *hub.hosting();
      return Str(current, "moveId") != Str(n, "moveId");
    }
    return phase != "moved";
  }

  Reply HomeCall(const Json& n, const std::string& method, const std::string& target, const std::string& body) {
    Reply reply;
    bool made = false;
    const Json used = config.host->Replica()->WithDeviceKey([&](const KeyPair& key, const std::string& device) {
      reply = Call(Str(n, "vault"), DecodeBase64(Str(n, "source"), 65, 65), method, target, body, key, device);
      made = true;
      return Json();
    });
    if (!made) reply.error = Str(used, "error");  // no request left: a removed device, say
    return reply;
  }
  // The calls about the move itself. A computer removed from the vault meanwhile still makes them: the service answers the move's own key, and checks the rest.
  Reply HomeMoveCall(const Json& n, const char* operation, const Json& body) {
    Reply reply;
    reply.error = "replica";
    config.host->Replica()->WithMoveKey([&](const KeyPair& key, const std::string& device) {
      reply = MoveCall(Str(n, "vault"), operation, body, key, device);
      return Json();
    });
    return reply;
  }
  // The chain and journal position the replica holds.
  bool Held(Json* membership, int64_t* head) {
    const Json held = config.host->Replica()->Hosted("held", Json::MakeObject());
    if (!Ok(held)) return false;
    *membership = At(held, "membership");
    *head = Int(held, "head");
    return true;
  }
  // The vault's size at the service, or -1 when it cannot be read.
  int64_t VaultBytes(const Json& n) {
    const Reply reply = HomeCall(n, "GET", "/v2/status", std::string());
    return reply.ok() && At(reply.body, "bytes").is_int() ? Int(reply.body, "bytes") : -1;
  }
  // Room for `remaining` bytes still to come, the tenth the store and its journal take on top of the whole vault, and a margin that keeps the disk usable.
  bool Room(int64_t whole, int64_t remaining) {
    free_disk = config.free_bytes ? config.free_bytes() : -1;
    need_bytes = remaining + whole / 10 + kDiskMargin;
    return free_disk < 0 || free_disk >= need_bytes;
  }

  void Home(Json& n) {
    const std::string step = Str(n, "step");
    const std::string vault = Str(n, "vault"), move_id = Str(n, "moveId"), device = Str(n, "device");
    DesktopReplica* replica = config.host->Replica();
    if (!replica && !(step == "tell")) return Wait("replica");

    if (!Str(n, "cancel").empty() && !Settled(step) && step != "resolve") {
      if (!True(n, "asked")) return Finish(n, "cancelled", Str(n, "cancel") == "disk" ? "disk" : "");
      if (Str(n, "stopAnswered").empty() && !Stop(n)) return;
      n.Set("from", step); n.Set("why", "cancel");
      Go(n, "resolve");
      return Moved();
    }

    if (step == "book") return BookHome(n);
    if (step == "resolve") return ResolveHome(n);
    if (step == "tell") return Tell(n, KeyPair(), std::string());

    if (step == "receive") return Receive(n);

    if (step == "fetch") {
      Heartbeat(n);
      if (!Str(n, "cancel").empty()) return Moved();
      HostingHubStores stores;
      PersistentHub* hub = HomeHub(n, &stores);
      if (!hub) return Wait("store");
      if (!files) {
        const Json listed = replica->HostedFiles();
        if (!Ok(listed)) return Resolve(n, "fetch", Str(listed, "error"));
        files = At(listed, "blobs");
      }
      if (!StageFiles(n, hub, stores.blobs, "fetch")) return;
      // Checked again before the pause: what is here is here, and the journal and the margin still need their room.
      if (!Room(Int(n, "vaultBytes"), 0)) return Wait("disk");
      Go(n, "intent");
      return Moved();
    }

    if (step == "intent") {
      if (Answer()) { Go(n, "pause"); return Moved(); }
      Heartbeat(n);
      if (!Str(n, "cancel").empty()) return Moved();
      const Json repaired = replica->Hosted("repairKit", Json::MakeObject());
      if (!Ok(repaired)) return Resolve(n, "intent", Str(repaired, "error"));
      if (True(repaired, "needed")) {
        kit = At(repaired, "kit");
        Go(n, "kit");
        next_delay = kLongestWaitMs;
        return;
      }
      if (!Room(Int(n, "vaultBytes"), 0)) return Wait("disk");
      const Json listed = replica->HostedFiles();
      if (!Ok(listed)) return Resolve(n, "intent", Str(listed, "error"));
      files = At(listed, "blobs");
      for (const Json& file : files->items()) {
        if (staged.count(Str(file, "hash"))) continue;
        Go(n, "fetch");  // there is more than was staged
        return Moved();
      }
      const Json made = replica->Hosted("homeIntent", Object({{"moveId", Json(move_id)}, {"previous", At(n, "previous")}, {"files", *files}}));
      if (!Ok(made)) {
        if (Str(made, "error") == "NOT_READY") return Wait("replica");
        return Resolve(n, "intent", Str(made, "error"));
      }
      const Json answer = Object({{"intent", At(made, "intent")}, {"membership", At(made, "membership")}, {"checkpoint", At(made, "checkpoint")}});
      n.Set("destination", Str(At(At(made, "intent"), "payload"), "destination"));
      Go(n, "pause", &answer);  // the whole answer is kept before the service is asked to stop its writes
      return Moved();
    }

    if (step == "kit") {
      const Json repaired = replica->Hosted("repairKit", Json::MakeObject());
      if (!Ok(repaired)) return Resolve(n, "intent", Str(repaired, "error"));
      if (!True(repaired, "needed")) { Go(n, "intent"); return Moved(); }
      kit = At(repaired, "kit");
      next_delay = kLongestWaitMs;
      return;
    }

    const std::optional<Json> answer = Answer();
    if (!answer && (step == "pause" || step == "install" || step == "switch")) return Wait("store");

    if (step == "pause") {
      const Reply reply = HomeCall(n, "POST", "/v2/hosting/pause", CanonicalJson(Object({{"intent", At(*answer, "intent")}})));
      if (reply.ok() && True(reply.body, "paused") && At(reply.body, "deadline").is_int()) {
        n.Set("deadline", Int(reply.body, "deadline"));
        files.reset();
        Go(n, "install");
        return Moved();
      }
      // The service did not take this intent (the vault went on since it was made), so nothing is paused: it is made again.
      if (reply.error == "NOT_READY" || reply.error == "BAD_HOSTING_TRANSFER") {
        files.reset();
        const Json none;
        Go(n, "fetch", &none);
        return Wait("unconfirmed");
      }
      return Resolve(n, "pause", reply.error.empty() ? "unconfirmed" : reply.error);
    }

    if (step == "install" || step == "switch" || step == "open" || step == "discard" || step == "stage") {
      HostingHubStores stores;
      PersistentHub* hub = HomeHub(n, &stores);
      if (!hub) return Wait("store");
      if (step == "install") return Install(n, hub, stores.blobs, *answer);
      if (step == "switch") return Switch(n, hub, *answer);
      if (step == "open") {
        const Json opened = replica->WithMoveKey([&](const KeyPair& key, const std::string& me) {
          return hub->Hosting([&](Hub& h) { return h.HostingOpen(At(n, "proof"), me, key); });
        });
        if (!Ok(opened)) return Wait("store");
        Go(n, "stage");
        return Moved();
      }
      if (step == "discard") return Discard(n, hub);
      return Stage(n, stores);
    }

    if (step == "ack") {
      const Reply reply = HomeMoveCall(n, "acknowledge", Object({{"moveId", Json(move_id)}}));
      if (!reply.ok() && reply.status != 404) return Wait(reply.status == 0 ? reply.error : "unconfirmed");
      Go(n, "tell");
      return Moved();
    }
    Wait("store");
  }

  void BookHome(Json& n) {
    const bool asked_before = True(n, "asked");
    if (!asked_before) {
      // Disk space before anything is booked. When the size cannot be read, running out stops the move safely anyway.
      const int64_t bytes = VaultBytes(n);
      if (bytes >= 0) {
        n.Set("vaultBytes", bytes);
        if (!Room(bytes, bytes)) return Wait("disk");
      }
    }
    const Json proved = MemberProof(n);
    // A computer removed from the vault signs no booking: there is no move for it. One it may have asked for before is stopped, or it would keep the other computers waiting.
    if (Str(proved, "error") == "DEVICE_REVOKED") {
      if (!asked_before) return Finish(n, "failed", "notMember");
      n.Set("cancel", "limit");
      n.Set("problem", "notMember");
      Write(n);
      return Moved();
    }
    if (!Ok(proved)) return Wait("replica");
    if (!Placed(n)) return;
    Json request = Object({{"action", Json("prepare")}, {"moveId", At(n, "moveId")}, {"direction", Json("to-personal")}, {"vault", At(n, "vault")}, {"device", At(n, "device")},
                           {"sourcePublicKey", At(n, "source")}, {"destinationPublicKey", At(n, "destination")}, {"memberProof", At(proved, "proof")},
                           {"relationship", At(n, "relationship")}, {"sequence", At(n, "sequence")}});
    if (Int(n, "choiceVersion") > 0) request.Set("choiceVersion", Int(n, "choiceVersion"));
    if (!Booked(n, config.host->Accounts(request), "source")) return;
    Go(n, "receive");
    Moved();
  }

  void Receive(Json& n) {
    DesktopReplica* replica = config.host->Replica();
    // Where the receipt chain stands: the last receipt the service holds, or none for a vault made there that never moved.
    const Reply status = HomeCall(n, "GET", "/v2/hosting/status", std::string());
    if (!status.ok()) return Resolve(n, "receive", status.error);
    const Json latest = At(At(status.body, "state"), "receipt");
    HostingPosition position;
    if (latest.is_object()) {
      position.index = Int(At(latest, "payload"), "index");
      position.hash = HostingTransferHash(*crypto, latest);
    }
    const Json pulled = replica->SyncPull();
    if (Str(pulled, "error") == "DEVICE_REVOKED") return Resolve(n, "receive", "DEVICE_REVOKED");
    if (!Ok(pulled) || !True(pulled, "complete")) return Wait("offline");
    Json membership;
    int64_t head = 0;
    if (!Held(&membership, &head)) return Wait("replica");
    if (!n.Has("fresh")) {
      const HostingHubStores had = config.host->HomeStores(Str(n, "moveId"), false);
      if (!had.hub_store) return Wait("store");
      n.Set("fresh", CannotReceive(n, had.hub_store));
      Write(n);
    }
    HostingHubStores stores;
    PersistentHub* hub = HomeHub(n, &stores);
    if (!hub) return Wait("store");
    const Json held = At(At(hub->hub().HostingStatus(), "state"), "receipt");
    if (held.is_object() && HostingTransferHash(*crypto, held) != position.hash && HubPhase(hub) == "moved") {
      // This computer held the vault before and others moved it since: it follows the published receipts, 64 at a time, from the one it has.
      const Json published = config.host->Receipts();
      Json next = Json::MakeArray();
      for (const Json& receipt : published.items())
        if (Int(At(receipt, "payload"), "index") > Int(At(held, "payload"), "index") && next.items().size() < kMaxFollowedReceipts) next.Push(receipt);
      if (next.items().empty()) return Wait("unconfirmed");
      // (Held to what this Hub itself knew: what the vault took after the last of those moves is not theirs to cover.)
      const Json followed = hub->Hosting([&](Hub& h) { return h.HostingFollow(next, membership, Json::MakeArray(), 0, config.now()); });
      if (!Ok(followed)) return Wait(Str(followed, "error") == "MOVE_IN_PROGRESS" ? "otherMove" : "unconfirmed");
      return Moved();
    }
    HostingReceiveArgs args;
    args.move_id = Str(n, "moveId");
    args.device = Str(n, "device");
    args.authority = DecodeBase64(Str(n, "destination"), 65, 65);
    args.source = DecodeBase64(Str(n, "source"), 65, 65);
    args.previous = position;
    args.known_membership = membership;
    args.head = head;
    args.hub_move_attempt = config.host->HubMoveAttempt();
    const Json received = hub->Hosting([&](Hub& h) { return h.HostingReceive(args, config.now()); });
    if (!Ok(received)) {
      const std::string error = Str(received, "error");
      if (error == "MOVE_CANCELLED") return Resolve(n, "receive", error);
      return Wait(error == "MOVE_IN_PROGRESS" ? "otherMove" : error == "UNAVAILABLE" ? "store" : "unconfirmed");
    }
    Json previous = Object({{"index", Json(position.index)}, {"hash", Json(position.hash)}});
    n.Set("previous", std::move(previous));
    files.reset();
    Go(n, "fetch");
    Moved();
  }

  // Stages the listed files this process has not staged, a bounded number at a time. False while there is more, or when it could not: the state says which.
  bool StageFiles(Json& n, PersistentHub* hub, BlobStore* blobs, const char* step) {
    const std::string move_id = Str(n, "moveId"), device = Str(n, "device");
    int64_t total_bytes = 0, done = 0, done_bytes = 0;
    for (const Json& file : files->items()) {
      total_bytes += Int(file, "bytes");
      if (staged.count(Str(file, "hash"))) { ++done; done_bytes += Int(file, "bytes"); }
    }
    const int64_t total = static_cast<int64_t>(files->items().size());
    int fetched = 0;
    int64_t fetched_bytes = 0;
    bool more = false;
    for (const Json& file : files->items()) {
      const std::string hash = Str(file, "hash");
      if (staged.count(hash)) continue;
      if (fetched >= kFilesPerStep || fetched_bytes >= kBytesPerStep) { more = true; break; }
      // A file this computer has already (staged before a restart, or kept from when it was the Hub) is not fetched again.
      std::optional<Bytes> sealed = blobs->Get(hash);
      if (!sealed || Hex(crypto->Sha256(*sealed)) != hash) {
        Bytes got;
        const Json answer = config.host->Replica()->HostedFile(hash, &got);
        if (!Ok(answer)) {
          const std::string error = Str(answer, "error");
          files.reset();  // the service may have dropped the file since it listed it: the list is asked for again
          Resolve(n, step, error);
          return false;
        }
        sealed = std::move(got);
        ++fetched;
        fetched_bytes += static_cast<int64_t>(sealed->size());
      }
      const Json kept = hub->Hosting([&](Hub& h) { return h.HostingStage(move_id, device, hash, *sealed); });
      if (!Ok(kept)) {
        const std::string error = Str(kept, "error");
        if (error == "STORAGE_FULL") {  // out of space: the move is stopped, and what was fetched goes once the service says so
          n.Set("cancel", "disk");
          Write(n);
          need_bytes = total_bytes + total_bytes / 10 + kDiskMargin;
          free_disk = config.free_bytes ? config.free_bytes() : -1;
          Wait("disk");
          return false;
        }
        if (error == "NOT_FOUND") { Resolve(n, step, error); return false; }
        Wait("store");
        return false;
      }
      staged.insert(hash);
      ++done;
      done_bytes += static_cast<int64_t>(sealed->size());
    }
    Counters(n, done, total, done_bytes, total_bytes);
    Write(n);
    if (more) { Moved(); return false; }
    return true;
  }

  void Install(Json& n, PersistentHub* hub, BlobStore* blobs, const Json& answer) {
    const Json& intent = At(answer, "intent");
    const std::string move_id = Str(n, "moveId"), device = Str(n, "device");
    if (HubPhase(hub) != "ready") {
      // Too little time left to install and sign: nothing is installed, and the service says what became of the pause.
      if (Int(n, "deadline") - config.now() - kClockSkewMs < kInstallMs) return Resolve(n, "install", "timedOut");
      if (!files) {
        const Json listed = config.host->Replica()->HostedFiles();
        if (!Ok(listed)) return Resolve(n, "install", Str(listed, "error"));
        // Kept only once it is what the intent commits to: a listing that is not is asked for again.
        if (DescribeHostingInventory(*crypto, At(listed, "blobs")) != At(At(intent, "payload"), "inventory")) return Resolve(n, "install", "BAD_HOSTING_TRANSFER");
        files = At(listed, "blobs");
      }
      if (!StageFiles(n, hub, blobs, "install")) return;
      std::set<std::string> wanted;
      for (const Json& file : files->items()) wanted.insert(Str(file, "hash"));
      for (const auto& [hash, bytes] : blobs->List()) {  // one staged earlier that the vault has dropped since is taken out
        if (wanted.count(hash)) continue;
        const Json removed = hub->Hosting([&](Hub& h) { return h.HostingUnstage(move_id, device, hash); });
        if (!Ok(removed)) return Wait("store");
      }
    }
    Json membership;
    int64_t head = 0;
    if (!Held(&membership, &head)) return Wait("replica");
    const Json ready = config.host->Replica()->WithDeviceKey([&](const KeyPair& key, const std::string& me) {
      return hub->Hosting([&](Hub& h) { return h.HostingReady(intent, me, key, At(answer, "membership"), At(answer, "checkpoint"), membership, head, config.now()); });
    });
    if (!Ok(ready)) return Resolve(n, "install", Str(ready, "error"));
    Go(n, "switch");
    Moved();
  }

  void Switch(Json& n, PersistentHub* hub, const Json& answer) {
    Json membership;
    int64_t head = 0;
    if (!Held(&membership, &head)) return Wait("replica");
    // The installed copy's ready (the one stored when it was installed).
    const Json ready = config.host->Replica()->WithDeviceKey([&](const KeyPair& key, const std::string& me) {
      return hub->Hosting([&](Hub& h) {
        return h.HostingReady(At(answer, "intent"), me, key, At(answer, "membership"), At(answer, "checkpoint"), membership, head, config.now());
      });
    });
    if (!Ok(ready)) return Resolve(n, "switch", Str(ready, "error"));
    if (!True(n, "sent")) {  // kept before it leaves: from here on only the service's proof ends the move
      n.Set("sent", true);
      Write(n);
    }
    const Reply reply = HomeMoveCall(n, "switch", Object({{"ready", At(ready, "ready")}}));
    if (reply.ok() && IsReceipt(n, At(reply.body, "receipt"))) return Proven(n, "open", At(reply.body, "receipt"));
    if (reply.error == "MOVE_CANCELLED" && IsRefusal(n, At(reply.body, "refusal"))) return Proven(n, "discard", At(reply.body, "refusal"));
    Resolve(n, "switch", reply.error.empty() ? "unconfirmed" : reply.error);
  }

  void ResolveHome(Json& n) {
    const std::string from = Str(n, "from"), why = Str(n, "why"), move_id = Str(n, "moveId");
    if (Str(n, "source").empty()) return Finish(n, "cancelled", std::string());
    const Reply reply = HomeMoveCall(n, "outcome", Question(n));
    if (Proof(n, reply)) return;
    const std::string result = reply.ok() ? Str(At(reply.body, "outcome"), "result") : std::string();
    HostingHubStores stores;
    PersistentHub* hub = n.Has("fresh") ? HomeHub(n, &stores) : nullptr;
    const bool installed = hub && HubPhase(hub) == "ready";
    if (reply.status == 404) {
      // Nothing of the move is at the service. A copy that was only being fetched goes with a stopped move; an installed one goes only on proof.
      if (!installed && !True(n, "sent")) {
        if (!Str(n, "cancel").empty()) return Proven(n, "discard", Json());
        Go(n, "book");
        return Wait("unconfirmed");
      }
      // Later moves of the vault are proof too: this very move's receipt opens the copy, a receipt that goes on from where this move started to another computer deletes it.
      const Json published = config.host->Receipts();
      Json later = Json::MakeArray();
      for (const Json& receipt : published.items()) {
        if (IsReceipt(n, receipt)) return Proven(n, "open", receipt);
        if (Int(At(receipt, "payload"), "index") > Int(At(n, "previous"), "index") && later.items().size() < kMaxFollowedReceipts) later.Push(receipt);
      }
      if (!later.items().empty()) {
        n.Set("later", later);
        return Proven(n, "discard", Json());
      }
      return Wait("unconfirmed");
    }
    if (result != "open") return Wait(reply.status == 0 ? reply.error : "unconfirmed");

    if (!Str(n, "cancel").empty()) {
      if (Str(n, "stopAnswered").empty() || why != "cancel") {
        n.Set("stopAnswered", "");
        n.Set("why", "cancel");
        Write(n);
        if (!Stop(n)) return;
      }
      return Wait("unconfirmed");
    }
    if (why == "DEVICE_REVOKED") {  // a removed computer can never take the vault: the move is stopped, and the refusal that follows ends it
      n.Set("cancel", "limit");
      n.Set("problem", "notMember");
      Write(n);
      return Wait("notMember");
    }
    if (why == "timedOut") {  // the service closes the pause at its deadline: ask again then
      next_delay = std::max<int64_t>(kFirstWaitMs, std::min(kLongestWaitMs, Int(n, "deadline") - config.now() + kFirstWaitMs));
      problem = "timedOut";
      return;
    }
    std::string back = from;
    if (from == "switch" && why == "NOT_READY") back = "pause";  // the service was never paused: ask again for the same intent
    Go(n, back.c_str());
    Wait(Shown(why));
  }

  void Discard(Json& n, PersistentHub* hub) {
    const Json proof = At(n, "proof");  // a copy: the record is written to below
    Json membership;
    int64_t head = 0;
    if (!Held(&membership, &head)) return Wait("replica");
    const std::string phase = HubPhase(hub);
    if (phase == "receiving" || phase == "ready") {
      const Json later = At(n, "later");
      const Json dropped = config.host->Replica()->WithMoveKey([&](const KeyPair& key, const std::string& me) {
        return hub->Hosting([&](Hub& h) { return h.HostingDiscard(Str(n, "moveId"), proof, me, Str(n, "vault"), later.is_null() ? Json() : later, membership, key); });
      });
      if (!Ok(dropped)) return Wait("unconfirmed");
    }
    staged.clear();
    files.reset();
    n.Set("end", "refused");
    if (Str(n, "cancel").empty() && Str(n, "why") == "timedOut") n.Set("problem", "timedOut");
    const Json none;
    // Without a refusal or a later receipt there is nothing at the sync service to acknowledge.
    Go(n, proof.is_null() && !n.Has("later") ? "tell" : "ack", &none);
    Moved();
  }

  void Stage(Json& n, const HostingHubStores& stores) {
    const std::string move_id = Str(n, "moveId");
    const crescent_store* device = config.host->EmptyDeviceStore(move_id);
    if (!device) return Wait("store");
    const Json done = DesktopHub::StageFromHosted(config.crypto, config.host->ReplicaStore(), device, stores.hub_store);
    if (!Ok(done)) return Wait(Str(done, "error") == "NOT_LEVEL" ? "replica" : "store");
    if (!config.host->KeepHubKey(move_id, DecodeBase64(Str(done, "scalar"), 32, 32))) return Wait("store");
    n.Set("end", "committed");
    Go(n, "ack");
    Moved();
  }
};

HostingMove::HostingMove(Config config) : impl_(std::make_unique<Impl>(std::move(config))) {}
HostingMove::~HostingMove() = default;

namespace {
bool Usable(const HostingMove::Config& c) { return c.crypto && c.store && c.host && c.service && c.now && !c.realm.empty(); }
}  // namespace

#define HOSTING_MOVE_OPEN()                                                         \
  Impl& m = *impl_;                                                                 \
  if (!Usable(m.config)) return Refused("BAD_CONFIG");                              \
  if (!m.crypto) m.crypto = std::make_unique<Crypto>(m.config.crypto);              \
  if (!m.store) m.store = std::make_unique<Store>(m.config.store)

Json HostingMove::Status() {
  try {
    HOSTING_MOVE_OPEN();
    return m.StateOf(m.Load());
  } catch (const ProtocolError&) {
    return Refused("STORAGE");
  } catch (const std::exception&) {
    return Refused("INTERNAL");
  }
}

Json HostingMove::Start(const std::string& direction, int64_t choice_version) {
  try {
    HOSTING_MOVE_OPEN();
    if (m.config.account.empty() || m.config.installation.empty()) return Refused("BAD_CONFIG");  // a new move is an account's
    const std::optional<Json> kept = m.Load();
    if (kept && (Int(*kept, "v") != kRecordVersion || !Over(Str(*kept, "step")))) return Refused("MOVE_IN_PROGRESS");
    Json n = Object({{"v", Json(kRecordVersion)}, {"step", Json("book")}, {"moveId", Json(NewMoveId(*m.crypto))}, {"account", Json(m.config.account)},
                     {"realm", Json(m.config.realm)}});
    if (direction == "upload") {
      const Impl::Source source = m.SourceHub();
      if (!source.hub) return Refused("NOT_READY");
      n.Set("direction", "to-cloud");
      n.Set("vault", source.hub->core()->vault());
      n.Set("device", source.device);
      n.Set("source", Base64(source.key.public_key));
    } else if (direction == "home") {
      DesktopReplica* replica = m.config.host->Replica();
      if (!replica) return Refused("NOT_READY");
      const Json status = replica->Status();
      if (!Ok(status) || !True(status, "hosted") || Str(status, "vault").empty() || Str(status, "hubPublicKey").empty()) return Refused("NOT_READY");
      n.Set("direction", "to-personal");
      n.Set("vault", Str(status, "vault"));
      n.Set("source", Str(status, "hubPublicKey"));
      const Json keyed = replica->WithDeviceKey([&](const KeyPair& key, const std::string& device) {
        n.Set("device", device);
        n.Set("destination", Base64(key.public_key));
        return Object({{"ok", Json(true)}});
      });
      if (!Ok(keyed)) return Refused(Str(keyed, "error"));
      if (choice_version > 0) n.Set("choiceVersion", choice_version);
    } else {
      return Refused("BAD_REQUEST");
    }
    const Json none;
    m.Write(n, &none);
    m.Moved();
    m.problem.clear();
    m.upload_copy.reset();
    m.files.reset();
    m.staged.clear();
    m.home.reset();
    m.home_store = nullptr;
    return m.StateOf(n);
  } catch (const ProtocolError&) {
    return Refused("STORAGE");
  } catch (const std::exception&) {
    return Refused("INTERNAL");
  }
}

Json HostingMove::Step() {
  try {
    HOSTING_MOVE_OPEN();
    std::optional<Json> n = m.Load();
    m.next_delay = 0;
    m.problem.clear();
    if (!n || Int(*n, "v") != kRecordVersion) return m.StateOf(n);  // a record of a newer version is left exactly as it is
    if (Over(Str(*n, "step"))) return m.StateOf(n);
    // A move belongs to the service and the account it was started with. Nothing of it goes to another service; for another account, or none, only its outcome is asked.
    if (Str(*n, "realm") != m.config.realm) {
      m.problem = "realm";
      m.next_delay = kLongestWaitMs;
      return m.StateOf(n);
    }
    const bool signed_in = !m.config.installation.empty() && Str(*n, "account") == m.config.account;
    try {
      Json record = *n;
      if (!signed_in) m.WithoutAccount(record);
      else if (Str(record, "direction") == "to-cloud") m.Upload(record);
      else m.Home(record);
    } catch (const ProtocolError& e) {
      m.Wait(e.code() == "STORAGE" ? "store" : "unconfirmed");
      m.home.reset();  // what it holds in memory may be ahead of its store
      m.home_store = nullptr;
      m.upload_copy.reset();
    }
    return m.StateOf(m.Load());
  } catch (const ProtocolError&) {
    return Refused("STORAGE");
  } catch (const std::exception&) {
    return Refused("INTERNAL");
  }
}

Json HostingMove::Cancel() {
  try {
    HOSTING_MOVE_OPEN();
    std::optional<Json> n = m.Load();
    if (!n || Int(*n, "v") != kRecordVersion) return Refused("NOT_FOUND");
    const std::string step = Str(*n, "step");
    if (True(*n, "sent") || Settled(step)) return Refused("TOO_LATE");
    if (Str(*n, "cancel").empty()) {
      n->Set("cancel", "mover");
      m.Write(*n);
    }
    m.Moved();
    return m.StateOf(n);
  } catch (const ProtocolError&) {
    return Refused("STORAGE");
  } catch (const std::exception&) {
    return Refused("INTERNAL");
  }
}

Json HostingMove::Retry() {
  try {
    HOSTING_MOVE_OPEN();
    m.Moved();
    m.problem.clear();
    return m.StateOf(m.Load());
  } catch (const ProtocolError&) {
    return Refused("STORAGE");
  } catch (const std::exception&) {
    return Refused("INTERNAL");
  }
}

Json HostingMove::KitSaved() {
  try {
    HOSTING_MOVE_OPEN();
    std::optional<Json> n = m.Load();
    if (!n || Int(*n, "v") != kRecordVersion || Str(*n, "step") != "kit" || !m.config.host->Replica()) return Refused("NOT_READY");
    const Json confirmed = m.config.host->Replica()->Hosted("confirmRepairKit", Json::MakeObject());
    if (!Ok(confirmed)) return confirmed;
    m.kit = Json();
    m.Go(*n, "intent");
    m.Moved();
    return m.StateOf(n);
  } catch (const ProtocolError&) {
    return Refused("STORAGE");
  } catch (const std::exception&) {
    return Refused("INTERNAL");
  }
}

Json HostingMove::Clear() {
  try {
    HOSTING_MOVE_OPEN();
    const std::optional<Json> n = m.Load();
    if (!n) return m.StateOf(n);
    if (Int(*n, "v") != kRecordVersion || !Over(Str(*n, "step"))) return Refused("NOT_READY");
    m.store->Begin();
    try {
      m.store->Del(kSpace, kRecordKey);
      m.store->Del(kSpace, kAnswerKey);
      m.store->Commit();
    } catch (...) {
      m.store->Rollback();
      throw;
    }
    m.problem.clear();
    m.Moved();
    return m.StateOf(std::nullopt);
  } catch (const ProtocolError&) {
    return Refused("STORAGE");
  } catch (const std::exception&) {
    return Refused("INTERNAL");
  }
}

}  // namespace crescent::sync
