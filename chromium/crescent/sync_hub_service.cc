// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_hub_service.h"

#include <stdlib.h>

#include <optional>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "base/strings/string_number_conversions.h"
#include "base/memory/raw_ptr.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/strings/stringprintf.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/hub_move_policy.h"
#include "crescent/private_folder.h"
#include "crescent/sync_blob_store.h"
#include "crescent/sync_dns_sd.h"
#include "crescent/sync_hub_keys.h"
#include "crescent/sync_network.h"
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/sync/core.h>
#include <native/core/sync/desktop.h>
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {
namespace {

constexpr const auto& kKeySpace = kHubKeySpace;  // the device's private key, sealed, in the device store (sync_hub_keys.h)
constexpr const auto& kKeyName = kHubKeyName;
constexpr char kNotRunning[] = "{\"error\":\"NOT_RUNNING\",\"ok\":false}";

// The spaces that are sealed: the core's that hold secrets (sync::kSecretSpaces) and this service's own (the device key).
std::vector<std::string> SealedSpaces() { return HubSealedSpaces(); }
// The ones earlier builds wrote in the clear: sealed at the first start that finds them so.
const char* const kSealedSince[] = {"core.state", "core.pending"};

bool ReadOk(const std::string& json, std::string* error) {
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!parsed) {
    *error = "INTERNAL";
    return false;
  }
  if (parsed->FindBool("ok").value_or(false)) {
    return true;
  }
  const std::string* code = parsed->FindString("error");
  *error = code ? *code : "INTERNAL";
  return false;
}

// Whether the device store holds anything of a vault: then a missing device key is a lost key, not a new device.
bool HoldsVaultState(const crescent_store* store) {
  bool found = false;
  store->scan(store->user, "core.meta", reinterpret_cast<const uint8_t*>(""), 0,
              [](void* ctx, const uint8_t*, size_t, const uint8_t*, size_t) {
                *static_cast<bool*>(ctx) = true;
                return 1;  // one is enough
              },
              &found);
  return found;
}

// Whether the device store holds any of the rows of a vault, the ones the core looks at before it founds one.
bool HoldsDeviceRows(const crescent_store* store) {
  bool found = false;
  for (const char* space : {"core.keys", "core.state", "core.chain", "core.ids", "core.pending", "core.pairings", "core.snapshot"}) {
    store->scan(store->user, space, reinterpret_cast<const uint8_t*>(""), 0,
                [](void* ctx, const uint8_t*, size_t, const uint8_t*, size_t) {
                  *static_cast<bool*>(ctx) = true;
                  return 1;  // one is enough
                },
                &found);
  }
  return found;
}

// A Hub folder that holds the traces of a move to or from Crescent Cloud and no vault would refuse every new Hub. It is set aside whole, never deleted, before one is founded. When anything
// here cannot be read the folder is left where it is, and the start says what is wrong with it. False when it should have been set aside and could not be (a file in it is held open).
bool SetAsideHistoryOnlyHub(const base::FilePath& directory) {
  const base::FilePath hub = directory.AppendASCII("hub.sqlite"), device = directory.AppendASCII("device.sqlite");
  if (!base::PathExists(hub)) return true;
  {
    SyncSqliteStore hub_file, device_file;
    sync::providers::OpenSslCrypto crypto;
    if (!hub_file.Open(hub) || !device_file.Open(device)) return true;
    const std::optional<base::DictValue> facts =
        base::JSONReader::ReadDict(sync::CanonicalJson(sync::DesktopHub::HostedHistoryOf(crypto.table(), hub_file.table())), base::JSON_PARSE_RFC);
    if (!facts || !facts->FindBool("ok").value_or(false)) return true;
    if (!hub_move::SetAsideBeforeFounding(facts->FindBool("hubVault").value_or(true), facts->FindBool("hosting").value_or(false), facts->FindBool("hosted").value_or(false),
                                          HoldsDeviceRows(device_file.table()))) {
      return true;
    }
  }
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  const std::string stamp = base::StringPrintf("%04d%02d%02d-%02d%02d%02d", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
  const std::string name = hub_move::SetAsideHubFolder(stamp);
  base::FilePath to = directory.DirName().AppendASCII(name);
  for (int n = 2; base::PathExists(to) && n < 100; ++n) to = directory.DirName().AppendASCII(name + "-" + base::NumberToString(n));
  return !base::PathExists(to) && RenameFolder(directory, to);
}

}  // namespace

bool PrepareHubFolder(const base::FilePath& directory) {
  // Closed before anything in it is opened: opening a database writes beside it and takes in a journal it finds there, which in a folder that others can write to
  // may be theirs. A folder they could get into is replaced here (crescent/private_folder.h).
  if (!MakePrivateFolder(directory, /*mode_required=*/false)) return false;
  if (!SetAsideHistoryOnlyHub(directory)) return false;
  // The one that will be used, which is a new one after a set-aside.
  return MakePrivateFolder(directory, /*mode_required=*/false);
}

HubLoan::HubLoan() = default;
HubLoan::~HubLoan() = default;

bool HubLoan::Use(base::FunctionRef<void(const LentHub&)> use) {
  if (stopping()) return false;
  base::AutoLock lent(lent_);
  if (stopping() || !parts_) return false;
  base::AutoLock core(core_);
  use(*parts_);
  return true;
}

void HubLoan::Without(base::FunctionRef<void()> wait) NO_THREAD_SAFETY_ANALYSIS {
  core_.Release();
  wait();
  core_.Acquire();
}

void HubLoan::Lend(LentHub parts) {
  base::AutoLock lent(lent_);
  parts_ = std::move(parts);
}

void HubLoan::Retire() {
  stopping_ = true;
}

void HubLoan::Close() {
  stopping_ = true;
  base::AutoLock lent(lent_);
  parts_.reset();
}

// What a Call needs, shared with it: it keeps the task runner alive after the thread stops (a post to a stopped thread is refused, not a crash), and the core pointer is
// only used by a task that runs on that thread, so before the thread is joined.
class SyncHubService::Link : public base::RefCountedThreadSafe<Link> {
 public:
  Link(scoped_refptr<base::SingleThreadTaskRunner> runner, sync::DesktopHub* hub, State* state, int port, scoped_refptr<SyncBonjour::Status> bonjour)
      : runner_(std::move(runner)), hub_(hub), state_(state), port_(port), bonjour_(std::move(bonjour)) {}
  base::SingleThreadTaskRunner* runner() const { return runner_.get(); }
  sync::DesktopHub* hub() const { return hub_; }
  // The service's files, for what only its thread may do to them (truncating their logs). Cleared with the hub.
  State* state() const { return state_; }
  // What a pairing code's routes are made from: the port the service listens on (fixed while it runs) and what the Bonjour responder says now (null: no advertisement).
  int port() const { return port_; }
  const scoped_refptr<SyncBonjour::Status>& bonjour() const { return bonjour_; }
  // Called after the thread is joined and before the core is destroyed: a Link that outlives the core (a Call that copied it and was descheduled) must not hold a pointer to
  // freed memory. Only tasks on the joined thread read hub(), so nothing races with this.
  void ClearHub() {
    hub_ = nullptr;
    state_ = nullptr;
  }

 private:
  friend class base::RefCountedThreadSafe<Link>;
  ~Link() = default;
  scoped_refptr<base::SingleThreadTaskRunner> runner_;
  raw_ptr<sync::DesktopHub> hub_;
  RAW_PTR_EXCLUSION State* state_;
  const int port_;
  const scoped_refptr<SyncBonjour::Status> bonjour_;
};

// Everything the service owns that the core touches, so it is created and destroyed together, in order.
struct SyncHubService::State {
  SyncSqliteStore device_file;
  SyncSqliteStore hub_file;
  std::unique_ptr<SyncSealedStore> device_sealed;
  sync::providers::OpenSslCrypto crypto;
  std::unique_ptr<SyncBlobStore> blobs;  // only for a Hub that has a files folder (one that came back from Crescent Cloud)
  std::unique_ptr<sync::DesktopHub> hub;
  sync::Bytes scalar;
  const scoped_refptr<HubLoan> loan = base::MakeRefCounted<HubLoan>();
};

SyncHubService::SyncHubService(SyncHubServiceOptions options, EventSink events) : options_(std::move(options)), events_(std::move(events)) {}

SyncHubService::~SyncHubService() {
  Stop();
}

bool SyncHubService::Fail(const std::string& code) {
  last_error_ = code;
  host_.reset();
  state_.reset();
  return false;
}

bool SyncHubService::OpenVault(bool existing_only) {
  if (host_ || state_) {
    return false;
  }
  last_error_.clear();
  open_result_.clear();
  if (!options_.encryptor || options_.directory.empty()) {
    Fail("BAD_CONFIG");
    return false;
  }
  if (existing_only && (!base::PathExists(options_.directory.AppendASCII("device.sqlite")) ||
                        !base::PathExists(options_.directory.AppendASCII("hub.sqlite")))) {
    return Fail("STORE_UNAVAILABLE");
  }
  if (!(existing_only ? MakePrivateFolder(options_.directory, /*mode_required=*/false) : PrepareHubFolder(options_.directory))) {
    return Fail("STORE_UNAVAILABLE");
  }
  state_ = std::make_unique<State>();

  if (!state_->device_file.Open(options_.directory.AppendASCII("device.sqlite")) || !state_->hub_file.Open(options_.directory.AppendASCII("hub.sqlite"))) {
    Fail("STORE_UNAVAILABLE");
    return false;
  }
  if (existing_only && !HoldsVaultState(state_->device_file.table())) return Fail("STORE_UNAVAILABLE");
  state_->device_sealed = std::make_unique<SyncSealedStore>(state_->device_file.table(), state_->crypto.table(), options_.encryptor, SealedSpaces());
  const crescent_store* sealed = state_->device_sealed->table();

  // The device key: read, or made once for a new device. It is never made for a vault that exists, and never written over.
  sync::Bytes scalar;
  {
    crescent_buffer stored = {};
    if (sealed->get(sealed->user, kKeySpace, reinterpret_cast<const uint8_t*>(kKeyName), sizeof(kKeyName) - 1, &stored) != 0) {
      Fail("SECRETS_UNREADABLE");
      return false;
    }
    if (stored.data) {
      const std::string hex(reinterpret_cast<const char*>(stored.data), stored.size);
      free(stored.data);
      std::vector<uint8_t> bytes;
      if (!base::HexStringToBytes(hex, &bytes)) {
        Fail("SECRETS_UNREADABLE");
        return false;
      }
      scalar.assign(bytes.begin(), bytes.end());
    } else {
      if (HoldsVaultState(state_->device_file.table())) {
        Fail("KEY_LOST");
        return false;
      }
      const crescent_crypto* crypto = state_->crypto.table();
      scalar.assign(32, 0);
      bool made = false;
      for (int attempt = 0; attempt < 16 && !made; ++attempt) {
        made = crypto->random_bytes(crypto->user, scalar.data(), scalar.size()) == 0 && sync::DesktopHub::ValidScalar(scalar);
      }
      if (!made) {
        Fail("INTERNAL");
        return false;
      }
      const std::string hex = base::HexEncode(scalar);
      const uint8_t* name = reinterpret_cast<const uint8_t*>(kKeyName);
      if (sealed->begin(sealed->user) != 0 ||
          sealed->put(sealed->user, kKeySpace, name, sizeof(kKeyName) - 1, reinterpret_cast<const uint8_t*>(hex.data()), hex.size()) != 0 ||
          sealed->commit(sealed->user) != 0) {
        sealed->rollback(sealed->user);
        Fail("SECRETS_UNAVAILABLE");
        return false;
      }
    }
  }

  // Before the core reads them.
  if (!state_->device_sealed->SealExisting(std::vector<std::string>(std::begin(kSealedSince), std::end(kSealedSince)))) {
    Fail("SECRETS_UNAVAILABLE");
    return false;
  }

  sync::DesktopHub::Config config;
  config.crypto = state_->crypto.table();
  config.device_store = sealed;
  config.hub_store = state_->hub_file.table();
  const base::FilePath files = options_.directory.AppendASCII(SyncBlobStore::kFolder);
  if (base::DirectoryExists(files)) {
    state_->blobs = std::make_unique<SyncBlobStore>(files);
    config.blobs = state_->blobs.get();
  }
  config.software = options_.software;
  config.hands_over = options_.hands_over;
  config.now = options_.now;
  EventSink sink = events_;
  config.events = sync::DesktopHub::TextEvents(
      [sink](const std::string& kind, const std::string& json) {
        if (sink) {
          sink(kind, json);
        }
      },
      [sink](const std::string& line) {
        if (sink) {
          sink("log", line);
        }
      },
      options_.device_label);
  config.events.listening_endpoints = [this]() { return ListeningEndpoints(); };
  state_->hub = std::make_unique<sync::DesktopHub>(std::move(config));
  state_->scalar = scalar;
  open_result_ = state_->hub->OpenText(scalar);
  std::string error;
  if (!ReadOk(open_result_, &error)) {
    open_result_.clear();
    Fail(error);
    return false;
  }

  return true;
}

std::string SyncHubService::InspectExistingStatus() {
  if (!OpenVault(/*existing_only=*/true)) return kNotRunning;
  auto status = state_->hub->CallText("status", "{}");
  state_.reset();
  return status;
}

bool SyncHubService::OpenForMove() {
  if (!OpenVault(/*existing_only=*/true)) return false;
  offline_ = true;
  LendOpened();
  return true;
}

void SyncHubService::LendOpened() {
  state_->loan->Lend(LentHub{.hub = state_->hub.get(),
                             .crypto = state_->crypto.table(),
                             .device_store = state_->device_sealed->table(),
                             .hub_store = state_->hub_file.table(),
                             .blobs = state_->blobs.get(),
                             .scalar = state_->scalar});
}

int SyncHubService::Start() {
  if (!OpenVault(/*existing_only=*/false)) return -1;
  sync::DesktopHub* hub = state_->hub.get();
  SyncHttpLimits limits = options_.limits;
  if (options_.local_peers_only && !limits.peer_filter) {
    limits.peer_filter = &IsLocalNetworkAddress;
  }
  HubLoan* loan = state_->loan.get();  // outlives the listener, which is joined before the state goes
  host_ = std::make_unique<SyncHttpHost>(
      [hub, loan](const sync::HttpRequest& request, bool continuation) {
        base::AutoLock core(loan->core());
        return hub->Handle(request, continuation);
      },
      [](const std::string&, const std::string& target) { return sync::RequestBodyLimit(target); }, limits);
  // The one place the Hub starts listening. On Windows, a first listener on any address but 127.0.0.1 makes Windows Firewall ask the person, so this must be reached from their turning the Hub on; a resume at
  // launch reaches it too, and a Windows Hub that ships needs its firewall rule in place by then.
  const int port = host_->Start(options_.bind_address, options_.port);
  if (port < 0) {
    open_result_.clear();
    Fail("LISTEN_FAILED");
    return -1;
  }
  serving_port_ = port;
  {
    base::AutoLock lock(link_lock_);
    link_ = base::MakeRefCounted<Link>(host_->task_runner(), hub, state_.get(), port, nullptr);
  }
  if (!options_.bonjour_name.empty()) {
    // Bonjour is how a paired phone finds this machine after its address changes; pairing itself works without it, so a refusal is not a failure of the service.
    std::optional<base::DictValue> answer = base::JSONReader::ReadDict(Call("bonjour"), base::JSON_PARSE_RFC);
    const base::DictValue* txt = answer ? answer->FindDict("txt") : nullptr;
    if (txt) {
      SyncBonjour::Txt entries;
      for (const auto item : *txt) {
        if (item.second.is_string()) {
          entries.emplace_back(item.first, item.second.GetString());
        } else if (item.second.is_int()) {
          entries.emplace_back(item.first, base::NumberToString(item.second.GetInt()));
        }
      }
      std::string name = options_.bonjour_name;
      if (!options_.bonjour_computer.empty()) {
        const std::string* hub_device = txt->FindString("h");
        name = DnsSdName(name, options_.bonjour_computer, hub_device ? DnsSdTag(*hub_device) : std::string());
      }
      bonjour_.Start(name, port, entries);
    }
  }
  if (bonjour_.running()) {
    base::AutoLock lock(link_lock_);  // from here on pairing codes carry the bonjour route
    link_ = base::MakeRefCounted<Link>(host_->task_runner(), hub, state_.get(), port, bonjour_.status());
  }
  LendOpened();
  return port;
}

scoped_refptr<HubLoan> SyncHubService::Loan() const {
  return state_ && (host_ || offline_) ? state_->loan : nullptr;
}

void SyncHubService::RetryBonjour() {
  if (!host_ || !state_ || !state_->hub || !bonjour_.Retry()) return;
  base::AutoLock lock(link_lock_);  // (pairing codes read the new request's answer)
  link_ = base::MakeRefCounted<Link>(host_->task_runner(), state_->hub.get(), state_.get(), serving_port_, bonjour_.status());
}

void SyncHubService::Stop() {
  serving_port_ = -1;
  offline_ = false;
  bonjour_.Stop();  // first: the service is off the network before it stops answering
  if (state_) state_->loan->Retire();  // a move that borrowed the Hub gives it back
  scoped_refptr<Link> retiring;
  {
    base::AutoLock lock(link_lock_);
    retiring = std::move(link_);  // no new Call can start; one that has begun finds the thread stopping and is answered NOT_RUNNING
  }
  host_.reset();   // joins the thread: nothing touches the core after this
  if (retiring) {
    retiring->ClearHub();  // copies of the Link that Calls still hold no longer point at the core
  }
  if (state_) state_->loan->Close();
  state_.reset();  // the core, then the sealed store, then the files
}

namespace {

// The most routes a pairing code can carry (SPEC 10.2 and ParseQr): a slot is kept for the bonjour route when it is offered.
constexpr size_t kMaxRoutes = 8;

}  // namespace

std::string SyncHubService::RoutesJson(int port, const SyncBonjour::Status* bonjour) const {
  base::ListValue routes;
  // The addresses a phone can reach are the ones the listener is on: this machine's own when it listens on every interface, the one it was given otherwise. Whoever sets
  // lan_hosts knows better (a name for the machine, a tunnel's address) and is believed.
  std::vector<std::string> hosts = !options_.lan_hosts.empty() ? options_.lan_hosts : options_.bind_address == "0.0.0.0" ? LanHosts() : std::vector<std::string>{options_.bind_address};
  // The bonjour route is offered while the responder says the service is registered: not before it confirms, not after it refuses or goes away.
  const bool advertising = bonjour && bonjour->registered();
  const size_t room = advertising ? kMaxRoutes - 1 : kMaxRoutes;
  if (hosts.size() > room) {
    hosts.resize(room);  // the best ones: the lists are ordered best first
  }
  for (const std::string& host : hosts) {
    routes.Append(base::DictValue().Set("k", "ip").Set("host", host).Set("port", port));
  }
  if (advertising) {
    routes.Append(base::DictValue().Set("k", "bonjour"));
  }
  return base::WriteJson(routes).value_or("[]");
}

std::vector<std::string> SyncHubService::ListeningEndpoints() const {
  const int port = serving_port_.load();
  if (port < 1) return {};
  // Not what a pairing code offers (`lan_hosts`: a name for the machine, a tunnel's address) and not the host this service started with: what this machine's Wi-Fi and Ethernet ports have now, of the
  // addresses the listener is bound to (SPEC 10.7).
  const std::vector<std::string> hosts = LocateHosts(options_.bind_address);
  std::vector<std::string> endpoints;
  for (const std::string& host : hosts) endpoints.push_back(host + ":" + base::NumberToString(port));
  return endpoints;
}

std::string SyncHubService::Routes() const {
  return RoutesJson(port(), bonjour_.status().get());
}

std::string SyncHubService::Call(const std::string& action, const std::string& args_json) {
  return CallWithLink(GetLink(), action, args_json);
}

scoped_refptr<SyncHubService::Link> SyncHubService::GetLink() {
  base::AutoLock lock(link_lock_);
  return link_;
}

std::string SyncHubService::CallWithLink(scoped_refptr<Link> link, const std::string& action, const std::string& args_json) {
  if (!link) {
    return kNotRunning;
  }
  if (action == "pairingCode") {
    // A caller that does not name the routes gets this machine's, made from what the Link holds, not from members Stop may be resetting.
    std::optional<base::DictValue> args = base::JSONReader::ReadDict(args_json.empty() ? "{}" : args_json, base::JSON_PARSE_RFC);
    if (args && !args->FindList("routes")) {
      std::optional<base::ListValue> routes = base::JSONReader::ReadList(RoutesJson(link->port(), link->bonjour().get()), base::JSON_PARSE_RFC);
      if (!routes || routes->empty()) {
        return "{\"error\":\"NO_ROUTE\",\"message\":\"this machine has no local-network address to put in a pairing code\",\"ok\":false}";
      }
      args->Set("routes", std::move(*routes));
      return CallResolved(link, action, base::WriteJson(*args).value_or("{}"));
    }
  }
  return CallResolved(link, action, args_json);
}

std::string SyncHubService::CallResolved(scoped_refptr<Link> link, const std::string& action, const std::string& args_json) {
  DCHECK(!link->runner()->BelongsToCurrentThread()) << "an event callback must not call the service: post to your own sequence";
  struct Waiter {
    base::WaitableEvent done;
    std::string answer = kNotRunning;  // what the caller gets if the task is dropped because the thread stopped first
  };
  auto waiter = std::make_unique<Waiter>();
  Waiter* raw = waiter.get();
  // The closure signals when it is destroyed as well as when it has run: a task dropped by a thread that is stopping, or refused by one that has stopped, still lets the
  // caller go.
  base::ScopedClosureRunner signal(base::BindOnce([](Waiter* w) { w->done.Signal(); }, raw));
  link->runner()->PostTask(FROM_HERE, base::BindOnce(
                                          [](scoped_refptr<Link> link, std::string action, std::string args, Waiter* w, base::ScopedClosureRunner signal) {
                                            State* state = link->state();
                                            sync::DesktopHub* hub = link->hub();
                                            if (!state || !hub) return;
                                            base::AutoLock core(state->loan->core());
                                            if (action == "truncateLogs") {
                                              // Not the core's: the files' own, on the thread that uses them (after a purge: docs/plans/profile-delete-and-snooze-integration.md, step 5).
                                              const bool device_log = state->device_file.TruncateLog();
                                              const bool hub_log = state->hub_file.TruncateLog();
                                              w->answer = device_log && hub_log ? "{\"ok\":true}" : "{\"error\":\"TRUNCATE_FAILED\",\"ok\":false}";
                                            } else {
                                              w->answer = hub->CallText(action, args);
                                            }
                                          },
                                          link, action, args_json, raw, std::move(signal)));
  raw->done.Wait();  // the caller's thread must be one that may block (the header says so)
  return raw->answer;
}

}  // namespace crescent
