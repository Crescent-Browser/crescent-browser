// Copyright 2026 Crescent Authors. MIT License.
// Tab residency: Keep Loaded and Unload (port plan U3). Pure rules, checked by
// residency_smoke; the browser side gathers the facts.
#ifndef CRESCENT_RESIDENCY_POLICY_H_
#define CRESCENT_RESIDENCY_POLICY_H_

#include <optional>
#include <string_view>

namespace crescent {

// What a tab is doing right now.
struct ResidencyFacts {
  bool loaded = true;              // Has a live page (not discarded or stashed).
  bool visible = false;            // The active tab, or otherwise on screen.
  bool visible_split_pane = false; // A pane of the split that is on screen.
  bool playing_media = false;      // Audible now.
  bool picture_in_picture = false; // A PiP window is open, playing or paused.
  bool capturing = false;          // Camera, microphone, tab, window or screen.
  bool edited = false;             // Form input or other user edits.
  bool beforeunload = false;       // The page would ask before leaving.
  bool kept_loaded = false;        // The user chose Keep Loaded.
  bool owns_peek = false;          // A Peek is open over it, which goes when the page does.
  bool pin = false;                // A pin or a Favorite with a saved address, on its own (not a page of a split view).
  bool may_notify = false;         // A pinned page whose site the person allowed to send notifications.
  bool typed_text = false;         // Text a person typed that may be nowhere else (MayHaveTypedText). Read only for a pin, when it closes or its menu opens.
};

// Why a tab can't be unloaded. The order is the order they are reported in.
enum class UnloadBlock {
  kNotLoaded,
  kVisible,
  kVisibleSplitPane,
  kCapturing,
  kPictureInPicture,
  kPlayingMedia,
  kEdited,
  kBeforeUnload,
  kKeptLoaded,
  kOwnsPeek,
  kMayNotify,
};

// These protect a page whoever asks, including an explicit Unload.
inline std::optional<UnloadBlock> ProtectedRegardless(const ResidencyFacts& f) {
  if (!f.loaded) return UnloadBlock::kNotLoaded;
  if (f.visible) return UnloadBlock::kVisible;
  if (f.visible_split_pane) return UnloadBlock::kVisibleSplitPane;
  if (f.capturing) return UnloadBlock::kCapturing;
  if (f.picture_in_picture) return UnloadBlock::kPictureInPicture;
  if (f.playing_media) return UnloadBlock::kPlayingMedia;
  if (f.edited) return UnloadBlock::kEdited;
  if (f.beforeunload) return UnloadBlock::kBeforeUnload;
  return std::nullopt;
}

// The user chose Unload on this tab: Keep Loaded gives way, the protections
// above do not. A pin or a Favorite goes also on screen (the window leaves it
// first), with sound, and when its page asks before leaving (it is asked then):
// the Close Tab key only leaves such a page, so its menu is the way to stop it.
// Typed text holds it: this item would throw it away without a word.
inline std::optional<UnloadBlock> ManualUnloadBlock(ResidencyFacts f) {
  if (f.pin) {
    f.visible = f.playing_media = f.beforeunload = false;
    f.edited |= f.typed_text;
  }
  return ProtectedRegardless(f);
}

// Anything else that would release the page (automatic discards, freezing)
// also respects Keep Loaded, a pin or Favorite that may send notifications (it
// has to run to send them), and a Peek open over the page: the Peek closes with
// it and may hold unsaved input of its own.
inline std::optional<UnloadBlock> AutomaticUnloadBlock(const ResidencyFacts& f) {
  if (auto block = ProtectedRegardless(f)) return block;
  if (f.kept_loaded) return UnloadBlock::kKeptLoaded;
  if (f.may_notify) return UnloadBlock::kMayNotify;
  if (f.owns_peek) return UnloadBlock::kOwnsPeek;
  return std::nullopt;
}

// Why the page of a pin or a Favorite stays loaded when the Close Tab key
// closes it: the window only leaves it, and it runs on (owner, 2026-12-30).
enum class StayReason {
  kKeptLoaded,         // The person chose Keep Loaded.
  kMayNotify,          // Its site may send notifications: a message has to be heard.
  kPlaying,            // It plays sound.
  kTypedText,          // It holds text somebody typed: a key press never loses that.
  kAsksBeforeLeaving,  // It would ask "Leave site?". Nobody is asked, and nothing is lost.
};
// The rule, for a pin and a Favorite alike. nullopt: nothing keeps the page, so
// it unloads, to save memory. `would_ask`: what the page itself answered. It is
// asked last, and only when nothing else keeps it.
inline std::optional<StayReason> StaysWhenClosed(const ResidencyFacts& f, bool would_ask) {
  if (f.kept_loaded) return StayReason::kKeptLoaded;
  if (!f.loaded) return std::nullopt;
  if (f.may_notify) return StayReason::kMayNotify;
  if (f.playing_media) return StayReason::kPlaying;
  if (f.typed_text) return StayReason::kTypedText;
  if (would_ask) return StayReason::kAsksBeforeLeaving;
  return std::nullopt;
}

// What is asked of a pin that is closed by hand. The Close Tab key acts on the
// page in front, as the rule above says. "−" and a middle click on a row that is
// not in front have no page to leave: left loaded, nothing would happen. They
// unload the page, as Close in its menu does; only Keep Loaded and typed text
// hold it (one click must not lose what was typed; the menu says so).
inline bool ClosingPinUnloadsWhateverItDoes(bool in_front, bool kept_loaded, bool typed_text) {
  return !in_front && !kept_loaded && !typed_text;
}

// In the menu of a pin or a Favorite, under Keep Loaded. (Kept Loaded has its
// check mark there.)
inline std::u16string_view StayReasonLabel(StayReason reason) {
  switch (reason) {
    case StayReason::kKeptLoaded: return u"Kept Loaded";
    case StayReason::kMayNotify: return u"Stays Loaded: Can Send Notifications";
    case StayReason::kPlaying: return u"Stays Loaded: Playing Sound";
    case StayReason::kTypedText: return u"Stays Loaded: Has Text You Typed";
    case StayReason::kAsksBeforeLeaving: return u"Stays Loaded: Page Asks Before Leaving";
  }
  return u"Stays Loaded";
}

// Shown in place of "Unload Tab" when it can't run.
inline std::u16string_view UnloadBlockLabel(UnloadBlock block) {
  switch (block) {
    case UnloadBlock::kNotLoaded: return u"Already Unloaded";
    case UnloadBlock::kVisible: return u"Can't Unload: On Screen";
    case UnloadBlock::kVisibleSplitPane: return u"Can't Unload: Split View Is On Screen";
    case UnloadBlock::kCapturing: return u"Can't Unload: Capturing";
    case UnloadBlock::kPictureInPicture: return u"Can't Unload: Picture in Picture";
    case UnloadBlock::kPlayingMedia: return u"Can't Unload: Playing Sound";
    case UnloadBlock::kEdited: return u"Can't Unload: Unsaved Input";
    case UnloadBlock::kBeforeUnload: return u"Can't Unload: Page Asks Before Leaving";
    case UnloadBlock::kKeptLoaded: return u"Kept Loaded";
    case UnloadBlock::kOwnsPeek: return u"Can't Unload: A Peek Is Open";
    case UnloadBlock::kMayNotify: return u"Stays Loaded: Can Send Notifications";
  }
  return u"Can't Unload";
}

}  // namespace crescent

#endif  // CRESCENT_RESIDENCY_POLICY_H_
