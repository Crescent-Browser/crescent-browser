// Copyright 2026 Crescent Authors. MIT License.
#ifndef CRESCENT_PAGE_RECORDER_INPUT_H_
#define CRESCENT_PAGE_RECORDER_INPUT_H_

namespace crescent {

// The process that posted the system event being handled now, when it is another one: computer-use tools post clicks and keys to the browser. 0 for the person's own, and when it is not known.
int SenderOfSystemEvent();

}  // namespace crescent

#endif  // CRESCENT_PAGE_RECORDER_INPUT_H_
