// Copyright 2026 Crescent Authors. MIT License.
// Who may JOIN a library (from a Mac's Hub or Crescent Cloud). Hosting one is phone_sync::PhoneSyncAvailable()'s question (phone_sync.h), not this one's.
#pragma once

#include "build/build_config.h"

// Crescent Cloud's parts of Settings and Welcome, which ask CloudAccount for what it declares for a computer that can use it (cloud_account.h: UsesHostedSync and the rest).
#define CRESCENT_HOSTED_CLIENT (BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN))

namespace crescent::sync_client {

inline bool MayJoin() {
  // Which library an account has, if any, is the account service's answer (CloudAccount::OnboardingSetup): a computer whose account has none is used on its own.
  return BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN);
}

}  // namespace crescent::sync_client
