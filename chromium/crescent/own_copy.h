// Copyright 2026 Crescent Authors. MIT License.
// A secret this browser put on the clipboard for the person to carry, which should not stay there once it is no good: a pairing code. It is taken off only while the
// clipboard still holds that very copy; anything the person has copied since is theirs and stays. UI thread.
#ifndef CRESCENT_OWN_COPY_H_
#define CRESCENT_OWN_COPY_H_

#include <optional>
#include <string>

#include "ui/base/clipboard/clipboard.h"
#include "ui/base/clipboard/clipboard_sequence_number_token.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"

namespace crescent {

class OwnCopy {
 public:
  // Puts `text` on the clipboard, marked confidential (kept out of the clipboard's history and cloud copy).
  void Write(const std::u16string& text) {
    {
      ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
      writer.MarkAsConfidential();
      writer.WriteText(text);
    }  // (written as the writer goes)
    written_ = ui::Clipboard::GetForCurrentThread()->GetSequenceNumber(ui::ClipboardBuffer::kCopyPaste);
  }

  // Empties the clipboard if nothing was copied after Write(). Safe to call when nothing was written.
  void Remove() {
    if (!written_) return;
    ui::Clipboard* clipboard = ui::Clipboard::GetForCurrentThread();
    if (clipboard && clipboard->GetSequenceNumber(ui::ClipboardBuffer::kCopyPaste) == *written_) clipboard->Clear(ui::ClipboardBuffer::kCopyPaste);
    written_.reset();
  }

 private:
  std::optional<ui::ClipboardSequenceNumberToken> written_;
};

}  // namespace crescent

#endif  // CRESCENT_OWN_COPY_H_
