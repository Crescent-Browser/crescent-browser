// Copyright 2026 Crescent Authors. MIT License.
// Tests for commands.jsonc's portable half (commands_map.h): the overlay rule, each entry checked on its own (a bad one is ignored with one warning while the others
// apply), the limits, URL placeholders, filling a template, the loader reading the file (merge, fail-soft, status), and that the shipped default parses and sets
// nothing.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"
#include "native/core/config/places.h"
#include "native/core/config/templates.h"
#include "native/core/config/secrets.h"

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

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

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
  Check(jira.kind == CommandKind::kUrl && jira.open.url.empty() && jira.steps.empty() && jira.argv.empty() && !jira.inert, "a url entry is still only a url");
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
                            "work.x", "team.board", "crescentx.a", "tabs.a", "x.y.z", "_.x"}) {
    CommandsResolved rr = One(std::string("{\"id\": \"") + other + "\"" + rest);
    const bool crescent = std::string(other).rfind("crescent.", 0) == 0;
    Check(rr.entries.empty() && rr.warnings.size() == 1 &&
              rr.warnings[0].find(crescent ? "only for changing an entry Crescent ships" : "must start with \"user.\"") != std::string::npos,
          std::string("id ") + other + " is refused: " + (rr.warnings.empty() ? "" : rr.warnings[0]));
  }
  CheckEq(One("{\"id\": \"work.x\"" + rest).warnings[0], "entry 1: id \"work.x\" must start with \"user.\", such as \"user.jira\"", "the warning says to start with user.");
  const CommandsResolved team = One("{\"id\": \"team.board\"" + rest);
  Check(!team.warnings.empty() && team.entries.empty() && team.warnings[0] == "entry 1: id \"team.board\" must start with \"user.\", such as \"user.jira\"",
        "team.board in the person's file is refused");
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
  Refused("{\"id\": \"user.a\", \"title\": \"T\"}", "entry 1: needs one of url, open, steps or run", "no action");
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
  Refused(head + "https://e.com/{secret:TOKEN}\"}", std::string("entry 1: ") + kSecretTemplateMessage, "{secret:NAME} is not for an address that opens in a tab");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"url\": \"https://e.com/{secret:TOKEN}\"}}", std::string("entry 1: ") + kSecretTemplateMessage, "nor for open");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"{secret:TOKEN}\"]}", std::string("entry 1: ") + kSecretTemplateMessage, "nor for an argument, which other programs can read");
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
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"colour\": \"red\"}",
         "entry 1: unknown key \"colour\"; use id, title, url, open, steps, run, provider, timeout, notify, secrets, aliases and sites", "an unknown key");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"alises\": [\"a\"]}",
         "entry 1: unknown key \"alises\"; use id, title, url, open, steps, run, provider, timeout, notify, secrets, aliases and sites", "a misspelled key");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"run\": [\"/bin/echo\"]}",
         "entry 1: has url and run; write exactly one of url, open, steps and run", "url and run together");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"secrets\": [\"TOKEN\"]}", std::string("entry 1: ") + kSecretsNeedProgramMessage, "secrets on a page");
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
  Check(r.warnings.size() == 1 && r.warnings[0].size() < 160, "a long key is cut in a warning");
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
  Check(r.diagnostics.size() == 30 && r.diagnostics[29].at == 29, "and every problem is kept before the cap, for a caller that puts two files together");

  // The limit counts the entries that hold an id. An entry that is refused on its own (here a chain with no steps) holds no id and takes no place, and neither does a
  // duplicate.
  const auto pages = [](size_t count, const std::string& first_id_prefix = "user.p") {
    std::string out;
    for (size_t i = 0; i < count; ++i) {
      out += ",{\"id\": \"" + first_id_prefix + std::to_string(i) + "\", \"title\": \"P\", \"url\": \"https://e.com/" + std::to_string(i) + "\"}";
    }
    return out;
  };
  const std::string bad_shape = "{\"id\": \"user.chain\", \"title\": \"Bad\", \"steps\": []}";
  // (d) A chain that is refused on its own first, then 200 pages: all 200 pages are kept.
  r = Resolve("{\"commands\": [" + bad_shape + pages(200) + "]}");
  Check(r.entries.size() == 200 && r.entries.front().id == "user.p0" && r.entries.back().id == "user.p199", "a chain refused for its shape first, then 200 pages: all 200 pages are used");
  Check(r.warnings.size() == 1 && r.warnings[0] == "entry 1: steps needs at least one step", "and the only warning is the chain's: " + Joined(r.warnings));
  r = Resolve("{\"commands\": [" + bad_shape + pages(201) + "]}");
  Check(r.entries.size() == 200 && r.entries.back().id == "user.p199", "…and with 201 pages, 200 are used");
  Check(r.warnings.size() == 2 && r.warnings[1] == "only the first 200 entries are used; the other 1 are ignored", "and the 201st page is the one the limit names: " + Joined(r.warnings));
  Check(r.diagnostics.size() == 2 && r.diagnostics[0].kind == CommandDiagnosticKind::kEntry && r.diagnostics[1].kind == CommandDiagnosticKind::kLimit && r.diagnostics[1].at == 201,
        "the limit is a problem of its own kind, at the first entry it leaves out");
  // A duplicate takes no place either (a page that repeats an id, then 200 more pages).
  r = Resolve("{\"commands\": [{\"id\": \"user.p0\", \"title\": \"First\", \"url\": \"https://e.com\"}" + pages(200) + "]}");
  Check(r.entries.size() == 200 && r.warnings.size() == 1 && r.warnings[0].find("already used") != std::string::npos, "a refused duplicate takes no place in the 200");
  // Nothing is said about an entry the limit leaves out: it is not read.
  r = Resolve("{\"commands\": [" + bad_shape + pages(201) + ",5,{\"id\": \"x\"}]}");
  Check(r.entries.size() == 200 && r.warnings.size() == 2 && r.warnings[1] == "only the first 200 entries are used; the other 3 are ignored", "entries after the first one the limit leaves out say nothing of their own: " + Joined(r.warnings));
  // Bad entries before it still do (they are in the part that is read).
  r = Resolve("{\"commands\": [" + pages(200).substr(1) + ",5," + pages(1, "user.q").substr(1) + "]}");
  Check(r.entries.size() == 200 && r.warnings.size() == 2 && r.warnings[0].rfind("entry 201:", 0) == 0 && r.warnings[1] == "only the first 200 entries are used; the other 1 are ignored",
        "a bad entry between the 200th and the entry the limit leaves out is still reported: " + Joined(r.warnings));

  // (c) The documented limit of the rule: a chain that is refused for its steps still takes its place and still holds its id. Here two chains name the last two pages;
  // they take places 1 and 2, so those two pages are past the limit, and both chains are refused for naming them. The pages 199 and 200 are the ones left out.
  const std::string chain_a = "{\"id\": \"user.a\", \"title\": \"A\", \"steps\": [\"user.p199\"]}";
  const std::string chain_b = "{\"id\": \"user.b\", \"title\": \"B\", \"steps\": [\"user.p198\"]}";
  for (const bool a_first : {true, false}) {
    r = Resolve("{\"commands\": [" + (a_first ? chain_a + "," + chain_b : chain_b + "," + chain_a) + pages(200) + "]}");
    const std::string order = a_first ? " (A first)" : " (B first)";
    Check(r.entries.size() == 198 && r.entries.front().id == "user.p0" && r.entries.back().id == "user.p197", "two refused chains take two places: pages 1-198 are used, not 199 and 200" + order + ": " + std::to_string(r.entries.size()));
    Check(r.warnings.size() == 3 && r.warnings[2] == "only the first 200 entries are used; the other 2 are ignored", "the limit is said at page 199" + order + ": " + Joined(r.warnings));
    Check(r.warnings[a_first ? 0 : 1] == "entry " + std::string(a_first ? "1" : "2") + ": step 1 names user.p199, which would be past the limit of 200 entries" &&
              r.warnings[a_first ? 1 : 0] == "entry " + std::string(a_first ? "2" : "1") + ": step 1 names user.p198, which would be past the limit of 200 entries",
          "and each chain says which page the limit leaves out" + order + ": " + Joined(r.warnings));
    Check(r.diagnostics.size() == 3 && r.diagnostics[0].kind == CommandDiagnosticKind::kStepTarget && r.diagnostics[1].kind == CommandDiagnosticKind::kStepTarget &&
              r.diagnostics[2].kind == CommandDiagnosticKind::kLimit && r.diagnostics[2].at == 200,
          "as step-target problems at the chains, and the limit at the first page it leaves out" + order);
  }
  // A chain that names a page that does fit is kept, and takes its place.
  r = Resolve("{\"commands\": [{\"id\": \"user.c\", \"title\": \"C\", \"steps\": [\"user.p0\"]}" + pages(200) + "]}");
  Check(r.entries.size() == 200 && r.entries.front().id == "user.c" && r.entries.front().kind == CommandKind::kSteps && r.entries.back().id == "user.p198", "a good chain takes a place, so the 200th page is the one that is left out: " + std::to_string(r.entries.size()));
  Check(r.warnings.size() == 1 && r.warnings[0] == "only the first 200 entries are used; the other 1 are ignored", "…and only the limit is said: " + Joined(r.warnings));
  // A chain written after 200 entries is past the limit itself, and nothing is said of its steps.
  r = Resolve("{\"commands\": [" + pages(200).substr(1) + ",{\"id\": \"user.c\", \"title\": \"C\", \"steps\": [\"no.such\"]}]}");
  Check(r.entries.size() == 200 && r.warnings.size() == 1 && r.warnings[0] == "only the first 200 entries are used; the other 1 are ignored", "a chain after the 200th entry is left out and says nothing else: " + Joined(r.warnings));
  // A chain that names a page the limit leaves out whatever happens first (the 251st) is refused for it, and the limit is said at the first page it leaves out.
  r = Resolve("{\"commands\": [{\"id\": \"user.c\", \"title\": \"C\", \"steps\": [\"user.p250\"]}" + pages(300) + "]}");
  Check(r.entries.size() == 199 && r.entries.back().id == "user.p198", "a chain that names the 251st page is refused and keeps its place: " + std::to_string(r.entries.size()));
  Check(r.warnings.size() == 2 && r.warnings[0] == "entry 1: step 1 names user.p250, which would be past the limit of 200 entries" &&
            r.warnings[1] == "only the first 200 entries are used; the other 101 are ignored",
        "and both are said: " + Joined(r.warnings));

  // A chain refused for its steps keeps its id too: a later chain with that id is its duplicate, and a step that names the id is told it is a steps entry. A chain that was
  // refused on its own holds nothing, so the next chain with that id is kept.
  r = Resolve("{\"commands\": [{\"id\": \"user.a\", \"title\": \"A\", \"steps\": [\"no.such\"]}, {\"id\": \"user.a\", \"title\": \"Again\", \"steps\": [\"split.create\"]}]}");
  Check(r.entries.empty() && r.warnings.size() == 2 && r.warnings[0] == "entry 1: step 1 names no.such, which is not a command" && r.warnings[1] == "entry 2: id \"user.a\" is already used by entry 1",
        "a chain refused for its steps still holds its id: " + Joined(r.warnings));
  r = Resolve("{\"commands\": [{\"id\": \"user.a\", \"title\": \"A\", \"steps\": []}, {\"id\": \"user.a\", \"title\": \"Again\", \"steps\": [\"split.create\"]}]}");
  Check(r.entries.size() == 1 && r.entries[0].title == "Again" && r.warnings.size() == 1 && r.warnings[0] == "entry 1: steps needs at least one step", "a chain refused for its shape holds nothing: " + Joined(r.warnings));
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
  Check(examples.entries.size() == 8 && examples.warnings.empty(), "the eight examples in the comments are good entries: " + (examples.warnings.empty() ? std::to_string(examples.entries.size()) : examples.warnings[0]));
  // The shipped default merged with nothing changes nothing.
  LayerInput in;
  in.name = kCommandsFileName;
  in.defaults_text = text.str();
  LayerOutput out = LoadLayer(in);
  Check(out.status.state == FileState::kMissing && out.status.defaults_error.empty() && ResolveLoaded(out).entries.empty(), "the loader reads it as the default");
}

// local/commands.jsonc uses the same id rules, and the warning's number is the entry's place in that file.
CommandsResolved ResolveWith(const std::string& text, const CommandContext& context) {
  return ResolveCommands(ParseOrDie(text), SiteNormalizer(), nullptr, &context);
}

void Actions() {
  g_section = "actions";
  const std::string page = std::string("{") + kGoodId + ", \"title\": \"T\", \"url\": \"https://e.com\"}";
  CommandsResolved url = One(page);
  Check(url.entries.size() == 1 && url.entries[0].kind == CommandKind::kUrl && url.entries[0].url == "https://e.com" && url.warnings.empty(), "a url entry is unchanged");

  CommandsResolved opened = One("{\"id\": \"user.a\", \"title\": \"Board\", \"open\": \"https://linear.app/acme/board\"}");
  Check(opened.entries.size() == 1 && opened.warnings.empty(), "open as a url string is kept");
  if (!opened.entries.empty()) {
    const CommandEntry& entry = opened.entries[0];
    Check(entry.kind == CommandKind::kOpen && entry.url.empty() && entry.open.url == "https://linear.app/acme/board", "open keeps the address off the field the browser opens");
    Check(entry.open.in == OpenIn::kTab && !entry.open.in_set && !entry.inert, "open defaults to a tab, and a written in is what wins later");
  }
  CommandsResolved split = One("{\"id\": \"user.a\", \"title\": \"Board\", \"open\": {\"url\": \"https://linear.app/acme/board\", \"in\": \"split\", \"space\": \"Work\"}}");
  Check(split.entries.size() == 1 && split.entries[0].open.in == OpenIn::kSplit && split.entries[0].open.in_set && split.entries[0].open.space == "Work", "in and space are kept");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"url\": \"https://e.com\", \"in\": \"beside\"}}", "entry 1: in must be tab, background, split or window", "a bad in");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"path\": \"{path:notes}\", \"in\": \"tab\"}}", "entry 1: open path takes no in or space; a file opens with the system's app", "a path has no in");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"open\": \"https://e.com\"}", "entry 1: has url and open; write exactly one of url, open, steps and run", "two kinds");
  CommandsResolved titled = One("{\"id\": \"user.a\", \"title\": \"T\", \"aliases\": [\"go\"], \"open\": \"https://e.com/q={query}&t={title}\"}");
  Check(titled.entries.size() == 1 && titled.entries[0].uses_query && titled.entries[0].uses_title && titled.entries[0].url.empty(), "an open url may use {query} and {title}");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com/{title}\"}", "entry 1: url has {title}, which isn't a placeholder; use {query}, {url} or {host}", "{title} is not a url placeholder");

  CommandsResolved waiting = One("{\"id\": \"user.a\", \"title\": \"Notes\", \"open\": {\"path\": \"{path:notes}\"}}");
  Check(waiting.entries.size() == 1 && waiting.warnings.empty() && waiting.entries[0].inert && waiting.entries[0].status == "choose a folder for `notes` on this computer" &&
            waiting.entries[0].inert_code == kInertNoPath && waiting.entries[0].url.empty(),
        "an unknown place is inert, and not a warning until the places are checked");
  CommandContext places;
  places.check_places = true;
  places.paths.push_back({"notes", "/Volumes/Work/Notes"});
  CommandsResolved named = ResolveWith("{\"commands\": [{\"id\": \"user.a\", \"title\": \"Notes\", \"open\": {\"path\": \"{path:notes}/today\"}}]}", places);
  Check(named.entries.size() == 1 && named.warnings.empty() && !named.entries[0].inert && !named.entries[0].local_only && named.entries[0].open.path == "{path:notes}/today",
        "a known place is not inert");
  CommandsResolved missing = ResolveWith("{\"commands\": [{\"id\": \"user.a\", \"title\": \"Notes\", \"open\": {\"path\": \"{path:finance}\"}}]}", places);
  Check(missing.entries.size() == 1 && missing.entries[0].inert && missing.warnings.size() == 1 && missing.warnings[0] == "entry 1: choose a folder for `finance` on this computer",
        "config check says which place is missing, and keeps the entry");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"path\": \"/tmp/../secret\"}}", "entry 1: a path cannot contain ..", "dot dot");
  CommandsResolved absolute = One("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"path\": \"/tmp/notes\"}}");
  Check(absolute.entries.size() == 1 && absolute.entries[0].local_only && absolute.entries[0].open.local_only && !absolute.entries[0].inert, "a full path is local_only");

  CommandsResolved chain = Resolve(R"({"commands": [
    {"id": "user.page", "title": "Page", "url": "https://e.com/page"},
    {"id": "user.standup", "title": "Standup", "steps": [
      "user.page",
      {"open": "https://meet.example.com/standup"},
      "split.create",
      {"command": "sidebar.toggle", "optional": true},
      {"run": ["/bin/echo", "{date}"], "wait": false},
      {"wait_ms": 300}
    ]}
  ]})");
  Check(chain.warnings.empty() && chain.entries.size() == 2, "a chain of a page, an open, a command, a run and a wait: " + (chain.warnings.empty() ? std::string() : chain.warnings[0]));
  if (chain.entries.size() == 2) {
    const CommandEntry& standup = chain.entries[1];
    Check(standup.kind == CommandKind::kSteps && standup.url.empty() && standup.steps.size() == 6, "six steps, and no page for the browser to open");
    Check(standup.steps[0].kind == StepKind::kCommand && standup.steps[0].command == "user.page" && !standup.steps[0].optional, "a string step is a command");
    Check(standup.steps[1].kind == StepKind::kOpen && standup.steps[1].open.url == "https://meet.example.com/standup", "an open step");
    Check(standup.steps[3].optional && standup.steps[3].command == "sidebar.toggle", "optional is kept");
    Check(standup.steps[4].kind == StepKind::kRun && !standup.steps[4].wait && standup.steps[4].argv.size() == 2 && standup.steps[4].local_only, "a run step can go on without waiting");
    Check(standup.steps[5].kind == StepKind::kWait && standup.steps[5].wait_ms == 300, "wait_ms");
  }
  CommandsResolved typo = Resolve(R"({"commands": [
    {"id": "user.one", "title": "One", "url": "https://one.example"},
    {"id": "user.two", "title": "Two", "url": "https://two.example"},
    {"id": "user.three", "title": "Three", "steps": ["split.create", "split.creat"]}
  ]})");
  Check(typo.entries.size() == 2 && typo.warnings.size() == 1 && typo.warnings[0] == "entry 3: step 2 names split.creat, which is not a command", "a step id is checked against the registry");
  CommandsResolved nested = Resolve(R"({"commands": [
    {"id": "user.outer", "title": "Outer", "steps": ["user.inner"]},
    {"id": "user.inner", "title": "Inner", "steps": ["split.create"]}
  ]})");
  Check(nested.entries.size() == 1 && nested.entries[0].id == "user.inner" && nested.warnings.size() == 1 &&
            nested.warnings[0] == "entry 1: step 1 names user.inner, which is a steps entry; a step cannot run another steps entry",
        "a step cannot run another steps entry");
  CommandsResolved freed = Resolve(R"({"commands": [
    {"id": "user.a", "title": "Bad", "steps": ["no.such"]},
    {"id": "user.a", "title": "Good", "url": "https://e.com"}
  ]})");
  Check(freed.entries.size() == 1 && freed.entries[0].kind == CommandKind::kUrl && freed.warnings.size() == 1 &&
            freed.warnings[0] == "entry 1: id \"user.a\" is already used by entry 2",
        "a page holds its id against a chain written before it: " + Joined(freed.warnings));
  // The page holds the id, so user.b names the page.
  CommandsResolved shadow = Resolve(R"({"commands": [
    {"id": "user.a", "title": "Bad", "steps": ["no.such"]},
    {"id": "user.a", "title": "Good", "url": "https://e.com"},
    {"id": "user.b", "title": "Uses A", "steps": ["user.a", "split.create"]}
  ]})");
  Check(shadow.entries.size() == 2 && shadow.entries[0].kind == CommandKind::kUrl && shadow.entries[1].id == "user.b" && shadow.warnings.size() == 1 &&
            shadow.warnings[0] == "entry 1: id \"user.a\" is already used by entry 2",
        "a step names the entry that holds the id, not the chain: " + Joined(shadow.warnings));
  // The same when the step comes first: a step may name an entry written later.
  CommandsResolved forward = Resolve(R"({"commands": [
    {"id": "user.b", "title": "Uses A", "steps": ["user.a"]},
    {"id": "user.a", "title": "Bad", "steps": ["no.such"]},
    {"id": "user.a", "title": "Good", "url": "https://e.com"}
  ]})");
  Check(forward.entries.size() == 2 && forward.entries[0].id == "user.b" && forward.entries[1].kind == CommandKind::kUrl && forward.warnings.size() == 1 &&
            forward.warnings[0] == "entry 2: id \"user.a\" is already used by entry 3",
        "a step may name an entry written later, and a chain written between does not shadow it: " + Joined(forward.warnings));
  // A chain that is kept holds its id against another chain, and a step that names it is told it is a steps entry.
  CommandsResolved held = Resolve(R"({"commands": [
    {"id": "user.a", "title": "Chain", "steps": ["split.create"]},
    {"id": "user.a", "title": "Other chain", "steps": ["tab.close"]},
    {"id": "user.b", "title": "Uses A", "steps": ["user.a"]}
  ]})");
  Check(held.entries.size() == 1 && held.entries[0].kind == CommandKind::kSteps && held.warnings.size() == 2 &&
            held.warnings[0] == "entry 2: id \"user.a\" is already used by entry 1" &&
            held.warnings[1] == "entry 3: step 1 names user.a, which is a steps entry; a step cannot run another steps entry",
        "a chain that is kept holds its id against another chain: " + Joined(held.warnings));
  // A chain that names itself, and two that name each other, are refused.
  CommandsResolved selfish = Resolve(R"({"commands": [
    {"id": "user.a", "title": "Self", "steps": ["user.a"]},
    {"id": "user.b", "title": "B", "steps": ["user.c"]},
    {"id": "user.c", "title": "C", "steps": ["user.b"]},
    {"id": "user.d", "title": "D", "url": "https://e.com"}
  ]})");
  Check(selfish.entries.size() == 1 && selfish.entries[0].id == "user.d" && selfish.warnings.size() == 3, "a chain that names a chain is refused, itself or in a ring");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": []}", "entry 1: steps needs at least one step", "no steps");
  std::string many = "{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [";
  for (int n = 0; n < 21; ++n) many += std::string(n ? ", " : "") + "\"split.create\"";
  many += "]}";
  Refused(many, "entry 1: has 21 steps; at most 20 are allowed", "21 steps");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"wait_ms\": 49}]}", "entry 1: step 1: wait_ms must be from 50 to 5000", "wait_ms too small");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"wait_ms\": 50}]}").entries.size() == 1, "wait_ms 50");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"wait_ms\": 5000}]}").entries.size() == 1, "wait_ms 5000");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"wait_ms\": 5001}]}", "entry 1: step 1: wait_ms must be from 50 to 5000", "wait_ms too big");
  // A mode step names a mode or "off"; whether modes/ has the mode is asked when the step runs.
  {
    const CommandsResolved moded = One("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"mode\": \"focus\"}, {\"mode\": \"off\", \"optional\": true}]}");
    Check(moded.entries.size() == 1 && moded.entries[0].steps.size() == 2, "mode steps are read");
    Check(moded.entries.size() == 1 && moded.entries[0].steps[0].kind == StepKind::kMode && moded.entries[0].steps[0].mode == "focus", "the mode's name");
    Check(moded.entries.size() == 1 && moded.entries[0].steps[1].mode == "off" && moded.entries[0].steps[1].optional, "off, optional");
    Check(moded.entries.size() == 1 && !CommandRunsProgram(moded.entries[0], moded.entries), "a mode step runs no program");
  }
  for (const char* mode : {"\"Focus\"", "\"\"", "\"a b\"", "3", "true"}) {
    Refused(std::string("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"mode\": ") + mode + "}]}",
            "entry 1: step 1: mode must be a mode's name in quotes (modes/<name>.toml), or \"off\"", std::string("a mode step with ") + mode);
  }
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"mode\": \"focus\", \"command\": \"split.create\"}]}", "entry 1: step 1 has more than one action; write exactly one of command, open, run, wait_ms and mode", "a mode and a command");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"command\": \"split.create\", \"wait\": false}]}", "entry 1: step 1: wait is only for a run step", "wait on a command");

  CommandsResolved run = One("{\"id\": \"user.note\", \"title\": \"Add Page to Notes\", \"aliases\": [\"note\"], \"run\": [\"scripts/add-note\", \"{url}\", \"{title}\"], \"timeout\": 10, \"notify\": \"always\"}");
  Check(run.entries.size() == 1 && run.warnings.empty(), "a run entry is kept: " + (run.warnings.empty() ? std::string() : run.warnings[0]));
  if (!run.entries.empty()) {
    const CommandEntry& note = run.entries[0];
    Check(note.kind == CommandKind::kRun && note.url.empty() && note.argv.size() == 3 && note.timeout_s == 10 && note.notify == CommandNotify::kAlways, "run fields");
    Check(note.uses_page && note.uses_title && !note.uses_query && !note.inert, "run placeholders");
  }
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"gh\"]}", "entry 1: write the full path, or name it in local/paths.toml", "a bare program name");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": []}", "entry 1: run needs a program", "a run with no program");
  // A full path in an argument is judged by the same helper as ~/ and {path:name}: `..` in it is refused, whichever way the path is written.
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"scripts/echo\", \"/tmp/../logs\"]}", "entry 1: a path cannot contain ..", "a full path with .. in an argument");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"scripts/echo\", \"~/../logs\"]}", "entry 1: a path cannot contain ..", "a ~/ path with .. in an argument");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"scripts/echo\", \"{home}/../logs\"]}", "entry 1: a path cannot contain ..", "a folder word with .. in an argument");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"scripts/echo\", \"/tmp/a\\u0007b\"]}", "entry 1: the path has a control character", "a full path with a control character");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"run\": [\"scripts/echo\", \"/tmp/../logs\"]}]}", "entry 1: step 1: a path cannot contain ..", "the same in a run step");
  {
    CommandsResolved full = One("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"scripts/echo\", \"/tmp/logs\"]}");
    Check(full.entries.size() == 1 && full.entries[0].local_only, "a full path in an argument is local_only");
    CommandsResolved dated = One("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"scripts/echo\", \"/tmp/{date}.log\"]}");
    Check(dated.entries.size() == 1 && dated.warnings.empty() && dated.entries[0].local_only, "a full path with a placeholder in it still works");
    CommandsResolved flag = One("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"scripts/echo\", \"--out\", \"--dir=/tmp/../x\", \"relative/../path\"]}");
    Check(flag.entries.size() == 1 && flag.warnings.empty() && !flag.entries[0].local_only, "an argument that is not a path is not judged as one");
    CommandContext on_windows;
    on_windows.windows = true;
    CommandsResolved win_dots = ResolveWith("{\"commands\": [{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"C:\\\\Tools\\\\echo.exe\", \"C:\\\\Work\\\\..\\\\logs\"]}]}", on_windows);
    Check(win_dots.entries.empty() && win_dots.warnings.size() == 1 && win_dots.warnings[0] == "entry 1: a path cannot contain ..", "a Windows path with .. in an argument is refused too");
  }
  // The program is kept as it was checked: spaces around it are not part of its path.
  {
    CommandsResolved spaced = One("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"  /bin/echo \", \"x\"]}");
    Check(spaced.entries.size() == 1 && spaced.entries[0].argv.size() == 2 && spaced.entries[0].argv[0] == "/bin/echo" && spaced.entries[0].local_only,
          "a program written with spaces around it is kept without them, and is a full path");
    CommandsResolved arg = One("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \" x \"]}");
    Check(arg.entries.size() == 1 && arg.entries[0].argv[1] == " x ", "an argument is kept as it was written");
    CommandsResolved bare = One("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\" gh \"]}");
    Check(bare.entries.empty() && bare.warnings.size() == 1 && bare.warnings[0] == "entry 1: write the full path, or name it in local/paths.toml", "a bare name with spaces is still bare");
    CommandsResolved path = One("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"path\": \"  /tmp/notes  \"}}");
    Check(path.entries.size() == 1 && path.entries[0].open.path == "/tmp/notes", "an open path is kept as it was checked");
  }
  std::string args = "{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\"";
  for (int n = 0; n < 32; ++n) args += ", \"x\"";
  args += "]}";
  Refused(args, "entry 1: has 33 arguments; at most 32 are allowed", "33 arguments");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\"], \"timeout\": 1}").entries.size() == 1, "timeout 1");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\"], \"timeout\": 300}").entries.size() == 1, "timeout 300");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\"], \"timeout\": 0}", "entry 1: timeout must be from 1 to 300 seconds", "timeout 0");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\"], \"timeout\": 301}", "entry 1: timeout must be from 1 to 300 seconds", "timeout 301");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"timeout\": 10}", "entry 1: timeout is only for a run entry", "timeout on a url");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"notify\": \"always\"}", "entry 1: notify is only for a run or a steps entry", "notify on a url");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"{query}\"]}", "entry 1: uses {query} but has no aliases; add one (\"aliases\": [\"gh\"]), then type it, a space and what to fill in",
         "a run with {query} needs an alias");

  CommandContext windows;
  windows.check_places = true;
  windows.windows = true;
  CommandsResolved win = ResolveWith("{\"commands\": [{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"C:\\\\Tools\\\\echo.exe\"]}]}", windows);
  Check(win.entries.size() == 1, "on Windows the entry still loads");
  Check(!win.warnings.empty() && win.warnings[0] == "entry 1: programs run on macOS and Linux for now",
        "on Windows the warning is the platform sentence: " + (win.warnings.empty() ? std::string() : win.warnings[0]));
  Check(!win.entries.empty() && win.entries[0].inert && win.entries[0].inert_code == kInertNotRun, "on Windows a run entry is inert");
  // Every problem has a kind, so no caller reads a sentence to know what it is about.
  Check(typo.diagnostics.size() == 1 && typo.diagnostics[0].kind == CommandDiagnosticKind::kStepTarget && typo.diagnostics[0].at == 2 && typo.diagnostics[0].number == 3 &&
            !typo.diagnostics[0].shipped && typo.diagnostics[0].text == typo.warnings[0],
        "a step that names nothing is a step-target problem at its entry");
}

// The ids of the entries that are kept, in the order of the list.
std::string KeptSet(const CommandsResolved& r) {
  std::string out;
  for (const CommandEntry& entry : r.entries) {
    out += (out.empty() ? "" : ",") + entry.id + (entry.kind == CommandKind::kSteps ? "(chain)" : entry.kind == CommandKind::kProvider ? "(provider)" : "");
  }
  return out;
}

std::string PageEntry(const std::string& id) { return "{\"id\": \"" + id + "\", \"title\": \"Page\", \"url\": \"https://" + id + ".example\"}"; }
std::string ChainEntry(const std::string& id, const std::string& target) { return "{\"id\": \"" + id + "\", \"title\": \"Chain\", \"steps\": [\"" + target + "\"]}"; }
std::string ListOf(const std::vector<std::string>& entries) {
  std::string out = "{\"commands\": [";
  for (size_t i = 0; i < entries.size(); ++i) out += (i ? "," : "") + entries[i];
  return out + "]}";
}

// Which entries are kept is the single-pass rule of commands_map.h, in five steps. A chain's answer depends only on the entries that are not chains, so it does not depend on
// the order chains are written in.
void Judging() {
  g_section = "judging";
  const std::string dup_a = "entry 1: id \"user.a\" is already used by entry 3";
  // (a) A names B, B names A, then a page A. The page holds A, so chain A is a duplicate of it; chain B names A, which is a page, so it is kept. Either order of the chains.
  CommandsResolved ab = Resolve(ListOf({ChainEntry("user.a", "user.b"), ChainEntry("user.b", "user.a"), PageEntry("user.a")}));
  CheckEq(KeptSet(ab), "user.b(chain),user.a", "(a) A names B, B names A, then a page A: chain B and the page are kept");
  Check(ab.warnings.size() == 1 && ab.warnings[0] == dup_a, "(a) and chain A is a duplicate of the page: " + Joined(ab.warnings));
  Check(ab.diagnostics.size() == 1 && ab.diagnostics[0].kind == CommandDiagnosticKind::kDuplicate && ab.diagnostics[0].at == 0, "(a) said as a duplicate, at the chain");
  CommandsResolved ba = Resolve(ListOf({ChainEntry("user.b", "user.a"), ChainEntry("user.a", "user.b"), PageEntry("user.a")}));
  CheckEq(KeptSet(ba), "user.b(chain),user.a", "(a) the two chains the other way round: the same entries are kept");
  Check(ba.warnings.size() == 1 && ba.warnings[0] == "entry 2: id \"user.a\" is already used by entry 3", "(a) and the same chain is the duplicate: " + Joined(ba.warnings));
  // The page in the middle, or first: it holds the id whichever side of the chain it is on (rule 3).
  CommandsResolved middle = Resolve(ListOf({ChainEntry("user.b", "user.a"), PageEntry("user.a"), ChainEntry("user.a", "user.b")}));
  CheckEq(KeptSet(middle), "user.b(chain),user.a", "a page between the chains: the page holds the id");
  Check(middle.warnings.size() == 1 && middle.warnings[0] == "entry 3: id \"user.a\" is already used by entry 2", "and the chain written after it is a duplicate of it: " + Joined(middle.warnings));
  CommandsResolved first = Resolve(ListOf({PageEntry("user.a"), ChainEntry("user.b", "user.a"), ChainEntry("user.a", "user.b")}));
  CheckEq(KeptSet(first), "user.a,user.b(chain)", "a page first: the same entries are kept");

  // (b) X names B; B names A and C; C names A; A names B; then pages A, B and C. The pages hold A, B and C, so chains B, C and A are duplicates, and X, which names the page
  // B, is kept. The same with X first or last.
  const std::string chain_b = "{\"id\": \"user.b\", \"title\": \"Chain\", \"steps\": [\"user.a\", \"user.c\"]}";
  const std::vector<std::string> middle_chains = {chain_b, ChainEntry("user.c", "user.a"), ChainEntry("user.a", "user.b"), PageEntry("user.a"), PageEntry("user.b"), PageEntry("user.c")};
  std::vector<std::string> x_first = {ChainEntry("user.x", "user.b")};
  x_first.insert(x_first.end(), middle_chains.begin(), middle_chains.end());
  std::vector<std::string> x_last = middle_chains;
  x_last.push_back(ChainEntry("user.x", "user.b"));
  CommandsResolved bx = Resolve(ListOf(x_first));
  CheckEq(KeptSet(bx), "user.x(chain),user.a,user.b,user.c", "(b) X first: X and the three pages are kept");
  Check(bx.warnings.size() == 3 && bx.warnings[0] == "entry 2: id \"user.b\" is already used by entry 6" && bx.warnings[1] == "entry 3: id \"user.c\" is already used by entry 7" &&
            bx.warnings[2] == "entry 4: id \"user.a\" is already used by entry 5",
        "(b) and chains B, C and A are duplicates of the pages: " + Joined(bx.warnings));
  CommandsResolved bl = Resolve(ListOf(x_last));
  CheckEq(KeptSet(bl), "user.a,user.b,user.c,user.x(chain)", "(b) X last: the same entries are kept");
  Check(bl.warnings.size() == 3 && bl.warnings[0] == "entry 1: id \"user.b\" is already used by entry 5" && bl.warnings[1] == "entry 2: id \"user.c\" is already used by entry 6" &&
            bl.warnings[2] == "entry 3: id \"user.a\" is already used by entry 4",
        "(b) and the same three are the duplicates: " + Joined(bl.warnings));

  // (e) The freed id: a chain with a shape error holds no id, so the page after it holds user.a, and a chain that names user.a is kept.
  CommandsResolved freed = Resolve(ListOf({"{\"id\": \"user.a\", \"title\": \"Bad\", \"steps\": []}", PageEntry("user.a"), ChainEntry("user.b", "user.a")}));
  CheckEq(KeptSet(freed), "user.a,user.b(chain)", "(e) a chain refused for its shape does not hold its id: the page holds it, and user.b is kept");
  Check(freed.warnings.size() == 1 && freed.warnings[0] == "entry 1: steps needs at least one step", "(e) and only the shape is said: " + Joined(freed.warnings));

  // (f) A chain, then two pages with its id: the first page holds the id; the chain is a duplicate of entry 2, and entry 3 is a duplicate of entry 2.
  CommandsResolved held = Resolve(ListOf({"{\"id\": \"user.a\", \"title\": \"Chain\", \"steps\": [\"split.create\"]}",
                                          "{\"id\": \"user.a\", \"title\": \"One\", \"url\": \"https://one.example\"}", "{\"id\": \"user.a\", \"title\": \"Two\", \"url\": \"https://two.example\"}"}));
  Check(held.entries.size() == 1 && held.entries[0].kind == CommandKind::kUrl && held.entries[0].title == "One", "(f) the first page holds the id");
  Check(held.warnings.size() == 2 && held.warnings[0] == "entry 1: id \"user.a\" is already used by entry 2" && held.warnings[1] == "entry 3: id \"user.a\" is already used by entry 2",
        "(f) the chain and the second page both name the holder: " + Joined(held.warnings));

  // A chain never depends on a chain, so a chain that names a chain is refused whatever that chain says, and the chain it names is not affected.
  CommandsResolved ring = Resolve(ListOf({ChainEntry("user.a", "user.b"), ChainEntry("user.b", "user.a")}));
  Check(ring.entries.empty() && ring.warnings.size() == 2 && ring.warnings[0] == "entry 1: step 1 names user.b, which is a steps entry; a step cannot run another steps entry" &&
            ring.warnings[1] == "entry 2: step 1 names user.a, which is a steps entry; a step cannot run another steps entry",
        "two chains that name each other are both refused: " + Joined(ring.warnings));
  CommandsResolved self = Resolve(ListOf({ChainEntry("user.a", "user.a"), ChainEntry("user.b", "user.c"), ChainEntry("user.c", "split.create")}));
  CheckEq(KeptSet(self), "user.c(chain)", "a chain that names itself or a chain is refused; the chain it names is kept");
  CommandsResolved bad_target = Resolve(ListOf({ChainEntry("user.a", "no.such"), ChainEntry("user.b", "user.a")}));
  Check(bad_target.entries.empty() && bad_target.warnings.size() == 2 && bad_target.warnings[0] == "entry 1: step 1 names no.such, which is not a command" &&
            bad_target.warnings[1] == "entry 2: step 1 names user.a, which is a steps entry; a step cannot run another steps entry",
        "a chain refused for its steps is still a steps entry to a step that names it: " + Joined(bad_target.warnings));
  // Among chains the first holds the id, kept or not; and a chain after a page that names it is not a duplicate of the page's chain, but of the page.
  CommandsResolved twins = Resolve(ListOf({ChainEntry("user.a", "split.create"), ChainEntry("user.a", "tab.close")}));
  Check(twins.entries.size() == 1 && twins.entries[0].steps[0].command == "split.create" && twins.warnings.size() == 1 && twins.warnings[0] == "entry 2: id \"user.a\" is already used by entry 1",
        "the first chain holds the id: " + Joined(twins.warnings));
  // A step names a page that is written later, and a page that is a run or an open entry.
  CommandsResolved late = Resolve(ListOf({ChainEntry("user.b", "user.a"), PageEntry("user.a"), ChainEntry("user.c", "user.a"),
                                          "{\"id\": \"user.o\", \"title\": \"O\", \"open\": \"https://e.com/o\"}", ChainEntry("user.d", "user.o"),
                                          "{\"id\": \"user.r\", \"title\": \"R\", \"run\": [\"/bin/echo\"]}", ChainEntry("user.e", "user.r")}));
  CheckEq(KeptSet(late), "user.b(chain),user.a,user.c(chain),user.o,user.d(chain),user.r,user.e(chain)", "a chain may name a page, an open or a run entry, written before or after it");
  Check(Resolve(ListOf({ChainEntry("user.b", "user.a"), PageEntry("user.a")})) == Resolve(ListOf({ChainEntry("user.b", "user.a"), PageEntry("user.a")})), "and the answer is the same every time");

  // The kept set does not depend on the order the entries are written in, when their ids are different and the limit is not reached: every order of these six.
  const std::vector<std::string> mixed = {PageEntry("user.a"), PageEntry("user.b"), ChainEntry("user.c", "user.a"), ChainEntry("user.d", "user.c"), ChainEntry("user.e", "user.b"),
                                         ChainEntry("user.f", "user.zz")};
  std::vector<size_t> order = {0, 1, 2, 3, 4, 5};
  std::string want;
  bool same_every_time = true;
  do {
    std::vector<std::string> shuffled;
    for (const size_t i : order) shuffled.push_back(mixed[i]);
    CommandsResolved r = Resolve(ListOf(shuffled));
    std::vector<std::string> ids;
    for (const CommandEntry& entry : r.entries) ids.push_back(entry.id);
    std::sort(ids.begin(), ids.end());
    std::string got;
    for (const std::string& id : ids) got += id + ",";
    if (want.empty()) want = got;
    same_every_time = same_every_time && got == want && r.warnings.size() == 2;
  } while (std::next_permutation(order.begin(), order.end()));
  Check(same_every_time && want == "user.a,user.b,user.c,user.e,", "720 orders of six entries keep the same set and say the same two things: " + want);
}

// How long a big file takes. The rule is one pass for each step, so a file of 1,800 entries and 36,000 steps is read in the time it takes to parse it.
void Speed() {
  g_section = "speed";
  const auto build = [](size_t pages_before, size_t chains, size_t steps) {
    std::string out = "{\"commands\": [";
    bool first = true;
    const auto add = [&](const std::string& entry) {
      out += (first ? "" : ",") + entry;
      first = false;
    };
    const auto page = [&](size_t i) { return "{\"id\": \"user.p" + std::to_string(i) + "\", \"title\": \"Page " + std::to_string(i) + "\", \"url\": \"https://e.com/" + std::to_string(i) + "\"}"; };
    for (size_t i = 0; i < pages_before; ++i) add(page(i));
    for (size_t c = 0; c < chains; ++c) {
      std::string list;
      for (size_t s = 0; s < steps; ++s) list += (s ? ", " : "") + std::string("\"user.p") + std::to_string((c + s) % 100) + "\"";
      add("{\"id\": \"user.c" + std::to_string(c) + "\", \"title\": \"Chain " + std::to_string(c) + "\", \"steps\": [" + list + "]}");
    }
    for (size_t i = pages_before; i < 201; ++i) add(page(i));
    return out + "]}";
  };
  // 201 pages and 1,600 chains of 20 steps: 100 pages first, so the first 100 chains are inside the limit and check all their steps; the rest of the file is read and left out.
  const std::string text = build(100, 1600, 20);
  const auto t0 = std::chrono::steady_clock::now();
  const Value parsed = ParseOrDie(text);
  const auto t1 = std::chrono::steady_clock::now();
  const CommandsOverlay overlay = OverlayCommandsChecked(Value(), parsed);
  const auto t1b = std::chrono::steady_clock::now();
  const CommandsResolved r = ResolveCommands(overlay.merged, SiteNormalizer(), &overlay.origins);
  const auto t2 = std::chrono::steady_clock::now();
  const auto ms = [](auto from, auto to) { return std::chrono::duration<double, std::milli>(to - from).count(); };
  std::printf("commands_map_test: %zu bytes, 201 pages and 1600 chains of 20 steps: parse %.1f ms, overlay %.1f ms, resolve %.1f ms\n", text.size(), ms(t0, t1), ms(t1, t1b), ms(t1b, t2));
  Check(text.size() > 400000 && text.size() < 520000, "the file is about half a megabyte: " + std::to_string(text.size()));
  Check(r.entries.size() == 200 && r.entries[99].id == "user.p99" && r.entries[100].id == "user.c0" && r.entries.back().id == "user.c99", "100 pages and the first 100 chains are kept: " + std::to_string(r.entries.size()));
  Check(r.warnings.size() == 1 && r.warnings[0] == "only the first 200 entries are used; the other 1601 are ignored", "and the limit is the one warning: " + Joined(r.warnings));
  Check(ms(t1, t2) < 1000.0, "overlay and resolve take well under a second: " + std::to_string(ms(t1, t2)) + " ms");
  // The same file with the chains first: the first 200 chains take every place, each one's first step names a page the limit leaves out, and every one is refused.
  const std::string chains_first = build(0, 1600, 20);
  const Value parsed_first = ParseOrDie(chains_first);
  const auto t3 = std::chrono::steady_clock::now();
  const CommandsResolved q = ResolveLayers(Value(), parsed_first);
  const auto t4 = std::chrono::steady_clock::now();
  std::printf("commands_map_test: the same with the chains first: resolve %.1f ms\n", ms(t3, t4));
  Check(q.entries.empty() && q.warnings.size() == kMaxCommandsWarnings && q.more_warnings == 181, "200 chains refused, 20 said and the rest counted, and the limit: " + std::to_string(q.more_warnings));
  Check(ms(t3, t4) < 1000.0, "…also well under a second: " + std::to_string(ms(t3, t4)) + " ms");
}

// A path in an argument is checked as a path, and the placeholders the argument may hold stay valid in it.
void PathArguments() {
  g_section = "path arguments";
  CommandContext known;
  known.check_places = true;
  known.home = "/Users/example";
  known.downloads = "/Users/example/Downloads";
  known.paths.push_back({"notes", "/Volumes/Work/Notes"});
  for (const char* path : {"/tmp/notes-{date}", "{downloads}/notes-{date}", "{path:notes}/notes-{date}", "~/notes-{date}", "{downloads}/{title}-{time}.md"}) {
    const std::string entry = std::string("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"") + path + "\"]}";
    CommandsResolved here = ResolveWith("{\"commands\": [" + entry + "]}", known);
    Check(here.entries.size() == 1 && here.warnings.empty() && !here.entries[0].inert, std::string("an argument ") + path + " is valid where the places are known: " + Joined(here.warnings));
    CommandsResolved unknown = One(entry);
    Check(unknown.entries.size() == 1 && unknown.warnings.empty(), std::string("and where they are not known: ") + path + ": " + Joined(unknown.warnings));
    const std::string step = std::string("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"run\": [\"/bin/echo\", \"") + path + "\"]}]}";
    CommandsResolved in_step = ResolveWith("{\"commands\": [" + step + "]}", known);
    Check(in_step.entries.size() == 1 && in_step.warnings.empty(), std::string("and in a run step: ") + path + ": " + Joined(in_step.warnings));
  }
  CommandsResolved local = ResolveWith("{\"commands\": [{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"/tmp/notes-{date}\"]}]}", known);
  Check(local.entries.size() == 1 && local.entries[0].local_only, "a full path with a placeholder is still local_only");
  // The structure of the path is still checked: a .. is refused with a placeholder in it too, and a place that is not at the start is refused.
  for (const char* path : {"/tmp/{date}/../x", "{downloads}/notes-{date}/../x", "{path:notes}/{date}/..", "~/{date}/../x"}) {
    const std::string entry = std::string("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"") + path + "\"]}";
    CommandsResolved r = ResolveWith("{\"commands\": [" + entry + "]}", known);
    Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0] == "entry 1: a path cannot contain ..", std::string("a .. is refused in ") + path + ": " + Joined(r.warnings));
  }
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"x/{downloads}\"]}", "entry 1: a place is only at the start of a path", "a place that is not at the start");
  // An open path takes places only: a date has no meaning in a file that is opened.
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"path\": \"{downloads}/notes-{date}\"}}", "entry 1: {date} is not a placeholder here", "an open path takes no date");

  // What the file says is checked as it is written, with a word in the place of each placeholder that is not a place. What a placeholder brings when the command runs can
  // undo that: an empty {title} turns `{downloads}/..{title}/x` into a real `..` and `{title}/notes` into `/notes`. Both are accepted here, and the runner checks each
  // argument again after filling (FillRunArguments, tested in "filling a run" below), before it starts a program.
  for (const char* written : {"{downloads}/..{title}/x", "{title}/notes"}) {
    const std::string entry = std::string("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"") + written + "\"]}";
    CommandsResolved r = ResolveWith("{\"commands\": [" + entry + "]}", known);
    Check(r.entries.size() == 1 && r.warnings.empty(), std::string("the file check keeps ") + written + ", which is fine as it is written: " + Joined(r.warnings));
  }
  Check(CheckFilledPathArgument("{downloads}/..{title}/x", "/Users/example/Downloads/../x", &known) == "a path cannot contain ..", "an empty {title} that makes a real ..: refused after filling");
  Check(CheckFilledPathArgument("{downloads}/..{title}/x", "/Users/example/Downloads/..a/x", &known).empty(), "…and a title that keeps it a name is fine");
  Check(!CheckFilledPathArgument("{title}/notes", "/notes", &known).empty(), "an empty {title} that makes `/notes`: an argument that was not written as a path became one");
  Check(CheckFilledPathArgument("{title}/notes", "My page/notes", &known).empty(), "…while a title that stays a name is fine");
  Check(!CheckFilledPathArgument("{title}", "/etc/passwd", &known).empty() && !CheckFilledPathArgument("{title}", "~/x", &known).empty(), "a title that is a full path, or ~/, is refused in an argument that is not written as a path");
  Check(CheckFilledPathArgument("{title}", "../x", &known).empty() && CheckFilledPathArgument("{query}", "a b", &known).empty(), "an ordinary argument that is not a path either way is left alone");
  Check(CheckFilledPathArgument("{downloads}/notes-{date}", "/Users/example/Downloads/notes-2026-12-15", &known).empty() &&
            CheckFilledPathArgument("{path:notes}/{date}.md", "/Volumes/Work/Notes/2026-12-15.md", &known).empty() && CheckFilledPathArgument("~/notes-{date}", "~/notes-2026-12-15", &known).empty() &&
            CheckFilledPathArgument("/tmp/{title}", "/tmp/page", &known).empty(),
        "a path that is still a path with no .. is fine, whichever way it starts");
  // A place the file check let through because it could not resolve it is refused once it must be run: nothing starts with a place left in it.
  Check(!CheckFilledPathArgument("{path:missing}/x", "{path:missing}/x", &known).empty(), "an unknown place that filling left as it was is refused");
  CommandContext no_folders;
  Check(!CheckFilledPathArgument("~/notes", "~/notes", &no_folders).empty() && !CheckFilledPathArgument("{downloads}/x", "{downloads}/x", &no_folders).empty(),
        "a ~/ or a folder word whose folder the runner did not give is refused");
  Check(CheckFilledPathArgument("~/notes", "~/notes", &known).empty() && CheckFilledPathArgument("{path:notes}/x", "{path:notes}/x", &known).empty(),
        "...and the same text is fine where the folder is known");
  // argv[0] is the program: scripts/<name> is a path there, as written or resolved, and a bare name is refused.
  CommandContext with_config = known;
  with_config.config_folder = "/tmp/example";
  Check(CheckFilledPathArgument("scripts/board", "/tmp/example/scripts/board", &with_config, ArgumentRole::kProgram).empty() &&
            CheckFilledPathArgument("scripts/board", "scripts/board", &with_config, ArgumentRole::kProgram).empty(),
        "a scripts/ program, resolved or as written, is fine as argv[0]");
  Check(!CheckFilledPathArgument("scripts/board", "/tmp/example/scripts/board", &with_config).empty(), "...while the same pair given as an ordinary argument is refused");
  Check(!CheckFilledPathArgument("gh", "gh", &with_config, ArgumentRole::kProgram).empty(), "a bare program is refused as argv[0]");
  Check(CheckFilledPathArgument("/usr/bin/env", "/usr/bin/env", &with_config, ArgumentRole::kProgram).empty() &&
            !CheckFilledPathArgument("{path:missing}/tool", "{path:missing}/tool", &with_config, ArgumentRole::kProgram).empty(),
        "a full-path program is fine; an unknown place as a program is refused");
  Check(CheckFilledPathArgument("{path:notes}/{title}", "/Volumes/Work/Notes/../x", &known) == "a path cannot contain .." && CheckFilledPathArgument("/tmp/{title}", "/tmp/../x", &known) == "a path cannot contain .." &&
            CheckFilledPathArgument("~/{title}", "~/../x", &known) == "a path cannot contain ..",
        "a .. that a placeholder brings is refused in a place, a full path and ~/");
  Check(CheckFilledPathArgument("/tmp/{title}", "/tmp/a\nb", &known) == "the path has a control character", "and so is a control character");
  CommandContext windows = known;
  windows.windows = true;
  Check(!CheckFilledPathArgument("{title}/notes", "C:\\notes", &windows).empty() && CheckFilledPathArgument("{title}/notes", "C:\\notes", &known).empty(),
        "on Windows a drive letter makes an argument a path, and elsewhere it does not");
  Check(!CheckFilledPathArgument("{selection}", "x", &known).empty(), "an argument as written that the file check would refuse is refused too");
}

// What the person wrote in a placeholder is shown as every warning shows it: no line break, no page of text.
void PlaceholderWarnings() {
  g_section = "placeholder warnings";
  const std::string name = "bad\\nname" + std::string(500, 'x');  // in the file's own escapes: a line break inside the braces
  const std::string shown = "bad name" + std::string(32, 'x') + "\xE2\x80\xA6";
  const std::string shown_place = "path:bad name" + std::string(27, 'x') + "\xE2\x80\xA6";
  const std::string okay = "{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"";
  Refused(okay + "{" + name + "}\"]}", "entry 1: {" + shown + "} is not a placeholder", "an argument with a name that is not a placeholder");
  Refused(okay + "{path:" + name + "}/x\"]}", "entry 1: {" + shown_place + "} is not a place name", "a place name in an argument");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"path\": \"{" + name + "}/x\"}}", "entry 1: {" + shown + "} is not a placeholder", "an open path with a name that is not a placeholder");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"path\": \"{path:" + name + "}/x\"}}", "entry 1: {" + shown_place + "} is not a place name", "an open path with a bad place name");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"run\": [\"/bin/echo\", \"{" + name + "}\"]}]}", "entry 1: step 1: {" + shown + "} is not a placeholder", "a run step");
  // The ordinary names read as they always have.
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"{selection}\"]}", "entry 1: {selection} is not a placeholder", "a name that is not a placeholder");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": {\"path\": \"{title}\"}}", "entry 1: {title} is not a placeholder here", "a placeholder an open path may not hold");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"{path:Finance}/x\"]}", "entry 1: {path:Finance} is not a place name", "a place name that is not a name");
}


// Filling a run (FillRunArguments): what the browser starts a program with. The check after filling is the 3.3 contract: a place that does not resolve, and a text that
// turns an argument into a path, refuse the run.
CommandContext RunContext() {
  CommandContext context;
  context.home = "/srv/home";
  context.downloads = "/srv/home/Downloads";
  context.documents = "/srv/home/Documents";
  context.desktop = "/srv/home/Desktop";
  context.config_folder = "/srv/home/.config/crescent";
  context.paths.push_back({"notes", "~/Documents/Notes"});
  context.paths.push_back({"tools", "/opt/tools"});
  return context;
}

RunTexts PageTexts() {
  RunTexts texts;
  texts.query = "what is a monad";
  texts.url = "https://example.com/a?b=1";
  texts.host = "example.com";
  texts.title = "My page";
  texts.space = "Work";
  texts.date = "2026-12-13";
  texts.time = "141502";
  return texts;
}

std::string Join(const std::vector<std::string>& parts) {
  std::string out;
  for (const std::string& part : parts) out += (out.empty() ? "" : "|") + part;
  return out;
}

void FillingARun() {
  g_section = "filling a run";
  const CommandContext context = RunContext();
  // Each element is one argument; a value is put in as it is, never split, never escaped.
  FilledRun run = FillRunArguments({"scripts/add-note", "{url}", "{title}", "{query}", "{host}-{space}", "{date}T{time}"}, PageTexts(), context);
  Check(run.ok && Join(run.argv) == "scripts/add-note|https://example.com/a?b=1|My page|what is a monad|example.com-Work|2026-12-13T141502", "every placeholder of 0.6 is filled: " + run.problem + Join(run.argv));
  RunTexts dashed = PageTexts();
  dashed.title = "--help; rm -rf /";
  run = FillRunArguments({"/bin/echo", "{title}"}, dashed, context);
  Check(run.ok && run.argv.size() == 2 && run.argv[1] == "--help; rm -rf /", "a title that looks like an option or a command stays one argument, unescaped: " + run.problem);
  RunTexts with_nul = PageTexts();
  with_nul.title = std::string("a\0b", 3);
  run = FillRunArguments({"/bin/echo", "{title}"}, with_nul, context);
  Check(run.ok && run.argv[1] == "a", "a value is cut at its first NUL");

  // The places: a {path:name}, a folder word and ~/ are put in as the full path (nothing after this would expand ~/); the program may be a place or scripts/<name>.
  run = FillRunArguments({"{path:tools}/run", "{path:notes}/{date}.md", "{downloads}/n-{time}", "~/x", "{documents}", "{desktop}/{title}", "{home}"}, PageTexts(), context);
  Check(run.ok && Join(run.argv) == "/opt/tools/run|/srv/home/Documents/Notes/2026-12-13.md|/srv/home/Downloads/n-141502|/srv/home/x|/srv/home/Documents|/srv/home/Desktop/My page|/srv/home",
        "the places are put in as full paths: " + run.problem + Join(run.argv));
  run = FillRunArguments({"~/bin/note", "~/notes-{date}.md", "~/", "a~/b", "--to=~/c"}, PageTexts(), context);
  Check(run.ok && Join(run.argv) == "/srv/home/bin/note|/srv/home/notes-2026-12-13.md|/srv/home|a~/b|--to=~/c",
        "an argument written with a leading ~/ is given as the full path that was checked, the program too; ~/ anywhere else is text: " + run.problem + Join(run.argv));
  // The size limit holds for the full path the program is given, not only for the text the file wrote.
  run = FillRunArguments({"/bin/echo", "~/" + std::string(crescent::config::kMaxTemplateArgBytes - 2, 'a')}, PageTexts(), context);
  Check(!run.ok && run.problem == "argument 1: an argument is longer than " + std::to_string(crescent::config::kMaxTemplateArgBytes) + " bytes",
        "a ~/ argument that grows past the limit as a full path is refused: " + run.problem);
  // A title is not a home path: only what the file writes with ~/ is.
  RunTexts tilde_title = PageTexts();
  tilde_title.title = "~/x";
  run = FillRunArguments({"/bin/echo", "{title}"}, tilde_title, context);
  Check(!run.ok, "a title that begins with ~/ is still refused in an argument that was not written as a path: " + run.problem);

  // The 3.3 contract: an empty {title} is a real value, and what it makes is checked again.
  RunTexts empty_title = PageTexts();
  empty_title.title = "";
  run = FillRunArguments({"/bin/echo", "{downloads}/..{title}/x"}, empty_title, context);
  Check(!run.ok && run.problem == "argument 1: a path cannot contain ..", "an empty {title} that turns {downloads}/..{title}/x into .. is refused: " + run.problem);
  run = FillRunArguments({"/bin/echo", "{title}/notes"}, empty_title, context);
  Check(!run.ok && run.problem.find("a placeholder made this argument a path") != std::string::npos, "an empty {title} that turns {title}/notes into /notes is refused: " + run.problem);
  run = FillRunArguments({"/bin/echo", "{downloads}/..{title}/x"}, PageTexts(), context);
  Check(run.ok, "a title that keeps it a name is fine: " + run.problem);
  RunTexts slash_title = PageTexts();
  slash_title.title = "/etc/passwd";
  run = FillRunArguments({"/bin/echo", "{title}"}, slash_title, context);
  Check(!run.ok && run.problem.find("made this argument a path") != std::string::npos, "a title that is a full path is refused in an argument that was not written as a path: " + run.problem);
  slash_title.title = "../up";
  run = FillRunArguments({"/bin/echo", "{path:notes}/{title}"}, slash_title, context);
  Check(!run.ok && run.problem == "argument 1: a path cannot contain ..", "a title with .. after a place is refused: " + run.problem);
  slash_title.title = "line\nbreak";
  run = FillRunArguments({"/bin/echo", "{downloads}/{title}"}, slash_title, context);
  Check(!run.ok && run.problem == "argument 1: the path has a control character", "a control character in a path is refused: " + run.problem);
  run = FillRunArguments({"/bin/echo", "{title}"}, slash_title, context);
  Check(run.ok, "...but not in an argument that is not a path");

  // A place that does not resolve refuses the run, and nothing is started with it left in.
  run = FillRunArguments({"/bin/echo", "{path:finance}/x"}, PageTexts(), context);
  Check(!run.ok && run.problem == "argument 1: choose a folder for `finance` on this computer", "an unknown {path:name}: " + run.problem);
  run = FillRunArguments({"{path:finance}/tool"}, PageTexts(), context);
  Check(!run.ok && run.problem.rfind("the program: ", 0) == 0, "an unknown place for the program: " + run.problem);
  CommandContext no_folders = context;
  no_folders.downloads.clear();
  no_folders.home.clear();
  run = FillRunArguments({"/bin/echo", "{downloads}/x"}, PageTexts(), no_folders);
  Check(!run.ok && run.problem == "argument 1: the folder this path starts with is not known on this computer", "a folder word this computer was not given: " + run.problem);
  run = FillRunArguments({"/bin/echo", "~/x"}, PageTexts(), no_folders);
  Check(!run.ok, "~/ with no home folder: " + run.problem);
  CommandContext bad_place = context;
  bad_place.paths.push_back({"broken", "relative/dir"});
  run = FillRunArguments({"/bin/echo", "{path:broken}/x"}, PageTexts(), bad_place);
  Check(!run.ok, "a place whose value does not resolve is refused: " + run.problem);

  // The program: a bare name is refused, scripts/<name> is fine when the config folder is known.
  run = FillRunArguments({"gh", "x"}, PageTexts(), context);
  Check(!run.ok && run.problem.rfind("the program: ", 0) == 0, "a bare program name is refused: " + run.problem);
  CommandContext no_config = context;
  no_config.config_folder.clear();
  run = FillRunArguments({"scripts/note"}, PageTexts(), no_config);
  Check(!run.ok, "scripts/<name> with no config folder is refused: " + run.problem);
  run = FillRunArguments({"scripts/note"}, PageTexts(), context);
  Check(run.ok && run.argv[0] == "scripts/note", "scripts/<name> is given as it is written: " + run.problem);

  // A placeholder the run was not given a text for refuses it: it is never left in an argument.
  RunTexts nothing;
  run = FillRunArguments({"/bin/echo", "{url}"}, nothing, context);
  Check(!run.ok && run.problem == "it needs the tab to show a web page" && run.argv.empty(), "no web page for {url}: " + run.problem);
  run = FillRunArguments({"/bin/echo", "{host}"}, nothing, context);
  Check(!run.ok && run.problem == "it needs the tab to show a web page", "no web page for {host}");
  run = FillRunArguments({"/bin/echo", "{query}"}, nothing, context);
  Check(!run.ok && run.problem == "it needs text after its alias", "no text for {query}: " + run.problem);
  run = FillRunArguments({"/bin/echo", "{title}"}, nothing, context);
  Check(!run.ok, "no tab for {title}");
  run = FillRunArguments({"/bin/echo", "{space}"}, nothing, context);
  Check(!run.ok, "no Space for {space}");
  run = FillRunArguments({"/bin/echo", "{date}"}, nothing, context);
  Check(!run.ok, "no date");
  run = FillRunArguments({"/bin/echo", "plain"}, nothing, context);
  Check(run.ok && Join(run.argv) == "/bin/echo|plain", "a run with no placeholder needs no text");

  // The limits: at most 32 arguments, each at most 4,096 bytes once filled.
  std::vector<std::string> many(33, "x");
  many[0] = "/bin/echo";
  run = FillRunArguments(many, PageTexts(), context);
  Check(!run.ok && run.problem.find("33 arguments") != std::string::npos, "33 arguments are refused: " + run.problem);
  many.resize(32);
  Check(FillRunArguments(many, PageTexts(), context).ok, "32 arguments are allowed");
  RunTexts long_title = PageTexts();
  long_title.title = std::string(4097, 't');
  run = FillRunArguments({"/bin/echo", "{title}"}, long_title, context);
  Check(!run.ok && run.problem.find("4096") != std::string::npos, "a filled argument over 4,096 bytes is refused: " + run.problem);
  long_title.title = std::string(4096, 't');
  Check(FillRunArguments({"/bin/echo", "{title}"}, long_title, context).ok, "4,096 bytes is allowed");
  Check(!FillRunArguments({}, PageTexts(), context).ok, "no program is refused");

  // A value that itself holds a placeholder or a brace is text, not scanned again.
  RunTexts braces = PageTexts();
  braces.title = "{url}{path:notes}{secret:X}";
  run = FillRunArguments({"/bin/echo", "{title}"}, braces, context);
  Check(run.ok && run.argv[1] == "{url}{path:notes}{secret:X}", "a value is not scanned again: " + run.problem);
  // Windows has its own paths: a drive and a slash is a path there, not on a computer that is not Windows.
  CommandContext windows = context;
  windows.windows = true;
  windows.home = "C:\\Users\\example";
  windows.config_folder = "C:\\Users\\example\\AppData\\Roaming\\crescent";
  run = FillRunArguments({"C:\\tools\\run.exe", "{title}"}, empty_title, windows);
  Check(run.ok, "on Windows an ordinary argument is fine: " + run.problem);
  empty_title.title = "C:\\x";
  run = FillRunArguments({"C:\\tools\\run.exe", "{title}"}, empty_title, windows);
  Check(!run.ok, "a title that is a drive path is refused on Windows: " + run.problem);
}

// An open path, and what an entry needs from this computer's places: the service reads commands.jsonc without them, so the browser asks now.
void OpenPathsAndPlaces() {
  g_section = "open paths and places";
  const CommandContext context = RunContext();
  FilledPath path = FillOpenPath("{path:notes}/today", context);
  Check(path.ok && path.path == "/srv/home/Documents/Notes/today", "a place and a sub folder: " + path.problem + path.path);
  path = FillOpenPath("~/Documents", context);
  Check(path.ok && path.path == "/srv/home/Documents", "~/ is the home folder: " + path.problem + path.path);
  path = FillOpenPath("{downloads}", context);
  Check(path.ok && path.path == "/srv/home/Downloads", "a folder word: " + path.problem + path.path);
  path = FillOpenPath("/Volumes/Work/Finance", context);
  Check(path.ok && path.path == "/Volumes/Work/Finance", "a full path is as it is: " + path.problem);
  path = FillOpenPath("{path:finance}", context);
  Check(!path.ok && path.problem == "choose a folder for `finance` on this computer", "a place this computer does not have: " + path.problem);
  CommandContext no_downloads = context;
  no_downloads.downloads.clear();
  path = FillOpenPath("{downloads}/x", no_downloads);
  Check(!path.ok, "a folder this computer was not given: " + path.problem);
  Check(!FillOpenPath("{title}", context).ok && !FillOpenPath("a/b", context).ok && !FillOpenPath("~/../x", context).ok, "a placeholder that is no place, a relative path and .. are refused");
  // A place whose own value has `..` in it (local/paths.toml is a file the person writes) does not get through after it is filled.
  CommandContext up = context;
  up.paths.emplace_back("up", "/srv/home/Documents/../Secret");
  path = FillOpenPath("{path:up}/x", up);
  Check(!path.ok && path.path.empty(), "a place with .. in its value is refused when it is filled: " + path.problem + path.path);
  up.paths.emplace_back("bell", "/srv/home/Documents/a\ab");
  path = FillOpenPath("{path:bell}/x", up);
  Check(!path.ok && path.path.empty(), "a place with a control character in its value is refused when it is filled: " + path.problem + path.path);

  CommandsResolved r = Resolve(R"({"commands": [
    {"id": "user.finance", "title": "Finance", "open": {"path": "{path:finance}"}},
    {"id": "user.notes", "title": "Notes", "open": {"path": "{path:notes}"}},
    {"id": "user.page", "title": "Page", "open": "https://e.com"},
    {"id": "user.note", "title": "Note", "run": ["{path:tools}/note", "{path:finance}/x"]},
    {"id": "user.note_ok", "title": "Note ok", "run": ["{path:tools}/note", "{path:notes}/x"]},
    {"id": "user.chain", "title": "Chain", "steps": ["split.create", {"open": {"path": "{path:finance}"}}]},
    {"id": "user.chain_run", "title": "Chain run", "steps": [{"run": ["{path:tools}/note", "{path:finance}/x"]}]},
    {"id": "user.chain_named", "title": "Chain named", "steps": ["user.finance"]},
    {"id": "user.chain_fine", "title": "Chain fine", "steps": ["split.create", "user.notes", {"run": ["/bin/echo"]}]}
  ]})");
  Check(r.entries.size() == 9, "nine entries read: " + Joined(r.warnings));
  const auto problem = [&](const char* id) {
    for (const CommandEntry& entry : r.entries) {
      if (entry.id == id) return CommandPlaceProblem(entry, r.entries, context);
    }
    return std::string("missing");
  };
  Check(r.entries[0].inert, "the service's flag only says that the entry names a place");
  CheckEq(problem("user.finance"), "choose a folder for `finance` on this computer", "an open path with an unknown place");
  CheckEq(problem("user.notes"), "", "an open path with a place this computer has");
  CheckEq(problem("user.page"), "", "a page names no place");
  CheckEq(problem("user.note"), "choose a folder for `finance` on this computer", "a run with an unknown place in an argument, said without the argument's number");
  CheckEq(problem("user.note_ok"), "", "a run whose places are there");
  CheckEq(problem("user.chain"), "choose a folder for `finance` on this computer", "a chain's open step");
  CheckEq(problem("user.chain_run"), "choose a folder for `finance` on this computer", "a chain's run step");
  CheckEq(problem("user.chain_named"), "choose a folder for `finance` on this computer", "a chain's step that names an entry with an unknown place");
  CheckEq(problem("user.chain_fine"), "", "a chain whose places are all there");
  CommandContext no_places = context;
  no_places.paths.clear();
  CheckEq(CommandPlaceProblem(r.entries[1], r.entries, no_places), "choose a folder for `notes` on this computer", "the same entry with no local/paths.toml");

  // Which entries start a program.
  const auto runs = [&](const char* id) {
    for (const CommandEntry& entry : r.entries) {
      if (entry.id == id) return CommandRunsProgram(entry, r.entries);
    }
    return false;
  };
  Check(runs("user.note") && runs("user.chain_run") && runs("user.chain_fine"), "a run, a chain with a run step and a chain with a run step after others start a program");
  Check(!runs("user.page") && !runs("user.finance") && !runs("user.chain") && !runs("user.chain_named"), "a page, an open path and chains of commands and opens do not");
  CommandsResolved named = Resolve(R"({"commands": [
    {"id": "user.note", "title": "Note", "run": ["/bin/echo"]},
    {"id": "user.chain", "title": "Chain", "steps": ["user.note"]}
  ]})");
  Check(named.entries.size() == 2 && CommandRunsProgram(named.entries[1], named.entries), "a chain that names a run entry starts a program");
}

// What a private or guest window does not offer (0.7): an entry that would hand the page's address, host or title to a program. An open of a page does not.
void PrivateWindow() {
  g_section = "private window";
  CommandsResolved r = Resolve(R"({"commands": [
    {"id": "user.page", "title": "Page", "url": "https://e.com/{url}", "aliases": ["p"]},
    {"id": "user.note", "title": "Note", "run": ["/bin/echo", "{title}"]},
    {"id": "user.host", "title": "Host", "run": ["/bin/echo", "{host}"]},
    {"id": "user.plain", "title": "Plain", "run": ["/bin/echo", "{date}"]},
    {"id": "user.q", "title": "Q", "run": ["/bin/echo", "{query}"], "aliases": ["q"]},
    {"id": "user.open_url", "title": "Open url", "open": "https://e.com/{url}"},
    {"id": "user.open_title", "title": "Open title", "open": "https://e.com/{title}"},
    {"id": "user.open_plain", "title": "Open plain", "open": {"url": "https://e.com", "in": "split"}},
    {"id": "user.chain_plain", "title": "Plain chain", "steps": ["split.create", {"open": "https://e.com"}, {"run": ["/bin/echo", "{date}"]}]},
    {"id": "user.chain_step", "title": "Chain with a step", "steps": ["split.create", {"run": ["/bin/echo", "{url}"]}]},
    {"id": "user.chain_open", "title": "Chain with an open", "steps": [{"open": "https://e.com/{title}"}]},
    {"id": "user.chain_names", "title": "Chain that names one", "steps": ["user.note"]},
    {"id": "user.chain_names_page", "title": "Chain that names a page", "steps": ["user.page", "user.plain"]},
    {"id": "user.chain_names_open", "title": "Chain that names an open", "steps": ["user.open_url", "user.open_title"]},
    {"id": "user.chain_open_then_run", "title": "Chain that opens, then runs", "steps": [{"open": "https://e.com/{url}"}, {"run": ["/bin/echo", "{date}"]}]},
    {"id": "user.chain_run_title", "title": "Chain with a titled run", "steps": [{"open": "https://e.com"}, {"run": ["/bin/echo", "x-{title}"]}]},
    {"id": "user.chain_run_host", "title": "Chain with a host run", "steps": [{"run": ["/bin/echo", "{host}"], "wait": false}]}
  ]})");
  Check(r.entries.size() == 17, "all seventeen entries read: " + Joined(r.warnings));
  const auto uses = [&](const char* id) {
    for (const CommandEntry& entry : r.entries) {
      if (entry.id == id) return CommandGivesPageTextToProgram(entry, r.entries);
    }
    Check(false, std::string("no entry ") + id);
    return false;
  };
  Check(!uses("user.page"), "a url entry works in a private window, {url} or not");
  Check(uses("user.note") && uses("user.host"), "a run with {title} or {host} is not offered");
  Check(!uses("user.plain") && !uses("user.q"), "a run with only {date} or {query} is");
  Check(!uses("user.open_url") && !uses("user.open_title"), "an open with {url} or {title} opens a page in that window, and is offered");
  Check(!uses("user.open_plain"), "an open with a place and no page text is");
  Check(!uses("user.chain_plain"), "a chain of commands, a plain open and a plain run is");
  Check(uses("user.chain_step"), "a chain with a run step that uses {url} is not offered");
  Check(!uses("user.chain_open"), "a chain whose open step uses {title} is offered");
  Check(!uses("user.chain_names_open"), "so is a chain that names opens that use the page");
  Check(!uses("user.chain_open_then_run"), "so is one whose open step uses {url} beside a run step that uses none of it");
  Check(uses("user.chain_run_title") && uses("user.chain_run_host"), "a run step with {title} or {host} is refused, after an open or not waited for");
  Check(uses("user.chain_names"), "a chain that names a run that uses the page is not offered");
  Check(!uses("user.chain_names_page"), "a chain that names a url entry and a plain run is");
  CommandEntry stranger;
  stranger.kind = CommandKind::kSteps;
  CommandStep step;
  step.command = "user.missing";
  stranger.steps.push_back(step);
  Check(!CommandGivesPageTextToProgram(stranger, r.entries), "a step that names nothing adds nothing");
}

// A provider entry: its object, then the other keys (each with its comma first). The default alias is "j".
const char kProviderRun[] = "{\"run\": [\"/bin/echo\", \"{query}\"]}";
std::string ProviderJson(const std::string& provider = kProviderRun, const std::string& rest = ", \"aliases\": [\"j\"]", const std::string& id = "user.a") {
  return "{\"id\": \"" + id + "\", \"title\": \"T\"" + rest + ", \"provider\": " + provider + "}";
}

void Providers() {
  g_section = "providers";
  // The design's own example, and what a bare provider holds.
  CommandsResolved jira = Resolve(R"({"commands": [{ "id": "user.jira", "title": "Jira", "aliases": ["jira"],
    "provider": { "run": ["/usr/local/bin/jira-search", "{query}"], "min_chars": 2, "timeout_ms": 1500, "cache_seconds": 60, "max_rows": 8 },
    "open": "https://acme.atlassian.net/browse/{value}" }]})");
  Check(jira.entries.size() == 1 && jira.warnings.empty(), "the design's example is good: " + Joined(jira.warnings));
  if (jira.entries.size() == 1) {
    const CommandEntry& entry = jira.entries[0];
    Check(entry.kind == CommandKind::kProvider && entry.provider.action == ProviderAction::kOpen && entry.open.url == "https://acme.atlassian.net/browse/{value}" && entry.url.empty(),
          "a provider with an open: Return opens it, and the browser's page field stays empty");
    Check(entry.provider.argv == std::vector<std::string>({"/usr/local/bin/jira-search", "{query}"}) && entry.provider.min_chars == 2 && entry.provider.timeout_ms == 1500 &&
              entry.provider.cache_seconds == 60 && entry.provider.max_rows == 8,
          "the object's program and four numbers");
    Check(entry.uses_query && !entry.uses_page && !entry.uses_title && entry.local_only && !entry.inert && entry.aliases == std::vector<std::string>({"jira"}), "it uses {query}, is local_only for its full path");
    Check(!CommandRunsFromKey(entry), "no key or menu row runs a provider");
  }
  CommandsResolved bare = One(ProviderJson());
  Check(bare.entries.size() == 1 && bare.warnings.empty(), "a provider with only a run and an alias is good: " + Joined(bare.warnings));
  if (bare.entries.size() == 1) {
    const ProviderSpec& spec = bare.entries[0].provider;
    Check(spec.min_chars == 1 && spec.timeout_ms == 2000 && spec.cache_seconds == 30 && spec.max_rows == 6 && spec.action == ProviderAction::kOpenAddress, "the defaults: 1, 2,000, 30, 6 and the row's address");
    Check(bare.entries[0].open.url.empty() && bare.entries[0].steps.empty() && bare.entries[0].argv.empty() && bare.entries[0].timeout_s == 0, "and no Return action of its own");
  }
  // Every other kind keeps its provider empty and its kind.
  CommandsResolved others = Resolve(R"({"commands": [{"id": "user.p", "title": "P", "url": "https://e.com"}, {"id": "user.o", "title": "O", "open": "https://e.com"}]})");
  Check(others.entries.size() == 2 && others.entries[0].kind == CommandKind::kUrl && others.entries[1].kind == CommandKind::kOpen && others.entries[0].provider == ProviderSpec() &&
            others.entries[1].provider == ProviderSpec(),
        "an entry that is not a provider has an empty provider");

  // What Return does with a row: nothing written, open, run or steps; at most one.
  CommandsResolved open_in = One(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": {\"url\": \"https://e.com/{value}?q={query}&l={label}\", \"in\": \"split\", \"space\": \"Work\"}"));
  Check(open_in.entries.size() == 1 && open_in.warnings.empty() && open_in.entries[0].open.in == OpenIn::kSplit && open_in.entries[0].open.space == "Work" && open_in.entries[0].provider.action == ProviderAction::kOpen,
        "an open may be an object with a place, and use {value}, {query} and {label}: " + Joined(open_in.warnings));
  CommandsResolved run_ret = One(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"/bin/echo\", \"{value}\", \"{label}\", \"{query}\"], \"timeout\": 10, \"notify\": \"always\""));
  Check(run_ret.entries.size() == 1 && run_ret.warnings.empty() && run_ret.entries[0].provider.action == ProviderAction::kRun && run_ret.entries[0].argv.size() == 4 && run_ret.entries[0].timeout_s == 10 &&
            run_ret.entries[0].notify == CommandNotify::kAlways && run_ret.entries[0].provider.argv.size() == 2,
        "a run Return action is the entry's own argv, with its timeout and notify, and the provider's program stays its own: " + Joined(run_ret.warnings));
  CommandsResolved steps_ret = One(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"steps\": [\"split.create\", {\"open\": \"https://e.com/{value}\"}, {\"run\": [\"/bin/echo\", \"{label}\"], \"wait\": false}, {\"wait_ms\": 100}], \"notify\": \"never\""));
  Check(steps_ret.entries.size() == 1 && steps_ret.warnings.empty() && steps_ret.entries[0].provider.action == ProviderAction::kSteps && steps_ret.entries[0].steps.size() == 4 &&
            steps_ret.entries[0].notify == CommandNotify::kNever,
        "steps may use {value} and {label} in an open and a run step: " + Joined(steps_ret.warnings));
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://e.com\", \"run\": [\"/bin/echo\"]"), "entry 1: has open and run; a provider takes at most one of open, steps and run", "open and run");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://e.com\", \"steps\": [\"split.create\"], \"run\": [\"/bin/echo\"]"),
          "entry 1: has open, steps and run; a provider takes at most one of open, steps and run", "all three");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"url\": \"https://e.com\""), "entry 1: a provider has no url; write the page as open, or leave it out to open the row's address", "url with a provider");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"url\": \"https://e.com\", \"open\": \"https://e.com\""), "entry 1: a provider has no url; write the page as open, or leave it out to open the row's address",
          "url and open with a provider: url is what is said");
  // Without a provider the old rule is the one that is said.
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": \"https://e.com\", \"run\": [\"/bin/echo\"]}", "entry 1: has open and run; write exactly one of url, open, steps and run", "no provider: exactly one");
  Refused("{\"id\": \"user.a\", \"title\": \"T\"}", "entry 1: needs one of url, open, steps or run", "no provider and nothing: one is needed");

  // An alias is required.
  Refused(ProviderJson(kProviderRun, ""), "entry 1: a provider needs an alias; add one (\"aliases\": [\"jira\"]), then type it, a space and what to search for", "no alias");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": []"), "entry 1: a provider needs an alias; add one (\"aliases\": [\"jira\"]), then type it, a space and what to search for", "an empty alias list");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\"]}", ""), "entry 1: a provider needs an alias; add one (\"aliases\": [\"jira\"]), then type it, a space and what to search for",
          "no alias, and the program does not use {query} either");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"@j\"]"), "entry 1: alias \"@j\" can't start with @: the command bar keeps those for its own scopes (@spaces, @actions, @tabs, ...); write it without the @", "an @ alias");
  CommandsResolved three = One(ProviderJson(kProviderRun, ", \"aliases\": [\"j\", \"jira\", \"issues\"]"));
  Check(three.entries.size() == 1 && three.entries[0].aliases.size() == 3, "three aliases");
  CommandsResolved no_query = One(ProviderJson("{\"run\": [\"/bin/echo\"]}"));
  Check(no_query.entries.size() == 1 && no_query.warnings.empty() && !no_query.entries[0].uses_query, "a program that does not use {query} is allowed, and the entry does not use it");
  CommandsResolved ret_query = One(ProviderJson("{\"run\": [\"/bin/echo\"]}", ", \"aliases\": [\"j\"], \"open\": \"https://e.com/?q={query}\""));
  Check(ret_query.entries.size() == 1 && ret_query.entries[0].uses_query, "{query} in what Return opens counts");
  // The sites rule is still the entry's own.
  CommandsResolved sites = One(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"sites\": [\"example.com\"]"));
  Check(sites.entries.size() == 1 && sites.entries[0].sites == std::vector<std::string>({"example.com"}), "sites still work");

  // The object.
  const std::string use = "use run, min_chars, timeout_ms, cache_seconds and max_rows";
  Refused(ProviderJson("[\"/bin/echo\"]"), "entry 1: provider must be an object, such as { \"run\": [\"scripts/jira-search\", \"{query}\"] }", "an array");
  Refused(ProviderJson("\"/bin/echo\""), "entry 1: provider must be an object, such as { \"run\": [\"scripts/jira-search\", \"{query}\"] }", "a string");
  Refused(ProviderJson("5"), "entry 1: provider must be an object, such as { \"run\": [\"scripts/jira-search\", \"{query}\"] }", "a number");
  Refused(ProviderJson("{}"), "entry 1: provider needs run, the program that prints the rows, such as [\"scripts/jira-search\", \"{query}\"]", "an empty object");
  Refused(ProviderJson("{\"min_chars\": 2}"), "entry 1: provider needs run, the program that prints the rows, such as [\"scripts/jira-search\", \"{query}\"]", "no run");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\"], \"colour\": 1}"), "entry 1: provider has unknown key \"colour\"; " + use, "an unknown key");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\"], \"timeout\": 1}"), "entry 1: provider has unknown key \"timeout\"; " + use, "timeout is not a provider key");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\"], \"max_row\": 1}"), "entry 1: provider has unknown key \"max_row\"; " + use, "a misspelled key");
  Refused(ProviderJson("{\"run\": \"/bin/echo\"}"), "entry 1: provider.run must be a list of arguments in quotes, such as [\"scripts/jira-search\", \"{query}\"]", "run is a string");
  Refused(ProviderJson("{\"run\": []}"), "entry 1: provider.run needs a program", "run is empty");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", 5]}"), "entry 1: provider.run must be a list of arguments in quotes", "run holds a number");
  // Null is not written.
  CommandsResolved null_provider = One("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com\", \"provider\": null}");
  Check(null_provider.entries.size() == 1 && null_provider.entries[0].kind == CommandKind::kUrl && null_provider.warnings.empty(), "a null provider counts as not written");

  // The four numbers: the end of each range, one past it, and a value that is not a whole number.
  const auto read = [&](const std::string& key, const std::string& value) { return One(ProviderJson("{\"run\": [\"/bin/echo\"], \"" + key + "\": " + value + "}")); };
  const auto spec_of = [&](const std::string& key, const std::string& value, int ProviderSpec::*field) {
    CommandsResolved r = read(key, value);
    return r.entries.size() == 1 ? r.entries[0].provider.*field : -1;
  };
  Check(spec_of("min_chars", "0", &ProviderSpec::min_chars) == 0 && spec_of("min_chars", "20", &ProviderSpec::min_chars) == 20, "min_chars 0 and 20");
  Check(spec_of("timeout_ms", "200", &ProviderSpec::timeout_ms) == 200 && spec_of("timeout_ms", "10000", &ProviderSpec::timeout_ms) == 10000, "timeout_ms 200 and 10,000");
  Check(spec_of("cache_seconds", "0", &ProviderSpec::cache_seconds) == 0 && spec_of("cache_seconds", "3600", &ProviderSpec::cache_seconds) == 3600, "cache_seconds 0 and 3,600");
  Check(spec_of("max_rows", "1", &ProviderSpec::max_rows) == 1 && spec_of("max_rows", "20", &ProviderSpec::max_rows) == 20, "max_rows 1 and 20");
  const struct {
    const char* key;
    const char* range;
    const char* low;
    const char* high;
  } ranges[] = {{"min_chars", "from 0 to 20", "-1", "21"},
                {"timeout_ms", "from 200 to 10000", "199", "10001"},
                {"cache_seconds", "from 0 to 3600", "-1", "3601"},
                {"max_rows", "from 1 to 20", "0", "21"}};
  for (const auto& range : ranges) {
    const std::string want = std::string("entry 1: provider.") + range.key + " must be a whole number " + range.range;
    for (const char* bad : {range.low, range.high, "1.5", "\"3\"", "true", "null"}) {
      CommandsResolved r = read(range.key, bad);
      // A null counts as not written: the default stands and the entry is good.
      if (std::string(bad) == "null") {
        Check(r.entries.size() == 1 && r.warnings.empty(), std::string(range.key) + " null is not written");
        continue;
      }
      Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0] == want, std::string(range.key) + " " + bad + ": " + Joined(r.warnings));
    }
  }

  // provider.run: {query} and nothing else but a leading place.
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{url}\"]}"), "entry 1: provider.run may use {query} only; {url} is not a placeholder here", "{url}");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{host}\"]}"), "entry 1: provider.run may use {query} only; {host} is not a placeholder here", "{host}");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{title}\"]}"), "entry 1: provider.run may use {query} only; {title} is not a placeholder here", "{title}");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{value}\"]}"), "entry 1: provider.run may use {query} only; {value} is not a placeholder here", "{value}");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{label}\"]}"), "entry 1: provider.run may use {query} only; {label} is not a placeholder here", "{label}");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{date}\"]}"), "entry 1: provider.run may use {query} only; {date} is not a placeholder here", "{date}");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{space}\"]}"), "entry 1: provider.run may use {query} only; {space} is not a placeholder here", "{space}");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{downloads}/x\"]}"), "entry 1: provider.run may use {query} only; {downloads} is not a placeholder here", "a folder word");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{path:notes}/x\"]}"), "entry 1: provider.run may use {query} only; {path:notes} is not a placeholder here", "a place after the program");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{selection}\"]}"), "entry 1: {selection} is not a placeholder", "a name that is not a placeholder");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{secret:TOKEN}\"]}"), std::string("entry 1: ") + kSecretTemplateMessage, "a secret");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"{query\"]}"), "entry 1: a { with no } after it", "an unclosed brace");
  Refused(ProviderJson("{\"run\": [\"{query}\"]}"), std::string("entry 1: ") + kArgv0PlaceholderMessage, "{query} as the program");
  Refused(ProviderJson("{\"run\": [\"gh\", \"{query}\"]}"), "entry 1: write the full path, or name it in local/paths.toml", "a bare program");
  Refused(ProviderJson("{\"run\": [\"/bin/../bin/echo\"]}"), "entry 1: a path cannot contain ..", "a .. in the program");
  Refused(ProviderJson("{\"run\": [\"/bin/echo\", \"/tmp/../x\"]}"), "entry 1: a path cannot contain ..", "a .. in an argument that is a path");
  std::string many_args = "{\"run\": [\"/bin/echo\"";
  for (int i = 0; i < 31; ++i) many_args += ", \"a\"";
  Check(One(ProviderJson(many_args + "]}")).entries.size() == 1, "32 arguments");
  Refused(ProviderJson(many_args + ", \"a\"]}"), "entry 1: has 33 arguments; at most 32 are allowed", "33 arguments");
  CommandsResolved scripts = One(ProviderJson("{\"run\": [\"scripts/jira-search\", \"{query}\", \"--limit=5\", \"x{query}y\"]}"));
  Check(scripts.entries.size() == 1 && scripts.warnings.empty() && !scripts.entries[0].inert && scripts.entries[0].uses_query, "scripts/<name> and several uses of {query}: " + Joined(scripts.warnings));
  CommandsResolved leading = One(ProviderJson("{\"run\": [\"{path:finance}/jira-search\", \"{query}\"]}"));
  Check(leading.entries.size() == 1 && leading.warnings.empty() && leading.entries[0].inert && leading.entries[0].inert_code == kInertNoPath &&
            leading.entries[0].status == "choose a folder for `finance` on this computer",
        "a leading {path:name} that this computer does not have waits, with no warning until the places are checked");
  CommandContext places;
  places.check_places = true;
  places.paths.push_back({"tools", "/opt/tools"});
  CommandsResolved known = ResolveWith("{\"commands\": [" + ProviderJson("{\"run\": [\"{path:tools}/jira-search\", \"{query}\"]}") + "]}", places);
  Check(known.entries.size() == 1 && known.warnings.empty() && !known.entries[0].inert && !known.entries[0].local_only, "a place this computer has is fine");
  CommandsResolved missing = ResolveWith("{\"commands\": [" + ProviderJson("{\"run\": [\"{path:finance}/jira-search\", \"{query}\"]}") + "]}", places);
  Check(missing.entries.size() == 1 && missing.entries[0].inert && missing.warnings.size() == 1 && missing.warnings[0] == "entry 1: choose a folder for `finance` on this computer",
        "and one it does not have is a warning when the places are checked, and the entry stays: " + Joined(missing.warnings));
  CommandsResolved home = One(ProviderJson("{\"run\": [\"/bin/echo\", \"~/notes\"]}"));
  Check(home.entries.size() == 1 && home.warnings.empty(), "a ~/ argument is still a path that is checked");
  CommandsResolved absolute = One(ProviderJson("{\"run\": [\"/bin/echo\", \"/tmp/x\"]}"));
  Check(absolute.entries.size() == 1 && absolute.entries[0].local_only, "a full path is local_only");

  // What Return opens or runs works from the row, never from the page.
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://e.com/{url}\""), "entry 1: open has {url}, which isn't a placeholder; use {query}, {value} or {label}", "{url} in an open");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://e.com/{host}\""), "entry 1: open has {host}, which isn't a placeholder; use {query}, {value} or {label}", "{host} in an open");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://e.com/{title}\""), "entry 1: open has {title}, which isn't a placeholder; use {query}, {value} or {label}", "{title} in an open");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": {\"url\": \"https://e.com/{url}\"}"), "entry 1: open has {url}, which isn't a placeholder; use {query}, {value} or {label}", "{url} in an open object");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://{value}.example.com/\""), "entry 1: a placeholder can't be part of the site name; write it after the first /", "{value} in the site");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://e.com/{value\""), "entry 1: open has a { with no } after it; placeholders are {query}, {value} and {label}", "an unclosed brace in an open");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"ftp://e.com/{value}\""), "entry 1: open must start with https:// or http://", "a scheme");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"{value}\""), "entry 1: open must start with https:// or http://", "a value as the whole address");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://user@e.com/{value}\""), "entry 1: open can't hold a user name or password", "a login");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"/bin/echo\", \"{url}\"]"), "entry 1: {url} is not a placeholder here", "{url} in a run");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"/bin/echo\", \"{title}\"]"), "entry 1: {title} is not a placeholder here", "{title} in a run");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"/bin/echo\", \"{date}\"]"), "entry 1: {date} is not a placeholder here", "{date} in a run");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"{value}\"]"), std::string("entry 1: ") + kArgv0PlaceholderMessage, "{value} as the program");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"gh\", \"{value}\"]"), "entry 1: write the full path, or name it in local/paths.toml", "a bare program in a run");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"steps\": [{\"open\": \"https://e.com/{url}\"}]"), "entry 1: step 1: open has {url}, which isn't a placeholder; use {query}, {value} or {label}", "{url} in an open step");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"steps\": [{\"run\": [\"/bin/echo\", \"{title}\"]}]"), "entry 1: step 1: {title} is not a placeholder here", "{title} in a run step");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"steps\": []"), "entry 1: steps needs at least one step", "no steps");
  Check(One(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"steps\": [{\"mode\": \"focus\"}]")).entries.size() == 1, "a mode step in a provider's Return steps");
  // A place may start a run's argument here as it may in a run entry, and the shape is checked.
  CommandsResolved place_arg = One(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"/bin/echo\", \"{downloads}/{value}.md\"]"));
  Check(place_arg.entries.size() == 1 && place_arg.warnings.empty(), "a place at the start of a run's argument with a {value} after it: " + Joined(place_arg.warnings));
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"/bin/echo\", \"{downloads}/../{value}\"]"), "entry 1: a path cannot contain ..", "a .. after a place");
  // The row's placeholders are for a provider's Return action only.
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"url\": \"https://e.com/{value}\"}", "entry 1: url has {value}, which isn't a placeholder; use {query}, {url} or {host}", "{value} in a url entry");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"open\": \"https://e.com/{value}\"}", "entry 1: open has {value}, which isn't a placeholder; use {query}, {url}, {host} or {title}", "{value} in an open entry");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"{value}\"]}", "entry 1: {value} is not a placeholder here", "{value} in a run entry");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"run\": [\"/bin/echo\", \"{label}\"]}", "entry 1: {label} is not a placeholder here", "{label} in a run entry");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"open\": \"https://e.com/{value}\"}]}", "entry 1: step 1: open has {value}, which isn't a placeholder; use {query}, {url}, {host} or {title}",
          "{value} in a chain's open step");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"steps\": [{\"run\": [\"/bin/echo\", \"{value}\"]}]}", "entry 1: step 1: {value} is not a placeholder here", "{value} in a chain's run step");
  // ...and the page's placeholders stay as they were for the entries that have them.
  CommandsResolved page = Resolve(R"({"commands": [
    {"id": "user.u", "title": "U", "aliases": ["u"], "url": "https://e.com/{query}/{url}/{host}"},
    {"id": "user.o", "title": "O", "aliases": ["o"], "open": "https://e.com/{query}/{url}/{host}/{title}"},
    {"id": "user.r", "title": "R", "run": ["/bin/echo", "{url}", "{host}", "{title}", "{space}", "{date}", "{time}", "{query}"], "aliases": ["r"]},
    {"id": "user.c", "title": "C", "steps": [{"open": "https://e.com/{title}"}, {"run": ["/bin/echo", "{url}"]}]}
  ]})");
  Check(page.entries.size() == 4 && page.warnings.empty(), "the page's placeholders are as they were: " + Joined(page.warnings));

  // timeout and notify are for the run or the steps that Return does.
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"timeout\": 10"), "entry 1: timeout is for the run that Return does; the provider's own limit is provider.timeout_ms", "timeout with no run");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"open\": \"https://e.com/{value}\", \"timeout\": 10"), "entry 1: timeout is for the run that Return does; the provider's own limit is provider.timeout_ms",
          "timeout with an open");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"notify\": \"always\""), "entry 1: notify is for the run or steps that Return does; this provider has neither", "notify with no run or steps");
  Refused(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"/bin/echo\"], \"timeout\": 301"), "entry 1: timeout must be from 1 to 300 seconds", "the run's timeout keeps its range");
  CommandsResolved timed = One(ProviderJson(kProviderRun, ", \"aliases\": [\"j\"], \"run\": [\"/bin/echo\"], \"timeout\": 300, \"notify\": \"never\""));
  Check(timed.entries.size() == 1 && timed.entries[0].timeout_s == 300 && timed.entries[0].provider.timeout_ms == 2000, "a run's timeout does not touch the provider's");

  // A program that does not run here: the Windows sentence, and the entry is inert.
  CommandContext windows;
  windows.check_places = true;
  windows.windows = true;
  CommandsResolved on_windows = ResolveWith("{\"commands\": [" + ProviderJson("{\"run\": [\"C:\\\\Tools\\\\jira.exe\", \"{query}\"]}") + "]}", windows);
  Check(on_windows.entries.size() == 1 && on_windows.entries[0].inert && on_windows.entries[0].inert_code == kInertNotRun && on_windows.warnings.size() == 1 &&
            on_windows.warnings[0] == "entry 1: programs run on macOS and Linux for now",
        "on Windows a provider loads, is inert and says so: " + Joined(on_windows.warnings));
  CommandsResolved elsewhere = ResolveWith("{\"commands\": [" + ProviderJson() + "]}", places);
  Check(elsewhere.entries.size() == 1 && !elsewhere.entries[0].inert && elsewhere.warnings.empty(), "...and elsewhere it is not");

  // Keys: the browser does not run a provider, so no key binds it (ResolveKeybindings says "is an entry this version does not run from a key").
  const CommandKeyIds ids = KeyIdsOf(jira.entries);
  Check(ids.runs.empty() && ids.waits == std::vector<std::string>({"user.jira"}), "a key may name a provider and runs nothing");
}

// How providers are kept among the other entries (the rules of commands_map.h): they hold their id like a page, and a step may not name one.
void ProviderKeeping() {
  g_section = "provider keeping";
  const std::string provider = ProviderJson(kProviderRun, ", \"aliases\": [\"j\"]", "user.p");
  // A provider holds its id as a url, open or run entry does: the first holds it, in either order, and a chain with its id is a duplicate of it.
  CommandsResolved dup = Resolve(ListOf({provider, PageEntry("user.p")}));
  CheckEq(KeptSet(dup), "user.p(provider)", "a provider before a page with its id: the provider holds it");
  Check(dup.warnings.size() == 1 && dup.warnings[0] == "entry 2: id \"user.p\" is already used by entry 1", "and the page is the duplicate: " + Joined(dup.warnings));
  CommandsResolved dup_back = Resolve(ListOf({PageEntry("user.p"), provider}));
  CheckEq(KeptSet(dup_back), "user.p", "a page before a provider with its id: the page holds it");
  Check(dup_back.warnings.size() == 1 && dup_back.warnings[0] == "entry 2: id \"user.p\" is already used by entry 1", "and the provider is the duplicate: " + Joined(dup_back.warnings));
  CommandsResolved chain_before = Resolve(ListOf({ChainEntry("user.p", "split.create"), provider}));
  CheckEq(KeptSet(chain_before), "user.p(provider)", "a chain written before a provider with its id is a duplicate of the provider, as it is of a page");
  Check(chain_before.warnings.size() == 1 && chain_before.warnings[0] == "entry 1: id \"user.p\" is already used by entry 2", "and says so: " + Joined(chain_before.warnings));
  CommandsResolved two = Resolve(ListOf({provider, ProviderJson(kProviderRun, ", \"aliases\": [\"k\"]", "user.p")}));
  Check(two.entries.size() == 1 && two.warnings.size() == 1 && two.warnings[0] == "entry 2: id \"user.p\" is already used by entry 1", "two providers with one id: the first holds it");
  // A provider that is refused for its own shape holds no id.
  CommandsResolved freed = Resolve(ListOf({ProviderJson(kProviderRun, "", "user.p"), PageEntry("user.p")}));
  CheckEq(KeptSet(freed), "user.p", "a provider with no alias holds no id: the page after it does");
  Check(freed.warnings.size() == 1 && freed.warnings[0].rfind("entry 1: a provider needs an alias", 0) == 0, "and only the alias is said: " + Joined(freed.warnings));

  // A step may not name a provider. The sentence names the step, as it does for a chain.
  const std::string by_provider = "entry 2: step 1 names user.p, which is a provider; a step cannot run a provider";
  CommandsResolved named = Resolve(ListOf({provider, ChainEntry("user.c", "user.p")}));
  CheckEq(KeptSet(named), "user.p(provider)", "a chain that names a provider is refused; the provider is kept");
  Check(named.warnings.size() == 1 && named.warnings[0] == by_provider, "with a sentence that names the step: " + Joined(named.warnings));
  Check(named.diagnostics.size() == 1 && named.diagnostics[0].kind == CommandDiagnosticKind::kStepTarget && named.diagnostics[0].at == 1, "it is a step-target problem at the chain");
  CommandsResolved later = Resolve(ListOf({ChainEntry("user.c", "user.p"), provider}));
  CheckEq(KeptSet(later), "user.p(provider)", "a provider written after the chain that names it: the same");
  Check(later.warnings.size() == 1 && later.warnings[0] == "entry 1: step 1 names user.p, which is a provider; a step cannot run a provider", "and the same sentence: " + Joined(later.warnings));
  // A step may name a page, an open or a run entry, as it always could.
  CommandsResolved fine = Resolve(ListOf({PageEntry("user.a"), ChainEntry("user.c", "user.a")}));
  CheckEq(KeptSet(fine), "user.a,user.c(chain)", "a chain that names a page is as it was");
  // A refused chain keeps its place and id (the documented limit), whatever the reason.
  CommandsResolved held = Resolve(ListOf({ChainEntry("user.c", "user.p"), provider, ChainEntry("user.c", "split.create")}));
  Check(held.entries.size() == 1 && held.warnings.size() == 2 && held.warnings[1] == "entry 3: id \"user.c\" is already used by entry 1", "a chain refused for naming a provider still holds its id: " + Joined(held.warnings));

  // A provider whose Return action is steps is checked by the same rule as a chain.
  const auto with_steps = [&](const std::string& steps, const std::string& id = "user.s") { return ProviderJson(kProviderRun, ", \"aliases\": [\"s\"], \"steps\": " + steps, id); };
  CommandsResolved ok = Resolve(ListOf({PageEntry("user.a"), "{\"id\": \"user.r\", \"title\": \"R\", \"run\": [\"/bin/echo\"]}", with_steps("[\"user.a\", \"user.r\", \"split.create\"]")}));
  CheckEq(KeptSet(ok), "user.a,user.r,user.s(provider)", "a provider's steps may name registry commands, a page and a run entry");
  Check(ok.warnings.empty(), "with nothing said: " + Joined(ok.warnings));
  CommandsResolved to_chain = Resolve(ListOf({ChainEntry("user.c", "split.create"), with_steps("[\"user.c\"]")}));
  CheckEq(KeptSet(to_chain), "user.c(chain)", "a provider whose steps name a chain is refused");
  Check(to_chain.warnings.size() == 1 && to_chain.warnings[0] == "entry 2: step 1 names user.c, which is a steps entry; a step cannot run another steps entry", "naming the step: " + Joined(to_chain.warnings));
  CommandsResolved to_provider = Resolve(ListOf({provider, with_steps("[\"split.create\", \"user.p\"]")}));
  CheckEq(KeptSet(to_provider), "user.p(provider)", "a provider whose steps name a provider is refused");
  Check(to_provider.warnings.size() == 1 && to_provider.warnings[0] == "entry 2: step 2 names user.p, which is a provider; a step cannot run a provider", "naming the step: " + Joined(to_provider.warnings));
  CommandsResolved to_self = Resolve(ListOf({with_steps("[\"user.s\"]")}));
  Check(to_self.entries.empty() && to_self.warnings.size() == 1 && to_self.warnings[0] == "entry 1: step 1 names user.s, which is a provider; a step cannot run a provider", "a provider whose steps name itself is refused: " + Joined(to_self.warnings));
  CommandsResolved ring = Resolve(ListOf({with_steps("[\"user.t\"]", "user.s"), with_steps("[\"user.s\"]", "user.t")}));
  Check(ring.entries.empty() && ring.warnings.size() == 2, "two providers that name each other are both refused: " + Joined(ring.warnings));
  CommandsResolved nowhere = Resolve(ListOf({with_steps("[\"split.creat\"]")}));
  Check(nowhere.entries.empty() && nowhere.warnings.size() == 1 && nowhere.warnings[0] == "entry 1: step 1 names split.creat, which is not a command", "a step that names nothing: " + Joined(nowhere.warnings));
  CommandsResolved bad_steps_hold = Resolve(ListOf({with_steps("[\"split.creat\"]"), PageEntry("user.s")}));
  Check(bad_steps_hold.entries.empty() && bad_steps_hold.warnings.size() == 2 && bad_steps_hold.warnings[1] == "entry 2: id \"user.s\" is already used by entry 1",
        "a provider refused for its steps still holds its id, as a chain does: " + Joined(bad_steps_hold.warnings));
  CommandsResolved by_chain = Resolve(ListOf({with_steps("[\"split.creat\"]"), ChainEntry("user.c", "user.s")}));
  Check(by_chain.entries.empty() && by_chain.warnings.size() == 2 && by_chain.warnings[1] == "entry 2: step 1 names user.s, which is a provider; a step cannot run a provider",
        "and a step that names it is told it is a provider: " + Joined(by_chain.warnings));
  CommandsResolved row_step = Resolve(ListOf({PageEntry("user.a"), with_steps("[{\"open\": \"https://e.com/{value}\"}, \"user.a\"]")}));
  CheckEq(KeptSet(row_step), "user.a,user.s(provider)", "and a provider's open step may use {value}");

  // The limit counts a provider, and a step may not name a page the limit leaves out.
  std::vector<std::string> entries;
  for (int i = 0; i < 199; ++i) entries.push_back(PageEntry("user.p" + std::to_string(i)));
  entries.push_back(provider);
  entries.push_back(PageEntry("user.last"));
  CommandsResolved capped = Resolve(ListOf(entries));
  Check(capped.entries.size() == 200 && capped.entries.back().id == "user.p" && capped.warnings.size() == 1 && capped.warnings[0] == "only the first 200 entries are used; the other 1 are ignored",
        "a provider is one of the 200: " + Joined(capped.warnings));
  entries.pop_back();
  entries.pop_back();
  entries.push_back(with_steps("[\"user.last\"]"));
  entries.push_back(PageEntry("user.last"));
  CommandsResolved past = Resolve(ListOf(entries));
  Check(past.entries.size() == 199 && past.warnings.size() >= 1 && past.warnings[0] == "entry 200: step 1 names user.last, which would be past the limit of 200 entries",
        "a provider's step that names a page the limit leaves out is told so: " + Joined(past.warnings));

  // Whatever order they are written in, the same set is kept: every order of six, with providers and chains that name each other.
  const std::vector<std::string> mixed = {PageEntry("user.a"), ProviderJson(kProviderRun, ", \"aliases\": [\"p\"]", "user.p"), ChainEntry("user.c", "user.a"),
                                         ChainEntry("user.d", "user.p"), with_steps("[\"user.a\", \"user.p\"]", "user.q"), with_steps("[\"user.a\"]", "user.r")};
  std::vector<size_t> order = {0, 1, 2, 3, 4, 5};
  std::string want;
  bool same_every_time = true;
  do {
    std::vector<std::string> shuffled;
    for (const size_t i : order) shuffled.push_back(mixed[i]);
    CommandsResolved r = Resolve(ListOf(shuffled));
    std::vector<std::string> ids;
    for (const CommandEntry& entry : r.entries) ids.push_back(entry.id);
    std::sort(ids.begin(), ids.end());
    std::string got;
    for (const std::string& id : ids) got += id + ",";
    if (want.empty()) want = got;
    same_every_time = same_every_time && got == want && r.warnings.size() == 2;
  } while (std::next_permutation(order.begin(), order.end()));
  Check(same_every_time && want == "user.a,user.c,user.p,user.r,", "720 orders keep the same set and say the same two things: " + want);

  // The files read together: a chain in the local file that names a provider of the shared file is refused, and the local file says so.
  const CommandsOverlay shared = OverlayCommandsChecked(ParseOrDie("{\"commands\": []}"), ParseOrDie(ListOf({provider})));
  const CommandsOverlay local = CheckLocalCommands(ParseOrDie(ListOf({ChainEntry("user.c", "user.p")})), {});
  const CombinedCommands both = CombineCommandFiles(shared.merged, shared.origins, local.merged, local.origins, SiteNormalizer(), nullptr);
  Check(both.shared.warnings.empty() && both.local.warnings.size() == 1 && both.local.warnings[0] == "entry 1: step 1 names user.p, which is a provider; a step cannot run a provider" && both.resolved.entries.size() == 1,
        "the local file names the step that names a provider of the shared file: " + Joined(both.local.warnings));
  const CommandsOverlay local_provider = CheckLocalCommands(ParseOrDie(ListOf({ProviderJson(kProviderRun, "", "user.l")})), {});
  const CombinedCommands bad_local = CombineCommandFiles(shared.merged, shared.origins, local_provider.merged, local_provider.origins, SiteNormalizer(), nullptr);
  Check(bad_local.local.warnings.size() == 1 && bad_local.local.warnings[0].rfind("entry 1: a provider needs an alias", 0) == 0 && bad_local.shared.warnings.empty(),
        "a provider with no alias in the local file is said by the local file: " + Joined(bad_local.local.warnings));
}

// A row's {value} and {label} are in the argument shape check that the runner makes after filling.
void RowArguments() {
  g_section = "row arguments";
  CommandContext known;
  known.check_places = true;
  known.home = "/Users/example";
  known.downloads = "/Users/example/Downloads";
  known.paths.push_back({"notes", "/Volumes/Work/Notes"});
  Check(CheckFilledPathArgument("{value}", "PROJ-1", &known).empty(), "a value that stays a name is fine");
  Check(!CheckFilledPathArgument("{value}", "/etc/passwd", &known).empty() && !CheckFilledPathArgument("{label}", "~/x", &known).empty(),
        "a value or a label that makes an argument a path is refused after filling");
  Check(CheckFilledPathArgument("{downloads}/{value}.md", "/Users/example/Downloads/PROJ-1.md", &known).empty(), "a place with a value after it is fine");
  Check(CheckFilledPathArgument("{downloads}/{value}.md", "/Users/example/Downloads/../x.md", &known) == "a path cannot contain ..", "a value with .. in it, after a place, is refused");
  Check(CheckFilledPathArgument("{path:notes}/{label}", "/Volumes/Work/Notes/../x", &known) == "a path cannot contain ..", "...and after {path:name}");
  Check(!CheckFilledPathArgument("{value}/x", "/x", &known).empty(), "an empty value that makes `/x`");
  Check(CheckFilledPathArgument("{url}", "x", &known).empty(), "the page's placeholders are still read");
}

// A program does not run on Windows yet. What the browser is told does not depend on whether the places are checked: the browser passes check_places = false.
void ProvidersOnWindows() {
  g_section = "providers on Windows";
  const std::string kWindowsMessage = "programs run on macOS and Linux for now";
  const std::string text = R"({"commands": [
    {"id": "user.p", "title": "P", "aliases": ["p"], "provider": {"run": ["C:\\Tools\\search.exe", "{query}"]}},
    {"id": "user.r", "title": "R", "run": ["C:\\Tools\\echo.exe"]},
    {"id": "user.u", "title": "U", "url": "https://e.com"}]})";
  for (const bool check_places : {false, true}) {
    CommandContext windows;
    windows.windows = true;
    windows.check_places = check_places;
    const std::string how = check_places ? " (check_places on)" : " (check_places off, as the browser passes it)";
    CommandsResolved r = ResolveWith(text, windows);
    Check(r.entries.size() == 3, "the entries still load on Windows" + how + ": " + Joined(r.warnings));
    if (r.entries.size() != 3) continue;
    const CommandEntry& provider = r.entries[0];
    Check(provider.kind == CommandKind::kProvider && provider.inert && provider.inert_code == kInertNotRun, "a provider is inert with NOT_RUN" + how);
    Check(provider.status == kWindowsMessage, "...and says why: " + provider.status + how);
    Check(r.entries[1].inert && r.entries[1].inert_code == kInertNotRun && r.entries[1].status == kWindowsMessage, "a run entry is inert in the same way" + how);
    Check(!r.entries[2].inert && r.entries[2].status.empty(), "a url entry is not touched" + how);
    if (check_places) {
      Check(r.warnings.size() == 2 && r.warnings[0] == "entry 1: programs run on macOS and Linux for now" && r.warnings[1] == "entry 2: programs run on macOS and Linux for now",
            "check says it in a warning: " + Joined(r.warnings));
    } else {
      Check(r.warnings.empty(), "the browser's context has no warning to show: " + Joined(r.warnings));
    }
  }
  // Without a Windows context nothing changes.
  CommandContext linux_check;
  linux_check.check_places = true;
  const CommandsResolved fine = ResolveWith(R"({"commands": [{"id": "user.p", "title": "P", "aliases": ["p"], "provider": {"run": ["/bin/echo", "{query}"]}}]})", linux_check);
  Check(fine.entries.size() == 1 && !fine.entries[0].inert && fine.entries[0].status.empty() && fine.warnings.empty(), "a provider is not inert off Windows: " + Joined(fine.warnings));
  const CommandsResolved none = Resolve(R"({"commands": [{"id": "user.p", "title": "P", "aliases": ["p"], "provider": {"run": ["/bin/echo", "{query}"]}}]})");
  Check(none.entries.size() == 1 && !none.entries[0].inert, "...and with no context at all");
}

// An argument's limit of 4,096 bytes counts what is written outside the placeholders when the file is read, and the filled text when the program starts.
void ArgumentLengths() {
  g_section = "argument length";
  const std::string lit = std::string(4090, 'a');
  const std::string run_head = "{\"id\": \"user.a\", \"title\": \"T\", \"aliases\": [\"a\"], \"run\": [\"/bin/echo\", \"";
  CommandsResolved ok = One(run_head + lit + "{query}\"]}");
  Check(ok.entries.size() == 1 && ok.warnings.empty(), "a run: 4,090 literal bytes and {query} is kept (4,097 written): " + Joined(ok.warnings));
  Check(One(run_head + std::string(4096, 'a') + "{query}\"]}").entries.size() == 1, "a run: 4,096 literal bytes and {query}");
  Refused(run_head + std::string(4097, 'a') + "{query}\"]}", "entry 1: an argument is longer than 4096 bytes", "a run: 4,097 literal bytes and {query}");
  Refused(run_head + std::string(4097, 'a') + "\"]}", "entry 1: an argument is longer than 4096 bytes", "a run: 4,097 literal bytes");
  Check(One(run_head + lit + "{query}{query}{query}\"]}").entries.size() == 1, "a run: the placeholders do not count, however many");
  Check(One(run_head + "{query}" + lit + "{query}\"]}").entries.size() == 1, "a run: a placeholder at the start and at the end");
  // A run step, and a provider's own program and Return action.
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"aliases\": [\"a\"], \"steps\": [{\"run\": [\"/bin/echo\", \"" + lit + "{query}\"]}]}").entries.size() == 1, "a run step");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"aliases\": [\"a\"], \"provider\": {\"run\": [\"/bin/echo\", \"" + lit + "{query}\"]}}").entries.size() == 1,
        "provider.run: 4,090 literal bytes and {query}");
  Refused("{\"id\": \"user.a\", \"title\": \"T\", \"aliases\": [\"a\"], \"provider\": {\"run\": [\"/bin/echo\", \"" + std::string(4097, 'a') + "{query}\"]}}",
          "entry 1: an argument is longer than 4096 bytes", "provider.run: 4,097 literal bytes and {query}");
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"aliases\": [\"a\"], \"provider\": {\"run\": [\"/bin/echo\", \"{query}\"]}, \"run\": [\"/bin/echo\", \"" + lit + "{value}\"]}").entries.size() == 1,
        "a provider's Return run: 4,090 literal bytes and {value}");
  // A path argument is measured the same way: its place check sees a stand-in word in each placeholder, which does not count.
  std::string path_4096;
  for (int i = 0; i < 2048; ++i) path_4096 += "/a";
  Check(One("{\"id\": \"user.a\", \"title\": \"T\", \"aliases\": [\"a\"], \"provider\": {\"run\": [\"/bin/echo\", \"" + path_4096 + "{query}\"], \"min_chars\": 0}}").entries.size() == 1,
        "provider.run: a path argument of 4,096 literal bytes and {query}");
  Check(One(run_head + path_4096 + "{query}\"]}").entries.size() == 1, "a run: a path argument of 4,096 literal bytes and {query}");
  Refused(run_head + path_4096 + "a{query}\"]}", "entry 1: an argument is longer than 4096 bytes", "a run: a path argument of 4,097 literal bytes and {query}");
  // The filled text is what holds when the program starts.
  CommandContext known;
  Check(CheckFilledPathArgument(lit + "{query}", lit + "123456", &known).empty(), "after filling: 4,096 bytes is fine");
  Check(CheckFilledPathArgument(lit + "{query}", lit + "1234567", &known) == "an argument is longer than 4096 bytes", "after filling: 4,097 bytes is refused");
  Check(CheckFilledPathArgument(lit + "{query}", std::string(10000, 'q'), &known) == "an argument is longer than 4096 bytes", "after filling: a long query is refused");
  Check(CheckFilledPathArgument("/bin/{query}", "/bin/" + std::string(5000, 'x'), &known) == "an argument is longer than 4096 bytes", "after filling: a path argument too");
  Check(CheckFilledPathArgument("{query}", std::string(4097, 'x'), &known, ArgumentRole::kProgram) == "an argument is longer than 4096 bytes", "after filling: a program too");
}

void KeyIds() {
  g_section = "key ids";
  CommandsResolved r = Resolve(R"({"commands": [
    {"id": "user.page", "title": "Page", "url": "https://e.com"},
    {"id": "user.open", "title": "Open", "open": "https://e.com/o"},
    {"id": "user.chain", "title": "Chain", "steps": ["split.create"]},
    {"id": "user.note", "title": "Note", "run": ["/bin/echo"]},
    {"id": "user.find", "title": "Find", "aliases": ["f"], "provider": {"run": ["/bin/echo", "{query}"]}}
  ]})");
  Check(r.entries.size() == 5 && CommandRunsFromKey(r.entries[0]) && CommandRunsFromKey(r.entries[1]) && CommandRunsFromKey(r.entries[2]) &&
            CommandRunsFromKey(r.entries[3]) && !CommandRunsFromKey(r.entries[4]),
        "a key runs a url, an open, a steps and a run entry, and not a provider");
  const CommandKeyIds ids = KeyIdsOf(r.entries);
  Check(ids.runs == std::vector<std::string>({"user.page", "user.open", "user.chain", "user.note"}) && ids.waits == std::vector<std::string>({"user.find"}),
        "a key may name every entry, runs four kinds, and waits on a provider");
}

// Two files read as one (loader.h). The shared file is commands.jsonc, the local one is this computer's.
CombinedCommands Combine(const std::string& shared_text, const std::string& local_text, const CommandContext* context = nullptr) {
  const CommandsOverlay shared = OverlayCommandsChecked(ParseOrDie("{\"commands\": []}"), ParseOrDie(shared_text));
  const CommandsOverlay local = CheckLocalCommands(ParseOrDie(local_text), {});
  return CombineCommandFiles(shared.merged, shared.origins, local.merged, local.origins, SiteNormalizer(), context);
}

const char kSharedPage[] = R"({"commands": [{"id": "user.page", "title": "Page", "url": "https://e.com"}]})";

std::string Chain(int n, const std::string& steps) { return "{\"id\": \"user.c" + std::to_string(n) + "\", \"title\": \"C\", \"steps\": " + steps + "}"; }

void Combined() {
  g_section = "combined";
  CommandContext places;
  places.check_places = true;
  // A chain in the local file may name an entry of the shared file, and what is said about its places is still said.
  CombinedCommands a = Combine(kSharedPage, "{\"commands\": [" + Chain(1, "[\"user.page\", {\"open\": {\"path\": \"{path:missing}\"}}]") + "]}", &places);
  Check(a.shared.warnings.empty() && a.local.warnings.size() == 1 && a.local.warnings[0] == "entry 1: choose a folder for `missing` on this computer" && a.local.more_warnings == 0,
        "a local chain that names a shared page keeps its place note: " + Joined(a.local.warnings));
  Check(a.resolved.entries.size() == 2 && a.resolved.entries[1].id == "user.c1", "and it is in the effective list");
  // Each entry says which file holds it: the owner check of its program looks at that file, and a card or a problem names it.
  Check(a.resolved.entries.size() == 2 && !a.resolved.entries[0].local && a.resolved.entries[1].local, "which of them is of local/commands.jsonc");
  Check(a.resolved.entries.size() == 2 && std::string(CommandFileOf(a.resolved.entries[0])) == "commands.jsonc" && std::string(CommandFileOf(a.resolved.entries[1])) == "local/commands.jsonc",
        "and the file's name");
  // A shared entry that the local file replaces is the local one, whole, after the shared ones that stay.
  const CombinedCommands replaced = Combine(R"({"commands": [{"id": "user.page", "title": "Page", "url": "https://e.com", "aliases": ["pg"]}, {"id": "user.other", "title": "Other", "url": "https://o.com"}]})",
                                            R"({"commands": [{"id": "user.page", "title": "Here", "url": "https://here.com"}]})");
  Check(replaced.resolved.entries.size() == 2 && replaced.resolved.entries[0].id == "user.other" && replaced.resolved.entries[1].id == "user.page" && replaced.resolved.entries[1].local &&
            replaced.resolved.entries[1].title == "Here" && replaced.resolved.entries[1].aliases.empty(),
        "the local entry, and nothing of the one it replaces");
  // With no local file the two together are the shared file alone: what the browser had before it read local/commands.jsonc.
  const CommandsOverlay alone = OverlayCommandsChecked(ParseOrDie(kSharedPage), ParseOrDie(R"({"commands": [{"id": "user.x"}, {"id": "user.y", "title": "Y", "url": "https://y.com"}]})"));
  const CombinedCommands missing = CombineCommandFiles(alone.merged, alone.origins, Value(), {}, SiteNormalizer(), nullptr);
  const CommandsResolved by_itself = ResolveCommands(alone.merged, SiteNormalizer(), &alone.origins);
  Check(missing.resolved == by_itself && missing.shared.warnings == by_itself.warnings && !by_itself.warnings.empty() && missing.local.warnings.empty(), "no local file changes nothing");
  // 21 good chains: no phantom count of the problems the files had alone.
  std::string chains;
  for (int n = 0; n < 21; ++n) chains += std::string(n ? "," : "") + Chain(n, "[\"user.page\"]");
  CombinedCommands b = Combine(kSharedPage, "{\"commands\": [" + chains + "]}");
  Check(b.local.warnings.empty() && b.local.more_warnings == 0 && b.shared.warnings.empty() && b.shared.more_warnings == 0, "21 good chains that name a shared page say nothing, not even a count: " + Joined(b.local.warnings));
  Check(b.resolved.entries.size() == 22, "all of them are kept");
  // 20 problems of one file do not hide another file's problem.
  std::string noisy;
  for (int n = 0; n < 24; ++n) noisy += std::string(",") + "{\"id\": \"user.n" + std::to_string(n) + "\"}";
  CombinedCommands c = Combine("{\"commands\": [{\"id\": \"user.page\", \"title\": \"Page\", \"url\": \"https://e.com\"}" + noisy + "]}",
                               "{\"commands\": [" + Chain(1, "[\"user.page\", \"no.such\"]") + "]}");
  Check(c.shared.warnings.size() == kMaxCommandsWarnings && c.shared.more_warnings == 4, "the shared file's 24 are 20 and a count of 4");
  Check(c.local.warnings.size() == 1 && c.local.warnings[0] == "entry 1: step 2 names no.such, which is not a command" && c.local.more_warnings == 0,
        "the local file's own problem is not hidden by them: " + Joined(c.local.warnings));
  // A shared chain may name a page that only the local file has, and is not refused for it.
  CombinedCommands d = Combine("{\"commands\": [" + Chain(1, "[\"user.mine\"]") + "]}", "{\"commands\": [{\"id\": \"user.mine\", \"title\": \"Mine\", \"url\": \"https://m.example\"}]}");
  Check(d.shared.warnings.empty() && d.local.warnings.empty() && d.resolved.entries.size() == 2, "a shared chain that names a local page is kept: " + Joined(d.shared.warnings));
  // A local entry that replaces a shared page with a chain makes the shared chain that names it refused, and the shared file says so.
  CombinedCommands e = Combine("{\"commands\": [{\"id\": \"user.page\", \"title\": \"Page\", \"url\": \"https://e.com\"}," + Chain(1, "[\"user.page\"]") + "]}",
                               "{\"commands\": [{\"id\": \"user.page\", \"title\": \"Page\", \"steps\": [\"split.create\"]}]}");
  Check(e.shared.warnings.size() == 1 && e.shared.warnings[0] == "entry 2: step 1 names user.page, which is a steps entry; a step cannot run another steps entry" && e.local.warnings.empty(),
        "a shared chain whose page is replaced by a local chain is refused, on the shared file: " + Joined(e.shared.warnings));
  // A shared entry that the local file replaces still says its own problems: another computer reads it.
  CombinedCommands f = Combine("{\"commands\": [{\"id\": \"user.page\", \"url\": \"https://e.com\"}]}", kSharedPage);
  Check(f.shared.warnings.size() == 1 && f.shared.warnings[0] == "entry 1: needs a title" && f.local.warnings.empty() && f.resolved.entries.size() == 1,
        "a replaced shared entry says its own problems: " + Joined(f.shared.warnings));
  // The local file's wrong shape is said once, by the local file.
  CombinedCommands g = Combine(kSharedPage, "{\"commands\": {}}");
  Check(g.local.warnings.size() == 1 && g.local.warnings[0].find("must be a list") != std::string::npos && g.shared.warnings.empty() && g.resolved.entries.size() == 1,
        "a local list that is not a list is one line: " + Joined(g.local.warnings));
  // The limit is said by the file that holds the first entry it leaves out, once.
  std::string many;
  for (int n = 0; n < 200; ++n) many += std::string(n ? "," : "") + "{\"id\": \"user.e" + std::to_string(n) + "\", \"title\": \"T\", \"url\": \"https://e.com/" + std::to_string(n) + "\"}";
  CombinedCommands h = Combine("{\"commands\": [" + many + "]}", "{\"commands\": [{\"id\": \"user.x\", \"title\": \"X\", \"url\": \"https://x.example\"}]}");
  Check(h.shared.warnings.empty() && h.local.warnings.size() == 1 && h.local.warnings[0] == "only the first 200 entries are used; the other 1 are ignored", "the limit is the local file's: " + Joined(h.local.warnings));
  // An entry that the file refuses on its own is said once, in the order of the file, with the problems of the file itself first.
  CombinedCommands i = Combine("{\"commands\": [{\"id\": \"user.a\"}, {\"id\": \"user.b\", \"title\": \"B\", \"steps\": [\"no.such\"]}], \"colour\": 1}", "{\"commands\": []}");
  Check(i.shared.warnings.size() == 3 && i.shared.warnings[0].find("colour") != std::string::npos && i.shared.warnings[1] == "entry 1: needs a title" &&
            i.shared.warnings[2] == "entry 2: step 1 names no.such, which is not a command",
        "the file's own problem first, then its entries in order: " + Joined(i.shared.warnings));
}

// What each file says about itself, whatever the limit of the effective list leaves out, and the same problem said once.
// A file with nothing over it says what it says alone, in the order of its entries. (Of the entries after the one that is past the limit nothing is said.)
void CombinedAlone(size_t mistakes) {
  std::string entries;
  for (size_t i = 0; i < mistakes; ++i) entries += "{\"id\": \"user.bad" + std::to_string(i) + "\", \"title\": 5}, ";
  for (size_t i = 0; i <= kMaxCommandEntries; ++i) entries += PageEntry("user.s" + std::to_string(i)) + ", ";
  const std::string text = "{\"commands\": [" + entries + "{\"id\": \"user.last\", \"title\": 5}]}";
  const CommandsOverlay file = OverlayCommandsChecked(Value::MakeTable(), ParseJsonc(text).value);
  const CommandsResolved alone = ResolveCommands(file.merged, SiteNormalizer(), &file.origins);
  Check(alone.warnings.size() + alone.more_warnings == mistakes + 1 && (mistakes >= kMaxCommandsWarnings) == (alone.warnings.back().find("only the first") == std::string::npos),
        "the limit comes after the mistakes before it: " + alone.warnings.back());
  const CombinedCommands both = Combine(text, "{\"commands\": []}");
  Check(both.shared.warnings == alone.warnings && both.shared.more_warnings == alone.more_warnings, "a shared file alone: " + both.shared.warnings.back());
}

// What is refused for its steps keeps its place; what is past the limit, or has a mistake of its own, has none.
void Placed() {
  std::vector<std::string> entries = {ChainEntry("user.chain", "user.gone"), "{\"id\": \"user.bad\", \"title\": 5}"};
  for (size_t i = 0; i < kMaxCommandEntries; ++i) entries.push_back(PageEntry("user.s" + std::to_string(i)));
  const CommandsResolved read = Resolve(ListOf(entries));
  Check(read.entries.size() == kMaxCommandEntries - 1 && read.placed.size() == kMaxCommandEntries && read.placed.front() == "user.chain" && read.placed.back() == "user.s198", "the ids that have a place");
}

void CombinedWarnings() {
  g_section = "combined warnings";
  // 201 good shared entries and a local entry with no title: the effective list's limit leaves the local entry out, and the local file still says what is wrong with it.
  std::string shared;
  for (int n = 0; n < 201; ++n) shared += std::string(n ? "," : "") + PageEntry("user.s" + std::to_string(n));
  CombinedCommands a = Combine("{\"commands\": [" + shared + "]}", "{\"commands\": [{\"id\": \"user.l\", \"url\": \"https://l.example\"}]}");
  Check(a.resolved.entries.size() == 200, "the effective list holds 200 entries");
  Check(a.local.warnings.size() == 1 && a.local.warnings[0] == "entry 1: needs a title" && a.local.more_warnings == 0, "a local entry past the limit still says it has no title: " + Joined(a.local.warnings));
  Check(a.shared.warnings.size() == 1 && a.shared.warnings[0] == "only the first 200 entries are used; the other 2 are ignored", "and the limit is said once, by the shared file: " + Joined(a.shared.warnings));
  // A local entry that is fine says nothing past the limit, and one that is wrong in two places says one thing about each entry.
  CombinedCommands b = Combine("{\"commands\": [" + shared + "]}", "{\"commands\": [" + PageEntry("user.l") + ", {\"id\": \"user.m\", \"title\": 5}, {\"id\": \"user.n\"}]}");
  Check(b.local.warnings.size() == 2 && b.local.warnings[0] == "entry 2: title must be text in quotes" && b.local.warnings[1] == "entry 3: needs a title",
        "each local entry says its own problem, once: " + Joined(b.local.warnings));
  // Two keys that read alike in a sentence are two problems. The file says both, with a local file or without one.
  const std::string long_a = std::string(45, 'a') + "1";
  const std::string long_b = std::string(45, 'a') + "2";
  const std::string two_keys = "{\"commands\": [], \"" + long_a + "\": 1, \"" + long_b + "\": 2}";
  CommandsResolved alone = Resolve(two_keys);
  Check(alone.warnings.size() == 2 && alone.warnings[0] == alone.warnings[1], "two keys that share their first 40 characters read alike: " + Joined(alone.warnings));
  CombinedCommands empty_local = Combine(two_keys, "{\"commands\": []}");
  Check(empty_local.shared.warnings.size() == 2 && empty_local.shared.warnings == alone.warnings, "and an empty local file does not make them one: " + Joined(empty_local.shared.warnings));
  CombinedCommands local_keys = Combine(kSharedPage, two_keys);
  Check(local_keys.local.warnings.size() == 2 && local_keys.local.warnings == alone.warnings, "the same for the local file's keys: " + Joined(local_keys.local.warnings));
  // The same key twice would be the same problem. The same unknown key in two entries of one file is two (they are not the same place).
  // A key written as "" is a key. A "commands" that is not a list names no key, so it is not the same problem, and neither is lost.
  const std::string empty_key = "{\"\": 1, \"commands\": {}}";
  CommandsResolved alone_empty = Resolve(empty_key);
  Check(alone_empty.warnings.size() == 2 && alone_empty.diagnostics[0].key.has_value() && alone_empty.diagnostics[0].key->empty() && !alone_empty.diagnostics[1].key.has_value(),
        "an unknown key \"\" has a key, and a list that is not a list has none: " + Joined(alone_empty.warnings));
  CombinedCommands empty_key_local = Combine(kSharedPage, empty_key);
  Check(empty_key_local.local.warnings.size() == 2 && empty_key_local.local.warnings[0].find("isn't a commands.jsonc key") != std::string::npos &&
            empty_key_local.local.warnings[1].find("must be a list") != std::string::npos,
        "the local file keeps both when the files are combined: " + Joined(empty_key_local.local.warnings));
  CombinedCommands empty_key_shared = Combine(empty_key, "{\"commands\": []}");
  Check(empty_key_shared.shared.warnings.size() == 2, "and so does the shared file: " + Joined(empty_key_shared.shared.warnings));
  CombinedCommands same_key = Combine("{\"commands\": [{\"id\": \"user.a\", \"colour\": 1}, {\"id\": \"user.b\", \"colour\": 1}]}", "{\"commands\": []}");
  Check(same_key.shared.warnings.size() == 2 && same_key.shared.warnings[0].rfind("entry 1:", 0) == 0 && same_key.shared.warnings[1].rfind("entry 2:", 0) == 0,
        "an unknown key in two entries is said for each: " + Joined(same_key.shared.warnings));
}

void LocalIds() {
  g_section = "local ids";
  LayerInput in;
  in.name = LocalFileName(kCommandsFileName);
  in.user.kind = UserRead::Kind::kContent;
  in.user.text = R"({"commands": [
    {"id": "team.board", "title": "Board", "url": "https://board.example"},
    {"id": "crescent.unshipped", "title": "Nope", "url": "https://nope.example"},
    {"id": "crescent.a", "title": "Shipped", "url": "https://a.example"},
    {"id": "user.note", "title": "Note", "url": "https://note.example"}
  ]})";
  std::vector<std::string> shipped = {"crescent.a"};
  in.shipped_command_ids = &shipped;
  CommandsResolved r = ResolveLoaded(LoadLayer(in));
  std::vector<std::string> ids;
  for (const CommandEntry& entry : r.entries) ids.push_back(entry.id);
  Check(ids == std::vector<std::string>({"crescent.a", "user.note"}), "a shipped crescent. id is kept, and user. is kept");
  Check(r.warnings.size() == 2, "two refusals: " + std::to_string(r.warnings.size()));
  if (r.warnings.size() == 2) {
    CheckEq(r.warnings[0], "entry 1: id \"team.board\" must start with \"user.\", such as \"user.jira\"", "team.board is numbered in the local file");
    CheckEq(r.warnings[1], "entry 2: id \"crescent.unshipped\" starts with \"crescent.\", which is only for changing an entry Crescent ships; start yours with \"user.\"",
            "an undefined crescent. id is refused");
  }
  in.shipped_command_ids = nullptr;
  r = ResolveLoaded(LoadLayer(in));
  Check(r.entries.size() == 1 && r.entries[0].id == "user.note", "with no shipped ids, crescent.a is refused too");
}

}  // namespace

// What the browser asks of a provider when its rows are shown and one is chosen: it starts a program; its places are its program's and its Return's; a private window
// judges what Return does; and Return's run is filled with the row.
void ChoosingARow() {
  g_section = "choosing a provider's row";
  const CommandContext context = RunContext();
  CommandsResolved r = Resolve(R"({"commands": [
    {"id": "user.address", "title": "Address", "aliases": ["a"], "provider": {"run": ["/bin/echo", "{query}"]}},
    {"id": "user.open", "title": "Open", "aliases": ["o"], "provider": {"run": ["/bin/echo"]}, "open": "https://e.com/{value}", "sites": ["e.com"]},
    {"id": "user.run", "title": "Run", "aliases": ["r"], "provider": {"run": ["/bin/echo"]}, "run": ["/bin/echo", "{value}", "{label}", "{query}"], "timeout": 5, "notify": "always"},
    {"id": "user.chain", "title": "Chain", "aliases": ["c"], "provider": {"run": ["/bin/echo"]}, "steps": [{"run": ["/bin/echo", "{value}"]}]},
    {"id": "user.page_run", "title": "Page run", "run": ["/bin/echo", "{url}"]},
    {"id": "user.private", "title": "Private", "aliases": ["p"], "provider": {"run": ["/bin/echo"]}, "steps": ["user.page_run"]},
    {"id": "user.far", "title": "Far", "aliases": ["f"], "provider": {"run": ["{path:finance}/search"]}},
    {"id": "user.far_return", "title": "Far return", "aliases": ["g"], "provider": {"run": ["{path:tools}/search"]}, "run": ["/bin/echo", "{path:finance}/{value}"]},
    {"id": "user.far_open", "title": "Far open", "aliases": ["h"], "provider": {"run": ["/bin/echo"]}, "open": {"path": "{path:finance}"}}
  ]})");
  Check(r.entries.size() == 9 && r.warnings.size() == 0, "nine entries read: " + Joined(r.warnings));
  const auto named = [&](const char* id) -> CommandEntry {
    for (const CommandEntry& entry : r.entries) {
      if (entry.id == id) return entry;
    }
    Check(false, std::string("no entry ") + id);
    return CommandEntry();
  };
  for (const char* id : {"user.address", "user.open", "user.run", "user.chain"}) {
    Check(CommandRunsProgram(named(id), r.entries), std::string(id) + " starts a program: the one that prints its rows");
    Check(!CommandRunsFromKey(named(id)), std::string(id) + " is not run by a key");
  }
  Check(CommandRunsFromKey(named("user.page_run")), "a run entry is");

  // The Return action as an entry of its own kind, everything else kept.
  Check(ProviderReturnEntry(named("user.open")).kind == CommandKind::kOpen && ProviderReturnEntry(named("user.run")).kind == CommandKind::kRun &&
            ProviderReturnEntry(named("user.chain")).kind == CommandKind::kSteps && ProviderReturnEntry(named("user.address")).kind == CommandKind::kProvider &&
            ProviderReturnEntry(named("user.page_run")).kind == CommandKind::kRun,
        "open, run and steps become their own kind; an address Return and every other entry stay");
  const CommandEntry acted = ProviderReturnEntry(named("user.open"));
  Check(acted.id == "user.open" && acted.title == "Open" && acted.open.url == "https://e.com/{value}" && acted.sites == std::vector<std::string>({"e.com"}), "with the id, title, page and sites");
  const CommandEntry ran = ProviderReturnEntry(named("user.run"));
  Check(ran.argv.size() == 4 && ran.timeout_s == 5 && ran.notify == CommandNotify::kAlways, "and the run's arguments, time and notice");

  Check(!CommandGivesPageTextToProgram(named("user.address"), r.entries) && !CommandGivesPageTextToProgram(named("user.open"), r.entries) &&
            !CommandGivesPageTextToProgram(named("user.run"), r.entries) && !CommandGivesPageTextToProgram(named("user.chain"), r.entries),
        "a provider that hands its program the query and the row is offered in a private window");
  Check(CommandGivesPageTextToProgram(named("user.private"), r.entries), "one whose Return steps name an entry that sends the page's address is not");

  CheckEq(CommandPlaceProblem(named("user.address"), r.entries, context), "", "a program that is there");
  CheckEq(CommandPlaceProblem(named("user.run"), r.entries, context), "", "a Return run that needs no place");
  CheckEq(CommandPlaceProblem(named("user.far"), r.entries, context), "choose a folder for `finance` on this computer", "the provider's own program in a place that is not there");
  CheckEq(CommandPlaceProblem(named("user.far_return"), r.entries, context), "choose a folder for `finance` on this computer", "a place of the Return run");
  CheckEq(CommandPlaceProblem(named("user.far_open"), r.entries, context), "choose a folder for `finance` on this computer", "a place of the Return open");

  RunTexts texts;
  texts.value = "ENG-12";
  texts.label = "Fix login";
  texts.query = "";
  FilledRun run = FillRunArguments(named("user.run").argv, texts, context);
  Check(run.ok && Join(run.argv) == "/bin/echo|ENG-12|Fix login|", "the row fills {value} and {label}, and an empty query is a value: " + run.problem + Join(run.argv));
  RunTexts no_row;
  no_row.query = "x";
  CheckEq(FillRunArguments({"/bin/echo", "{value}"}, no_row, context).problem, "it needs a row from a provider", "no row, no value");
  CheckEq(FillRunArguments({"/bin/echo", "{label}"}, no_row, context).problem, "it needs a row from a provider", "no row, no label");
  texts.value = "/etc/hosts";
  Check(!FillRunArguments({"/bin/echo", "{value}"}, texts, context).ok, "a value does not turn an argument into a path");
}

int main(int argc, char** argv) {
  Entries();
  Actions();
  Judging();
  Speed();
  PathArguments();
  FillingARun();
  OpenPathsAndPlaces();
  PrivateWindow();
  PlaceholderWarnings();
  Providers();
  ChoosingARow();
  ProviderKeeping();
  RowArguments();
  ProvidersOnWindows();
  ArgumentLengths();
  KeyIds();
  Combined();
  Placed();
  CombinedAlone(2);
  CombinedAlone(kMaxCommandsWarnings);
  CombinedWarnings();
  IdRulesPerLayer();
  LocalIds();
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
