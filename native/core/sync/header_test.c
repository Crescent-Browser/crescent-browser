/* Copyright 2026 Crescent Authors. MIT License. The header must compile as C (Swift and Objective-C see it as C). */
#include "native/core/sync/crescent_sync.h"
#include <string.h>

int crescent_header_c_checks(void) {
  crescent_crypto crypto;
  crescent_store store;
  memset(&crypto, 0, sizeof crypto);
  memset(&store, 0, sizeof store);
  crypto.struct_size = sizeof crypto;
  store.struct_size = sizeof store;
  crescent_core* core = 0;
  crescent_buffer out = {0, 0};
  /* a host that supplies no crypto and no storage gets a clean refusal, never a half-made core */
  if (crescent_core_open(&crypto, &store, &core) == CRESCENT_OK || core != 0) return 1;
  int version = -1;
  if (crescent_protocol_negotiate(2, 2, 2, 2, &version, &out) != CRESCENT_OK || version != 2) return 2;
  crescent_buffer_free(&out);
  if (crescent_sync_abi_version() != CRESCENT_SYNC_ABI_VERSION) return 3;
  return 0;
}
