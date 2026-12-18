// Copyright 2026 Crescent Authors. MIT License.
// The name of the Recovery Kit file that "Download Recovery Kit" writes into the download folder (Welcome's Recovery Kit step). Standard library only, so that
// phone_sync_smoke checks it (and tools/check-policy-smokes.sh builds that block) without a Chromium build. The writing is in phone_sync.cc (DownloadRecoveryKitFile),
// which tries these names in order and never replaces a file that is already there.
#pragma once

#include <string>

namespace crescent::phone_sync {

// How many names are tried before giving up (a download folder holding this many earlier kits is not an ordinary one).
inline constexpr int kKitDownloadAttempts = 1000;

// "Crescent Recovery Kit.txt", then "Crescent Recovery Kit (2).txt", "Crescent Recovery Kit (3).txt", ... A number below 1 is the first.
inline std::string KitDownloadName(int attempt) {
  if (attempt <= 1) return "Crescent Recovery Kit.txt";
  return "Crescent Recovery Kit (" + std::to_string(attempt) + ").txt";
}

}  // namespace crescent::phone_sync
