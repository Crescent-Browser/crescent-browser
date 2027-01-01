// Copyright 2026 Crescent Authors. MIT License.
// A secret this browser put on the clipboard for the person to carry, which should not stay there once it is no good: a pairing code. It is taken off only while the
// clipboard still holds that very copy; anything the person has copied since is theirs and stays. UI thread.
#ifndef CRESCENT_OWN_COPY_H_
#define CRESCENT_OWN_COPY_H_

#include <stdint.h>

#include <string>

#include "build/build_config.h"
#if BUILDFLAG(IS_WIN)
#include <vector>
#else
#include <optional>

#include "ui/base/clipboard/clipboard_sequence_number_token.h"
#endif

namespace crescent {

#if BUILDFLAG(IS_WIN)
// What OwnCopy asks of the Windows clipboard, so that its smoke can stand in for it and the PC's own is not touched.
struct ClipboardCalls {
  void (*write)(const std::u16string&, uint64_t mark);  // a confidential copy (kept out of the clipboard's history and cloud copy), with `mark` beside the text, put there as one
  bool (*open)();                                       // takes the clipboard: no program changes it until close(). False: another one has it.
  void (*close)();
  bool (*marked)(uint64_t mark);                        // (while taken) what is there is the copy that was written with `mark`
  void (*empty)();                                      // (while taken)
};
void SetClipboardCallsForTest(const ClipboardCalls* calls);  // nullptr puts the system's back
#endif

class OwnCopy {
 public:
  OwnCopy();
  ~OwnCopy();

  // Puts `text` on the clipboard. On Windows the copy carries a random mark of its own, in a format of this browser's: another program's copy has none, also one of the same text.
  void Write(const std::u16string& text);
  // Empties the clipboard if nothing was copied after Write(). Safe to call when nothing was written. False: the clipboard could not be had just now, ask again.
  bool Remove();

 private:
#if BUILDFLAG(IS_WIN)
  std::vector<uint64_t> written_;  // the marks of the copies made since the last Remove(): a write that failed left the one before it there
#else
  std::optional<ui::ClipboardSequenceNumberToken> written_;
#endif
};

}  // namespace crescent

#endif  // CRESCENT_OWN_COPY_H_
