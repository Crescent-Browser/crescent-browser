// Copyright 2026 Crescent Authors. MIT License.
// The command bar's keyword search (port plan later backlog: keyword search
// scopes; the Crest study's Search providers row). Typing a search engine's
// keyword (or an @ scope) and Tab searches only it, shown as a pill:
// - a search engine: Chromium's keyword mode (KeywordProvider/SearchProvider);
// - @tabs, @history, @bookmarks: Chromium's starter-pack scopes;
// - @spaces, @actions: Crescent's own, filtering the bar's Space, folder and
//   action rows.
// AI scopes (@gemini, @aimode, @page) and "ask" engines are never offered.
// Pure; tested in command_bar_smoke (COMMAND_BAR_SCOPE_PASS).
#pragma once

#include <string>
#include <string_view>

#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "url/gurl.h"

namespace crescent {

// kMenu is a group of the person's own menu (menus.toml, crescent/menu_file_entries.h): the bar lists what the group holds.
enum class BarScope { kNone, kEngine, kTabs, kHistory, kBookmarks, kSpaces, kActions, kMenu };

inline constexpr std::u16string_view kSpacesScope = u"@spaces";
inline constexpr std::u16string_view kActionsScope = u"@actions";

// Per Profile: Google searches started from the bar open the Web results
// (udm=14), which carry no AI Overviews.
inline constexpr char kHideAiOverviewsPref[] = "crescent.search.hide_ai_overviews";
// Per Profile, its own choice (off by default): the same for DuckDuckGo, which
// opens its no-AI site (noai.duckduckgo.com), and Brave Search, which is asked
// for no "Answer with AI" (summary=0). It is separate because DuckDuckGo's
// no-AI site is another address: a network that enforces SafeSearch for
// duckduckgo.com itself (DuckDuckGo's DNS method) doesn't cover it.
inline constexpr char kHideAiOtherEnginesPref[] = "crescent.search.hide_ai_other_engines";

// Per Profile: ask the engines that take it to filter explicit results (SafeSearch, strict) for searches started
// from the command bar: Google (safe=active), Bing (adlt=strict) and DuckDuckGo (kp=1). Other engines are left alone.
inline constexpr char kSafeSearchPref[] = "crescent.search.safe_search";
// Per Profile: the keyword of the engine a private window's searches use ("" = the default engine, as everywhere).
inline constexpr char kPrivateEnginePref[] = "crescent.search.private_engine";

// The pill's text for a scope ("Search YouTube" for an engine; a group's own title, "Work › CI", for kMenu).
inline std::u16string BarScopeLabel(BarScope scope, std::u16string_view engine) {
  switch (scope) {
    case BarScope::kTabs: return u"Tabs";
    case BarScope::kHistory: return u"History";
    case BarScope::kBookmarks: return u"Bookmarks";
    case BarScope::kSpaces: return u"Spaces";
    case BarScope::kActions: return u"Actions";
    case BarScope::kEngine: return u"Search " + std::u16string(engine);
    case BarScope::kMenu: return std::u16string(engine);
    case BarScope::kNone: break;
  }
  return std::u16string();
}

// The field's placeholder in a scope (`engine` is the engine's name, or the group's title for kMenu).
inline std::u16string BarScopePlaceholder(BarScope scope, std::u16string_view engine) {
  switch (scope) {
    case BarScope::kTabs: return u"Search tabs";
    case BarScope::kHistory: return u"Search history";
    case BarScope::kBookmarks: return u"Search bookmarks";
    case BarScope::kSpaces: return u"Find a Space or folder";
    case BarScope::kActions: return u"Find an action";
    case BarScope::kEngine: return u"Search " + std::u16string(engine);
    case BarScope::kMenu: return engine.empty() ? std::u16string(u"Find in this menu") : u"Find in " + std::u16string(engine);
    case BarScope::kNone: break;
  }
  return std::u16string();
}

// The spaces that end a keyword, as in Chromium's omnibox: a space, or the
// ideographic space CJK input methods type in full-width mode.
inline constexpr char16_t kIdeographicSpace = u'\u3000';
inline bool IsKeywordSpace(char16_t c) {
  return c == u' ' || c == kIdeographicSpace;
}

// Typed text as a keyword and what follows it: "yt cats" is {"yt", "cats",
// true}; "yt" is {"yt", "", false}. Leading spaces mean no keyword.
struct KeywordText {
  std::u16string word, rest;
  bool spaced = false;  // a space follows the word
};
inline KeywordText SplitKeywordText(std::u16string_view text) {
  KeywordText out;
  if (text.empty() || IsKeywordSpace(text.front())) return out;
  const auto space = text.find_first_of(u" \u3000");
  out.word = std::u16string(text.substr(0, space));
  if (space != std::u16string_view::npos) {
    out.spaced = true;
    out.rest = std::u16string(text.substr(space + 1));
  }
  return out;
}

// A Google results page without AI Overviews: the Web results (udm=14),
// unless the address already names a results kind (udm=) or isn't a search.
inline bool IsGoogleSearchURL(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.path() != "/search") return false;
  const std::string host = base::ToLowerASCII(url.host());
  std::string_view bare = host;
  if (bare.starts_with("www.")) bare.remove_prefix(4);
  if (!bare.starts_with("google.")) return false;
  const std::string_view tld = bare.substr(7);  // "com", "de", "co.uk", "com.au"
  const auto dot = tld.find('.');
  if (dot == std::string_view::npos) return !tld.empty();
  const std::string_view first = tld.substr(0, dot), second = tld.substr(dot + 1);
  return (first == "co" || first == "com") && !second.empty() && second.find('.') == std::string_view::npos;
}
inline GURL WithoutAiOverviews(const GURL& url) {
  if (!IsGoogleSearchURL(url)) return url;
  const std::string query(url.query());
  bool has_q = false;
  for (std::string_view rest = query; !rest.empty();) {
    const auto amp = rest.find('&');
    const std::string_view pair = rest.substr(0, amp);
    const std::string_view key = pair.substr(0, pair.find('='));
    if (key == "udm" || key == "tbm") return url;  // a results kind is already chosen
    has_q |= key == "q";
    if (amp == std::string_view::npos) break;
    rest.remove_prefix(amp + 1);
  }
  if (!has_q) return url;
  GURL::Replacements replacements;
  const std::string with = query + "&udm=14";
  replacements.SetQueryStr(with);
  return url.ReplaceComponents(replacements);
}

// Whether a query string has the parameter `key`.
inline bool QueryHasKey(std::string_view query, std::string_view key) {
  for (std::string_view rest = query; !rest.empty();) {
    const auto amp = rest.find('&');
    const std::string_view pair = rest.substr(0, amp);
    if (pair.substr(0, pair.find('=')) == key) return true;
    if (amp == std::string_view::npos) break;
    rest.remove_prefix(amp + 1);
  }
  return false;
}

// The value of the parameter `key` ("" when it has none or is absent).
inline std::string_view QueryValue(std::string_view query, std::string_view key) {
  for (std::string_view rest = query; !rest.empty();) {
    const auto amp = rest.find('&');
    const std::string_view pair = rest.substr(0, amp);
    const auto equals = pair.find('=');
    if (pair.substr(0, equals) == key) return equals == std::string_view::npos ? std::string_view() : pair.substr(equals + 1);
    if (amp == std::string_view::npos) break;
    rest.remove_prefix(amp + 1);
  }
  return std::string_view();
}

inline GURL WithQueryParameter(const GURL& url, std::string_view parameter) {
  GURL::Replacements replacements;
  const std::string with = std::string(url.query()) + (url.query().empty() ? "" : "&") + std::string(parameter);
  replacements.SetQueryStr(with);
  return url.ReplaceComponents(replacements);
}

// ------------------------------------------------- other engines, no AI --

// The engine's own host, not a look-alike or another site's subdomain.
inline bool IsHostOf(const GURL& url, std::string_view host) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) return false;
  const std::string actual = base::ToLowerASCII(url.host());
  return actual == host || actual == std::string("www.") + std::string(host);
}

// A query string's parameter as the engine reads it: the name and the value with their %-escapes (and '+') resolved, so
// "ia=%63hat" is "ia=chat". `value` is only set when the parameter is there.
inline bool DecodedQueryParameter(std::string_view query, std::string_view key, std::string* value) {
  for (std::string_view rest = query; !rest.empty();) {
    const auto amp = rest.find('&');
    const std::string_view pair = rest.substr(0, amp);
    const auto equals = pair.find('=');
    const std::string name =
        base::UnescapeURLComponent(pair.substr(0, equals), base::UnescapeRule::REPLACE_PLUS_WITH_SPACE);
    if (name == key) {
      if (value) {
        *value = equals == std::string_view::npos
                     ? std::string()
                     : base::UnescapeURLComponent(pair.substr(equals + 1), base::UnescapeRule::REPLACE_PLUS_WITH_SPACE);
      }
      return true;
    }
    if (amp == std::string_view::npos) break;
    rest.remove_prefix(amp + 1);
  }
  return false;
}

// DuckDuckGo's results page ("/?q=..."), on duckduckgo.com (not its no-AI site, its HTML page or the AI chat).
inline bool IsDuckDuckGoSearchURL(const GURL& url) {
  if (!IsHostOf(url, "duckduckgo.com") || !(url.path() == "/" || url.path().empty())) return false;
  std::string ia;
  return DecodedQueryParameter(url.query(), "q", nullptr) && !DecodedQueryParameter(url.query(), "duckai", nullptr) &&
         !(DecodedQueryParameter(url.query(), "ia", &ia) && base::EqualsCaseInsensitiveASCII(ia, "chat"));
}

// A results page the engine would add AI answers to, as the no-AI version of it:
// - DuckDuckGo: its no-AI site (noai.duckduckgo.com), the same search with every AI feature off;
// - Brave Search: summary=0, which asks for no "Answer with AI" (Brave's users report it; it isn't in Brave's documentation,
//   and it doesn't cover the summaries of places).
// A page the person set a choice on (Brave's summary=) is left as it is.
inline GURL WithoutOtherEnginesAi(const GURL& url) {
  if (IsDuckDuckGoSearchURL(url)) {
    GURL::Replacements replacements;
    replacements.SetHostStr("noai.duckduckgo.com");
    return url.ReplaceComponents(replacements);
  }
  if (IsHostOf(url, "search.brave.com") && url.path() == "/search" && QueryHasKey(url.query(), "q") &&
      !QueryHasKey(url.query(), "summary")) {
    return WithQueryParameter(url, "summary=0");
  }
  return url;
}

// ------------------------------------------------------------- SafeSearch --

// A results page of an engine that takes a SafeSearch parameter, with it added; anything else, or a page that
// already says (the person chose "off" or "moderate" in the engine's own settings page, or followed a link that
// does), is returned unchanged. The host must be the engine's own: not a look-alike, not a subdomain of another site.
inline GURL WithSafeSearch(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !QueryHasKey(url.query(), "q")) return url;
  const std::string host = base::ToLowerASCII(url.host());
  if (IsGoogleSearchURL(url)) return QueryHasKey(url.query(), "safe") ? url : WithQueryParameter(url, "safe=active");
  if ((host == "bing.com" || host == "www.bing.com") && url.path() == "/search")
    return QueryHasKey(url.query(), "adlt") ? url : WithQueryParameter(url, "adlt=strict");
  if ((host == "duckduckgo.com" || host == "www.duckduckgo.com" || host == "noai.duckduckgo.com") &&
      (url.path() == "/" || url.path().empty()))
    return QueryHasKey(url.query(), "kp") ? url : WithQueryParameter(url, "kp=1");
  return url;
}

}  // namespace crescent
