// Copyright 2026 Crescent Authors. MIT License.
// Whether Safe Browsing can protect anyone in this build. Its list updates,
// real-time lookups and download checks all need a Google API key. Crescent
// builds carry none (tools/chromium-args.gn), so unless a key is supplied at
// run time (the GOOGLE_API_KEY environment variable) protection cannot work.
// Crescent then reports Safe Browsing as off everywhere instead of showing
// protection that is not there. The user's stored choice is left untouched.
#pragma once
#include "google_apis/google_api_keys.h"

namespace crescent {

inline bool SafeBrowsingAvailable() {
  return google_apis::HasAPIKeyConfigured();
}

}  // namespace crescent
