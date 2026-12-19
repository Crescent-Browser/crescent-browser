// Copyright 2026 Crescent Authors. MIT License.
// The control channel in the running browser (control_service.h): what the service needs from Chromium, and where it starts and stops. Compiled into
// chrome/browser (patch 0013). macOS and Linux only.
#ifndef CRESCENT_CONTROL_BROWSER_H_
#define CRESCENT_CONTROL_BROWSER_H_

namespace base {
class FilePath;
}

namespace crescent {

// Starts the browser's one control service, after ConfigService. UI thread.
void StartControlService(const base::FilePath& user_data_dir);
// Stops it and removes its files, before ConfigService goes.
void StopControlService();

}  // namespace crescent

#endif  // CRESCENT_CONTROL_BROWSER_H_
