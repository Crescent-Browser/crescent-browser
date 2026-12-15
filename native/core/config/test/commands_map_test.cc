// Copyright 2026 Crescent Authors. MIT License.
// Tests for commands.jsonc's portable half (commands_map.h): the overlay rule, each entry checked on its own (a bad one is ignored with one warning while the others
// apply), the limits, URL placeholders, filling a template, the loader reading the file (merge, fail-soft, status), and that the shipped default parses and sets
// nothing.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"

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
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

Value ParseOrDie(const std::string& text) {
  ParseResult result = ParseJsonc(text);
  if (!result.ok) {
    std::fprintf(stderr, "test document does not parse: %zu:%zu %s\n", result.error.line, result.error.column, result.error.message.c_str());
    ++g_failures;
  }
  return result.value;
}

// The merged file as the loader makes it: the id rules are checked on each layer, and warnings are numbered by the place in the file they came from.
CommandsResolved ResolveLayers(const Value& shipped, const Value& user, const SiteNormalizer& normalizer = SiteNormalizer()) {
  CommandsOverlay overlay = OverlayCommandsChecked(shipped, user);
  return ResolveCommands(overlay.merged, normalizer, &overlay.origins);
}
CommandsResolved Resolve(const std::string& text) { return ResolveLayers(Value(), ParseOrDie(text)); }
CommandsResolved ResolveLoaded(const LayerOutput& out) { return ResolveCommands(out.merged, SiteNormalizer(), &out.command_origins); }
// One entry as a whole file.
CommandsResolved One(const std::string& entry) { return Resolve("{\"commands\": [" + entry + "]}"); }

// One entry that must be refused with this exact warning (the entry's number is 1).
void Refused(const std::string& entry, const std::string& warning, const std::string& what) {
  CommandsResolved r = One(entry);
  Check(r.entries.empty(), what + ": the entry is refused");
  Check(r.warnings.size() == 1 && r.warnings[0] == warning, what + ": warning is \"" + (r.warnings.empty() ? std::string() : r.warnings[0]) + "\", want \"" + warning + "\"");
}

const char kGoodId[] = "\"id\": \"user.a\"";

void Entries() {
  g_section = "entries";
  CommandsResolved r = Resolve(R"({"commands": [
    { "id": "user.jira", "title": "  Jira Board ", "url": "https://jira.example.com/board", "aliases": ["Board", " jira "] },
    { "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] },
    { "id": "user.archive", "title": "Open in the Web Archive", "url": "https://web.archive.org/web/{url}", "sites": ["Example.com", " news.example.org "] },
    { "id": "user.host", "title": "Host", "url": "https://tools.example.com/lookup/{host}/{url}" }
  ]})");
  Check(r.warnings.empty(), "a good file has no warnings");
  Check(r.entries.size() == 4, "four entries");
  if (r.entries.size() != 4) return;
  const CommandEntry& jira = r.entries[0];
  Check(jira.number == 1 && jira.id == "user.jira" && jira.title == "Jira Board" && jira.url == "https://jira.example.com/board", "plain entry: fields, title trimmed");
  Check(jira.aliases == std::vector<std::string>({"board", "jira"}) && jira.sites.empty() && !jira.uses_query && !jira.uses_page, "plain entry: aliases folded and trimmed, no sites, no placeholders");
  const CommandEntry& search = r.entries[1];
  Check(search.uses_query && !search.uses_page && search.aliases == std::vector<std::string>({"gh"}), "template entry uses {query}");
  const CommandEntry& archive = r.entries[2];
  Check(archive.uses_page && !archive.uses_query && archive.sites == std::vector<std::string>({"example.com", "news.example.org"}), "page entry uses {url}; sites are normalized");
  Check(r.entries[3].uses_page && r.entries[3].number == 4, "{host} and {url} together, entry 4");
  // The same alias twice is kept once; a cased alias folds.
  r = One(std::string("{") + kGoodId + ", \"title\": \"T\", \"url\": \"https://e.com\", \"aliases\": [\"Go\", \"go\", \"GO\"]}");
  Check(r.entries.size() == 1 && r.entries[0].aliases == std::vector<std::string>({"go"}), "repeated aliases are kept once");
  // http and an upper-case scheme are fine.
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"http://e.com\"}").entries.size() == 1, "http");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"HTTPS://e.com\"}").entries.size() == 1, "an upper-case scheme");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"aliases\": [], \"sites\": [\"e.com\"]}").entries.size() == 1, "an empty aliases list is fine");
  Check(Resolve("{}").entries.empty() && Resolve("{}").warnings.empty(), "an empty file");
  Check(Resolve("{\"commands\": []}").warnings.empty(), "an empty list");
  Check(ResolveCommands(Value::MakeString("x")).entries.empty(), "a merged value that is not a table gives nothing");
}

void Ids() {
  g_section = "ids";
  const std::string rest = ", \"title\": \"T\", \"url\": \"https://e.com\"}";
  for (const char* good : {"user.a", "user.a_b", "user.x.y.z", "user.a1.b2", "user._.x", "user.0", "user.a.b.c.d"}) {
    Check(One(std::string("{\"id\": \"") + good + "\"" + rest).entries.size() == 1, std::string("id ") + good + " is fine");
  }
  for (const char* bad : {"jira", "User.jira", "user.Jira", "user.", ".jira", "user..jira", "user.ji-ra", "user.ji ra", "user.jíra", "", "user.jira.", "user/jira"}) {
    CommandsResolved r = One(std::string("{\"id\": \"") + bad + "\"" + rest);
    Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0].find("lowercase words joined by dots") != std::string::npos, std::string("id \"") + bad + "\" is refused");
  }
  Check(One("{\"id\": \"user." + std::string(58, 'a') + "\"" + rest).entries.size() == 1, "a 63-byte id is fine, 64 too");
  CommandsResolved r = One("{\"id\": \"user." + std::string(60, 'a') + "\"" + rest);
  Check(r.entries.empty() && r.warnings[0].find("at most 64 bytes") != std::string::npos, "a 65-byte id is refused");
  // The person's file adds entries with "user." ids. Every other first part is refused, "crescent." included (it only changes an entry Crescent ships).
  for (const char* other : {"crescent.x", "command_bar.open", "space.next", "split.close_pane", "tab.archive", "url.copy_markdown", "quick_window.toggle", "window.new", "settings.open",
                            "work.x", "crescentx.a", "tabs.a", "x.y.z", "_.x"}) {
    CommandsResolved rr = One(std::string("{\"id\": \"") + other + "\"" + rest);
    const bool crescent = std::string(other).rfind("crescent.", 0) == 0;
    Check(rr.entries.empty() && rr.warnings.size() == 1 &&
              rr.warnings[0].find(crescent ? "only for changing an entry Crescent ships" : "must start with \"user.\"") != std::string::npos,
          std::string("id ") + other + " is refused: " + (rr.warnings.empty() ? "" : rr.warnings[0]));
  }
  CheckEq(One("{\"id\": \"work.x\"" + rest).warnings[0], "entry 1: id \"work.x\" must start with \"user.\", such as \"user.jira\"", "the warning says to start with user.");
  Check(One("{\"id\": \"user.crescent.x\"" + rest).entries.size() == 1, "a reserved word later in the id is fine");
  // Duplicates: the first one wins and the second is named.
  r = Resolve(R"({"commands": [
    {"id": "user.a", "title": "One", "url": "https://one.example"},
    {"id": "user.b", "title": "Two", "url": "https://two.example"},
    {"id": "user.a", "title": "Three", "url": "https://three.example"}]})");
  Check(r.entries.size() == 2 && r.entries[0].title == "One" && r.entries[1].title == "Two", "the second entry with an id is dropped");
  Check(r.warnings.size() == 1 && r.warnings[0] == "entry 3: id \"user.a\" is already used by entry 1", "and says which entry has the id");
  // An earlier entry that was refused does not hold its id.
  r = Resolve(R"({"commands": [
    {"id": "user.a", "title": "", "url": "https://one.example"},
    {"id": "user.a", "title": "Two", "url": "https://two.example"}]})");
  Check(r.entries.size() == 1 && r.entries[0].title == "Two" && r.warnings.size() == 1, "a refused entry does not hold its id");
  Refused("{\"title\": \"T\", \"url\": \"https://e.com\"}", "entry 1: needs an id such as \"user.jira\"", "no id");
  Refused("{\"id\": 5, \"title\": \"T\", \"url\": \"https://e.com\"}", "entry 1: id must be text in quotes", "an id that is a number");
}

void Titles() {
  g_section = "titles";
  Refused("{\"id\": \"user.a\", \"url\": \"https://e.com\"}", "entry 1: needs a title", "no title");
  Refused("{\"id\": \"user.a\", \"title\": \"  \", \"url\": \"https://e.com\"}", "entry 1: title is empty", "a blank title");
  Refused("{\"id\": \"user.a\", \"title\": 3, \"url\": \"https://e.com\"}", "entry 1: title must be text in quotes", "a title that is a number");
  Refused("{\"id\": \"user.a\", \"title\": [\"x\"], \"url\": \"https://e.com\"}", "entry 1: title must be text in quotes", "a title that is a list");
  Refused("{\"id\": \"user.a\", \"title\": \"a\\nb\", \"url\": \"https://e.com\"}", "entry 1: title has a line break or another control character", "a line break in the title");
  // C1 controls, the line and paragraph separators and the bidirectional controls are refused in a title; a title of only Unicode spaces is empty.
  for (const char* bad : {"a\\u0085b", "a\\u009fb", "a\\u2028b", "a\\u2029b", "a\\u202eb", "a\\u202ab", "a\\u2066b", "a\\u2069b", "a\\u200eb", "a\\u200fb", "a\\u0001b", "a\\u007fb"}) {
    Refused(std::string("{\"id\": \"user.a\", \"title\": \"") + bad + "\", \"url\": \"https://e.com\"}", "entry 1: title has a line break or another control character", std::string("title ") + bad);
  }
  for (const char* blank : {"\\u00a0", "\\u2000\\u200a", "\\u3000", " \\u00a0\\u3000 ", "\\u1680\\u202f\\u205f"}) {
    Refused(std::string("{\"id\": \"user.a\", \"title\": \"") + blank + "\", \"url\": \"https://e.com\"}", "entry 1: title is empty", std::string("a title of only spaces ") + blank);
  }
  CommandsResolved padded = One("{\"id\": \"user.a\", \"title\": \"\\u00a0\\u3000Jira\\u2003 \\u00a0\", \"url\": \"https://e.com\"}");
  Check(padded.entries.size() == 1 && padded.entries[0].title == "Jira", "the usual Unicode spaces are trimmed from the ends of a title");
  Check(One("{\"id\": \"user.a\", \"title\": \"a\\u00a0b\", \"url\": \"https://e.com\"}").entries[0].title == "a\xC2\xA0" "b", "a space inside is kept");
  Check(One("{\"id\": \"user.a\", \"title\": \"" + std::string(200, 'x') + "\", \"url\": \"https://e.com\"}").entries.size() == 1, "a 200-byte title is fine");
  Refused("{\"id\": \"user.a\", \"title\": \"" + std::string(201, 'x') + "\", \"url\": \"https://e.com\"}", "entry 1: title is longer than 200 bytes", "a 201-byte title");
  // The limit is in bytes: 67 three-byte characters are 201 bytes.
  std::string wide;
  for (int i = 0; i < 67; ++i) wide += "\xE6\x97\xA5";
  Refused("{\"id\": \"user.a\", \"title\": \"" + wide + "\", \"url\": \"https://e.com\"}", "entry 1: title is longer than 200 bytes", "the title limit counts bytes");
  CommandsResolved r = One("{\"id\": \"user.a\", \"title\": \"\xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x98\x80\", \"url\": \"https://e.com\"}");
  Check(r.entries.size() == 1 && r.entries[0].title == "\xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x98\x80", "a non-ASCII title is kept");
  // null counts as not written.
  Refused("{\"id\": \"user.a\", \"title\": null, \"url\": \"https://e.com\"}", "entry 1: needs a title", "a null title");
}

void Urls() {
  g_section = "urls";
  const std::string head = "{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"";
  Refused("{\"id\": \"user.a\", \"title\": \"T\"}", "entry 1: needs a url", "no url");
  Refused(head + "\"}", "entry 1: url is empty", "an empty url");
  Refused(head + "   \"}", "entry 1: url is empty", "a blank url");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": 3}", "entry 1: url must be text in quotes", "a url that is a number");
  for (const char* bad : {"ftp://e.com", "file:///etc/passwd", "javascript:alert(1)", "data:text/html,x", "chrome://settings", "e.com", "//e.com", "/path", "https:/e.com", "https//e.com", "mailto:a@b.c",
                          "{url}", "{query}/x", "xhttps://e.com", "httpss://e.com"}) {
    CommandsResolved r = One(head + bad + "\"}");
    Check(r.entries.empty() && r.warnings.size() == 1 && (r.warnings[0] == "entry 1: url must start with https:// or http://"), std::string("url ") + bad + " is refused: " + (r.warnings.empty() ? "" : r.warnings[0]));
  }
  Refused(head + "https://\"}", "entry 1: url has no site after https://", "no site");
  Refused(head + "https:///path\"}", "entry 1: url has no site after https://", "no site before the path");
  Refused(head + "https://e.com/a b\"}", "entry 1: url has a space or a control character; write a space as %20", "a space");
  Refused(head + "https://e.com/a\\tb\"}", "entry 1: url has a space or a control character; write a space as %20", "a tab");
  Refused(head + "https://user:pw@e.com/\"}", "entry 1: url can't hold a user name or password", "a login");
  Check(One(head + "https://e.com/path?x=a@b\"}").entries.size() == 1, "an @ after the site is fine");
  Check(One(head + "https://e.com:8080/a/b?c=d#e\"}").entries.size() == 1, "port, path, query, fragment");
  Check(One(head + "https://\xE6\x97\xA5\xE6\x9C\xAC.example/\xC3\xA9\"}").entries.size() == 1, "non-ASCII in the address is kept for the browser to escape");
  Check(One(head + "  https://e.com  \"}").entries[0].url == "https://e.com", "the address is trimmed");
  Check(One(head + std::string("https://e.com/") + std::string(2048 - 14, 'a') + "\"}").entries.size() == 1, "a 2048-byte url is fine");
  Refused(head + std::string("https://e.com/") + std::string(2048 - 13, 'a') + "\"}", "entry 1: url is longer than 2048 bytes", "a 2049-byte url");
}

void Placeholders() {
  g_section = "placeholders";
  const std::string head = "{\"id\": \"user.a\", \"title\": \"T\", \"aliases\": [\"a\"], \"url\": \"";
  CommandsResolved r = One(head + "https://e.com/{query}/{query}?u={url}&h={host}#{query}\"}");
  Check(r.entries.size() == 1 && r.entries[0].uses_query && r.entries[0].uses_page, "repeated placeholders, in the path, the query and the fragment");
  Refused(head + "https://e.com/{foo}\"}", "entry 1: url has {foo}, which isn't a placeholder; use {query}, {url} or {host}", "an unknown placeholder");
  Refused(head + "https://e.com/{Query}\"}", "entry 1: url has {Query}, which isn't a placeholder; use {query}, {url} or {host}", "placeholders are lowercase");
  Refused(head + "https://e.com/{ query }\"}", "entry 1: url has a space or a control character; write a space as %20", "a space inside braces");
  Refused(head + "https://e.com/{}\"}", "entry 1: url has {}, which isn't a placeholder; use {query}, {url} or {host}", "empty braces");
  Refused(head + "https://e.com/{{query}}\"}", "entry 1: url has {{query}, which isn't a placeholder; use {query}, {url} or {host}", "doubled braces");
  Refused(head + "https://e.com/{query\"}", "entry 1: url has a { with no } after it; placeholders are {query}, {url} and {host}", "an unclosed brace");
  Refused(head + "https://e.com/query}\"}", "entry 1: url has a } with no { before it; placeholders are {query}, {url} and {host}", "a stray closing brace");
  Refused(head + "https://e.com/%7Bquery%7D{x}\"}", "entry 1: url has {x}, which isn't a placeholder; use {query}, {url} or {host}", "an unknown one after an escaped one");
  Check(One(head + "https://e.com/%7Bquery%7D\"}").entries.size() == 1 && !One(head + "https://e.com/%7Bquery%7D\"}").entries[0].uses_query, "escaped braces are text");
  // The site is literal.
  Refused(head + "https://{query}.example.com/\"}", "entry 1: a placeholder can't be part of the site name; write it after the first /", "{query} in the host");
  Refused(head + "https://{host}/\"}", "entry 1: a placeholder can't be part of the site name; write it after the first /", "{host} as the host");
  Refused(head + "https://e.com{query}\"}", "entry 1: a placeholder can't be part of the site name; write it after the first /", "{query} right after the host");
  Refused(head + "https://e.com:{query}/\"}", "entry 1: a placeholder can't be part of the site name; write it after the first /", "{query} as the port");
  Check(One(head + "https://e.com/{query}\"}").entries.size() == 1 && One(head + "https://e.com?q={query}\"}").entries.size() == 1 && One(head + "https://e.com#{query}\"}").entries.size() == 1,
        "right after the first / ? or # is fine");
  // {query} needs an alias to be typed.
  CommandsResolved q = One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com/{query}\"}");
  Check(q.entries.empty() && q.warnings.size() == 1 && q.warnings[0].find("uses {query} but has no aliases") != std::string::npos, "a template with no alias is refused");
  q = One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com/{query}\", \"aliases\": []}");
  Check(q.entries.empty(), "a template with an empty alias list is refused");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com/{url}\"}").entries.size() == 1, "{url} needs no alias");

  // Filling.
  CheckEq(FillCommandUrl("https://e.com/s?q={query}", "a%20b", "", ""), "https://e.com/s?q=a%20b", "{query}");
  CheckEq(FillCommandUrl("https://web.archive.org/web/{url}", "", "https%3A%2F%2Fx.org%2F", ""), "https://web.archive.org/web/https%3A%2F%2Fx.org%2F", "{url}");
  CheckEq(FillCommandUrl("https://e.com/{host}/{host}?{query}#{url}", "Q", "U", "H"), "https://e.com/H/H?Q#U", "every placeholder, repeated");
  CheckEq(FillCommandUrl("https://e.com/plain", "Q", "U", "H"), "https://e.com/plain", "no placeholder");
  CheckEq(FillCommandUrl("https://e.com/{query}", "{url}", "U", "H"), "https://e.com/{url}", "a filled text is not filled again");
  CheckEq(FillCommandUrl("https://e.com/{query}", "", "U", "H"), "https://e.com/", "an empty text");
}

void Aliases() {
  g_section = "aliases";
  const std::string head = "{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"aliases\": ";
  Check(One(head + "[\"a\", \"b\", \"c\"]}").entries.size() == 1, "three aliases");
  Refused(head + "[\"a\", \"b\", \"c\", \"d\"]}", "entry 1: has 4 aliases; at most 3 are allowed", "four aliases");
  Refused(head + "\"gh\"}", "entry 1: aliases must be a list of words in quotes, such as [\"jira\"]", "aliases as text");
  Refused(head + "[3]}", "entry 1: aliases must be words in quotes", "an alias that is a number");
  Refused(head + "[\"\"]}", "entry 1: an alias is empty", "an empty alias");
  Refused(head + "[\"  \"]}", "entry 1: an alias is empty", "a blank alias");
  Refused(head + "[\"two words\"]}", "entry 1: alias \"two words\" must be one word, with no spaces", "an alias with a space");
  Refused(head + "[\"a\\tb\"]}", "entry 1: alias \"a b\" must be one word, with no spaces", "an alias with a tab");
  Refused(head + "[\"a\\u3000b\"]}", "entry 1: alias \"a\xE3\x80\x80" "b\" must be one word, with no spaces", "an alias with the ideographic space");
  Refused(head + "[\"" + std::string(41, 'x') + "\"]}", "entry 1: an alias is longer than 40 bytes", "a 41-byte alias");
  // An alias may not start with @: the command bar keeps those for its own scopes.
  for (const char* scope : {"@actions", "@spaces", "@tabs", "@history", "@bookmarks", "@x", "@"}) {
    CommandsResolved r = One(head + "[\"" + scope + "\"]}");
    Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0].rfind("entry 1: alias \"" + std::string(scope) + "\" can't start with @", 0) == 0, std::string("alias ") + scope + " is refused");
  }
  Check(One(head + "[\"a@b\"]}").entries.size() == 1, "an @ later in the alias is fine");
  Check(One(head + "[\"" + std::string(40, 'x') + "\"]}").entries.size() == 1, "a 40-byte alias");
  CommandsResolved r = One(head + "[\"\xC3\x89t\xC3\xA9\", \"\xD0\x94\xD0\xBE\xD0\xBC\"]}");
  Check(r.entries.size() == 1 && r.entries[0].aliases[0] == "\xC3\xA9t\xC3\xA9" && r.entries[0].aliases[1] == "\xD0\xB4\xD0\xBE\xD0\xBC", "Latin and Cyrillic capitals fold");
  Refused(head + "[\"a\", 3, \"b\"]}", "entry 1: aliases must be words in quotes", "one bad alias refuses the entry");
}

void Sites() {
  g_section = "sites";
  const std::string head = "{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"sites\": ";
  Check(One(head + "[\"example.com\"]}").entries[0].sites == std::vector<std::string>({"example.com"}), "one site");
  Refused(head + "\"example.com\"}", "entry 1: sites must be a list of domains in quotes, such as [\"example.com\"]", "sites as text");
  Refused(head + "[]}", "entry 1: sites is empty; leave it out to offer the entry on every page", "an empty sites list");
  Refused(head + "[3]}", "entry 1: sites must be domains in quotes", "a site that is a number");
  Refused(head + "[\"\"]}", "entry 1: \"\" isn't a site; write a domain such as example.com", "an empty site");
  Refused(head + "[\"two words\"]}", "entry 1: \"two words\" isn't a site; write a domain such as example.com", "a site with a space");
  Refused(head + "[\"ok.com\", \"bad site\"]}", "entry 1: \"bad site\" isn't a site; write a domain such as example.com", "one bad site refuses the entry");
  Check(One(head + "[\"a.com\", \"b.com\", \"a.com\"]}").entries[0].sites.size() == 2, "a repeated site is kept once");
  std::string eleven = "[";
  for (int i = 0; i < 11; ++i) eleven += std::string(i ? "," : "") + "\"s" + std::to_string(i) + ".com\"";
  Refused(head + eleven + "]}", "entry 1: has 11 sites; at most 10 are allowed", "eleven sites");
  // The browser's own rule decides what a site is.
  const Value file = ParseOrDie("{\"commands\": [" + head.substr(0, head.size()) + "[\"https://WWW.Example.com/x\", \"nope\"]}]}");
  CommandsResolved r = ResolveCommands(file, [](std::string_view text) -> std::optional<std::string> {
    if (text == "nope") return std::nullopt;
    return std::string("normalized:") + std::string(text);
  });
  Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0] == "entry 1: \"nope\" isn't a site; write a domain such as example.com", "a site the normalizer refuses refuses the entry");
  r = ResolveCommands(ParseOrDie("{\"commands\": [" + head + "[\"https://WWW.Example.com/x\"]}]}"), [](std::string_view text) -> std::optional<std::string> { return "n:" + std::string(text); });
  Check(r.entries.size() == 1 && r.entries[0].sites == std::vector<std::string>({"n:https://WWW.Example.com/x"}), "the normalizer's answer is what is kept");
}

void Shapes() {
  g_section = "shapes";
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"colour\": \"red\"}", "entry 1: unknown key \"colour\"; use id, title, url, aliases and sites", "an unknown key");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"alises\": [\"a\"]}", "entry 1: unknown key \"alises\"; use id, title, url, aliases and sites", "a misspelled key");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"run\": \"x\"}", "entry 1: unknown key \"run\"; use id, title, url, aliases and sites", "a key for running commands is not defined yet");
  Refused("\"just text\"", "entry 1: isn't an object; write it as { \"id\": ..., \"title\": ..., \"url\": ... }", "an entry that is text");
  Refused("[1]", "entry 1: isn't an object; write it as { \"id\": ..., \"title\": ..., \"url\": ... }", "an entry that is a list");
  Refused("5", "entry 1: isn't an object; write it as { \"id\": ..., \"title\": ..., \"url\": ... }", "an entry that is a number");
  Refused("{}", "entry 1: needs an id such as \"user.jira\"", "an empty entry");
  // Top level.
  CommandsResolved r = Resolve("{\"commands\": \"nope\"}");
  Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0] == "\"commands\" must be a list: [ { ... }, { ... } ]", "commands that is not a list");
  r = Resolve("{\"commands\": {\"id\": \"user.a\"}}");
  Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0] == "\"commands\" must be a list: [ { ... }, { ... } ]", "commands that is one object");
  r = Resolve("{\"command\": [], \"commands\": []}");
  Check(r.warnings.size() == 1 && r.warnings[0] == "\"command\" isn't a commands.jsonc key; write the entries in a \"commands\" list", "an unknown top-level key");
  // A bad entry never stops the others, and numbers count the bad ones.
  r = Resolve(R"({"commands": [
    {"id": "user.one", "title": "One", "url": "https://one.example"},
    {"id": "user.two", "title": "", "url": "https://two.example"},
    "junk",
    {"id": "user.four", "title": "Four", "url": "https://four.example"},
    {"id": "user.five", "title": "Five", "url": "ftp://five.example"},
    {"id": "user.six", "title": "Six", "url": "https://six.example"}]})");
  Check(r.entries.size() == 3 && r.entries[0].number == 1 && r.entries[1].number == 4 && r.entries[2].number == 6, "good entries keep their place in the file");
  Check(r.warnings.size() == 3 && r.warnings[0] == "entry 2: title is empty" && r.warnings[1] == "entry 3: isn't an object; write it as { \"id\": ..., \"title\": ..., \"url\": ... }" &&
            r.warnings[2] == "entry 5: url must start with https:// or http://",
        "each bad entry has one warning with its number");
  // Warnings show what was written without control or bidirectional characters.
  r = One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"b\\u202Ead\\nkey\": 1}");
  Check(r.warnings.size() == 1 && r.warnings[0].find('\n') == std::string::npos && r.warnings[0].find("\xE2\x80\xAE") == std::string::npos, "a key in a warning has no line break or bidi control");
  // C1 controls and the line separators too; a long key of multi-byte characters is cut between characters, never in the middle of one.
  r = One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"b\\u0085c\\u2028d\\u200Fe\": 1}");
  Check(r.warnings.size() == 1 && r.warnings[0].find("\xC2\x85") == std::string::npos && r.warnings[0].find("\xE2\x80\xA8") == std::string::npos && r.warnings[0].find("\xE2\x80\x8F") == std::string::npos,
        "a key in a warning has no C1 control, line separator or direction mark");
  {
    std::string wide_key;
    for (int i = 0; i < 40; ++i) wide_key += "\xE6\x97\xA5";
    r = One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"" + wide_key + "\": 1}");
    bool whole = r.warnings.size() == 1;
    for (size_t i = 0; whole && i < r.warnings[0].size(); ++i) {
      const unsigned char c = static_cast<unsigned char>(r.warnings[0][i]);
      if (c == 0xE6) whole = i + 2 < r.warnings[0].size() && static_cast<unsigned char>(r.warnings[0][i + 1]) == 0x97 && static_cast<unsigned char>(r.warnings[0][i + 2]) == 0xA5, i += 2;
    }
    Check(whole && r.warnings[0].find("\xE2\x80\xA6") != std::string::npos, "a long key of wide characters is cut between characters, with an ellipsis");
  }
  r = One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"" + std::string(500, 'k') + "\": 1}");
  Check(r.warnings.size() == 1 && r.warnings[0].size() < 150, "a long key is cut in a warning");
}

void Caps() {
  g_section = "caps";
  std::string list;
  for (size_t i = 0; i < 205; ++i) {
    list += std::string(i ? "," : "") + "{\"id\": \"user.e" + std::to_string(i) + "\", \"title\": \"T" + std::to_string(i) + "\", \"url\": \"https://e.com/" + std::to_string(i) + "\"}";
  }
  CommandsResolved r = Resolve("{\"commands\": [" + list + "]}");
  Check(r.entries.size() == 200 && r.entries.back().id == "user.e199", "at most 200 entries are used");
  Check(r.warnings.size() == 1 && r.warnings[0] == "only the first 200 entries are used; the other 5 are ignored", "and one warning says so");
  // Bad entries do not count against the 200.
  std::string mixed;
  for (size_t i = 0; i < 210; ++i) {
    mixed += std::string(i ? "," : "") + (i % 10 == 0 ? std::string("5") : "{\"id\": \"user.e" + std::to_string(i) + "\", \"title\": \"T\", \"url\": \"https://e.com\"}");
  }
  r = Resolve("{\"commands\": [" + mixed + "]}");
  Check(r.entries.size() == 189, "entries that read cleanly are counted: " + std::to_string(r.entries.size()));
  // The warning list is cut and counted.
  std::string bad;
  for (int i = 0; i < 30; ++i) bad += std::string(i ? "," : "") + "5";
  r = Resolve("{\"commands\": [" + bad + "]}");
  Check(r.warnings.size() == kMaxCommandsWarnings && r.more_warnings == 10, "20 warnings are listed and the other 10 counted");
}

void Overlay() {
  g_section = "overlay";
  const Value defaults = ParseOrDie(R"({"commands": [
    {"id": "crescent.a", "title": "Shipped A", "url": "https://a.example", "aliases": ["sa"], "sites": ["a.example"]},
    {"id": "crescent.b", "title": "Shipped B", "url": "https://b.example"}]})");
  // No user file.
  Check(Equivalent(OverlayCommands(defaults, Value::MakeTable()), defaults), "an empty user file changes nothing");
  // Added after the shipped ones.
  Value merged = OverlayCommands(defaults, ParseOrDie(R"({"commands": [{"id": "user.c", "title": "C", "url": "https://c.example"}]})"));
  const Value* list = merged.Find("commands");
  Check(list && list->size() == 3 && list->item(0).GetString({"id"}) == "crescent.a" && list->item(1).GetString({"id"}) == "crescent.b" && list->item(2).GetString({"id"}) == "user.c", "user entries come after the shipped ones");
  // Replaces field by field.
  CommandsOverlay overlay = OverlayCommandsChecked(defaults, ParseOrDie(R"({"commands": [{"id": "crescent.a", "title": "My A", "aliases": ["mine"]}]})"));
  merged = overlay.merged;
  list = merged.Find("commands");
  Check(list && list->size() == 2, "a user entry with a shipped id does not add an entry");
  if (list && list->size() == 2) {
    const Value& a = list->item(0);
    CheckEq(a.GetString({"title"}).value_or("?"), "My A", "the title is replaced");
    CheckEq(a.GetString({"url"}).value_or("?"), "https://a.example", "the url stays");
    Check(a.Find("aliases") && a.Find("aliases")->size() == 1 && a.Find("aliases")->item(0).string_value() == "mine", "a list is replaced whole");
    Check(a.Find("sites") && a.Find("sites")->size() == 1, "sites stays");
    Check(list->item(1).GetString({"title"}) == "Shipped B", "the other shipped entry is unchanged");
  }
  // It keeps the shipped entry's place.
  CommandsResolved r = ResolveCommands(merged, SiteNormalizer(), &overlay.origins);
  Check(r.warnings.empty() && r.entries.size() == 2 && r.entries[0].id == "crescent.a" && r.entries[0].title == "My A" && r.entries[0].url == "https://a.example", "the merged file resolves");
  // Mixed: a replacement, a new entry, another replacement.
  r = ResolveLayers(defaults, ParseOrDie(R"({"commands": [
    {"id": "crescent.b", "url": "https://b2.example"}, {"id": "user.new", "title": "N", "url": "https://n.example"}, {"id": "crescent.a", "title": "A2"}]})"));
  Check(r.entries.size() == 3 && r.entries[0].title == "A2" && r.entries[1].url == "https://b2.example" && r.entries[2].id == "user.new", "replacements and additions together");
  // The same id twice in the user's file: the first replaces, the second is refused (and reported).
  r = ResolveLayers(defaults, ParseOrDie(R"({"commands": [{"id": "crescent.a", "title": "First"}, {"id": "crescent.a", "title": "Second", "url": "https://x.example"}]})"));
  Check(r.entries.size() == 2 && r.entries[0].title == "First" && r.warnings.size() == 1 &&
            r.warnings[0] == "entry 2: id \"crescent.a\" is already used by an earlier entry of this file",
        "a second user entry with a shipped id is a duplicate: " + (r.warnings.empty() ? std::string() : r.warnings[0]));
  // A user entry that is not a table or has no id is added as it is, and reported with its place in the person's file.
  r = ResolveLayers(defaults, ParseOrDie(R"({"commands": ["text", {"title": "no id"}]})"));
  Check(r.entries.size() == 2 && r.warnings.size() == 2 && r.warnings[0].rfind("entry 1:", 0) == 0 && r.warnings[1].rfind("entry 2:", 0) == 0, "entries with no id are added and reported");
  // A shipped default that sets nothing: the user file is all there is.
  r = ResolveLayers(ParseOrDie("{\"commands\": []}"), ParseOrDie(R"({"commands": [{"id": "user.a", "title": "A", "url": "https://a.example"}]})"));
  Check(r.entries.size() == 1, "an empty shipped list plus the user's");
  r = ResolveLayers(Value::MakeTable(), ParseOrDie(R"({"commands": [{"id": "user.a", "title": "A", "url": "https://a.example"}]})"));
  Check(r.entries.size() == 1, "no shipped list plus the user's");
  // A user commands that is not a list replaces the shipped list (and is reported).
  r = ResolveLayers(defaults, ParseOrDie(R"({"commands": 5})"));
  Check(r.entries.empty() && r.warnings.size() == 1, "a user commands that is not a list is reported");
  // The inputs are not changed.
  Check(defaults.Find("commands")->size() == 2, "the shipped value is untouched");
  // Another key is merged as everywhere.
  merged = OverlayCommands(ParseOrDie("{\"x\": {\"a\": 1, \"b\": 2}}"), ParseOrDie("{\"x\": {\"b\": 3}}"));
  Check(merged.GetInteger({"x", "a"}) == 1 && merged.GetInteger({"x", "b"}) == 3, "other keys merge key by key");
  Check(Equivalent(OverlayCommands(Value::MakeString("x"), ParseOrDie("{}")), ParseOrDie("{}")), "if a side is not a table the result is the user's");
}

// The id rules, one layer at a time, and the numbers of the warnings.
void IdRulesPerLayer() {
  g_section = "id rules per layer";
  const Value shipped = ParseOrDie(R"({"commands": [
    {"id": "crescent.a", "title": "Shipped A", "url": "https://a.example"},
    {"id": "user.sneaky", "title": "Not allowed here", "url": "https://s.example"},
    {"id": "crescent.c", "title": "", "url": "https://c.example"},
    {"id": "crescent.d", "title": "Shipped D", "url": "https://d.example"}]})");
  // The shipped file may only use "crescent." ids, and its warnings say it is the shipped file and number from its own start.
  CommandsResolved r = ResolveLayers(shipped, Value());
  Check(r.entries.size() == 2 && r.entries[0].id == "crescent.a" && r.entries[1].id == "crescent.d" && r.entries[0].shipped && r.entries[1].shipped, "shipped entries with other ids are refused");
  Check(r.entries.size() == 2 && r.entries[0].number == 1 && r.entries[1].number == 4, "a shipped entry's number is its place in the shipped file");
  Check(r.warnings.size() == 2 && r.warnings[0] == "shipped entry 2: id \"user.sneaky\" must start with \"crescent.\" in the file Crescent ships" && r.warnings[1] == "shipped entry 3: title is empty",
        "the shipped file's warnings: " + (r.warnings.empty() ? std::string() : r.warnings[0] + " | " + r.warnings.back()));
  // The person's file: a "crescent." id changes a shipped entry (field by field); one the shipped file lacks, and any other first part, is refused; "user." adds.
  r = ResolveLayers(shipped, ParseOrDie(R"({"commands": [
    {"id": "user.first", "title": "First", "url": "https://first.example"},
    {"id": "crescent.a", "title": "My A"},
    {"id": "crescent.nope", "title": "Nope", "url": "https://nope.example"},
    {"id": "tab.archive", "title": "Tab", "url": "https://tab.example"},
    {"id": "crescent.d", "url": "https://d2.example"},
    {"id": "user.last", "title": "Last", "url": "https://last.example"}]})"));
  std::vector<std::string> ids;
  for (const CommandEntry& e : r.entries) ids.push_back(e.id);
  Check(ids == std::vector<std::string>({"crescent.a", "crescent.d", "user.first", "user.last"}), "the entries after both layers are checked");
  Check(r.entries.size() == 4 && r.entries[0].title == "My A" && r.entries[0].number == 2 && !r.entries[0].shipped && r.entries[1].url == "https://d2.example" && r.entries[1].number == 5 && r.entries[1].title == "Shipped D",
        "an overridden entry is numbered by the person's file");
  Check(r.entries.size() == 4 && r.entries[2].number == 1 && r.entries[3].number == 6, "a person's entry is numbered by its place in the person's file");
  Check(r.warnings.size() == 4, "four warnings: " + std::to_string(r.warnings.size()));
  if (r.warnings.size() == 4) {
    CheckEq(r.warnings[0], "shipped entry 2: id \"user.sneaky\" must start with \"crescent.\" in the file Crescent ships", "the shipped refusal comes first, with its number");
    CheckEq(r.warnings[1], "shipped entry 3: title is empty", "then the shipped file's other problem");
    CheckEq(r.warnings[2], "entry 3: id \"crescent.nope\" starts with \"crescent.\", which is only for changing an entry Crescent ships; start yours with \"user.\"", "a crescent. id that changes nothing");
    CheckEq(r.warnings[3], "entry 4: id \"tab.archive\" must start with \"user.\", such as \"user.jira\"", "another first part says to start with user.");
  }
  // Numbers do not drift when entries are added before: the person's entry 3 is entry 3 whatever the shipped file holds.
  r = ResolveLayers(shipped, ParseOrDie(R"({"commands": [{"id": "user.a", "title": "A", "url": "https://a.example"}, {"id": "user.b", "title": "B", "url": "https://b.example"}, {"id": "user.c", "title": ""}]})"));
  Check(!r.warnings.empty() && r.warnings.back() == "entry 3: title is empty", "the person's warning is numbered by the person's file: " + (r.warnings.empty() ? std::string() : r.warnings.back()));
  // A duplicate names the file of the earlier entry.
  const Value shipped_one = ParseOrDie(R"({"commands": [{"id": "crescent.a", "title": "A", "url": "https://a.example"}]})");
  r = ResolveLayers(shipped_one, ParseOrDie(R"({"commands": [{"id": "user.x", "title": "X", "url": "https://x.example"}, {"id": "user.x", "title": "Y", "url": "https://y.example"}]})"));
  Check(r.warnings.size() == 1 && r.warnings[0] == "entry 2: id \"user.x\" is already used by entry 1", "a duplicate names the earlier entry");
  // With no person's file the shipped layer is still checked (LoadLayer).
  LayerInput in;
  in.name = kCommandsFileName;
  in.defaults_text = "{\"commands\": [{\"id\": \"work.x\", \"title\": \"X\", \"url\": \"https://x.example\"}]}";
  LayerOutput out = LoadLayer(in);
  r = ResolveLoaded(out);
  Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0].rfind("shipped entry 1: id \"work.x\"", 0) == 0, "the shipped file is checked when the person has no file");
  // A file with no "commands" key at all still checks the shipped entries.
  in.user.kind = UserRead::Kind::kContent;
  in.user.text = "{}";
  r = ResolveLoaded(LoadLayer(in));
  Check(r.entries.empty() && r.warnings.size() == 1, "and when the person's file has no list");
  // A null list item is refused as that entry only.
  r = Resolve(R"({"commands": [null, {"id": "user.a", "title": "A", "url": "https://a.example"}, null]})");
  Check(r.entries.size() == 1 && r.entries[0].number == 2 && r.warnings.size() == 2 && r.warnings[0].rfind("entry 1: is null", 0) == 0 && r.warnings[1].rfind("entry 3: is null", 0) == 0,
        "a null item is that entry's problem only");
  r = Resolve(R"({"commands": [{"id": "user.a", "title": "A", "url": "https://a.example", "aliases": ["x", null]}, {"id": "user.b", "title": "B", "url": "https://b.example", "sites": [null]}]})");
  Check(r.entries.empty() && r.warnings.size() == 2 && r.warnings[0] == "entry 1: aliases must be words in quotes" && r.warnings[1] == "entry 2: sites must be domains in quotes", "a null alias or site refuses its entry only");
}

// ---- The loader's part: the file read through LoadLayer ----

UserRead Content(std::string text, bool symlink = false) {
  UserRead r;
  r.kind = UserRead::Kind::kContent;
  r.text = std::move(text);
  r.symlink = symlink;
  return r;
}

void Loader() {
  g_section = "loader";
  Check(IsKnownFile("commands.jsonc") && !IsKnownFile("commands.json") && !IsKnownFile("commands.toml"), "commands.jsonc is a known file");
  Check(FormatOfFile("commands.jsonc") == FileFormat::kJsonc && FormatOfFile("links.toml") == FileFormat::kToml && FormatOfFile(".jsonc") == FileFormat::kToml, "the format comes from the name");
  Check(IsWritableFormat("settings.toml") && !IsWritableFormat("commands.jsonc"), "only TOML files are written");
  bool listed = false;
  for (const char* known : kKnownFiles) listed = listed || std::string(known) == kCommandsFileName;
  Check(listed && std::string(kCommandsFileName) == "commands.jsonc", "kKnownFiles lists it");

  const std::string shipped = "// shipped\n{\"commands\": [{\"id\": \"crescent.a\", \"title\": \"A\", \"url\": \"https://a.example\"}]}";
  LayerInput in;
  in.name = kCommandsFileName;
  in.defaults_text = shipped;
  in.user = Content("{ // mine\n \"commands\": [ {\"id\": \"user.b\", \"title\": \"B\", \"url\": \"https://b.example\",}, ], }");
  LayerOutput out = LoadLayer(in);
  Check(out.status.state == FileState::kOk && out.status.defaults_error.empty(), "a good file loads");
  CommandsResolved r = ResolveLoaded(out);
  Check(r.entries.size() == 2 && r.entries[0].id == "crescent.a" && r.entries[1].id == "user.b", "the shipped default and the user's file are merged by the commands rule");
  CheckEq(SummarizeStatus({out.status}).text, "All config files loaded", "the status line of a good file");

  // A parse error keeps the last good layer and names the line and column.
  const Value last_good = *out.user_layer;
  in.user = Content("{\n  \"commands\": [\n    {\"id\": \"user.c\", \"title\": \"C\" \"url\": \"https://c.example\"}\n  ]\n}");
  in.last_good_user = &last_good;
  out = LoadLayer(in);
  Check(out.status.state == FileState::kError && out.status.error.line == 3 && out.status.error.column == 35,
        "a broken file is an error at its line and column (got " + std::to_string(out.status.error.line) + ":" + std::to_string(out.status.error.column) + ")");
  Check(out.user_layer.has_value() && ResolveLoaded(out).entries.size() == 2 && ResolveLoaded(out).entries[1].id == "user.b", "the last good entries stay");
  CheckEq(SummarizeStatus({out.status}).text, "commands.jsonc, line 3: expected , or } after the value, found \"\"\"", "and the status line names the file, line and message");

  // A broken file on first load: the shipped default alone.
  in.last_good_user = nullptr;
  out = LoadLayer(in);
  Check(out.status.state == FileState::kError && !out.user_layer.has_value() && ResolveLoaded(out).entries.size() == 1, "a broken file with nothing before it leaves the shipped default");

  // Missing, too large, a symbolic link.
  in.user = UserRead();
  out = LoadLayer(in);
  Check(out.status.state == FileState::kMissing && ResolveLoaded(out).entries.size() == 1, "a missing file leaves the shipped default");
  in.user = Content("{}", /*symlink=*/true);
  out = LoadLayer(in);
  Check(out.status.state == FileState::kSymlink && out.status.symlink, "a link is read and noted");
  in.user = Content(std::string(kMaxUserFileBytes + 1, ' '));
  out = LoadLayer(in);
  Check(out.status.state == FileState::kTooLarge, "over 1 MiB is not read");
  // An empty or comment-only file is fine.
  in.user = Content("// my commands will go here\n");
  out = LoadLayer(in);
  Check(out.status.state == FileState::kOk && ResolveLoaded(out).entries.size() == 1, "a file of comments is fine");
  // A broken shipped default is a bug of the build, reported, and the user's file still applies.
  in.defaults_text = std::string("{ \"commands\": [");
  in.user = Content("{\"commands\": [{\"id\": \"user.a\", \"title\": \"A\", \"url\": \"https://a.example\"}]}");
  out = LoadLayer(in);
  Check(!out.status.defaults_error.empty() && ResolveLoaded(out).entries.size() == 1, "a broken shipped default is reported and the user's entries still apply");

  // Writing is refused for a JSONC file.
  PreparedWrite write = PrepareWrite("commands.jsonc", std::string("{}"), {"commands"}, Value::MakeArray());
  Check(write.status == WriteStatus::kEditRefused && write.message.find("never changes it") != std::string::npos, "Crescent never writes commands.jsonc");
  write = PrepareWrite("commands.jsonc", std::nullopt, {"commands"}, Value::MakeArray());
  Check(write.status == WriteStatus::kEditRefused, "nor creates it");
  write = PrepareWrite("commands.jsonc", std::string("{}"), {"commands"}, std::nullopt);
  Check(write.status == WriteStatus::kEditRefused, "nor removes a key from it");

  // The status document lists it with its warnings.
  FileStatus status;
  status.name = "commands.jsonc";
  status.warnings = {"entry 3: title is empty"};
  StatusDocument document;
  document.folder = "/x";
  document.files = {status};
  const std::string json = BuildStatusJson(document);
  Check(json.find("\"name\": \"commands.jsonc\"") != std::string::npos && json.find("entry 3: title is empty") != std::string::npos, "config-status.json carries the file's warnings");
  CheckEq(SummarizeStatus({status}).text, "commands.jsonc: entry 3: title is empty", "the status line shows the first warning with the file's name");
}

void ShippedDefault(const std::string& path) {
  g_section = "shipped default";
  std::ifstream file(path, std::ios::binary);
  Check(file.good(), "the shipped default file opens: " + path);
  std::stringstream text;
  text << file.rdbuf();
  ParseResult parsed = ParseJsonc(text.str());
  Check(parsed.ok, "the shipped default parses" + (parsed.ok ? std::string() : " (" + std::to_string(parsed.error.line) + ":" + std::to_string(parsed.error.column) + " " + parsed.error.message + ")"));
  CommandsResolved r = ResolveCommands(parsed.value);
  Check(r.entries.empty() && r.warnings.empty(), "the shipped default sets no entries and has no warnings");
  Check(parsed.value.Find("commands") && parsed.value.Find("commands")->IsArray() && parsed.value.Find("commands")->size() == 0, "it holds an empty commands list");
  // Every example in its comments is a good entry once the comment marks are taken off.
  std::string uncommented;
  std::istringstream lines(text.str());
  std::string line;
  while (std::getline(lines, line)) {
    const std::string marker = "    // { \"id\"";
    if (line.rfind(marker, 0) == 0) uncommented += line.substr(7) + "\n";
  }
  CommandsResolved examples = Resolve("{\"commands\": [" + uncommented + "]}");
  Check(examples.entries.size() == 3 && examples.warnings.empty(), "the three examples in the comments are good entries");
  // The shipped default merged with nothing changes nothing.
  LayerInput in;
  in.name = kCommandsFileName;
  in.defaults_text = text.str();
  LayerOutput out = LoadLayer(in);
  Check(out.status.state == FileState::kMissing && out.status.defaults_error.empty() && ResolveLoaded(out).entries.empty(), "the loader reads it as the default");
}

}  // namespace

int main(int argc, char** argv) {
  Entries();
  IdRulesPerLayer();
  Ids();
  Titles();
  Urls();
  Placeholders();
  Aliases();
  Sites();
  Shapes();
  Caps();
  Overlay();
  Loader();
  if (argc > 1) ShippedDefault(argv[1]);
  std::printf("commands_map_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
