// Copyright 2026 Crescent Authors. MIT License.
// An imported page that is another device's local file. Arc on an iPhone syncs items such as file:///private/var/mobile/Containers/... (a file in an iOS app's
// own folder); such an address can never open on a computer, so the import leaves it out and the "Imported pages" list does not show one that an earlier import
// kept. The address is judged as the browser reads it (GURL: dot segments and encoded dots resolved, "localhost" the same as no host), not by its text.
// Used by browser_import.cc and imported_state.cc; browser_import_smoke checks it.
#ifndef CRESCENT_OTHER_DEVICE_FILE_POLICY_H_
#define CRESCENT_OTHER_DEVICE_FILE_POLICY_H_

#include <string_view>

#include "url/gurl.h"

namespace crescent {

// True for a file: address on this host (no host, or localhost) whose canonical path is in iOS's /private/var/mobile/ or /var/mobile/. Any other file: address
// (a file of this computer, a file on another host) and every other scheme is false.
inline bool IsOtherDeviceLocalFile(std::string_view address) {
  const GURL url(address);
  if (!url.is_valid() || !url.SchemeIsFile()) return false;
  if (!url.host().empty() && url.host() != "localhost") return false;
  const std::string_view path = url.path();
  return path.starts_with("/private/var/mobile/") || path.starts_with("/var/mobile/");
}

}  // namespace crescent

#endif  // CRESCENT_OTHER_DEVICE_FILE_POLICY_H_
