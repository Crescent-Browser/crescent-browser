// Copyright 2026 Crescent Authors. MIT License.
// Tests for provider_cache.h: what a provider's answers are remembered by, how long, how many, and what clears them. The time is an argument, so every test sets it.
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/provider_cache.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}

std::vector<ProviderRow> Rows(const std::string& tag) { return {{"label " + tag, "value " + tag, ""}, {"second " + tag, "v2 " + tag, "sub"}}; }

bool Is(const std::optional<std::vector<ProviderRow>>& got, const std::string& tag) { return got.has_value() && *got == Rows(tag); }

void HitAndMiss() {
  g_section = "hit and miss";
  ProviderCache cache;
  cache.Put("user.jira", "c1", "fix login", Rows("a"), 60, 1000);
  Check(Is(cache.Get("user.jira", "c1", "fix login", 1000), "a"), "the same id, content and query, at once");
  Check(Is(cache.Get("user.jira", "c1", "fix login", 30000), "a"), "...and later, inside the time");
  Check(!cache.Get("user.jira", "c1", "fix logi", 1000), "another query");
  Check(!cache.Get("user.jira", "c1", "fix login ", 1000), "the exact query: a space on the end is another");
  Check(!cache.Get("user.jira", "c1", "Fix login", 1000), "...and so is a capital letter");
  Check(!cache.Get("user.jira", "c2", "fix login", 1000), "another content");
  Check(!cache.Get("user.other", "c1", "fix login", 1000), "another entry id");
  Check(!cache.Get("user.jir", "c1", "fix login", 1000) && !cache.Get("user.jiraa", "c1", "fix login", 1000), "an id that is a prefix, or has an extra letter");
  Check(Is(cache.Get("user.jira", "c1", "fix login", 1000), "a"), "a miss does not forget the answer");
  // An empty query is a query: a provider with min_chars 0 asks it.
  cache.Put("user.jira", "c1", "", Rows("empty"), 60, 1000);
  Check(Is(cache.Get("user.jira", "c1", "", 1000), "empty") && Is(cache.Get("user.jira", "c1", "fix login", 1000), "a"), "the empty query is its own key");
  // A list with no rows is an answer: the program ran and found nothing.
  cache.Put("user.jira", "c1", "nothing", {}, 60, 1000);
  const auto none = cache.Get("user.jira", "c1", "nothing", 1000);
  Check(none.has_value() && none->empty(), "no rows is an answer that is remembered");
  // Put again for the same key replaces the answer; it is not a second one.
  cache.Put("user.jira", "c1", "fix login", Rows("b"), 60, 2000);
  Check(Is(cache.Get("user.jira", "c1", "fix login", 2000), "b") && cache.Size("user.jira") == 3, "the same key put again is replaced: " + std::to_string(cache.Size("user.jira")));
}

void Expiry() {
  g_section = "expiry";
  ProviderCache cache;
  cache.Put("user.a", "c", "q", Rows("a"), 30, 1000);
  Check(Is(cache.Get("user.a", "c", "q", 30999), "a"), "one millisecond before the time is up");
  Check(!cache.Get("user.a", "c", "q", 31000), "at the time it is up");
  Check(cache.Size() == 0, "an answer that is up is forgotten when it is asked for");
  cache.Put("user.a", "c", "q", Rows("a"), 30, 1000);
  Check(!cache.Get("user.a", "c", "q", 1000000), "long after");
  // cache_seconds comes from the entry: 1 second is 1,000 ms, 3,600 is an hour.
  cache.Put("user.a", "c", "one", Rows("1"), 1, 5000);
  Check(Is(cache.Get("user.a", "c", "one", 5999), "1") && !cache.Get("user.a", "c", "one", 6000), "one second");
  cache.Put("user.a", "c", "hour", Rows("h"), 3600, 5000);
  Check(Is(cache.Get("user.a", "c", "hour", 5000 + 3599999), "h") && !cache.Get("user.a", "c", "hour", 5000 + 3600000), "an hour");
  // Each answer has its own time.
  cache.Put("user.a", "c", "early", Rows("e"), 10, 0);
  cache.Put("user.a", "c", "late", Rows("l"), 100, 0);
  Check(!cache.Get("user.a", "c", "early", 10000) && Is(cache.Get("user.a", "c", "late", 10000), "l"), "a short answer is gone and a long one stays");
  // Zero keeps nothing.
  ProviderCache zero;
  zero.Put("user.a", "c", "q", Rows("a"), 0, 0);
  Check(zero.Size() == 0 && !zero.Get("user.a", "c", "q", 0), "cache_seconds 0 keeps nothing");
  zero.Put("user.a", "c", "q", Rows("a"), -5, 0);
  Check(zero.Size() == 0, "and a number under 0 keeps nothing too");
  // A clock that goes back makes an answer stale.
  ProviderCache back;
  back.Put("user.a", "c", "q", Rows("a"), 30, 100000);
  Check(!back.Get("user.a", "c", "q", 99999) && back.Size() == 0, "a time before the put is stale, and forgotten");
  // The time may be anything an int64 can be.
  ProviderCache big;
  const int64_t high = std::numeric_limits<int64_t>::max() - 10;
  big.Put("user.a", "c", "q", Rows("a"), 30, high);
  Check(Is(big.Get("user.a", "c", "q", high), "a") && Is(big.Get("user.a", "c", "q", high + 5), "a"), "a time near the top of the range does not wrap into the past");
  Check(Is(big.Get("user.a", "c", "q", std::numeric_limits<int64_t>::max()), "a"), "...and the last time there is is not past a 30-second answer put 10 ms before it");
  // At the very top an answer is not up at once, as an end time that saturated would make it.
  ProviderCache top;
  top.Put("user.a", "c", "q", Rows("a"), 30, std::numeric_limits<int64_t>::max());
  Check(Is(top.Get("user.a", "c", "q", std::numeric_limits<int64_t>::max()), "a"), "put at the largest time, and asked for at the largest time: fresh");
  // The other end: an answer put at the smallest time, asked for at the largest, is up, and the difference does not wrap into a small one.
  ProviderCache bottom;
  bottom.Put("user.a", "c", "q", Rows("a"), 30, std::numeric_limits<int64_t>::min());
  Check(Is(bottom.Get("user.a", "c", "q", std::numeric_limits<int64_t>::min() + 29999), "a") && !bottom.Get("user.a", "c", "q", std::numeric_limits<int64_t>::min() + 30000),
        "at the smallest time the 30 seconds count the same way");
  bottom.Put("user.a", "c", "q", Rows("a"), 30, std::numeric_limits<int64_t>::min());
  Check(!bottom.Get("user.a", "c", "q", std::numeric_limits<int64_t>::max()), "put at the smallest time and asked for at the largest: up (the gap is 2^64 - 1 ms)");
  // The edge of the lifetime itself, near the top: up when the difference is the lifetime.
  ProviderCache edge;
  edge.Put("user.a", "c", "q", Rows("a"), 1, high - 1000);
  Check(Is(edge.Get("user.a", "c", "q", high - 1), "a") && !edge.Get("user.a", "c", "q", high), "1 s put at 10 ms below the top minus 1 s: up exactly 1000 ms later");
  // Put sweeps what is up, whoever it belongs to.
  ProviderCache sweep;
  sweep.Put("user.a", "c", "q", Rows("a"), 10, 0);
  sweep.Put("user.b", "c", "q", Rows("b"), 10, 0);
  sweep.Put("user.c", "c", "q", Rows("c"), 10, 20000);
  Check(sweep.Size() == 1 && sweep.Size("user.c") == 1, "a put forgets the answers of every provider that are up: " + std::to_string(sweep.Size()));
}

void Cap() {
  g_section = "cap";
  ProviderCache cache;
  for (int i = 0; i < 32; ++i) cache.Put("user.a", "c", "q" + std::to_string(i), Rows(std::to_string(i)), 600, 1000 + i);
  Check(cache.Size("user.a") == 32, "32 queries are kept");
  Check(Is(cache.Get("user.a", "c", "q0", 2000), "0") && Is(cache.Get("user.a", "c", "q31", 2000), "31"), "the first and the last are there");
  cache.Put("user.a", "c", "q32", Rows("32"), 600, 1100);
  Check(cache.Size("user.a") == 32, "a 33rd takes a place, it does not add one");
  Check(!cache.Get("user.a", "c", "q0", 2000), "the oldest was the one that went");
  Check(Is(cache.Get("user.a", "c", "q1", 2000), "1") && Is(cache.Get("user.a", "c", "q32", 2000), "32"), "the next oldest and the new one are there");
  // A put of a query that is already there is not a new query: nothing goes.
  cache.Put("user.a", "c", "q5", Rows("five"), 600, 1200);
  Check(cache.Size("user.a") == 32 && Is(cache.Get("user.a", "c", "q1", 2000), "1") && Is(cache.Get("user.a", "c", "q5", 2000), "five"), "a query put again takes no extra place");
  // ...and it is now the newest, so the next to go is q1.
  cache.Put("user.a", "c", "q33", Rows("33"), 600, 1300);
  Check(!cache.Get("user.a", "c", "q1", 2000) && Is(cache.Get("user.a", "c", "q5", 2000), "five") && Is(cache.Get("user.a", "c", "q2", 2000), "2"), "a refreshed query is the youngest");
  // The cap is for each provider: another provider's answers neither count nor go.
  ProviderCache two;
  for (int i = 0; i < 32; ++i) two.Put("user.a", "c", "q" + std::to_string(i), Rows("a"), 600, 1000 + i);
  two.Put("user.b", "c", "only", Rows("b"), 600, 1100);
  two.Put("user.a", "c", "extra", Rows("a"), 600, 1200);
  Check(two.Size("user.a") == 32 && two.Size("user.b") == 1 && Is(two.Get("user.b", "c", "only", 1300), "b"), "32 for one provider do not push out another's answer: " + std::to_string(two.Size()));
  for (int i = 0; i < 40; ++i) two.Put("user.b", "c", "b" + std::to_string(i), Rows("b"), 600, 1300 + i);
  Check(two.Size("user.b") == 32 && two.Size("user.a") == 32 && two.Size() == 64, "40 more for the second leave the first at 32");
  // A stale answer does not use a place.
  ProviderCache stale;
  for (int i = 0; i < 32; ++i) stale.Put("user.a", "c", "q" + std::to_string(i), Rows("a"), 10, 0);
  stale.Put("user.a", "c", "fresh", Rows("f"), 10, 20000);
  Check(stale.Size("user.a") == 1 && Is(stale.Get("user.a", "c", "fresh", 20000), "f"), "answers that are up make room at once");
}

void Changes() {
  g_section = "changes";
  ProviderCache cache;
  cache.Put("user.a", "old", "q1", Rows("1"), 600, 0);
  cache.Put("user.a", "old", "q2", Rows("2"), 600, 0);
  cache.Put("user.b", "old", "q1", Rows("b"), 600, 0);
  cache.Put("user.a", "new", "q1", Rows("new"), 600, 10);
  Check(cache.Size("user.a") == 1 && !cache.Get("user.a", "old", "q1", 10) && !cache.Get("user.a", "old", "q2", 10), "an answer under a new content forgets the old content's answers");
  Check(Is(cache.Get("user.a", "new", "q1", 10), "new") && Is(cache.Get("user.b", "old", "q1", 10), "b"), "the new one and another provider's are there");
  cache.Clear();
  Check(cache.Size() == 0 && !cache.Get("user.a", "new", "q1", 10) && !cache.Get("user.b", "old", "q1", 10), "Clear forgets everything");
  cache.Put("user.a", "new", "q1", Rows("again"), 600, 20);
  Check(Is(cache.Get("user.a", "new", "q1", 20), "again"), "and the cache is usable after it");
  cache.Clear();
  cache.Clear();
  Check(cache.Size() == 0, "Clear on nothing is fine");
}

void Queries() {
  g_section = "queries";
  ProviderCache cache;
  const std::string longest(4096, 'q');
  cache.Put("user.a", "c", longest, Rows("a"), 60, 0);
  Check(Is(cache.Get("user.a", "c", longest, 0), "a"), "a query of 4,096 bytes, the longest argument a program may be given, is kept");
  cache.Put("user.a", "c", longest + "q", Rows("b"), 60, 0);
  Check(!cache.Get("user.a", "c", longest + "q", 0) && cache.Size("user.a") == 1, "an answer for a query of 4,097 bytes is not kept (the cache does not decide whether the query can run)");
  cache.Put("user.a", "c", "a\xC3\xA9", Rows("u"), 60, 0);
  Check(Is(cache.Get("user.a", "c", "a\xC3\xA9", 0), "u") && !cache.Get("user.a", "c", "ae", 0), "a query with a letter of two bytes is its own key");
  const std::string with_nul("a\0b", 3);
  cache.Put("user.a", "c", with_nul, Rows("n"), 60, 0);
  Check(Is(cache.Get("user.a", "c", with_nul, 0), "n") && !cache.Get("user.a", "c", "a", 0), "a NUL is part of the key and does not end it");
}

CommandEntry ProviderEntry(const std::string& body, const std::string& id = "user.jira") {
  ParseResult parsed = ParseJsonc("{\"commands\": [{\"id\": \"" + id + "\", \"title\": \"Jira\", \"aliases\": [\"jira\"], " + body + "}]}");
  Check(parsed.ok, "the test entry parses");
  CommandsResolved r = ResolveCommands(parsed.value);
  Check(r.entries.size() == 1 && r.warnings.empty(), "the test entry is good: " + (r.warnings.empty() ? std::string() : r.warnings[0]));
  return r.entries.empty() ? CommandEntry() : r.entries[0];
}

std::string ContentOf(const std::string& body, const std::string& id = "user.jira") { return ProviderCacheContent(ProviderEntry(body, id)); }

void Content() {
  g_section = "content";
  const std::string run = R"("provider": {"run": ["/bin/echo", "{query}"]})";
  const std::string base = ContentOf(run);
  Check(!base.empty(), "an entry has a content");
  Check(base == ContentOf(run, "user.other"), "the content is the entry's, not its id");
  Check(base == ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"], "max_rows": 6, "cache_seconds": 30, "timeout_ms": 2000, "min_chars": 1})"), "the defaults written out are the defaults");
  // Every field the person can write, and every one that follows from it, gives another content.
  Check(base != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}", "x"]})"), "another program argument");
  Check(base != ContentOf(R"("provider": {"run": ["/bin/cat", "{query}"]})"), "another program");
  Check(base != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"], "max_rows": 5})"), "another number of rows");
  Check(base != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"], "cache_seconds": 0})"), "cache_seconds from 30 to 0");
  Check(base != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"], "cache_seconds": 31})"), "cache_seconds from 30 to 31");
  Check(base != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"], "timeout_ms": 5000})"), "another time limit");
  Check(base != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"], "min_chars": 3})"), "another min_chars");
  Check(base != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"], "min_chars": 0})"), "min_chars 0");
  const std::string open_a = R"("provider": {"run": ["/bin/echo", "{query}"]}, "open": "https://e.com/{value}")";
  const std::string open_b = R"("provider": {"run": ["/bin/echo", "{query}"]}, "open": "https://e.com/x/{value}")";
  Check(base != ContentOf(open_a), "a Return action where there was none");
  Check(ContentOf(open_a) != ContentOf(open_b), "a changed Return address");
  Check(ContentOf(open_a) != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "open": {"url": "https://e.com/{value}", "in": "split"})"), "a Return address that opens elsewhere");
  Check(ContentOf(open_a) != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "run": ["/bin/echo", "{value}"])"), "a Return that runs a program");
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "run": ["/bin/echo", "{value}"])") != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "run": ["/bin/echo", "{label}"])"),
        "a changed Return program");
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "run": ["/bin/echo", "{value}"], "timeout": 10)") != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "run": ["/bin/echo", "{value}"], "timeout": 20)"),
        "a changed timeout of the Return program");
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "run": ["/bin/echo", "{value}"], "notify": "always")") != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "run": ["/bin/echo", "{value}"], "notify": "never")"),
        "a changed notice");
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "steps": ["split.create"])") != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "steps": ["split.create", {"wait_ms": 100}])"),
        "changed steps");
  Check(base != ContentOf(R"("provider": {"run": ["/bin/echo", "{query}"]}, "sites": ["example.com"])"), "sites");
  // The title and the aliases are part of the entry too.
  const auto with_title = [&](const std::string& title, const std::string& aliases) {
    ParseResult parsed = ParseJsonc("{\"commands\": [{\"id\": \"user.jira\", \"title\": \"" + title + "\", \"aliases\": " + aliases + ", " + run + "}]}");
    CommandsResolved r = ResolveCommands(parsed.value);
    Check(r.entries.size() == 1, "the title test entry is good");
    return r.entries.empty() ? std::string() : ProviderCacheContent(r.entries[0]);
  };
  Check(with_title("Jira", "[\"jira\"]") == base, "the same title and alias are the same content");
  Check(with_title("Jira 2", "[\"jira\"]") != base, "another title");
  Check(with_title("Jira", "[\"jira\", \"j\"]") != base, "another alias");
  Check(with_title("Jira", "[\"jir\"]") != base, "a changed alias");
  // Where the entry sits in its file is not part of it.
  {
    ParseResult first = ParseJsonc("{\"commands\": [{\"id\": \"user.jira\", \"title\": \"Jira\", \"aliases\": [\"jira\"], " + run + "}]}");
    ParseResult second = ParseJsonc("{\"commands\": [{\"id\": \"user.page\", \"title\": \"Page\", \"url\": \"https://e.com\"}, {\"id\": \"user.jira\", \"title\": \"Jira\", \"aliases\": [\"jira\"], " + run + "}]}");
    const CommandsResolved a = ResolveCommands(first.value), b = ResolveCommands(second.value);
    Check(a.entries.size() == 1 && b.entries.size() == 2 && a.entries[0].number == 1 && b.entries[1].number == 2 && ProviderCacheContent(a.entries[0]) == ProviderCacheContent(b.entries[1]),
          "the same entry at another place in the file has the same content");
  }
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "a b"]})") != ContentOf(R"("provider": {"run": ["/bin/echo", "a", "b"]})"), "[\"a b\"] and [\"a\", \"b\"] are two contents");
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "a;1:b"]})") != ContentOf(R"("provider": {"run": ["/bin/echo", "a", "1:b"]})"), "an argument that looks like the separators is not another split");
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "s1:a;"]})") != ContentOf(R"("provider": {"run": ["/bin/echo", "s1:a;", "s1:a;"]})"), "an argument that looks like the writing of another is still one");
  // The same number of arguments, and the text of one argument that reads as the end of it and the start of the next: only the length written first tells them apart.
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "a;s:b", "c"]})") != ContentOf(R"("provider": {"run": ["/bin/echo", "a", "b;s:c"]})"), "[\"a;s:b\", \"c\"] and [\"a\", \"b;s:c\"] are two contents");
  Check(ContentOf(R"("provider": {"run": ["/bin/echo", "x"]}, "open": "https://e.com/a;s:b")") != ContentOf(R"("provider": {"run": ["/bin/echo", "x"]}, "open": "https://e.com/a;s:b;")"),
        "a text that ends with the separator is not the same as one that does not");
  // With the cache: an entry whose program was edited misses, and so does one whose cache time was.
  ProviderCache cache;
  const CommandEntry before = ProviderEntry(run);
  const CommandEntry after = ProviderEntry(R"("provider": {"run": ["/bin/cat", "{query}"]})");
  const CommandEntry no_cache = ProviderEntry(R"("provider": {"run": ["/bin/echo", "{query}"], "cache_seconds": 0})");
  const CommandEntry other_return = ProviderEntry(R"("provider": {"run": ["/bin/echo", "{query}"]}, "open": "https://e.com/{value}")");
  cache.Put(before.id, ProviderCacheContent(before), "q", Rows("a"), 60, 0);
  Check(Is(cache.Get(before.id, ProviderCacheContent(before), "q", 0), "a"), "the entry as it was finds its answer");
  Check(!cache.Get(after.id, ProviderCacheContent(after), "q", 0), "an edited program finds no answer of the old one");
  Check(!cache.Get(no_cache.id, ProviderCacheContent(no_cache), "q", 0), "an entry whose cache_seconds became 0 finds no answer of the old one");
  Check(!cache.Get(other_return.id, ProviderCacheContent(other_return), "q", 0), "an entry whose Return address changed finds no answer of the old one");
}

// Every field of an entry, one at a time: the content changes for each one the cache has to know, and for none of the three it does not.
void EveryField() {
  g_section = "every field";
  CommandEntry base;
  base.number = 4;
  base.shipped = false;
  base.id = "user.all";
  base.title = "All";
  base.url = "https://e.com/{query}";
  base.aliases = {"all"};
  base.sites = {"e.com"};
  base.uses_query = true;
  base.uses_page = true;
  base.kind = CommandKind::kProvider;
  base.open.url = "https://e.com/{value}";
  base.open.path = "";
  base.open.in = OpenIn::kTab;
  base.open.space = "Work";
  CommandStep step;
  step.kind = StepKind::kRun;
  step.command = "split.create";
  step.open.url = "https://e.com/s";
  step.argv = {"/bin/echo"};
  base.steps = {step};
  base.argv = {"/bin/echo", "{value}"};
  base.provider.argv = {"/bin/echo", "{query}"};
  base.timeout_s = 10;
  base.status = "waits";
  const std::string same = ProviderCacheContent(base);
  Check(ProviderCacheContent(base) == same, "the same entry twice");

  struct Change {
    const char* name;
    void (*apply)(CommandEntry*);
  };
  const Change changes[] = {
      {"the file that declares it", [](CommandEntry* e) { e->local = true; }},
      {"title", [](CommandEntry* e) { e->title += "x"; }},
      {"url", [](CommandEntry* e) { e->url += "x"; }},
      {"aliases", [](CommandEntry* e) { e->aliases.push_back("x"); }},
      {"an alias", [](CommandEntry* e) { e->aliases[0] = "al"; }},
      {"sites", [](CommandEntry* e) { e->sites.push_back("x.com"); }},
      {"uses_query", [](CommandEntry* e) { e->uses_query = !e->uses_query; }},
      {"uses_page", [](CommandEntry* e) { e->uses_page = !e->uses_page; }},
      {"kind", [](CommandEntry* e) { e->kind = CommandKind::kRun; }},
      {"open.url", [](CommandEntry* e) { e->open.url += "x"; }},
      {"open.path", [](CommandEntry* e) { e->open.path = "/tmp/x"; }},
      {"open.in", [](CommandEntry* e) { e->open.in = OpenIn::kSplit; }},
      {"open.in_set", [](CommandEntry* e) { e->open.in_set = true; }},
      {"open.space", [](CommandEntry* e) { e->open.space = "Home"; }},
      {"open.uses_query", [](CommandEntry* e) { e->open.uses_query = true; }},
      {"open.uses_page", [](CommandEntry* e) { e->open.uses_page = true; }},
      {"open.uses_title", [](CommandEntry* e) { e->open.uses_title = true; }},
      {"open.local_only", [](CommandEntry* e) { e->open.local_only = true; }},
      {"open.inert", [](CommandEntry* e) { e->open.inert = true; }},
      {"open.inert_code", [](CommandEntry* e) { e->open.inert_code = "X"; }},
      {"open.status", [](CommandEntry* e) { e->open.status = "x"; }},
      {"a step is added", [](CommandEntry* e) { e->steps.push_back(CommandStep()); }},
      {"step.kind", [](CommandEntry* e) { e->steps[0].kind = StepKind::kWait; }},
      {"step.optional", [](CommandEntry* e) { e->steps[0].optional = true; }},
      {"step.command", [](CommandEntry* e) { e->steps[0].command = "split.add_left"; }},
      {"step.open.url", [](CommandEntry* e) { e->steps[0].open.url += "x"; }},
      {"step.open.in", [](CommandEntry* e) { e->steps[0].open.in = OpenIn::kWindow; }},
      {"step.argv", [](CommandEntry* e) { e->steps[0].argv.push_back("x"); }},
      {"step.wait", [](CommandEntry* e) { e->steps[0].wait = !e->steps[0].wait; }},
      {"step.wait_ms", [](CommandEntry* e) { e->steps[0].wait_ms = 100; }},
      {"step.local_only", [](CommandEntry* e) { e->steps[0].local_only = true; }},
      {"step.inert", [](CommandEntry* e) { e->steps[0].inert = true; }},
      {"step.inert_code", [](CommandEntry* e) { e->steps[0].inert_code = "X"; }},
      {"step.status", [](CommandEntry* e) { e->steps[0].status = "x"; }},
      {"argv", [](CommandEntry* e) { e->argv[1] = "{label}"; }},
      {"provider.argv", [](CommandEntry* e) { e->provider.argv.push_back("x"); }},
      {"provider.min_chars", [](CommandEntry* e) { e->provider.min_chars += 1; }},
      {"provider.timeout_ms", [](CommandEntry* e) { e->provider.timeout_ms += 1; }},
      {"provider.cache_seconds", [](CommandEntry* e) { e->provider.cache_seconds += 1; }},
      {"provider.max_rows", [](CommandEntry* e) { e->provider.max_rows += 1; }},
      {"provider.action", [](CommandEntry* e) { e->provider.action = ProviderAction::kSteps; }},
      {"timeout_s", [](CommandEntry* e) { e->timeout_s += 1; }},
      {"notify", [](CommandEntry* e) { e->notify = CommandNotify::kNever; }},
      {"uses_title", [](CommandEntry* e) { e->uses_title = !e->uses_title; }},
      {"local_only", [](CommandEntry* e) { e->local_only = !e->local_only; }},
      {"inert", [](CommandEntry* e) { e->inert = !e->inert; }},
      {"inert_code", [](CommandEntry* e) { e->inert_code = "NOT_RUN"; }},
      {"status", [](CommandEntry* e) { e->status += "x"; }},
      {"secrets", [](CommandEntry* e) { e->secrets.push_back("A"); }},
  };
  for (const Change& change : changes) {
    CommandEntry copy = base;
    change.apply(&copy);
    Check(copy != base, std::string("the test changes ") + change.name);
    Check(ProviderCacheContent(copy) != same, std::string("a change of ") + change.name + " gives another content");
  }
  // And the three it leaves out.
  CommandEntry moved = base;
  moved.number = 9;
  moved.shipped = true;
  moved.id = "user.elsewhere";
  Check(ProviderCacheContent(moved) == same, "the entry's place in its file, whether it is shipped, and its id are not part of the content");
}

}  // namespace

int main() {
  HitAndMiss();
  Expiry();
  Cap();
  Changes();
  Queries();
  Content();
  EveryField();
  std::printf("provider_cache_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
