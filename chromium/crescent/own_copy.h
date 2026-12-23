// Copyright 2026 Crescent Authors. MIT License.
// A secret this browser put on the clipboard for the person to carry, which should not stay there once it is no good: a pairing code. It is taken off only while the
// clipboard still holds that very copy; anything the person has copied since is theirs and stays. UI thread.
#ifndef CRESCENT_OWN_COPY_H_
#define CRESCENT_OWN_COPY_H_

#include <stdint.h>

#include <optional>
#include <string>

#include "build/build_config.h"
#if !BUILDFLAG(IS_WIN)
#include "ui/base/clipboard/clipboard_sequence_number_token.h"
#endif

namespace crescent {

#if BUILDFLAG(IS_WIN)
// What OwnCopy asks of the Windows clipboard, so that its smoke can stand in for it and the PC's own is not touched.
struct ClipboardCalls {
  void (*write)(const std::u16string&);  // a confidential copy (kept out of the clipboard's history and cloud copy)
  bool (*open)();                        // takes the clipboard: no program changes it until close(). False: another one has it.
  void (*close)();
  uint32_t (*sequence)();                // changes with everything that is put on the clipboard
  bool (*holds)(const std::u16string&);  // (while taken) its text is exactly this
  void (*empty)();                       // (while taken)
};
void SetClipboardCallsForTest(const ClipboardCalls* calls);  // nullptr puts the system's back
#endif

class OwnCopy {
 public:
  // Puts `text` on the clipboard. It is remembered as this browser's only when it got there.
  void Write(const std::u16string& text);
  // Empties the clipboard if nothing was copied after Write(). Safe to call when nothing was written. False: the clipboard could not be had just now, ask again.
  bool Remove();

 private:
#if BUILDFLAG(IS_WIN)
  std::optional<uint32_t> written_;
#else
  std::optional<ui::ClipboardSequenceNumberToken> written_;
#endif
};

}  // namespace crescent

#endif  // CRESCENT_OWN_COPY_H_
