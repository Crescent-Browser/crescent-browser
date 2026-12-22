// Copyright 2026 Crescent Authors. MIT License.
// Tests for the rules of the two features that read history (v0.2 step 7, row 23): the watch key, the hosts an `unwatched` section reads, when the agreement for them
// stands, the addresses a mod may ask about, and which history permissions a turned-on mod holds.
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "native/core/config/history_match.h"
#include "native/core/config/mods_page.h"
#include "native/core/config/mods_state.h"
#include "native/core/config/pages_map.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

using Words = std::vector<std::string>;

void Same(const std::string& a, const std::string& b) {
  const std::optional<std::string> x = WatchKey(a), y = WatchKey(b);
  Check(x && y && *x == *y, "the same page: " + a + " and " + b);
}
void Different(const std::string& a, const std::string& b) {
  const std::optional<std::string> x = WatchKey(a), y = WatchKey(b);
  Check(x && y && *x != *y, "another page: " + a + " and " + b);
}

void Keys() {
  Same("https://example.com/a", "https://example.com/a");
  Same("http://example.com/a", "https://example.com/a");
  Same("https://www.example.com/a", "https://example.com/a");
  Same("https://EXAMPLE.com./a", "https://example.com/a");
  Same("https://example.com:443/a", "https://example.com/a");
  Same("http://example.com:80/a", "https://example.com/a");
  Same("https://example.com/a#part", "https://example.com/a");
  Same("https://example.com", "https://example.com/");
  Different("https://example.com/a", "https://example.com/b");
  Different("https://example.com/a", "https://example.com/A");
  Different("https://example.com/a", "https://example.com/a/");
  Different("https://example.com/a?id=1", "https://example.com/a?id=2");
  Different("https://example.com/a?id=1", "https://example.com/a");
  Different("https://example.com/a?id=1&x=1", "https://example.com/a?id=1");
  Different("https://example.com/a#/item/1", "https://example.com/a#/item/2");
  Different("https://example.com/a#!1", "https://example.com/a#!2");
  Different("https://example.com:8443/a", "https://example.com/a");
  Different("https://m.example.com/a", "https://example.com/a");
  Different("https://blog.example.com/a", "https://example.com/a");
  Different("https://www.com/a", "https://com/a");

  const std::string video = "https://www.youtube.com/watch?v=abcDEF_-123";
  Same(video, "https://youtube.com/watch?v=abcDEF_-123&t=30s");
  Same(video, "https://m.youtube.com/watch?feature=share&v=abcDEF_-123");
  Same(video, "http://youtu.be/abcDEF_-123?si=x");
  Same(video, "https://www.youtube.com/shorts/abcDEF_-123");
  Same(video, "https://www.youtube.com/live/abcDEF_-123#t=1");
  Different(video, "https://www.youtube.com/watch?v=abcDEF_-124");
  Different(video, "https://www.youtube.com/watch?v=abcdef_-123");
  Different(video, "https://www.youtube.com/playlist?v=abcDEF_-123");
  Different(video, "https://www.youtube.com/watch?v=abcDEF_-123&v=abcDEF_-124");
  Different(video, "https://www.youtube.com/watch?v=abcDEF_-124&v=abcDEF_-123");
  Different(video, "https://www.youtube.com/watch?v=abc");
  // A percent-written plain character is that character, in the name and in the id.
  Same(video, "https://www.youtube.com/watch?%76=abcDEF_-123");
  Same(video, "https://www.youtube.com/watch?v=%61bcDEF%5F%2d123&t=1");
  Different(video, "https://www.youtube.com/watch?v=abcDEF_-123&%76=abcDEF_-124");
  Different(video, "https://www.youtube.com/watch?%76=abcDEF_-124&v=abcDEF_-123");
  Different(video, "https://www.youtube.com/watch?v%3dabcDEF_-123");
  Different(video, "https://www.youtube.com/watch?v=abcDEF_-123%26");
  Different(video, "https://www.youtube.com:8443/watch?v=abcDEF_-123");
  Different(video, "https://youtube.evil.example/watch?v=abcDEF_-123");
  Different(video, "https://youtu.be.example.com/abcDEF_-123");
  Different(video, "https://music.youtube.com/watch?v=abcDEF_-123");
  Different("https://example.com/watch?v=abcDEF_-123", video);

  for (const char* bad : {"", "example.com/a", "ftp://example.com/a", "javascript:alert(1)", "file:///etc/hosts", "https:///a", "https://user@example.com/a", "https://[::1]/a",
                          "https://example.com:x/a", "https://exa mple.com/a", "https://example.com/a b", "https://example.com/\n", "chrome://history"}) {
    Check(!WatchKey(bad).has_value(), std::string("no key: ") + bad);
  }
}

PageFile Page(const std::string& sections) {
  return ReadPageFile("morning", "v = 1\n" + sections);
}
std::string Section(const std::string& id, const std::string& kind, const std::string& feed) {
  return "[[section]]\nid = \"" + id + "\"\nkind = \"" + kind + "\"\nfeed = \"" + feed + "\"\n";
}

void Agreement() {
  Check(HistorySitesFor("www.example.com") == Words{"example.com"}, "the site without www.");
  Check(HistorySitesFor("www.youtube.com") == (Words{"youtu.be", "youtube.com"}), "YouTube is two hosts");
  Check(HistorySitesFor("youtu.be") == (Words{"youtu.be", "youtube.com"}), "youtu.be is YouTube");
  Check(HistorySitesFor("feeds.example.com") == Words{"feeds.example.com"}, "another name is another site");

  const PageFile page = Page(Section("a", "unwatched", "https://www.youtube.com/@one") + Section("b", "unwatched", "https://example.org/feed") +
                             Section("c", "feed", "https://news.example.com/feed") + Section("d", "unwatched", "https://youtube.com/@two"));
  Check(page.ok && page.sections.size() == 4, "the page reads");
  const Words hosts = UnwatchedHistoryHosts(page);
  Check(hosts == (Words{"example.org", "youtu.be", "youtube.com"}), "the hosts of the unwatched sections only, once each");
  Check(HistoryAgreementStands(hosts, hosts), "the same hosts");
  Check(!HistoryAgreementStands({"example.org", "youtube.com"}, hosts), "a host more than was agreed to");
  Check(!HistoryAgreementStands({"example.org", "other.com", "youtu.be", "youtube.com"}, hosts), "a host fewer than was agreed to");
  Check(!HistoryAgreementStands({}, {}), "nothing to agree to is no agreement");
  Check(IsOnHistorySites("https://www.youtube.com/watch?v=abcDEF_-123", hosts), "on a site that is read");
  Check(IsOnHistorySites("http://youtu.be/abcDEF_-123", hosts), "youtu.be is read");
  Check(!IsOnHistorySites("https://blog.example.org/a", hosts), "a name under a site is not looked up");
  Check(!IsOnHistorySites("https://example.com/a", hosts), "another site");
  Check(!IsOnHistorySites("not an address", hosts), "no address");
}

void ModBounds() {
  const Words named = {"youtube.com", "example.org"};
  for (const char* yes : {"https://youtube.com/", "http://www.youtube.com/watch?v=1", "https://a.b.example.org/x"}) Check(IsModHistoryAddress(yes, named), std::string("named: ") + yes);
  for (const char* no : {"https://notyoutube.com/", "https://youtube.com.evil.com/", "https://example.com/", "file:///youtube.com", "https://youtube.com@evil.com/",
                         "https://evil.com/?u=youtube.com", "chrome://youtube.com/"}) {
    Check(!IsModHistoryAddress(no, named), std::string("not named: ") + no);
  }
  Check(!IsModHistoryAddress("https://youtube.com/" + std::string(kMaxModHistoryUrlBytes, 'a'), named), "an address that is too long");
  Check(!IsModHistoryAddress("https://youtube.com/", {}), "no site named");
  Check(!IsHostOrUnder("a", ""), "no site");
}

void Grants() {
  const std::string hash(64, 'a'), other(64, 'b');
  ModRecord record;
  record.on = true;
  record.approved = hash;
  Check(!DecideGrant(nullptr, hash, {"history.visited"}).has_value(), "no record, no grant");
  Check(!DecideGrant(&record, other, {"history.visited"}).has_value(), "shown for other content");
  ModRecord off = record;
  off.on = false;
  Check(!DecideGrant(&off, hash, {"history.visited"}).has_value(), "a mod that is off");
  const std::optional<ModRecord> granted = DecideGrant(&record, hash, {"history.visited", "spaces.read", "nothing", "history.visited"});
  Check(granted && GrantedHistory(&*granted, hash) == Words{"history.visited"}, "only the history ones, once");
  Check(GrantedHistory(&*granted, other).empty(), "not for other content");
  Check(GrantedHistory(nullptr, hash).empty(), "no record");
  const std::optional<ModRecord> more = DecideGrant(&*granted, hash, {"history.search"});
  Check(more && GrantedHistory(&*more, hash) == (Words{"history.visited", "history.search"}), "what was allowed stays");
  ModRecord changed = *more;
  changed.approved = other;
  Check(GrantedHistory(&changed, other).empty() && GrantedHistory(&changed, hash).empty(), "another content takes it back");
  const ModRecord turned_off = DecideTurnOff(&*more);
  Check(turned_off.granted.empty() && turned_off.granted_for.empty() && GrantedHistory(&turned_off, hash).empty(), "turning off takes it back");
  ModRecord was_off = *more;
  was_off.on = false;
  Check(GrantedHistory(&was_off, hash).empty(), "a mod that is off holds none");
  ModRead read;
  read.kind = ModReadKind::kValid;
  read.hash = hash;
  read.staged_ok = true;
  const TurnOnDecision again = DecideTurnOn(&was_off, read, hash, ModEnvironment());
  Check(again.ok && again.record.granted.empty() && again.record.granted_for.empty(), "a turn-on starts with nothing allowed");
}

void Asks() {
  const ModHistoryAsk ask = BuildHistoryAsk("Feeds", {"history.visited"}, {"youtube.com", "example.org"});
  Check(ask.permissions == Words{"history.visited"}, "what Allow gives");
  Check(ask.title == "Let this mod see your history?" && BuildHistoryAsk(std::string(500, 'n'), {"history.visited"}, {"youtube.com"}).title == ask.title,
        "the title is short, whatever the name and the sites");
  Check(ask.lines.size() > 4 && ask.lines[0].find("Feeds") != std::string::npos && ask.lines[1] == "  youtube.com" && ask.lines[2] == "  example.org",
        "the body names the mod and each site on a line");
  Check(ask.lines.size() > 4 && ask.lines[4] == "  See which pages on youtube.com and example.org you have visited", "the sentence names the sites");
  Check(BuildHistoryAsk("Feeds", {"history.visited"}, {}).permissions.empty(), "no site: nothing to ask");
  Check(BuildHistoryAsk("Feeds", {"spaces.read"}, {"youtube.com"}).permissions.empty(), "no history permission: nothing to ask");
  Check(ModHistorySentences({"history.visited", "history.search"}, {"a.com", "b.com", "c.com", "d.com", "e.com", "f.com"}).at(1).find("f.com") != std::string::npos,
        "every site is told, however many");
}

}  // namespace

int main() {
  Keys();
  Agreement();
  ModBounds();
  Grants();
  Asks();
  std::printf("history match: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
