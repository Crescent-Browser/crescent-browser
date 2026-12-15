// Copyright 2026 Crescent Authors. MIT License.
// The header compiles as C and C++, misuse is refused cleanly, and negotiation works. The full surface is exercised in capi_test.cc.
#include <cstdio>
#include <cstring>
#include <string>

#include "native/core/sync/crescent_sync.h"

extern "C" int crescent_header_c_checks(void);

static int failures = 0;
#define CHECK(cond)                                                      \
  do {                                                                   \
    if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } \
  } while (0)

static std::string Text(const crescent_buffer& b) { return b.data ? std::string(reinterpret_cast<const char*>(b.data), b.size) : std::string(); }

int main() {
  CHECK(crescent_header_c_checks() == 0);
  CHECK(crescent_sync_abi_version() == CRESCENT_SYNC_ABI_VERSION);
  CHECK(CRESCENT_PROTOCOL_MIN == 2 && CRESCENT_PROTOCOL_MAX == 2);

  // Negotiation matches packages/protocol/vectors/transport.json.
  struct Case { int cmin, cmax, hmin, hmax; int version; const char* hint; } cases[] = {
      {2, 2, 2, 2, 2, nullptr}, {2, 5, 2, 3, 3, nullptr}, {3, 4, 2, 2, 0, "update-hub"}, {2, 2, 3, 4, 0, "update-app"}, {1, 2, 2, 2, 2, nullptr}};
  for (const Case& c : cases) {
    int version = -1;
    crescent_buffer out = {nullptr, 0};
    CHECK(crescent_protocol_negotiate(c.cmin, c.cmax, c.hmin, c.hmax, &version, &out) == CRESCENT_OK);
    CHECK(version == c.version);
    const std::string text = Text(out);
    if (c.hint) CHECK(text.find(std::string("\"hint\":\"") + c.hint + "\"") != std::string::npos);
    else CHECK(text.find("\"ok\":true") != std::string::npos);
    CHECK(out.data == nullptr || out.data[out.size] == 0);
    crescent_buffer_free(&out);
    CHECK(out.data == nullptr && out.size == 0);
  }
  CHECK(crescent_protocol_negotiate(3, 2, 2, 2, nullptr, nullptr) == CRESCENT_ERR_INVALID_ARGUMENT);

  // Misuse is refused cleanly: no table, no object, null buffers; nothing crashes and no half-made object is handed out.
  crescent_core* core = reinterpret_cast<crescent_core*>(1);
  crescent_crypto crypto{};
  crescent_store store{};
  CHECK(crescent_core_open(&crypto, &store, &core) == CRESCENT_ERR_CRYPTO && core == nullptr);
  crescent_buffer out = {reinterpret_cast<uint8_t*>(1), 1};
  CHECK(crescent_core_command(nullptr, "{}", &out) == CRESCENT_ERR_INVALID_ARGUMENT);
  CHECK(crescent_core_view_json(nullptr, nullptr) == CRESCENT_ERR_INVALID_ARGUMENT);
  crescent_hub* hub = reinterpret_cast<crescent_hub*>(1);
  CHECK(crescent_hub_open(&crypto, &store, &hub) == CRESCENT_ERR_CRYPTO && hub == nullptr);
  CHECK(crescent_hub_call(nullptr, "append", "[]", 0, nullptr) == CRESCENT_ERR_INVALID_ARGUMENT);
  crescent_core_close(nullptr);
  crescent_hub_close(nullptr);
  crescent_buffer_free(nullptr);

  if (failures) { std::fprintf(stderr, "%d failure(s)\n", failures); return 1; }
  std::puts("sync header test passed");
  return 0;
}
