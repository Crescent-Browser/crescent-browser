// Copyright 2026 Crescent Authors. MIT License.
// Two small rules of a saved tab group whose close stops (crescent/closing_groups.h), reproduced as models because the browser's code cannot run here:
//  - the note kept for a close is gone when the close ends, by the group closing for good or being removed, as well as when it stops (every order of up to four of the events);
//  - a tab that stays, with no saved tab of its own, is saved at its own address, so that taking the group up again does not take the tab to another one (a second "Leave site?").
//   closing_groups_smoke [--never-forgets] [--other-address]
// The switches model the browser before each fix, to show what the checks catch: --never-forgets (a close that ends for good keeps its note until the browser quits) and
// --other-address (a staying tab at an address saved groups cannot sync is saved at the new tab page).
#include <array>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "base/command_line.h"
#include "crescent/closing_groups.h"
#include "url/gurl.h"

namespace {

int g_checks = 0;
int g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failures <= 12) std::cout << "FAIL " << what << std::endl;
}

bool g_never_forgets = false;
bool g_other_address = false;

// The part of the browser's calls that touch the notes (browser_tab_strip_model_delegate.cc WillCloseGroup, tab_strip_model.cc GroupCloseStopped and NotifyTabGroupClosed).
enum class Step { kBeginA, kBeginB, kStopA, kStopB, kCloseA, kCloseB };
constexpr auto kStepNames = std::to_array<const char*>({"begin A", "begin B", "stop A", "stop B", "close A", "close B"});

void Orders() {
  const std::vector<std::string> groups = {"A", "B"};
  const int kSteps = 6;
  int cases = 0;
  for (int length = 1; length <= 4; ++length) {
    std::vector<int> at(static_cast<size_t>(length), 0);
    while (true) {
      crescent::ClosingGroups<std::string, int> notes;
      std::set<std::string> closing;  // the closes under way
      std::string order;
      bool ok = true;
      for (const int number : at) {
        const std::string group = groups[static_cast<size_t>(number % 2)];
        order += std::string(order.empty() ? "" : ", ") + kStepNames[static_cast<size_t>(number)];
        switch (static_cast<Step>(number)) {
          case Step::kBeginA:
          case Step::kBeginB:
            notes.Begin(group, 1);
            closing.insert(group);
            break;
          case Step::kStopA:
          case Step::kStopB: {
            const bool had = notes.Stopped(group).has_value();
            if (had != closing.contains(group)) ok = false;
            closing.erase(group);
            break;
          }
          case Step::kCloseA:
          case Step::kCloseB:
            if (!g_never_forgets) notes.Gone(group);
            closing.erase(group);
            break;
        }
        // A note is only for a close that is under way: never more of them.
        if (notes.size() != closing.size()) ok = false;
      }
      ++cases;
      Check(ok, "a note is kept only while its close is under way [" + order + "]");
      int digit = length - 1;
      while (digit >= 0 && ++at[static_cast<size_t>(digit)] == kSteps) at[static_cast<size_t>(digit--)] = 0;
      if (digit < 0) break;
    }
  }
  Check(cases == 6 + 36 + 216 + 1296, "every order of up to four steps was run (" + std::to_string(cases) + " cases)");
}

// What saved groups can sync: web pages (IsURLValidForSavedTabGroups, modelled).
bool Syncable(const GURL& url) { return url.SchemeIsHTTPOrHTTPS(); }

GURL AddressSaved(const GURL& visible) {
  const GURL new_tab("chrome://newtab/");
  return g_other_address ? (Syncable(visible) ? visible : new_tab) : crescent::StayingTabAddress(visible, new_tab);
}

void Addresses() {
  for (const char* spec : {"https://example.test/a", "file:///tmp/a.html", "chrome-extension://abcdefghijklmnopabcdefghijklmnop/page.html", "chrome://settings/"}) {
    const GURL visible(spec);
    const GURL saved = AddressSaved(visible);
    Check(saved == visible, std::string("a staying tab at ") + spec + " is saved at that address, not at " + saved.spec());
    // Taking the group up again goes to the saved address only when it differs from the tab's: then the page would be left, and asked about.
    Check(saved == visible, std::string("taking the group up again leaves ") + spec + " where it is");
  }
  Check(AddressSaved(GURL()) == GURL("chrome://newtab/"), "a tab with no address is saved at the new tab page");
}

}  // namespace

int main(int argc, char** argv) {
  base::CommandLine::Init(argc, argv);
  const auto* command = base::CommandLine::ForCurrentProcess();
  g_never_forgets = command->HasSwitch("never-forgets");
  g_other_address = command->HasSwitch("other-address");
  Orders();
  Addresses();
  std::cout << g_checks << " checks, " << g_failures << " failures" << std::endl;
  if (g_failures) return 1;
  std::cout << "CLOSING_GROUPS_PASS (" << g_checks << " checks)" << std::endl;
  return 0;
}
