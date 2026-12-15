/* Copyright 2026 Crescent Authors. MIT License.
 * crescent_snapshot.h is plain C: this file compiles it as C (the phone imports it into Swift without C++ interoperability). */
#include "native/core/snapshot/crescent_snapshot.h"

int crescent_snapshot_header_is_c(void) {
  crescent_snapshot_image image = {"i1", CRESCENT_SNAPSHOT_PHOTO, 1, 1, 0};
  return image.width + CRESCENT_SNAPSHOT_ABI_VERSION + CRESCENT_SNAPSHOT_FORMAT_MAJOR;
}
