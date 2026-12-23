// Copyright 2026 Crescent Authors. MIT License.
// Hover previews (site_preview_policy.h): which address a Favorite's preview loads, as which account, and how big the card is. The preview's
// identity (user agent and client hints) is not decided here; qa/ in the pull request that made it the Space's own compares the headers.
#include <iostream>
#include <string>

#include "base/at_exit.h"
#include "base/check.h"
#include "crescent/site_preview_policy.h"

namespace {

using crescent::SitePreview;
using crescent::SitePreviewFor;

std::string PreviewOf(const std::string& favorite) {
  const auto site = SitePreviewFor(GURL(favorite));
  return site ? site->preview.spec() : std::string("none");
}
std::string CreateOf(const std::string& favorite) {
  const auto site = SitePreviewFor(GURL(favorite));
  return site ? site->create.spec() : std::string("none");
}

void CheckGmailKeepsTheFavoritesAccount() {
  // No account in the address: the default one, as before.
  CHECK(PreviewOf("https://mail.google.com/mail/") == "https://mail.google.com/mail/");
  CHECK(PreviewOf("https://mail.google.com/") == "https://mail.google.com/mail/");
  CHECK(PreviewOf("https://mail.google.com/mail/#inbox") == "https://mail.google.com/mail/");
  CHECK(CreateOf("https://mail.google.com/mail/") == "https://mail.google.com/mail/?view=cm&fs=1");
  // "/u/N/", whichever page of the account the Favorite is on.
  CHECK(PreviewOf("https://mail.google.com/mail/u/0/#inbox") == "https://mail.google.com/mail/u/0/");
  CHECK(PreviewOf("https://mail.google.com/mail/u/1/#inbox") == "https://mail.google.com/mail/u/1/");
  CHECK(PreviewOf("https://mail.google.com/mail/u/12/#search/from%3Aa") == "https://mail.google.com/mail/u/12/");
  CHECK(PreviewOf("https://mail.google.com/mail/u/2") == "https://mail.google.com/mail/u/2/");
  CHECK(CreateOf("https://mail.google.com/mail/u/1/#inbox") == "https://mail.google.com/mail/u/1/?view=cm&fs=1");
  // `authuser` in the query.
  CHECK(PreviewOf("https://mail.google.com/mail/?authuser=1") == "https://mail.google.com/mail/?authuser=1");
  CHECK(PreviewOf("https://mail.google.com/mail/?tab=rm&authuser=2&ogbl") == "https://mail.google.com/mail/?authuser=2");
  CHECK(CreateOf("https://mail.google.com/mail/?authuser=1") == "https://mail.google.com/mail/?authuser=1&view=cm&fs=1");
  CHECK(PreviewOf("https://mail.google.com/mail/?authuser=name%40example.org") ==
        "https://mail.google.com/mail/?authuser=name%40example.org");
  // The path's account wins over a query's.
  CHECK(PreviewOf("https://mail.google.com/mail/u/3/?authuser=1") == "https://mail.google.com/mail/u/3/");
  // Anything else in the address is not carried: not a number, nothing safe to put in a query (no "=", no "&").
  CHECK(PreviewOf("https://mail.google.com/mail/u/x/") == "https://mail.google.com/mail/");
  CHECK(PreviewOf("https://mail.google.com/mail/u/1234/") == "https://mail.google.com/mail/");
  CHECK(PreviewOf("https://mail.google.com/mail/?authuser=1%26evil=1") == "https://mail.google.com/mail/");
  CHECK(PreviewOf("https://mail.google.com/mail/?authuser=1&evil=1") == "https://mail.google.com/mail/?authuser=1");
  CHECK(PreviewOf("https://mail.google.com/mail/?authuser=") == "https://mail.google.com/mail/");
  CHECK(PreviewOf("https://mail.google.com/mail/?authuser=a;b") == "https://mail.google.com/mail/");
  CHECK(PreviewOf("https://mail.google.com/mail/?foo=authuser=1") == "https://mail.google.com/mail/");
  CHECK(PreviewOf("https://mail.google.com/mail/?other_authuser=1") == "https://mail.google.com/mail/");
  // The host is exact.
  CHECK(PreviewOf("https://mail.google.com.evil.example/mail/u/1/") == "none");
}

void CheckCalendarKeepsTheFavoritesAccount() {
  CHECK(PreviewOf("https://calendar.google.com/calendar/") == "https://calendar.google.com/calendar/r/agenda");
  CHECK(PreviewOf("https://calendar.google.com/calendar/u/0/r") == "https://calendar.google.com/calendar/u/0/r/agenda");
  CHECK(PreviewOf("https://calendar.google.com/calendar/u/1/r/week") == "https://calendar.google.com/calendar/u/1/r/agenda");
  CHECK(CreateOf("https://calendar.google.com/calendar/u/1/r/week") == "https://calendar.google.com/calendar/u/1/r/eventedit");
  CHECK(CreateOf("https://calendar.google.com/calendar/r") == "https://calendar.google.com/calendar/r/eventedit");
  CHECK(PreviewOf("https://calendar.google.com/calendar/r?authuser=2") == "https://calendar.google.com/calendar/r/agenda?authuser=2");
  CHECK(CreateOf("https://calendar.google.com/calendar/r?authuser=2") == "https://calendar.google.com/calendar/r/eventedit?authuser=2");
  CHECK(PreviewOf("https://calendar.google.com/calendar/b/1/r/week") == "https://calendar.google.com/calendar/b/1/r/agenda");
  CHECK(CreateOf("https://calendar.google.com/calendar/b/1/r/week") == "https://calendar.google.com/calendar/b/1/r/eventedit");
  CHECK(PreviewOf("https://mail.google.com/mail/b/1/") == "https://mail.google.com/mail/");  // Gmail has no such form here
  CHECK(PreviewOf("https://calendar.google.com/calendar/b/x/r") == "https://calendar.google.com/calendar/r/agenda");
  // Gmail's number is not Calendar's, and the other way round.
  CHECK(PreviewOf("https://calendar.google.com/mail/u/1/") == "https://calendar.google.com/calendar/r/agenda");
  CHECK(PreviewOf("https://mail.google.com/calendar/u/1/") == "https://mail.google.com/mail/");
  CHECK(SitePreviewFor(GURL("https://calendar.google.com/calendar/u/0/r"))->create_label == u"New event");
  CHECK(SitePreviewFor(GURL("https://calendar.google.com/calendar/u/0/r"))->name == u"Google Calendar");
}

void CheckOutlookKeepsTheMailbox() {
  CHECK(PreviewOf("https://outlook.office.com/mail/") == "https://outlook.office.com/mail/");
  CHECK(PreviewOf("https://outlook.office.com/mail/inbox") == "https://outlook.office.com/mail/");
  CHECK(PreviewOf("https://outlook.office.com/mail/0/inbox") == "https://outlook.office.com/mail/0/");
  CHECK(PreviewOf("https://outlook.office.com/mail/1/inbox/id/ABC") == "https://outlook.office.com/mail/1/");
  CHECK(CreateOf("https://outlook.office.com/mail/1/inbox") == "https://outlook.office.com/mail/1/deeplink/compose");
  CHECK(CreateOf("https://outlook.office.com/mail/inbox") == "https://outlook.office.com/mail/deeplink/compose");
  CHECK(PreviewOf("https://outlook.office.com/calendar/view/week") == "https://outlook.office.com/calendar/view/day");
  CHECK(PreviewOf("https://outlook.office.com/calendar/1/view/week") == "https://outlook.office.com/calendar/1/view/day");
  CHECK(CreateOf("https://outlook.office.com/calendar/1/view/week") == "https://outlook.office.com/calendar/1/deeplink/compose");
  CHECK(PreviewOf("https://outlook.live.com/mail/0/") == "https://outlook.live.com/mail/0/");
  CHECK(PreviewOf("https://outlook.office365.com/mail/2/") == "https://outlook.office365.com/mail/2/");
  CHECK(SitePreviewFor(GURL("https://outlook.office.com/calendar/view/week"))->name == u"Outlook Calendar");
  CHECK(SitePreviewFor(GURL("https://outlook.office.com/mail/inbox"))->name == u"Outlook");
  // "inbox" is not a number, and a long number is not a mailbox.
  CHECK(PreviewOf("https://outlook.office.com/mail/inbox/1/") == "https://outlook.office.com/mail/");
  CHECK(PreviewOf("https://outlook.office.com/mail/12345/") == "https://outlook.office.com/mail/");
}

void CheckTheOtherAppsAreAsTheyWere() {
  CHECK(PreviewOf("https://github.com/org/repo/pull/1") == "https://github.com/notifications");
  CHECK(!SitePreviewFor(GURL("https://github.com/org/repo"))->create.is_valid());
  CHECK(PreviewOf("https://notion.so/page-1") == "https://www.notion.so/");
  CHECK(PreviewOf("https://www.notion.so/page-1") == "https://www.notion.so/");
  CHECK(PreviewOf("https://linear.app/team/issue/X-1") == "https://linear.app/");
  CHECK(PreviewOf("https://www.figma.com/file/abc") == "https://www.figma.com/files/recents-and-sharing");
  CHECK(PreviewOf("https://figma.com/file/abc") == "https://www.figma.com/files/recents-and-sharing");
  CHECK(PreviewOf("http://mail.google.com/mail/u/1/") == "none");
  CHECK(PreviewOf("https://example.com/") == "none");
  CHECK(PreviewOf("not a url") == "none");
  CHECK(PreviewOf("") == "none");
}

// Every preview is the app's desktop page in a card with room for it: the card is wider than a phone's 360, and the zoom leaves the page at
// least a tablet's width, whichever app.
void CheckEveryCardGivesTheDesktopPageRoom() {
  for (const char* favorite :
       {"https://mail.google.com/mail/u/1/", "https://calendar.google.com/calendar/u/1/r", "https://outlook.office.com/mail/",
        "https://outlook.office.com/calendar/", "https://github.com/", "https://www.notion.so/", "https://linear.app/",
        "https://www.figma.com/"}) {
    const auto site = SitePreviewFor(GURL(favorite));
    CHECK(site);
    CHECK(site->CssWidth() >= crescent::kPreviewMinCssWidth);
    CHECK(site->width >= 360 && site->height >= 360);
    CHECK(site->zoom_factor > 0);
    // The page is never drawn larger than it is.
    CHECK(site->zoom_factor <= 1.0);
  }
}

// Chromium's hover card is shown on every row but a Favorite whose site has a preview.
void CheckAPreviewReplacesTheHoverCard() {
  for (const char* favorite : {"https://mail.google.com/mail/u/1/", "https://github.com/org/repo", "https://linear.app/x"}) {
    const bool has = SitePreviewFor(GURL(favorite)).has_value();
    CHECK(has);
    CHECK(!crescent::HoverCardShownFor(/*favorite=*/true, has));
    CHECK(crescent::HoverCardShownFor(/*favorite=*/false, has));  // a pinned or Today row of the same site keeps its card
  }
  const bool none = SitePreviewFor(GURL("https://example.com/")).has_value();
  CHECK(!none);
  CHECK(crescent::HoverCardShownFor(/*favorite=*/true, none));  // a Favorite with no preview keeps its card
  CHECK(crescent::HoverCardShownFor(/*favorite=*/false, none));
}

}  // namespace

// The card hangs under its Favorite. On a screen it is too tall for it gets shorter, and is not pushed over the sidebar.
void CheckTheCardFitsBesideItsTile() {
  using crescent::PreviewHeightFor;
  CHECK_EQ(PreviewHeightFor(640, 100, 900), 640);  // room enough
  CHECK_EQ(PreviewHeightFor(640, 184, 500), 484);  // 2560 x 1440 at 200%
  CHECK_EQ(PreviewHeightFor(640, 700, 200), 640);  // a window at the bottom of the screen: the card goes above
  CHECK_EQ(PreviewHeightFor(640, 220, 240), 224);  // 1920 x 1080 at 200%, the tile in the middle
  CHECK_EQ(PreviewHeightFor(640, 194, 194), 178);  // 1366 x 768 at 150%, a tall taskbar
  CHECK_EQ(PreviewHeightFor(640, 146, 146), 130);  // 1366 x 768 at 200%
  CHECK_EQ(PreviewHeightFor(640, 60, 80), crescent::kMinPreviewHeight);
}

int main() {
  base::AtExitManager manager;
  CheckGmailKeepsTheFavoritesAccount();
  CheckCalendarKeepsTheFavoritesAccount();
  CheckOutlookKeepsTheMailbox();
  CheckTheOtherAppsAreAsTheyWere();
  CheckEveryCardGivesTheDesktopPageRoom();
  CheckAPreviewReplacesTheHoverCard();
  CheckTheCardFitsBesideItsTile();
  std::cout << "SITE_PREVIEW_ADDRESSES_PASS\n";
  return 0;
}
