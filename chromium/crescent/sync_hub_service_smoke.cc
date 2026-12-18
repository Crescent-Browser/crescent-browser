// Copyright 2026 Crescent Authors. MIT License.
// SyncHubService end to end: the desktop's Hub on SQLite files with its keys sealed, served over Chromium's sockets, and a fake phone over real sockets on 127.0.0.1
// that pairs, syncs both ways, survives a restart of the service and is revoked. Also what the service must refuse rather than guess: a key it cannot open, a vault
// whose device key is gone, an operating system that cannot seal, a file another process holds, a port that is taken. Synthetic keys and data in temporary directories.
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "build/build_config.h"
#include "base/strings/string_number_conversions.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/keychain_test_encryptors.h"
#include "crescent/sync_blob_store.h"
#include "crescent/sync_hub_service.h"
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include "native/core/sync/bytes.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"
#include "native/core/sync/transport.h"
#include "native/core/sync/tools/http.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;
using crescent::sync::tools::HttpCall;

namespace {

int g_checks = 0;
int g_failures = 0;
std::string g_scenario;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str());
  }
}

std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
void Expect(const Json& r, const std::string& what) { Check(Ok(r), what + ": " + CanonicalJson(r)); }
Json Parse(const std::string& text) { return ParseJson(text); }
Json Obj(std::initializer_list<std::pair<const char*, Json>> fields) { Json o = Json::MakeObject(); for (const auto& f : fields) o.Set(f.first, f.second); return o; }
Json Arr(std::initializer_list<Json> items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
Json Create(const char* id, const char* type, const char* parent, const char* pos, const char* field, Json group) {
  return Obj({{"op", Json("node.create")}, {"id", Json(id)}, {"type", Json(type)}, {"parent", Json(parent)}, {"pos", Json(pos)}, {field, std::move(group)}});
}
Json Command(const char* id, Json ops) { return Obj({{"id", Json(id)}, {"actor", Obj({{"type", Json("user")}})}, {"ops", std::move(ops)}}); }
Json Content(const char* url, const char* title) { return Obj({{"url", Json(url)}, {"title", Json(title)}}); }
Json Named(const char* name) { return Obj({{"name", Json(name)}}); }

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

using Encryptor = scoped_refptr<const os_crypt_async::Encryptor>;

struct Prompts {
  std::mutex mu;
  std::vector<Json> pairing;
  std::vector<std::string> log;
  std::atomic<int> changed{0};
};

crescent::SyncHubServiceOptions Options(const base::FilePath& dir, Encryptor encryptor) {
  crescent::SyncHubServiceOptions options;
  options.directory = dir;
  options.encryptor = std::move(encryptor);
  options.software = "Crescent Browser smoke";
  options.bind_address = "127.0.0.1";  // the production default is every interface; the tests stay on loopback
  return options;
}

std::unique_ptr<crescent::SyncHubService> MakeService(const base::FilePath& dir, Encryptor encryptor, Prompts* prompts, int port = 0) {
  crescent::SyncHubServiceOptions options = Options(dir, std::move(encryptor));
  options.port = port;
  return std::make_unique<crescent::SyncHubService>(std::move(options), [prompts](const std::string& kind, const std::string& json) {
    std::lock_guard<std::mutex> lock(prompts->mu);
    if (kind == "pairing") {
      prompts->pairing.push_back(Parse(json));
    } else if (kind == "changed") {
      ++prompts->changed;
    } else if (kind == "log") {
      prompts->log.push_back(json);
    }
  });
}

struct Phone {
  OpenSslCrypto provider;
  Crypto crypto{provider.table()};
  MemoryStore store;
  std::unique_ptr<DeviceCore> core;
  std::unique_ptr<HubClient> client;
  int port = 0;
  explicit Phone(int desktop_port) : port(desktop_port) {
    core = std::make_unique<DeviceCore>(provider.table(), store.table());
    const KeyPair k = crypto.Generate();
    core->SetDeviceKey(k.handle, k.public_key);
    client = std::make_unique<HubClient>(&crypto, core.get(), [this](const HttpRequest& r) { return HttpCall("127.0.0.1", port, r); }, NowMs);
  }
};

Json Routes(int port) {
  return Obj({{"routes", Arr({Obj({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(port)}})})}});
}

void Pair(crescent::SyncHubService& service, Prompts& prompts, Phone& phone, const char* name) {
  const Json code = Parse(service.Call("pairingCode", CanonicalJson(Routes(service.port()))));
  Expect(code, "a pairing code");
  { std::lock_guard<std::mutex> lock(prompts.mu); prompts.pairing.clear(); }
  const Json started = phone.client->PairStart(S(code, "url"), name, "ios");
  Expect(started, "the phone sends its request");
  Json prompt;
  for (int i = 0; i < 100; ++i) {
    {
      std::lock_guard<std::mutex> lock(prompts.mu);
      if (!prompts.pairing.empty()) {
        prompt = prompts.pairing.back();
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  Check(S(prompt, "checkNumber") == S(started, "checkNumber") && !S(prompt, "checkNumber").empty(), "the person is shown the check number the phone shows");
  Expect(Parse(service.Call("approve", CanonicalJson(Obj({{"pairingId", Json(S(prompt, "pairingId"))}})))), "the person approves");
  Expect(phone.client->PairPoll(), "the phone sees the approval");
  Check(S(phone.core->Status(), "role") == "member", "the phone is a member");
}

// Everything a Hub's files hold, in one string: for finding a secret where it should not be.
std::string AllBytes(const base::FilePath& dir) {
  std::string all;
  for (const char* name : {"device.sqlite", "device.sqlite-wal", "hub.sqlite", "hub.sqlite-wal"}) {
    std::string bytes;
    if (base::ReadFileToString(dir.AppendASCII(name), &bytes)) {
      all += bytes;
    }
  }
  return all;
}

int Mode(const base::FilePath& path) {
  int mode = -1;
  base::GetPosixFilePermissions(path, &mode);
  return mode;
}

std::string Raw(crescent::SyncSqliteStore& file, const char* space, const std::string& key) {
  crescent_buffer out = {};
  const crescent_store* t = file.table();
  if (t->get(t->user, space, reinterpret_cast<const uint8_t*>(key.data()), key.size(), &out) != 0 || !out.data) {
    return std::string();
  }
  std::string value(reinterpret_cast<const char*>(out.data), out.size);
  free(out.data);
  return value;
}

size_t CountRows(crescent::SyncSqliteStore& file, const char* space) {
  size_t count = 0;
  const crescent_store* t = file.table();
  t->scan(t->user, space, reinterpret_cast<const uint8_t*>(""), 0,
          [](void* ctx, const uint8_t*, size_t, const uint8_t*, size_t) { ++*static_cast<size_t*>(ctx); return 0; }, &count);
  return count;
}

// The files a Hub takes up from the Hub kept beside it: linked rather than copied, and neither folder can change what the other holds.
void LinkedFiles() {
  g_scenario = "linked files";
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  const base::FilePath from = temp.GetPath().AppendASCII("kept"), to = temp.GetPath().AppendASCII("taken");
  crescent::SyncBlobStore kept(from), taken(to);
  const std::string a(64, 'a'), b(64, 'b'), c(64, 'c');
  const auto bytes = [](const std::string& text) { return std::vector<uint8_t>(text.begin(), text.end()); };
  const auto inode = [](const base::FilePath& file) {
    struct stat info = {};
    return stat(file.value().c_str(), &info) == 0 ? info.st_ino : 0;
  };
  Check(kept.Put(a, bytes("first")) && kept.Put(b, bytes("second")) && kept.Put(c, bytes("third")), "three files");
  Check(base::WriteFile(from.AppendASCII("half-written.tmp"), "x"), "and a stray one");
  // A file marked unchangeable cannot be linked.
  Check(chflags(from.AppendASCII(c).value().c_str(), UF_IMMUTABLE) == 0, "one that will not link");
  Check(crescent::SyncBlobStore::LinkFiles(from, to), "taken up");
  Check(chflags(from.AppendASCII(c).value().c_str(), 0) == 0, "unmarked");
  Check(taken.Get(a) == bytes("first") && taken.Get(b) == bytes("second") && taken.Get(c) == bytes("third"), "every file is there");
  Check(inode(from.AppendASCII(a)) == inode(to.AppendASCII(a)) && inode(from.AppendASCII(b)) == inode(to.AppendASCII(b)), "once on the disk");
  Check(inode(from.AppendASCII(c)) != inode(to.AppendASCII(c)), "copied where it cannot be linked");
  Check(!base::PathExists(to.AppendASCII("half-written.tmp")), "only files under a hash's name");
  // Done again over what is there, as after a crash part way: nothing is written into a shared file.
  Check(crescent::SyncBlobStore::LinkFiles(from, to), "taken up again");
  Check(kept.Get(a) == bytes("first") && taken.Get(a) == bytes("first") && kept.Get(c) == bytes("third"), "the same files");
  // A link left under a file's name is taken away, never written through.
  const base::FilePath elsewhere = temp.GetPath().AppendASCII("elsewhere");
  std::string outside;
  Check(base::WriteFile(elsewhere, "untouched") && base::DeleteFile(to.AppendASCII(a)) && base::CreateSymbolicLink(elsewhere, to.AppendASCII(a)), "a link in the way");
  Check(crescent::SyncBlobStore::LinkFiles(from, to), "taken up over it");
  Check(base::ReadFileToString(elsewhere, &outside) && outside == "untouched" && taken.Get(a) == bytes("first"), "what it pointed to is as it was");
  Check(taken.Put(a, bytes("replaced")) && taken.Delete(b), "one replaced and one removed here");
  Check(kept.Get(a) == bytes("first") && kept.Get(b) == bytes("second"), "the kept folder is as it was");
  Check(kept.Put(c, bytes("changed")) && kept.Delete(a), "and the other way round");
  Check(taken.Get(a) == bytes("replaced") && taken.Get(c) == bytes("third"), "this folder is as it was");
  Check(crescent::SyncBlobStore::LinkFiles(temp.GetPath().AppendASCII("none"), to.AppendASCII("empty")), "no folder, no files");
}

void FirstRunAndSecretsAtRest() {
  g_scenario = "first run";
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  const base::FilePath dir = temp.GetPath().AppendASCII("Crescent Sync");
  Encryptor keychain = os_crypt_async::GetTestEncryptorForTesting();
  Prompts prompts;
  auto service = MakeService(dir, keychain, &prompts);
  Check(service->Call("status") == "{\"error\":\"NOT_RUNNING\",\"ok\":false}", "a call before Start says the service is not running");
  const int port = service->Start();
  Check(port > 0 && service->running() && service->port() == port, "the service starts and listens: " + service->last_error());
  const Json opened = Parse(service->open_result());
  Check(S(opened, "state") == "founded" && !S(opened, "kit").empty(), "a new vault is founded and its Recovery Kit is handed out");
  Check(Mode(dir) == base::FILE_PERMISSION_USER_MASK, "the directory is owner-only");
  Check(Mode(dir.AppendASCII("device.sqlite")) == (base::FILE_PERMISSION_READ_BY_USER | base::FILE_PERMISSION_WRITE_BY_USER) &&
            Mode(dir.AppendASCII("hub.sqlite")) == (base::FILE_PERMISSION_READ_BY_USER | base::FILE_PERMISSION_WRITE_BY_USER),
        "and so are the two files");
  const Json status = Parse(service->Call("status"));
  Expect(status, "status");
  Check(status.Get("members")->items().size() == 2, "the desktop and the Kit's key are the members");
  // The Recovery Kit is pending until the person confirms it, and sits in the core's metadata: it must not be on disk in the clear.
  const Json* pending_kit = status.Get("pendingMembership")->Get("kit");
  const std::string kit_code = S(opened, "kit");
  const std::string kit_key = pending_kit && pending_kit->Get("file") ? S(*pending_kit->Get("file"), "recoveryKey") : std::string();
  Check(!kit_code.empty() && !kit_key.empty(), "the pending Kit's code and key are known to the test");
  {
    const std::string files_before = AllBytes(dir);
    Check(!files_before.empty() && files_before.find(kit_code) == std::string::npos && files_before.find(kit_key) == std::string::npos,
          "the pending Recovery Kit (its code and its private key) is not in the files in the clear");
  }
  Expect(Parse(service->Call("confirmKit")), "the person saved the Kit");
  HttpRequest hello;
  hello.method = "GET";
  hello.target = "/v2/hello";
  const HttpResponse answered = HttpCall("127.0.0.1", port, hello);
  Check(answered.status == 200 && answered.body.find("Crescent Browser smoke") != std::string::npos, "the Hub answers hello over a real socket");
  Check(service->Start() == -1, "a service that is running does not start twice");

  g_scenario = "secrets at rest";
  Phone phone(port);
  Pair(*service, prompts, phone, "Test phone");
  service->Stop();
  Check(!service->running() && service->port() == -1, "stopped");

  crescent::SyncSqliteStore raw;
  Check(raw.Open(dir.AppendASCII("device.sqlite")), "the device file opens without the service");
  const std::string key_row = Raw(raw, "host.key", "device");
  Check(!key_row.empty() && static_cast<uint8_t>(key_row[0]) == 0x02, "the device key is stored sealed (version byte first)");
  const std::string meta_row = Raw(raw, "core.meta", "state");
  Check(!meta_row.empty() && static_cast<uint8_t>(meta_row[0]) == 0x02 && meta_row.find("pendingKit") == std::string::npos, "and so is the core's metadata");
  Check(!Raw(raw, "host.dek", "v1").empty(), "with the data key that seals them kept, sealed by the OS, beside them");
  OpenSslCrypto opener_crypto;
  crescent::SyncSealedStore opener(raw.table(), opener_crypto.table(), keychain, {"core.keys", "core.meta", "host.key"});
  crescent_buffer out = {};
  Check(opener.table()->get(opener.table()->user, "host.key", reinterpret_cast<const uint8_t*>("device"), 6, &out) == 0 && out.data && out.size == 64,
        "and the key's owner can read it: 32 bytes as 64 hex characters");
  const std::string scalar_hex(reinterpret_cast<const char*>(out.data), out.size);
  free(out.data);
  const size_t key_rows = CountRows(raw, "core.keys");
  Check(key_rows >= 1, "the vault keys are in the device store");
  bool all_sealed = true;
  struct Scan { bool* all_sealed; };
  Scan scan{&all_sealed};
  raw.table()->scan(raw.table()->user, "core.keys", reinterpret_cast<const uint8_t*>(""), 0,
                    [](void* ctx, const uint8_t*, size_t, const uint8_t* value, size_t size) {
                      Scan* s = static_cast<Scan*>(ctx);
                      *s->all_sealed = *s->all_sealed && size > 0 && value[0] == 0x02 && size != 44;  // not the 44 characters of a base64 key
                      return 0;
                    },
                    &scan);
  Check(all_sealed, "every vault key is sealed");
  // The tree and the queued commands hold the keys of saved pages' files: sealed too.
  const std::string state_row = Raw(raw, "core.state", "confirmed");
  Check(!state_row.empty() && static_cast<uint8_t>(state_row[0]) == 0x02, "the replicated tree is sealed");
  // As an earlier build left it: the tree in the clear, and no mark. The next start seals it and keeps it.
  crescent::SyncSealedStore tree_opener(raw.table(), opener_crypto.table(), keychain, {"core.state"});
  crescent_buffer tree = {};
  Check(tree_opener.table()->get(tree_opener.table()->user, "core.state", reinterpret_cast<const uint8_t*>("confirmed"), 9, &tree) == 0 && tree.data, "its owner reads it");
  const std::string clear_tree(reinterpret_cast<const char*>(tree.data), tree.size);
  free(tree.data);
  {
    const crescent_store* t = raw.table();
    Check(t->begin(t->user) == 0 &&
              t->put(t->user, "core.state", reinterpret_cast<const uint8_t*>("confirmed"), 9, reinterpret_cast<const uint8_t*>(clear_tree.data()), clear_tree.size()) == 0 &&
              t->del(t->user, "host.sealed", reinterpret_cast<const uint8_t*>("core.state"), 10) == 0 && t->commit(t->user) == 0,
          "put it back in the clear");
  }
  raw.Close();
  {
    auto upgraded = MakeService(dir, keychain, &prompts);
    Check(upgraded->Start() > 0, "an earlier build's store starts: " + upgraded->last_error());
    upgraded->Stop();
  }
  Check(raw.Open(dir.AppendASCII("device.sqlite")), "open again");
  const std::string resealed = Raw(raw, "core.state", "confirmed");
  Check(!resealed.empty() && static_cast<uint8_t>(resealed[0]) == 0x02 && !Raw(raw, "host.sealed", "core.state").empty(), "its tree is sealed and marked");
  raw.Close();
  const std::string files = AllBytes(dir);
  std::string lower = scalar_hex;
  for (char& c : lower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  Check(files.find(scalar_hex) == std::string::npos && files.find(lower) == std::string::npos, "the device key does not appear in the files in the clear");
}

void PhoneSyncRestartRevoke() {
  g_scenario = "sync and restart";
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  const base::FilePath dir = temp.GetPath().AppendASCII("Crescent Sync");
  Encryptor keychain = os_crypt_async::GetTestEncryptorForTesting();
  Prompts prompts;
  auto service = MakeService(dir, keychain, &prompts);
  const int first_port = service->Start();
  Check(first_port > 0, "start: " + service->last_error());
  Expect(Parse(service->Call("confirmKit")), "the Kit is confirmed");
  Phone phone(first_port);
  Pair(*service, prompts, phone, "Test phone");

  Expect(Parse(service->Call("command", CanonicalJson(Obj({{"command", Command("d-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal")),
                                                                                          Create("home", "space", "prof", "i", "meta", Named("Home")),
                                                                                          Create("p1", "pin", "home", "i", "content", Content("https://example.com/desk", "From the desktop"))}))}})))),
         "the desktop pins a page");
  Expect(phone.client->Sync(), "the phone syncs over a socket");
  Check(CanonicalJson(phone.core->ChildrenJson("home")).find("From the desktop") != std::string::npos, "the phone has the desktop's pin");
  Expect(phone.core->Command(Command("ph-1", Arr({Create("p2", "pin", "home", "j", "content", Content("https://example.org/phone", "From the phone"))}))), "the phone pins a page");
  Expect(phone.client->Sync(), "and sends it");
  Check(CanonicalJson(Parse(service->Call("tree", "{\"parent\":\"home\"}"))).find("From the phone") != std::string::npos, "the desktop's tree has it");
  Check(prompts.changed > 0, "the service said the desktop's tree changed through the journal");

  g_scenario = "restart";
  service->Stop();
  phone.port = 1;  // nothing listens there
  const Json offline = phone.client->Sync();
  Check(!Ok(offline) || offline.Has("error") || !offline.Has("complete") || !offline.Get("complete")->as_bool(), "the phone cannot complete a sync while the service is down: " + CanonicalJson(offline));
  Expect(phone.core->Command(Command("ph-2", Arr({Create("p3", "pin", "home", "k", "content", Content("https://example.net/queued", "Queued while the browser was closed"))}))), "the phone pins a page meanwhile");
  auto again = MakeService(dir, keychain, &prompts);
  const int second_port = again->Start();
  Check(second_port > 0, "the service starts again on the same directory: " + again->last_error());
  Check(S(Parse(again->open_result()), "state") == "opened" && S(Parse(again->open_result()), "kit").empty(), "the vault is opened, not founded again");
  phone.port = second_port;
  Expect(phone.client->Sync(), "the phone syncs with the restarted service without pairing again");
  Check(CanonicalJson(Parse(again->Call("tree", "{\"parent\":\"home\"}"))).find("Queued while the browser was closed") != std::string::npos, "and what it queued is there");
  const std::string desktop_view = CanonicalJson(Parse(again->Call("tree", "{\"parent\":\"home\"}")));
  const std::string phone_view = CanonicalJson(phone.core->ChildrenJson("home"));
  Check(desktop_view.find("From the desktop") != std::string::npos && desktop_view.find("From the phone") != std::string::npos && phone_view.find("From the desktop") != std::string::npos &&
            phone_view.find("From the phone") != std::string::npos,
        "both sides hold all three pins");

  g_scenario = "revocation";
  Expect(Parse(again->Call("revoke", CanonicalJson(Obj({{"device", Json(phone.core->device_id().substr(0, 12))}})))), "the person revokes the phone");
  const Json refused = phone.client->Sync();
  Check(!Ok(refused), "the revoked phone is refused: " + CanonicalJson(refused));
  Check(S(Parse(again->Call("revoke", "{\"device\":\"zz\"}")), "error") == "NO_SUCH_DEVICE", "revoking a device that is not a member is refused");
}

// Moving the Hub (SPEC 8.9; docs/design/hub-switch.md): a device asks the Hub to get ready and then to freeze. From the freeze the Hub refuses every write with UNAVAILABLE (the answer every client
// retries with the same bytes) and keeps answering reads; the freeze is in the Hub's store, so a restart finds it still frozen, and it ends only when the host ends it.
void FrozenHubStaysFrozen() {
  g_scenario = "moving the Hub";
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  const base::FilePath dir = temp.GetPath().AppendASCII("Crescent Sync");
  Encryptor keychain = os_crypt_async::GetTestEncryptorForTesting();
  Prompts prompts;
  auto service = MakeService(dir, keychain, &prompts);
  const int first_port = service->Start();
  Check(first_port > 0, "start: " + service->last_error());
  Expect(Parse(service->Call("confirmKit")), "the Kit is confirmed");
  Phone phone(first_port);
  Pair(*service, prompts, phone, "Test Mac");
  Expect(Parse(service->Call("command", CanonicalJson(Obj({{"command", Command("d-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal")),
                                                                                          Create("home", "space", "prof", "i", "meta", Named("Home"))}))}})))),
         "the desktop has a Space");
  Expect(phone.client->Sync(), "the other device is level");

  const std::string move_id = "6f1d2c3a-4b5e-4f60-8a7b-9c0d1e2f3a4b";
  const Json begin = Obj({{"v", Json(2)}, {"moveId", Json(move_id)}, {"installation", Json(std::string(64, 'a'))}, {"name", Json("Test Mac")}, {"routes", Arr({})}});
  const Json began = phone.client->Call("POST", "/v2/hub/move/begin", &begin);
  Check(began.Get("status") && began.Get("status")->as_int() == 200, "the Hub is ready to be moved: " + CanonicalJson(began));
  Check(Parse(service->Call("moveStatus")).Get("frozen")->as_bool() == false, "a prepared move does not freeze it");
  const Json freeze = Obj({{"v", Json(2)}, {"moveId", Json(move_id)}});
  const Json frozen = phone.client->Call("POST", "/v2/hub/move/freeze", &freeze);
  Check(frozen.Get("status") && frozen.Get("status")->as_int() == 200, "the device freezes the Hub: " + CanonicalJson(frozen));
  Check(Parse(service->Call("moveStatus")).Get("frozen")->as_bool(), "the Hub is frozen");
  Check(S(Parse(service->Call("pairingCode", CanonicalJson(Routes(service->port())))), "error") == "MOVING", "a frozen Hub makes no pairing code");
  Check(S(Parse(service->Call("command", CanonicalJson(Obj({{"command", Command("d-2", Arr({Create("late", "space", "prof", "j", "meta", Named("Late"))}))}})))), "error") == "MOVING",
        "and takes no command of its own person's");
  const Json checkpoint = Parse(service->Call("moveFreeze"));
  Expect(checkpoint, "the checkpoint is made at the head and the record is signed");

  // The other device's write is refused with the answer clients retry with; its read goes on.
  Expect(phone.core->Command(Command("ph-1", Arr({Create("queued", "space", "prof", "k", "meta", Named("Queued"))}))), "the other device makes a change meanwhile");
  const Json refused = phone.client->Sync();
  Check(!(refused.Get("complete") && refused.Get("complete")->is_bool() && refused.Get("complete")->as_bool()), "its send does not complete: " + CanonicalJson(refused));
  Check(CanonicalJson(Parse(service->Call("tree", "{\"parent\":\"prof\"}"))).find("Queued") == std::string::npos, "and the Hub has not taken it");
  HttpRequest hello;
  hello.method = "GET";
  hello.target = "/v2/hello";
  Check(HttpCall("127.0.0.1", first_port, hello).status == 200, "reads go on");

  // A restart finds it frozen, and writes are still refused.
  service->Stop();
  auto again = MakeService(dir, keychain, &prompts);
  const int second_port = again->Start();
  Check(second_port > 0, "the Hub starts again on the same folder: " + again->last_error());
  phone.port = second_port;
  const Json status = Parse(again->Call("moveStatus"));
  Check(status.Get("frozen")->as_bool() && S(*status.Get("move"), "state") == "frozen" && S(*status.Get("move"), "moveId") == move_id, "it is frozen after the restart: " + CanonicalJson(status));
  Check(S(Parse(again->Call("pairingCode", CanonicalJson(Routes(again->port())))), "error") == "MOVING", "still no pairing code");
  const Json still = phone.client->Sync();
  Check(!(still.Get("complete") && still.Get("complete")->is_bool() && still.Get("complete")->as_bool()), "and the other device still cannot send: " + CanonicalJson(still));
  Check(S(Parse(again->Call("moveAbort", "{\"moveId\":\"" + std::string(36, '0') + "\"}")), "error") == "NO_SUCH_MOVE", "a move that is not this one cannot end it");

  // The host ends the move (a cancel the account service confirmed): the Hub takes writes again, and what was queued goes in once.
  Expect(Parse(again->Call("moveAbort", "{\"moveId\":\"" + move_id + "\"}")), "the host ends the move");
  Check(!Parse(again->Call("moveStatus")).Get("frozen")->as_bool(), "the Hub is whole again");
  Expect(phone.client->Sync(), "the other device sends what it queued");
  Check(CanonicalJson(Parse(again->Call("tree", "{\"parent\":\"prof\"}"))).find("Queued") != std::string::npos, "and it is there, once");
  Expect(Parse(again->Call("pairingCode", CanonicalJson(Routes(again->port())))), "a pairing code can be made again");
}

void RefusalsRatherThanGuesses() {
  g_scenario = "a key that cannot be opened";
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  const base::FilePath dir = temp.GetPath().AppendASCII("Crescent Sync");
  Encryptor keychain = os_crypt_async::GetTestEncryptorForTesting();
  Prompts prompts;
  {
    auto service = MakeService(dir, keychain, &prompts);
    Check(service->Start() > 0, "first run");
  }
  {
    auto service = MakeService(dir, os_crypt_async::GetTestEncryptorForTesting(), &prompts);  // the Keychain gives back a different key
    Check(service->Start() == -1 && service->last_error() == "SECRETS_UNREADABLE", "another OS key is refused as unreadable, not replaced: " + service->last_error());
    Check(!service->running(), "and nothing is listening");
  }
  {
    auto service = MakeService(dir, os_crypt_async::GetTestEncryptorWithoutKeysForTesting(), &prompts);
    Check(service->Start() == -1 && service->last_error() == "SECRETS_UNREADABLE", "an OS that has no key now is refused too: " + service->last_error());
  }
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(dir.AppendASCII("device.sqlite")), "open the device file");
    Check(!Raw(raw, "host.key", "device").empty() && !Raw(raw, "host.dek", "v1").empty() && CountRows(raw, "core.keys") == 1, "the sealed keys and the vault key are still there, untouched");
  }
  {
    auto service = MakeService(dir, keychain, &prompts);
    Check(service->Start() > 0 && S(Parse(service->open_result()), "state") == "opened", "the right OS key still opens it: " + service->last_error());
  }

  g_scenario = "the OS cannot seal";
  base::ScopedTempDir temp2;
  Check(temp2.CreateUniqueTempDir(), "temp dir");
  const base::FilePath fresh = temp2.GetPath().AppendASCII("Crescent Sync");
  {
    auto service = MakeService(fresh, os_crypt_async::GetTestEncryptorWithoutKeysForTesting(), &prompts);
    Check(service->Start() == -1 && service->last_error() == "SECRETS_UNAVAILABLE", "a first run where nothing can be sealed is refused: " + service->last_error());
  }
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(fresh.AppendASCII("device.sqlite")), "open");
    Check(Raw(raw, "host.key", "device").empty() && CountRows(raw, "core.meta") == 0, "no key and no vault were written");
  }
  {
    auto service = MakeService(fresh, keychain, &prompts);
    Check(service->Start() > 0, "and the same directory starts once sealing works: " + service->last_error());
  }

  g_scenario = "a lost device key";
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(fresh.AppendASCII("device.sqlite")), "open");
    const crescent_store* t = raw.table();
    Check(t->begin(t->user) == 0 && t->del(t->user, "host.key", reinterpret_cast<const uint8_t*>("device"), 6) == 0 && t->commit(t->user) == 0, "delete the device key row (a restored backup, a bug)");
  }
  {
    auto service = MakeService(fresh, keychain, &prompts);
    Check(service->Start() == -1 && service->last_error() == "KEY_LOST", "a vault without its key is refused: " + service->last_error());
  }
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(fresh.AppendASCII("device.sqlite")), "open");
    Check(Raw(raw, "host.key", "device").empty(), "no replacement key was written");
  }

  g_scenario = "a lost Hub journal";
  base::ScopedTempDir temp5;
  Check(temp5.CreateUniqueTempDir(), "temp dir");
  const base::FilePath journal_dir = temp5.GetPath().AppendASCII("Crescent Sync");
  {
    auto service = MakeService(journal_dir, keychain, &prompts);
    Check(service->Start() > 0, "first run");
  }
  for (const char* name : {"hub.sqlite", "hub.sqlite-wal", "hub.sqlite-shm"}) {
    base::DeleteFile(journal_dir.AppendASCII(name));
  }
  {
    auto service = MakeService(journal_dir, keychain, &prompts);
    Check(service->Start() == -1 && service->last_error() == "HUB_MISMATCH" && !service->running(), "a device store whose Hub journal is gone is refused, not served: " + service->last_error());
  }

  g_scenario = "a file another process holds";
  base::ScopedTempDir temp3;
  Check(temp3.CreateUniqueTempDir(), "temp dir");
  const base::FilePath held = temp3.GetPath().AppendASCII("Crescent Sync");
  auto first = MakeService(held, keychain, &prompts);
  Check(first->Start() > 0, "first");
  auto second = MakeService(held, keychain, &prompts);
  Check(second->Start() == -1 && second->last_error() == "STORE_UNAVAILABLE", "a second service on the same directory is refused: " + second->last_error());
  Check(first->Call("status").find("\"ok\":true") != std::string::npos, "and the first is unharmed");

  g_scenario = "a port that is taken";
  base::ScopedTempDir temp4;
  Check(temp4.CreateUniqueTempDir(), "temp dir");
  auto taken = MakeService(temp4.GetPath().AppendASCII("Crescent Sync"), keychain, &prompts, first->port());
  Check(taken->Start() == -1 && taken->last_error() == "LISTEN_FAILED", "a port in use is refused: " + taken->last_error());
  Check(!taken->running(), "nothing is left running");
  auto free_port = MakeService(temp4.GetPath().AppendASCII("Crescent Sync"), keychain, &prompts);
  Check(free_port->Start() > 0, "and the same directory starts on a free port: " + free_port->last_error());

  g_scenario = "a bad configuration";
  crescent::SyncHubService no_key(Options(temp4.GetPath().AppendASCII("x"), nullptr));
  Check(no_key.Start() == -1 && no_key.last_error() == "BAD_CONFIG", "no encryptor is a refusal");
  crescent::SyncHubService no_dir(Options(base::FilePath(), keychain));
  Check(no_dir.Start() == -1 && no_dir.last_error() == "BAD_CONFIG", "no directory is a refusal");
}

// A `Crescent Sync/` that holds nothing but the traces of a move to or from Crescent Cloud, and no vault, would refuse every new Hub: it is set aside whole and a new one is founded. A Hub
// with a vault is left where it is, whatever traces it keeps.
// The Keychain that refuses and then allows: what a first run on a Mac does when the person closes macOS's prompt and chooses Try again. A refused Keychain leaves Chromium an Encryptor whose
// key ring holds the provider with no key (not an empty ring: GetTestEncryptorWithoutKeysForTesting is not this). Each start is a new service on the same directory, as Try again makes it.
void KeychainRefusedThenAllowed() {
  using crescent::keychain_testing::AllowedEncryptor;
  using crescent::keychain_testing::RefusedEncryptor;
  g_scenario = "the Keychain refuses, then allows";
  Prompts prompts;
  {
    // A refused ring is what the test calls "refused": it can be asked to open, but not to seal.
    Encryptor refused = RefusedEncryptor();
    Encryptor allowed = AllowedEncryptor();
    Check(refused->IsDecryptionAvailable() && !refused->IsEncryptionAvailable() && !refused->EncryptString("secret").has_value(), "a refused Keychain holds no key to seal with");
    Check(allowed->IsEncryptionAvailable() && allowed->EncryptString("secret").has_value(), "an allowed one does");
    const std::optional<std::vector<uint8_t>> sealed = allowed->EncryptString("secret");
    Check(sealed && AllowedEncryptor()->DecryptData(*sealed) == std::optional<std::string>("secret"), "and the key is the same on another ask of the same Keychain");
    Check(sealed && !refused->DecryptData(*sealed).has_value() && !AllowedEncryptor("other")->DecryptData(*sealed).has_value(), "while the refused one and another Keychain cannot open it");
  }

  // A first run: nothing was started or saved on a refusal, and every try after it is the same, until the Keychain allows.
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  const base::FilePath fresh = temp.GetPath().AppendASCII("Crescent Sync");
  for (int attempt = 1; attempt <= 3; ++attempt) {
    auto service = MakeService(fresh, RefusedEncryptor(), &prompts);
    Check(service->Start() == -1 && service->last_error() == "SECRETS_UNAVAILABLE" && !service->running(), "try " + std::to_string(attempt) + " with the Keychain refused: nothing starts: " + service->last_error());
  }
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(fresh.AppendASCII("device.sqlite")), "open the device file");
    Check(Raw(raw, "host.key", "device").empty() && Raw(raw, "host.dek", "v1").empty() && CountRows(raw, "core.meta") == 0 && CountRows(raw, "core.keys") == 0, "no key, no sealed key and no vault were written by three refusals");
  }
  int port = 0;
  {
    auto service = MakeService(fresh, AllowedEncryptor(), &prompts);
    port = service->Start();
    Check(port > 0 && service->running() && S(Parse(service->open_result()), "state") == "founded", "the first try after the Keychain allowed starts the Hub: " + service->last_error());
    Expect(Parse(service->Call("status")), "and it answers");
  }
  std::string device_key, data_key;
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(fresh.AppendASCII("device.sqlite")), "open");
    device_key = Raw(raw, "host.key", "device");
    data_key = Raw(raw, "host.dek", "v1");
    Check(!device_key.empty() && !data_key.empty(), "the keys are sealed on disk now");
  }

  // The same directory after the person refused the Keychain on a later launch: the Hub is not started, nothing is replaced, and the next allow opens it with the keys it has.
  for (int attempt = 1; attempt <= 3; ++attempt) {
    auto service = MakeService(fresh, RefusedEncryptor(), &prompts);
    Check(service->Start() == -1 && service->last_error() == "SECRETS_UNREADABLE" && !service->running(), "try " + std::to_string(attempt) + " of an existing Hub with the Keychain refused: unreadable, not started: " + service->last_error());
  }
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(fresh.AppendASCII("device.sqlite")), "open");
    Check(Raw(raw, "host.key", "device") == device_key && Raw(raw, "host.dek", "v1") == data_key && CountRows(raw, "core.keys") == 1, "the sealed keys are byte for byte what they were: nothing was replaced");
  }
  {
    auto service = MakeService(fresh, AllowedEncryptor("other"), &prompts);  // a Keychain that holds another key: unreadable as well, and still not replaced
    Check(service->Start() == -1 && service->last_error() == "SECRETS_UNREADABLE", "another Keychain's key is refused too: " + service->last_error());
  }
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(fresh.AppendASCII("device.sqlite")), "open");
    Check(Raw(raw, "host.key", "device") == device_key && Raw(raw, "host.dek", "v1") == data_key, "and nothing was replaced then either");
  }
  {
    auto service = MakeService(fresh, AllowedEncryptor(), &prompts);
    Check(service->Start() > 0 && S(Parse(service->open_result()), "state") == "opened", "the Keychain that allowed it before opens it again: " + service->last_error());
    Expect(Parse(service->Call("status")), "and it answers");
  }

  // The refusal that comes while the Hub is running does not touch it: a Hub that is up stays up (its keys are in memory), and a second start on it is still refused as running.
  {
    auto service = MakeService(fresh, AllowedEncryptor(), &prompts);
    Check(service->Start() > 0, "start again");
    Check(service->Start() == -1, "a running service does not start twice, whatever the Keychain says");
    Expect(Parse(service->Call("status")), "it stays up");
  }
}

void HostedTracesDoNotBlockANewHub() {
  g_scenario = "hosted traces with no vault";
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  const base::FilePath dir = temp.GetPath().AppendASCII("Crescent Sync");
  Check(base::CreateDirectory(dir) && base::WriteFile(dir.AppendASCII("marker"), "kept"), "a folder");
  const auto trace = [&dir] {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(dir.AppendASCII("hub.sqlite")), "open the Hub file");
    const crescent_store* t = raw.table();
    Check(t->begin(t->user) == 0 && t->put(t->user, "hub.hosting", reinterpret_cast<const uint8_t*>("history"), 7, reinterpret_cast<const uint8_t*>("true"), 4) == 0 && t->commit(t->user) == 0,
          "it says the vault was on Crescent Cloud");
  };
  trace();
  Encryptor keychain = os_crypt_async::GetTestEncryptorForTesting();
  Prompts prompts;
  const auto set_aside = [&temp] {
    std::vector<base::FilePath> found;
    base::FileEnumerator folders(temp.GetPath(), /*recursive=*/false, base::FileEnumerator::DIRECTORIES, "Crescent Set Aside Hub *");
    for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) found.push_back(folder);
    return found;
  };
  {
    auto service = MakeService(dir, keychain, &prompts);
    Check(service->Start() > 0 && S(Parse(service->open_result()), "state") == "founded", "a new Hub is founded: " + service->last_error());
  }
  Check(set_aside().size() == 1 && base::PathExists(set_aside()[0].AppendASCII("marker")) && base::PathExists(set_aside()[0].AppendASCII("hub.sqlite")) &&
            !base::PathExists(dir.AppendASCII("marker")),
        "and the old folder is set aside whole, nothing of it deleted");
  trace();
  {
    auto service = MakeService(dir, keychain, &prompts);
    Check(service->Start() > 0 && S(Parse(service->open_result()), "state") == "opened", "a Hub with a vault is opened where it is: " + service->last_error());
  }
  Check(set_aside().size() == 1, "and is not set aside");
}

#if BUILDFLAG(IS_MAC)
// Runs dns-sd for `seconds` and returns what it printed.
std::string DnsSd(const std::vector<std::string>& arguments, int seconds) {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "temp dir");
  const base::FilePath output = dir.GetPath().AppendASCII("out.txt");
  base::File file(output, base::File::FLAG_CREATE_ALWAYS | base::File::FLAG_WRITE);
  base::LaunchOptions options;
  options.fds_to_remap.emplace_back(file.GetPlatformFile(), STDOUT_FILENO);
  options.fds_to_remap.emplace_back(file.GetPlatformFile(), STDERR_FILENO);
  base::CommandLine command(base::FilePath("/usr/bin/dns-sd"));
  for (const std::string& a : arguments) {
    command.AppendArg(a);
  }
  base::Process process = base::LaunchProcess(command, options);
  std::this_thread::sleep_for(std::chrono::seconds(seconds));
  process.Terminate(0, false);
  int code = 0;
  process.WaitForExit(&code);
  std::string text;
  base::ReadFileToString(output, &text);
  return text;
}
#endif

// The routes in a pairing code: `crescent-pair://v2?d=<base64url of the JSON>`.
Json RoutesOf(const std::string& url) {
  const size_t d = url.find("d=");
  if (d == std::string::npos) {
    return Json();
  }
  const Bytes decoded = DecodeBase64Url(url.substr(d + 2));
  const Json body = ParseJson(std::string(decoded.begin(), decoded.end()));
  const Json* routes = body.Get("routes");
  return routes ? *routes : Json();
}

void RoutesAndBonjour() {
  g_scenario = "routes and Bonjour";
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  Encryptor keychain = os_crypt_async::GetTestEncryptorForTesting();
  Prompts prompts;
  const std::string name = "CrescentSvc-" + std::to_string(getpid());
  crescent::SyncHubServiceOptions options = Options(temp.GetPath().AppendASCII("Crescent Sync"), keychain);
  options.lan_hosts = {"10.9.8.7", "192.168.7.6"};
  {
    // without an advertisement: ip routes only, on the port the service listens on
    crescent::SyncHubServiceOptions plain_options = Options(temp.GetPath().AppendASCII("Plain"), keychain);
    plain_options.lan_hosts = {"10.1.2.3"};
    crescent::SyncHubService service(plain_options);
    const int port = service.Start();
    Check(port > 0 && !service.advertising(), "a service with no Bonjour name does not advertise");
    const Json routes = Parse(service.Routes());
    Check(routes.items().size() == 1 && S(routes.items()[0], "k") == "ip" && S(routes.items()[0], "host") == "10.1.2.3" && routes.items()[0].Get("port")->as_int() == port, "its default routes are the ip route only: " + CanonicalJson(routes));
    Expect(Parse(service.Call("confirmKit")), "the Kit is confirmed");
    const Json code = Parse(service.Call("pairingCode", "{}"));
    Expect(code, "a pairing code with no routes named");
    const Json in_code = RoutesOf(S(code, "url"));
    Check(CanonicalJson(in_code) == CanonicalJson(routes), "carries this machine's routes: " + CanonicalJson(in_code));
    const Json named = Parse(service.Call("pairingCode", CanonicalJson(Routes(7))));
    Expect(named, "a pairing code with routes named");
    Check(RoutesOf(S(named, "url")).items().size() == 1 && S(RoutesOf(S(named, "url")).items()[0], "host") == "127.0.0.1", "keeps the routes it was given");
    Check(S(Parse(service.Call("pairingCode", "[1]")), "error") == "BAD_ARGS", "arguments that are not an object are still refused");
  }
  {
    // The routes follow the binding: a service on loopback does not offer the machine's other addresses, which nothing listens on.
    crescent::SyncHubService service(Options(temp.GetPath().AppendASCII("Loopback"), keychain));
    const int port = service.Start();
    const Json routes = Parse(service.Routes());
    Check(port > 0 && routes.items().size() == 1 && S(routes.items()[0], "host") == "127.0.0.1" && routes.items()[0].Get("port")->as_int() == port,
          "a service bound to 127.0.0.1 offers 127.0.0.1 and nothing else: " + CanonicalJson(routes));
  }
  {
    // A machine with more addresses than a pairing code can carry (eight routes): the best ones, and a slot kept for Bonjour.
    crescent::SyncHubServiceOptions many = Options(temp.GetPath().AppendASCII("Many"), keychain);
    for (int i = 1; i <= 12; ++i) {
      many.lan_hosts.push_back("10.0.0." + std::to_string(i));
    }
    crescent::SyncHubService service(many);
    Check(service.Start() > 0, "start with twelve addresses");
    const Json routes = Parse(service.Routes());
    Check(routes.items().size() == 8 && S(routes.items()[0], "host") == "10.0.0.1" && S(routes.items()[7], "host") == "10.0.0.8", "the first eight, best first: " + CanonicalJson(routes));
    Expect(Parse(service.Call("confirmKit")), "the Kit is confirmed");
    const Json code = Parse(service.Call("pairingCode", "{}"));
    Expect(code, "the pairing code is made (a code with more than eight routes is refused)");
    Check(RoutesOf(S(code, "url")).items().size() == 8, "and carries eight");
  }
#if BUILDFLAG(IS_MAC)
  options.bonjour_name = name;
  crescent::SyncHubService service(options);
  const int port = service.Start();
  Check(port > 0, "start with a Bonjour name: " + service.last_error());
  Check(service.advertising(), "the advertisement is started");
  for (int i = 0; i < 200 && !service.bonjour().registered() && service.bonjour().error() == 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  Check(service.bonjour().registered(), "and the responder confirms it (error " + std::to_string(service.bonjour().error()) + ")");
  Expect(Parse(service.Call("confirmKit")), "the Kit is confirmed");
  const Json routes = RoutesOf(S(Parse(service.Call("pairingCode", "{}")), "url"));
  Check(routes.items().size() == 3 && S(routes.items()[0], "host") == "10.9.8.7" && S(routes.items()[1], "host") == "192.168.7.6" && S(routes.items()[2], "k") == "bonjour",
        "the code carries both addresses and a bonjour route: " + CanonicalJson(routes));

  // What is on the air: the service, its port, and a TXT record with a hint, not the vault id.
  const Json status = Parse(service.Call("status"));
  const std::string vault = S(status, "vault"), device = S(status, "device");
  OpenSslCrypto crypto_provider;
  Crypto crypto(crypto_provider.table());
  const Json expected = BonjourTxt(crypto, vault, device);
  const Json txt = *Parse(service.Call("bonjour")).Get("txt");
  Check(CanonicalJson(txt) == CanonicalJson(expected), "the TXT record is the one the core describes: " + CanonicalJson(txt));
  Check(S(txt, "h") == device && !S(txt, "vh").empty() && S(txt, "vh") != vault, "the Hub's device id, and a hint instead of the vault id");
  const std::string resolved = DnsSd({"-L", name, "_crescent-hub._tcp", "local"}, 4);
  Check(resolved.find(":" + std::to_string(port)) != std::string::npos && resolved.find("vh=" + S(txt, "vh")) != std::string::npos && resolved.find("h=" + device) != std::string::npos,
        "dns-sd sees the service on its port with that record: " + resolved);
  Check(resolved.find(vault) == std::string::npos, "and the vault id is nowhere on the air");
  service.Stop();
  Check(!service.advertising(), "stopped: no longer advertising");
#endif
}

void CallsFromManyThreadsAndStop() {
  g_scenario = "calls and stop";
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "temp dir");
  Encryptor keychain = os_crypt_async::GetTestEncryptorForTesting();
  Prompts prompts;
  auto service = MakeService(temp.GetPath().AppendASCII("Crescent Sync"), keychain, &prompts);
  const int port = service->Start();
  Check(port > 0, "start");
  Check(S(Parse(service->Call("command", "not json")), "error") == "BAD_ARGS", "arguments that are not JSON are refused");
  Check(S(Parse(service->Call("command", "[1]")), "error") == "BAD_ARGS", "arguments that are not an object");
  Check(S(Parse(service->Call("nope")), "error") == "UNKNOWN_ACTION", "an unknown action");
  Check(S(Parse(service->Call("approve", "{\"pairingId\":\"none\"}")), "error") != "", "approving nothing is refused");

  std::atomic<int> answered{0}, wrong{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&] {
      for (int i = 0; i < 60; ++i) {
        const std::string answer = service->Call("status");
        if (answer.find("\"ok\":true") != std::string::npos) {
          ++answered;
        } else if (answer.find("NOT_RUNNING") == std::string::npos) {
          ++wrong;
        }
      }
    });
  }
  std::thread http([&] {
    for (int i = 0; i < 60; ++i) {
      HttpRequest hello;
      hello.method = "GET";
      hello.target = "/v2/hello";
      HttpCall("127.0.0.1", port, hello, 3);
    }
  });
  for (std::thread& t : threads) {
    t.join();
  }
  http.join();
  Check(answered == 240 && wrong == 0, "240 calls from 4 threads, with requests arriving, are all answered one at a time (" + std::to_string(answered.load()) + ")");

  // Stop while calls are in flight: every caller returns, with an answer or NOT_RUNNING, and nothing hangs.
  std::atomic<int> returned{0};
  std::vector<std::thread> racers;
  for (int t = 0; t < 4; ++t) {
    racers.emplace_back([&] {
      for (int i = 0; i < 200; ++i) {
        const std::string answer = service->Call("status");
        (void)answer;
      }
      ++returned;
    });
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(15));
  const int64_t start = NowMs();
  // Call after the service object is gone is a lifetime error for the caller, so the race is against Stop, with the object alive.
  std::thread stopper([&] { service->Stop(); });
  stopper.join();
  for (std::thread& t : racers) {
    t.join();
  }
  Check(returned == 4 && NowMs() - start < 5000, "stopping while calls are in flight returns, and the callers return too");
  Check(service->Call("status") == "{\"error\":\"NOT_RUNNING\",\"ok\":false}", "a call after Stop says the service is not running");
  Check(service->Start() > 0, "and the service starts again: " + service->last_error());
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  LinkedFiles();
  FirstRunAndSecretsAtRest();
  PhoneSyncRestartRevoke();
  FrozenHubStaysFrozen();
  RefusalsRatherThanGuesses();
  KeychainRefusedThenAllowed();
  HostedTracesDoNotBlockANewHub();
  RoutesAndBonjour();
  CallsFromManyThreadsAndStop();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
