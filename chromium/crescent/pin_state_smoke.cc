// Copyright 2026 Crescent Authors. MIT License.
// Synthetic product-policy checks, compiled with Chromium's actual GURL.
#include "crescent/pin_state.h"
#include "crescent/url_display.h"
#include "base/check.h"
#include "base/at_exit.h"
#include "base/i18n/icu_util.h"
#include <iostream>

int main() {
  base::AtExitManager at_exit;
  CHECK(base::i18n::InitializeICU());
  const GURL first("https://one.example/start"), next("https://one.example/next");
  crescent::PinState pin{first, false};
  CHECK(pin.Replace(next, next, true, false));
  CHECK_EQ(pin.saved_url, next);
  // Rejected actions must preserve the previous saved destination.
  CHECK(!pin.Replace(first, first, false, false));  // unpinned
  CHECK(!pin.Replace(first, first, true, true));    // split
  CHECK(!pin.Replace(first, next, true, false));    // pending URL differs
  CHECK_EQ(pin.saved_url, next);
  pin.stashed = true;
  CHECK(!pin.Replace(first, first, true, false));
  CHECK_EQ(pin.saved_url, next);
  pin.stashed = false;
  for (const auto* unsafe : {"javascript:alert(1)", "data:text/html,unsafe",
                             "blob:https://one.example/id", "not a URL"}) {
    const GURL url(unsafe);
    CHECK(!pin.Replace(url, url, true, false));
    CHECK_EQ(pin.saved_url, next);
  }
  // Profiles/tabs own independent state; no process-global destination.
  crescent::PinState other{first, false};
  CHECK_EQ(other.saved_url, first);
  CHECK(pin.Replace(first, first, true, false));
  CHECK_EQ(other.saved_url, first);
  CHECK(crescent::IsSavablePinURL(GURL("chrome://extensions")));
  CHECK(crescent::IsSavablePinURL(GURL("file:///tmp/synthetic.html")));
  // A pin never keeps an address with a user name or password: it is written to the session, the Archive and other
  // windows' copies, and shown. A page opened as user:password@host is pinned without a saved address.
  for (const auto* signed_in : {"https://user:secret@one.example/start", "https://user@one.example/start",
                                "http://:secret@one.example/", "chrome://user:secret@settings/"}) {
    CHECK(!crescent::IsSavablePinURL(GURL(signed_in))) << signed_in;
  }
  CHECK(crescent::IsSavablePinURL(GURL("https://one.example:8443/a@b?u=x:y#f@g")));  // an @ elsewhere is no sign-in
  {
    const GURL signed_in("https://user:secret@one.example/start");
    crescent::PinState keeps{first, false};
    CHECK(!keeps.Replace(signed_in, signed_in, true, false));
    CHECK_EQ(keeps.saved_url, first);
    CHECK(!crescent::KeptPin{signed_in}.ReturnsOn(signed_in));
    // Read back from a store an earlier build wrote, it is the same page without the sign-in (not dropped: the pin keeps its way back).
    CHECK(crescent::ReadKeptPin(crescent::WriteKeptPin(crescent::KeptPin{signed_in})) == crescent::KeptPin{GURL("https://one.example/start")});
  }
  crescent::PinState reset{first, false};
  CHECK(reset.CanReset(next, true, false));
  CHECK(!reset.CanReset(first, true, false));
  CHECK(!reset.CanReset(next, false, false));
  CHECK(!reset.CanReset(next, true, true));
  reset.stashed = true;
  CHECK(!reset.CanReset(next, true, false));
  CHECK_EQ(reset.saved_url, first);  // Eligibility never changes the saved URL.
  reset = {GURL("javascript:alert(1)"), false};
  CHECK(!reset.CanReset(next, true, false));
  reset = {GURL(), false};
  CHECK(!reset.CanReset(next, true, false));
  {
    // The one place an address loses its user name and password (crescent/url_display.h).
    using crescent::DisplaySpec;
    using crescent::WithoutUserInfo;
    struct Case { const char* in; const char* out; };
    const Case cases[] = {
        {"https://user:secret@a.example/x?y=1#z", "https://a.example/x?y=1#z"},          // user:pass, path, query and fragment kept
        {"https://user@a.example/x", "https://a.example/x"},                               // a user alone
        {"https://:secret@a.example/x", "https://a.example/x"},                            // a password alone (empty user)
        {"https://user:@a.example/x", "https://a.example/x"},                              // an empty password
        {"http://u:p@a.example:8080/x", "http://a.example:8080/x"},                        // a port stays
        {"http://u:p@[::1]:8080/p", "http://[::1]:8080/p"},                                // IPv6
        {"https://u:p@xn--bcher-kva.example/", "https://xn--bcher-kva.example/"},          // punycode
        {"https://u:p@b\xC3\xBC" "cher.example/", "https://xn--bcher-kva.example/"},          // the same, as Unicode
        {"ftp://u:p@a.example/f", "ftp://a.example/f"},                                    // any scheme with an authority
        {"https://a.example/p@q:r?x=u:p@h#f@g", "https://a.example/p@q:r?x=u:p@h#f@g"},   // an "@" elsewhere is no sign-in
        {"https://a.example:8443/a?b=1#c", "https://a.example:8443/a?b=1#c"},               // nothing to remove: as it was
        {"file:///tmp/a.html", "file:///tmp/a.html"},
        {"chrome://settings/downloads", "chrome://settings/downloads"},
        {"view-source:https://u:p@a.example/x", "view-source:https://a.example/x"},        // the page a source view shows
        {"view-source:https://a.example/x", "view-source:https://a.example/x"},
        {"view-source:https://u:p@a.example/x?y=1#top", "view-source:https://a.example/x?y=1#top"},  // the view's fragment is kept
        {"view-source:https://a.example/x#top", "view-source:https://a.example/x#top"},
        {"view-source:view-source:https://u:p@a.example/x", "view-source:view-source:https://a.example/x"},  // nested
        {"blob:https://u:p@a.example/0b5d3a4e-0000-4000-8000-000000000001", "blob:https://a.example/0b5d3a4e-0000-4000-8000-000000000001"},
        {"blob:https://a.example/0b5d3a4e-0000-4000-8000-000000000001", "blob:https://a.example/0b5d3a4e-0000-4000-8000-000000000001"},
        {"blob:null/0b5d3a4e-0000-4000-8000-000000000001", "blob:null/0b5d3a4e-0000-4000-8000-000000000001"},              // an opaque origin: no sign-in, as it was
        {"blob:null/0b5d3a4e-0000-4000-8000-000000000001#f", "blob:null/0b5d3a4e-0000-4000-8000-000000000001#f"},
        {"view-source:blob:null/0b5d3a4e-0000-4000-8000-000000000001", "view-source:blob:null/0b5d3a4e-0000-4000-8000-000000000001"},
        {"view-source:https://a.example/p?q=a@b#t", "view-source:https://a.example/p?q=a@b#t"},                         // an "@" that is no sign-in
        {"view-source:https://EXAMPLE.test:443/a@b", "view-source:https://example.test/a@b"},                         // an "@" anywhere: the page's canonical spelling
        {"blob:http://:p@a.example:8080/id#f", "blob:http://a.example:8080/id#f"},
        {"filesystem:https://u:p@a.example/temporary/a", "filesystem:https://a.example/temporary/a"},
        {"filesystem:https://a.example/temporary/a", "filesystem:https://a.example/temporary/a"},
        {"view-source:filesystem:https://u:p@a.example/temporary/a#top", "view-source:filesystem:https://a.example/temporary/a#top"},
        {"view-source:blob:https://u:p@a.example/id", "view-source:blob:https://a.example/id"},
    };
    for (const Case& c : cases) {
      CHECK_EQ(DisplaySpec(GURL(c.in)), std::string(c.out)) << c.in;
      CHECK(!WithoutUserInfo(GURL(c.in)).has_username() && !WithoutUserInfo(GURL(c.in)).has_password()) << c.in;
      CHECK(WithoutUserInfo(WithoutUserInfo(GURL(c.in))) == WithoutUserInfo(GURL(c.in))) << c.in;  // idempotent
    }
    CHECK(DisplaySpec(GURL()).empty() && DisplaySpec(GURL("https://u:p@[bad")).empty() && !WithoutUserInfo(GURL()).is_valid());
    CHECK(DisplaySpec(GURL("view-source:https://u:p@[bad")).empty());
    // A malformed page inside nested wrappers is empty text, not the wrapper's own "view-source:".
    CHECK(DisplaySpec(GURL("view-source:view-source:https://u:p@[bad")).empty());
    // A wrapper with no user info comes back as it was: a valid address is never turned into nothing (a writer that wants a valid one is handed one).
    for (const char* kept : {"blob:null/0b5d3a4e-0000-4000-8000-000000000001", "view-source:blob:null/id", "blob:file:///tmp/a/id"}) {
      const GURL given(kept);
      CHECK(given.is_valid() && WithoutUserInfo(given) == given && !DisplaySpec(given).empty()) << kept;
    }
    CHECK(DisplaySpec(GURL("blob:https://u:p@[bad/id")).empty() && DisplaySpec(GURL("view-source:blob:https://u:p@[bad/id")).empty());
    CHECK(!WithoutUserInfo(GURL("view-source:view-source:https://u:p@[bad")).is_valid());
    // An invalid address comes back EMPTY, never as it was (its text is whatever was typed: nothing says where a sign-in is in it).
    for (const char* invalid : {"https://user:secret@[bad", "https://user:secret@", "http://u:p@[::1", ""}) {
      const GURL given(invalid);
      CHECK(!given.is_valid()) << invalid;
      CHECK(!WithoutUserInfo(given).is_valid() && WithoutUserInfo(given).possibly_invalid_spec().empty()) << invalid;
      CHECK(DisplaySpec(given).empty()) << invalid;
    }
    std::cout << "URL_DISPLAY_PASS\n";
  }
  {
    // An address an earlier build kept with a sign-in is read back as the same page without it (a pin keeps its reset destination), and a
    // phone's pin address likewise (crescent/pin_state.h ReadSavedAddress, InboundPinAddress).
    CHECK_EQ(crescent::ReadSavedAddress("https://user:secret@one.example/start?q=1#f").spec(), std::string("https://one.example/start?q=1#f"));
    CHECK_EQ(crescent::ReadSavedAddress("chrome://settings/downloads").spec(), std::string("chrome://settings/downloads"));
    CHECK_EQ(crescent::ReadSavedAddress("file:///tmp/synthetic.html").spec(), std::string("file:///tmp/synthetic.html"));
    for (const char* none : {"", "not a URL", "javascript:alert(1)", "data:text/html,x", "https://user:secret@[bad"})
      CHECK(!crescent::ReadSavedAddress(none).is_valid()) << none;
    const crescent::KeptPin signed_in_kept{GURL("https://one.example/start")};
    CHECK(crescent::ReadKeptPin(R"j({"url":"https://user:secret@one.example/start"})j") == signed_in_kept);
    CHECK(!crescent::ReadKeptPin(R"j({"url":"javascript:alert(1)"})j"));
    CHECK_EQ(crescent::InboundPinAddress("https://user:secret@one.example:8443/a?b=1#c").spec(), std::string("https://one.example:8443/a?b=1#c"));
    CHECK_EQ(crescent::InboundPinAddress("http://one.example/").spec(), std::string("http://one.example/"));
    for (const char* refused : {"", "javascript:alert(1)", "ftp://u:p@one.example/", "chrome://settings", "file:///tmp/a", "https://u:p@[bad"})
      CHECK(!crescent::InboundPinAddress(refused).is_valid()) << refused;
    std::cout << "PIN_STATE_UPGRADE_PASS\n";
  }
  std::cout << "PIN_STATE_REPLACEMENT_PASS\n";
  std::cout << "PIN_STATE_RESET_PASS\n";
  crescent::PinState named{first, false};
  CHECK(named.SetName(u"  Work inbox  ", false));
  CHECK(named.name == u"Work inbox");
  CHECK(!named.SetName(u"Other", true));  // split
  CHECK(!named.SetName(u"Bad\nName", false));
  CHECK(!named.SetName(std::u16string(257, u'x'), false));
  CHECK(named.name == u"Work inbox");
  CHECK(named.SetName(u"工作 🌙", false));
  named.stashed = true;
  CHECK(named.SetName(u"Saved work", false));
  CHECK_EQ(named.saved_url, first);
  CHECK(named.SetName(u"  ", false));
  CHECK(named.name.empty());
  // A Today tab, which has no saved address, takes a name and an emoji too.
  crescent::PinState today{};
  CHECK(today.SetName(u"Reading", false));
  CHECK(today.SetEmoji(u"🌙", false));
  CHECK(today.name == u"Reading");
  CHECK(today.emoji == u"🌙");
  CHECK(today.saved_url.is_empty());
  std::cout << "PIN_STATE_NAME_PASS\n";
  crescent::PinState icon{first, false};
  CHECK(icon.SetEmoji(u"🌙", false));
  CHECK(!icon.SetEmoji(u"🌙🌙", false));
  CHECK(!icon.SetEmoji(u"A", false));
  CHECK(!icon.SetEmoji(u"1", false));
  CHECK(!icon.SetEmoji(u"\u20e3", false));
  CHECK(!icon.SetEmoji(u"A\u20e3", false));
  CHECK(!icon.SetEmoji(u"🌙\u20e3", false));
  CHECK(!icon.SetEmoji(u"🚀", true));
  CHECK(icon.emoji == u"🌙");
  CHECK(icon.SetEmoji(u"🇸🇬", false));
  CHECK(icon.SetEmoji(u"👨‍👩‍👧‍👦", false));
  CHECK(icon.SetEmoji(u"1️⃣", false));
  CHECK(icon.SetEmoji(u"#\u20e3", false));
  CHECK(icon.SetEmoji(u"*\ufe0f\u20e3", false));
  icon.stashed = true;
  CHECK(icon.SetEmoji(u"🚀", false));
  CHECK_EQ(icon.saved_url, first);
  CHECK(icon.SetEmoji(u" ", false));
  CHECK(icon.emoji.empty());
  std::cout << "PIN_STATE_EMOJI_PASS\n";
  crescent::PinState location{GURL("https://example.test:443/start"), false};
  CHECK(!location.IsAwayFromSavedURL(GURL("https://example.test/start"), true, false));
  CHECK(location.IsAwayFromSavedURL(GURL("https://example.test/start#section"), true, false));
  CHECK(location.IsAwayFromSavedURL(next, true, false));
  CHECK(!location.IsAwayFromSavedURL(next, false, false));
  CHECK(!location.IsAwayFromSavedURL(next, true, true));
  CHECK(!location.IsAwayFromSavedURL(GURL(), true, false));
  location.stashed = true;
  CHECK(!location.IsAwayFromSavedURL(next, true, false));
  location.stashed = false;
  CHECK(location.Replace(next, next, true, false));
  CHECK(!location.IsAwayFromSavedURL(next, true, false));
  location.saved_url = GURL("javascript:alert(1)");
  CHECK(!location.IsAwayFromSavedURL(next, true, false));
  std::cout << "PIN_STATE_LOCATION_PASS\n";
  // Unloaded is the same for a pin on its own and a page of a pinned split view.
  crescent::PinState unloaded{first, false};
  CHECK(!unloaded.IsUnloaded(true, true));
  unloaded.stashed = true;
  CHECK(unloaded.IsUnloaded(true, true));
  CHECK(!unloaded.IsUnloaded(true, false));
  CHECK(!unloaded.IsUnloaded(false, true));
  CHECK(!unloaded.IsAwayFromSavedURL(next, true, false));
  unloaded.saved_url = GURL();
  CHECK(!unloaded.IsUnloaded(true, true));
  unloaded.saved_url = GURL("data:text/html,not-a-pin");
  CHECK(!unloaded.IsUnloaded(true, true));
  unloaded.saved_url = first;
  unloaded.stashed = false;
  CHECK(!unloaded.IsUnloaded(true, true));
  CHECK(unloaded.IsAwayFromSavedURL(next, true, false));
  std::cout << "PIN_STATE_UNLOADED_PASS\n";
  // Unread badges for Favorites (web-app title conventions).
  for (const char16_t* unread : {u"(3) WhatsApp", u"Inbox (12) - Mail", u"[2] Chat",
                                 u"* Slack | general", u"\u2022 Discord", u"(99+) Messages",
                                 u"  (1) Telegram"})
    CHECK(crescent::HasUnreadBadge(unread));
  for (const char16_t* read : {u"WhatsApp", u"(0) WhatsApp", u"Inbox - Mail", u"Price (USD)",
                               u"2*3 math", u"", u"Report ()", u"Chapter [a]"})
    CHECK(!crescent::HasUnreadBadge(read));
  std::cout << "FAVORITES_UNREAD_BADGE_PASS\n";
  // A pin that joins a split view keeps everything: nothing a split disables
  // erases it, and the same data is there once the pages are separate again.
  crescent::PinState joined{GURL("https://mail.example/inbox"), false};
  CHECK(joined.SetName(u"Mail", false));
  CHECK(joined.SetEmoji(u"🌙", false));
  const GURL elsewhere("https://mail.example/thread/7");
  CHECK(!joined.SetName(u"", true));
  CHECK(!joined.SetEmoji(u"", true));
  CHECK(!joined.Replace(elsewhere, elsewhere, true, true));
  CHECK(!joined.CanReset(elsewhere, true, true));
  CHECK(!joined.IsAwayFromSavedURL(elsewhere, true, true));
  CHECK_EQ(joined.saved_url, GURL("https://mail.example/inbox"));
  CHECK(joined.name == u"Mail");
  CHECK(joined.emoji == u"🌙");
  CHECK(joined.CanReset(elsewhere, true, false));
  // Leaving the pins, unpinned or to join a split in Today: the saved address is
  // kept with the tab, and taken back when the tab is pinned again on the saved
  // page or its site. The name and emoji stay on the page whatever it shows.
  const crescent::KeptPin kept = joined.Keep();
  CHECK(!kept.empty());
  CHECK(kept == (crescent::KeptPin{GURL("https://mail.example/inbox")}));
  joined.stashed = true;
  std::optional<crescent::KeptPin> waiting;
  joined.LeavePins(waiting);
  CHECK(waiting == kept);
  // Leaving again, as a tab that is no pin, changes nothing that waits.
  joined.LeavePins(waiting);
  CHECK(waiting == kept);
  crescent::PinState unsaved{GURL("data:text/html,not-a-pin")};
  std::optional<crescent::KeptPin> nothing;
  unsaved.LeavePins(nothing);
  CHECK(!nothing);
  CHECK(joined.saved_url.is_empty());
  CHECK(!joined.stashed);
  CHECK(joined.name == u"Mail");
  CHECK(joined.emoji == u"🌙");
  for (const char* same : {"https://mail.example/inbox", "https://mail.example/thread/7", "https://mail.example/inbox#a",
                           "http://mail.example/", "https://www.mail.example/inbox"}) {
    crescent::PinState again{};
    again.name = u"Renamed in Today";
    CHECK(again.TakeBack(kept, GURL(same)));
    CHECK_EQ(again.saved_url, kept.saved_url);
    CHECK(again.name == u"Renamed in Today");  // never an older name back
    CHECK(again.emoji.empty());                // nor a removed emoji
  }
  // Another site is another pin: the saved address is not taken.
  for (const char* foreign : {"https://docs.example/inbox", "https://mail.example.evil/inbox", "https://sub.mail.example/inbox",
                              "https://mail.example:8443/inbox", "chrome://newtab/", "about:blank", ""}) {
    crescent::PinState fresh{};
    fresh.name = u"Mail";
    fresh.emoji = u"🌙";
    CHECK(!fresh.TakeBack(kept, GURL(foreign)));
    CHECK(fresh.saved_url.is_empty());
    CHECK(fresh.name == u"Mail");
    CHECK(fresh.emoji == u"🌙");
  }
  // A saved page that is not on the web returns only to itself.
  const crescent::KeptPin file{GURL("file:///tmp/synthetic.html")};
  CHECK(file.ReturnsOn(GURL("file:///tmp/synthetic.html")));
  CHECK(!file.ReturnsOn(GURL("file:///tmp/other.html")));
  CHECK(!(crescent::KeptPin{GURL("javascript:alert(1)")}).ReturnsOn(GURL("javascript:alert(1)")));
  CHECK(!(crescent::KeptPin{}).ReturnsOn(GURL()));
  CHECK((crescent::KeptPin{}).empty());
  std::cout << "PIN_STATE_SPLIT_KEEP_PASS\n";
  // Only a page on its own can be renamed or given an emoji.
  CHECK(crescent::CanEditPageLook(false));
  CHECK(!crescent::CanEditPageLook(true));
  std::cout << "PIN_STATE_PAGE_LOOK_PASS\n";
  // The kept record as session data: what is written reads back as itself, an
  // empty record writes nothing, and only a saved address a pin may hold is read.
  for (const char* address : {"https://mail.example/inbox?q=1&x=%22#part", "http://127.0.0.1:8765/a",
                              "file:///tmp/synthetic.html", "chrome://extensions/", "about:blank",
                              "https://b\u00fccher.example/\u00fc"}) {
    const crescent::KeptPin record{GURL(address)};
    const std::string written = crescent::WriteKeptPin(record);
    CHECK(!written.empty()) << address;
    const std::optional<crescent::KeptPin> read = crescent::ReadKeptPin(written);
    CHECK(read.has_value()) << written;
    CHECK(*read == record) << written;
    CHECK_EQ(crescent::WriteKeptPin(read), written);
  }
  CHECK_EQ(crescent::WriteKeptPin(crescent::KeptPin{GURL("https://one.example/")}),
           "{\"url\":\"https://one.example/\"}");
  CHECK(crescent::WriteKeptPin(std::nullopt).empty());
  CHECK(crescent::WriteKeptPin(crescent::KeptPin{}).empty());
  for (const char* wrong : {"", "{", "[]", "\"https://one.example/\"", "{}", "{\"url\":7}", "{\"url\":\"\"}",
                            "{\"url\":\"javascript:alert(1)\"}", "{\"url\":\"data:text/html,x\"}",
                            "{\"url\":\"not a URL\"}", "{\"saved\":\"https://one.example/\"}"}) {
    CHECK(!crescent::ReadKeptPin(wrong).has_value()) << wrong;
  }
  // A record with more in it (a name and emoji, as the build before this wrote)
  // gives its address.
  CHECK(crescent::ReadKeptPin("{\"url\":\"https://one.example/\",\"name\":\"Old\",\"emoji\":\"x\"}") ==
        crescent::KeptPin{GURL("https://one.example/")});
  std::cout << "PIN_STATE_KEPT_RECORD_PASS\n";
  // Closing a pin keeps it. A page of a pinned split view is never closed
  // alone, whatever its address: the whole split view closes. Only a Today
  // page, or a single pin with no saved address, closes.
  using crescent::PageClose;
  // The title another computer has for a pin is its name here, unless its own page calls itself that.
  CHECK(crescent::NameFromTitle(u"my videos", u"Tube") == u"my videos");
  CHECK(crescent::NameFromTitle(u"Tube", u"Tube").empty());
  CHECK(crescent::NameFromTitle(u"Some video", u"") == u"Some video");  // (the page's own title is not known: a pin on another page)
  CHECK(crescent::NameFromTitle(u"", u"Tube").empty());
  CHECK(crescent::NameFromTitle(std::u16string(300, 'a'), u"").size() == 256);
  CHECK(crescent::NameFromTitle(std::u16string(255, 'a') + u"\U0001F600", u"").size() == 255);
  {
    // The title of a pin's own page, whatever page the pin has gone on to.
    const GURL saved("http://tube.test/"), landing("https://www.tube.test/"), video("https://www.tube.test/watch");
    crescent::OwnPage own;
    CHECK(own.Is(saved, saved) && !own.Is(landing, saved) && !own.Is(GURL(), saved));
    own.landing = landing;
    CHECK(own.Is(saved, saved) && own.Is(landing, saved) && !own.Is(video, saved));
    own.Heard(u"Tube", 1000);
    own.Heard(u"", 1100);  // (a page with no title yet says nothing)
    CHECK(own.title == u"Tube");
    own.WentOn(9000);
    CHECK(own.title == u"Tube");
    own.Heard(u"(3) Tube", 10000);
    own.Heard(u"Some video", 20000);  // The next page's title, before its address.
    own.WentOn(20010);
    CHECK(own.title == u"(3) Tube");
    own.Heard(u"Tube", 30000);  // Its own new title, long before it goes on.
    own.WentOn(31000);
    CHECK(own.title == u"Tube");
    crescent::OwnPage fresh;  // The first title there is stays: nothing better is known.
    fresh.Heard(u"Tube", 100);
    fresh.WentOn(150);
    CHECK(fresh.title == u"Tube");
    CHECK(crescent::SiteName(landing) == "tube.test" && crescent::SiteName(GURL("file:///a.pdf")) == "file:///a.pdf" && crescent::SiteName(GURL()).empty());
  }
  using crescent::PageCloseFor;
  CHECK(PageCloseFor(true, false, true) == PageClose::kUnload);
  CHECK(PageCloseFor(true, true, true) == PageClose::kUnloadSplit);
  CHECK(PageCloseFor(true, false, false) == PageClose::kClose);
  CHECK(PageCloseFor(true, true, false) == PageClose::kUnloadSplit);
  CHECK(PageCloseFor(false, false, true) == PageClose::kClose);
  CHECK(PageCloseFor(false, true, true) == PageClose::kClose);
  CHECK(PageCloseFor(false, true, false) == PageClose::kClose);
  std::cout << "PIN_STATE_CLOSE_PASS\n";
  // A preview loads only a page that was neither unloaded for memory nor closed
  // to its saved address.
  using crescent::PreviewMayLoadPage;
  CHECK(PreviewMayLoadPage(false, false));
  CHECK(!PreviewMayLoadPage(false, true));
  CHECK(!PreviewMayLoadPage(true, false));
  CHECK(!PreviewMayLoadPage(true, true));
  std::cout << "PIN_STATE_PREVIEW_PASS\n";
}
