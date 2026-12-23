// Copyright 2026 Crescent Authors. MIT License.
// Keep Loaded and Unload rules, checked without a browser.
#include <iostream>

#include "base/check.h"
#include "crescent/residency_policy.h"

namespace {
using crescent::ResidencyFacts;
using crescent::UnloadBlock;

void Residency() {
  const ResidencyFacts idle;
  CHECK(!crescent::ManualUnloadBlock(idle));
  CHECK(!crescent::AutomaticUnloadBlock(idle));

  // Keep Loaded stops everything except the user's own Unload on that tab.
  ResidencyFacts kept;
  kept.kept_loaded = true;
  CHECK(!crescent::ManualUnloadBlock(kept));
  CHECK(crescent::AutomaticUnloadBlock(kept) == UnloadBlock::kKeptLoaded);
  CHECK(!crescent::ClosingPinUnloadsPage(true));
  CHECK(crescent::ClosingPinUnloadsPage(false));

  // Protected regardless, even from an explicit Unload, and even when kept.
  struct Case { bool ResidencyFacts::* field; UnloadBlock block; };
  for (const Case c : {Case{&ResidencyFacts::visible, UnloadBlock::kVisible},
                       Case{&ResidencyFacts::visible_split_pane, UnloadBlock::kVisibleSplitPane},
                       Case{&ResidencyFacts::capturing, UnloadBlock::kCapturing},
                       Case{&ResidencyFacts::picture_in_picture, UnloadBlock::kPictureInPicture},
                       Case{&ResidencyFacts::playing_media, UnloadBlock::kPlayingMedia},
                       Case{&ResidencyFacts::edited, UnloadBlock::kEdited},
                       Case{&ResidencyFacts::beforeunload, UnloadBlock::kBeforeUnload}}) {
    for (bool keep : {false, true}) {
      ResidencyFacts f;
      f.kept_loaded = keep;
      f.*c.field = true;
      CHECK(crescent::ManualUnloadBlock(f) == c.block);
      CHECK(crescent::AutomaticUnloadBlock(f) == c.block);
      CHECK(!crescent::UnloadBlockLabel(c.block).empty());
    }
  }
  // A Peek goes with the page under it: nothing unloads that page on its own, and the person's own Unload still may.
  ResidencyFacts peeked;
  peeked.owns_peek = true;
  CHECK(!crescent::ManualUnloadBlock(peeked));
  CHECK(crescent::AutomaticUnloadBlock(peeked) == UnloadBlock::kOwnsPeek);
  CHECK(!crescent::UnloadBlockLabel(UnloadBlock::kOwnsPeek).empty());
  // Nothing to unload.
  ResidencyFacts gone;
  gone.loaded = false;
  CHECK(crescent::ManualUnloadBlock(gone) == UnloadBlock::kNotLoaded);
  // Reported in a fixed order: on screen first.
  ResidencyFacts busy;
  busy.visible = true;
  busy.playing_media = true;
  busy.edited = true;
  CHECK(crescent::ManualUnloadBlock(busy) == UnloadBlock::kVisible);
  // A rule's archive time waits for anything that keeps a page from being released.
  CHECK(!crescent::ArchiveByRuleWaits(ResidencyFacts()));
  for (auto member : {&ResidencyFacts::visible, &ResidencyFacts::visible_split_pane, &ResidencyFacts::capturing, &ResidencyFacts::picture_in_picture,
                      &ResidencyFacts::playing_media, &ResidencyFacts::edited, &ResidencyFacts::beforeunload, &ResidencyFacts::kept_loaded, &ResidencyFacts::owns_peek}) {
    ResidencyFacts f;
    f.*member = true;
    CHECK(crescent::ArchiveByRuleWaits(f));
    // Unloaded or not: that alone decides nothing.
    f.loaded = false;
    CHECK(crescent::ArchiveByRuleWaits(f));
  }
  ResidencyFacts unloaded;
  unloaded.loaded = false;
  CHECK(!crescent::ArchiveByRuleWaits(unloaded));
  std::cout << "RESIDENCY_POLICY_PASS\n";
}
}  // namespace

int main() {
  Residency();
  return 0;
}
