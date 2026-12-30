// Copyright 2026 Crescent Authors. MIT License.
// Keep Loaded and Unload rules, checked without a browser.
#include <iostream>

#include "base/check.h"
#include "crescent/residency_policy.h"

namespace {
using crescent::ResidencyFacts;
using crescent::StayReason;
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

  // By hand a pin or a Favorite is unloaded also on screen, with its music on, or when its page asks first; typed text, a camera and a video in its own window still hold it.
  ResidencyFacts pin;
  pin.pin = true;
  CHECK(!crescent::AutomaticUnloadBlock(pin));
  pin.visible = pin.playing_media = pin.beforeunload = true;
  CHECK(!crescent::ManualUnloadBlock(pin));
  CHECK(crescent::AutomaticUnloadBlock(pin) == UnloadBlock::kVisible);
  CHECK(crescent::ProtectedRegardless(pin) == UnloadBlock::kVisible);
  pin.edited = true;
  CHECK(crescent::ManualUnloadBlock(pin) == UnloadBlock::kEdited);
  pin.edited = false;
  pin.typed_text = true;  // (in a form the page got back after a start, or in its Peek)
  CHECK(crescent::ManualUnloadBlock(pin) == UnloadBlock::kEdited);
  pin.typed_text = false;
  CHECK(!crescent::ManualUnloadBlock(pin));
  pin.capturing = true;
  CHECK(crescent::ManualUnloadBlock(pin) == UnloadBlock::kCapturing);
  pin.loaded = false;
  CHECK(crescent::ManualUnloadBlock(pin) == UnloadBlock::kNotLoaded);
  // One that may send notifications is never unloaded on its own, and by hand it is.
  ResidencyFacts notifies;
  notifies.pin = notifies.may_notify = true;
  CHECK(crescent::AutomaticUnloadBlock(notifies) == UnloadBlock::kMayNotify);
  CHECK(!crescent::ManualUnloadBlock(notifies));
  CHECK(!crescent::UnloadBlockLabel(UnloadBlock::kMayNotify).empty());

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

// What the Close Tab key does to a pin or a Favorite, for every mix of what its page does.
void ClosingAPin() {
  for (int mix = 0; mix < 128; ++mix) {
    ResidencyFacts f;
    f.pin = mix & 1;
    f.kept_loaded = mix & 2;
    f.may_notify = mix & 4;
    f.playing_media = mix & 8;
    f.loaded = mix & 16;
    const bool asks = mix & 32;
    f.typed_text = mix & 64;
    const auto why = crescent::StaysWhenClosed(f, asks);
    // One of the five reasons, or it unloads. A page that is not there has nothing to run on; Keep Loaded is the person's own word.
    CHECK(why.has_value() == (f.kept_loaded || (f.loaded && (f.may_notify || f.playing_media || f.typed_text || asks))));
    if (f.kept_loaded) CHECK(why == StayReason::kKeptLoaded);
    else if (why && f.may_notify) CHECK(why == StayReason::kMayNotify);
    else if (why && f.playing_media) CHECK(why == StayReason::kPlaying);
    else if (why && f.typed_text) CHECK(why == StayReason::kTypedText);
    else if (why) CHECK(why == StayReason::kAsksBeforeLeaving);
  }
  // Being on screen, a camera or a video in its own window are no reasons, nor is `edited` alone: typed text is asked for by itself.
  ResidencyFacts busy;
  busy.pin = busy.visible = busy.capturing = busy.picture_in_picture = busy.edited = busy.beforeunload = busy.owns_peek = true;
  CHECK(!crescent::StaysWhenClosed(busy, /*would_ask=*/false));
  CHECK(crescent::StaysWhenClosed(busy, /*would_ask=*/true) == StayReason::kAsksBeforeLeaving);
  // "−" on a pin that is not in front unloads it, whatever it does; Keep Loaded and typed text hold.
  CHECK(crescent::ClosingPinUnloadsWhateverItDoes(/*in_front=*/false, /*kept_loaded=*/false, /*typed_text=*/false));
  CHECK(!crescent::ClosingPinUnloadsWhateverItDoes(true, false, false));
  CHECK(!crescent::ClosingPinUnloadsWhateverItDoes(false, true, false));
  CHECK(!crescent::ClosingPinUnloadsWhateverItDoes(false, false, true));
  for (const StayReason reason : {StayReason::kKeptLoaded, StayReason::kMayNotify, StayReason::kPlaying, StayReason::kTypedText, StayReason::kAsksBeforeLeaving})
    CHECK(!crescent::StayReasonLabel(reason).empty());
  std::cout << "CLOSING_A_PIN_PASS\n";
}
}  // namespace

int main() {
  Residency();
  ClosingAPin();
  return 0;
}
