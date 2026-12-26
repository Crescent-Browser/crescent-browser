// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/own_copy.h"

#include "ui/base/clipboard/clipboard.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <objidl.h>

#include <algorithm>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/pickle.h"
#include "base/rand_util.h"
#include "ui/base/clipboard/clipboard_format_type.h"
#endif

namespace crescent {

namespace {

#if !BUILDFLAG(IS_WIN)
void WriteConfidential(const std::u16string& text) {
  ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
  writer.MarkAsConfidential();
  writer.WriteText(text);
}  // (written as the writer goes)
#else
// The format beside the text that says which copy it is.
ui::ClipboardFormatType MarkFormat() {
  return ui::ClipboardFormatType::CustomPlatformType("Crescent Own Copy");
}

base::Pickle MarkOf(uint64_t mark) {
  base::Pickle pickle;
  pickle.WriteUInt64(mark);
  return pickle;
}

const ClipboardCalls kSystemClipboard = {
    [](const std::u16string& text, uint64_t mark) {
      ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
      writer.MarkAsConfidential();
      writer.WriteText(text);
      writer.WritePickledData(MarkOf(mark), MarkFormat());
    },  // (all of it is written as the writer goes, under one taking of the clipboard)
    [] {
      for (int tries = 0; tries < 5; ++tries) {  // (another program has it for a moment: as Chromium's own writer waits)
        if (::OpenClipboard(nullptr)) return true;
        ::Sleep(5);
      }
      return false;
    },
    [] { ::CloseClipboard(); },
    [](uint64_t mark) {
      const HANDLE data = ::GetClipboardData(MarkFormat().ToFormatEtc().cfFormat);
      const void* held = data ? ::GlobalLock(data) : nullptr;
      if (!held) return false;
      // SAFETY: GlobalSize is how much is at `held`.
      const auto there = UNSAFE_BUFFERS(base::span(static_cast<const uint8_t*>(held), ::GlobalSize(data)));
      const base::Pickle wanted = MarkOf(mark);
      // (the memory may be longer than what was put in it)
      const bool same = there.size() >= wanted.size() && std::ranges::equal(there.first(wanted.size()), wanted.AsBytes());
      ::GlobalUnlock(data);
      return same;
    },
    [] { ::EmptyClipboard(); },
};
const ClipboardCalls* g_clipboard = &kSystemClipboard;
#endif

}  // namespace

OwnCopy::OwnCopy() = default;
OwnCopy::~OwnCopy() = default;

#if BUILDFLAG(IS_WIN)

void SetClipboardCallsForTest(const ClipboardCalls* calls) {
  g_clipboard = calls ? calls : &kSystemClipboard;
}

void OwnCopy::Write(const std::u16string& text) {
  written_.push_back(base::RandUint64());
  g_clipboard->write(text, written_.back());  // (whether it got there is seen when it is taken off)
}

bool OwnCopy::Remove() {
  if (written_.empty()) return true;
  if (!g_clipboard->open()) return false;
  // Looked at and emptied under one taking of the clipboard: a copy made meanwhile cannot come between.
  if (std::ranges::any_of(written_, g_clipboard->marked)) g_clipboard->empty();
  g_clipboard->close();
  written_.clear();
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
