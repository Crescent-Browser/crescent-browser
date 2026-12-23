// Copyright 2026 Crescent Authors. MIT License.
// A secret this browser copied is taken off the clipboard only while it is still there (crescent/own_copy.h). The clipboard is a stand-in, and on Windows, for the system's
// own calls, the clipboard of a window station made for this test: the PC's own is not touched.
#include <cstdio>
#include <iostream>
#include <string>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "build/build_config.h"
#include "crescent/own_copy.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <string_view>

#include "base/compiler_specific.h"
#include "base/message_loop/message_pump_type.h"
#include "base/task/single_thread_task_executor.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "ui/base/clipboard/clipboard.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#endif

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
  uint64_t mark = 0;  // the mark of this browser's copy that is there; no other program's copy has one
  int taken = 0;
  bool write_fails = false, held_by_another = false;
  const char16_t* copied_as_taken = nullptr;     // what another program copies just before the clipboard is ours
  const char16_t* copied_after_write = nullptr;  // and right after the write, before anything else looks
};
Fake& g_fake = *new Fake();  // (never destroyed: a smoke has no use for an exit-time destructor)

// Any program's copy.
void Copy(const std::u16string& text) {
  g_fake.held = text;
  g_fake.mark = 0;
}
std::u16string Held() { return g_fake.held; }

const crescent::ClipboardCalls kStandIns = {
    [](const std::u16string& text, uint64_t mark) {
      if (!g_fake.write_fails) {
        Copy(text);
        g_fake.mark = mark;
      }
      if (g_fake.copied_after_write) Copy(g_fake.copied_after_write);
      g_fake.copied_after_write = nullptr;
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
    [](uint64_t mark) { return g_fake.mark == mark; },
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

  g_fake.copied_after_write = u"crescent://pair/between";
  copy.Write(u"crescent://pair/between");
  copy.Remove();
  Check(Held() == u"crescent://pair/between", "the same text copied by another program right after the write is theirs");

  copy.Write(u"crescent://pair/nine");
  g_fake.held_by_another = true;
  Check(!copy.Remove() && Held() == u"crescent://pair/nine", "a clipboard another program has is asked for again later");
  g_fake.held_by_another = false;
  Check(copy.Remove() && Held().empty(), "and then the code is taken off");
  Check(g_fake.taken == 0, "every taking of the clipboard is given up again");
}

std::wstring SystemText() {
  std::wstring text;
  if (!::OpenClipboard(nullptr)) return L"(not opened)";
  if (const HANDLE data = ::GetClipboardData(CF_UNICODETEXT)) {
    if (const void* held = ::GlobalLock(data)) {
      // SAFETY: CF_UNICODETEXT ends with a NUL.
      text = UNSAFE_BUFFERS(std::wstring(static_cast<const wchar_t*>(held)));
      ::GlobalUnlock(data);
    }
  }
  ::CloseClipboard();
  return text;
}

// Whether this process is on a window station that is not the person's (theirs is always "WinSta0").
bool OffThePersonsStation() {
  wchar_t name[256] = {};
  DWORD needed = 0;
  return ::GetUserObjectInformationW(::GetProcessWindowStation(), UOI_NAME, name, sizeof(name), &needed) && std::wstring_view(name) != L"WinSta0";
}

// The system's own calls. Every window station has a clipboard of its own, so on one made here the PC's clipboard is out of reach.
void SystemClipboard() {
  const HWINSTA persons = ::GetProcessWindowStation();
  const HDESK persons_desktop = ::GetThreadDesktop(::GetCurrentThreadId());
  const HWINSTA station = ::CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
  const bool moved = station && ::SetProcessWindowStation(station);
  const HDESK desktop = moved ? ::CreateDesktopW(L"crescent_own_copy_smoke", nullptr, nullptr, 0, GENERIC_ALL, nullptr) : nullptr;
  if (desktop && ::SetThreadDesktop(desktop) && OffThePersonsStation()) {
    {
      base::ThreadPoolInstance::CreateAndStartWithDefaultParams("own_copy_smoke");  // (the system's clipboard reads on it; started here, so its threads are on this station)
      base::SingleThreadTaskExecutor executor(base::MessagePumpType::UI);
      crescent::SetClipboardCallsForTest(nullptr);
      crescent::OwnCopy copy;
      copy.Write(u"crescent://pair/system");
      Check(SystemText() == L"crescent://pair/system", "the system's clipboard has the code");
      Check(copy.Remove() && SystemText().empty(), "and it is taken off by its mark");
      copy.Write(u"crescent://pair/system");
      {
        ui::ScopedClipboardWriter other(ui::ClipboardBuffer::kCopyPaste);  // (as another program copies: the text alone)
        other.WriteText(u"crescent://pair/system");
      }
      Check(copy.Remove() && SystemText() == L"crescent://pair/system", "the same text copied by another has no mark and stays");
      ui::Clipboard::DestroyClipboardForCurrentThread();
    }
    std::puts("the system's clipboard calls: checked on a window station of this test's own");
  } else {
    std::puts("the system's clipboard calls: NOT checked, no window station of its own could be made here");
  }
  if (persons_desktop) ::SetThreadDesktop(persons_desktop);
  if (persons) ::SetProcessWindowStation(persons);
  if (desktop) ::CloseDesktop(desktop);
  if (station) ::CloseWindowStation(station);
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
  SystemClipboard();
#else
  ui::Clipboard::DestroyClipboardForCurrentThread();
#endif
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
