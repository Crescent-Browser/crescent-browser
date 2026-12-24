// Copyright 2026 Crescent Authors. MIT License.
// QA only: --crescent-legacy-pin-motion brings back how v0.1.5 moved a page that Cmd+D (or a menu) pinned or unpinned: a row fading out
// of one list and another fading in to the other, the sound at once. Without it the same row glides from where it was to where it
// goes. For measuring one against the other (tools/pin-frames-report.mjs); nothing else reads it.
#pragma once

#include "base/command_line.h"

namespace crescent {

inline bool LegacyPinMotion() {
  static const bool legacy = base::CommandLine::ForCurrentProcess()->HasSwitch("crescent-legacy-pin-motion");
  return legacy;
}

}  // namespace crescent
