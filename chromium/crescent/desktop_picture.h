// Copyright 2026 Crescent Authors. MIT License.
// The picture on this computer's desktop, for the background of a recording (crescent/page_recording_finish.h). It is read where it lies, on this computer, and only when the person chose it.
#ifndef CRESCENT_DESKTOP_PICTURE_H_
#define CRESCENT_DESKTOP_PICTURE_H_

#include <string>

#include "base/files/file_path.h"
#include "ui/gfx/native_ui_types.h"

namespace crescent {

// What the system says at once.
struct DesktopPictureAsk {
  base::FilePath file;  // empty when it names none
  std::string display;  // macOS: the id of the screen
  bool dark = false;    // macOS: some pictures have one for light and one for dark
  bool operator==(const DesktopPictureAsk&) const = default;
};
// Of the screen `window` is on, or of the main one. On the UI thread.
DesktopPictureAsk AskForDesktopPicture(gfx::NativeWindow window);

// The file that is really shown: a picture, or on macOS a film. Empty when there is none: only a colour, or something the system draws itself. Blocks. `support` is where the system keeps what
// it knows of the desktop: DesktopPictureFolder(), or another one in a test.
base::FilePath FindDesktopPicture(const DesktopPictureAsk& ask, const base::FilePath& support);
base::FilePath DesktopPictureFolder();

}  // namespace crescent

#endif  // CRESCENT_DESKTOP_PICTURE_H_
