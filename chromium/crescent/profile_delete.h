// Copyright 2026 Crescent Authors. MIT License.
// Deleting a Profile (docs/plans/profile-settings-parity.md, decisions A1 to A3). Every way of deleting one comes here: Settings > Profiles > Remove, the undo of an imported Profile, and
// Chromium's own Profile picker (patched to open this dialog), so that no code but this calls webui::DeleteProfileAtPath. Compiled with the browser view (profile_delete_view.cc).
#ifndef CRESCENT_PROFILE_DELETE_H_
#define CRESCENT_PROFILE_DELETE_H_

#include <string>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "ui/gfx/native_ui_types.h"

namespace crescent {

// Asks what happens to the Profile's Spaces (when it holds more than an empty Home), tells what goes with it (Spaces, pins, open tabs, saved passwords, extensions) and asks for the
// Profile's name to be typed before "Delete Profile" works; then moves the Spaces, sends the browser's state once and deletes. `parent` is the window the dialog belongs to.
// The last Profile is refused here, whoever asks. `intro`, when given, is a short paragraph at the top of the dialog (the undo of an imported Profile says what it removes).
void ShowDeleteProfileDialog(gfx::NativeWindow parent, const base::FilePath& profile_path, const std::u16string& intro = std::u16string());

// What follows a yes (the typed name already checked, or a question of the caller's own, as the undo of an imported Profile has): the send before the delete, then the delete, told to phone
// sync so that the Profile is forgotten in its record once the deletion is certain and not before. `done` runs with true when the Profile was deleted and false when it was not (a page
// answered "Leave site?" with Stay, or the person said no to deleting without the send).
void DeleteProfileAfterConfirmation(gfx::NativeWindow parent, const base::FilePath& profile_path, base::OnceCallback<void(bool)> done = {});

// Whether the Profile's deletion has been confirmed and is neither certain nor called off yet. No Space is moved into such a Profile (it would be deleted with it), whoever asks: the menu's
// Set Profile, the delete flow of another Profile, the Library.
bool IsProfileBeingDeleted(const base::FilePath& profile_path);

// A short note over `parent` with an OK button (a Space that cannot be moved says why).
void ShowProfileNote(gfx::NativeWindow parent, const std::u16string& title, const std::u16string& message);

// A deletion Chromium scheduled itself (an account policy that forbids the signed-in account, a failed sign-in) never passes through the dialog and its in-progress mark: it takes the Profile's place
// when it is scheduled (ProfileDeletionObserver::OnProfileDeletionScheduled) and gives it up when it is called off or certain (from then the Profile is marked for deletion, which
// IsProfileBeingDeleted asks as well). A Profile Crescent's own dialog is deleting already has its mark and is left as it is.
void NoteChromiumDeletionScheduled(const base::FilePath& profile_path);
void NoteChromiumDeletionEnded(const base::FilePath& profile_path);

}  // namespace crescent

#endif  // CRESCENT_PROFILE_DELETE_H_
