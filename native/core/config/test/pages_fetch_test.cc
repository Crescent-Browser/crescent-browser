// Copyright 2026 Crescent Authors. MIT License.
// Tests for what a page of yours fetches (pages_net.h, pages_feed.h, pages_calendar.h): the classes of addresses, RSS, Atom and JSON Feed as real feeds write them and as
// hostile ones do, the feed a web page names, links and dates, and iCalendar events with time zones, repeats, exceptions and files made to hurt.
#include <array>
#include <chrono>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/pages_calendar.h"
#include "native/core/config/pages_feed.h"
#include "native/core/config/pages_map.h"
#include "native/core/config/pages_net.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.substr(0, 700).c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
std::string Repeated(const std::string& text, size_t count) {
  std::string out;
  out.reserve(text.size() * count);
  for (size_t i = 0; i < count; ++i) out += text;
  return out;
}

// ---- Addresses ----

void Addresses() {
  g_section = "addresses";
  const auto v4 = [](uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    const std::array<uint8_t, 4> bytes = {a, b, c, d};
    return ClassifyIpAddress(bytes);
  };
  const auto v6 = [](const std::vector<std::pair<int, int>>& set) {
    std::array<uint8_t, 16> bytes = {};
    for (const auto& [at, value] : set) bytes[static_cast<size_t>(at)] = static_cast<uint8_t>(value);
    return ClassifyIpAddress(bytes);
  };
  for (const auto& a : std::vector<std::array<int, 4>>{{127, 0, 0, 1}, {127, 255, 255, 255}, {10, 1, 2, 3}, {172, 16, 0, 1}, {172, 31, 255, 255}, {192, 168, 1, 1},
                                                      {169, 254, 169, 254}, {100, 64, 0, 1}, {100, 127, 255, 255}, {0, 0, 0, 0}, {0, 1, 2, 3}}) {
    Check(v4(static_cast<uint8_t>(a[0]), static_cast<uint8_t>(a[1]), static_cast<uint8_t>(a[2]), static_cast<uint8_t>(a[3])) == AddressClass::kLocal,
          "local " + std::to_string(a[0]) + "." + std::to_string(a[1]));
  }
  for (const auto& a : std::vector<std::array<int, 4>>{{192, 0, 0, 8}, {192, 0, 2, 1}, {192, 88, 99, 1}, {198, 18, 0, 1}, {198, 19, 255, 255}, {198, 51, 100, 7},
                                                      {203, 0, 113, 9}, {224, 0, 0, 1}, {239, 255, 255, 250}, {240, 0, 0, 1}, {255, 255, 255, 255}}) {
    Check(v4(static_cast<uint8_t>(a[0]), static_cast<uint8_t>(a[1]), static_cast<uint8_t>(a[2]), static_cast<uint8_t>(a[3])) == AddressClass::kSpecial,
          "special " + std::to_string(a[0]) + "." + std::to_string(a[1]));
  }
  for (const auto& a : std::vector<std::array<int, 4>>{{1, 1, 1, 1}, {8, 8, 8, 8}, {11, 0, 0, 1}, {126, 0, 0, 1}, {128, 0, 0, 1}, {172, 15, 0, 1}, {172, 32, 0, 1},
                                                      {192, 169, 0, 1}, {100, 63, 0, 1}, {100, 128, 0, 1}, {198, 17, 0, 1}, {198, 20, 0, 1}, {223, 255, 255, 255}}) {
    Check(v4(static_cast<uint8_t>(a[0]), static_cast<uint8_t>(a[1]), static_cast<uint8_t>(a[2]), static_cast<uint8_t>(a[3])) == AddressClass::kPublic,
          "public " + std::to_string(a[0]) + "." + std::to_string(a[1]));
  }
  Check(v6({{15, 1}}) == AddressClass::kLocal, "::1");
  Check(v6({}) == AddressClass::kLocal, "::");
  Check(v6({{0, 0xfc}}) == AddressClass::kLocal && v6({{0, 0xfd}, {15, 1}}) == AddressClass::kLocal, "unique local");
  Check(v6({{0, 0xfe}, {1, 0x80}}) == AddressClass::kLocal && v6({{0, 0xfe}, {1, 0xc0}}) == AddressClass::kLocal, "link and site local");
  Check(v6({{0, 0xff}, {15, 1}}) == AddressClass::kSpecial, "multicast");
  Check(v6({{10, 0xff}, {11, 0xff}, {12, 127}, {15, 1}}) == AddressClass::kLocal, "mapped loopback");
  Check(v6({{10, 0xff}, {11, 0xff}, {12, 192}, {13, 168}, {15, 1}}) == AddressClass::kLocal, "mapped private");
  Check(v6({{10, 0xff}, {11, 0xff}, {12, 8}, {13, 8}, {14, 8}, {15, 8}}) == AddressClass::kPublic, "mapped public");
  Check(v6({{12, 127}, {15, 1}}) == AddressClass::kSpecial, "the old compatible form");
  Check(v6({{0, 0x00}, {1, 0x64}, {2, 0xff}, {3, 0x9b}, {12, 10}, {15, 1}}) == AddressClass::kLocal, "NAT64 of a private address");
  Check(v6({{0, 0x00}, {1, 0x64}, {2, 0xff}, {3, 0x9b}, {12, 8}, {13, 8}, {14, 8}, {15, 8}}) == AddressClass::kPublic, "NAT64 of a public address");
  Check(v6({{0, 0x00}, {1, 0x64}, {2, 0xff}, {3, 0x9b}, {5, 1}, {12, 8}}) == AddressClass::kLocal, "NAT64, local use");
  Check(v6({{0, 0x20}, {1, 0x02}, {2, 127}, {5, 1}}) == AddressClass::kLocal, "6to4 of loopback");
  Check(v6({{8, 0xff}, {9, 0xff}, {12, 10}, {15, 1}}) == AddressClass::kLocal, "translated, private");
  const auto peer = [](std::initializer_list<std::pair<size_t, uint8_t>> set) {
    std::array<uint8_t, 16> bytes{};
    for (const auto& [at, byte] : set) bytes[at] = byte;
    return IsRefusedPeer(bytes);
  };
  Check(peer({{0, 0x00}, {1, 0x64}, {2, 0xff}, {3, 0x9b}, {12, 192}, {13, 168}, {15, 1}}), "a private address behind NAT64 is not used");
  Check(peer({{10, 0xff}, {11, 0xff}, {12, 10}, {15, 1}}), "nor a mapped one");
  Check(peer({{15, 1}}), "nor ::1");
  Check(IsRefusedPeer(std::array<uint8_t, 4>{224, 0, 0, 1}), "nor multicast");
  Check(!IsRefusedPeer(std::array<uint8_t, 4>{127, 0, 0, 1}), "plain IPv4 local is the network service's to refuse");
  Check(!IsRefusedPeer(std::array<uint8_t, 4>{93, 184, 216, 34}), "a public one is used");
  Check(v6({{0, 0x20}, {1, 0x02}, {2, 8}, {3, 8}}) == AddressClass::kPublic, "6to4 of a public address");
  Check(v6({{0, 0x20}, {1, 0x01}, {15, 1}}) == AddressClass::kSpecial, "Teredo");
  Check(v6({{0, 0x20}, {1, 0x01}, {2, 0x0d}, {3, 0xb8}}) == AddressClass::kLocal, "documentation");
  Check(v6({{0, 0x26}, {1, 0x06}, {2, 0x47}, {15, 1}}) == AddressClass::kPublic, "an ordinary address");
  Check(v6({{0, 0x40}}) == AddressClass::kSpecial, "outside global unicast");
  const std::array<uint8_t, 3> odd = {1, 2, 3};
  Check(ClassifyIpAddress(odd) == AddressClass::kSpecial, "a length that is no address");

  Check(PageFetchHost("https://Example.COM./a?b=1") == std::optional<std::string>("example.com"), "the host of an address");
  for (const char* bad : {"http://example.com/", "https://127.0.0.1/", "https://[::1]/", "https://2130706433/", "https://0x7f.0.0.1/", "https://localhost/",
                          "https://a.localhost/", "https://user@example.com/", "https://u:p@example.com/", "ftp://example.com/", "https:///x", " https://example.com/",
                          "https://example.com/ x", "https://example.com:70000/"}) {
    Check(!PageFetchHost(bad), std::string("not fetched: ") + bad);
  }
}

// ---- Feeds ----

constexpr int64_t kNow = 1798000000;  // 2026-12-23T...

Feed Read(const std::string& text, size_t limit = 10) { return ReadFeed(text, "https://example.com/blog/feed.xml", limit, kNow); }

void Rss() {
  g_section = "rss";
  const Feed feed = Read(R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE rss PUBLIC "-//Netscape//DTD RSS 0.91//EN" "http://my.netscape.com/publish/formats/rss-0.91.dtd">
<rss version="2.0" xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:media="http://search.yahoo.com/mrss/">
  <channel>
    <title>News &amp; Notes</title>
    <link>https://example.com/</link>
    <!-- a comment with <item> in it -->
    <item>
      <title><![CDATA[First <b>post</b>]]></title>
      <media:title>not this one</media:title>
      <link>/posts/1</link>
      <pubDate>Tue, 22 Dec 2026 08:00:00 +0800</pubDate>
      <description>&lt;p&gt;Body&lt;/p&gt;</description>
    </item>
    <item>
      <title>Second &#233;&#x2014;</title>
      <guid>https://example.com/posts/2</guid>
      <dc:date>2026-12-21T10:00:00Z</dc:date>
    </item>
    <item><title>No link</title><guid isPermaLink="false">https://example.com/nope</guid></item>
    <item><title>Script</title><link>javascript:alert(1)</link><pubDate>Fri, 01 Jan 2100 00:00:00 GMT</pubDate></item>
    <item></item>
  </channel>
</rss>)");
  Check(feed.ok, "reads: " + feed.problem);
  CheckEq(feed.title, "News & Notes", "title");
  Check(feed.entries.size() == 4, "four entries: " + std::to_string(feed.entries.size()));
  if (feed.entries.size() != 4) return;
  CheckEq(feed.entries[0].title, "First <b>post</b>", "a plain title is shown as it is written, as text");
  CheckEq(feed.entries[0].url, "https://example.com/posts/1", "a relative link");
  Check(feed.entries[0].published == std::optional<int64_t>(1797897600), "an RFC 822 date");
  CheckEq(feed.entries[1].title, "Second é—", "numbered entities");
  CheckEq(feed.entries[1].url, "https://example.com/posts/2", "a guid that is a link");
  Check(feed.entries[1].published.has_value(), "dc:date");
  CheckEq(feed.entries[2].url, "", "a guid that is not a permalink");
  CheckEq(feed.entries[3].url, "", "a script address is no link");
  Check(!feed.entries[3].published, "a date far ahead is not believed");
  Check(Read("<rss><channel>" + Repeated("<item><title>x</title></item>", 60) + "</channel></rss>", 3).entries.size() == 3, "the limit");
}

void Atom() {
  g_section = "atom";
  const Feed feed = Read(R"(<?xml version="1.0"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title type="text">Releases</title>
  <entry>
    <title type="html">&lt;em&gt;v1&lt;/em&gt; &amp;amp; more</title>
    <link rel="self" href="https://example.com/self"/>
    <link rel="alternate" type="text/html" href="//other.example.org/r/1"/>
    <updated>2026-12-20T08:00:00Z</updated>
    <published>2026-12-19T08:00:00+01:00</published>
  </entry>
  <entry><title>two</title><link href="r/2"/></entry>
</feed>)");
  Check(feed.ok, "reads: " + feed.problem);
  CheckEq(feed.title, "Releases", "title");
  Check(feed.entries.size() == 2, "two entries");
  if (feed.entries.size() != 2) return;
  CheckEq(feed.entries[0].title, "v1 & more", "html titles become plain text");
  CheckEq(feed.entries[0].url, "https://other.example.org/r/1", "the alternate link, scheme from the feed");
  Check(feed.entries[0].published == std::optional<int64_t>(1797663600), "published before updated");
  CheckEq(feed.entries[1].url, "https://example.com/blog/r/2", "relative to the feed's folder");
  const Feed prefixed = Read(R"(<a:feed xmlns:a="http://www.w3.org/2005/Atom"><a:title>P</a:title><a:entry><a:title>e</a:title></a:entry></a:feed>)");
  Check(prefixed.ok && prefixed.title == "P" && prefixed.entries.size() == 1, "with a prefix");
}

void JsonFeed() {
  g_section = "json feed";
  const Feed feed = Read(R"({"version":"https://jsonfeed.org/version/1.1","title":"J","items":[
    {"id":"1","url":"https://example.com/1","title":"one","date_published":"2026-12-01T00:00:00Z"},
    {"id":"2","external_url":"http://example.org/2","content_text":"first words\nmore"},
    {"id":"3","url":"data:text/html,x","title":5},
    7]})");
  Check(feed.ok, "reads: " + feed.problem);
  Check(feed.entries.size() == 2, "what has neither title nor link is left out: " + std::to_string(feed.entries.size()));
  if (feed.entries.size() == 2) {
    CheckEq(feed.entries[1].title, "first words more", "no title: its words, on one line");
    CheckEq(feed.entries[1].url, "http://example.org/2", "external_url");
  }
  Check(!Read(R"({"items":[]})").ok, "JSON that is not a feed");
  Check(!Read("{").ok, "broken JSON");
  Check(!Read(R"({"version":"https://jsonfeed.org/version/1","items":)" + Repeated("[", 100) + Repeated("]", 100) + "}").ok, "deep JSON");
}

void HostileFeeds() {
  g_section = "hostile feeds";
  const Feed laughs = Read(R"(<?xml version="1.0"?><!DOCTYPE rss [<!ENTITY a "aaaa"><!ENTITY b "&a;&a;&a;">]><rss><channel><title>&b;</title></channel></rss>)");
  Check(!laughs.ok && Has(laughs.problem, "definitions of its own"), "entity definitions are refused: " + laughs.problem);
  const Feed external = Read(R"(<!DOCTYPE rss SYSTEM "file:///etc/passwd"><rss><channel><title>&xxe;</title></channel></rss>)");
  Check(external.ok && external.title == "&xxe;", "an entity that is not XML's own stays as written: " + external.title);
  const auto padded = [](const std::string& inside) { return "<rss><channel><item><title>t</title></item>" + inside + "</channel></rss>"; };
  Check(Read(padded(Repeated("<a>", 20) + Repeated("</a>", 20))).ok, "some depth");
  Check(!Read(padded(Repeated("<a>", 200) + Repeated("</a>", 200))).ok, "too deep");
  Check(!Read("<rss><channel>" + Repeated("<a/>", kMaxXmlElements + 1) + "</channel></rss>").ok, "too many elements");
  Check(!Read(padded(Repeated(" ", kMaxFetchBytes))).ok, "too large");
  const Feed future = Read("<rss><channel><item><title>t</title><pubDate>Fri, 01 Jan 2100 00:00:00 GMT</pubDate></item></channel></rss>");
  Check(future.ok && future.entries.size() == 1 && !future.entries[0].published, "a date in the future is not believed");
  for (const char* broken : {"", "   ", "plain words", "<rss><channel>", "<rss><channel></rss></channel>", "<rss><channel><item><title>x</title>", "<rss", "<!-- ",
                             "<rss/>", "<?xml version='1.0'?><unknown/>", "<rss><channel/></rss><rss/>", "<rdf:RDF></rdf:RDF>", "\x80\x80", "<a b='>'></c>"}) {
    const Feed feed = Read(broken);
    Check(!feed.ok && !feed.problem.empty() && feed.entries.empty(), std::string("not a feed: ") + broken);
  }
  Check(!Read("<?xml version='1.0' encoding='ISO-8859-1'?><rss><channel/></rss>").ok, "another encoding");
  Check(!Read(std::string("<rss><channel><title>\xff</title></channel></rss>")).ok, "not UTF-8");
  const Feed long_title = Read("<rss><channel><title>" + Repeated("é", 500) + "</title></channel></rss>");
  Check(long_title.ok && long_title.title.size() == kMaxFetchedText, "a title is cut between characters: " + std::to_string(long_title.title.size()));
  CheckEq(CleanFetchedText("  a\t\n b\xE2\x80\xAE" "c\x01 d\xff ", 100), "a bc d", "controls, bidi and bad bytes");
  const Feed page = Read("<!DOCTYPE html><html><head></head></html>");
  Check(!page.ok && page.web_page, "a web page says so");
  // Truncations of a good feed never crash and never give half a feed.
  const std::string good = "<?xml version=\"1.0\"?><rss><channel><title>t</title><item><title><![CDATA[a]]></title><link>https://e.com/</link></item></channel></rss>";
  for (size_t length = 0; length < good.size(); ++length) Check(!Read(good.substr(0, length)).ok, "cut at " + std::to_string(length));
  Check(Read(good).ok, "whole");
}

void Discovery() {
  g_section = "discovery";
  const std::string base = "https://www.youtube.com/@channel";
  CheckEq(FindFeedLink(R"(<html><head><!-- <link rel="alternate" type="application/rss+xml" href="/commented"> -->
<script>var x = '<link rel="alternate" type="application/rss+xml" href="/script">';</script>
<link rel="stylesheet" href="/a.css"><link rel="alternate" type="text/html" href="/lang">
<LINK TITLE="a > b" REL='alternate' TYPE="application/rss+xml" href="/feeds/videos.xml?channel_id=1&amp;x=2"></head>)", base),
          "https://www.youtube.com/feeds/videos.xml?channel_id=1&x=2", "the first feed link");
  CheckEq(FindFeedLink("<link rel=alternate type=application/atom+xml href=feed.atom>", "https://example.com/a/b"), "https://example.com/a/feed.atom", "unquoted");
  CheckEq(FindFeedLink(R"(<link rel="alternate" type="application/rss+xml" href="http://example.com/feed">)", base), "", "http is not fetched");
  CheckEq(FindFeedLink(R"(<link rel="alternate" type="application/rss+xml" href="https://127.0.0.1/feed">)", base), "", "an address is not followed");
  CheckEq(FindFeedLink(Repeated(" ", kMaxDiscoveryBytes) + R"(<link rel="alternate" type="application/rss+xml" href="/late">)", base), "", "only the start");
  CheckEq(FindFeedLink("<link rel=alternate type=application/rss+xml href=", base), "", "cut short");
  CheckEq(FindFeedLink("<<<<<link", base), "", "noise");
  CheckEq(ResolvePageLink("https://e.com", "x"), "https://e.com/x", "a base with no path");
  CheckEq(ResolvePageLink("https://e.com/a?b=/c/d", "x"), "https://e.com/x", "a slash in the query is no folder");
  CheckEq(ResolvePageLink("https://e.com/a", "?q=1"), "https://e.com/a?q=1", "a query");
  CheckEq(ResolvePageLink("https://e.com/a", "mailto:a@b.c"), "", "another scheme");
  Check(ParseMailDate("Sat, 12-Dec-26 08:00:00 EST").has_value(), "the old form");
  Check(!ParseMailDate("32 Dec 2026 08:00:00 GMT") && !ParseMailDate("soon") && !ParseMailDate("1 Foo 2026 00:00 GMT"), "no dates");
}

// ---- Calendars ----

// A stand-in for the zone database: the computer is at +08:00; "Europe/London" is UTC in winter; "Nowhere" is unknown.
std::optional<int64_t> Zone(std::string_view name, const CivilTime& time) {
  int offset = 0;
  if (name.empty() || name == "Asia/Singapore") offset = 8 * 3600;
  else if (name != "Europe/London") return std::nullopt;
  return DaysFromCivil(time.date.year, time.date.month, time.date.day) * 86400 + time.hour * 3600 + time.minute * 60 + time.second - offset;
}

const CivilDate kToday = {2026, 12, 22};  // a Tuesday

std::string Calendar1(const std::string& events) { return "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n" + events + "END:VCALENDAR\r\n"; }
std::string Event(const std::string& lines) { return "BEGIN:VEVENT\r\n" + lines + "END:VEVENT\r\n"; }

std::string Titles(const Calendar& calendar) {
  std::string titles;
  for (const CalendarEvent& event : calendar.events) titles += event.title + ";";
  return titles;
}
Calendar ReadCal(const std::string& events, int days = 1) { return ReadCalendar(Calendar1(events), kToday, days, &Zone); }

void Calendars() {
  g_section = "calendar";
  const Calendar real = ReadCal(
      "BEGIN:VTIMEZONE\r\nTZID:Europe/London\r\nBEGIN:STANDARD\r\nDTSTART:19701025T020000\r\nRRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n" +
      Event("UID:1\r\nSUMMARY:Stand\\, up\\; no\\\\tes\\nnow\r\nDTSTART;TZID=Europe/London:20261222T010000\r\nDTEND;TZID=Europe/London:20261222T013000\r\nLOCATION:Room \r\n one\r\n"
            "BEGIN:VALARM\r\nSUMMARY:alarm\r\nDTSTART:20260101T000000\r\nEND:VALARM\r\n") +
      Event("UID:2\r\nSUMMARY:Holiday\r\nDTSTART;VALUE=DATE:20261220\r\nDTEND;VALUE=DATE:20261224\r\n") +
      Event("UID:3\r\nSUMMARY:Yesterday\r\nDTSTART;VALUE=DATE:20261221\r\n") +
      Event("UID:4\r\nSUMMARY:Lunch\r\nDTSTART:20261222T040000Z\r\nDURATION:PT1H\r\n") +
      Event("UID:5\r\nSUMMARY:Early\r\nDTSTART:20261221T230000\r\nDTEND:20261222T000000\r\n") +
      Event("UID:6\r\nSUMMARY:Over midnight\r\nDTSTART:20261221T230000\r\nDTEND:20261222T003000\r\n") +
      Event("UID:7\r\nSUMMARY:Gone\r\nSTATUS:CANCELLED\r\nDTSTART:20261222T040000Z\r\n"));
  Check(real.ok && real.not_read == 0, "reads: " + real.problem);
  CheckEq(Titles(real), "Holiday;Over midnight;Stand, up; no\\tes now;Lunch;", "the day's events, all-day first, by start");
  if (real.events.size() == 4) {
    CheckEq(real.events[2].place, "Room one", "a folded line");
    Check(real.events[2].start == DaysFromCivil(2026, 12, 22) * 86400 + 3600 && real.events[2].end - real.events[2].start == 1800, "a zone");
    Check(real.events[0].all_day && real.events[0].first_day == CivilDate{2026, 12, 20} && real.events[0].end_day == CivilDate{2026, 12, 24}, "all day");
  }

  // A file from a secret address that says the address again.
  const std::vector<std::string> secret = {"https://cal.example.org/private-0a1b2c/basic.ics?key=x%2Fy"};
  const auto echo = [&secret](const std::string& text) {
    const Calendar calendar = ReadCalendar(Calendar1(Event("SUMMARY:" + text + "\r\nLOCATION:" + text + "\r\nDTSTART;VALUE=DATE:20261222\r\n")), kToday, 1, &Zone, secret);
    return calendar.events.size() == 1 ? calendar.events[0].title + "|" + calendar.events[0].place : std::string("no event");
  };
  const std::string hidden = std::string(kRepeatsSecretTitle) + "|";
  CheckEq(echo("See " + secret[0]), hidden, "as written");
  CheckEq(echo("GET /private-0a1b2c/basic.ics?key=x%2Fy HTTP/1.1"), hidden, "as a site sees it");
  CheckEq(echo("https://cal.example.org/priv\r\n ate-0a1b2c/basic.ics?key=x/y"), hidden, "decoded, and folded");
  CheckEq(echo("/private-0a1b"), "/private-0a1b|/private-0a1b", "a part of it is not looked for");
  CheckEq(echo("/private-0a1b\xe2\x80\x8e" "2c/basic.ics?key=x%2Fy"), hidden, "with a mark inside that the page would not get");
  CheckEq(echo(std::string(kMaxFetchedText - 20, 'a') + secret[0]), hidden, "where the page would get only the start of it");
  CheckEq(echo("Lunch"), "Lunch|Lunch", "anything else is shown");
  // Two encoded spaces, which are one in the text that the page gets.
  const auto spaced = [](const std::string& text) {
    const Calendar calendar = ReadCalendar(Calendar1(Event("SUMMARY:" + text + "\r\nLOCATION:" + text + "\r\nDTSTART;VALUE=DATE:20261222\r\n")), kToday, 1, &Zone, {"https://cal.example.org/my%20%20own/basic.ics"});
    return calendar.events.size() == 1 ? calendar.events[0].title + "|" + calendar.events[0].place : std::string("no event");
  };
  CheckEq(spaced("GET /my  own/basic.ics"), hidden, "decoded, with its two spaces");
  CheckEq(spaced("GET /my%20%20own/basic.ics"), hidden, "and as written");
  CheckEq(Titles(ReadCal(Event("SUMMARY:See " + secret[0] + "\r\nDTSTART;VALUE=DATE:20261222\r\n"))), "See " + secret[0] + ";", "an address that is no secret is shown");

  const auto repeats = [&](const std::string& start, const std::string& rule, int days, const std::string& more = "") {
    return ReadCal(Event("UID:r\r\nSUMMARY:r\r\nDTSTART;VALUE=DATE:" + start + "\r\nRRULE:" + rule + "\r\n" + more), days);
  };
  const auto days_of = [](const Calendar& calendar) {
    std::string days;
    for (const CalendarEvent& event : calendar.events) days += std::to_string(event.first_day.month) + "/" + std::to_string(event.first_day.day) + " ";
    return days;
  };
  CheckEq(days_of(repeats("20200101", "FREQ=DAILY", 3)), "12/22 12/23 12/24 ", "daily from long ago");
  CheckEq(days_of(repeats("20261201", "FREQ=DAILY;INTERVAL=2", 4)), "12/23 12/25 ", "every second day");
  CheckEq(days_of(repeats("20261220", "FREQ=DAILY;COUNT=3", 7)), "12/22 ", "a count ends it");
  CheckEq(days_of(repeats("20261220", "FREQ=DAILY;UNTIL=20261223", 7)), "12/22 12/23 ", "until ends it");
  CheckEq(days_of(repeats("20261201", "FREQ=WEEKLY;BYDAY=TU,TH", 14)), "12/22 12/24 12/29 12/31 ", "weekly by day");
  CheckEq(days_of(repeats("20261201", "FREQ=WEEKLY;INTERVAL=2;BYDAY=TU", 30)), "12/29 1/12 ", "every second week");
  CheckEq(days_of(repeats("20260127", "FREQ=MONTHLY;BYDAY=-1TU", 14)), "12/29 ", "the last Tuesday");
  CheckEq(days_of(repeats("20260127", "FREQ=MONTHLY;BYDAY=4TU", 10)), "12/22 ", "the fourth Tuesday");
  CheckEq(days_of(repeats("20260122", "FREQ=MONTHLY", 40)), "12/22 1/22 ", "monthly on the start's day");
  CheckEq(days_of(repeats("20261031", "FREQ=MONTHLY", 14)), "12/31 ", "a short month has no 31st");
  CheckEq(days_of(repeats("20260101", "FREQ=MONTHLY;BYMONTHDAY=-1", 14)), "12/31 ", "the last day");
  CheckEq(days_of(repeats("20201225", "FREQ=YEARLY", 14)), "12/25 ", "yearly");
  CheckEq(days_of(repeats("20201224", "FREQ=YEARLY;BYMONTH=12;BYDAY=4TH", 14)), "12/24 ", "a fourth Thursday of December");
  CheckEq(days_of(repeats("20261222", "FREQ=DAILY;COUNT=4", 7, "EXDATE;VALUE=DATE:20261223,20261224\r\n")), "12/22 12/25 ", "exceptions, and they count");
  for (const char* rule : {"FREQ=HOURLY", "FREQ=SECONDLY", "FREQ=MONTHLY;BYSETPOS=1;BYDAY=MO", "FREQ=YEARLY;BYWEEKNO=1", "FREQ=DAILY;INTERVAL=0", "FREQ=DAILY;COUNT=x",
                           "nonsense", "INTERVAL=2", "FREQ=YEARLY;BYDAY=MO", "FREQ=WEEKLY;BYDAY=2MO", "FREQ=DAILY;BYHOUR=3"}) {
    const Calendar calendar = repeats("20261222", rule, 7);
    Check(calendar.ok && calendar.events.empty() && calendar.not_read == 1, std::string("not read, and counted: ") + rule);
  }
  Check(ReadCal(Event("DTSTART:20261222T010000Z\r\nRDATE:20261223T010000Z\r\n")).not_read == 1, "RDATE is not read");

  // A changed occurrence replaces the one it names.
  const std::string weekly = Event("UID:w\r\nSUMMARY:weekly\r\nDTSTART;TZID=Asia/Singapore:20261201T100000\r\nRRULE:FREQ=WEEKLY\r\n");
  const Calendar moved = ReadCal(weekly + Event("UID:w\r\nSUMMARY:moved\r\nRECURRENCE-ID;TZID=Asia/Singapore:20261222T100000\r\nDTSTART;TZID=Asia/Singapore:20261222T150000\r\n"));
  CheckEq(Titles(moved), "moved;", "one occurrence moved");
  const Calendar cancelled = ReadCal(weekly + Event("UID:w\r\nSTATUS:CANCELLED\r\nRECURRENCE-ID;TZID=Asia/Singapore:20261222T100000\r\nDTSTART;TZID=Asia/Singapore:20261222T100000\r\n"));
  CheckEq(Titles(cancelled), "", "one occurrence cancelled");
  const Calendar until = ReadCal(Event("UID:u\r\nSUMMARY:u\r\nDTSTART;TZID=Asia/Singapore:20261221T100000\r\nRRULE:FREQ=DAILY;UNTIL=20261222T020000Z\r\n"), 3);
  Check(until.events.size() == 1, "until is the instant, included");
  Check(ReadCal(Event("DTSTART;TZID=Nowhere:20261222T100000\r\nDTEND;TZID=Nowhere:20261222T110000\r\n")).not_read == 1, "an unknown zone is not guessed");

  // Dates that lie.
  const Calendar lies = ReadCal(Event("SUMMARY:backwards\r\nDTSTART:20261222T040000Z\r\nDTEND:20261221T040000Z\r\n") + Event("SUMMARY:april\r\nDTSTART:20260431T000000Z\r\n") +
                                Event("SUMMARY:ages\r\nDTSTART:19000101T000000Z\r\n") + Event("SUMMARY:forever\r\nDTSTART;VALUE=DATE:19700101\r\nDTEND;VALUE=DATE:22000101\r\n") +
                                Event("SUMMARY:no start\r\n"));
  CheckEq(Titles(lies), "backwards;", "an end before the start is no length; an impossible date is no event; a span is at most a year");
}

void HostileCalendars() {
  g_section = "hostile calendars";
  for (const char* bad : {"", "hello", "<html>", "BEGIN:VEVENT\r\nEND:VEVENT\r\n", "BEGIN:VCARD\r\nEND:VCARD\r\n"}) {
    Check(!ReadCalendar(bad, kToday, 1, &Zone).ok, std::string("not a calendar: ") + bad);
  }
  Check(!ReadCalendar(Calendar1(Repeated("BEGIN:X\r\n", 100)), kToday, 1, &Zone).ok, "too deeply nested");
  Check(!ReadCalendar(Calendar1(Repeated("X-PAD:x\r\n", kMaxFetchBytes / 9 + 1)), kToday, 1, &Zone).ok, "too large");
  const Calendar endless = ReadCal(Event("DTSTART;VALUE=DATE:19000101\r\nRRULE:FREQ=DAILY;COUNT=999999\r\n"));
  Check(endless.ok && endless.events.empty() && endless.not_read == 1, "a repeat that takes too many steps is given up and counted");
  const Calendar birthday = ReadCal(Event("SUMMARY:born\r\nDTSTART;VALUE=DATE:19501222\r\nRRULE:FREQ=YEARLY\r\n"));
  Check(birthday.ok && birthday.events.size() == 1 && birthday.not_read == 0, "a yearly birthday from long ago");
  const Calendar odd = ReadCal(Event("DTSTART:someday\r\n") + Event("DTSTART;VALUE=DATE:15000101\r\n"));
  Check(odd.ok && odd.events.empty() && odd.not_read == 2, "a start that cannot be read is counted");
  // A selector written many times is one selector.
  const std::string mondays = "BYDAY=" + Repeated("MO,", 300) + "MO";
  const Calendar doubled = ReadCal(Event("DTSTART:20240101T040000Z\r\nRRULE:FREQ=WEEKLY;COUNT=999999;" + mondays + "\r\n"), 14);
  Check(doubled.ok && doubled.not_read == 0 && doubled.events.size() == 2, "repeated selectors are one");
  // What a rule costs is what it makes, not how many periods it has: 57 years of every day is more than one event may take.
  const Calendar wide = ReadCal(Event("DTSTART;VALUE=DATE:19700101\r\nRRULE:FREQ=YEARLY;BYMONTH=1,2,3,4,5,6,7,8,9,10,11,12;BYDAY=MO,TU,WE,TH,FR,SA,SU;COUNT=999999\r\n"));
  Check(wide.ok && wide.events.empty() && wide.not_read == 1, "candidates are what is counted");
  {
    const std::string months = "BYMONTH=" + Repeated("1,2,3,4,5,6,7,8,9,10,11,12,", 30) + "1";
    const std::string days = "BYDAY=" + Repeated("MO,TU,WE,TH,FR,SA,SU,", 50) + "MO";
    const std::string heavy = Repeated(Event("DTSTART;VALUE=DATE:19700101\r\nRRULE:FREQ=YEARLY;" + months + ";" + days + ";COUNT=999999\r\n"), 700);
    const auto began = std::chrono::steady_clock::now();
    const Calendar read = ReadCal(heavy);
    Check(read.ok && read.not_read == 700, "a file of wide repeats is given up, event by event");
    Check(std::chrono::steady_clock::now() - began < std::chrono::seconds(20), "and in good time");
  }
  const Calendar many = ReadCal(Repeated(Event("DTSTART:20261222T040000Z\r\n"), 120));
  Check(many.ok && many.events.size() == kMaxCalendarShown && many.more == 70, "at most 50 shown, the rest counted");
  const Calendar over = ReadCal(Repeated(Event("DTSTART:20200101T000000Z\r\n"), kMaxCalendarEvents + 5));
  Check(over.ok && Has(over.problem, "first 5000"), "only so many events are read: " + over.problem);
  const Calendar line = ReadCal(Event("SUMMARY:" + Repeated("y", 100000) + "\r\n " + Repeated("z", 100000) + "\r\nDTSTART:20261222T040000Z\r\n"));
  Check(line.ok && line.events.size() == 1 && line.events[0].title.size() == kMaxFetchedText, "a long line and a long title");
  // Repeats that never come, and very many of them: bounded.
  const Calendar never = ReadCal(Repeated(Event("DTSTART;VALUE=DATE:19700101\r\nRRULE:FREQ=YEARLY;BYMONTH=2;BYMONTHDAY=30\r\n"), 200));
  Check(never.ok && never.events.empty(), "30 February never comes, and it ends");
  const Calendar counted = ReadCal(Repeated(Event("DTSTART;VALUE=DATE:19700101\r\nRRULE:FREQ=DAILY;COUNT=999999\r\n"), 100));
  Check(counted.ok && counted.not_read > 0, "a count that has to be walked is walked only so far");
  const Calendar huge = ReadCal(Event("DTSTART;VALUE=DATE:19700101\r\nRRULE:FREQ=YEARLY;INTERVAL=999999\r\n"));
  Check(huge.ok && huge.events.empty(), "a huge interval");
  const std::string good = Calendar1(Event("SUMMARY:s\r\nDTSTART;TZID=\"Europe/London\":20261222T040000\r\nRRULE:FREQ=DAILY\r\n"));
  for (size_t length = 0; length < good.size(); ++length) ReadCalendar(good.substr(0, length), kToday, 1, &Zone);
  Check(ReadCalendar(good, kToday, 1, &Zone).events.size() == 1, "quoted parameter");
}

}  // namespace

void LocalNames() {
  g_section = "local names";
  for (const char* host : {"localhost", "LocalHost.", "a.localhost", "router", "ROUTER.", "printer.local", "Printer.LOCAL.", "db.internal", "nas.home.arpa", "home.arpa", "HOME.ARPA.",
                           "tv.lan", "box.localdomain", "localhost.localdomain"}) {
    Check(!PageFetchHost("https://" + std::string(host) + "/feed"), std::string("never fetched: ") + host);
    Check(!PageFetchHost("https://" + std::string(host) + ":8443/feed"), std::string("nor on a port: ") + host);
  }
  for (const char* host : {"example.com", "local.example.com", "lan.example.net", "internal.example.org", "mylocal.example", "a.arpa.example"}) {
    Check(PageFetchHost("https://" + std::string(host) + "/feed").has_value(), std::string("an ordinary name: ") + host);
  }
}

int main() {
  LocalNames();
  Addresses();
  Rss();
  Atom();
  JsonFeed();
  HostileFeeds();
  Discovery();
  Calendars();
  HostileCalendars();
  std::fprintf(stderr, "%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
