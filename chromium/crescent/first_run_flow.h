// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <memory>
#include "chrome/browser/ui/profiles/profile_picker.h"
#include "chrome/browser/ui/views/profiles/profile_picker_web_contents_host.h"

class ProfileManagementFlowController;
class ProfilePickerWebContentsHost;

namespace crescent {
std::unique_ptr<ProfileManagementFlowController> CreateFirstRunFlow(
    ProfilePickerWebContentsHost* host, ClearHostClosure close,
    ProfilePicker::FirstRunExitedCallback exited);
}  // namespace crescent
