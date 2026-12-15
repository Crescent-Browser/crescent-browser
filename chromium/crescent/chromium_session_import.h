// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <string_view>
#include "base/values.h"
namespace crescent {
// Decode only supported unencrypted SNSS commands (an encrypted file is first
// rewritten by DecryptChromiumSession). Project URLs, titles, organization and
// layout; never retain form state or session-storage IDs. Other browsers' own
// commands (ids Chromium's replay doesn't know, or knows with another
// payload) are skipped and counted in "skipped_commands".
base::DictValue DecodeChromiumSession(std::string_view bytes);
}
