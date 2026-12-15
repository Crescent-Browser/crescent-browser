// Copyright 2026 Crescent Authors. MIT License.
// What a look being previewed in the theme editor changes, and for whom. Pure rules for theme_apply.cc and
// prism_views.cc; tested in sidebar_policy_smoke (PREVIEW_LOOK_POLICY_PASS).
//
// A preview is one more way to apply a look, not a second mechanism: a step of it puts the previewed look through the
// function a save uses (backdrop tokens, the colour mixer's seed, ThemeService's light/dark choice), at once, so every
// window of the Profile shows backdrop and text of the same look in the same frame. Only writing the look to its Space
// waits for Save; cancelling or closing the editor applies the saved look the same way, and so does the next start
// (which heals a crash in the middle of a preview). There is no per-window colour override.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>

namespace crescent {

// Who holds a preview: one number per theme editor (0 is no editor). Ending a preview names its holder, so an editor that
// closes late cannot take away the preview of one opened after it, and a window that is gone cannot strand one.
using PreviewOwner = uint64_t;
constexpr PreviewOwner kAnyPreviewOwner = 0;  // Ends whichever preview a Space holds (the Space's look was just saved or reset).

// The unsaved looks held, by (Profile, Space), each with the editor that holds it. A newer preview of a Space replaces an
// older one (and its owner). `Path` is the Profile's path, `Look` what is shown.
template <typename Path, typename Look>
class PreviewHolds {
 public:
  struct Hold {
    PreviewOwner owner = kAnyPreviewOwner;
    Look look;
  };
  using Key = std::pair<Path, std::string>;

  void Begin(const Path& profile, const std::string& space, PreviewOwner owner, Look look) {
    holds_[{profile, space}] = Hold{owner, std::move(look)};
  }
  // Ends the preview of `space` when `owner` holds it (or any owner is named). False when there was none of its own to end.
  bool End(const Path& profile, const std::string& space, PreviewOwner owner) {
    const auto hold = holds_.find({profile, space});
    if (hold == holds_.end() || (owner != kAnyPreviewOwner && hold->second.owner != owner)) return false;
    holds_.erase(hold);
    return true;
  }
  // Drops every preview of a Profile (its last window closed). True when there were any.
  bool DropProfile(const Path& profile) {
    bool dropped = false;
    for (auto hold = holds_.begin(); hold != holds_.end();) {
      if (hold->first.first == profile) {
        hold = holds_.erase(hold);
        dropped = true;
      } else {
        ++hold;
      }
    }
    return dropped;
  }
  const Look* Find(const Path& profile, const std::string& space) const {
    const auto hold = holds_.find({profile, space});
    return hold == holds_.end() ? nullptr : &hold->second.look;
  }
  bool HeldIn(const Path& profile) const {
    for (const auto& hold : holds_) {
      if (hold.first.first == profile) return true;
    }
    return false;
  }
  std::map<Key, Hold>& holds() { return holds_; }

 private:
  std::map<Key, Hold> holds_;
};

enum class ShownLookSource { kSaved, kPreview };

// Which look a Space shows: the unsaved preview held for it (while its record still exists), else the saved one.
constexpr ShownLookSource LookInEffect(bool preview_held, bool space_exists) {
  return preview_held && space_exists ? ShownLookSource::kPreview : ShownLookSource::kSaved;
}

// A window coming to the front records its Space as the one the Profile shows, except while a look is previewed: the
// preview stays in effect (a window of another Space would otherwise swap its saved look in under the unsaved one).
constexpr bool ActivationRecordsShownSpace(bool previewing) { return !previewing; }

// The sidebar backdrop fades from the old look to the new one only when light/dark stays the same: text follows the
// colour provider at once, so a fade across a switch would paint the new text over the old backdrop for 240 ms (dark
// text on dark). It also skips the fade for a new size, and with Reduce Motion.
constexpr bool BackdropCrossfades(bool has_previous, bool same_size, bool reduced_motion, bool was_dark, bool now_dark) {
  return has_previous && same_size && !reduced_motion && was_dark == now_dark;
}

}  // namespace crescent
