// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <string>

#include "base/functional/callback_forward.h"
#include "ui/gfx/native_ui_types.h"

namespace content { class WebContents; }

namespace crescent::phone_sync {
enum class KitFileResult { kSaved, kCancelled, kFailed };

// Opens Save As for the current unconfirmed kit. Recheck the initiating UI's
// authority when the panel returns, before handing the kit to the file writer.
void SaveRecoveryKitFile(content::WebContents* contents, gfx::NativeWindow parent,
                         base::OnceCallback<bool()> still_authorized,
                         base::OnceCallback<void(KitFileResult)> done);
void SaveRecoveryKitFile(content::WebContents* contents, gfx::NativeWindow parent,
                         base::RepeatingCallback<std::string()> read_kit,
                         base::OnceCallback<bool()> still_authorized,
                         base::OnceCallback<void(KitFileResult)> done);
}  // namespace crescent::phone_sync
