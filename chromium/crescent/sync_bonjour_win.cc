// Copyright 2026 Crescent Authors. MIT License.
// Windows's half of sync_bonjour.h: the DNS-SD calls of windns.h (the system's own mDNS responder, Windows 10 1809 and later).
//
// Its callbacks arrive on system threads, and may arrive after the registration or the browse they belong to was withdrawn. So what a callback is given is a number,
// never a pointer: the number is looked up in a table that holds the object for as long as the system may still read what it was given, and a number that is no
// longer there means there is nothing to do but free what came with it.
#include "crescent/sync_bonjour.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windns.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/compiler_specific.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/sequenced_task_runner.h"
#include "crescent/sync_dns_sd.h"

namespace crescent {

namespace {

constexpr base::TimeDelta kWithdrawWait = base::Seconds(2);   // for the system to say the service is off the network
constexpr base::TimeDelta kForgetAfter = base::Seconds(30);   // a cancelled look's objects are kept this long for the system, then let go
constexpr size_t kMaxServices = 16;                           // as on macOS (sync_bonjour.cc)

// Number -> what a callback of that number is about.
template <typename T>
class Table {
 public:
  uint64_t Add(T value) {
    base::AutoLock lock(lock_);
    const uint64_t id = next_++;
    items_.emplace(id, std::move(value));
    return id;
  }
  T Find(uint64_t id) {
    base::AutoLock lock(lock_);
    const auto found = items_.find(id);
    return found == items_.end() ? T() : found->second;
  }
  void Erase(uint64_t id) {
    T gone;  // (destroyed after the lock is let go: its destructor calls the system)
    base::AutoLock lock(lock_);
    const auto found = items_.find(id);
    if (found == items_.end()) return;
    gone = std::move(found->second);
    items_.erase(found);
  }

 private:
  base::Lock lock_;
  std::map<uint64_t, T> items_;
  uint64_t next_ = 1;
};

void* Context(uint64_t id) { return reinterpret_cast<void*>(static_cast<uintptr_t>(id)); }
uint64_t Id(const void* context) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(context)); }

std::wstring HostName() {
  DWORD size = 0;
  ::GetComputerNameExW(ComputerNamePhysicalDnsHostname, nullptr, &size);
  if (size == 0) return std::wstring();
  std::wstring name(size, L'\0');
  if (!::GetComputerNameExW(ComputerNamePhysicalDnsHostname, name.data(), &size)) return std::wstring();
  name.resize(size);
  return name;
}

// One registration: everything the system was handed, kept until it has said its last about it.
class Registration : public base::RefCountedThreadSafe<Registration> {
 public:
  enum class State { kRegistering, kRegistered, kWithdrawing, kGone };

  Registration();
  Registration(const Registration&) = delete;
  Registration& operator=(const Registration&) = delete;

  std::wstring instance_name, host_name, wanted_name;
  std::vector<std::wstring> keys, values;
  RAW_PTR_EXCLUSION PDNS_SERVICE_INSTANCE instance = nullptr;
  DNS_SERVICE_REGISTER_REQUEST request = {};
  DNS_SERVICE_REGISTER_REQUEST withdrawal = {};
  DNS_SERVICE_CANCEL cancel = {};
  scoped_refptr<SyncBonjour::Status> status;

  base::Lock lock;
  State state GUARDED_BY(lock) = State::kRegistering;
  bool unwanted GUARDED_BY(lock) = false;  // Stop() was called: nothing about it is reported any more
  base::WaitableEvent gone{base::WaitableEvent::ResetPolicy::MANUAL, base::WaitableEvent::InitialState::NOT_SIGNALED};

 private:
  friend class base::RefCountedThreadSafe<Registration>;
  ~Registration();
};

Registration::Registration() = default;
Registration::~Registration() {
  if (instance) ::DnsServiceFreeInstance(instance);
}

Table<scoped_refptr<Registration>>& Registrations() {
  static base::NoDestructor<Table<scoped_refptr<Registration>>> table;
  return *table;
}

}  // namespace

struct SyncBonjour::Callbacks {
  static void Gone(Registration& registration, uint64_t id) {
    {
      base::AutoLock lock(registration.lock);
      registration.state = Registration::State::kGone;
    }
    registration.gone.Signal();
    Registrations().Erase(id);
  }

  // Asks for the service to be taken off the network. The caller has set the state to kWithdrawing.
  static void Withdraw(const scoped_refptr<Registration>& registration, uint64_t id) {
    registration->withdrawal = registration->request;
    registration->withdrawal.pRegisterCompletionCallback = &Callbacks::OnWithdrawn;
    // (No cancel handle: windns.h's rule for a deregistration.)
    const DWORD result = ::DnsServiceDeRegister(&registration->withdrawal, nullptr);
    if (result != DNS_REQUEST_PENDING) {
      LOG(WARNING) << "sync bonjour: the service was not withdrawn (" << result << "); it goes when the browser quits";
      Gone(*registration, id);
    }
  }

  static void WINAPI OnRegistered(DWORD result, PVOID context, PDNS_SERVICE_INSTANCE instance) {
    // The system may rename it when another computer has the name.
    std::string name = instance && instance->pszInstanceName ? DnsSdInstanceLabel(base::WideToUTF8(instance->pszInstanceName)) : std::string();
    if (instance) ::DnsServiceFreeInstance(instance);
    const uint64_t id = Id(context);
    const scoped_refptr<Registration> registration = Registrations().Find(id);
    if (!registration) return;
    bool withdraw = false;
    {
      base::AutoLock lock(registration->lock);
      if (registration->state != Registration::State::kRegistering) return;
      if (result == ERROR_SUCCESS) {
        registration->state = registration->unwanted ? Registration::State::kWithdrawing : Registration::State::kRegistered;
        withdraw = registration->unwanted;
        if (!registration->unwanted) {
          {
            base::AutoLock named(registration->status->lock_);
            registration->status->name_ = name.empty() ? base::WideToUTF8(registration->wanted_name) : name;
          }
          registration->status->error_ = 0;
          registration->status->registered_ = true;
        }
      } else if (!registration->unwanted) {
        registration->status->error_ = static_cast<int>(result);
        registration->status->registered_ = false;
      }
    }
    if (result != ERROR_SUCCESS) Gone(*registration, id);
    else if (withdraw) Withdraw(registration, id);
  }

  static void WINAPI OnWithdrawn(DWORD, PVOID context, PDNS_SERVICE_INSTANCE instance) {
    if (instance) ::DnsServiceFreeInstance(instance);
    const uint64_t id = Id(context);
    if (const scoped_refptr<Registration> registration = Registrations().Find(id)) Gone(*registration, id);
  }
};

struct SyncBonjour::Native {
  scoped_refptr<Registration> registration;
  uint64_t id = 0;
};

SyncBonjour::SyncBonjour() = default;

SyncBonjour::~SyncBonjour() {
  Stop();
}

bool SyncBonjour::Start(const std::string& name, int port, const Txt& txt) {
  if (ref_) return false;
  const std::optional<DnsSdService> service = MakeDnsSdService(name, base::WideToUTF8(HostName()), port, txt);
  if (!service) return false;

  shared_ = base::MakeRefCounted<Status>();
  auto registration = base::MakeRefCounted<Registration>();
  registration->status = shared_;
  registration->wanted_name = base::UTF8ToWide(name);
  registration->instance_name = base::UTF8ToWide(service->instance);
  registration->host_name = base::UTF8ToWide(service->host);
  for (const auto& [key, value] : service->txt) {
    registration->keys.push_back(base::UTF8ToWide(key));
    registration->values.push_back(base::UTF8ToWide(value));
  }
  std::vector<PCWSTR> keys, values;
  for (const std::wstring& key : registration->keys) keys.push_back(key.c_str());
  for (const std::wstring& value : registration->values) values.push_back(value.c_str());
  // No addresses: the system answers with the ones this computer has, whatever they are by then.
  registration->instance = ::DnsServiceConstructInstance(registration->instance_name.c_str(), registration->host_name.c_str(), nullptr, nullptr, service->port,
                                                         /*wPriority=*/0, /*wWeight=*/0, static_cast<DWORD>(keys.size()), keys.data(), values.data());
  if (!registration->instance) {
    shared_->error_ = -1;
    return false;
  }
  const uint64_t id = Registrations().Add(registration);
  registration->request.Version = DNS_QUERY_REQUEST_VERSION1;
  registration->request.InterfaceIndex = 0;  // every interface
  registration->request.pServiceInstance = registration->instance;
  registration->request.pRegisterCompletionCallback = &Callbacks::OnRegistered;
  registration->request.pQueryContext = Context(id);
  const DWORD result = ::DnsServiceRegister(&registration->request, &registration->cancel);
  if (result != DNS_REQUEST_PENDING) {
    shared_->error_ = result ? static_cast<int>(result) : -1;
    Registrations().Erase(id);
    return false;
  }
  native_ = std::make_unique<Native>();
  native_->registration = std::move(registration);
  native_->id = id;
  ref_ = native_.get();
  return true;
}

void SyncBonjour::Stop() {
  if (!ref_) return;
  const scoped_refptr<Registration> registration = native_->registration;
  bool withdraw = false;
  {
    base::AutoLock lock(registration->lock);
    registration->unwanted = true;  // (one still being registered is withdrawn by its callback)
    if (registration->state == Registration::State::kRegistered) {
      registration->state = Registration::State::kWithdrawing;
      withdraw = true;
    }
  }
  if (withdraw) {
    Callbacks::Withdraw(registration, native_->id);
    registration->gone.TimedWait(kWithdrawWait);
  }
  native_.reset();
  ref_ = nullptr;
  shared_->registered_ = false;
}

// ---- Browsing ----

namespace {

class BrowseSession;

// What a number of the browse table stands for: a look's browse of one interface, or its resolve of one instance.
struct BrowseRef {
  scoped_refptr<BrowseSession> session;
  size_t index = 0;
};

Table<BrowseRef>& Browses() {
  static base::NoDestructor<Table<BrowseRef>> table;
  return *table;
}

class BrowseSession : public base::RefCountedThreadSafe<BrowseSession> {
 public:
  BrowseSession();
  BrowseSession(const BrowseSession&) = delete;
  BrowseSession& operator=(const BrowseSession&) = delete;

  bool Begin(const std::vector<uint32_t>& interfaces);
  // Ends the look: everything still asked of the system is cancelled, and what its callbacks bring from here on is dropped.
  void Cancel();
  // Cancel, and what was found.
  SyncBonjourBrowser::Outcome Finish();

 private:
  friend class base::RefCountedThreadSafe<BrowseSession>;
  ~BrowseSession();

  struct Browse {
    DNS_SERVICE_BROWSE_REQUEST request = {};
    DNS_SERVICE_CANCEL cancel = {};
    uint32_t interface_index = 0;
    uint64_t id = 0;
  };
  struct Lookup {
    std::wstring name;  // the whole instance name
    uint32_t interface_index = 0;
    DNS_SERVICE_RESOLVE_REQUEST request = {};
    DNS_SERVICE_CANCEL cancel = {};
    uint64_t id = 0;
    bool pending = false;  // `cancel` is the system's: asked, and not yet answered
    bool answered = false;
    int port = 0;
    std::string host;
    std::map<std::string, std::string> txt;
  };

  static void WINAPI OnBrowse(DWORD result, PVOID context, PDNS_RECORD records);
  static void WINAPI OnResolve(DWORD result, PVOID context, PDNS_SERVICE_INSTANCE instance);
  void Found(size_t browse, const std::vector<std::wstring>& names);
  void Resolved(size_t lookup, DWORD result, const DNS_SERVICE_INSTANCE* instance);

  std::wstring query_ = base::UTF8ToWide(kDnsSdHubService);
  // Filled by Begin() before anything can answer, and not changed after.
  std::vector<std::unique_ptr<Browse>> browses_;
  base::Lock lock_;
  std::vector<std::unique_ptr<Lookup>> lookups_ GUARDED_BY(lock_);
  bool closed_ GUARDED_BY(lock_) = false;
};

BrowseSession::BrowseSession() = default;
BrowseSession::~BrowseSession() = default;

bool BrowseSession::Begin(const std::vector<uint32_t>& interfaces) {
  for (const uint32_t index : interfaces) {
    auto browse = std::make_unique<Browse>();
    browse->interface_index = index;
    browses_.push_back(std::move(browse));
  }
  bool any = false;
  for (size_t i = 0; i < browses_.size(); ++i) {
    Browse& browse = *browses_[i];
    browse.id = Browses().Add({this, i});
    browse.request.Version = DNS_QUERY_REQUEST_VERSION1;
    browse.request.InterfaceIndex = browse.interface_index;
    browse.request.QueryName = query_.c_str();
    browse.request.pBrowseCallback = &BrowseSession::OnBrowse;
    browse.request.pQueryContext = Context(browse.id);
    // An interface that went away between the read and now refuses its own browse and is skipped.
    if (::DnsServiceBrowse(&browse.request, &browse.cancel) == DNS_REQUEST_PENDING) {
      any = true;
    } else {
      Browses().Erase(browse.id);
      browse.id = 0;
    }
  }
  return any;
}

void BrowseSession::Cancel() {
  std::vector<DNS_SERVICE_CANCEL*> resolves;
  std::vector<uint64_t> ids;
  {
    base::AutoLock lock(lock_);
    if (closed_) return;
    closed_ = true;
    for (const auto& lookup : lookups_) {
      if (lookup->pending) resolves.push_back(&lookup->cancel);
      ids.push_back(lookup->id);
    }
  }
  // Outside the lock: the system may answer a cancel at once, on this thread.
  for (const auto& browse : browses_) {
    if (!browse->id) continue;
    ::DnsServiceBrowseCancel(&browse->cancel);
    ids.push_back(browse->id);
  }
  for (DNS_SERVICE_CANCEL* resolve : resolves) ::DnsServiceResolveCancel(resolve);
  // What the system was given stays a while longer; a callback that comes after that finds its number gone and only frees what it brought.
  if (base::SequencedTaskRunner::HasCurrentDefault()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(
                                                                                   [](std::vector<uint64_t> ids) {
                                                                                     for (const uint64_t id : ids) Browses().Erase(id);
                                                                                   },
                                                                                   std::move(ids)),
                                                                    kForgetAfter);
  }
}

SyncBonjourBrowser::Outcome BrowseSession::Finish() {
  Cancel();
  SyncBonjourBrowser::Outcome outcome;
  base::AutoLock lock(lock_);
  for (const auto& lookup : lookups_) {
    if (lookup->port < 1 || lookup->host.empty()) continue;
    SyncBonjourBrowser::Service service;
    service.name = DnsSdInstanceLabel(base::WideToUTF8(lookup->name));
    service.host = lookup->host;
    service.port = lookup->port;
    service.interface_index = lookup->interface_index;
    service.txt = lookup->txt;
    outcome.services.push_back(std::move(service));
  }
  return outcome;
}

// static
void WINAPI BrowseSession::OnBrowse(DWORD result, PVOID context, PDNS_RECORD records) {
  std::vector<std::wstring> names;
  if (result == ERROR_SUCCESS) {
    for (const DNS_RECORDW* record = reinterpret_cast<const DNS_RECORDW*>(records); record; record = record->pNext) {
      // (A record with no time to live says the service has gone.)
      if (record->wType == DNS_TYPE_PTR && record->dwTtl != 0 && record->Data.PTR.pNameHost) names.emplace_back(record->Data.PTR.pNameHost);
    }
  }
  if (records) ::DnsRecordListFree(records, DnsFreeRecordList);
  const BrowseRef ref = Browses().Find(Id(context));
  if (ref.session) ref.session->Found(ref.index, names);
}

void BrowseSession::Found(size_t browse, const std::vector<std::wstring>& names) {
  const uint32_t interface_index = browses_[browse]->interface_index;
  for (const std::wstring& name : names) {
    Lookup* lookup = nullptr;
    size_t index = 0;
    {
      base::AutoLock lock(lock_);
      if (closed_ || lookups_.size() >= kMaxServices) return;
      if (std::ranges::any_of(lookups_, [&](const auto& have) { return have->interface_index == interface_index && have->name == name; })) continue;
      index = lookups_.size();
      lookups_.push_back(std::make_unique<Lookup>());
      lookup = lookups_.back().get();
      lookup->name = name;
      lookup->interface_index = interface_index;
      lookup->id = Browses().Add({this, index});
    }
    // (The lookup stays where it is for as long as the session does, so it is filled in and handed over outside the lock.)
    lookup->request.Version = DNS_QUERY_REQUEST_VERSION1;
    lookup->request.InterfaceIndex = interface_index;
    lookup->request.QueryName = lookup->name.data();
    lookup->request.pResolveCompletionCallback = &BrowseSession::OnResolve;
    lookup->request.pQueryContext = Context(lookup->id);
    const bool asked = ::DnsServiceResolve(&lookup->request, &lookup->cancel) == DNS_REQUEST_PENDING;
    base::AutoLock lock(lock_);
    lookup->pending = asked && !lookup->answered;
  }
}

// static
void WINAPI BrowseSession::OnResolve(DWORD result, PVOID context, PDNS_SERVICE_INSTANCE instance) {
  const BrowseRef ref = Browses().Find(Id(context));
  if (ref.session) ref.session->Resolved(ref.index, result, instance);
  if (instance) ::DnsServiceFreeInstance(instance);
}

void BrowseSession::Resolved(size_t index, DWORD result, const DNS_SERVICE_INSTANCE* instance) {
  base::AutoLock lock(lock_);
  Lookup& lookup = *lookups_[index];
  lookup.answered = true;
  lookup.pending = false;
  if (closed_ || result != ERROR_SUCCESS || !instance || !instance->ip4Address) return;
  in_addr address = {};
  address.s_addr = *instance->ip4Address;  // (in network order, as IP4_ADDRESS is)
  char text[INET_ADDRSTRLEN] = {};
  if (!::inet_ntop(AF_INET, &address, text, sizeof(text))) return;
  lookup.host = text;
  lookup.port = instance->wPort;
  lookup.txt.clear();
  for (DWORD i = 0; i < instance->dwPropertyCount; ++i) {
    // SAFETY: windns.h gives `keys` and `values` dwPropertyCount entries each.
    const wchar_t* key = UNSAFE_BUFFERS(instance->keys[i]);
    const wchar_t* value = UNSAFE_BUFFERS(instance->values[i]);
    if (key) lookup.txt[base::WideToUTF8(key)] = value ? base::WideToUTF8(value) : std::string();
  }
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
  permission_denied_ = false;  // (Windows asks nobody for leave to look)
  const std::vector<uint32_t> kept = BrowseInterfaces(interfaces);
  if (running_ || window <= base::TimeDelta() || kept.empty() || !done) return false;
  auto session = base::MakeRefCounted<BrowseSession>();
  if (!session->Begin(kept)) {
    session->Cancel();
    return false;
  }
  native_ = std::make_unique<Native>();
  native_->session = std::move(session);
  done_ = std::move(done);
  running_ = true;
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&SyncBonjourBrowser::Deliver, weak_.GetWeakPtr(), ++look_, Outcome()),
                                                                  window);
  return true;
}

void SyncBonjourBrowser::Stop() {
  if (!running_) return;
  running_ = false;
  ++look_;
  native_->session->Cancel();
  native_.reset();
  done_.Reset();
}

// The window of look `look` has ended: what it found is read now (the outcome given here is empty).
void SyncBonjourBrowser::Deliver(uint64_t look, Outcome) {
  if (!running_ || look != look_) return;
  running_ = false;
  Outcome outcome = native_->session->Finish();
  native_.reset();
  Done done = std::move(done_);
  std::move(done).Run(std::move(outcome));
}

}  // namespace crescent
