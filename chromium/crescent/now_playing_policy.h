// Copyright 2026 Crescent Authors. MIT License.
// Now Playing (port plan backlog item 7; the Crest study's Now Playing row,
// Arc's sidebar media player): a card at the foot of the sidebar for a page
// still playing after you leave it. Pause, skip, mute, pop out or go back to
// it without finding the tab. Which tab the card shows, when a paused one
// keeps it, and which buttons it has are decided here. Pure; tested in sidebar_policy_smoke. The card is
// now_playing.cc.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {

// A sound that can't be paused from outside the page (a chat ping, a game's
// Web Audio) takes the card only once it has lasted this long; Chromium
// treats media under five seconds as transient too.
inline constexpr int kNowPlayingSustainedSeconds = 5;
// A closed card returns when its tab starts playing after at least this much
// quiet, not after a gap between tracks.
inline constexpr int kNowPlayingRestSeconds = 10;
// Between two tracks a page may have no media at all for a moment: its card waits this long for the next one before it gives its place up.
inline constexpr int kNowPlayingGapSeconds = 2;

struct NowPlayingCandidate {
  int id = 0;
  // Its media is playing, or the page is making sound.
  bool playing = false;
  // Its media can be paused and resumed from outside the page.
  bool controllable = false;
  // Playing for at least kNowPlayingSustainedSeconds.
  bool sustained = false;
  // On screen: the page shows in a window, at least kNowPlayingShownFraction
  // of it uncovered, or it is the front tab (or a page of the front split) of
  // the card's own window. No card needed.
  bool on_screen = false;
  // Paused while you weren't looking at it, so the card stays to resume it.
  // Paused in front of you, or visited while paused: no card.
  bool held = false;
  // Closed from the card; it comes back when the tab plays again.
  bool dismissed = false;
  // What it played could be paused until a moment ago, and it may only be between tracks (kNowPlayingGapSeconds): silent, or
  // playing the next one, which cannot be paused before its length is known.
  bool gap = false;
  bool muted = false;
  // When playing it was last started (StartsAnew); higher is newer.
  int64_t started = 0;
};

// The tabs that may have the card, best first. Off screen and not
// closed; playing media that can be paused, or another sound that has
// lasted; else held paused media that can be resumed. Playing beats paused,
// media that can be paused beats other sound, then the newest start, then the
// lower id (a stable order).
inline std::vector<int> RankNowPlaying(const std::vector<NowPlayingCandidate>& candidates) {
  std::vector<const NowPlayingCandidate*> eligible;
  for (const NowPlayingCandidate& candidate : candidates) {
    if (candidate.on_screen || candidate.dismissed) continue;
    if (candidate.playing ? candidate.controllable || candidate.sustained
                          : candidate.held && candidate.controllable) {
      eligible.push_back(&candidate);
    }
  }
  auto key = [](const NowPlayingCandidate* c) { return std::tuple(c->playing, c->controllable, c->started, -c->id); };
  std::ranges::sort(eligible, [&key](const auto* a, const auto* b) { return key(a) > key(b); });
  std::vector<int> ids;
  for (const NowPlayingCandidate* candidate : eligible) ids.push_back(candidate->id);
  return ids;
}

// Whose card the sidebar shows, given whose it shows now: one page at most, the one the media keys act on. That is the page whose media was started
// last; it keeps the card while it is paused from a card or by itself, and for a moment between two tracks, so that nothing under the pointer changes
// by itself. Another page takes the place when it is started, or left while it plays, after this one (a muted page, and a sound that cannot be
// paused, take it from nobody). When the page ends, is closed or is looked at, the best of the rest follows (RankNowPlaying).
inline std::optional<int> NowPlayingOwner(const std::vector<NowPlayingCandidate>& candidates, std::optional<int> shown = std::nullopt) {
  const std::vector<int> ranked = RankNowPlaying(candidates);
  auto find = [&candidates](int id) { return std::ranges::find(candidates, id, &NowPlayingCandidate::id); };
  const auto now = shown ? find(*shown) : candidates.end();
  const bool stays = now != candidates.end() &&
                     (std::ranges::contains(ranked, now->id) || (now->gap && !now->on_screen && !now->dismissed));
  if (!stays) return ranked.empty() ? std::nullopt : std::optional<int>(ranked.front());
  int owner = now->id;
  int64_t started = now->started;
  for (int id : ranked) {
    const auto other = find(id);
    if (other->playing && other->controllable && !other->muted && other->started > started) {
      owner = id;
      started = other->started;
    }
  }
  return owner;
}

// Whether media that plays again counts as started by the person (or anew), which makes its page the newest: after a rest, in front of them, or by a
// button of a card (`asked`). The next track of a page that plays on is not, or two pages with playlists would take the card from each other.
inline bool StartsAnew(bool rested, bool visited, bool asked) { return rested || visited || asked; }

// Whether a Favorite's hover shows the media card (in place of its site preview): it plays something that can be paused, or is paused in it.
inline bool FavoriteShowsMedia(bool playing, bool controllable, bool has_track) { return controllable && (playing || has_track); }

// Whether a tab that is not playing keeps its card after a change.
// `visited`: the front tab (or a page of the front split) of the window you
// are using, the key window. Paused just now while not visited (from a card,
// in another window, or by the page), yes; paused in front of you, no;
// visiting it while paused lets go; otherwise as before. Visits, not what
// macOS reports as shown, which changes while a covering window moves.
inline bool HoldsPausedCard(bool was_playing, bool playing, bool was_visited, bool visited, bool held) {
  if (playing) return false;
  if (visited && !was_visited) return false;
  if (was_playing) return !visited;
  return held;
}

// A closed card returns once the tab starts playing again after a rest
// (`rested`: quiet for kNowPlayingRestSeconds), not after a short gap.
inline bool StaysDismissed(bool was_playing, bool playing, bool rested, bool dismissed) {
  return dismissed && !(playing && !was_playing && rested);
}

// The card's buttons besides Close (top right). In the middle of its lower row, previous, Pause or Play and next: the track buttons when the page
// handles one of them, dim where it does not handle that one now, so that Pause does not move. Nothing there for a sound that cannot be paused.
// Picture-in-picture at the left end when the page's video can enter it (or leave it, once in); Mute, always, at the right end.
enum class NowPlayingButton { kPreviousTrack, kPlayPause, kNextTrack };

struct NowPlayingAbilities {
  bool controllable = false;
  bool previous_track = false;
  bool next_track = false;
  bool enter_picture_in_picture = false;
  bool exit_picture_in_picture = false;
  bool in_picture_in_picture = false;
};

struct NowPlayingControl {
  NowPlayingButton button = NowPlayingButton::kPlayPause;
  bool acts = true;
  bool operator==(const NowPlayingControl&) const = default;
};
struct NowPlayingLayout {
  std::vector<NowPlayingControl> transport;
  bool picture_in_picture = false;
  bool operator==(const NowPlayingLayout&) const = default;
};

// `had_tracks`: the card has had track buttons for this page; it keeps them through a gap between tracks.
inline NowPlayingLayout LayOutNowPlaying(const NowPlayingAbilities& abilities, bool had_tracks = false) {
  NowPlayingLayout layout;
  layout.picture_in_picture =
      abilities.in_picture_in_picture ? abilities.exit_picture_in_picture : abilities.enter_picture_in_picture;
  const bool tracks = abilities.previous_track || abilities.next_track || had_tracks;
  if (tracks) layout.transport.push_back({NowPlayingButton::kPreviousTrack, abilities.previous_track});
  if (abilities.controllable || tracks) layout.transport.push_back({NowPlayingButton::kPlayPause, abilities.controllable});
  if (tracks) layout.transport.push_back({NowPlayingButton::kNextTrack, abilities.next_track});
  return layout;
}

// The card's two lines: the media's own title, else the tab's; its artist,
// else the site.
inline std::u16string NowPlayingTitle(std::u16string_view media_title, std::u16string_view tab_title) {
  return std::u16string(media_title.empty() ? tab_title : media_title);
}
inline std::u16string NowPlayingSubtitle(std::u16string_view artist, std::u16string_view site) {
  return std::u16string(artist.empty() ? site : artist);
}

// A page in a window behind others counts as shown while at least this much
// of it is uncovered. macOS itself reports a window as hidden only when it is
// minimized or fully covered.
inline constexpr double kNowPlayingShownFraction = 0.5;

// How much of `page` (screen coordinates) none of the windows in `above`
// covers, sampled on a 16 by 16 grid.
inline double UncoveredFraction(const gfx::Rect& page, const std::vector<gfx::Rect>& above) {
  if (page.IsEmpty()) return 0;
  constexpr int kGrid = 16;
  int open = 0;
  for (int row = 0; row < kGrid; ++row) {
    for (int column = 0; column < kGrid; ++column) {
      const gfx::Point point(page.x() + (2 * column + 1) * page.width() / (2 * kGrid),
                             page.y() + (2 * row + 1) * page.height() / (2 * kGrid));
      if (std::ranges::none_of(above, [&point](const gfx::Rect& window) { return window.Contains(point); }))
        ++open;
    }
  }
  return static_cast<double>(open) / (kGrid * kGrid);
}

// The seek bar: for media with a known, finite length that the page lets
// Crescent seek (the media session's "seekto" action).
inline bool NowPlayingSeekable(bool can_seek_to, double duration_seconds) {
  return can_seek_to && std::isfinite(duration_seconds) && duration_seconds > 0;
}

// "1:05", or "1:02:05" from an hour on.
inline std::u16string NowPlayingTime(double seconds) {
  const int64_t total = std::isfinite(seconds) && seconds > 0 ? static_cast<int64_t>(seconds) : 0;
  const int64_t hours = total / 3600, minutes = total / 60 % 60, rest = total % 60;
  std::string text = hours ? std::to_string(hours) + ":" + (minutes < 10 ? "0" : "") + std::to_string(minutes)
                           : std::to_string(minutes);
  text += std::string(":") + (rest < 10 ? "0" : "") + std::to_string(rest);
  return std::u16string(text.begin(), text.end());
}

// What is left, after the bar: "-2:31".
inline std::u16string NowPlayingTimeLeft(double position_seconds, double duration_seconds) {
  // Whole seconds of each, so that the two times always add up to the length.
  return u"-" + NowPlayingTime(std::floor(duration_seconds) - std::floor(std::max(0.0, position_seconds)));
}

// How often a playing card's bar moves on: about a pixel a step, between a
// quarter of a second and a second.
inline double NowPlayingProgressInterval(double duration_seconds, int width_px) {
  if (width_px <= 0) return 1.0;
  return std::clamp(duration_seconds / width_px, 0.25, 1.0);
}

}  // namespace crescent
