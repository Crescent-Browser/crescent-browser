// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <string>

#include "base/files/file_path.h"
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

// Welcome's "Download Recovery Kit": writes the current unconfirmed kit straight into the browser's download folder (DownloadPrefs::DownloadPath), with no panel. The file's name is
// the first of recovery_kit_name.h's that nothing has (an earlier file is never replaced), its mode is owner-only (0600) and it appears whole or not at all. The kit is read, then
// `still_authorized` is asked (as it is when the Save panel returns, here at once: there is no panel), and only then is anything written. `done` gets kSaved with the file's path, or
// kFailed with an empty path (kCancelled is never answered: there is no panel). It does not confirm the kit and changes nothing about the Hub.
void DownloadRecoveryKitFile(content::WebContents* contents,
                             base::OnceCallback<bool()> still_authorized,
                             base::OnceCallback<void(KitFileResult, base::FilePath)> done);
void DownloadRecoveryKitFile(content::WebContents* contents,
                             base::RepeatingCallback<std::string()> read_kit,
                             base::OnceCallback<bool()> still_authorized,
                             base::OnceCallback<void(KitFileResult, base::FilePath)> done);
}  // namespace crescent::phone_sync
