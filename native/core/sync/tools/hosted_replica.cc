// Copyright 2026 Crescent Authors. MIT License.
// Computers driven over stdin and stdout, for the interop tests against the real sync Worker (packages/cloud/worker/native-interop.test.mjs and
// phone-interop.test.mjs): hosted desktop replicas, a computer's own Hub, and the driver of a move of the whole Hub between the two (hosting_move.h). One JSON
// value per line. A command is {"client","do",...}. While one runs, each request a computer makes to the service is written as
// {"http":{method,target,headers,body}} and answered by one line {status,headers,body}; what only the accounts service can do is written as {"accounts":{..}},
// {"lookup":true} and {"handover":after} (a page of receipts), each answered {status,body}. The command ends with {"result":...}. State lives in memory; the files
// a test makes are text. {"do":"advance","ms":n} moves the one clock of all of them on (the test moves the service's by as much). A client may be a phone instead
// (the "phone..." commands): a plain core, which sends what a joined Mac may not, such as a saved page set or taken off.
#include <cctype>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/core.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/hosting_move.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"
#include "native/core/sync/transport.h"

using namespace crescent::sync;

namespace {

std::string Field(const Json& value, const char* key) {
  const Json* field = value.Get(key);
  return field && field->is_string() ? field->as_string() : std::string();
}

void Write(const Json& value) {
  std::cout << CanonicalJson(value) << std::endl;
}

bool Read(Json* value) {
  std::string line;
  if (!std::getline(std::cin, line)) return false;
  *value = ParseJson(line, ParseOptions{false, 128});
  return true;
}

Json One(const char* key, Json value) {
  Json line = Json::MakeObject();
  line.Set(key, std::move(value));
  return line;
}

HttpResponse Ask(const HttpRequest& request) {
  Json headers = Json::MakeObject();
  for (const auto& [name, value] : request.headers) headers.Set(name, value);
  Json call = Json::MakeObject();
  call.Set("method", request.method);
  call.Set("target", request.target);
  call.Set("headers", std::move(headers));
  call.Set("body", request.body);
  Write(One("http", std::move(call)));
  Json answer;
  if (!Read(&answer)) return {.status = 0, .headers = {}, .body = {}};
  HttpResponse response{.status = static_cast<int>(answer.Get("status")->as_int()), .headers = {}, .body = Field(answer, "body")};
  if (const std::string signature = Field(answer, "signature"); !signature.empty())
    response.headers["Crescent-Hub-Signature"] = signature;
  return response;
}

int64_t skew = 0;  // how far the test has moved the clock on

int64_t Now() {
  return skew + std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

struct Client {
  MemoryStore disk;  // the replica's
  MemoryStore device, journal, record, home_device, home_journal;
  MemoryBlobStore files, home_files;
  MemoryBlobStore held;  // the sealed files a hosted replica keeps (DesktopReplica::Config::files)
  Bytes scalar, kept;
  Json prompt;  // the pairing request the Hub shows
  bool fresh = false;
  std::unique_ptr<DesktopHub> hub;
  std::unique_ptr<DesktopReplica> replica;
  std::optional<HostedWatchRequest> watch;
  std::unique_ptr<HostingMoveHost> host;
  std::unique_ptr<HostingMove> mover;
  std::unique_ptr<DeviceCore> phone;  // a phone instead of a computer
  std::unique_ptr<HubClient> phone_link;
};

struct Host : HostingMoveHost {
  Client* c;
  explicit Host(Client* client) : c(client) {}
  Json Accounts(const Json& request) override {
    Write(One("accounts", request));
    Json answer;
    if (Read(&answer)) return answer;
    return One("status", Json(0));
  }
  Json Placement() override {
    Write(One("lookup", Json(true)));
    Json answer;
    return HostingPlacement(Read(&answer) ? answer : One("status", Json(0)));
  }
  DesktopHub* Hub() override { return c->hub.get(); }
  HostingHubStores HubStores() override { return {c->device.table(), c->journal.table(), &c->files}; }
  Bytes HubKeyScalar() override { return c->scalar; }
  const crescent_store* EmptyReplicaStore(const std::string&) override {
    c->replica.reset();
    c->disk.Load(Json::MakeObject());
    return c->disk.table();
  }
  std::vector<std::pair<std::string, std::string>> Links() override { return {{"Default", "profile1"}}; }
  DesktopReplica* Replica() override { return c->replica.get(); }
  const crescent_store* ReplicaStore() override { return c->disk.table(); }
  HostingHubStores HomeStores(const std::string&, bool fresh) override {
    c->fresh = fresh;
    if (fresh) return {nullptr, c->home_journal.table(), &c->home_files};
    return {nullptr, c->journal.table(), &c->files};
  }
  const crescent_store* EmptyDeviceStore(const std::string&) override {
    c->home_device.Load(Json::MakeObject());
    return c->home_device.table();
  }
  bool KeepHubKey(const std::string&, const Bytes& scalar) override {
    c->kept = scalar;
    return true;
  }
  Json Receipts() override {
    return HostingReceipts([](int64_t after) {
      Write(One("handover", Json(after)));
      Json answer;
      return Read(&answer) ? answer : One("status", Json(0));
    });
  }
  bool HubMoveAttempt() override { return false; }
};

std::map<std::string, std::string> Lower(const std::map<std::string, std::string>& headers) {
  std::map<std::string, std::string> out;
  for (const auto& [name, value] : headers) {
    std::string low = name;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    out[low] = value;
  }
  return out;
}

}  // namespace

int main() {
  providers::OpenSslCrypto provider;
  const Crypto crypto(provider.table());
  std::map<std::string, std::unique_ptr<Client>> clients;
  Json command;
  while (Read(&command)) {
    const std::string name = Field(command, "client"), action = Field(command, "do");
    auto& client = clients[name];
    if (!client) client = std::make_unique<Client>();
    Client* c = client.get();
    const auto open = [&] {
      c->replica = std::make_unique<DesktopReplica>(DesktopReplica::Config{.crypto = provider.table(), .store = c->disk.table(),
          .transport = {}, .now = Now, .hosted_transport = Ask, .hosted_realm = "production", .files = &c->held});
      return c->replica->Open();
    };
    // A replica joined to another client's Hub.
    const auto join = [&](const std::string& peer) {
      c->replica = std::make_unique<DesktopReplica>(DesktopReplica::Config{.crypto = provider.table(), .store = c->disk.table(),
          .transport = [&clients, peer](const DesktopHubRoute&, const HttpRequest& request) {
            const auto found = clients.find(peer);
            if (found == clients.end() || !found->second->hub) return HttpResponse{.status = 0, .headers = {}, .body = {}};
            HttpRequest wire = request;
            wire.headers = Lower(request.headers);
            HttpResponse answer = found->second->hub->Handle(wire, false);
            answer.headers = Lower(answer.headers);
            return answer;
          },
          .now = Now, .allow_loopback = true});
      return c->replica->Open();
    };
    const auto open_hub = [&](const crescent_store* device, const crescent_store* journal, BlobStore* blobs, const Bytes& scalar) {
      DesktopHub::Config config;
      config.crypto = provider.table();
      config.device_store = device;
      config.hub_store = journal;
      config.blobs = blobs;
      config.now = Now;
      config.events = DesktopHub::TextEvents([c](const std::string& kind, const std::string& json) { if (kind == "pairing") c->prompt = ParseJson(json); }, nullptr);
      c->hub = std::make_unique<DesktopHub>(std::move(config));
      return c->hub->Open(scalar);
    };
    // A request of this computer's replica to the service, signed with its own key, outside what a replica does itself.
    const auto signed_call = [&](const std::string& method, const std::string& route, const std::string& body) {
      const std::string vault = Field(c->replica->Status(), "vault");
      HttpResponse answer;
      const Json ran = c->replica->WithDeviceKey([&](const KeyPair& key, const std::string& device) {
        HttpRequest request;
        request.method = method;
        request.target = "/v2/vaults/" + vault + route;
        request.body = body;
        RequestParts parts;
        parts.method = method; parts.path = request.target; parts.body = ToBytes(body); parts.timestamp = Now(); parts.nonce = Base64(crypto.Random(16)); parts.device = device;
        request.headers = {{"Crescent-Protocol", "2"}, {"Crescent-Device", device}, {"Crescent-Timestamp", std::to_string(parts.timestamp)}, {"Crescent-Nonce", parts.nonce},
                           {"Crescent-Signature", SignRequest(crypto, key.handle, parts)}};
        answer = Ask(request);
        return One("ok", Json(true));
      });
      Json sent = Json::MakeObject();
      sent.Set("ok", answer.status == 200);
      sent.Set("status", answer.status);
      return sent;
    };
    const auto put = [&](BlobStore* blobs, const std::string& text) {
      const Bytes sealed = ToBytes(text);
      const std::string hash = Hex(crypto.Sha256(sealed));
      if (blobs) blobs->Put(hash, sealed);
      return hash;
    };
    Json result = Json::MakeObject();
    if (action == "advance") {
      skew += command.Get("ms")->as_int();
      result.Set("ok", true);
    } else if (action == "hub") {
      if (!c->hub) {
        c->scalar = Bytes(32, 0x51);
        open_hub(c->device.table(), c->journal.table(), &c->files, c->scalar);
      }
      result = c->hub->Call(Field(command, "action"), *command.Get("args"));
    } else if (action == "prompt") {
      result.Set("ok", true);
      result.Set("prompt", c->prompt);
    } else if (action == "takeOver") {
      // This computer, joined to `peer`'s Hub, becomes the Hub: the stores it staged open as one, with the peer's files.
      const std::string peer = Field(command, "peer");
      const Json moves = *command.Get("moves"), bootstrap = *command.Get("bootstrap");
      const Json staged = DesktopHub::StageFromReplica(provider.table(), c->disk.table(), c->device.table(), c->journal.table(), bootstrap, moves.items(), Now());
      if (const Json* ok = staged.Get("ok"); !ok || !ok->is_bool() || !ok->as_bool()) {
        result = staged;
      } else {
        for (const auto& [hash, bytes] : clients[peer]->files.List()) c->files.Put(hash, *clients[peer]->files.Get(hash));
        c->replica.reset();
        c->scalar = DecodeBase64(Field(staged, "scalar"), 32, 32);
        result = open_hub(c->device.table(), c->journal.table(), &c->files, c->scalar);
      }
    } else if (action == "hubFile") {
      result.Set("ok", true);
      result.Set("hash", put(&c->files, Field(command, "text")));
    } else if (action == "openHome") {
      // The computer's Hub after a move home, on what the move staged.
      c->mover.reset();
      result = open_hub(c->home_device.table(), c->fresh ? c->home_journal.table() : c->journal.table(), c->fresh ? &c->home_files : &c->files, c->kept);
    } else if (action == "files") {
      BlobStore& blobs = c->fresh ? c->home_files : c->files;
      Json list = Json::MakeArray();
      for (const auto& [hash, bytes] : blobs.List()) {
        const std::optional<Bytes> sealed = blobs.Get(hash);
        Json one = Json::MakeObject();
        one.Set("hash", hash);
        one.Set("text", sealed ? ToString(*sealed) : std::string());
        list.Push(std::move(one));
      }
      result.Set("ok", true);
      result.Set("files", std::move(list));
    } else if (action == "wire") {
      // One request as it reaches this computer's listener, from a device that is not one of these clients (the phone, in phone-interop.test.mjs).
      result.Set("status", Json(0));
      if (c->hub) {
        HttpRequest request;
        request.method = Field(command, "method");
        request.target = Field(command, "target");
        request.body = Field(command, "body");
        request.peer = "127.0.0.1";
        if (const Json* headers = command.Get("headers"))
          for (const auto& [key, value] : headers->members()) request.headers[key] = value.as_string();
        const HttpResponse answer = c->hub->Handle(request, false);
        Json headers = Json::MakeObject();
        for (const auto& [key, value] : Lower(answer.headers)) headers.Set(key, value);
        result.Set("status", answer.status);
        result.Set("headers", std::move(headers));
        result.Set("body", answer.body);
      }
    } else if (action == "move") {
      const std::string what = Field(command, "action");
      if (!c->mover) {
        c->host = std::make_unique<Host>(c);
        HostingMove::Config config;
        config.crypto = provider.table();
        config.store = c->record.table();
        config.realm = "production";
        config.account = Field(command, "account");
        config.installation = Field(command, "installation");
        config.service = Ask;
        config.now = Now;
        config.host = c->host.get();
        c->mover = std::make_unique<HostingMove>(std::move(config));
      }
      result = what == "start" ? c->mover->Start(Field(command, "direction"))
               : what == "step" ? c->mover->Step()
               : what == "cancel" ? c->mover->Cancel()
               : what == "kitSaved" ? c->mover->KitSaved()
               : what == "clear" ? c->mover->Clear()
                                 : c->mover->Status();
    } else if (action == "phone") {
      // A new phone: its identity, for a member to approve.
      c->phone = std::make_unique<DeviceCore>(provider.table(), c->disk.table());
      const KeyPair key = crypto.Generate();  // the core releases it
      result = c->phone->SetDeviceKey(key.handle, key.public_key);
      result.Set("device", DeviceIdOf(crypto, key.public_key));
      result.Set("publicKey", Base64(key.public_key));
      result.Set("nonce", Hex(crypto.Random(16)));
    } else if (action == "phoneJoin") {
      const Json& args = *command.Get("args");
      result = c->phone->AcceptHostedMembership(args);
      if (const Json* ok = result.Get("ok"); ok && ok->as_bool()) {
        c->phone_link = std::make_unique<HubClient>(&crypto, c->phone.get(), Ask, Now, "/v2/vaults/" + Field(args, "vault"), DecodeBase64(Field(args, "hubPublicKey"), 65, 65));
        result = c->phone_link->Sync();
      }
    } else if (action == "phoneEdit") {
      Json made = Json::MakeObject(), actor = Json::MakeObject();
      actor.Set("type", "user");
      made.Set("actor", std::move(actor));
      made.Set("ops", *command.Get("ops"));
      result = c->phone->Command(made);
      if (const Json* ok = result.Get("ok"); ok && ok->as_bool()) result = c->phone_link->Sync();
    } else if (action == "phoneSync") {
      result = c->phone_link->Sync();
    } else if (action == "phonePutFile") {
      const std::string text = Field(command, "text"), hash = put(nullptr, text);
      result = c->phone_link->PutFile(hash, ToBytes(text));
      result.Set("hash", hash);
    } else if (action == "phoneDeleteFile") {
      result = c->phone_link->DeleteFile(Field(command, "hash"));
    } else if (action == "phoneFiles") {
      result = c->phone_link->ListFiles();
    } else {
      if (!c->replica) open();
      DesktopReplica& replica = *c->replica;
      if (action == "hosted") {
        result = replica.Hosted(Field(command, "action"), *command.Get("args"));
      } else if (action == "sync") {
        result = replica.Sync();
      } else if (action == "pull") {
        result = replica.SyncPull();
      } else if (action == "call") {
        result = ParseJson(replica.CallText(Field(command, "action"), Field(command, "args")));
      } else if (action == "status") {
        result = replica.Status();
      } else if (action == "link") {
        result = replica.LinkProfile(Field(command, "local"), Field(command, "profile"));
      } else if (action == "reopen") {
        result = open();
      } else if (action == "join") {
        result = join(Field(command, "peer"));
      } else if (action == "pairStart") {
        result = replica.PairStart(Field(command, "code"), "Second Mac");
      } else if (action == "pairPoll") {
        result = replica.PairPoll();
      } else if (action == "hubCall") {
        // A request of this joined computer to its Hub, as it signs it.
        const Json* body = command.Get("body");
        result = replica.HubCall(Field(command, "method"), Field(command, "path"), body ? CanonicalJson(*body) : std::string());
        result.Set("ok", true);
      } else if (action == "putFile") {
        // A saved page's file, as the publisher would send it.
        const std::string text = Field(command, "text"), hash = put(nullptr, text);
        result = signed_call("PUT", "/v2/blob/" + hash, text);
        result.Set("hash", hash);
      } else if (action == "keepFile") {
        result.Set("ok", true);
        result.Set("hash", put(&c->held, Field(command, "text")));
      } else if (action == "revoke") {
        // Another device (a Recovery Kit) removed by this one: the record is made on a copy of its core and sent with its key.
        MemoryStore copy;
        copy.Load(c->disk.Dump());
        DeviceCore core(provider.table(), copy.table());
        const std::optional<Json> relationship = Store(copy.table()).GetJson(DesktopReplica::kSealedSpace, "relationship");
        const KeyPair key = crypto.ImportScalar(DecodeBase64(Field(*relationship, "scalar"), 32, 32));  // the core releases it
        core.SetDeviceKey(key.handle, key.public_key);
        const Json made = core.RevokeDevice(Field(command, "device"));
        const Json* record = made.Get("record");
        result = record ? signed_call("POST", "/v2/members", CanonicalJson(*record)) : made;
      } else if (action == "chain") {
        result = replica.ChainAt(Ask, true);
      } else if (action == "follow") {
        result = replica.FollowHosting(*command.Get("receipts"), *command.Get("membership"), "production", Field(command, "host"), command.Get("port")->as_int());
      } else if (action == "watch") {
        c->watch = replica.PrepareHostedWatch();
        result.Set("ok", c->watch.has_value());
        if (c->watch) {
          Json headers = Json::MakeObject();
          for (const auto& [key, value] : c->watch->request.headers) headers.Set(key, value);
          result.Set("target", c->watch->request.target);
          result.Set("headers", std::move(headers));
        }
      } else if (action == "upgrade") {
        result.Set("ok", c->watch && c->watch->VerifyUpgrade(crypto, 101, Field(command, "signature")));
      } else {
        result.Set("ok", false);
        result.Set("error", "UNKNOWN_ACTION");
      }
    }
    Write(One("result", std::move(result)));
  }
  return 0;
}
