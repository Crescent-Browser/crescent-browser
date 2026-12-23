// Copyright 2026 Crescent Authors. MIT License.
// A secret this browser copied is taken off the clipboard only while it is still there (crescent/own_copy.h). The clipboard is a stand-in: the PC's own is not touched.
#include <cstdio>
#include <iostream>
#include <string>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "build/build_config.h"
#include "crescent/own_copy.h"

#if !BUILDFLAG(IS_WIN)
#include <optional>

#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_executor.h"
#include "ui/base/clipboard/clipboard.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/base/clipboard/test/test_clipboard.h"
#endif

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* name) {
  ++g_checks;
  if (condition) return;
  ++g_failures;
  std::cerr << "FAIL: " << name << "\n";
}

#if BUILDFLAG(IS_WIN)

struct Fake {
  std::u16string held;
  uint32_t sequence = 1;
  int taken = 0;
  bool write_fails = false, held_by_another = false;
  const char16_t* copied_as_taken = nullptr;  // what another program copies just before the clipboard is ours
};
Fake& g_fake = *new Fake();  // (never destroyed: a smoke has no use for an exit-time destructor)

// Any program's copy.
void Copy(const std::u16string& text) {
  g_fake.held = text;
  ++g_fake.sequence;
}
std::u16string Held() { return g_fake.held; }

const crescent::ClipboardCalls kStandIns = {
    [](const std::u16string& text) {
      if (!g_fake.write_fails) Copy(text);
    },
    [] {
      if (g_fake.copied_as_taken) {
        Copy(g_fake.copied_as_taken);
        g_fake.copied_as_taken = nullptr;
      }
      if (g_fake.held_by_another) return false;
      ++g_fake.taken;
      return true;
    },
    [] { --g_fake.taken; },
    [] { return g_fake.sequence; },
    [](const std::u16string& text) { return g_fake.held == text; },
    [] { Copy(std::u16string()); },
};

void StandIn() { crescent::SetClipboardCallsForTest(&kStandIns); }

// What can only be arranged with the stand-in: a write that fails, a copy that lands as the clipboard is taken, and a clipboard another program has.
void Contended() {
  g_fake = Fake();
  crescent::OwnCopy copy;
  Copy(u"the person's own");
  g_fake.write_fails = true;
  copy.Write(u"crescent://pair/four");
  copy.Remove();
  Check(Held() == u"the person's own", "a write that failed owns nothing");

  g_fake.write_fails = false;
  copy.Write(u"crescent://pair/five");
  g_fake.write_fails = true;
  copy.Write(u"crescent://pair/six");
  copy.Remove();
  Check(Held().empty(), "an earlier code that is still there is still ours");

  g_fake.write_fails = false;
  copy.Write(u"crescent://pair/seven");
  g_fake.copied_as_taken = u"copied just then";
  copy.Remove();
  Check(Held() == u"copied just then", "what is copied as the clipboard is taken is left");

  g_fake.copied_as_taken = u"copied at once";
  copy.Write(u"crescent://pair/eight");
  copy.Remove();
  Check(Held() == u"copied at once", "also right after the code was written");

  copy.Write(u"crescent://pair/nine");
  g_fake.held_by_another = true;
  Check(!copy.Remove() && Held() == u"crescent://pair/nine", "a clipboard another program has is asked for again later");
  g_fake.held_by_another = false;
  Check(copy.Remove() && Held().empty(), "and then the code is taken off");
  Check(g_fake.taken == 0, "every taking of the clipboard is given up again");
}

#else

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

void Copy(const std::u16string& text) {
  ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
  writer.WriteText(text);
}

void StandIn() { ui::TestClipboard::CreateForCurrentThread(); }

#endif

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
#if !BUILDFLAG(IS_WIN)
  base::SingleThreadTaskExecutor executor;
#endif
  StandIn();
  crescent::OwnCopy copy;
  copy.Remove();
  Check(Held().empty(), "nothing written, nothing to remove");
  copy.Write(u"crescent://pair/one");
  Check(Held() == u"crescent://pair/one", "the code is on the clipboard");
  copy.Remove();
  Check(Held().empty(), "and is taken off when it ends");

  copy.Write(u"crescent://pair/two");
  Copy(u"the person's own");
  copy.Remove();
  Check(Held() == u"the person's own", "what was copied after it is left");

  copy.Write(u"crescent://pair/three");
  Copy(u"crescent://pair/three");
  copy.Remove();
  Check(Held() == u"crescent://pair/three", "also the same text copied again by the person: it is theirs now");
#if BUILDFLAG(IS_WIN)
  Contended();
#else
  ui::Clipboard::DestroyClipboardForCurrentThread();
#endif
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
