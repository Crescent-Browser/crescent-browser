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
  // The Close Tab key and "−": a pin unloads, one kept loaded and a Favorite are only left. Asked for in the menu, each unloads.
  CHECK(crescent::ClosingPinUnloadsPage(/*kept_loaded=*/false, /*favorite=*/false, /*asked=*/false));
  CHECK(!crescent::ClosingPinUnloadsPage(true, false, false));
  CHECK(!crescent::ClosingPinUnloadsPage(false, true, false));
  for (bool keep : {false, true})
    for (bool favorite : {false, true}) CHECK(crescent::ClosingPinUnloadsPage(keep, favorite, /*asked=*/true));

  // A Favorite that was opened is never unloaded on its own. By hand it is, also on screen or with its music on; what a person could lose still holds it.
  ResidencyFacts favorite;
  favorite.favorite = true;
  CHECK(crescent::AutomaticUnloadBlock(favorite) == UnloadBlock::kFavorite);
  CHECK(!crescent::UnloadBlockLabel(UnloadBlock::kFavorite).empty());
  favorite.visible = favorite.playing_media = true;
  CHECK(!crescent::ManualUnloadBlock(favorite));
  CHECK(crescent::AutomaticUnloadBlock(favorite) == UnloadBlock::kVisible);
  favorite.edited = true;
  CHECK(crescent::ManualUnloadBlock(favorite) == UnloadBlock::kEdited);
  // One nobody opened has nothing to keep.
  favorite.loaded = false;
  CHECK(crescent::ManualUnloadBlock(favorite) == UnloadBlock::kNotLoaded);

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
  std::cout << "RESIDENCY_POLICY_PASS\n";
}
}  // namespace

int main() {
  Residency();
  return 0;
}
