// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/own_copy.h"

#include "ui/base/clipboard/clipboard.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <string_view>

#include "base/compiler_specific.h"
#include "base/strings/string_util_win.h"
#endif

namespace crescent {

namespace {

void WriteConfidential(const std::u16string& text) {
  ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
  writer.MarkAsConfidential();
  writer.WriteText(text);
}  // (written as the writer goes)

#if BUILDFLAG(IS_WIN)
const ClipboardCalls kSystemClipboard = {
    &WriteConfidential,
    [] {
      for (int tries = 0; tries < 5; ++tries) {  // (another program has it for a moment: as Chromium's own writer waits)
        if (::OpenClipboard(nullptr)) return true;
        ::Sleep(5);
      }
      return false;
    },
    [] { ::CloseClipboard(); },
    [] { return static_cast<uint32_t>(::GetClipboardSequenceNumber()); },
    [](const std::u16string& text) {
      const HANDLE data = ::GetClipboardData(CF_UNICODETEXT);
      const void* held = data ? ::GlobalLock(data) : nullptr;
      if (!held) return false;
      // SAFETY: GlobalSize is how much is at `held`, and the text ends at its first NUL or there.
      std::wstring_view there = UNSAFE_BUFFERS(std::wstring_view(static_cast<const wchar_t*>(held), ::GlobalSize(data) / sizeof(wchar_t)));
      there = there.substr(0, there.find(L'\0'));
      const bool same = there == base::AsWStringView(text);
      ::GlobalUnlock(data);
      return same;
    },
    [] { ::EmptyClipboard(); },
};
const ClipboardCalls* g_clipboard = &kSystemClipboard;
#endif

}  // namespace

#if BUILDFLAG(IS_WIN)

void SetClipboardCallsForTest(const ClipboardCalls* calls) {
  g_clipboard = calls ? calls : &kSystemClipboard;
}

void OwnCopy::Write(const std::u16string& text) {
  const uint32_t before = g_clipboard->sequence();
  g_clipboard->write(text);
  if (!g_clipboard->open()) return;  // (not seen to be there: left alone)
  // A write that failed changes nothing, and what was there is not this copy. A code of an earlier write that is still there stays remembered.
  if (g_clipboard->sequence() != before && g_clipboard->holds(text)) written_ = g_clipboard->sequence();
  g_clipboard->close();
}

bool OwnCopy::Remove() {
  if (!written_) return true;
  if (!g_clipboard->open()) return false;
  // Looked at and emptied under one taking of the clipboard: a copy made meanwhile cannot come between.
  if (g_clipboard->sequence() == *written_) g_clipboard->empty();
  g_clipboard->close();
  written_.reset();
  return true;
}

#else

void OwnCopy::Write(const std::u16string& text) {
  ui::Clipboard* clipboard = ui::Clipboard::GetForCurrentThread();
  const ui::ClipboardSequenceNumberToken before = clipboard->GetSequenceNumber(ui::ClipboardBuffer::kCopyPaste);
  WriteConfidential(text);
  const ui::ClipboardSequenceNumberToken after = clipboard->GetSequenceNumber(ui::ClipboardBuffer::kCopyPaste);
  if (after != before) written_ = after;  // (a write that failed changes nothing)
}

bool OwnCopy::Remove() {
  if (!written_) return true;
  ui::Clipboard* clipboard = ui::Clipboard::GetForCurrentThread();
  if (clipboard && clipboard->GetSequenceNumber(ui::ClipboardBuffer::kCopyPaste) == *written_) clipboard->Clear(ui::ClipboardBuffer::kCopyPaste);
  written_.reset();
  return true;
}

#endif

}  // namespace crescent
