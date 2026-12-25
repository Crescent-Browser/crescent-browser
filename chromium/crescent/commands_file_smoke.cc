// Copyright 2026 Crescent Authors. MIT License.
// commands.jsonc as command-bar entries (issue #279, PR 5b), on the real config service, a real file system and a real watcher, and the pure matching and filling the
// command bar uses. Everything lives in temporary folders; nothing of the person's is read.
//
//   * entries are offered and matched by title and by alias, and listed in full for @actions with nothing typed;
//   * the `sites` guard: the page's site and its subdomains, never a look-alike or another site, and never without a web page;
//   * entries with {url} or {host} are hidden without a web page (a browser page, about:blank, a file, nothing);
//   * a template: typed alias + text leads and fills {query}; the alias alone says what to type and runs nothing; spaces, &, #, +, =, /, %, non-ASCII and markup are
//     escaped as one query component, and the text keeps its capitals;
//   * {url} and {host} are filled from the page and escaped;
//   * an address that does not come out valid does nothing, with the reason;
//   * a bad entry is refused on its own with one warning (status line, config-status.json, the service's status); a file that stops parsing keeps its last good entries
//     and names the line and column; a live edit and a deleted file change the entries; the merged file is the shipped default overlaid by the user's;
//   * the file is never written by Crescent (a write is refused, the bytes stay), and a symbolic link is read;
//   * the example in the brief is a good file, and the shipped default (--shipped-defaults=<path>) parses, sets nothing and has seven good examples in its comments;
//   * the browser's own start (ConfigService::StartBrowserService) attaches the entries;
//   * config-status.json lists the programs of commands.jsonc and of live-folders.toml together, whichever of the two files changes.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "build/build_config.h"
#if BUILDFLAG(IS_POSIX)
#include <unistd.h>  // _exit
#endif

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/check_op.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/i18n/icu_util.h"
#include "base/json/json_reader.h"
#include "base/no_destructor.h"
#include "base/run_loop.h"
#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/link_file_routes.h"
#include "crescent/live_folder_file_entries.h"
#include "crescent/script_runner.h"
#include "crescent/smoke_files.h"
#include "url/gurl.h"

namespace {

using crescent::CommandEntryMatch;
using crescent::CommandFileEntries;
using crescent::ConfigService;
using crescent::ConfigServiceOptions;
namespace config = crescent::config;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(20));
    loop.Run();
  }
  return true;
}
void Settle(base::TimeDelta how_long) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
bool Write(const base::FilePath& path, const std::string& text) {
  base::CreateDirectory(path.DirName());
  return base::WriteFile(path, text);
}

base::FilePath& ShippedDefault() {  // --shipped-defaults=<path to defaults/commands.jsonc>
  static base::NoDestructor<base::FilePath> path;
  return *path;
}

struct World {
  World() { Check(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("home/.config/crescent"); }
  base::FilePath Defaults() const { return dir.GetPath().AppendASCII("app/defaults"); }
  base::FilePath UserData() const { return dir.GetPath().AppendASCII("user-data"); }
  base::FilePath Commands() const { return Config().AppendASCII("commands.jsonc"); }
  base::FilePath Status() const { return UserData().AppendASCII("config-status.json"); }
  ConfigServiceOptions Options() const {
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.defaults_folder = Defaults();
    options.status_file = Status();
    options.debounce = base::Milliseconds(40);
    return options;
  }
  base::ScopedTempDir dir;
};

// A service attached to the entries, loaded.
struct Attached {
  explicit Attached(ConfigServiceOptions options) : service(std::move(options)) {
    CommandFileEntries::Get().ResetForTesting();
    CommandFileEntries::Get().Attach(&service);
    service.Start();
    Check(WaitUntil([&] { return service.loaded(); }), "the first load arrives");
  }
  ~Attached() {
    CommandFileEntries::Get().Detach(&service);
    CommandFileEntries::Get().ResetForTesting();
  }
  const config::FileStatus* Status() const { return service.status("commands.jsonc"); }
  // The service has read what is on disk now, and this thread has been told: EnsureFolderExists reads every changed file and answers after what it found is
  // delivered. For a check that an edit changed nothing, which must not pass only because the edit had not been read yet.
  void ReadNow() {
    bool done = false;
    service.EnsureFolderExists(base::BindLambdaForTesting([&](bool) { done = true; }));
    Check(WaitUntil([&] { return done; }), "the service reads what is on disk");
  }
  ConfigService service;
};

const std::vector<config::CommandEntry>& Entries() { return CommandFileEntries::Get().entries(); }

bool Has(const std::vector<std::string>& lines, const std::string& line) {
  for (const std::string& l : lines)
    if (l == line) return true;
  return false;
}

std::u16string W(const std::string& text) { return base::UTF8ToUTF16(text); }

// The ids of the matches, in order.
std::string Ids(const std::vector<CommandEntryMatch>& matches) {
  std::string out;
  for (const CommandEntryMatch& match : matches) out += (out.empty() ? "" : ",") + match.id;
  return out;
}
std::vector<CommandEntryMatch> Match(const std::string& typed, const std::string& page = "", bool list_all = false) {
  return crescent::MatchCommandEntries(Entries(), W(typed), crescent::CommandPageURL(GURL(page)), list_all);
}
const char kBriefExample[] = R"({
  "commands": [
    // Opens a page.
    { "id": "user.jira", "title": "Jira Board", "url": "https://jira.example.com/board", "aliases": ["board"] },
    // A template: what you type after the alias fills {query}.
    { "id": "user.github_search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"] },
    // Uses the current page; offered only on these sites.
    { "id": "user.archive", "title": "Open in the Web Archive", "url": "https://web.archive.org/web/{url}", "sites": ["example.com"] }
  ]
}
)";

// ---- Entries ----

void EntriesAreOfferedAndMatched() {
  World w;
  Write(w.Commands(), kBriefExample);
  Attached attached(w.Options());
  Check(Entries().size() == 3 && attached.Status() && attached.Status()->state == config::FileState::kOk && attached.Status()->warnings.empty(), "the example in the brief is a good file");

  Check(Ids(Match("jira")) == "user.jira", "by title: jira");
  Check(Ids(Match("Jira Board")) == "user.jira" && Match("Jira Board")[0].score >= crescent::kCommandBarNameStartScore, "by the whole title, in any case");
  Check(Ids(Match("board")) == "user.jira", "by alias: board");
  Check(Ids(Match("boa")) == "user.jira", "by the start of an alias");
  Check(Ids(Match("ji")) == "user.jira", "by the start of the title");
  Check(Ids(Match("web archive", "https://example.com/")) == "user.archive", "by a word inside the title");
  Check(Match("zzz").empty() && Match("").empty() && Match("   ").empty(), "nothing typed or nothing found: nothing");
  Check(Match("jira")[0].title == u"Jira Board" && Match("jira")[0].runnable && !Match("jira")[0].is_template, "a plain entry's row is its title and runs");
  // Typing what the built-in actions' scoring would also find: the order of the file breaks ties, scores follow command_bar_rank.h.
  Check(Match("board")[0].score == crescent::kCommandBarAliasScore, "an alias scores like a built-in action's alias");
  // @actions with nothing typed lists every entry that is offered.
  Check(Ids(Match("", "", /*list_all=*/true)) == "user.jira,user.github_search", "@actions with nothing typed lists the entries offered (not the one that needs a page of its site)");
  Check(Ids(Match("", "https://example.com/", true)) == "user.jira,user.github_search,user.archive", "…and the site's entry on its site");
  Check(Match("", "", false).empty(), "…but not anywhere else");

  // An alias of two entries finds both, in the file's order.
  Write(w.Commands(), R"({"commands": [
    {"id": "user.a", "title": "Alpha", "url": "https://a.example", "aliases": ["go"]},
    {"id": "user.b", "title": "Beta", "url": "https://b.example", "aliases": ["go"]}]})");
  Check(WaitUntil([&] { return Entries().size() == 2; }), "two entries");
  Check(Ids(Match("go")) == "user.a,user.b", "one alias, two entries, file order");
}

// ---- The site guard ----

void TheSiteGuard() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.archive", "title": "Archive", "url": "https://web.archive.org/web/{url}", "sites": ["example.com", "News.Example.org"]},
    {"id": "user.only", "title": "Only Here", "url": "https://x.example/", "sites": ["https://www.Example.net/anything"]},
    {"id": "user.any", "title": "Anywhere", "url": "https://y.example/"}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 3 && Entries()[0].sites == std::vector<std::string>({"example.com", "news.example.org"}) && Entries()[1].sites == std::vector<std::string>({"example.net"}),
        "sites are normalized the way Settings' Site is does (case, a pasted address, www.)");
  Check(Ids(Match("archive", "https://example.com/")) == "user.archive", "on the site");
  Check(Ids(Match("archive", "https://www.example.com/a/b?c#d")) == "user.archive", "on www. of it");
  Check(Ids(Match("archive", "https://deep.sub.example.com/")) == "user.archive", "on a subdomain");
  Check(Ids(Match("archive", "http://example.com:8080/")) == "user.archive", "on http and another port");
  Check(Ids(Match("archive", "https://news.example.org/")) == "user.archive", "the second site");
  Check(Ids(Match("archive", "https://notexample.com/")).empty(), "a look-alike site is not the site");
  Check(Ids(Match("archive", "https://example.com.evil.test/")).empty(), "a site that only starts with it is not the site");
  Check(Ids(Match("archive", "https://example.org/")).empty(), "another site is not offered");
  Check(Ids(Match("archive", "https://evil.test/?u=example.com")).empty(), "the site in the query is not the site");
  Check(Ids(Match("archive", "")).empty(), "no page, no guarded entry");
  Check(Ids(Match("only here", "https://example.net/")) == "user.only" && Ids(Match("only here", "https://example.com/")).empty(), "a guarded entry with no placeholder is guarded too");
  Check(Ids(Match("only here", "")).empty(), "…and is not offered without a page");
  Check(Ids(Match("anywhere", "")) == "user.any" && Ids(Match("anywhere", "https://example.com/")) == "user.any", "an unguarded entry is offered everywhere, with or without a page");
}

// ---- Entries that need a web page ----

void PageEntriesAreHiddenWithoutAWebPage() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.u", "title": "Use Url", "url": "https://t.example/?u={url}"},
    {"id": "user.h", "title": "Use Host", "url": "https://t.example/h/{host}"},
    {"id": "user.p", "title": "Plain", "url": "https://t.example/"}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 3 && Entries()[0].uses_page && Entries()[1].uses_page && !Entries()[2].uses_page, "{url} and {host} entries are marked");
  for (const char* page : {"", "chrome://settings/", "chrome://newtab/", "about:blank", "file:///tmp/x.html", "data:text/html,hi", "javascript:void(0)", "chrome-extension://abc/x.html",
                           "view-source:https://example.com/", "ftp://example.com/", "not a url"}) {
    const std::string typed = "use";
    Check(Ids(Match(typed, page)).empty(), std::string("{url} and {host} entries are hidden on \"") + page + "\"");
    Check(Ids(Match("plain", page)) == "user.p", std::string("a plain entry is offered on \"") + page + "\"");
    Check(Ids(Match("", page, true)) == "user.p", std::string("@actions lists only the plain one on \"") + page + "\"");
  }
  Check(Ids(Match("use", "https://example.com/")) == "user.u,user.h", "on a web page both are offered");
  Check(Ids(Match("use", "http://example.com/")) == "user.u,user.h", "…http too");
  Check(crescent::CommandPageURL(GURL("https://example.com/a")).is_valid() && !crescent::CommandPageURL(GURL("chrome://x/")).is_valid() && !crescent::CommandPageURL(GURL()).is_valid(),
        "CommandPageURL keeps only web pages");
}

// ---- Filling ----

std::string Filled(const config::CommandEntry& entry, const std::string& text, const std::string& page = "", std::string* problem = nullptr) {
  return crescent::FillCommandEntryURL(entry, W(text), crescent::CommandPageURL(GURL(page)), problem).spec();
}

void TemplatesAreFilledAndEscaped() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh", "git"]},
    {"id": "user.path", "title": "Wiki", "url": "https://wiki.example/w/{query}#top", "aliases": ["wiki"]},
    {"id": "user.both", "title": "Look Up", "url": "https://tools.example/{host}?u={url}&q={query}", "aliases": ["look"]},
    {"id": "user.page", "title": "Archive", "url": "https://web.archive.org/web/{url}"}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 4, "four entries");
  const config::CommandEntry& search = Entries()[0];
  // What is typed after the alias.
  std::vector<CommandEntryMatch> m = Match("gh crescent browser");
  Check(m.size() == 1 && m[0].id == "user.search" && m[0].text == u"crescent browser" && m[0].title == u"Search GitHub: crescent browser" && m[0].runnable && m[0].is_template &&
            m[0].score > crescent::kCommandBarNameStartScore,
        "alias + text: the row reads \"<title>: <text>\", runs, and leads");
  Check(Filled(search, "crescent browser") == "https://github.com/search?q=crescent%20browser", "a space is %20");
  m = Match("GH Crescent  Browser  ");
  Check(m.size() == 1 && m[0].text == u"Crescent  Browser" && m[0].runnable, "the alias in any case; the text keeps its capitals and inner spaces, trimmed at both ends");
  m = Match("git rust lang");
  Check(m.size() == 1 && m[0].text == u"rust lang", "the second alias works too");
  m = Match("gh\xE3\x80\x80x y");  // ideographic space, as CJK input types
  Check(m.size() == 1 && m[0].text == u"x y", "the ideographic space ends the alias as a space does");
  // The alias alone, or with only spaces.
  for (const char* typed : {"gh", "gh ", "GH  ", "git"}) {
    m = Match(typed);
    Check(m.size() == 1 && !m[0].runnable && m[0].text.empty() && m[0].title == u"Search GitHub: type what to search" && m[0].score <= crescent::kCommandBarAliasScore,
          std::string("\"") + typed + "\": the row says what to type, runs nothing and does not outrank a search");
  }
  Check(Filled(search, "").empty(), "no text: nothing to open");
  std::string problem;
  Check(Filled(search, "", "", &problem).empty() && problem == "it needs text after its alias", "…and says why");
  // By title it is the same row, without text.
  m = Match("search git");
  Check(m.size() == 1 && !m[0].runnable && m[0].title == u"Search GitHub: type what to search", "found by title: the row says what to type");
  // Not an alias: nothing leads.
  Check(Match("ghost stories").empty(), "a word that only starts like an alias is not the alias: nothing");
  Check(Match("xgh foo").empty(), "…nor does a longer word");

  // Escaping: one query component.
  struct { const char* typed; const char* escaped; } cases[] = {
      {"a b", "a%20b"},
      {"a&b=c", "a%26b%3Dc"},
      {"a#b", "a%23b"},
      {"a+b", "a%2Bb"},
      {"a/b?c", "a%2Fb%3Fc"},
      {"100%", "100%25"},
      {"<script>alert(1)</script>", "%3Cscript%3Ealert(1)%3C%2Fscript%3E"},
      {"caf\xC3\xA9", "caf%C3%A9"},
      {"\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xF0\x9F\x98\x80", "%E6%97%A5%E6%9C%AC%E8%AA%9E%20%F0%9F%98%80"},
      {"x\"y'z", "x%22y%27z"},
      {"back\\slash", "back%5Cslash"},
      {"semi;colon:at@sign", "semi%3Bcolon%3Aat%40sign"},
      {"{query}", "%7Bquery%7D"},
  };
  for (const auto& c : cases) {
    const std::string got = Filled(search, c.typed);
    Check(got == std::string("https://github.com/search?q=") + c.escaped, std::string("escaping ") + c.typed + ": " + got);
    // Whatever was typed comes back exactly when the value is read.
    const GURL url(got);
    const std::string q = std::string(url.query()).substr(2);
    Check(base::UnescapeURLComponent(q, base::UnescapeRule::SPACES | base::UnescapeRule::PATH_SEPARATORS | base::UnescapeRule::URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS |
                                              base::UnescapeRule::REPLACE_PLUS_WITH_SPACE) == std::string(c.typed) ||
              std::string(c.typed).find('+') != std::string::npos,
          std::string("round trip of ") + c.typed);
    Check(url.is_valid() && url.host() == "github.com" && url.path() == "/search" && !url.has_ref(), std::string("the host, path and no fragment are untouched by ") + c.typed);
  }
  // In the path and the fragment's neighbour: the text cannot leave its place.
  const config::CommandEntry& wiki = Entries()[1];
  const GURL path = GURL(Filled(wiki, "a/../../b#c?d"));
  Check(path.is_valid() && path.host() == "wiki.example" && path.ref() == "top" && path.path() == "/w/a%2F..%2F..%2Fb%23c%3Fd", "text in the path stays one path segment: " + path.spec());
  // The page.
  const config::CommandEntry& both = Entries()[2];
  // {url} is the page's address without its user name, password and the part after #; the rest is one escaped component.
  const std::string page = "https://user:secret@www.Example.com:8080/a b/c?d=e&f=g#h";
  Check(Filled(both, "x y", page) == "https://tools.example/www.example.com?u=https%3A%2F%2Fwww.example.com%3A8080%2Fa%2520b%2Fc%3Fd%3De%26f%3Dg&q=x%20y", "{host}, {url} and {query} together: " + Filled(both, "x y", page));
  Check(Filled(both, "x y", page).find("a%2520b%2Fc%3Fd%3De%26f%3Dg&") != std::string::npos, "the page's address is one escaped component");
  Check(Filled(both, "x", page).find("secret") == std::string::npos && Filled(both, "x", page).find("user") == std::string::npos && Filled(both, "x", page).find("%40") == std::string::npos,
        "{url} has no user name or password");
  Check(Filled(both, "x", page).find("%23") == std::string::npos && Filled(both, "x", "https://e.example/p#secret-fragment").find("fragment") == std::string::npos, "{url} has no fragment");
  Check(Filled(both, "x", "https://e.example/p#").find("%23") == std::string::npos, "…not even an empty one");
  Check(Filled(both, "x", "").empty(), "{url} with no page: nothing");
  Check(Filled(both, "x", "chrome://settings/").empty(), "{url} on a browser page: nothing");
  const config::CommandEntry& archive = Entries()[3];
  Check(Filled(archive, "", "https://example.com/a?b=c#d") == "https://web.archive.org/web/https%3A%2F%2Fexample.com%2Fa%3Fb%3Dc", "the archive example: " + Filled(archive, "", "https://example.com/a?b=c#d"));
  // A text can't change what a {url} entry opens, and a page can't change what a {query} entry opens: each is its own component.
  Check(GURL(Filled(archive, "", "https://example.com/?x=1&y=2")).host() == "web.archive.org", "the host stays the entry's");
  // Fragment of a long text: still fine.
  Check(!Filled(search, std::string(5000, 'a')).empty(), "a long text is escaped like a short one");
}

void AnAddressThatDoesNotComeOutValidDoesNothing() {
  World w;
  // The file is checked for its shape (a literal http(s) site), not parsed as a URL: a site GURL cannot read is found out when the entry runs.
  Write(w.Commands(), R"({"commands": [
    {"id": "user.broken", "title": "Broken", "url": "https://[not-an-address/{query}", "aliases": ["br"]},
    {"id": "user.fine", "title": "Fine", "url": "https://fine.example/{query}", "aliases": ["fi"]}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 2 && attached.Status()->warnings.empty(), "the loader does not run GURL over a template");
  std::string problem;
  Check(Filled(Entries()[0], "x", "", &problem).empty() && problem == "the address it makes is not a valid web address", "an invalid address is refused with its reason: " + problem);
  Check(!Filled(Entries()[1], "x").empty(), "the other entry is fine");
  Check(Match("br x").size() == 1 && Match("br x")[0].runnable, "the row still shows (the entry is checked when it runs, not when it is matched)");
  // Logged once for each entry and reason, and again after the file changes.
  CommandFileEntries::Get().LogRefusedOnce("user.broken", problem);
  CommandFileEntries::Get().LogRefusedOnce("user.broken", problem);
}

// ---- What the command bar itself does with the entries (the decisions are in command_file_entries.h and command_bar_rank.h; command_bar.cc only calls them) ----

std::vector<CommandEntryMatch> BarRows(const std::string& typed, const std::string& page, bool pane = false, bool private_window = false, bool actions_scope = false) {
  crescent::CommandBarEntryContext context;
  context.pane = pane;
  context.off_the_record = private_window;
  context.actions_scope = actions_scope;
  return crescent::CommandBarEntryRows(Entries(), context, W(typed), GURL(page));
}

// What Return would do on the row `typed` found first, on the tab that shows `page_now` (the page may be another one than when the row was found).
crescent::CommandEntryRun ReturnOn(const std::string& typed, const std::string& page_then, const std::string& page_now) {
  const std::vector<CommandEntryMatch> rows = BarRows(typed, page_then);
  if (rows.empty()) return {};
  return crescent::PlanCommandEntryRun(CommandFileEntries::Get().Find(rows[0].id), rows[0].runnable, rows[0].text, GURL(page_now));
}

void TheBarOffersAndRunsEntries() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.docs", "title": "Docs", "url": "https://docs.example/", "aliases": ["docs"]},
    {"id": "user.search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"]},
    {"id": "user.here", "title": "Only Here", "url": "https://here.example/{host}", "sites": ["example.com"]},
    {"id": "user.page", "title": "Use Page", "url": "https://archive.example/{url}"}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 4, "four entries");
  const std::string kHere = "https://example.com/a";

  // A split pane's bar has no place for a new tab: it offers nothing, with text or in @actions.
  Check(BarRows("docs", kHere, /*pane=*/true).empty() && BarRows("", kHere, true, false, /*actions_scope=*/true).empty(), "a split pane's bar offers no entry");
  Check(Ids(BarRows("docs", kHere)) == "user.docs", "…and a window's bar does");
  // @actions lists every entry that is offered here, none cut, and only that scope lists them with nothing typed.
  Check(Ids(BarRows("", kHere, false, false, true)) == "user.docs,user.search,user.here,user.page", "@actions lists every entry offered on its site");
  Check(Ids(BarRows("", "https://other.test/", false, false, true)) == "user.docs,user.search,user.page", "…not the one for another site");
  Check(Ids(BarRows("", "chrome://settings/", false, false, true)) == "user.docs,user.search", "…and not the ones that need a web page on a browser page");
  Check(BarRows("", kHere).empty(), "nothing typed outside @actions: nothing");
  // A private window offers the entries exactly as another window does.
  Check(Ids(BarRows("docs", kHere, false, /*private_window=*/true)) == Ids(BarRows("docs", kHere)) && Ids(BarRows("", kHere, false, true, true)) == Ids(BarRows("", kHere, false, false, true)),
        "a private window offers the same entries");

  // A row that cannot run runs nothing.
  const std::vector<CommandEntryMatch> needs_text = BarRows("gh", "");
  Check(needs_text.size() == 1 && !needs_text[0].runnable && ReturnOn("gh", "", "").kind == crescent::CommandEntryRun::Kind::kNothing, "a template with no text runs nothing");
  Check(ReturnOn("gh crescent", "", "").kind == crescent::CommandEntryRun::Kind::kOpen && ReturnOn("gh crescent", "", "").url.spec() == "https://github.com/search?q=crescent", "…and with text it opens the filled address");

  // The guard is checked again when the entry runs, against the tab as it is then.
  Check(Ids(BarRows("only here", kHere)) == "user.here", "the entry is offered on its site");
  crescent::CommandEntryRun run = ReturnOn("only here", kHere, kHere);
  Check(run.kind == crescent::CommandEntryRun::Kind::kOpen && run.url.spec() == "https://here.example/example.com", "…and runs there: " + run.url.spec());
  run = ReturnOn("only here", kHere, "https://other.test/");
  Check(run.kind == crescent::CommandEntryRun::Kind::kNothing && !run.url.is_valid() && !run.problem.empty(), "…and runs nothing after the page changed to another site: " + run.problem);
  run = ReturnOn("only here", kHere, "https://example.com.evil.test/");
  Check(run.kind == crescent::CommandEntryRun::Kind::kNothing, "…nor on a look-alike site");
  run = ReturnOn("only here", kHere, "chrome://settings/");
  Check(run.kind == crescent::CommandEntryRun::Kind::kNothing && run.problem == "it needs the tab to show a web page", "…nor on a browser page: " + run.problem);
  run = ReturnOn("only here", kHere, "");
  Check(run.kind == crescent::CommandEntryRun::Kind::kNothing, "…nor with no page");
  run = ReturnOn("only here", kHere, "https://sub.example.com/x");
  Check(run.kind == crescent::CommandEntryRun::Kind::kOpen, "…but on a subdomain of the site it does");
  // The same for an entry that only needs a web page.
  run = ReturnOn("use page", kHere, "chrome://newtab/");
  Check(run.kind == crescent::CommandEntryRun::Kind::kNothing, "{url} needs a web page when it runs too");
  run = ReturnOn("use page", kHere, "https://u:p@example.com/x?y#z");
  Check(run.kind == crescent::CommandEntryRun::Kind::kOpen && run.url.spec() == "https://archive.example/https%3A%2F%2Fexample.com%2Fx%3Fy", "…and fills it from the tab as it is now: " + run.url.spec());
  // And the pure function says no by itself.
  Check(crescent::FillCommandEntryURL(Entries()[2], u"", GURL("https://other.test/")).is_valid() == false && crescent::FillCommandEntryURL(Entries()[2], u"", GURL("https://example.com/")).is_valid(),
        "FillCommandEntryURL checks the guard itself");

  // The entry went away while the bar was open: nothing runs, and the bar rebuilds its list.
  const std::string id = BarRows("docs", "")[0].id;
  int notified = 0;
  auto subscription = CommandFileEntries::Get().Subscribe(base::BindRepeating([](int* count) { ++*count; }, base::Unretained(&notified)));
  Write(w.Commands(), R"({"commands": [{"id": "user.other", "title": "Other", "url": "https://other.example/", "aliases": ["oth"]}]})");
  Check(WaitUntil([&] { return Entries().size() == 1 && Entries()[0].id == "user.other"; }), "the file changes while the bar is open");
  Check(notified >= 1, "the bar's subscription is told, so it rebuilds its rows");
  Check(BarRows("docs", "").empty() && Ids(BarRows("oth", "")) == "user.other", "the rows the bar makes then are the new file's");
  Check(Ids(BarRows("", "", false, false, true)) == "user.other", "…also in @actions");
  Check(crescent::PlanCommandEntryRun(CommandFileEntries::Get().Find(id), true, u"", GURL()).kind == crescent::CommandEntryRun::Kind::kRebuild, "Return on an entry that has gone does nothing but rebuild the list");
  Check(crescent::PlanCommandEntryRun(CommandFileEntries::Get().Find(id), false, u"", GURL()).kind == crescent::CommandEntryRun::Kind::kNothing, "(a row that could not run still runs nothing)");

  // Where the page opens: Cmd+T opens a new tab; a blank window (Ctrl+Cmd+N) and Cmd+L use the tab the bar was opened for; Cmd, Cmd+Shift and Shift never do.
  using crescent::CommandBarDestination;
  using crescent::CommandBarOpenPlace;
  using crescent::CommandBarOpenPlaceFor;
  Check(CommandBarOpenPlaceFor(CommandBarDestination::kDefault, /*navigates_target=*/false, true) == CommandBarOpenPlace::kNewForegroundTab, "Cmd+T opens a new tab");
  Check(CommandBarOpenPlaceFor(CommandBarDestination::kDefault, true, true) == CommandBarOpenPlace::kTargetTab, "a blank window navigates its Start Page tab, which is left no leftover");
  Check(CommandBarOpenPlaceFor(CommandBarDestination::kDefault, true, false) == CommandBarOpenPlace::kNewForegroundTab, "…unless that tab is gone");
  Check(CommandBarOpenPlaceFor(CommandBarDestination::kBackgroundTab, true, true) == CommandBarOpenPlace::kBackgroundTab && CommandBarOpenPlaceFor(CommandBarDestination::kNewTab, true, true) == CommandBarOpenPlace::kNewForegroundTab &&
            CommandBarOpenPlaceFor(CommandBarDestination::kSplitView, true, true) == CommandBarOpenPlace::kSplitView,
        "Cmd, Cmd+Shift and Shift keep their places");
}

// ---- Ranking (the matching of the first word typed) ----

void ShortAliasesDoNotMatchTooMuch() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.go", "title": "Elsewhere", "url": "https://go.example/", "aliases": ["go"]},
    {"id": "user.google", "title": "Another Place", "url": "https://g.example/", "aliases": ["google"]},
    {"id": "user.search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"]},
    {"id": "user.docs", "title": "Docs Home", "url": "https://docs.example/"}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 4, "four entries");
  // The first word typed is the alias, or the start of one that has at least 3 letters.
  Check(Ids(Match("go")) == "user.go", "go is the alias go, not the start of google (2 letters)");
  Check(Ids(Match("g")) == "user.search" && Ids(Match("gh")) == "user.search", "one letter finds no alias (only the title \"Search GitHub\", at a word start)");
  Check(Ids(Match("goo")) == "user.google" && Ids(Match("googl")) == "user.google" && Ids(Match("google")) == "user.google", "3 letters or more are the start of an alias");
  Check(Match("goo")[0].score == crescent::kCommandBarAliasScore, "…scored as an alias");
  Check(Ids(Match("gooo")).empty() && Ids(Match("googles")).empty() && Ids(Match("goes")).empty(), "a word that is not the alias or the start of one finds nothing");
  // The alias followed by more words still finds the entry; the same letters stuck to other letters do not ("goes" above, "goat" here).
  Check(Ids(Match("go to the park")) == "user.go" && Ids(Match("google maps")) == "user.google", "the alias, a space and more words finds the entry");
  Check(Ids(Match("goat park")).empty(), "a word that only starts with the alias does not");
  Check(Ids(Match("go\xE3\x80\x80park")) == "user.go", "the ideographic space ends the alias as a space does");
  // A built-in action's alias may be a prefix of what is typed; an entry's must be the word.
  Check(Ids(Match("ghost")).empty() && Ids(Match("gh")) == "user.search", "gh is not found by ghost");
  // The title is found as it is for an action's name.
  Check(Ids(Match("docs")) == "user.docs" && Match("docs home")[0].score == crescent::kCommandBarNameStartScore, "a plain entry's exact title leads");
  // A template's exact title gives a row that runs nothing: it never leads the search.
  const std::vector<CommandEntryMatch> exact = Match("search github");
  Check(exact.size() == 1 && !exact[0].runnable && exact[0].score <= crescent::kCommandBarAliasScore, "a template's exact title cannot outrank the search it would otherwise be");
  const std::vector<CommandEntryMatch> prefix = Match("search");
  Check(prefix.size() == 1 && prefix[0].score <= crescent::kCommandBarAliasScore, "…nor its start");
  Check(Match("gh crescent")[0].score > crescent::kCommandBarNameStartScore, "…but a template with text after its alias does lead");
  // An alias is a word the bar does not turn into a search engine's keyword.
  Check(crescent::CommandEntriesHaveAlias(Entries(), u"gh") && crescent::CommandEntriesHaveAlias(Entries(), u"GH ") && crescent::CommandEntriesHaveAlias(Entries(), u"google") &&
            !crescent::CommandEntriesHaveAlias(Entries(), u"goo") && !crescent::CommandEntriesHaveAlias(Entries(), u"") && !crescent::CommandEntriesHaveAlias(Entries(), u"yt") &&
            !crescent::CommandEntriesHaveAlias(Entries(), u"@actions"),
        "an alias in the file is known to the bar's keyword check (it wins over an engine's keyword)");
}

// ---- Bad entries, bad files, live edits ----

void ABadEntryIsRefusedOnItsOwn() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.one", "title": "One", "url": "https://one.example"},
    {"id": "user.two", "title": "", "url": "https://two.example"},
    {"id": "crescent.three", "title": "Three", "url": "https://three.example"},
    {"id": "user.four", "title": "Four", "url": "ftp://four.example"},
    {"id": "user.five", "title": "Five", "url": "https://five.example/{nope}"},
    {"id": "user.six", "title": "Six", "url": "https://six.example", "colour": "red"},
    {"id": "user.seven", "title": "Seven", "url": "https://seven.example/{query}"},
    {"id": "user.eight", "title": "Eight", "url": "https://eight.example", "aliases": ["a", "b", "c", "d"]},
    {"id": "user.nine", "title": "Nine", "url": "https://nine.example"}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 2 && Entries()[0].id == "user.one" && Entries()[1].id == "user.nine", "only the two good entries apply");
  Check(Ids(Match("one")) == "user.one" && Ids(Match("nine")) == "user.nine" && Match("two").empty() && Match("three").empty() && Match("four").empty(), "…and the bad ones are not offered");
  const std::vector<std::string>& warnings = CommandFileEntries::Get().warnings();
  Check(warnings.size() == 7, "one warning for each bad entry: " + std::to_string(warnings.size()));
  Check(Has(warnings, "entry 2: title is empty") && Has(warnings, "entry 3: id \"crescent.three\" starts with \"crescent.\", which is only for changing an entry Crescent ships; start yours with \"user.\"") &&
            Has(warnings, "entry 4: url must start with https:// or http://") &&
            Has(warnings, "entry 5: url has {nope}, which isn't a placeholder; use {query}, {url} or {host}") &&
            Has(warnings, "entry 6: unknown key \"colour\"; use id, title, url, open, steps, run, provider, timeout, notify, secrets, aliases and sites") &&
            Has(warnings, "entry 7: uses {query} but has no aliases; add one (\"aliases\": [\"gh\"]), then type it, a space and what to fill in") &&
            Has(warnings, "entry 8: has 4 aliases; at most 3 are allowed"),
        "each warning reads as designed");
  Check(WaitUntil([&] { return attached.Status() && attached.Status()->warnings == warnings; }), "the service's status has them");
  Check(attached.Status()->state == config::FileState::kOk, "the file itself is fine");
  Check(WaitUntil([&] { return Read(w.Status()).find("entry 2: title is empty") != std::string::npos; }), "config-status.json has them");
  const std::string status_json = Read(w.Status());
  Check(status_json.find("\"name\": \"commands.jsonc\"") != std::string::npos && status_json.find("entry 8: has 4 aliases") != std::string::npos, "…under commands.jsonc");
  const config::StatusLine line = attached.service.status_line();
  Check(line.kind == config::StatusLine::Kind::kWarning && line.text.find("commands.jsonc: entry 2: title is empty") == 0 && line.text.find("(and 6 more)") != std::string::npos,
        "the status line (Settings > Advanced) shows the first one with the file's name: " + line.text);
}

void AFileThatStopsParsingKeepsTheLastGoodEntries() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.one", "title": "One", "url": "https://one.example"},
    {"id": "user.two", "title": "Two", "url": "https://two.example"}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 2, "two entries");
  // A half-saved edit: a missing comma on line 3.
  Write(w.Commands(), "{\"commands\": [\n  {\"id\": \"user.one\", \"title\": \"One\", \"url\": \"https://one.example\"}\n  {\"id\": \"user.three\", \"title\": \"Three\", \"url\": \"https://three.example\"}\n]}");
  Check(WaitUntil([&] { return attached.Status() && attached.Status()->state == config::FileState::kError; }), "the service sees the file as broken");
  Check(attached.Status()->error.line == 3 && attached.Status()->error.column == 3, "…at its line and column: " + std::to_string(attached.Status()->error.line) + ":" + std::to_string(attached.Status()->error.column));
  Settle(base::Milliseconds(150));
  Check(Entries().size() == 2 && Entries()[0].id == "user.one" && Entries()[1].id == "user.two", "the last good entries stay");
  Check(Ids(Match("two")) == "user.two", "…and are offered");
  const config::StatusLine line = attached.service.status_line();
  Check(line.kind == config::StatusLine::Kind::kProblem && line.text.find("commands.jsonc, line 3: expected , or ] after the item") == 0, "the status line names the file, line and why: " + line.text);
  Check(WaitUntil([&] { return Read(w.Status()).find("\"state\": \"error\"") != std::string::npos; }), "config-status.json says error");
  Check(Read(w.Status()).find("\"line\": 3") != std::string::npos && Read(w.Status()).find("\"column\": 3") != std::string::npos, "…with the line and column");
  // Fixed: the new entries apply.
  Write(w.Commands(), R"({"commands": [{"id": "user.three", "title": "Three", "url": "https://three.example"},]})");  // a trailing comma is fine
  Check(WaitUntil([&] { return attached.Status() && attached.Status()->state == config::FileState::kOk && Entries().size() == 1 && Entries()[0].id == "user.three"; }), "the fix applies");
  // Other broken things: an unterminated comment, bad UTF-8, a list at the top.
  for (const char* broken : {"{ /* never closed", "{\"commands\": [\"\xFF\"]}", "[1, 2]", "{\"commands\": [}"}) {
    Write(w.Commands(), broken);
    Check(WaitUntil([&] { return attached.Status() && attached.Status()->state == config::FileState::kError; }), std::string("broken: ") + broken);
    Check(Entries().size() == 1 && Entries()[0].id == "user.three", std::string("…the last good entries stay for: ") + broken);
    Write(w.Commands(), R"({"commands": [{"id": "user.three", "title": "Three", "url": "https://three.example"}]})");
    Check(WaitUntil([&] { return attached.Status() && attached.Status()->state == config::FileState::kOk; }), "…and the file is fine again");
  }
}

void LiveEditsAndADeletedFile() {
  World w;
  Attached attached(w.Options());
  Check(Entries().empty() && attached.Status()->state == config::FileState::kMissing, "no file: no entries");
  int notified = 0;
  auto subscription = CommandFileEntries::Get().Subscribe(base::BindRepeating([](int* count) { ++*count; }, base::Unretained(&notified)));
  Write(w.Commands(), R"({"commands": [{"id": "user.a", "title": "Alpha", "url": "https://a.example", "aliases": ["al"]}]})");
  Check(WaitUntil([&] { return Entries().size() == 1; }), "creating the file adds the entry");
  Check(notified >= 1, "…and tells the subscribers");
  Check(Ids(Match("al")) == "user.a", "…which finds it");
  const int after_first = notified;
  Write(w.Commands(), R"({"commands": [{"id": "user.a", "title": "Alpha 2", "url": "https://a2.example", "aliases": ["al"]}, {"id": "user.b", "title": "Beta", "url": "https://b.example"}]})");
  Check(WaitUntil([&] { return Entries().size() == 2 && Entries()[0].title == "Alpha 2"; }), "an edit changes the entries");
  Check(notified > after_first, "…and tells the subscribers");
  // An edit that changes nothing (a comment) tells nobody.
  const int before_comment = notified;
  Write(w.Commands(), R"(// a note
{"commands": [{"id": "user.a", "title": "Alpha 2", "url": "https://a2.example", "aliases": ["al"]}, {"id": "user.b", "title": "Beta", "url": "https://b.example"}]})");
  attached.ReadNow();
  Check(notified == before_comment && Entries().size() == 2, "a new comment changes no entry and tells nobody");
  // The file deleted: the shipped default (which has no entries) is all that is left.
  base::DeleteFile(w.Commands());
  Check(WaitUntil([&] { return Entries().empty(); }), "deleting the file removes its entries");
  Check(attached.Status()->state == config::FileState::kMissing && attached.Status()->warnings.empty(), "…and it is missing, not broken");
  // An empty file and a file of comments are fine.
  Write(w.Commands(), "");
  Check(WaitUntil([&] { return attached.Status()->state == config::FileState::kOk; }), "an empty file is fine");
  Write(w.Commands(), "// my commands will go here\n");
  attached.ReadNow();
  Check(attached.Status()->state == config::FileState::kOk && Entries().empty(), "a file of comments is fine");
  // A byte order mark (some editors write one).
  Write(w.Commands(), std::string("\xEF\xBB\xBF{\"commands\": [{\"id\": \"user.a\", \"title\": \"A\", \"url\": \"https://a.example\"}]}"));
  Check(WaitUntil([&] { return Entries().size() == 1; }), "a file that starts with a byte order mark is read");
}

void TheMergedFileIsTheShippedDefaultOverlaidByTheUsers() {
  World w;
  Write(w.Defaults().AppendASCII("commands.jsonc"), R"(// shipped
{"commands": [
  {"id": "crescent.docs", "title": "Docs", "url": "https://docs.example/", "aliases": ["docs"], "sites": ["docs.example"]},
  {"id": "crescent.wiki", "title": "Wiki", "url": "https://wiki.example/{query}", "aliases": ["wk"]}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 2 && attached.Status()->state == config::FileState::kMissing, "with no user file the shipped entries apply");
  Write(w.Commands(), R"({"commands": [
    {"id": "crescent.docs", "title": "My Docs", "aliases": ["d"]},
    {"id": "user.new", "title": "New", "url": "https://new.example/"}]})");
  Check(WaitUntil([&] { return Entries().size() == 3; }), "a user entry is added after the shipped ones");
  Check(Entries()[0].id == "crescent.docs" && Entries()[0].title == "My Docs" && Entries()[0].url == "https://docs.example/" && Entries()[0].aliases == std::vector<std::string>({"d"}) &&
            Entries()[0].sites == std::vector<std::string>({"docs.example"}) && Entries()[0].number == 1,
        "a user entry with a shipped id replaces it field by field: it keeps the keys it does not name");
  Check(Entries()[1].id == "crescent.wiki" && Entries()[2].id == "user.new" && Entries()[2].number == 2, "the order is the shipped entries, then the user's; a number is the place in the file it was written in");
  // A broken user file leaves the shipped entries, plus the last good ones.
  Write(w.Commands(), "{ not json");
  Check(WaitUntil([&] { return attached.Status()->state == config::FileState::kError; }), "broken");
  Check(Entries().size() == 3 && Entries()[0].title == "My Docs", "the last good merged value stays");
  // Removing the user file returns the shipped entries as they were.
  base::DeleteFile(w.Commands());
  Check(WaitUntil([&] { return Entries().size() == 2 && Entries()[0].title == "Docs"; }), "without a user file the shipped entries are back, unchanged");
}

// ---- Never written, and links ----

void TheFileIsNeverWrittenByCrescent() {
  World w;
  const std::string text = "// mine\n{\"commands\": []}\n";
  Write(w.Commands(), text);
  Attached attached(w.Options());
  bool done = false;
  config::WriteStatus status = config::WriteStatus::kOk;
  std::string message;
  attached.service.WriteValue("commands.jsonc", {"commands"}, config::Value::MakeArray(), base::BindOnce([](bool* done, config::WriteStatus* status, std::string* message, crescent::ConfigWriteResult r) {
                                *done = true;
                                *status = r.status;
                                *message = r.message;
                              }, &done, &status, &message));
  Check(WaitUntil([&] { return done; }), "the write is answered");
  Check(status == config::WriteStatus::kEditRefused && message.find("never changes it") != std::string::npos, "a write is refused: " + message);
  done = false;
  attached.service.RemoveValue("commands.jsonc", {"commands"}, base::BindOnce([](bool* done, config::WriteStatus* status, std::string* message, crescent::ConfigWriteResult r) {
                                 *done = true;
                                 *status = r.status;
                                 *message = r.message;
                               }, &done, &status, &message));
  Check(WaitUntil([&] { return done; }), "the removal is answered");
  Check(status == config::WriteStatus::kEditRefused, "a removal is refused");
  Check(Read(w.Commands()) == text, "the file's bytes are as they were");
  Check(!base::PathExists(w.Config().AppendASCII("commands.jsonc.bak")), "no backup was made");
  // Reading and watching write nothing either: no file in the folder but the one the person made.
  base::FileEnumerator files(w.Config(), false, base::FileEnumerator::FILES);
  int count = 0;
  for (base::FilePath p = files.Next(); !p.empty(); p = files.Next()) ++count;
  Check(count == 1, "the config folder holds only the person's file");
}

void ASymbolicLinkIsRead() {
  if (!crescent::SymbolicLinksAllowedForTesting("a linked commands.jsonc is read, noted and watched")) return;
  World w;
  const base::FilePath target = w.dir.GetPath().AppendASCII("dotfiles/commands.jsonc");
  Write(target, R"({"commands": [{"id": "user.link", "title": "Linked", "url": "https://link.example"}]})");
  base::CreateDirectory(w.Config());
  Check(crescent::MakeSymbolicLinkForTesting(target, w.Commands()), "made a link");
  Attached attached(w.Options());
  Check(attached.Status()->state == config::FileState::kSymlink && attached.Status()->symlink && Entries().size() == 1 && Entries()[0].id == "user.link", "a link is read and noted");
  Write(target, R"({"commands": [{"id": "user.link", "title": "Linked Again", "url": "https://link.example"}]})");
  Check(WaitUntil([&] { return Entries().size() == 1 && Entries()[0].title == "Linked Again"; }), "an edit of the link's target applies");
}

void TheLimits() {
  World w;
  std::string list;
  for (int i = 0; i < 205; ++i) {
    list += std::string(i ? "," : "") + "{\"id\": \"user.e" + std::to_string(i) + "\", \"title\": \"Entry " + std::to_string(i) + "\", \"url\": \"https://e.example/" + std::to_string(i) + "\"}";
  }
  Write(w.Commands(), "{\"commands\": [" + list + "]}");
  Attached attached(w.Options());
  Check(Entries().size() == 200 && attached.Status()->warnings.size() == 1 && attached.Status()->warnings[0] == "only the first 200 entries are used; the other 5 are ignored", "at most 200 entries");
  Write(w.Commands(), "{\"commands\": [{\"id\": \"user.long\", \"title\": \"Long\", \"url\": \"https://e.example/" + std::string(2048, 'a') + "\"}]}");
  Check(WaitUntil([&] { return Entries().empty() && !attached.Status()->warnings.empty(); }) && attached.Status()->warnings[0] == "entry 1: url is longer than 2048 bytes", "a url over 2048 bytes is refused");
  Write(w.Commands(), std::string(1024 * 1024 + 1, ' '));
  Check(WaitUntil([&] { return attached.Status()->state == config::FileState::kTooLarge; }), "a file over 1 MiB is not read");
}

// ---- An open, steps or run entry is a row of the bar like a url entry: found, planned, and told why it waits ----

const char kProgramsOff[] = "Turn on Run my programs in Settings > Advanced";

// The rows of the bar with the words the browser gives an entry that cannot run now: the switch (`refusal`) and the places a path needs.
std::vector<CommandEntryMatch> WaitingRows(const std::string& typed, const std::string& page, const std::string& refusal, const config::CommandContext& places, bool list_all = false) {
  crescent::CommandBarEntryContext context;
  context.actions_scope = list_all;
  return crescent::CommandBarEntryRows(Entries(), context, W(typed), GURL(page), nullptr, std::string_view(),
                                       [refusal, places](const config::CommandEntry& entry) { return crescent::CommandEntryWaitText(entry, Entries(), refusal, places); });
}

crescent::CommandPlanFacts PlanFacts(const std::u16string& title, bool private_window) {
  crescent::CommandPlanFacts facts;
  facts.title = title;
  facts.off_the_record = private_window;
  facts.entries = &Entries();
  return facts;
}

void NewKindsAreRows() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.board", "title": "Team Board", "url": "https://board.example/", "aliases": ["gh"]},
    {"id": "user.split_board", "title": "Board in a split", "open": {"url": "https://board.example/split", "in": "split"}, "aliases": ["zz"]},
    {"id": "user.board_chain", "title": "Board chain", "steps": ["user.board", {"wait_ms": 100}], "aliases": ["yy"]},
    {"id": "user.board_run", "title": "Board script", "run": ["scripts/board"], "aliases": ["xx"]},
    {"id": "user.page_note", "title": "Note Page", "run": ["scripts/note", "{url}", "{title}"], "aliases": ["nn"]},
    {"id": "user.plain_open", "title": "Plain open", "open": "https://plain.example/{title}", "aliases": ["pp"]},
    {"id": "user.docs_folder", "title": "Docs folder", "open": {"path": "{path:docs}"}, "aliases": ["df"]},
    {"id": "user.find_note", "title": "Find Note", "run": ["scripts/find", "{query}"], "aliases": ["fn"]}]})");
  Attached attached(w.Options());
  Check(Entries().size() == 8 && attached.Status() && attached.Status()->warnings.empty(), "a url, an open, a steps and a run entry are good entries");
  if (Entries().size() != 8) return;  // nothing below can be read from a shorter list
  Check(Entries()[1].kind == config::CommandKind::kOpen && Entries()[2].kind == config::CommandKind::kSteps && Entries()[3].kind == config::CommandKind::kRun, "…of their own kinds");
  Check(Entries()[2].steps.size() == 2 && Entries()[2].steps[1].kind == config::StepKind::kWait && Entries()[2].url.empty() && config::CommandRunsFromKey(Entries()[2]),
        "…and the chain keeps both its steps and is run by the browser");

  // They are found like any entry: by alias, by title, listed in @actions.
  Check(Ids(Match("zz")) == "user.split_board" && Ids(Match("yy")) == "user.board_chain" && Ids(Match("xx")) == "user.board_run", "an open, steps or run entry is matched by its alias");
  const std::string by_title = Ids(Match("board"));
  for (const char* id : {"user.board", "user.split_board", "user.board_chain", "user.board_run"}) Check(by_title.find(id) != std::string::npos, std::string("…and by a word of its title: ") + id);
  // An entry that uses the page is offered only on a web page; the others always.
  Check(Match("", "", /*list_all=*/true).size() == 7 && Match("", "https://example.com/", true).size() == 8, "@actions lists them all, the one that needs a web page only on a web page");
  Check(Ids(BarRows("", "", false, false, /*actions_scope=*/true)).find("user.board_run") != std::string::npos, "the bar's rows are the same");
  Check(crescent::CommandEntriesHaveAlias(Entries(), W("zz")) && crescent::CommandEntriesHaveAlias(Entries(), W("yy")) && crescent::CommandEntriesHaveAlias(Entries(), W("xx")),
        "…and their alias takes a search engine's keyword away, as a url entry's does");

  // Return plans each kind.
  const GURL page("https://example.com/path");
  const auto plan = [&](size_t index, const std::u16string& text = u"", const std::u16string& title = u"Hello World", bool private_window = false) {
    return crescent::PlanCommandEntryRun(&Entries()[index], /*runnable=*/true, text, page, PlanFacts(title, private_window));
  };
  Check(plan(0).kind == crescent::CommandEntryRun::Kind::kOpen && plan(0).url.spec() == "https://board.example/", "Return on a url entry opens its page");
  Check(plan(1).kind == crescent::CommandEntryRun::Kind::kPlaced, "…on an open entry that names `in` it has the actions run it");
  Check(plan(2).kind == crescent::CommandEntryRun::Kind::kSteps, "…on a steps entry it runs the chain");
  Check(plan(3).kind == crescent::CommandEntryRun::Kind::kRun, "…on a run entry it runs the program");
  Check(plan(5).kind == crescent::CommandEntryRun::Kind::kOpen && plan(5).url.spec() == "https://plain.example/Hello%20World", "…on an open entry with no place it opens the page, with {title} escaped: " + plan(5).url.spec());
  Check(plan(5, u"", u"A & B/c").url.spec() == "https://plain.example/A%20%26%20B%2Fc" && plan(5, u"", u"").url.spec() == "https://plain.example/",
        "…a title that has & and / stays one piece of the path, and an empty title is a value");
  Check(plan(6).kind == crescent::CommandEntryRun::Kind::kPlaced, "…an open entry with a path has the actions run it");
  // A private or guest window does not hand the page's text to a program.
  const crescent::CommandEntryRun private_note = plan(4, u"", u"Hello", /*private_window=*/true);
  Check(private_note.kind == crescent::CommandEntryRun::Kind::kNothing && private_note.problem == "it is not offered in a private window", "a run that uses {url} and {title} is not run in a private window: " + private_note.problem);
  const crescent::CommandEntryRun private_open = plan(5, u"", u"Hello", /*private_window=*/true);
  Check(private_open.kind == crescent::CommandEntryRun::Kind::kOpen && private_open.url.spec() == "https://plain.example/Hello", "…but an open that uses {title} opens its page there: " + private_open.problem);
  Check(plan(0, u"", u"Hello", true).kind == crescent::CommandEntryRun::Kind::kOpen && plan(2, u"", u"Hello", true).kind == crescent::CommandEntryRun::Kind::kSteps &&
            plan(3, u"", u"Hello", true).kind == crescent::CommandEntryRun::Kind::kRun && plan(1, u"", u"Hello", true).kind == crescent::CommandEntryRun::Kind::kPlaced,
        "…while a url entry, a chain of those, a run and an open that use none of it work there as anywhere");
  Check(BarRows("nn", "https://example.com/", false, /*private_window=*/true).empty() && !BarRows("nn", "https://example.com/", false, false).empty(), "the bar does not offer such an entry in a private window");
  Check(Ids(BarRows("zz", "", false, true)) == "user.split_board" && Ids(BarRows("board", "", false, true)).find("user.board_run") != std::string::npos, "…and offers every other one");
  Check(Ids(BarRows("pp", "", false, true)) == "user.plain_open" && Ids(BarRows("pp", "", false, false)) == "user.plain_open", "…an open that uses {title} among them");
  // A search run: like a template, it waits for text.
  const std::vector<CommandEntryMatch> needs = Match("fn");
  Check(needs.size() == 1 && !needs[0].runnable && needs[0].is_template && needs[0].title == u"Find Note: type what to search", "a run that uses {query} says what to type");
  const std::vector<CommandEntryMatch> typed = Match("fn budget plan");
  Check(typed.size() == 1 && typed[0].runnable && typed[0].text == u"budget plan" && typed[0].title == u"Find Note: budget plan", "…and runs with the text after its alias");
  Check(crescent::PlanCommandEntryRun(&Entries()[7], typed[0].runnable, typed[0].text, page, PlanFacts(u"", false)).kind == crescent::CommandEntryRun::Kind::kRun, "…as a run");
  Check(crescent::PlanCommandEntryRun(&Entries()[7], needs[0].runnable, needs[0].text, page, PlanFacts(u"", false)).kind == crescent::CommandEntryRun::Kind::kNothing, "…and does nothing without");

  // A row that cannot run says why after its title, and runs nothing.
  config::CommandContext places;
  places.home = "/srv/home";
  places.downloads = "/srv/home/Downloads";
  places.documents = "/srv/home/Documents";
  places.desktop = "/srv/home/Desktop";
  places.config_folder = "/srv/home/.config/crescent";  // scripts/board resolves here; the browser always gives it (command_bar.cc)
  const std::vector<CommandEntryMatch> off = WaitingRows("xx", "", kProgramsOff, places);
  Check(off.size() == 1 && !off[0].runnable && off[0].waits == "turn on Run my programs" && off[0].title == u"Board script: turn on Run my programs", "a run says to turn on Run my programs while it is off: " + base::UTF16ToUTF8(off.empty() ? u"" : off[0].title));
  Check(crescent::PlanCommandEntryRun(&Entries()[3], off[0].runnable, off[0].text, page, PlanFacts(u"", false)).kind == crescent::CommandEntryRun::Kind::kNothing, "…and Return on it runs nothing");
  const std::vector<CommandEntryMatch> on = WaitingRows("xx", "", "", places);
  Check(on.size() == 1 && on[0].runnable && on[0].waits.empty() && on[0].title == u"Board script", "…and it is a plain row once programs can run");
  const std::vector<CommandEntryMatch> platform = WaitingRows("xx", "", "programs run on macOS and Linux for now", places);
  Check(platform.size() == 1 && platform[0].title == u"Board script: programs run on macOS and Linux for now", "…on Windows it says programs run on macOS and Linux for now");
  Check(WaitingRows("zz", "", kProgramsOff, places)[0].runnable && WaitingRows("yy", "", kProgramsOff, places)[0].runnable && WaitingRows("gh", "", kProgramsOff, places)[0].runnable,
        "an open, a chain with no program and a url entry do not wait for the switch");
  const std::vector<CommandEntryMatch> no_place = WaitingRows("df", "", "", places);
  Check(no_place.size() == 1 && !no_place[0].runnable && no_place[0].title == u"Docs folder: choose a folder for `docs` on this computer", "a path that names a place this computer lacks waits: " + base::UTF16ToUTF8(no_place.empty() ? u"" : no_place[0].title));
  places.paths = {{"docs", "/srv/docs"}};
  Check(WaitingRows("df", "", "", places)[0].runnable, "…and runs once local/paths.toml names it");
  const std::vector<CommandEntryMatch> note_off = WaitingRows("fn budget", "", kProgramsOff, places);
  Check(note_off.size() == 1 && !note_off[0].runnable && note_off[0].title == u"Find Note: turn on Run my programs", "a search run that waits says why, not what to type");

  // The row of one entry listed whole (a group of menus.toml) follows the same rules.
  crescent::CommandMatchOptions options;
  options.wait_text = [&](const config::CommandEntry& entry) { return crescent::CommandEntryWaitText(entry, Entries(), kProgramsOff, places); };
  const std::optional<CommandEntryMatch> listed = crescent::CommandEntryListRow(Entries()[3], GURL(), Entries(), options);
  Check(listed && !listed->runnable && listed->waits == "turn on Run my programs", "a listed row says why it waits");
  options.off_the_record = true;
  Check(!crescent::CommandEntryListRow(Entries()[4], page, Entries(), options).has_value() && crescent::CommandEntryListRow(Entries()[3], page, Entries(), options).has_value(),
        "…and a private window does not list an entry that hands the page's text on");

  // The address of an open page: every value is one piece of it.
  config::OpenSpec spec;
  spec.url = "https://site.example/{host}/{query}/{url}/{title}";
  spec.uses_query = true;
  spec.uses_page = true;
  spec.uses_title = true;
  std::string problem;
  const GURL filled = crescent::FillOpenSpecURL(spec, u"a b", GURL("https://user:pw@example.com/p?q=1#frag"), u"T #1", &problem);
  Check(filled.spec() == "https://site.example/example.com/a%20b/https%3A%2F%2Fexample.com%2Fp%3Fq%3D1/T%20%231", "an open's address is filled and escaped: " + filled.spec());
  Check(!crescent::FillOpenSpecURL(spec, u"", GURL("https://example.com/"), u"T", &problem).is_valid() && problem == "it needs text after its alias", "…with no text it says so: " + problem);
  Check(!crescent::FillOpenSpecURL(spec, u"x", GURL("chrome://settings/"), u"T", &problem).is_valid() && problem == "it needs the tab to show a web page", "…and with no web page it says so: " + problem);
}

// ---- The programs config-status.json lists ----

// The item of `programs` for `id`, from the status file; none while there is no such item.
std::optional<base::DictValue> ProgramStatus(const World& w, const std::string& id) {
  const std::optional<base::DictValue> status = base::JSONReader::ReadDict(Read(w.Status()), base::JSON_PARSE_RFC);
  const base::ListValue* programs = status ? status->FindList("programs") : nullptr;
  if (!programs) return std::nullopt;
  for (const base::Value& item : *programs) {
    const base::DictValue* program = item.GetIfDict();
    const std::string* found = program ? program->FindString("id") : nullptr;
    if (found && *found == id) return program->Clone();
  }
  return std::nullopt;
}

// Why the status says `id` does not run; "-" while it is not listed, empty when it would run.
std::string Skipped(const World& w, const std::string& id) {
  const std::optional<base::DictValue> program = ProgramStatus(w, id);
  if (!program) return "-";
  const std::string* skipped = program->FindString("skipped");
  return skipped ? *skipped : std::string();
}

// DeclarePrograms: what config-status.json says follows the Run my programs switch and local/paths.toml, asks the disk about the path a run would start, and an answer that
// comes back late does not replace a newer one.
void TheDeclaredProgramsFollowTheSwitchAndThePlaces() {
#if BUILDFLAG(IS_POSIX)
  World w;
  const base::FilePath tools = w.dir.GetPath().AppendASCII("tools");
  Check(base::CreateDirectory(tools) && base::SetPosixFilePermissions(tools, 0755), "a folder of tools");
  const base::FilePath note = tools.AppendASCII("note");
  Check(base::WriteFile(note, "#!/bin/sh\nexit 0\n") && base::SetPosixFilePermissions(note, 0755), "a program in it");
  Write(w.Commands(), R"({"commands": [{"id": "user.tool", "title": "Tool", "run": ["{path:tools}/note"]}]})");
  Check(base::SetPosixFilePermissions(w.Config(), 0755) && base::SetPosixFilePermissions(w.Commands(), 0644), "a file only this user writes");
  Check(base::CreateDirectory(w.Config().AppendASCII("local")), "the local folder");
  const std::string no_place = "choose a folder for `tools` on this computer";
  const std::string switch_off = config::kProgramsSwitchMessage;

  crescent::ScriptRunner::Get().SetAllowed(false);
  {
    Attached attached(w.Options());
    Check(WaitUntil([&] { return Skipped(w, "user.tool") == no_place; }), "with no place for `tools` the status says to choose one: " + Skipped(w, "user.tool"));

    // A paths change: the place is named. The switch is still off.
    Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\ntools = \"" + tools.value() + "\"\n");
    Check(WaitUntil([&] { return Skipped(w, "user.tool") == switch_off; }), "local/paths.toml names it, and then the switch is what stops it: " + Skipped(w, "user.tool"));

    // A switch change (settings_services.cc declares again when the pref changes). The disk is asked about the resolved path, not the one with {path:tools} in it.
    crescent::ScriptRunner::Get().SetAllowed(true);
    CommandFileEntries::Get().DeclarePrograms();
    Check(WaitUntil([&] { return Skipped(w, "user.tool").empty(); }), "with the switch on the program would run: " + Skipped(w, "user.tool"));
    const std::optional<base::DictValue> listed = ProgramStatus(w, "user.tool");
    Check(listed && listed->FindString("program") && *listed->FindString("program") == "{path:tools}/note", "the status gives the program as it is written");

    // A stale answer. The first call looks at the disk on a pool thread; the switch goes off and the second call answers at once. The first one's answer reaches this
    // thread only when the loop runs, after the second's, and says the program would run: it is dropped.
    CommandFileEntries::Get().DeclarePrograms();
    crescent::ScriptRunner::Get().SetAllowed(false);
    CommandFileEntries::Get().DeclarePrograms();
    base::ThreadPoolInstance::Get()->FlushForTesting();
    Settle(base::Milliseconds(300));
    base::ThreadPoolInstance::Get()->FlushForTesting();
    Check(Skipped(w, "user.tool") == switch_off, "an answer that comes after a newer one changes nothing: " + Skipped(w, "user.tool"));
  }
  crescent::ScriptRunner::Get().SetAllowed(false);
#endif
}

// Every program the status lists, as kind:id, sorted and joined with commas; empty while there is no list.
std::string ProgramsListed(const World& w) {
  const std::optional<base::DictValue> status = base::JSONReader::ReadDict(Read(w.Status()), base::JSON_PARSE_RFC);
  const base::ListValue* programs = status ? status->FindList("programs") : nullptr;
  if (!programs) return std::string();
  std::vector<std::string> listed;
  for (const base::Value& item : *programs) {
    const base::DictValue* program = item.GetIfDict();
    const std::string* kind = program ? program->FindString("kind") : nullptr;
    const std::string* id = program ? program->FindString("id") : nullptr;
    if (kind && id) listed.push_back(*kind + ":" + *id);
  }
  std::ranges::sort(listed);
  return base::JoinString(listed, ",");
}

// commands.jsonc and live-folders.toml each declare programs under their own kind: telling one kind leaves the other listed, whichever file changes, with the switch
// off (the list is told at once) and on (the disk is looked at first, on a pool thread).
void TheProgramsOfCommandsAndLiveFoldersAreListedTogether() {
  World w;
  const base::FilePath live = w.Config().AppendASCII(config::kLiveFoldersFileName);
  const auto command = [](const std::string& id) { return R"({"id": ")" + id + R"(", "title": "Tool", "run": ["scripts/tool"]})"; };
  const auto folder = [](const std::string& id) { return "[live." + id + "]\nname = \"Folder\"\nspace = \"Work\"\nrun = [\"scripts/feed\"]\n"; };
  const auto lists = [&w](const std::string& expected) {
    const bool found = WaitUntil([&] { return ProgramsListed(w) == expected; });
    Check(found, "config-status.json lists " + expected + ": " + ProgramsListed(w));
  };
  Write(w.Commands(), R"({"commands": [)" + command("user.a") + "]}");
  Write(live, folder("review"));
  crescent::ScriptRunner::Get().SetAllowed(false);
  {
    crescent::LiveFolderFileEntries& folders = crescent::LiveFolderFileEntries::Get();
    folders.ResetForTesting();
    Attached attached(w.Options());
    folders.Attach(&attached.service);
    lists("command:user.a,live_folder:review");

    Write(w.Commands(), R"({"commands": [)" + command("user.a") + "," + command("user.b") + "]}");
    lists("command:user.a,command:user.b,live_folder:review");
    Write(live, folder("review") + folder("reading"));
    lists("command:user.a,command:user.b,live_folder:reading,live_folder:review");

    crescent::ScriptRunner::Get().SetAllowed(true);
    Write(w.Commands(), R"({"commands": [)" + command("user.b") + "]}");
    lists("command:user.b,live_folder:reading,live_folder:review");
    Check(Skipped(w, "user.b") != config::kProgramsSwitchMessage, "with the switch on the disk was asked about the command's program: " + Skipped(w, "user.b"));

    // A provider's own program is listed as a provider's, and what its Return runs as a command's; both go when the entry does.
    Write(w.Commands(), R"({"commands": [{"id": "user.find", "title": "Find", "aliases": ["f"], "provider": {"run": ["scripts/find"]}, "run": ["scripts/open", "{value}"]}]})");
    lists("command:user.find,live_folder:reading,live_folder:review,provider:user.find");

    Write(w.Commands(), R"({"commands": []})");
    lists("live_folder:reading,live_folder:review");
    Write(w.Commands(), R"({"commands": [)" + command("user.a") + "]}");
    lists("command:user.a,live_folder:reading,live_folder:review");
    Write(live, "");
    lists("command:user.a");
    folders.Detach(&attached.service);
    folders.ResetForTesting();
  }
  crescent::ScriptRunner::Get().SetAllowed(false);
}

// local/commands.jsonc: an entry only this computer has is offered, one with a shared id takes its place whole, each program is listed with the file that declares it and
// held to that file's owner check, and without the file the shared entries are back.
void TheCommandsOfThisComputer() {
  World w;
  const base::FilePath local = w.Config().AppendASCII("local/commands.jsonc");
  Write(w.Commands(), R"({"commands": [
    {"id": "user.board", "title": "Board", "url": "https://shared.example/", "aliases": ["bo"]},
    {"id": "user.tool", "title": "Tool", "run": ["scripts/tool"]}]})");
  crescent::ScriptRunner::Get().SetAllowed(false);
  {
    Attached attached(w.Options());
    Check(Ids(Match("bo")) == "user.board" && Match("here").empty(), "the shared entries");
    int notified = 0;
    const base::CallbackListSubscription subscription = CommandFileEntries::Get().Subscribe(base::BindRepeating([](int* count) { ++*count; }, base::Unretained(&notified)));
    Write(local, R"({"commands": [
      {"id": "user.board", "title": "Here", "url": "https://local.example/"},
      {"id": "user.mine", "title": "Mine", "run": ["scripts/mine"], "aliases": ["mi"]}]})");
    Check(WaitUntil([&] { return Ids(Match("mi")) == "user.mine"; }), "an entry that only local/commands.jsonc has is offered: " + Ids(Match("mi")));
    Check(notified == 1, "and who follows the entries is told once");
    const config::CommandEntry* const board = CommandFileEntries::Get().Find("user.board");
    Check(board && board->title == "Here" && board->url == "https://local.example/" && board->aliases.empty(), "the local entry with a shared id is used, with nothing of the shared one");
    const auto file_of = [&w](const std::string& id) {
      const std::optional<base::DictValue> listed = ProgramStatus(w, id);
      const std::string* const file = listed ? listed->FindString("file") : nullptr;
      return file ? *file : std::string("-");
    };
    Check(WaitUntil([&] { return file_of("user.mine") == "local/commands.jsonc"; }), "its program is listed with the file that declares it: " + file_of("user.mine"));
    Check(file_of("user.tool") == "commands.jsonc", "and a shared one with the shared file: " + file_of("user.tool"));
#if BUILDFLAG(IS_POSIX)
    // Who may change which file: others can write local/commands.jsonc, so what it declares does not run. The shared file's program does.
    const base::FilePath scripts = w.Config().AppendASCII("scripts");
    for (const char* name : {"mine", "tool"}) {
      Write(scripts.AppendASCII(name), "#!/bin/sh\nexit 0\n");
      Check(base::SetPosixFilePermissions(scripts.AppendASCII(name), 0755), "a program");
    }
    for (const base::FilePath& folder : {w.Config(), scripts, local.DirName()}) Check(base::SetPosixFilePermissions(folder, 0755), "a folder only this user writes");
    Check(base::SetPosixFilePermissions(w.Commands(), 0644) && base::SetPosixFilePermissions(local, 0666), "one file that others can write");
    crescent::ScriptRunner::Get().SetAllowed(true);
    CommandFileEntries::Get().DeclarePrograms();
    const std::string refused = "local/commands.jsonc can be changed by other users of this computer, so its programs do not run";
    Check(WaitUntil([&] { return Skipped(w, "user.mine") == refused; }), "its programs do not run, and the reason names the file: " + Skipped(w, "user.mine"));
    Check(Skipped(w, "user.tool").empty(), "the shared file's program still does: " + Skipped(w, "user.tool"));
    crescent::ScriptRunner::Get().SetAllowed(false);
#endif
    base::DeleteFile(local);
    Check(WaitUntil([&] { return Ids(Match("bo")) == "user.board" && Match("mi").empty(); }), "without the file the shared entry is back, and the other is gone");
    const config::CommandEntry* const again = CommandFileEntries::Get().Find("user.board");
    Check(again && again->url == "https://shared.example/", "with its own address");
    Check(WaitUntil([&] { return file_of("user.mine") == "-"; }), "and so is its program");
  }
  crescent::ScriptRunner::Get().SetAllowed(false);
}

// ---- The brief's examples, the shipped default, the browser's start ----

void ShippedDefaultSetsNothing() {
  if (ShippedDefault().empty()) {
    Check(false, "no --shipped-defaults=<path> given");
    return;
  }
  World w;
  const std::string shipped = Read(ShippedDefault());
  Check(!shipped.empty(), "the shipped default can be read");
  Write(w.Defaults().AppendASCII("commands.jsonc"), shipped);
  Attached attached(w.Options());
  const config::FileStatus* status = attached.Status();
  Check(status && status->state == config::FileState::kMissing && status->defaults_error.empty() && status->warnings.empty(), "the shipped default is read and has no warning");
  const config::Value* merged = attached.service.merged("commands.jsonc");
  Check(merged && merged->size() == 1 && merged->Find("commands") && merged->Find("commands")->IsArray() && merged->Find("commands")->size() == 0, "…and sets an empty list");
  Check(Entries().empty() && CommandFileEntries::Get().warnings().empty(), "no entry, no warning");
  Check(attached.service.status_line().kind == config::StatusLine::Kind::kNoFiles, "the status line says there are no config files yet");

  // The examples in its comments, uncommented, are good entries. url ones open a page; open, steps and run are run by command_actions.h; the provider one is a row of the
  // bar that says what to type (command_providers.h runs it).
  std::string examples;
  size_t pos = 0;
  while (pos < shipped.size()) {
    size_t end = shipped.find('\n', pos);
    if (end == std::string::npos) end = shipped.size();
    const std::string line = shipped.substr(pos, end - pos);
    pos = end + 1;
    if (line.starts_with("    // { \"id\"")) examples += line.substr(7) + "\n";
  }
  Write(w.Commands(), "{\"commands\": [\n" + examples + "]}");
  Check(WaitUntil([&] { return Entries().size() == 8; }) && attached.Status()->warnings.empty(), "the examples in the shipped default's comments are eight good entries");
  // "board" is the alias of the Jira example and a word of the title of the split example: the open entry is a row of the bar like any other, so both are found, the alias first.
  const std::vector<CommandEntryMatch> board = Match("board");
  Check(Ids(Match("gh crescent")) == "user.github_search" && Ids(board) == "user.jira,user.open_split" && board[0].score == crescent::kCommandBarAliasScore &&
            Ids(Match("archive", "https://example.com/")) == "user.archive",
        "…and the url ones still open: " + Ids(board));
  const config::CommandEntry* standup = nullptr;
  for (const config::CommandEntry& entry : Entries()) {
    if (entry.id == "user.standup") standup = &entry;
  }
  Check(standup && standup->kind == config::CommandKind::kSteps && standup->url.empty(), "a steps example is resolved and has no page");
  const crescent::CommandEntryRun chain_run = crescent::PlanCommandEntryRun(standup, true, {}, GURL("https://example.com/"));
  Check(chain_run.kind == crescent::CommandEntryRun::Kind::kSteps, "the browser runs a steps entry");
  // The provider example is a row too: by its title or alias it says what to type and runs nothing; its alias beats a search engine's keyword; with its alias, a space and
  // text it is the provider the bar asks, and its own row gives way to the program's.
  const config::CommandEntry* issues = nullptr;
  for (const config::CommandEntry& entry : Entries()) {
    if (entry.id == "user.issues") issues = &entry;
  }
  Check(issues && issues->kind == config::CommandKind::kProvider && issues->url.empty() && !config::CommandRunsFromKey(*issues), "a provider example is resolved, and no key runs it");
  if (issues && !issues->aliases.empty()) {
    const std::u16string alias = base::UTF8ToUTF16(issues->aliases.front());
    const std::vector<CommandEntryMatch> found = crescent::MatchCommandEntries(Entries(), alias, GURL(), false);
    Check(Ids(found) == "user.issues" && !found[0].runnable && found[0].title == base::UTF8ToUTF16(issues->title) + u": type what to search",
          "by its alias a provider is one row that says what to type: " + Ids(found));
    Check(crescent::CommandEntriesHaveAlias(Entries(), alias), "its alias beats a search engine's keyword");
    crescent::CommandMatchOptions shows;
    shows.provider_rows = true;
    std::u16string query;
    const config::CommandEntry* asked = crescent::CommandProviderAsked(Entries(), alias + u" login bug", GURL(), nullptr, shows, &query);
    Check(asked == issues && query == u"login bug", "with its alias, a space and text the provider is asked");
    Check(crescent::MatchCommandEntries(Entries(), alias + u" login bug", GURL(), false, nullptr, {}, shows).empty(), "and has no row of its own then");
  } else {
    Check(false, "the provider example has an alias");
  }
  const crescent::CommandEntryRun provider_run = crescent::PlanCommandEntryRun(issues, true, {}, GURL("https://example.com/"));
  Check(provider_run.kind == crescent::CommandEntryRun::Kind::kNothing && provider_run.problem == "a provider runs only from a row of its list", "with no row nothing runs: " + provider_run.problem);
  // The comment tells what the file says it does: the words in it are the words of the checks.
  for (const char* phrase : {"{query}", "{url}", "{host}", "\"aliases\"", "\"sites\"", "user.", "200 entries", "2048 bytes", "steps", "provider"})
    Check(shipped.find(phrase) != std::string::npos, std::string("the shipped default's comment mentions ") + phrase);
  Check(shipped.find("Mac") == std::string::npos || shipped.find("macOS") != std::string::npos, "it says \"macOS\", not \"Mac\"");
}

void StartBrowserServiceAttachesTheEntries() {
  World w;
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  Check(ConfigService::Get() == nullptr, "no browser service yet");
  command_line->AppendSwitchPath(crescent::kConfigDirSwitch, w.Config());
  Write(w.Commands(), kBriefExample);
  crescent::FileSettings::Get().ResetForTesting();
  crescent::LinkFileRoutes::Get().ResetForTesting();
  CommandFileEntries::Get().ResetForTesting();
  ConfigService::StartBrowserService(w.UserData());
  Check(ConfigService::Get() != nullptr && ConfigService::Get()->config_folder() == w.Config(), "the browser's service runs on the switch's folder");
  Check(WaitUntil([&] { return ConfigService::Get()->loaded(); }), "the first load arrives");
  Check(Entries().size() == 3, "the entries are the file's");
  Write(w.Commands(), R"({"commands": [{"id": "user.a", "title": "Alpha", "url": "https://a.example"}]})");
  Check(WaitUntil([&] { return Entries().size() == 1; }), "and a live edit of the file applies");
  ConfigService::StopBrowserService();
  Settle(base::Milliseconds(100));
  Check(ConfigService::Get() == nullptr, "stopped");
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);
  crescent::FileSettings::Get().ResetForTesting();
  crescent::LinkFileRoutes::Get().ResetForTesting();
  CommandFileEntries::Get().ResetForTesting();
}

}  // namespace

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  CHECK(base::i18n::InitializeICU());  // GURL's IDNA tables
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  ShippedDefault() = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("shipped-defaults");
  base::test::TaskEnvironment task_environment;
  EntriesAreOfferedAndMatched();
  TheSiteGuard();
  PageEntriesAreHiddenWithoutAWebPage();
  TemplatesAreFilledAndEscaped();
  AnAddressThatDoesNotComeOutValidDoesNothing();
  TheBarOffersAndRunsEntries();
  ShortAliasesDoNotMatchTooMuch();
  ABadEntryIsRefusedOnItsOwn();
  AFileThatStopsParsingKeepsTheLastGoodEntries();
  LiveEditsAndADeletedFile();
  TheMergedFileIsTheShippedDefaultOverlaidByTheUsers();
  TheFileIsNeverWrittenByCrescent();
  ASymbolicLinkIsRead();
  TheLimits();
  NewKindsAreRows();
  TheDeclaredProgramsFollowTheSwitchAndThePlaces();
  TheProgramsOfCommandsAndLiveFoldersAreListedTogether();
  TheCommandsOfThisComputer();
  ShippedDefaultSetsNothing();
  StartBrowserServiceAttachesTheEntries();
  printf("commands file: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
