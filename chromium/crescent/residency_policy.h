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
  bool favorite = false;           // A tile of the Favorites grid: it stays loaded once it was opened.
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
  kFavorite,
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
// above do not. A Favorite on screen or with sound goes too: the Close Tab key
// only leaves it, so its menu is the way to stop it (the window leaves it first).
inline std::optional<UnloadBlock> ManualUnloadBlock(ResidencyFacts f) {
  if (f.favorite) f.visible = f.playing_media = false;
  return ProtectedRegardless(f);
}

// Anything else that would release the page (automatic discards, freezing,
// bulk actions, closing a pin) also respects Keep Loaded, a Favorite that was
// opened (owner, 2026-12-30: loaded all the time), and a Peek open over the
// page: the Peek closes with it and may hold unsaved input of its own.
inline std::optional<UnloadBlock> AutomaticUnloadBlock(const ResidencyFacts& f) {
  if (auto block = ProtectedRegardless(f)) return block;
  if (f.kept_loaded) return UnloadBlock::kKeptLoaded;
  if (f.favorite) return UnloadBlock::kFavorite;
  if (f.owns_peek) return UnloadBlock::kOwnsPeek;
  return std::nullopt;
}

// Closing a pin normally stashes it (unloads the page, keeps the pin). A pin
// the user keeps loaded, and a Favorite, are only left, not unloaded: music in
// one goes on. `asked`: the person chose to unload it, in its menu.
inline bool ClosingPinUnloadsPage(bool kept_loaded, bool favorite, bool asked) {
  return asked || (!kept_loaded && !favorite);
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
    case UnloadBlock::kFavorite: return u"A Favorite Stays Loaded";
  }
  return u"Can't Unload";
}

}  // namespace crescent

#endif  // CRESCENT_RESIDENCY_POLICY_H_
