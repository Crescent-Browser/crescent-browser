// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include "base/i18n/break_iterator.h"
#include "base/i18n/char_iterator.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "third_party/icu/source/common/unicode/uchar.h"
#include "crescent/url_display.h"
#include "url/gurl.h"

namespace crescent {
// The address a pin may keep (and take back to when it is closed and opened again). Never one with a user name or
// password: the saved address is written to the session, to the Archive and to other windows' copies, and shown, so
// a page opened as user:password@host is pinned without a saved address, like any page a pin cannot keep.
inline bool IsSavablePinURL(const GURL& url) {
  return url.is_valid() && !url.has_username() && !url.has_password() &&
      (url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile() ||
      url.SchemeIs("about") || url.SchemeIs("chrome") ||
      url.SchemeIs("chrome-extension"));
}

// A saved address as read back from a store an earlier build wrote (a session, a closed tab's data): the page it names without the user name and password
// that build kept, and empty for one a pin may not keep. The page is the same; only the secret goes, so a pin keeps its reset destination across an upgrade.
inline GURL ReadSavedAddress(const std::string& text) {
  const GURL clean = WithoutUserInfo(GURL(text));
  return IsSavablePinURL(clean) ? clean : GURL();
}
// The address a phone's pin carries, as a pin here keeps it: an http or https address without a user name and password (the page is the same; what the
// person sees is the page asking for its sign-in again, where it did not before), and invalid for anything else.
inline GURL InboundPinAddress(const std::string& text) {
  const GURL clean = WithoutUserInfo(GURL(text));
  return clean.is_valid() && clean.SchemeIsHTTPOrHTTPS() ? clean : GURL();
}

// Web apps announce unread messages in their page title: "(3) WhatsApp",
// "Inbox (12) - Mail", "[2] Chat", Slack's "* Slack" or "• Discord". Favorites
// and pinned tabs show an unread dot when the title carries such a count.
inline bool HasUnreadBadge(std::u16string_view title) {
  size_t start = 0;
  while (start < title.size() && title[start] == ' ') ++start;
  title = title.substr(start);
  if (title.size() >= 2 && (title[0] == '*' || title[0] == 0x2022 || title[0] == '!') &&
      title[1] == ' ')
    return true;
  // A positive number in (…) or […] within the first 48 characters.
  const size_t limit = std::min<size_t>(title.size(), 48);
  for (size_t i = 0; i < limit; ++i) {
    const char16_t open = title[i];
    if (open != '(' && open != '[') continue;
    const char16_t close = open == '(' ? ')' : ']';
    size_t j = i + 1;
    bool nonzero = false;
    while (j < title.size() && title[j] >= '0' && title[j] <= '9') {
      nonzero |= title[j] != '0';
      ++j;
    }
    if (j < title.size() && title[j] == '+') ++j;
    if (j > i + 1 && j < title.size() && title[j] == close && nonzero) return true;
  }
  return false;
}

// A page's name and emoji are its own, pinned or in Today, and move with it;
// its row shows them, also as one of a split view's pages. Rename and Choose
// Emoji are for a page on its own: a split view offers neither, and erases
// neither.
inline bool CanEditPageLook(bool split) { return !split; }

// The name a pin takes from the title another computer has for it: none when that is what the pin's own page calls itself, so that it goes on
// following its page. `own_title`: the title of the page at its saved address, empty when it is not known. It is never the title of another page
// the pin has gone on to: a name somebody gave would be lost because of what the pin happens to show.
inline std::u16string NameFromTitle(std::u16string title, std::u16string_view own_title) {
  if (title == own_title) return std::u16string();
  if (title.size() > 256) {  // (the longest name, SetName)
    size_t cut = 256;
    if ((title[cut - 1] & 0xFC00) == 0xD800) --cut;  // not in the middle of a character
    title.resize(cut);
  }
  return title;
}

// What the page at a pin's saved address calls itself, known also while the pin shows another page: that is what a closed pin says, which opens at its
// saved address again, and what other windows, Profiles and computers are told.
struct OwnPage {
  std::u16string title;
  GURL landing;  // where the saved address leads (to https, to "www."): that page is the pin's own as well
  std::u16string before;  // the title before this one, and since when this one
  int64_t since_ms = 0;

  // A site that goes on to its next page without loading one may give it its title first and its address a moment later.
  static constexpr int64_t kTitleFirstMs = 500;

  bool Is(const GURL& committed, const GURL& saved) const {
    return committed == saved || (landing.is_valid() && committed == landing);
  }
  void Heard(const std::u16string& text, int64_t now_ms) {
    if (text.empty() || text == title) return;
    before = std::exchange(title, text);
    since_ms = now_ms;
  }
  // The page went on to another address by itself: a title it took just before was that one's.
  void WentOn(int64_t now_ms) {
    if (!before.empty() && now_ms - since_ms < kTitleFirstMs) title = before;
    before.clear();
  }
};

// What a pin was, kept on a tab that left the pins (unpinned, archived, or
// joined to a split view in Today): its saved address, which waits with the tab
// until it is pinned again. (Its name and emoji need no keeping: they are the
// page's own.)
struct KeptPin {
  GURL saved_url;

  bool operator==(const KeptPin&) const = default;
  bool empty() const { return !saved_url.is_valid(); }

  // Whether pinning the tab while it shows `current` is making that pin again:
  // it shows the saved page, or another page of the same site (with or without
  // "www."; a pin moves about its own site). On another site it is a new pin.
  bool ReturnsOn(const GURL& current) const {
    if (!IsSavablePinURL(saved_url)) return false;
    if (saved_url == current) return true;
    if (!saved_url.SchemeIsHTTPOrHTTPS() || !current.SchemeIsHTTPOrHTTPS()) return false;
    const auto site = [](const GURL& url) {
      std::string_view host = url.host();
      if (host.starts_with("www.")) host.remove_prefix(4);
      return std::string(host);
    };
    return site(saved_url) == site(current) && saved_url.port() == current.port();
  }
};

// A kept pin as session data ("crescent.kept_pin.v1"): "" for none.
inline std::string WriteKeptPin(const std::optional<KeptPin>& kept) {
  if (!kept || kept->empty()) return std::string();
  return base::WriteJson(base::DictValue().Set("url", kept->saved_url.possibly_invalid_spec()))
      .value_or(std::string());
}
// Read back under the same rule as a pin's own saved address; nullopt for
// anything else.
inline std::optional<KeptPin> ReadKeptPin(const std::string& text) {
  const std::optional<base::DictValue> value = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  const std::string* found = value ? value->FindString("url") : nullptr;
  const GURL url = ReadSavedAddress(found ? *found : std::string());
  if (!url.is_valid()) return std::nullopt;
  return KeptPin{url};
}

// What the person closing one page does. A pin with a saved address is not
// given up by closing it: its page unloads and it stays. A page of a pinned
// split view is never closed alone: the whole split view closes, unloading its
// pages (crescent/split_row.h SplitPageUnloads), and stays pinned. Anything
// else closes.
enum class PageClose { kClose, kUnload, kUnloadSplit };
inline PageClose PageCloseFor(bool pinned, bool split, bool has_saved_url) {
  if (pinned && split) return PageClose::kUnloadSplit;
  return pinned && has_saved_url ? PageClose::kUnload : PageClose::kClose;
}

// A pointer over a row asks for the page's preview, and Chromium loads a
// restored page to draw one unless it was unloaded for memory. A pin closed to
// its saved address loads when it is opened, never from a preview.
inline bool PreviewMayLoadPage(bool discarded, bool closed_to_saved_address) {
  return !discarded && !closed_to_saved_address;
}

struct PinState {
  GURL saved_url;
  bool stashed = false;
  std::u16string name = {};
  std::u16string emoji = {};

  // What to keep when this pin leaves the pins.
  KeptPin Keep() const { return {saved_url}; }

  // The page leaves the pins: the saved address goes with the pin, and waits in
  // `kept` for the page to be pinned again; the name and emoji stay with the
  // page. A page that was no pin keeps whatever was waiting.
  void LeavePins(std::optional<KeptPin>& kept) {
    if (IsSavablePinURL(saved_url)) kept = Keep();
    saved_url = GURL();
    stashed = false;
  }

  // The tab becomes a pin while it shows `current`: it takes back the saved
  // address `kept` held when that is the same pin again. False: nothing taken.
  bool TakeBack(const KeptPin& kept, const GURL& current) {
    if (!kept.ReturnsOn(current)) return false;
    saved_url = kept.saved_url;
    return true;
  }

  // A pin closed to its saved page, alone or as a page of a split view.
  bool IsUnloaded(bool pinned, bool discarded) const {
    return pinned && stashed && discarded && IsSavablePinURL(saved_url);
  }

  bool IsAwayFromSavedURL(const GURL& committed, bool pinned, bool split) const {
    return pinned && !split && !stashed && IsSavablePinURL(saved_url) &&
           committed.is_valid() && committed != saved_url;
  }

  bool SetEmoji(std::u16string value, bool split) {
    if (!CanEditPageLook(split)) return false;
    base::TrimWhitespace(value, base::TRIM_ALL, &value);
    if (value.size() > 64) return false;
    if (!value.empty()) {
      base::i18n::BreakIterator graphemes(value, base::i18n::BreakIterator::BREAK_CHARACTER);
      if (!graphemes.Init() || !graphemes.Advance() || graphemes.pos() != value.size())
        return false;
      const bool keycap_base = value[0] == '#' || value[0] == '*' ||
          (value[0] >= '0' && value[0] <= '9');
      const bool valid_keycap = keycap_base &&
          ((value.size() == 2 && value[1] == 0x20e3) ||
           (value.size() == 3 && value[1] == 0xfe0f && value[2] == 0x20e3));
      bool has_emoji = valid_keycap;
      for (base::i18n::UTF16CharIterator it(value); !it.end(); it.Advance()) {
        const auto cp = it.get();
        // Plain digits, # and * are text; their keycap sequences are emoji.
        if (cp == 0x20e3 && !valid_keycap) return false;
        if (u_hasBinaryProperty(cp, UCHAR_EMOJI) &&
            !(cp >= '0' && cp <= '9') && cp != '#' && cp != '*')
          has_emoji = true;
      }
      if (!has_emoji) return false;
    }
    emoji = std::move(value);  // Empty restores the site's own favicon.
    return true;
  }

  bool SetName(std::u16string value, bool split) {
    if (!CanEditPageLook(split)) return false;
    base::TrimWhitespace(value, base::TRIM_ALL, &value);
    if (value.size() > 256) return false;
    for (char16_t c : value) {
      if (c < 0x20 || c == 0x7f) return false;
    }
    name = std::move(value);  // Empty resets to the current page title.
    return true;
  }

  bool CanReset(const GURL& visible, bool pinned, bool split) const {
    return pinned && !split && !stashed && IsSavablePinURL(saved_url) &&
           visible != saved_url;
  }

  bool CanReplace(const GURL& committed, const GURL& visible,
                  bool pinned, bool split) const {
    // Capture the page the user can see, never a pending navigation, an
    // unloaded pin's stale history entry or one pane of a saved split.
    return pinned && !split && !stashed && committed == visible &&
           IsSavablePinURL(committed);
  }
  bool Replace(const GURL& committed, const GURL& visible,
               bool pinned, bool split) {
    if (!CanReplace(committed, visible, pinned, split)) return false;
    saved_url = committed;
    return true;
  }
};
}  // namespace crescent
