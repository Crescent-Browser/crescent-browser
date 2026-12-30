// Copyright 2026 Crescent Authors. MIT License.
// The notes that rise from the icon of a Favorite whose page plays, as in Dia: two small notes that leave the icon's top-right corner one after the
// other, sway a little, and fade. Where each one is at a moment; favorite_tile.cc draws them. Standard library only; tested in sidebar_policy_smoke
// (PLAYING_NOTES_PASS).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace crescent {

// The room the notes take, and where its bottom-left corner is from the middle of the tile's icon (16 wide): over the icon's top-right corner.
inline constexpr int kPlayingNotesWidth = 18;
inline constexpr int kPlayingNotesHeight = 20;
inline constexpr int kPlayingNotesFromIconX = 3;
inline constexpr int kPlayingNotesFromIconY = -2;
// One note's way from the icon to where it has faded, and how often it is drawn anew.
inline constexpr double kPlayingNotesPeriod = 2.8;
inline constexpr double kPlayingNotesFrame = 1.0 / 12;  // (they move about three points a second)

// A note: the middle of its head (from the room's top-left corner), its size (1: full) and how much of it shows (0 to 1).
struct PlayingNote {
  float x = 0;
  float y = 0;
  float scale = 1;
  float alpha = 0;
};

// Only a tile that shows its icon has them, while its page can be heard: not a muted one (its icon says so), and not in the narrow column of a
// collapsed sidebar, where the speaker stands for the page as before.
inline constexpr bool ShowsPlayingNotes(bool favorite, bool collapsed, bool audible) { return favorite && !collapsed && audible; }

// The notes `seconds` after they began. `still`: the system asks for reduced motion, and one note stands beside the icon.
inline std::array<PlayingNote, 2> PlayingNotesAt(double seconds, bool still) {
  if (still) return {PlayingNote{6, 12, 1, 1}, PlayingNote{}};
  std::array<PlayingNote, 2> notes;
  for (size_t i = 0; i < notes.size(); ++i) {
    const double way = seconds / kPlayingNotesPeriod + 0.5 * static_cast<double>(i);
    const double t = way - std::floor(way);
    // The first note of all begins at the icon; the second one waits for its turn.
    if (seconds < kPlayingNotesPeriod * 0.5 && i == 1) continue;
    PlayingNote& note = notes[i];
    note.y = static_cast<float>(18 - 9 * (1 - (1 - t) * (1 - t)));
    note.x = static_cast<float>(4 + 5 * t + 1.6 * std::sin(t * 6.2831853 + (i ? 3.1415927 : 0)));
    note.scale = static_cast<float>(0.7 + 0.3 * std::min(1.0, t * 3));
    note.alpha = static_cast<float>(std::min(1.0, t / 0.15) * std::min(1.0, (1 - t) / 0.45));
  }
  return notes;
}

}  // namespace crescent
