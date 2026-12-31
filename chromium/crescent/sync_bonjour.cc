// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_bonjour.h"

#include <string>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ptr_exclusion.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_MAC)
#include <arpa/inet.h>
#include <dispatch/dispatch.h>
#include <dns_sd.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <type_traits>
#include <vector>
#endif

namespace crescent {

SyncBonjour::Status::Status() = default;
SyncBonjour::Status::~Status() = default;

std::string SyncBonjour::Status::name() const {
  base::AutoLock lock(lock_);
  return name_;
}

bool SyncBonjour::Retry() {
  if (wanted_name_.empty() || (running() && error() == 0 && !shared_->withdrawn())) return false;
  const std::string name = wanted_name_;
  const int port = wanted_port_;
  const Txt txt = wanted_txt_;
  Stop();
  return Start(name, port, txt);
}

#if BUILDFLAG(IS_MAC)

struct SyncBonjour::Native {
  RAW_PTR_EXCLUSION dispatch_queue_t queue = nullptr;
};

namespace {
constexpr char kServiceType[] = "_crescent-hub._tcp";
}  // namespace

// The responder's callback. The reference the registration holds on Status is released by Stop, after the queue has drained: the context outlives every callback.
struct SyncBonjour::Callbacks {
  static void DNSSD_API OnRegistered(DNSServiceRef, DNSServiceFlags flags, DNSServiceErrorType error, const char* name, const char*, const char*, void* context) {
    Status* status = static_cast<scoped_refptr<Status>*>(context)->get();
    if (error != kDNSServiceErr_NoError) {
      status->error_ = static_cast<int>(error);
      status->registered_ = false;
      return;
    }
    {
      base::AutoLock lock(status->lock_);
      status->name_ = name ? name : "";
    }
    status->error_ = 0;
    // The responder reports the service coming (Add set) and going (Add clear: it withdrew the name, for a conflict or because it is shutting down): only the first is a
    // service on the network.
    status->Reported((flags & kDNSServiceFlagsAdd) != 0);
  }
};

SyncBonjour::SyncBonjour() = default;

SyncBonjour::~SyncBonjour() {
  Stop();
}

bool SyncBonjour::Start(const std::string& name, int port, const Txt& txt) {
  if (ref_ || name.empty() || name.size() > 63 || port < 1 || port > 65535) {
    return false;
  }
  wanted_name_ = name;
  wanted_port_ = port;
  wanted_txt_ = txt;
  char buffer[1300];
  TXTRecordRef record;
  TXTRecordCreate(&record, sizeof(buffer), buffer);
  bool ok = true;
  for (const auto& entry : txt) {
    if (entry.first.empty() || entry.second.size() > 255 || entry.first.size() + entry.second.size() + 1 > 255 ||
        TXTRecordSetValue(&record, entry.first.c_str(), static_cast<uint8_t>(entry.second.size()), entry.second.data()) != kDNSServiceErr_NoError) {
      ok = false;
      break;
    }
  }
  if (!ok) {
    TXTRecordDeallocate(&record);
    return false;
  }

  shared_ = base::MakeRefCounted<Status>();
  auto* context = new scoped_refptr<Status>(shared_);  // owned by the registration until Stop
  DNSServiceRef ref = nullptr;
  const DNSServiceErrorType result = DNSServiceRegister(&ref, 0, kDNSServiceInterfaceIndexAny, name.c_str(), kServiceType, nullptr, nullptr, htons(static_cast<uint16_t>(port)),
                                                        TXTRecordGetLength(&record), TXTRecordGetBytesPtr(&record), &Callbacks::OnRegistered, context);
  TXTRecordDeallocate(&record);
  if (result != kDNSServiceErr_NoError || !ref) {
    delete context;
    shared_->error_ = result != kDNSServiceErr_NoError ? static_cast<int>(result) : -1;  // kept: error() says why it did not start
    return false;
  }
  native_ = std::make_unique<Native>();
  native_->queue = dispatch_queue_create("crescent.sync.bonjour", DISPATCH_QUEUE_SERIAL);
  if (const DNSServiceErrorType queued = DNSServiceSetDispatchQueue(ref, native_->queue); queued != kDNSServiceErr_NoError) {
    DNSServiceRefDeallocate(ref);
    dispatch_release(native_->queue);
    native_.reset();
    delete context;
    shared_->error_ = static_cast<int>(queued);
    return false;
  }
  context_ = context;
  ref_ = ref;
  return true;
}

void SyncBonjour::Stop() {
  wanted_name_.clear();
  if (!ref_) {
    return;
  }
  // The reference is deallocated on the queue it was given: the responder may be using it there. The queue is serial, so a callback that was already queued has run by
  // the time this returns and none can follow it; only then is the context released.
  dispatch_sync_f(native_->queue, const_cast<void*>(ref_), [](void* ref) { DNSServiceRefDeallocate(static_cast<DNSServiceRef>(ref)); });
  ref_ = nullptr;
  dispatch_release(native_->queue);
  native_.reset();
  delete static_cast<scoped_refptr<Status>*>(context_);
  context_ = nullptr;
  shared_->registered_ = false;
}


// ---- Browsing (issue #377) ----

namespace {

constexpr size_t kMaxServices = 16;  // a network with more Hubs than that is not one this Mac needs to see

// What one browse finds, resolved step by step on the session's serial queue (every member here is touched only there, apart from construction).
class BrowseSession : public base::RefCountedThreadSafe<BrowseSession> {
 public:
  BrowseSession();
  BrowseSession(const BrowseSession&) = delete;
  BrowseSession& operator=(const BrowseSession&) = delete;

  // `deliver` runs on `origin` with what was found, once, after `window`. Only what is seen on one of `interfaces` is kept. False: the responder refused (`denied` says whether it was Local Network access).
  bool Begin(base::TimeDelta window, std::set<uint32_t> interfaces, scoped_refptr<base::SequencedTaskRunner> origin, base::OnceCallback<void(SyncBonjourBrowser::Outcome)> deliver, bool* denied);
  // Ends the browse; on return no callback of the responder runs or will, and nothing is delivered.
  void Cancel();

 private:
  friend class base::RefCountedThreadSafe<BrowseSession>;
  ~BrowseSession();

  struct Lookup {
    RAW_PTR_EXCLUSION BrowseSession* session = nullptr;
    RAW_PTR_EXCLUSION DNSServiceRef resolve = nullptr;
    RAW_PTR_EXCLUSION DNSServiceRef addresses = nullptr;
    std::string name;
    uint32_t interface_index = 0;
    int port = 0;
    std::map<std::string, std::string> txt;
    std::vector<std::string> found;
  };

  static void DNSSD_API OnBrowse(DNSServiceRef, DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const char* name, const char* type, const char* domain, void* context);
  static void DNSSD_API OnResolve(DNSServiceRef, DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const char* full_name, const char* host_target, uint16_t port,
                                  uint16_t txt_length, const unsigned char* txt, void* context);
  static void DNSSD_API OnAddress(DNSServiceRef, DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const char* host_name, const struct sockaddr* address, uint32_t ttl,
                                  void* context);
  static void OnWindowEnd(void* context);

  void Found(DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const char* name, const char* type, const char* domain);
  void Resolved(Lookup* lookup, uint32_t ifindex, DNSServiceErrorType error, const char* host_target, uint16_t port, uint16_t txt_length, const unsigned char* txt);
  void Addressed(Lookup* lookup, DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const struct sockaddr* address);
  void Finish();
  void Close();  // on the queue: every reference to the responder is released (closed_ is the sign)

  RAW_PTR_EXCLUSION dispatch_queue_t queue_ = nullptr;
  std::vector<raw_ptr<std::remove_pointer_t<DNSServiceRef>>> browses_;  // one for each interface of the look
  std::vector<std::unique_ptr<Lookup>> lookups_;
  bool closed_ = false;
  std::set<uint32_t> interfaces_;
  bool denied_ = false;  // the responder said Local Network access is denied (set on the queue)
  scoped_refptr<base::SequencedTaskRunner> origin_;
  base::OnceCallback<void(SyncBonjourBrowser::Outcome)> deliver_;
};

BrowseSession::BrowseSession() = default;

BrowseSession::~BrowseSession() {
  if (queue_) dispatch_release(queue_);
}

bool BrowseSession::Begin(base::TimeDelta window, std::set<uint32_t> interfaces, scoped_refptr<base::SequencedTaskRunner> origin, base::OnceCallback<void(SyncBonjourBrowser::Outcome)> deliver,
                          bool* denied) {
  origin_ = std::move(origin);
  deliver_ = std::move(deliver);
  interfaces_ = std::move(interfaces);
  queue_ = dispatch_queue_create("crescent.sync.bonjour.browse", DISPATCH_QUEUE_SERIAL);
  // In `local.` only (nullptr would add every search domain the system has, wide-area ones included), and ONE BROWSE FOR EACH INTERFACE of the look, each asked on its own index: a browse on "any
  // interface" would also send its questions out of a VPN, a tunnel or a bridge that is not this Mac's own network. No P2P (AirDrop's awdl) flag, so those are never browsed.
  for (const uint32_t index : BrowseInterfaces(interfaces_)) {
    DNSServiceRef ref = nullptr;
    const DNSServiceErrorType browsed = DNSServiceBrowse(&ref, 0, index, kServiceType, "local.", &BrowseSession::OnBrowse, this);
    if (browsed != kDNSServiceErr_NoError || !ref) {
      if (denied && IsLocalNetworkDenied(browsed)) *denied = true;
      continue;
    }
    if (const DNSServiceErrorType queued = DNSServiceSetDispatchQueue(ref, queue_); queued != kDNSServiceErr_NoError) {
      DNSServiceRefDeallocate(ref);
      if (denied && IsLocalNetworkDenied(queued)) *denied = true;
      continue;
    }
    browses_.push_back(ref);
  }
  // An interface that went away between the read and now refuses its own browse and is skipped; the look stands if at least one interface is being browsed. Nothing browsed: refused.
  if (browses_.empty()) return false;
  if (denied) *denied = false;  // (some browse was accepted: the system lets this app browse)
  // The window's end holds the session until it has run.
  auto* holder = new scoped_refptr<BrowseSession>(this);
  dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, window.InNanoseconds()), queue_, holder, &BrowseSession::OnWindowEnd);
  return true;
}

void BrowseSession::Cancel() {
  if (!queue_) return;
  dispatch_sync_f(queue_, this, [](void* context) {
    auto* self = static_cast<BrowseSession*>(context);
    self->Close();
    self->deliver_.Reset();
  });
}

void BrowseSession::Close() {
  if (closed_) return;
  closed_ = true;
  for (const auto& lookup : lookups_) {
    if (lookup->resolve) DNSServiceRefDeallocate(lookup->resolve);
    if (lookup->addresses) DNSServiceRefDeallocate(lookup->addresses);
    lookup->resolve = nullptr;
    lookup->addresses = nullptr;
  }
  for (auto& browse : browses_) DNSServiceRefDeallocate(browse.ExtractAsDangling());
  browses_.clear();
}

void BrowseSession::OnWindowEnd(void* context) {
  std::unique_ptr<scoped_refptr<BrowseSession>> holder(static_cast<scoped_refptr<BrowseSession>*>(context));
  (*holder)->Finish();
}

void BrowseSession::Finish() {
  if (closed_) return;  // cancelled
  Close();
  SyncBonjourBrowser::Outcome outcome;
  outcome.permission_denied = denied_;
  for (const auto& lookup : lookups_) {
    if (lookup->port < 1 || lookup->port > 65535) continue;
    for (const std::string& address : lookup->found) {
      SyncBonjourBrowser::Service service;
      service.name = lookup->name;
      service.host = address;
      service.port = lookup->port;
      service.interface_index = lookup->interface_index;
      service.txt = lookup->txt;
      outcome.services.push_back(std::move(service));
    }
  }
  origin_->PostTask(FROM_HERE, base::BindOnce(std::move(deliver_), std::move(outcome)));
}

void BrowseSession::OnBrowse(DNSServiceRef, DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const char* name, const char* type, const char* domain, void* context) {
  static_cast<BrowseSession*>(context)->Found(flags, ifindex, error, name, type, domain);
}

void BrowseSession::Found(DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const char* name, const char* type, const char* domain) {
  if (closed_) return;
  if (IsLocalNetworkDenied(error)) denied_ = true;
  if (error != kDNSServiceErr_NoError || !(flags & kDNSServiceFlagsAdd) || !name || !type || !domain || lookups_.size() >= kMaxServices) return;
  // Only `local.`, and only an interface this Mac's Wi-Fi or Ethernet is on: a service seen through a tunnel, a VPN, a virtual bridge or "local only" (this very computer) is not on the permitted network.
  if (std::string(domain) != "local." || interfaces_.count(ifindex) == 0) return;
  auto lookup = std::make_unique<Lookup>();
  lookup->session = this;
  lookup->name = name;
  lookup->interface_index = ifindex;
  DNSServiceRef ref = nullptr;
  if (DNSServiceResolve(&ref, 0, ifindex, name, type, domain, &BrowseSession::OnResolve, lookup.get()) != kDNSServiceErr_NoError || !ref) return;
  if (DNSServiceSetDispatchQueue(ref, queue_) != kDNSServiceErr_NoError) {
    DNSServiceRefDeallocate(ref);
    return;
  }
  lookup->resolve = ref;
  lookups_.push_back(std::move(lookup));
}

void BrowseSession::OnResolve(DNSServiceRef, DNSServiceFlags, uint32_t ifindex, DNSServiceErrorType error, const char*, const char* host_target, uint16_t port, uint16_t txt_length,
                              const unsigned char* txt, void* context) {
  auto* lookup = static_cast<Lookup*>(context);
  lookup->session->Resolved(lookup, ifindex, error, host_target, ntohs(port), txt_length, txt);
}

void BrowseSession::Resolved(Lookup* lookup, uint32_t ifindex, DNSServiceErrorType error, const char* host_target, uint16_t port, uint16_t txt_length, const unsigned char* txt) {
  if (closed_ || error != kDNSServiceErr_NoError || !host_target) return;
  lookup->port = port;
  lookup->txt.clear();
  const uint16_t count = TXTRecordGetCount(txt_length, txt);
  for (uint16_t i = 0; i < count; ++i) {
    char key[256];
    uint8_t value_length = 0;
    const void* value = nullptr;
    if (TXTRecordGetItemAtIndex(txt_length, txt, i, sizeof(key), key, &value_length, &value) != kDNSServiceErr_NoError) continue;
    lookup->txt[key] = value ? std::string(static_cast<const char*>(value), value_length) : std::string();
  }
  if (lookup->addresses) return;  // (a resolve answers again when the record changes; the address look is already running)
  DNSServiceRef ref = nullptr;
  if (DNSServiceGetAddrInfo(&ref, 0, ifindex, kDNSServiceProtocol_IPv4, host_target, &BrowseSession::OnAddress, lookup) != kDNSServiceErr_NoError || !ref) return;
  if (DNSServiceSetDispatchQueue(ref, queue_) != kDNSServiceErr_NoError) {
    DNSServiceRefDeallocate(ref);
    return;
  }
  lookup->addresses = ref;
}

void BrowseSession::OnAddress(DNSServiceRef, DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const char*, const struct sockaddr* address, uint32_t, void* context) {
  auto* lookup = static_cast<Lookup*>(context);
  lookup->session->Addressed(lookup, flags, ifindex, error, address);
}

void BrowseSession::Addressed(Lookup* lookup, DNSServiceFlags flags, uint32_t ifindex, DNSServiceErrorType error, const struct sockaddr* address) {
  if (closed_ || ifindex != lookup->interface_index || error != kDNSServiceErr_NoError || !(flags & kDNSServiceFlagsAdd) || !address || address->sa_family != AF_INET) return;
  char text[INET_ADDRSTRLEN];
  if (!inet_ntop(AF_INET, &reinterpret_cast<const struct sockaddr_in*>(address)->sin_addr, text, sizeof(text))) return;
  const std::string host(text);
  if (std::find(lookup->found.begin(), lookup->found.end(), host) == lookup->found.end()) lookup->found.push_back(host);
}

}  // namespace

struct SyncBonjourBrowser::Native {
  scoped_refptr<BrowseSession> session;
};

SyncBonjourBrowser::SyncBonjourBrowser() = default;

SyncBonjourBrowser::~SyncBonjourBrowser() {
  Stop();
}

bool SyncBonjourBrowser::Start(base::TimeDelta window, std::set<uint32_t> interfaces, Done done) {
  permission_denied_ = false;
  if (running_ || window <= base::TimeDelta() || interfaces.empty() || !done) return false;
  auto session = base::MakeRefCounted<BrowseSession>();
  const uint64_t look = ++look_;
  bool denied = false;
  if (!session->Begin(window, std::move(interfaces), base::SequencedTaskRunner::GetCurrentDefault(), base::BindOnce(&SyncBonjourBrowser::Deliver, weak_.GetWeakPtr(), look), &denied)) {
    session->Cancel();
    permission_denied_ = denied;
    return false;
  }
  native_ = std::make_unique<Native>();
  native_->session = std::move(session);
  done_ = std::move(done);
  running_ = true;
  return true;
}

void SyncBonjourBrowser::Stop() {
  if (!running_) return;
  running_ = false;
  ++look_;  // (a delivery that was already posted is dropped by its number)
  native_->session->Cancel();
  native_.reset();
  done_.Reset();
}

void SyncBonjourBrowser::Deliver(uint64_t look, Outcome outcome) {
  if (!running_ || look != look_) return;
  running_ = false;
  native_.reset();
  Done done = std::move(done_);
  std::move(done).Run(std::move(outcome));
}

#elif !BUILDFLAG(IS_WIN)  // neither (Windows: sync_bonjour_win.cc)

struct SyncBonjour::Native {};

SyncBonjour::SyncBonjour() = default;
SyncBonjour::~SyncBonjour() = default;
bool SyncBonjour::Start(const std::string&, int, const Txt&) {
  return false;
}
void SyncBonjour::Stop() {}

struct SyncBonjourBrowser::Native {};

SyncBonjourBrowser::SyncBonjourBrowser() = default;
SyncBonjourBrowser::~SyncBonjourBrowser() = default;
bool SyncBonjourBrowser::Start(base::TimeDelta, std::set<uint32_t>, Done) {
  return false;
}
void SyncBonjourBrowser::Stop() {}
void SyncBonjourBrowser::Deliver(uint64_t, Outcome) {}

#endif  // BUILDFLAG(IS_MAC)

bool SyncBonjour::registered() const {
  return shared_ && shared_->registered();
}

std::string SyncBonjour::registered_name() const {
  return shared_ ? shared_->name() : std::string();
}

int SyncBonjour::error() const {
  return shared_ ? shared_->error() : 0;
}

}  // namespace crescent
