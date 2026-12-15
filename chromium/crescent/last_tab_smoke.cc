// Copyright 2026 Crescent Authors. MIT License.
#include <iostream>

#include "crescent/last_tab_policy.h"

int main() {
  using crescent::LastTabState;
  using crescent::WindowNeedsBlankTab;
  using W = crescent::LastTabWindow;
  using C = crescent::TabCloseKind;
  constexpr LastTabState page{true, false}, filler{true, true}, kept{false, false};
  int checks = 0, failures = 0;
  auto check = [&](const char* name, bool actual, bool expected) {
    ++checks;
    if (actual != expected) {
      std::cerr << "FAIL " << name << '\n';
      ++failures;
    }
  };
  check("only page, no registry required", WindowNeedsBlankTab(W::kNormal, C::kUser, {page}), true);
  check("whole split", WindowNeedsBlankTab(W::kNormal, C::kUser, {page, page}), true);
  check("sibling remains", WindowNeedsBlankTab(W::kNormal, C::kUser, {kept, page}), false);
  check("pin, Favorite or another Space remains", WindowNeedsBlankTab(W::kNormal, C::kUser, {page, kept}), false);
  check("second close", WindowNeedsBlankTab(W::kNormal, C::kUser, {filler}), false);
  check("only fillers", WindowNeedsBlankTab(W::kNormal, C::kUser, {filler, filler}), false);
  check("page and filler", WindowNeedsBlankTab(W::kNormal, C::kUser, {page, filler}), true);
  check("no tabs", WindowNeedsBlankTab(W::kNormal, C::kUser, {}), false);
  check("page closes itself", WindowNeedsBlankTab(W::kNormal, C::kPage, {page}), true);
  check("programmatic removal", WindowNeedsBlankTab(W::kNormal, C::kProgrammatic, {page}), false);
  check("window closing or application shutdown", WindowNeedsBlankTab(W::kNormal, C::kWindow, {page}), false);
  check("private or guest", WindowNeedsBlankTab(W::kPrivate, C::kUser, {page}), false);
  check("popup, app, devtools or Quick Window", WindowNeedsBlankTab(W::kOther, C::kUser, {page}), false);
  using crescent::LeftGeneratedBlank;
  using crescent::CanDeleteGeneratedBlank;
  using crescent::AddedSameDocumentEntry;
  check("replaceState allows pruning", AddedSameDocumentEntry(true, true, false), false);
  check("pushState cancels pruning", AddedSameDocumentEntry(true, false, false), true);
  check("new fragment cancels pruning", AddedSameDocumentEntry(true, false, false), true);
  check("history traversal adds no route", AddedSameDocumentEntry(true, false, true), false);
  check("cross-document commit adds no same-document route", AddedSameDocumentEntry(false, false, false), false);
  check("new main document", LeftGeneratedBlank(true, false, true, 1, 2), true);
  check("committed error document", LeftGeneratedBlank(true, false, true, 1, 3), true);
  check("same document", LeftGeneratedBlank(true, true, true, 1, 2), false);
  check("subframe commit", LeftGeneratedBlank(false, false, true, 1, 2), false);
  check("cancelled load or download", LeftGeneratedBlank(true, false, false, 1, 2), false);
  check("initial blank commit", LeftGeneratedBlank(true, false, true, 1, 1), false);
  check("exact marked entry", CanDeleteGeneratedBlank(1, 3, 1, true), true);
  check("first committed page survives overlap", CanDeleteGeneratedBlank(1, 3, 2, false), false);
  check("other marked entry survives", CanDeleteGeneratedBlank(1, 3, 2, true), false);
  check("unmarked entry survives", CanDeleteGeneratedBlank(1, 3, 1, false), false);
  check("Back raced pruning", CanDeleteGeneratedBlank(1, 1, 1, true), false);
  using crescent::BlendBlankPageBar;
  check("active generated filler blends", BlendBlankPageBar(true, true, true), true);
  check("inactive filler", BlendBlankPageBar(false, true, true), false);
  check("ordinary new tab", BlendBlankPageBar(true, false, true), false);
  check("touched generated tab", BlendBlankPageBar(true, true, false), false);
  std::cout << checks << " checks, " << failures << " failures\n";
  return failures != 0;
}
