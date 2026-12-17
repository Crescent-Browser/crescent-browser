// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hosted_move_worker.h"

#include <CoreFoundation/CoreFoundation.h>

#include <utility>
#include <vector>

#include "base/apple/scoped_cftyperef.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/functional/function_ref.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_number_conversions.h"
#include "base/synchronization/waitable_event.h"
#include "base/time/time.h"
#include "crescent/hub_move_policy.h"
#include "crescent/sync_blob_store.h"
#include "crescent/sync_hub_keys.h"
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/sync/hosting_move.h>
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent::hosted_move {
namespace {

constexpr char kMovePath[] = "/api/hosted-hub/move";
constexpr char kReceiptsPath[] = "/api/hosted-hub/handover?after=";
constexpr char kSetupPath[] = "/api/hub-setup";
constexpr char kRecordFile[] = "record.sqlite";
constexpr char kHubFile[] = "hub.sqlite";
constexpr char kDeviceFile[] = "device.sqlite";
constexpr char kStoreMark[] = "move-store";  // says what the staged Hub folder was made from; written last
constexpr base::TimeDelta kAccountsWait = base::Seconds(60);
constexpr base::TimeDelta kRequestBudget = base::Minutes(2);  // one signed request, a file of 12 MiB at most
constexpr base::TimeDelta kReplicaBudget = base::Minutes(5);  // the replica's own requests in one step
constexpr int kReceiptPages = 256;                            // 8 receipts each

const sync::Json& At(const sync::Json& object, const char* key) {
  static const sync::Json missing;
  const sync::Json* value = object.Get(key);
  return value ? *value : missing;
}
std::string Str(const sync::Json& object, const char* key) {
  const sync::Json& value = At(object, key);
  return value.is_string() ? value.as_string() : std::string();
}
int64_t Int(const sync::Json& object, const char* key) {
  const sync::Json& value = At(object, key);
  return value.is_int() ? value.as_int() : 0;
}
bool True(const sync::Json& object, const char* key) {
  const sync::Json& value = At(object, key);
  return value.is_bool() && value.as_bool();
}
// An answer's body as an object, an empty one when it is none.
sync::Json ObjectOf(const std::string& text) {
  try {
    sync::Json value = sync::ParseJson(text);
    if (value.is_object()) return value;
  } catch (const sync::ProtocolError&) {
  }
  return sync::Json::MakeObject();
}

bool MakeOwnerOnly(const base::FilePath& folder) {
  return base::CreateDirectory(folder) && base::SetPosixFilePermissions(folder, base::FILE_PERMISSION_USER_MASK);
}

// The staged Hub folder, made from `from` (the Hub this computer was; only copied) or empty when `from` is. The same one again when it was made the same way.
bool PrepareHomeFolder(const base::FilePath& folder, const base::FilePath& from) {
  const base::FilePath mark = folder.AppendASCII(kStoreMark);
  const std::string want = from.empty() ? "new" : "kept";
  std::string have;
  if (base::ReadFileToString(mark, &have) && have == want) return true;
  if (!base::DeletePathRecursively(folder) || !MakeOwnerOnly(folder)) return false;
  const base::FilePath files = folder.AppendASCII(SyncBlobStore::kFolder);
  if (!from.empty()) {
    if (!base::CopyFile(from.AppendASCII(kHubFile), folder.AppendASCII(kHubFile))) return false;
    const base::FilePath log = from.AppendASCII(std::string(kHubFile) + "-wal");
    if (base::PathExists(log) && !base::CopyFile(log, folder.AppendASCII(std::string(kHubFile) + "-wal"))) return false;
    const base::FilePath kept = from.AppendASCII(SyncBlobStore::kFolder);
    if (base::DirectoryExists(kept) && !base::CopyDirectory(kept, files, /*recursive=*/true)) return false;
  }
  return MakeOwnerOnly(files) && base::ImportantFileWriter::WriteFileAtomically(mark, want);
}

struct Waiter : base::RefCountedThreadSafe<Waiter> {
  base::WaitableEvent done;
  int status = 0;
  std::string body;

 private:
  friend class base::RefCountedThreadSafe<Waiter>;
  ~Waiter() = default;
};

// Free space for something the person wants kept, from what macOS says about the volume. -1: the volume does not say.
int64_t VolumeFreeBytes(const base::FilePath& path) {
  const std::string& text = path.value();
  base::apple::ScopedCFTypeRef<CFURLRef> url(CFURLCreateFromFileSystemRepresentation(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(text.data()), static_cast<CFIndex>(text.size()), true));
  if (!url) return -1;
  const auto figure = [&url](CFStringRef key) -> int64_t {
    CFNumberRef number = nullptr;
    if (!CFURLCopyResourcePropertyForKey(url.get(), key, &number, nullptr) || !number) return -1;
    base::apple::ScopedCFTypeRef<CFNumberRef> owned(number);
    int64_t bytes = -1;
    return CFNumberGetValue(owned.get(), kCFNumberSInt64Type, &bytes) ? bytes : -1;
  };
  return FreeBytes(figure(kCFURLVolumeAvailableCapacityForImportantUsageKey), figure(kCFURLVolumeAvailableCapacityKey));
}

}  // namespace

struct Worker::Impl : sync::HostingMoveHost {
  // A sealed store of this Worker's own, open.
  struct SealedFolder {
    std::string move_id;
    SyncSqliteStore file;
    sync::providers::OpenSslCrypto crypto;
    std::unique_ptr<SyncSealedStore> sealed;
  };
  // The Hub store a move home receives into, open.
  struct HomeFolder {
    std::string move_id;
    bool kept = false;
    SyncSqliteStore file;
    std::unique_ptr<SyncBlobStore> blobs;
  };
  struct Reply {
    int status = 0;
    std::string body;
  };

  const Config config;
  // The order is the order of destruction, backwards: the driver goes first.
  std::unique_ptr<SyncSqliteStore> record;
  std::unique_ptr<sync::providers::OpenSslCrypto> crypto;  // the driver's while no Hub or replica is lent
  std::unique_ptr<SyncHubService> retired;
  std::unique_ptr<SyncReplicaService> own_replica;
  std::unique_ptr<SealedFolder> staging;  // the replica an upload makes
  std::unique_ptr<SealedFolder> device;   // the new Hub's device rows
  std::unique_ptr<HomeFolder> home;
  std::vector<std::unique_ptr<HomeFolder>> old_homes;  // closed, and kept so that no later store has the address of one of them (the driver tells them apart by it)
  scoped_refptr<HubLoan> driver_loan;                  // kept for the same reason
  std::string driver_key;
  std::unique_ptr<sync::HostingMove> driver;

  // Set for the length of one Run.
  raw_ptr<const StepInput> input = nullptr;
  raw_ptr<const LentHub> hub = nullptr;
  raw_ptr<const LentReplica> replica = nullptr;
  raw_ptr<HubLoan> lent = nullptr;
  std::vector<std::pair<std::string, std::string>> links;

  explicit Impl(Config c) : config(std::move(c)) {}
  ~Impl() override = default;

  bool OpenRecord() {
    if (record) return true;
    const base::FilePath folder = config.user_data.AppendASCII(kRecordFolder);
    auto opened = std::make_unique<SyncSqliteStore>();
    if (!MakeOwnerOnly(folder) || !opened->Open(folder.AppendASCII(kRecordFile))) return false;
    record = std::move(opened);
    return true;
  }

  // ---- the driver ----
  // Makes the driver for this input and the owner of the keys, unless it is that one already. `source` names the owner.
  void Drive(const std::string& source, const crescent_crypto* keys) {
    const std::string realm = input->network ? input->network->realm() : std::string();
    const std::string key = input->account + "\n" + input->installation + "\n" + realm + "\n" + source;
    if (driver && key == driver_key) return;
    driver.reset();
    driver_key = key;
    sync::HostingMove::Config made;
    made.crypto = keys;
    made.store = record->table();
    made.realm = realm;
    made.account = input->account;
    made.installation = input->account.empty() ? std::string() : input->installation;
    made.service = [this](const sync::HttpRequest& request) { return Send(request); };
    made.now = [] { return base::Time::Now().InMillisecondsSinceUnixEpoch(); };
    made.free_bytes = [this] { return VolumeFreeBytes(config.user_data); };
    made.host = this;
    driver = std::make_unique<sync::HostingMove>(std::move(made));
  }
  // Without a Hub or a replica the driver still answers, and waits.
  void DriveAlone() {
    if (!crypto) crypto = std::make_unique<sync::providers::OpenSslCrypto>();
    Drive("none", crypto->table());
  }

  // A move that is over and was never dismissed makes way for the next.
  void ClearOverMove() {
    if (Over(Str(driver->Status(), "state"))) driver->Clear();
  }

  void Command(StepOutput* out) {
    sync::Json answer;
    switch (input->command) {
      case StepInput::Command::kStatus: answer = driver->Status(); break;
      case StepInput::Command::kStep: answer = driver->Step(); break;
      case StepInput::Command::kStartUpload:
        ClearOverMove();
        answer = driver->Start("upload", 0);
        break;
      case StepInput::Command::kStartHome:
        ClearOverMove();
        answer = driver->Start("home", input->choice_version);
        break;
      case StepInput::Command::kCancel: answer = driver->Cancel(); break;
      case StepInput::Command::kRetry: answer = driver->Retry(); break;
      case StepInput::Command::kKitSaved: answer = driver->KitSaved(); break;
      case StepInput::Command::kClear: answer = driver->Clear(); break;
    }
    if (!True(answer, "ok")) {
      out->refused = Str(answer, "error");
      answer = driver->Status();
      if (!True(answer, "ok")) return;
    }
    out->ok = true;
    Answer& a = out->answer;
    a.state = Str(answer, "state");
    a.direction = Str(answer, "direction");
    a.problem = Str(answer, "problem");
    a.move_id = Str(answer, "moveId");
    a.applied = True(answer, "applied");
    a.can_cancel = True(answer, "canCancel");
    a.next_delay_ms = Int(answer, "nextDelayMs");
    const sync::Json& progress = At(answer, "progress");
    a.files_done = Int(At(progress, "files"), "done");
    a.files_total = Int(At(progress, "files"), "total");
    a.bytes_done = Int(At(progress, "bytes"), "done");
    a.bytes_total = Int(At(progress, "bytes"), "total");
    a.need_bytes = Int(answer, "needBytes");
    a.free_bytes = At(answer, "freeBytes").is_int() ? Int(answer, "freeBytes") : -1;
    out->kit_code = Str(At(answer, "kit"), "code");
    out->kit_file = Str(At(answer, "kit"), "file");
  }

  // The staged folders of a move that ended where it began hold only copies.
  void DropCopies(const Answer& a) {
    if (!Over(a.state) || a.applied || a.move_id.empty() || input->role_taken) return;
    staging.reset();
    device.reset();
    CloseHome();
    base::DeletePathRecursively(config.user_data.AppendASCII(hub_move::StagedClientFolder(a.move_id) + ".partial"));
    base::DeletePathRecursively(config.user_data.AppendASCII(hub_move::StagedHubFolder(a.move_id)));
  }

  static bool Fenced(sync::DesktopHub* serving) {
    const sync::Json answer = serving->Call("hostingStatus", sync::Json());
    const std::string phase = Str(At(answer, "state"), "phase");
    return phase == "frozen" || phase == "moved";
  }

  void RunUpload(StepOutput* out) {
    scoped_refptr<HubLoan> loan;
    if (input->retired_hub.empty()) {
      if (retired) {
        driver.reset();
        retired.reset();
      }
      loan = input->loan;
    } else {
      // A Hub that serves now is another one: this move's is the one that was set aside.
      if (!retired) {
        SyncHubServiceOptions options;
        options.directory = input->retired_hub;
        options.encryptor = input->encryptor;
        auto opened = std::make_unique<SyncHubService>(std::move(options));
        if (opened->OpenForMove()) retired = std::move(opened);
      }
      if (retired) loan = retired->Loan();
    }
    if (loan) {
      const bool used = loan->Use([&](const LentHub& parts) {
        hub = &parts;
        lent = loan.get();
        Drive("hub " + base::NumberToString(reinterpret_cast<uintptr_t>(loan.get())), parts.crypto);
        driver_loan = loan;
        Command(out);
        out->hub_fenced = Fenced(parts.hub);
        hub = nullptr;
        lent = nullptr;
      });
      if (used) return;
    }
    DriveAlone();
    Command(out);
  }

  // The replica of `input->client_folder`: the shared one when the host holds it, else this Worker's own, opened when first lent.
  SyncReplicaService* ReplicaOf(SyncReplicaService* shared) {
    if (shared) {
      DropOwnReplica(shared->directory());
      return shared;
    }
    if (input->client_folder.empty()) return nullptr;
    if (!own_replica || own_replica->directory() != input->client_folder) {
      driver.reset();
      own_replica = std::make_unique<SyncReplicaService>(input->client_folder, input->encryptor, config.cancelled, input->network);
    }
    return own_replica.get();
  }

  void RunHome(SyncReplicaService* shared, StepOutput* out) {
    if (retired) {  // the Hub an earlier move set aside: a move home may copy its files
      driver.reset();
      retired.reset();
    }
    SyncReplicaService* held = ReplicaOf(shared);
    if (held) {
      const bool used = held->Lend(kReplicaBudget, [&](const LentReplica& parts) {
        replica = &parts;
        Drive("replica " + base::NumberToString(parts.serial), parts.crypto);
        Command(out);
        replica = nullptr;
      });
      if (used) return;
    }
    DriveAlone();
    Command(out);
  }

  void DropOwnReplica(const base::FilePath& folder) {
    if (!own_replica || own_replica->directory() != folder) return;
    driver.reset();
    own_replica.reset();
  }

  void CloseHome() {
    if (!home) return;
    home->file.Close();
    old_homes.push_back(std::move(home));
  }

  void Close() {
    driver.reset();
    driver_key.clear();
    driver_loan = nullptr;
    staging.reset();
    device.reset();
    home.reset();
    old_homes.clear();
    own_replica.reset();
    retired.reset();
  }

  // ---- the network and the accounts service ----
  bool GiveUp() const { return *config.cancelled || (lent && lent->stopping()); }
  // Waits with the Hub's lock let go, when a Hub is lent: its devices are served meanwhile.
  void Wait(base::FunctionRef<void()> wait) {
    if (lent) {
      lent->Without(wait);
    } else {
      wait();
    }
  }

  sync::HttpResponse Send(const sync::HttpRequest& request) {
    sync::HttpResponse response{.status = 0, .headers = {}, .body = {}};
    if (!input || !input->network || GiveUp()) return response;
    scoped_refptr<HostedNetwork> network = input->network;
    HubLoan* loan = lent;
    Wait([&] {
      response = SendMoveRequest(network, config.cancelled, kRequestBudget, [loan] { return loan && loan->stopping(); }, request);
    });
    return response;
  }

  // One request to the accounts service, made on the UI sequence while this one waits.
  Reply Ask(const std::string& method, const std::string& path, const std::string& body) {
    Reply reply;
    if (!input || input->account.empty() || GiveUp()) return reply;
    auto waiter = base::MakeRefCounted<Waiter>();
    config.ui->PostTask(FROM_HERE, base::BindOnce(config.accounts, input->account, method, path, body,
                                                  base::BindOnce(
                                                      [](scoped_refptr<Waiter> answered, int status, std::string text) {
                                                        answered->status = status;
                                                        answered->body = std::move(text);
                                                        answered->done.Signal();
                                                      },
                                                      waiter)));
    const base::TimeTicks until = base::TimeTicks::Now() + kAccountsWait;
    Wait([&] {
      while (!GiveUp() && base::TimeTicks::Now() < until) {
        if (waiter->done.TimedWait(base::Milliseconds(100))) {
          reply.status = waiter->status;
          reply.body = waiter->body;
          return;
        }
      }
    });
    return reply;
  }

  // A booking names the placement it moves from, by the sequence the accounts service gave it. Where it says none, none is sent.
  void AddSequence(sync::Json* request) {
    struct Source {
      const char* method;
      const char* path;
      const char* body;
    };
    for (const Source& source : {Source{"GET", kMovePath, ""}, Source{"POST", kSetupPath, "{\"action\":\"lookup\"}"}}) {
      const Reply reply = Ask(source.method, source.path, source.body);
      if (reply.status != 200) continue;
      const sync::Json body = ObjectOf(reply.body);
      const sync::Json& placed = At(body, "sequence").is_int() ? At(body, "sequence") : At(At(body, "placement"), "sequence");
      if (!placed.is_int()) continue;
      request->Set("sequence", sync::Json(placed.as_int()));
      return;
    }
  }

  // ---- sync::HostingMoveHost ----
  sync::Json Accounts(const sync::Json& request) override {
    sync::Json body = request;
    if (Str(request, "action") == "prepare") AddSequence(&body);
    const Reply reply = Ask("POST", kMovePath, sync::CanonicalJson(body));
    sync::Json answer = sync::Json::MakeObject();
    answer.Set("status", sync::Json(static_cast<int64_t>(reply.status < 0 ? 0 : reply.status)));
    answer.Set("body", ObjectOf(reply.body));
    return answer;
  }

  sync::Json Receipts() override {
    sync::Json all = sync::Json::MakeArray();
    int64_t after = 0;
    for (int page = 0; page < kReceiptPages; ++page) {
      const Reply reply = Ask("GET", kReceiptsPath + base::NumberToString(after), "");
      if (reply.status != 200) break;
      const sync::Json body = ObjectOf(reply.body);
      const sync::Json& list = At(body, "receipts");
      if (!list.is_array()) break;
      for (const sync::Json& item : list.items()) {
        const sync::Json& receipt = item.Has("receipt") ? At(item, "receipt") : item;
        const int64_t index = Int(At(receipt, "payload"), "index");
        if (index <= after) return sync::Json::MakeArray();  // not oldest first: nothing of it is used
        after = index;
        all.Push(receipt);
      }
      if (!True(body, "more")) return all;
    }
    return sync::Json::MakeArray();  // cut short: the driver takes the whole list or none
  }

  sync::DesktopHub* Hub() override { return hub ? hub->hub.get() : nullptr; }
  sync::HostingHubStores HubStores() override {
    if (!hub) return {};
    return {.device_store = hub->device_store, .hub_store = hub->hub_store, .blobs = hub->blobs};
  }
  sync::Bytes HubKeyScalar() override { return hub ? hub->scalar : sync::Bytes(); }

  static std::unique_ptr<SealedFolder> OpenSealed(const base::FilePath& file, std::vector<std::string> spaces,
                                                  scoped_refptr<const os_crypt_async::Encryptor> encryptor) {
    auto folder = std::make_unique<SealedFolder>();
    if (!encryptor || !folder->file.Open(file)) return nullptr;
    folder->sealed = std::make_unique<SyncSealedStore>(folder->file.table(), folder->crypto.table(), std::move(encryptor), std::move(spaces));
    return folder;
  }

  bool ReadLinks() {
    links.clear();
    const std::optional<std::string> text = config.links.Run();
    if (!text) return false;
    try {
      const sync::Json list = sync::ParseJson(*text);
      if (!list.is_array()) return false;
      for (const sync::Json& link : list.items()) links.emplace_back(Str(link, "local"), Str(link, "remote"));
    } catch (const sync::ProtocolError&) {
      return false;
    }
    return true;
  }

  const crescent_store* EmptyReplicaStore(const std::string& move_id) override {
    // The links first: a replica made without them would be a computer that lost which Profile is which.
    if (!hub || input->role_taken || !ReadLinks()) return nullptr;
    staging.reset();
    const base::FilePath folder = config.user_data.AppendASCII(hub_move::StagedClientFolder(move_id) + ".partial");
    if (!base::DeletePathRecursively(folder) || !MakeOwnerOnly(folder)) return nullptr;
    staging = OpenSealed(folder.AppendASCII("replica.sqlite"), ReplicaSealedSpaces(), input->encryptor);
    return staging ? staging->sealed->table() : nullptr;
  }
  std::vector<std::pair<std::string, std::string>> Links() override { return links; }

  sync::DesktopReplica* Replica() override { return replica ? replica->replica.get() : nullptr; }
  const crescent_store* ReplicaStore() override { return replica ? replica->store.get() : nullptr; }

  sync::HostingHubStores HomeStores(const std::string& move_id, bool fresh) override {
    if (input->role_taken) return {};  // the folder is `Crescent Sync` by now
    const base::FilePath folder = config.user_data.AppendASCII(hub_move::StagedHubFolder(move_id));
    const bool kept = !fresh && !input->kept_hub.empty() && base::PathExists(input->kept_hub.AppendASCII(kHubFile));
    if (!home || home->move_id != move_id || home->kept != kept) {
      CloseHome();
      if (!PrepareHomeFolder(folder, kept ? input->kept_hub : base::FilePath())) return {};
      auto opened = std::make_unique<HomeFolder>();
      opened->move_id = move_id;
      opened->kept = kept;
      if (!opened->file.Open(folder.AppendASCII(kHubFile))) return {};
      opened->blobs = std::make_unique<SyncBlobStore>(folder.AppendASCII(SyncBlobStore::kFolder));
      home = std::move(opened);
    }
    return {.device_store = nullptr, .hub_store = home->file.table(), .blobs = home->blobs.get()};
  }

  const crescent_store* EmptyDeviceStore(const std::string& move_id) override {
    const base::FilePath folder = config.user_data.AppendASCII(hub_move::StagedHubFolder(move_id));
    if (input->role_taken || !base::DirectoryExists(folder)) return nullptr;
    device.reset();
    for (const char* suffix : {"", "-wal", "-shm", "-journal"}) {
      if (!base::DeleteFile(folder.AppendASCII(std::string(kDeviceFile) + suffix))) return nullptr;
    }
    device = OpenSealed(folder.AppendASCII(kDeviceFile), HubSealedSpaces(), input->encryptor);
    if (!device) return nullptr;
    device->move_id = move_id;
    return device->sealed->table();
  }

  bool KeepHubKey(const std::string& move_id, const sync::Bytes& scalar) override {
    if (!device || device->move_id != move_id) return false;
    const std::string hex = base::HexEncode(scalar);
    const crescent_store* sealed = device->sealed->table();
    const uint8_t* name = reinterpret_cast<const uint8_t*>(kHubKeyName);
    if (sealed->begin(sealed->user) != 0) return false;
    if (sealed->put(sealed->user, kHubKeySpace, name, sizeof(kHubKeyName) - 1, reinterpret_cast<const uint8_t*>(hex.data()), hex.size()) != 0 ||
        sealed->commit(sealed->user) != 0) {
      sealed->rollback(sealed->user);
      return false;
    }
    return true;
  }

  bool HubMoveAttempt() override { return input->hub_move; }
};

Worker::Worker(Config config) : impl_(std::make_unique<Impl>(std::move(config))) {}
Worker::~Worker() = default;

StepOutput Worker::Run(const StepInput& input, SyncReplicaService* shared_replica) {
  StepOutput out;
  Impl& m = *impl_;
  if (!m.OpenRecord()) return out;
  m.input = &input;
  if (input.upload) {
    m.RunUpload(&out);
  } else {
    m.RunHome(shared_replica, &out);
  }
  if (out.ok) m.DropCopies(out.answer);
  m.input = nullptr;
  return out;
}

ReplicaFacts Worker::ReadReplica(const StepInput& input, SyncReplicaService* shared_replica) {
  ReplicaFacts facts;
  Impl& m = *impl_;
  m.input = &input;
  if (SyncReplicaService* held = m.ReplicaOf(shared_replica)) {
    held->Lend(kReplicaBudget, [&](const LentReplica&) {
      facts.links_json = held->Links();
      facts.device = Str(ObjectOf(held->Status()), "device");
      facts.ok = True(ObjectOf(facts.links_json), "ok") && !facts.device.empty();
    });
  }
  m.input = nullptr;
  return facts;
}

void Worker::Close() { impl_->Close(); }

void Worker::DropOwnReplica(const base::FilePath& folder) { impl_->DropOwnReplica(folder); }

}  // namespace crescent::hosted_move
