// Copyright 2026 Crescent Authors. MIT License.
#ifndef CRESCENT_JOIN_PROMPT_H_
#define CRESCENT_JOIN_PROMPT_H_

#include <string>

#include "base/functional/callback.h"
#include "build/build_config.h"

namespace crescent::phone_sync {

// What the window says. `number` is what the asking device shows on its own screen, and `caption` the line above it; both are empty when there is none.
struct JoinPromptText {
  std::u16string title, text, caption, number;
};

// The size of the window, which is that of the Welcome window (Chromium's Profile picker): a question about who gets the library is not to be overlooked. Smaller on a screen it would fill.
inline constexpr int kJoinPromptWidth = 1024, kJoinPromptHeight = 758;
// How much of the screen's free area it takes at most.
inline constexpr double kJoinPromptShareOfScreen = 0.85;
// Below this height the icon, the letters and the gaps are smaller, or the contents would not fit.
inline constexpr int kJoinPromptCompactBelow = 640;

// The window a computer shows by itself when a device of the person's account asks to sync with it (phone_sync_model.h: AskToJoinText; cloud_account_policy.h: HostedJoinQuestionText): the
// app's icon, a title, what the device gets, the number to compare and Don’t Allow / Allow. It floats above every app and Space, never takes the keyboard from what the person is doing, and blocks nothing. One at a time: a new
// one takes the place of the one on screen, whose `answer` is then never run. `answer` runs once, from a fresh task.
void ShowJoinPrompt(const JoinPromptText& text, base::OnceCallback<void(bool allow)> answer);
// Takes it off the screen with no answer (the request ended, or was answered in Settings).
void CloseJoinPrompt();
#if BUILDFLAG(IS_WIN)
// For a test run only (phone_sync.cc): presses the window's own Allow or Don't Allow button, as Enter on it would. False, and nothing is answered, when there is no window on screen with that button.
bool PressJoinPromptButton(bool allow);
#endif

}  // namespace crescent::phone_sync

#endif  // CRESCENT_JOIN_PROMPT_H_
