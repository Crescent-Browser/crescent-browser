// Copyright 2026 Crescent Authors. MIT License.
// Where macOS keeps the key of a data folder's grants file (control_grants.h): a Keychain item of Crescent's own, service "Crescent Control Grants", the data
// folder as its account. It is apart from Chromium's "Safe Storage", and nothing in the file is taken as the key or as proof of it.
#ifndef CRESCENT_CONTROL_GRANTS_KEYCHAIN_H_
#define CRESCENT_CONTROL_GRANTS_KEYCHAIN_H_

#include <string>

#include "crescent/control_grants.h"

namespace crescent {

// With --use-mock-keychain the Keychain is not touched: test copies get a fixed key, and the release gets none (native/core/control/grants_file.h).
GrantsKeyStore KeychainGrantsKeys(const std::string& data_folder, const std::string& bundle_id);

}  // namespace crescent

#endif  // CRESCENT_CONTROL_GRANTS_KEYCHAIN_H_
