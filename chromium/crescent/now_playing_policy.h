// Copyright 2026 Crescent Authors. MIT License.
// Now Playing (port plan backlog item 7; the Crest study's Now Playing row,
// Arc's sidebar media player): a card at the foot of the sidebar for a page
// still playing after you leave it. Pause, skip, mute, pop out or go back to
// it without finding the tab. Which tab the card shows, when a paused one
// keeps it, and where its buttons go are decided here. Pure; tested in sidebar_policy_smoke. The card is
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
// The sidebar shows this many cards at most, from any window of the Profile.
inline constexpr int kMaxNowPlayingCards = 3;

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
  // When it last started playing; higher is newer.
  int64_t started = 0;
};

// The tabs the cards show, best first, at most `limit`. Off screen and not
// closed; playing media that can be paused, or another sound that has
// lasted; else held paused media that can be resumed. Playing beats paused,
// media that can be paused beats other sound, then the newest start, then the
// lower id (a stable order).
inline std::vector<int> RankNowPlaying(const std::vector<NowPlayingCandidate>& candidates, size_t limit) {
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
  for (const NowPlayingCandidate* candidate : eligible) {
    if (ids.size() == limit) break;
    ids.push_back(candidate->id);
  }
  return ids;
}
// The cards top to bottom, given the ones `shown` now and the tabs `known`
// to have qualified lately (the stack keeps those for kNowPlayingRestSeconds).
// Shown cards keep their places and order while their tabs still qualify, so
// pausing or playing one, or a gap between tracks, never moves it, and a
// second click lands on the same card. New playback (a tab that started
// playing off screen, or that you left while it played, and wasn't known)
// takes a free place at the bottom, else the place of the lowest ranked
// paused card, else of the playing card that started first. A known tab that
// didn't fit never replaces one. Other free places go to the best of the rest
// (RankNowPlaying), oldest start first, at the bottom.
inline std::vector<int> StackNowPlaying(const std::vector<NowPlayingCandidate>& candidates, size_t limit,
                                        const std::vector<int>& shown = {}, const std::vector<int>& known = {}) {
  const std::vector<int> ranked = RankNowPlaying(candidates, candidates.size());
  auto find = [&candidates](int id) -> const NowPlayingCandidate& {
    return *std::ranges::find(candidates, id, &NowPlayingCandidate::id);
  };
  std::vector<int> ids;
  for (int id : shown) {
    if (ids.size() < limit && std::ranges::contains(ranked, id) && !std::ranges::contains(ids, id)) {
      ids.push_back(id);
    }
  }
  // New playback takes free places, else replaces a card in its place.
  std::vector<int> added;
  std::vector<int> replaced;
  for (int id : ranked) {
    if (std::ranges::contains(ids, id) || std::ranges::contains(known, id) || !find(id).playing) continue;
    if (ids.size() + added.size() < limit) {
      added.push_back(id);
      continue;
    }
    auto place = ids.end();
    for (auto it = ranked.rbegin(); it != ranked.rend() && place == ids.end(); ++it) {
      if (!find(*it).playing && !std::ranges::contains(replaced, *it)) place = std::ranges::find(ids, *it);
    }
    if (place == ids.end()) {
      for (auto it = ids.begin(); it != ids.end(); ++it) {
        if (!std::ranges::contains(replaced, *it) &&
            (place == ids.end() || find(*it).started < find(*place).started)) {
          place = it;
        }
      }
    }
    if (place == ids.end()) continue;
    *place = id;
    replaced.push_back(id);
  }
  // The rest of the free places: the best of the rest.
  for (int id : ranked) {
    if (ids.size() + added.size() == limit) break;
    if (!std::ranges::contains(ids, id) && !std::ranges::contains(added, id)) added.push_back(id);
  }
  std::ranges::sort(added, [&find](int a, int b) {
    return std::tuple(find(a).started, -a) < std::tuple(find(b).started, -b);
  });
  ids.insert(ids.end(), added.begin(), added.end());
  return ids;
}
inline std::optional<int> PickNowPlaying(const std::vector<NowPlayingCandidate>& candidates) {
  const std::vector<int> ids = RankNowPlaying(candidates, 1);
  return ids.empty() ? std::nullopt : std::optional<int>(ids.front());
}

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

// The card's buttons besides Close (top right). Pause or Play needs media
// that can be paused; previous and next track only when the page handles
// them; picture-in-picture when the page's video can enter it (or leave it,
// once in). Mute is always there.
enum class NowPlayingButton { kPreviousTrack, kPlayPause, kNextTrack, kPictureInPicture, kMute };

struct NowPlayingAbilities {
  bool controllable = false;
  bool previous_track = false;
  bool next_track = false;
  bool enter_picture_in_picture = false;
  bool exit_picture_in_picture = false;
  bool in_picture_in_picture = false;
};

// Where the buttons go. With only Pause and Mute they sit on the card's one
// row, before Close. With track or picture-in-picture buttons, or when
// `two_rows` asks for it (a narrow card, or one that had a second row), the
// card takes a second row: previous, Pause or Play and next on the left,
// under the artwork; picture-in-picture and Mute on the right.
struct NowPlayingLayout {
  bool two_rows = false;
  std::vector<NowPlayingButton> left;
  std::vector<NowPlayingButton> right;
  bool operator==(const NowPlayingLayout&) const = default;
};

inline NowPlayingLayout LayOutNowPlaying(const NowPlayingAbilities& abilities, bool two_rows = false) {
  const bool picture_in_picture = abilities.in_picture_in_picture ? abilities.exit_picture_in_picture
                                                                  : abilities.enter_picture_in_picture;
  NowPlayingLayout layout;
  layout.two_rows = two_rows || abilities.previous_track || abilities.next_track || picture_in_picture;
  std::vector<NowPlayingButton>& transport = layout.two_rows ? layout.left : layout.right;
  if (abilities.previous_track) transport.push_back(NowPlayingButton::kPreviousTrack);
  if (abilities.controllable) transport.push_back(NowPlayingButton::kPlayPause);
  if (abilities.next_track) transport.push_back(NowPlayingButton::kNextTrack);
  if (picture_in_picture) layout.right.push_back(NowPlayingButton::kPictureInPicture);
  layout.right.push_back(NowPlayingButton::kMute);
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

// How often a playing card's bar moves on: about a pixel a step, between a
// quarter of a second and a second.
inline double NowPlayingProgressInterval(double duration_seconds, int width_px) {
  if (width_px <= 0) return 1.0;
  return std::clamp(duration_seconds / width_px, 0.25, 1.0);
}

}  // namespace crescent
