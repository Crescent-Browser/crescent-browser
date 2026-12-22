// Copyright 2026 Crescent Authors. MIT License.
// Who may JOIN a library (from a Mac's Hub or Crescent Cloud). Hosting one is phone_sync::PhoneSyncAvailable()'s question (phone_sync.h), not this one's.
#pragma once

#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)
#include "crescent/desktop_sync_join.h"
#endif

// Crescent Cloud's parts of Settings and Welcome ask CloudAccount for functions it declares on macOS only (cloud_account.h: UsesHostedSync and the rest). Once it declares them for Windows too,
// this becomes (BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)).
#define CRESCENT_HOSTED_CLIENT BUILDFLAG(IS_MAC)

namespace crescent::sync_client {

inline bool MayJoin() {
#if BUILDFLAG(IS_MAC)
  return true;
#elif BUILDFLAG(IS_WIN)
  return DesktopSyncJoin::QaEnabled();  // a test run only, until joining is offered on Windows
#else
  return false;
#endif
}

}  // namespace crescent::sync_client
