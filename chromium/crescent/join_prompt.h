// Copyright 2026 Crescent Authors. MIT License.
#ifndef CRESCENT_JOIN_PROMPT_H_
#define CRESCENT_JOIN_PROMPT_H_

#include <string>

#include "base/functional/callback.h"

namespace crescent::phone_sync {

// The small window a Hub Mac shows by itself when a device of the person's account asks to sync with it (phone_sync_model.h: AskToJoinText), like macOS's own window for a new sign-in: the
// app's icon, a title, two lines and Don’t Allow / Allow. It floats above every app and Space, never takes the keyboard from what the person is doing, and blocks nothing. One at a time: a new
// one takes the place of the one on screen, whose `answer` is then never run. `answer` runs once, from a fresh task.
void ShowJoinPrompt(const std::u16string& title, const std::u16string& text, base::OnceCallback<void(bool allow)> answer);
// Takes it off the screen with no answer (the request ended, or was answered in Settings).
void CloseJoinPrompt();

}  // namespace crescent::phone_sync

#endif  // CRESCENT_JOIN_PROMPT_H_
