// Copyright 2026 Crescent Authors. MIT License.
// A secret this browser copied is taken off the clipboard only while it is still there (crescent/own_copy.h). The clipboard is a stand-in: the PC's own is not touched.
#include <cstdio>
#include <iostream>
#include <optional>
#include <string>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_executor.h"
#include "crescent/own_copy.h"
#include "ui/base/clipboard/test/test_clipboard.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* name) {
  ++g_checks;
  if (condition) return;
  ++g_failures;
  std::cerr << "FAIL: " << name << "\n";
}

std::u16string Held() {
  std::u16string held;
  base::RunLoop loop;
  ui::Clipboard::GetForCurrentThread()->ReadText(ui::ClipboardBuffer::kCopyPaste, std::nullopt, base::BindOnce(
      [](std::u16string* held, base::OnceClosure quit, std::u16string text) {
        *held = std::move(text);
        std::move(quit).Run();
      }, &held, loop.QuitClosure()));
  loop.Run();
  return held;
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  base::SingleThreadTaskExecutor executor;
  ui::TestClipboard::CreateForCurrentThread();
  crescent::OwnCopy copy;
  copy.Remove();
  Check(Held().empty(), "nothing written, nothing to remove");
  copy.Write(u"crescent://pair/one");
  Check(Held() == u"crescent://pair/one", "the code is on the clipboard");
  copy.Remove();
  Check(Held().empty(), "and is taken off when it ends");

  copy.Write(u"crescent://pair/two");
  {
    ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
    writer.WriteText(u"the person's own");
  }
  copy.Remove();
  Check(Held() == u"the person's own", "what was copied after it is left");

  copy.Write(u"crescent://pair/three");
  {
    ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
    writer.WriteText(u"crescent://pair/three");
  }
  copy.Remove();
  Check(Held() == u"crescent://pair/three", "also the same text copied again by the person: it is theirs now");
  ui::Clipboard::DestroyClipboardForCurrentThread();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
