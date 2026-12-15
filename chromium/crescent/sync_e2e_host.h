// Copyright 2026 Crescent Authors. MIT License.
// The desktop of native/core/sync/test/e2e_test.cc on the browser's own parts: a SQLite file for each store (SyncSqliteStore) and SyncHttpHost on Chromium's
// network stack, in place of the in-memory store and the POSIX server the CMake build uses. Named by CRESCENT_E2E_HOST in the GN target, so the same
// scenarios run against the code the browser ships. Test only.
#ifndef CRESCENT_SYNC_E2E_HOST_H_
#define CRESCENT_SYNC_E2E_HOST_H_

#include <functional>
#include <memory>
#include <string>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/scoped_temp_dir.h"
#include "crescent/sync_http_host.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/sync/hub_server.h>

namespace e2e_host {
namespace {

// Chromium's base wants an exit manager and a command line before it is used; the scenarios are a plain main().
void EnsureBase() {
  static base::AtExitManager* exit_manager = new base::AtExitManager();
  (void)exit_manager;
  if (!base::CommandLine::InitializedForCurrentProcess()) {
    base::CommandLine::Init(0, nullptr);
  }
}

}  // namespace
}  // namespace e2e_host

// A SQLite file in a temporary directory, with the test hook the in-memory store has: FailAfter(n) lets n writes (put, del, commit) through and then fails
// every one, until FailAfter(-1). A failed commit leaves the transaction open for the core to roll back, as the in-memory store does.
class E2eStore {
 public:
  E2eStore() {
    e2e_host::EnsureBase();
    CHECK(dir_.CreateUniqueTempDir());
    CHECK(store_.Open(dir_.GetPath().AppendASCII("store.sqlite")));
    table_ = {};
    table_.struct_size = sizeof(table_);
    table_.user = this;
    table_.begin = &Begin;
    table_.commit = &Commit;
    table_.rollback = &Rollback;
    table_.put = &Put;
    table_.get = &Get;
    table_.del = &Del;
    table_.scan = &Scan;
  }
  E2eStore(const E2eStore&) = delete;
  E2eStore& operator=(const E2eStore&) = delete;

  const crescent_store* table() const { return &table_; }
  void FailAfter(int operations) { fail_after_ = operations; }

 private:
  bool Spend() {
    if (fail_after_ < 0) {
      return true;
    }
    if (fail_after_ == 0) {
      return false;
    }
    --fail_after_;
    return true;
  }
  static E2eStore* Self(void* user) { return static_cast<E2eStore*>(user); }
  static const crescent_store* Inner(void* user) { return Self(user)->store_.table(); }
  static int Begin(void* user) { return Inner(user)->begin(Inner(user)->user); }
  static int Rollback(void* user) { return Inner(user)->rollback(Inner(user)->user); }
  static int Commit(void* user) { return Self(user)->Spend() ? Inner(user)->commit(Inner(user)->user) : 1; }
  static int Put(void* user, const char* space, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
    return Self(user)->Spend() ? Inner(user)->put(Inner(user)->user, space, key, key_len, value, value_len) : 1;
  }
  static int Get(void* user, const char* space, const uint8_t* key, size_t key_len, crescent_buffer* out) {
    return Inner(user)->get(Inner(user)->user, space, key, key_len, out);
  }
  static int Del(void* user, const char* space, const uint8_t* key, size_t key_len) {
    return Self(user)->Spend() ? Inner(user)->del(Inner(user)->user, space, key, key_len) : 1;
  }
  static int Scan(void* user, const char* space, const uint8_t* prefix, size_t prefix_len, crescent_scan_fn fn, void* ctx) {
    return Inner(user)->scan(Inner(user)->user, space, prefix, prefix_len, fn, ctx);
  }

  base::ScopedTempDir dir_;
  crescent::SyncSqliteStore store_;
  crescent_store table_;
  int fail_after_ = -1;
};

// The server of tools/http.h, on SyncHttpHost: the same Start/Stop/port, and the body limits of the protocol.
class E2eServer {
 public:
  using Handler = std::function<crescent::sync::HttpResponse(const crescent::sync::HttpRequest&, bool)>;
  E2eServer() = default;
  ~E2eServer() { Stop(); }
  int Start(const std::string& host, int port, Handler handler) {
    e2e_host::EnsureBase();
    host_ = std::make_unique<crescent::SyncHttpHost>(std::move(handler),
                                                     [](const std::string&, const std::string& target) { return crescent::sync::RequestBodyLimit(target); });
    port_ = host_->Start(host, port);
    return port_;
  }
  void Stop() { host_.reset(); }
  int port() const { return port_; }

 private:
  std::unique_ptr<crescent::SyncHttpHost> host_;
  int port_ = -1;
};

#endif  // CRESCENT_SYNC_E2E_HOST_H_
