// Copyright 2026 Crescent Authors. MIT License.
// The keychain namespace decision at startup (macOS; see
// crescent/keychain_namespace.h and the design in
// research/crest/keychain-namespace-design.md).
#pragma once

class PrefService;
namespace base {
class FilePath;
}

namespace crescent::keychain {

// Runs in ChromeBrowserMainParts::OnLocalStateLoaded (from
// PreEarlyInitialization), before ApplyFirstRunPrefs. Selects the keychain
// item (writing the records it needs) and returns, or stops: ends the process
// at once with a positive result code (keychain_startup_mac.mm says why). A
// stop that can show a dialog asks first, right here.
void DecideAtStartup(PrefService* local_state, const base::FilePath& user_data_dir);

}  // namespace crescent::keychain
