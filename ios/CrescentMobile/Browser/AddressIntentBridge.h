// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  CrescentAddressEmpty,
  CrescentAddressBlocked,
  CrescentAddressURL,
  CrescentAddressSearch
} CrescentAddressKind;

typedef struct {
  CrescentAddressKind kind;
  char *target;
  bool added_https;
  bool lookup;
  bool exact_search;
  bool has_userinfo;
} CrescentAddressDecision;

CrescentAddressDecision CrescentClassifyAddress(const char *utf8, size_t length);
void CrescentFreeAddressDecision(CrescentAddressDecision decision);
bool CrescentIsSafeSearchText(const char *utf8, size_t length);

#ifdef __cplusplus
}
#endif
