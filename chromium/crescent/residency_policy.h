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
// above do not.
inline std::optional<UnloadBlock> ManualUnloadBlock(const ResidencyFacts& f) {
  return ProtectedRegardless(f);
}

// Anything else that would release the page (automatic discards, freezing,
// bulk actions, closing a pin) also respects Keep Loaded, and a Peek open over
// the page: the Peek closes with it and may hold unsaved input of its own.
inline std::optional<UnloadBlock> AutomaticUnloadBlock(const ResidencyFacts& f) {
  if (auto block = ProtectedRegardless(f)) return block;
  if (f.kept_loaded) return UnloadBlock::kKeptLoaded;
  if (f.owns_peek) return UnloadBlock::kOwnsPeek;
  return std::nullopt;
}

// Whether the automatic archive leaves a tab for this pass, whichever time it is: what protects a page whoever asks protects its tab from being closed by itself.
// Keep Loaded and an open Peek are not among these: they say nothing of work that closing would lose, and the Profile's own time does not ask them. A page that is
// not loaded has nothing more to lose.
inline bool ArchiveWaits(const ResidencyFacts& facts) {
  ResidencyFacts now = facts;
  now.loaded = true;
  return ProtectedRegardless(now).has_value();
}

// Whether an archive time that a rule of rules.toml set waits for this pass: what keeps a page from being released keeps such a rule from closing its tab, so no
// work is lost. A page that is not loaded has nothing more to lose by being closed, whatever that says of the rest.
inline bool ArchiveByRuleWaits(ResidencyFacts f) {
  f.loaded = true;
  return AutomaticUnloadBlock(f).has_value();
}

// Closing a pin normally stashes it (unloads the page, keeps the pin). A pin
// the user keeps loaded is only left, not unloaded.
inline bool ClosingPinUnloadsPage(bool kept_loaded) {
  return !kept_loaded;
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
  }
  return u"Can't Unload";
}

}  // namespace crescent

#endif  // CRESCENT_RESIDENCY_POLICY_H_
