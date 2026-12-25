// Copyright 2026 Crescent Authors. MIT License.
// A real vault in one process, for the tests of entry sync: a Hub's computer (DesktopHub), joined computers (DesktopReplica) and one that does not know entry sync (a bare DeviceCore with
// HubClient, which is what an older build and a phone are). Every request can be watched, lost before or after the Hub handled it, or be the last thing before a crash.
#pragma once

#include <cctype>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/crescent_sync.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/entry_rows.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"

namespace crescent::sync::entry_test {

inline std::string S(const Json& o, const char* k) {
  const Json* v = o.Get(k);
  return v && v->is_string() ? v->as_string() : std::string();
}
inline bool Ok(const Json& r) {
  const Json* v = r.Get("ok");
  return v && v->is_bool() && v->as_bool();
}
inline int64_t N(const Json& o, const char* k) {
  const Json* v = o.Get(k);
  return v && v->is_int() ? v->as_int() : 0;
}
inline Json Obj(std::vector<std::pair<std::string, Json>> members) {
  Json o = Json::MakeObject();
  for (auto& [key, value] : members) o.Set(key, std::move(value));
  return o;
}
inline Json Arr(std::vector<Json> items) {
  Json a = Json::MakeArray();
  for (Json& item : items) a.Push(std::move(item));
  return a;
}
inline Json CommandOf(std::vector<Json> ops) { return Obj({{"actor", Obj({{"type", "user"}, {"name", "test"}})}, {"ops", Arr(std::move(ops))}}); }
inline Json Put(const std::string& key, Json row, const std::string& scope = "all") {
  return Obj({{"op", "collection.put"}, {"collection", "settings"}, {"key", key}, {"value", std::move(row)}, {"scope", scope}});
}
inline Json PinOp(const std::string& id) {
  return Obj({{"op", "node.create"}, {"id", id}, {"type", "pin"}, {"parent", "fav:pa"}, {"pos", "i"}, {"content", Obj({{"url", "https://" + id + ".example/"}, {"title", id}})}});
}

class Net {
 public:
  enum class Fate { kPass, kLostBefore, kLostAfter };
  // Index 0 is the Hub's own computer, 1.. are the joined ones.
  struct Computer {
    std::unique_ptr<MemoryStore> store = std::make_unique<MemoryStore>();
    std::unique_ptr<DesktopReplica> replica;
    std::function<Fate(const HttpRequest&)> tap;  // asked before each request
    bool up = true;
    std::optional<crescent_store> other_store;  // in place of the store's own table, from the next Open on
  };

  explicit Net(int joined) : computers(static_cast<size_t>(joined) + 1) {
    OpenHub();
    hub->Call("confirmKit", Json());
    hub->Call("command", Obj({{"command", CommandOf({Obj({{"op", "node.create"}, {"id", "pa"}, {"type", "profile"}, {"parent", "root"}, {"pos", "i"}, {"meta", Obj({{"name", "A"}})}})})}}));
    for (size_t i = 1; i < computers.size(); ++i) {
      Join(computers[i]);
      if (!Ok(computers[i].replica->LinkProfile("Default", "pa"))) broken = "a link";
    }
    // The older computer joins like the others and is then opened without anything of entry sync.
    Join(old_);
    old_.replica.reset();
    OpenOld();
    base = Head();
  }
  Net(const Net&) = delete;
  Net& operator=(const Net&) = delete;

  // A copy of every disk, and the way back: a run starts from one that was made once.
  std::vector<Json> Disks() const {
    std::vector<Json> disks = {hub_store_.Dump()};
    for (const Computer& computer : computers) disks.push_back(computer.store->Dump());
    disks.push_back(old_.store->Dump());
    return disks;
  }
  void Restore(const std::vector<Json>& disks) {
    hub.reset();
    old_client_.reset();
    old_core.reset();
    for (Computer& computer : computers) computer.replica.reset();
    hub_store_.Load(disks.front());
    for (size_t i = 0; i < computers.size(); ++i) computers[i].store->Load(disks[i + 1]);
    old_.store->Load(disks.back());
    OpenHub();
    for (size_t i = 1; i < computers.size(); ++i) Open(i);
    OpenOld();
  }

  // The computer is restarted from its disk.
  bool Open(size_t i) {
    if (i == 0) return OpenHub();
    Computer& computer = computers[i];
    computer.replica.reset();
    computer.replica = std::make_unique<DesktopReplica>(ConfigOf(computer));
    return Ok(computer.replica->Open());
  }
  std::string Text(size_t i, const std::string& action, const std::string& args = "{}") { return i == 0 ? hub->CallText(action, args) : computers[i].replica->CallText(action, args); }
  std::string TextWhile(size_t i, const std::string& action, const std::string& args, const std::function<bool()>& still_wanted) {
    return i == 0 ? hub->CallTextWhile(action, args, still_wanted) : computers[i].replica->CallTextWhile(action, args, still_wanted);
  }
  Json Call(size_t i, const std::string& action, const Json& args = Json::MakeObject()) { return ParseJson(Text(i, action, CanonicalJson(args)), Loose()); }
  bool Sync(size_t i) {
    const Json synced = Call(i, "sync");
    const Json* complete = synced.Get("complete");
    return Ok(synced) && complete && complete->is_bool() && complete->as_bool();
  }
  bool Pull(size_t i) {
    if (i == 0) return Sync(0);
    const Json pulled = computers[i].replica->SyncPull();
    const Json* complete = pulled.Get("complete");
    return Ok(pulled) && complete && complete->is_bool() && complete->as_bool();
  }
  EntryVault Vault(size_t i, const EntryNoteMap& notes = {}) {
    EntryVault vault;
    if (!ReadEntryRecords(Text(i, "entryRecords"), notes, &vault)) broken = "entryRecords of computer " + std::to_string(i) + ": " + Text(i, "entryRecords");
    return vault;
  }
  // What a plan that only knows the row would send. An empty value is a deletion.
  EntryStep StepOver(const EntryVault& vault, const std::string& key, const std::string& value) {
    EntryStep step;
    step.key = key;
    step.action = value.empty() ? EntryStep::Action::kSendDeletion : EntryStep::Action::kSend;
    step.value = value;
    step.here = value.empty() ? std::string() : EntryVersion(crypto(), value);
    if (const auto found = vault.records.find(key); found != vault.records.end()) {
      step.record = found->second.version;
      step.record_seq = found->second.seq;
    }
    return step;
  }
  std::string NewAttempt() { return std::string(32, 'a') + "." + std::to_string(++attempts_); }
  std::string Arguments(const EntryStep& step, const std::string& attempt) {
    std::string args;
    if (!EntryCommandArguments(step, VaultId(), attempt, &args)) broken = "the arguments for " + step.key;
    return args;
  }
  EntryCommandResult Send(size_t i, const std::string& key, const std::string& value) {
    const EntryStep step = StepOver(Vault(i), key, value);
    return ReadEntryCommandAnswer(Text(i, "entryCommand", Arguments(step, NewAttempt())));
  }

  // The older computer.
  Json OldSync() { return old_client_->Sync(); }
  bool OldWrites(std::vector<Json> ops) { return Ok(old_core->Command(CommandOf(std::move(ops)))); }
  void OpenOld() { OpenBare(old_.store.get(), &old_core, &old_client_); }
  // An entry of the older computer that its core would not make, straight into the Hub's journal. Its core has not made it, so it makes no other after this one.
  bool OldSeals(const Json& command, int64_t min_reader_version) {
    const Store store(old_.store->table());
    const KeyPair key = crypto().ImportScalar(DecodeBase64(S(*store.GetJson("desktop.client", "relationship"), "scalar"), 32, 32));
    SealParams p;
    p.vault_key = DecodeBase64(store.Get("core.keys", NumberKey(1)).value_or(""), 32, 32);
    p.vault = VaultId();
    p.device = old_core->device_id();
    p.key = key;
    p.device_seq = N(*store.GetJson("core.meta", "state"), "nextDeviceSeq");
    p.key_epoch = 1;
    p.base_seq = old_core->cursor();
    p.min_reader_version = min_reader_version;
    p.command = command;
    p.unchecked = true;
    const Json envelope = SealCommand(crypto(), p);
    crypto().Release(key.handle);
    return Ok(hub->hub()->Call("append", Arr({envelope}), ++now));
  }
  // Any computer's disk, opened by a build that knows nothing of entry sync.
  void OpenBare(MemoryStore* store, std::unique_ptr<DeviceCore>* core, std::unique_ptr<HubClient>* client) {
    client->reset();
    core->reset();
    const std::optional<Json> relationship = Store(store->table()).GetJson("desktop.client", "relationship");
    *core = std::make_unique<DeviceCore>(provider.table(), store->table());
    const KeyPair key = crypto().ImportScalar(DecodeBase64(S(*relationship, "scalar"), 32, 32));
    if (!Ok((*core)->SetDeviceKey(key.handle, key.public_key))) broken = "the key of a bare computer";
    *client = std::make_unique<HubClient>(&crypto(), core->get(), [this](const HttpRequest& request) { return Handle(request); }, [this] { return ++now; });
  }

  int64_t Head() { return hub->hub()->hub().head(); }
  MemoryStore& hub_store() { return hub_store_; }
  std::string VaultId() { return hub->core()->vault(); }
  std::string DeviceOf(size_t i) { return S(Call(i, "status"), "device"); }
  // The state's hash, which every computer must agree on.
  std::string HashOf(size_t i) {
    if (i == 0) return S(hub->core()->StateHash(false), "hash");
    const DeviceCore core(provider.table(), computers[i].store->table());
    return S(core.StateHash(false), "hash");
  }
  // The journal is compacted behind computers that have been away for longer than the Hub waits.
  bool Compact() {
    now += int64_t{91} * 24 * 60 * 60 * 1000;
    return Ok(hub->Call("compact", Obj({{"through", Head()}})));
  }
  static ParseOptions Loose() {
    ParseOptions options;
    options.strict_keys = false;
    return options;
  }
  const Crypto& crypto() const { return crypto_; }

  providers::OpenSslCrypto provider;
  std::vector<Computer> computers;
  std::unique_ptr<DesktopHub> hub;
  std::unique_ptr<DeviceCore> old_core;
  int64_t now = 1'800'000'000'000;
  int64_t base = 0;     // the journal's head when everybody had joined
  std::string broken;   // something of this file failed: every test looks at it

 private:
  bool OpenHub() {
    hub.reset();
    DesktopHub::Config config;
    config.crypto = provider.table();
    config.device_store = computers[0].other_store ? &*computers[0].other_store : computers[0].store->table();
    config.hub_store = hub_store_.table();
    config.now = [this] { return ++now; };
    config.events = DesktopHub::TextEvents([this](const std::string& kind, const std::string& json) { if (kind == "pairing") prompt_ = ParseJson(json); }, nullptr);
    hub = std::make_unique<DesktopHub>(std::move(config));
    return Ok(hub->Open(Bytes(32, 0x42)));
  }
  HttpResponse Handle(const HttpRequest& request) {
    HttpRequest wire = request;
    wire.headers.clear();
    for (const auto& [name, value] : request.headers) wire.headers[Lower(name)] = value;
    HttpResponse answer = hub->Handle(wire, false);
    std::map<std::string, std::string> lowered;
    for (const auto& [name, value] : answer.headers) lowered[Lower(name)] = value;
    answer.headers = lowered;
    return answer;
  }
  static std::string Lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
  }
  DesktopReplica::Config ConfigOf(Computer& computer) {
    DesktopReplica::Config config;
    config.crypto = provider.table();
    config.store = computer.other_store ? &*computer.other_store : computer.store->table();
    config.allow_loopback = true;
    config.now = [this] { return ++now; };
    config.transport = [this, &computer](const DesktopHubRoute&, const HttpRequest& request) {
      HttpResponse nothing;
      nothing.status = 0;
      const Fate fate = computer.tap ? computer.tap(request) : Fate::kPass;
      if (!computer.up || fate == Fate::kLostBefore) return nothing;
      const HttpResponse answer = Handle(request);
      return fate == Fate::kLostAfter ? nothing : answer;
    };
    return config;
  }
  void Join(Computer& computer) {
    computer.replica = std::make_unique<DesktopReplica>(ConfigOf(computer));
    computer.replica->Open();
    const Json code = hub->Call("pairingCode", Obj({{"routes", Arr({Obj({{"k", "ip"}, {"host", "127.0.0.1"}, {"port", 4242}})})}}));
    computer.replica->PairStart(S(code, "url"), "Computer");
    hub->Call("approve", Obj({{"pairingId", S(prompt_, "pairingId")}}));
    if (S(computer.replica->PairPoll(), "state") != "approved" || !Ok(computer.replica->Sync())) broken = "pairing";
  }

  Crypto crypto_{provider.table()};
  MemoryStore hub_store_;
  Computer old_;
  std::unique_ptr<HubClient> old_client_;
  Json prompt_;
  int64_t attempts_ = 0;
};

}  // namespace crescent::sync::entry_test
