// Copyright 2026 Crescent Authors. MIT License.
// Keeps Little Crescent windows in sight in Mission Control (mission_control_policy.h has the why and the rules).
#pragma once

#include "ui/gfx/native_ui_types.h"

namespace crescent {

// `window` is a Little Crescent window: from now until it closes, it comes in front of Crescent's larger windows while Mission Control is open.
void KeepInSightInMissionControl(gfx::NativeWindow window);

}  // namespace crescent
