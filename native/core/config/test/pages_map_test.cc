// Copyright 2026 Crescent Authors. MIT License.
// Tests for your own pages' portable half (pages_map.h): page ids and folder selection, every key of page.toml and of each kind of section with its limits and its
// warnings, the addresses a section may fetch, what a page needs, the HTML check, what a script prints and a mod sets, hostile input, and that the shipped example reads
// cleanly. The argument is the shipped example page.toml.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/pages_map.h"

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

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += line + " | ";
  return out;
}

std::string Repeated(const std::string& text, size_t count) {
  std::string out;
  out.reserve(text.size() * count);
  for (size_t i = 0; i < count; ++i) out += text;
  return out;
}

PageFile Read(const std::string& text, const std::string& id = "morning") { return ReadPageFile(id, text); }

// A page that loads, with exactly these warnings (each a part of the line, in order).
void Warns(const std::string& text, const std::vector<std::string>& parts, const std::string& what) {
  const PageFile file = Read(text);
  Check(file.ok, what + ": it loads (" + file.error + ")");
  bool same = file.warnings.size() == parts.size() && file.more_warnings == 0;
  for (size_t i = 0; same && i < parts.size(); ++i) same = Has(file.warnings[i], parts[i]);
  Check(same, what + ": warnings " + Joined(file.warnings) + ", want parts " + Joined(parts));
}
void Clean(const std::string& text, const std::string& what) { Warns(text, {}, what); }

// One section: `lines` are its keys. The page has no other.
std::string Section(const std::string& lines) { return "[[section]]\n" + lines + "\n"; }
// What the page holds when the one section is left out for `part`.
void SectionLeftOut(const std::string& lines, const std::string& part, const std::string& what) {
  const PageFile file = Read(Section(lines));
  Check(file.ok && file.sections.empty() && file.warnings.size() == 1 && Has(file.warnings[0], part), what + ": " + Joined(file.warnings) + ", want a part " + part);
}
PageSection OnlySection(const std::string& lines, const std::string& what) {
  const PageFile file = Read(Section(lines));
  Check(file.ok && file.sections.size() == 1 && file.warnings.empty(), what + ": the section reads cleanly: " + Joined(file.warnings));
  return file.sections.empty() ? PageSection() : file.sections[0];
}

// ---- Ids ----

void Ids() {
  g_section = "ids";
  for (const char* good : {"morning", "a", "0", "a-b", "9-lives", "x1-y2-z3", "abcdefghijklmnopqrstuvwxyz012345"}) Check(IsPageId(good), std::string("page id ") + good);
  for (const char* bad : {"", "-a", "A", "Morning", "a_b", "a.b", "a b", "a/b", "..", ".hidden", "é", "abcdefghijklmnopqrstuvwxyz0123456"}) Check(!IsPageId(bad), std::string("not a page id: ") + bad);
  Check(IsPageId("-") == false && IsPageId("a-") == true, "a trailing hyphen is the theme rule's too");

  for (const char* good : {"alex.pomodoro", "a.b", "alex-1.pomo-doro", "0.0"}) Check(IsPageModId(good), std::string("mod id ") + good);
  for (const char* bad : {"", "alex", ".b", "a.", "a.b.c", "-a.b", "a.-b", "Alex.pomodoro", "alex.Pomodoro", "a_b.c", "alex.pomodoro-abcdefghijklmnopqrstuvwxyz0123456"}) {
    Check(!IsPageModId(bad), std::string("not a mod id: ") + bad);
  }
  Check(IsPageRef("morning") && IsPageRef("mod:alex.dashboard"), "a page ref");
  Check(!IsPageRef("") && !IsPageRef("mod:") && !IsPageRef("mod:alex") && !IsPageRef("MOD:alex.b") && !IsPageRef("mod:Alex.b") && !IsPageRef("other:alex.b"), "not a page ref");

}

// ---- Folders ----

void Folders() {
  g_section = "folders";
  PageFolders folders = SelectPageFolders({"weekend", "morning", ".DS_Store", ".git", "Not A Page", "-x"});
  Check(folders.read == std::vector<std::string>({"morning", "weekend"}), "read, in byte order: " + Joined(folders.read));
  Check(folders.skipped.size() == 2, "two skipped, hidden ones in silence");
  Check(folders.skipped[0].name.empty() && folders.skipped[0].position == 1 && Has(folders.skipped[0].reason, "1 to 32 of a-z, 0-9 and -"), "the reason names the rule; the name is not shown, its place is");
  Check(folders.skipped[1].name.empty() && folders.skipped[1].position == 4, "the other one, with its place in the sorted listing (hidden names count)");
  CheckEq(PageFolderSkipLabel(folders.skipped[1]), "entry 4 of pages/", "told by its place");
  folders = SelectPageFolders({"weekend", "Not A Page", "notes.txt", "morning"}, false, {5, 2, 3, 9});
  Check(folders.skipped.size() == 2 && folders.skipped[0].position == 2 && folders.skipped[1].position == 3, "the places the caller gave are kept");

  std::vector<std::string> names;
  for (int i = 0; i < 20; ++i) names.push_back("p" + std::string(i < 10 ? "0" : "") + std::to_string(i));
  folders = SelectPageFolders(names);
  Check(folders.read.size() == kMaxPages && folders.read.front() == "p00" && folders.read.back() == "p15", "the first 16 by name are read");
  Check(folders.skipped.size() == 4 && folders.skipped[0].name == "p16" && folders.skipped[0].position == 17 && Has(folders.skipped[0].reason, "at most 16 pages are read"), "the rest are skipped with the reason; a name that is an id may be shown");
  CheckEq(PageFolderSkipLabel(folders.skipped[0]), "pages/p16", "a name that is an id");
  CheckEq(PageFolderSkipLabel(PageFolderSkip{"", 0, "x"}), "pages/", "a line about several");
  Check(SelectPageFolders({"a"}, false).skipped.empty(), "nothing to say");
  Check(folders.unread.size() == 4 && folders.unread[0] == "p16" && folders.unread[3] == "p19", "the pages left out by the limit are all kept in `unread`");
  names.clear();
  for (int i = 0; i < 60; ++i) names.push_back("q" + std::string(i < 10 ? "0" : "") + std::to_string(i));
  folders = SelectPageFolders(names);
  Check(folders.unread.size() == 44 && folders.unread.back() == "q59" && folders.skipped.size() == kMaxSkippedPageFolders + 1, "even those the skips do not list: " + std::to_string(folders.unread.size()));
  folders = SelectPageFolders({"a"}, true);
  Check(folders.skipped.size() == 1 && folders.skipped[0].name.empty() && Has(folders.skipped[0].reason, "more than 256 entries"), "a listing that was cut short says so");

  // Many bad names: the first 16 are listed, then one line.
  names.clear();
  for (int i = 0; i < 40; ++i) names.push_back("BAD" + std::to_string(i));
  folders = SelectPageFolders(names);
  Check(folders.read.empty() && folders.skipped.size() == kMaxSkippedPageFolders + 1 && Has(folders.skipped.back().reason, "24 more folders"), "bad names are cut at 16 and counted");
  // Names with a line break are shown safely.
  folders = SelectPageFolders({"a\nb", "token=abc"});
  Check(folders.skipped.size() == 2 && folders.skipped[0].name.empty() && folders.skipped[1].name.empty(), "a name that is not an id is not shown, whatever it holds");
  for (const PageFolderSkip& skip : folders.skipped) Check(!Has(PageFolderSkipLabel(skip) + skip.reason, "token") && !Has(PageFolderSkipLabel(skip) + skip.reason, "abc"), "no name in the label or the reason");
}

// ---- The page's own keys ----

void PageKeys() {
  g_section = "page keys";
  PageFile file = Read("");
  Check(file.ok && file.id == "morning" && file.title == "morning" && file.columns == 1 && file.refresh_seconds == 15 * 60 && file.sections.empty() && file.warnings.empty(),
        "an empty file is a page with the defaults, titled by its id");
  file = Read("v = 1\ntitle = \"  Good morning  \"\ncolumns = 3\nrefresh = \"5m\"\n");
  Check(file.ok && file.title == "Good morning" && file.columns == 3 && file.refresh_seconds == 300 && file.warnings.empty(), "every key");
  for (int columns : {1, 2, 3}) Check(Read("columns = " + std::to_string(columns) + "\n").columns == columns, "columns " + std::to_string(columns));
  Warns("columns = 0\n", {"columns must be a whole number from 1 to 3"}, "columns 0");
  Warns("columns = 4\n", {"columns must be a whole number from 1 to 3"}, "columns 4");
  Warns("columns = \"2\"\n", {"columns must be a whole number from 1 to 3, without quotes"}, "columns in quotes");
  Warns("columns = 2.0\n", {"columns must be a whole number"}, "columns a float");
  Check(Read("columns = 9\n").columns == 1, "a wrong columns is the default");

  Check(Read("refresh = \"24h\"\n").refresh_seconds == 24 * 3600 && Read("refresh = \"1d\"\n").refresh_seconds == 24 * 3600 && Read("refresh = \"300s\"\n").refresh_seconds == 300,
        "refresh from 5m to 24h in any unit");
  Warns("refresh = \"4m\"\n", {"refresh must be from 5m to 24h"}, "refresh under 5m");
  Warns("refresh = \"299s\"\n", {"refresh must be from 5m to 24h"}, "refresh 299s");
  Warns("refresh = \"25h\"\n", {"refresh must be from 5m to 24h"}, "refresh over 24h");
  Warns("refresh = \"2d\"\n", {"refresh must be from 5m to 24h"}, "refresh 2d");
  Warns("refresh = 15\n", {"refresh must be a length of time in quotes"}, "refresh without quotes");
  Warns("refresh = \"15 minutes\"\n", {"refresh must be a length of time in quotes"}, "refresh in words");
  Warns("refresh = \"1h30m\"\n", {"refresh must be a length of time"}, "two units");
  Check(Read("refresh = \"1m\"\n").refresh_seconds == 15 * 60, "a wrong refresh is the default");

  Warns("title = \"\"\n", {"title is empty"}, "empty title");
  Warns("title = 3\n", {"title must be text in quotes"}, "title not text");
  Warns("title = \"a\\nb\"\n", {"title has a line break"}, "title with a line break");
  Warns("title = \"" + std::string(201, 'x') + "\"\n", {"title is longer than 200 bytes"}, "a long title");
  Clean("title = \"" + std::string(200, 'x') + "\"\n", "a title of 200 bytes");
  Check(Read("title = \"\"\n").title == "morning", "a wrong title is the id");

  Clean("v = 1\n", "v = 1");
  Warns("v = 0\n", {"v must be 1"}, "v = 0");
  Warns("v = \"1\"\n", {"v must be 1"}, "v in quotes");
  Warns("v = 1.0\n", {"v must be 1"}, "v a float");
  Warns("colums = 2\n", {"an unknown key; a page takes v, title, columns, refresh and [[section]]"}, "a misspelled key");
  Warns("sections = []\n", {"an unknown key"}, "sections is not section");
  Warns("[extra]\nx = 1\n", {"an unknown key"}, "an unknown table");
  Warns("section = 3\n", {"section must be written [[section]]"}, "section not a list");
  Warns("[section]\nid = \"a\"\nkind = \"feed\"\n", {"section must be written [[section]]"}, "section as one table");
  Warns("section = [1, 2]\n", {"section 1: must be a table", "section 2: must be a table"}, "section items that are not tables");

  // Not loaded.
  file = ReadPageFile("morning", std::nullopt);
  Check(!file.ok && file.error == "the folder has no page.toml" && file.error_line == 0, "no page.toml");
  file = Read("title = \n");
  Check(!file.ok && file.error_line == 1 && file.error_column > 0 && !file.error.empty(), "a parse error has a line and a column: " + file.error);
  file = Read("v = 1\n\n[[section]\nid = \"a\"\n");
  Check(!file.ok && file.error_line == 3, "a parse error on line 3 says line 3, not " + std::to_string(file.error_line));
  file = Read("v = 2\n");
  Check(!file.ok && Has(file.error, "later version of Crescent") && !Has(file.error, "2") && file.error_line == 0, "v = 2 is for a later version, and the value is not repeated: " + file.error);
  file = Read("v = 8675309\n");
  Check(!file.ok && !Has(file.error, "8675309") && Has(file.error, "later version"), "a big v is not repeated either: " + file.error);
  Check(!Read("v = 1000000\n").ok, "v = 1000000");
  Check(Read("v = 0\n").ok && Read("v = -3\n").ok, "a v below 1 is a warning, not a refusal");
  file = Read(std::string(kMaxPageFileBytes + 1, ' '));
  Check(!file.ok && Has(file.error, "larger than 64 KiB"), "over 64 KiB");
  file = Read("# " + std::string(kMaxPageFileBytes - 3, 'x') + "\n");
  Check(file.ok, "a file of exactly 64 KiB is read");
  file = Read(std::string("title = \"a\xC3") + "\"\n");
  Check(!file.ok && file.error_line == 1, "invalid UTF-8 is a parse error");
  file = Read(std::string("title = \"a\0b\"\n", 13));
  Check(!file.ok, "a NUL in a string is a parse error");
  file = Read("\xEF\xBB\xBFtitle = \"x\"\n");
  Check(file.ok && file.title == "x", "a byte order mark is passed over");
}

// ---- Sections ----

void SectionBasics() {
  g_section = "sections";
  SectionLeftOut("kind = \"feed\"\nfeed = \"https://example.com/f\"", "section 1: needs an id", "no id");
  SectionLeftOut("id = 3\nkind = \"feed\"", "section 1: an id has a-z, 0-9, _ and - only", "id not text");
  SectionLeftOut("id = \"Bad Id\"\nkind = \"feed\"", "section 1: an id has a-z", "a bad id");
  SectionLeftOut("id = \"" + std::string(49, 'a') + "\"\nkind = \"feed\"", "an id has a-z", "an id of 49 bytes");
  OnlySection("id = \"" + std::string(48, 'a') + "\"\nkind = \"html\"\nfile = \"a.html\"", "an id of 48 bytes");
  SectionLeftOut("id = \"a\"", "section 1: needs a kind: unwatched, quotes, calendar, feed, script, html or mod", "no kind");
  SectionLeftOut("id = \"a\"\nkind = \"video\"", "section 1: kind must be unwatched, quotes, calendar, feed, script, html or mod", "an unknown kind");
  SectionLeftOut("id = \"a\"\nkind = 4", "kind must be", "kind not text");
  SectionLeftOut("id = \"a\"\nkind = \"Feed\"", "kind must be", "kind in capitals");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/f\"\nshow = 5\nsho = 3", "an unknown key for a feed section, which takes id, kind, title, feed, show and refresh",
                 "a misspelled key leaves the section out");
  SectionLeftOut("id = \"a\"\nkind = \"html\"\nfile = \"a.html\"\nfeed = \"https://example.com/f\"", "an unknown key for a html section, which takes id, kind, title and file", "a key of another kind");
  SectionLeftOut("id = \"a\"\nkind = \"mod\"\nmod = \"a.b\"\nrefresh = \"10m\"", "an unknown key for a mod section", "refresh on a mod section");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"x\"\nrefresh = \"10m\"", "an unknown key for a script section", "refresh on a script section (it has every)");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/f\"\nevery = \"10m\"", "an unknown key", "every on a feed section");

  // The page still draws: the other sections stay.
  PageFile file = Read(Section("id = \"a\"\nkind = \"feed\"\nfeed = \"http://example.com/f\"") + Section("id = \"b\"\nkind = \"html\"\nfile = \"b.html\"") + Section("id = \"c\"\nkind = \"nope\""));
  Check(file.ok && file.sections.size() == 1 && file.sections[0].id == "b" && file.warnings.size() == 2, "one good section among two bad ones");
  Check(Has(file.warnings[0], "section 1: feed must be an https address") && Has(file.warnings[1], "section 3: kind must be"), "each warning names the section and its id: " + Joined(file.warnings));
  Check(file.Find("b") != nullptr && file.Find("a") == nullptr, "Find");

  // The same id twice: the second is left out.
  file = Read(Section("id = \"a\"\nkind = \"html\"\nfile = \"a.html\"") + Section("id = \"a\"\nkind = \"html\"\nfile = \"b.html\""));
  Check(file.sections.size() == 1 && file.sections[0].file == "a.html" && file.warnings.size() == 1 && Has(file.warnings[0], "section 2: the id is used by a section above"), "a duplicate id");
  // The id of a section that was left out is free again.
  file = Read(Section("id = \"a\"\nkind = \"nope\"") + Section("id = \"a\"\nkind = \"html\"\nfile = \"a.html\""));
  Check(file.sections.size() == 1 && file.warnings.size() == 1, "an id of a section that was left out is free");

  // Titles.
  PageSection section = OnlySection("id = \"a\"\nkind = \"html\"\nfile = \"a.html\"\ntitle = \"  Note  \"", "title");
  CheckEq(section.title, "Note", "a section's title is trimmed");
  SectionLeftOut("id = \"a\"\nkind = \"html\"\nfile = \"a.html\"\ntitle = \"\"", "title is empty", "an empty section title");
  SectionLeftOut("id = \"a\"\nkind = \"html\"\nfile = \"a.html\"\ntitle = \"a\\u202eb\"", "title has a line break or another control character", "a bidirectional control in a title");
  Check(OnlySection("id = \"a\"\nkind = \"html\"\nfile = \"a.html\"", "no title").title.empty(), "no title is empty");

  // 24 sections.
  std::string text;
  for (int i = 0; i < 26; ++i) text += Section("id = \"s" + std::to_string(i) + "\"\nkind = \"html\"\nfile = \"a.html\"");
  file = Read(text);
  Check(file.ok && file.sections.size() == kMaxPageSections && file.sections.back().id == "s23", "at most 24 sections");
  Check(file.warnings.size() == 2 && Has(file.warnings[0], "section 25: at most 24 sections are used; this one is ignored"), "the rest are said: " + Joined(file.warnings));
  // The limit counts the sections that read cleanly.
  text = Section("id = \"bad\"\nkind = \"nope\"");
  for (int i = 0; i < 24; ++i) text += Section("id = \"s" + std::to_string(i) + "\"\nkind = \"html\"\nfile = \"a.html\"");
  file = Read(text);
  Check(file.sections.size() == 24 && file.warnings.size() == 1, "a section that is left out does not use up the limit");
  // The warnings are cut at 20.
  text.clear();
  for (int i = 0; i < 30; ++i) text += Section("id = \"s" + std::to_string(i) + "\"\nkind = \"nope\"");
  file = Read(text);
  Check(file.warnings.size() == kMaxPageWarnings && file.more_warnings == 10 && file.sections.empty(), "20 warnings and the count of the rest");
}

void SectionKinds() {
  g_section = "section kinds";
  // unwatched
  PageSection s = OnlySection("id = \"pint\"\nkind = \"unwatched\"\nfeed = \"https://www.youtube.com/@cheekypint\"\nshow = 1", "unwatched");
  Check(s.kind == SectionKind::kUnwatched && s.address == "https://www.youtube.com/@cheekypint" && s.host == "www.youtube.com" && s.show == 1 && s.refresh_seconds == 900, "unwatched");
  s = OnlySection("id = \"a\"\nkind = \"unwatched\"\nfeed = \"https://example.com/f\"", "unwatched defaults");
  Check(s.show == 5, "show defaults to 5");
  for (int show : {1, 10}) Check(OnlySection("id = \"a\"\nkind = \"unwatched\"\nfeed = \"https://example.com/f\"\nshow = " + std::to_string(show), "show").show == show, "show " + std::to_string(show));
  for (const char* show : {"0", "11", "-1", "\"3\"", "2.5", "true"}) {
    SectionLeftOut(std::string("id = \"a\"\nkind = \"unwatched\"\nfeed = \"https://example.com/f\"\nshow = ") + show, "show must be a whole number from 1 to 10, without quotes", std::string("show = ") + show);
  }
  SectionLeftOut("id = \"a\"\nkind = \"unwatched\"", "needs feed: the feed's address", "no feed");
  s = OnlySection("id = \"a\"\nkind = \"unwatched\"\nfeed = \"https://example.com/f\"\nrefresh = \"5m\"", "own refresh");
  Check(s.refresh_seconds == 300, "a section's own refresh");
  Check(Read("refresh = \"30m\"\n" + Section("id = \"a\"\nkind = \"unwatched\"\nfeed = \"https://example.com/f\"")).sections[0].refresh_seconds == 1800, "the page's refresh is the default");
  SectionLeftOut("id = \"a\"\nkind = \"unwatched\"\nfeed = \"https://example.com/f\"\nrefresh = \"1m\"", "refresh must be from 5m to 24h", "a section's refresh under 5m");

  // feed
  s = OnlySection("id = \"hn\"\nkind = \"feed\"\nfeed = \"https://news.ycombinator.com/rss\"\nshow = 50", "feed");
  Check(s.kind == SectionKind::kFeed && s.show == 50 && s.host == "news.ycombinator.com", "feed show 50");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/f\"\nshow = 51", "show must be a whole number from 1 to 50", "feed show 51");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/f\"\nshow = 0", "show must be a whole number from 1 to 50", "feed show 0");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"", "needs feed", "feed without feed");

  // quotes
  s = OnlySection("id = \"stocks\"\nkind = \"quotes\"\nsymbols = [\"AAPL\", \"BRK.B\", \"^GSPC\", \"EURUSD=X\", \"BTC-USD\", \"0700.HK\", \"NASDAQ:AAPL\"]\nsource = \"script:quotes\"", "quotes");
  Check(s.symbols.size() == 7 && s.source == SectionSource::kScript && s.source_name == "quotes" && s.refresh_seconds == 900, "quotes from a script");
  s = OnlySection("id = \"stocks\"\nkind = \"quotes\"\nsymbols = [\"AAPL\"]\nsource = \"mod:alex.stocks\"\nrefresh = \"1h\"", "quotes from a mod");
  Check(s.source == SectionSource::kMod && s.source_name == "alex.stocks" && s.refresh_seconds == 3600, "quotes from a mod");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsource = \"script:q\"", "needs symbols", "no symbols");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = []\nsource = \"script:q\"", "symbols must be a list of 1 to 12 texts in quotes", "empty symbols");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = \"AAPL\"\nsource = \"script:q\"", "symbols must be a list", "symbols as text");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"A\", \"B\", \"C\", \"D\", \"E\", \"F\", \"G\", \"H\", \"I\", \"J\", \"K\", \"L\", \"M\"]\nsource = \"script:q\"", "1 to 12", "13 symbols");
  Check(Read(Section("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"A\", \"B\", \"C\", \"D\", \"E\", \"F\", \"G\", \"H\", \"I\", \"J\", \"K\", \"L\"]\nsource = \"script:q\"")).sections.size() == 1, "12 symbols");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"A B\"]\nsource = \"script:q\"", "symbols has an item that is not a symbol", "a space in a symbol");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"\"]\nsource = \"script:q\"", "an item that is not a symbol", "an empty symbol");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"" + std::string(25, 'A') + "\"]\nsource = \"script:q\"", "an item that is not a symbol", "a symbol of 25 bytes");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [3]\nsource = \"script:q\"", "an item that is not a symbol", "a symbol that is a number");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"A/B\"]\nsource = \"script:q\"", "an item that is not a symbol", "a slash in a symbol");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"AAPL\"]", "needs source", "no source");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"AAPL\"]\nsource = \"yahoo\"", "there is no built-in source of quotes", "a source that is neither");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"AAPL\"]\nsource = \"mod:alex\"", "source must be", "a source with a bad mod id");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"AAPL\"]\nsource = \"script:../x\"", "source is not the name of a file in scripts/", "a source with a path");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"AAPL\"]\nsource = \"script:.hidden\"", "never run: its name starts with a dot", "a hidden script as a source");
  SectionLeftOut("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"AAPL\"]\nsource = 3", "source must be", "a source that is a number");

  // calendar
  s = OnlySection("id = \"today\"\nkind = \"calendar\"\nics = \"{secret:CALENDAR_ICS}\"\ndays = 14", "calendar");
  Check(s.ics_secret == "CALENDAR_ICS" && s.address.empty() && s.host.empty() && s.days == 14, "a calendar by secret");
  s = OnlySection("id = \"today\"\nkind = \"calendar\"\nics = \"https://calendar.example.com/a/b.ics?x=1\"", "calendar by address");
  Check(s.address == "https://calendar.example.com/a/b.ics?x=1" && s.host == "calendar.example.com" && s.days == 1 && s.ics_secret.empty(), "a calendar by address, one day");
  for (const char* days : {"0", "15", "\"1\"", "-1"}) {
    SectionLeftOut(std::string("id = \"a\"\nkind = \"calendar\"\nics = \"https://example.com/a.ics\"\ndays = ") + days, "days must be a whole number from 1 to 14", std::string("days = ") + days);
  }
  SectionLeftOut("id = \"a\"\nkind = \"calendar\"", "needs ics", "no ics");
  SectionLeftOut("id = \"a\"\nkind = \"calendar\"\nics = \"webcal://example.com/a.ics\"", "ics must be an https address", "webcal is not https");
  SectionLeftOut("id = \"a\"\nkind = \"calendar\"\nics = \"{secret:calendar}\"", "ics takes {secret:NAME} only as the whole value", "a secret name in lower case");
  SectionLeftOut("id = \"a\"\nkind = \"calendar\"\nics = \"https://example.com/{secret:KEY}.ics\"", "ics takes no placeholder except {secret:NAME} as the whole value", "a secret inside an address");
  SectionLeftOut("id = \"a\"\nkind = \"calendar\"\nics = \"{secret:A}\\nx\"", "ics takes {secret:NAME} only as the whole value", "a secret with more after a line break");
  SectionLeftOut("id = \"a\"\nkind = \"calendar\"\nics = \"{secret:A}{secret:B}\"", "ics takes {secret:NAME} only as the whole value", "two secrets");
  SectionLeftOut("id = \"a\"\nkind = \"calendar\"\nics = \"{path:x}\"", "ics takes no placeholder except {secret:NAME}", "another placeholder");
  s = OnlySection("id = \"a\"\nkind = \"calendar\"\nics = \"  {secret:A1}  \"", "a secret with spaces around it");
  Check(s.ics_secret == "A1", "the spaces are trimmed");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = \"{secret:A}\"", "feed takes no placeholder", "a feed takes no secret");

  // script
  s = OnlySection("id = \"ci\"\nkind = \"script\"\nrun = \"ci-status\"\nevery = \"5m\"", "script");
  Check(s.run == "ci-status" && s.every_seconds == 300, "script");
  s = OnlySection("id = \"ci\"\nkind = \"script\"\nrun = \"ci-status\"", "script, no every");
  Check(s.every_seconds == 900, "every defaults to the page's refresh");
  Check(Read("refresh = \"1h\"\n" + Section("id = \"ci\"\nkind = \"script\"\nrun = \"x\"")).sections[0].every_seconds == 3600, "every follows the page's refresh");
  Check(OnlySection("id = \"ci\"\nkind = \"script\"\nrun = \"x\"\nevery = \"30s\"", "30s").every_seconds == 30 && OnlySection("id = \"ci\"\nkind = \"script\"\nrun = \"x\"\nevery = \"24h\"", "24h").every_seconds == 86400,
        "every from 30s to 24h");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"x\"\nevery = \"29s\"", "every must be from 30s to 24h", "every 29s");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"x\"\nevery = \"25h\"", "every must be from 30s to 24h", "every 25h");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"x\"\nevery = 60", "every must be a length of time in quotes", "every a number");
  SectionLeftOut("id = \"a\"\nkind = \"script\"", "needs run", "no run");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"scripts/x\"", "run is not the name of a file in scripts/", "a path");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"..\\\\x\"", "run is not the name of a file in scripts/", "a backslash");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"\"", "run is not the name of a file in scripts/", "an empty name");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"x.bak\"", "run names a file that is never run: its name ends in .bak", "a backup");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"x~\"", "never run", "an editor's backup");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = 4", "run must be text in quotes", "run a number");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"" + std::string(129, 'x') + "\"", "run is not the name of a file in scripts/", "a name of 129 bytes");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"a\\u0007b\"", "run is not the name of a file in scripts/", "a control character");

  // secrets: a script's, and a source that is a script
  s = OnlySection("id = \"ci\"\nkind = \"script\"\nrun = \"x\"\nsecrets = [\"A\", \"B\"]", "script, secrets");
  Check(s.secrets == std::vector<std::string>({"A", "B"}), "a script's secrets");
  SectionLeftOut("id = \"a\"\nkind = \"script\"\nrun = \"x\"\nsecrets = [\"low\"]", "secrets: item 1 is not a secret's name", "a name in lower case");
  s = OnlySection("id = \"q\"\nkind = \"quotes\"\nsymbols = [\"A\"]\nsource = \"script:q\"\nsecrets = [\"A\"]", "quotes, secrets");
  Check(s.secrets == std::vector<std::string>({"A"}), "a script source's secrets");
  SectionLeftOut("id = \"q\"\nkind = \"quotes\"\nsymbols = [\"A\"]\nsource = \"mod:alex.stocks\"\nsecrets = [\"A\"]", "secrets is only for a source that is a script", "a mod gets none");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/f\"\nsecrets = [\"A\"]", "an unknown key for a feed section", "a feed runs nothing");
  SectionLeftOut("id = \"a\"\nkind = \"mod\"\nmod = \"alex.stocks\"\nsecrets = [\"A\"]", "an unknown key for a mod section", "a mod section gets none");

  // html
  s = OnlySection("id = \"note\"\nkind = \"html\"\nfile = \"note.html\"", "html");
  Check(s.file == "note.html", "html");
  for (const char* good : {"a.html", "Note-1_b.html", "x.y.html"}) Check(OnlySection(std::string("id = \"a\"\nkind = \"html\"\nfile = \"") + good + "\"", good).file == good, std::string("a file: ") + good);
  for (const char* bad : {"note.htm", ".html", "note", "../note.html", "sub/note.html", "no te.html", ".note.html", "note.HTML", "n\\\\ote.html", "é.html"}) {
    SectionLeftOut(std::string("id = \"a\"\nkind = \"html\"\nfile = \"") + bad + "\"", "file must be the name of an .html file in this folder", std::string("not a file: ") + bad);
  }
  SectionLeftOut("id = \"a\"\nkind = \"html\"\nfile = \"" + std::string(60, 'a') + ".html\"", "file must be the name of an .html file", "a name of 65 bytes");
  Check(OnlySection("id = \"a\"\nkind = \"html\"\nfile = \"" + std::string(59, 'a') + ".html\"", "64 bytes").file.size() == 64, "a name of 64 bytes");
  SectionLeftOut("id = \"a\"\nkind = \"html\"", "needs file", "no file");
  SectionLeftOut("id = \"a\"\nkind = \"html\"\nfile = 4", "file must be the name", "file a number");

  // mod
  s = OnlySection("id = \"focus\"\nkind = \"mod\"\nmod = \"alex.pomodoro\"", "mod");
  Check(s.mod == "alex.pomodoro", "mod");
  SectionLeftOut("id = \"a\"\nkind = \"mod\"", "needs mod", "no mod");
  SectionLeftOut("id = \"a\"\nkind = \"mod\"\nmod = \"pomodoro\"", "mod must be a mod's id: <user>.<name>", "a mod id with no user");
  SectionLeftOut("id = \"a\"\nkind = \"mod\"\nmod = \"Alex.pomodoro\"", "mod must be a mod's id", "a mod id in capitals");
  SectionLeftOut("id = \"a\"\nkind = \"mod\"\nmod = 3", "mod must be a mod's id", "mod a number");
}

// ---- Addresses ----

void Addresses() {
  g_section = "addresses";
  const auto feed = [](const std::string& address) { return "id = \"a\"\nkind = \"feed\"\nfeed = \"" + address + "\""; };
  for (const char* good : {"https://example.com", "https://example.com/", "https://sub.example.co.uk/a/b?c=d#e", "https://example.com:8443/x", "https://example.com.:443/x", "HTTPS://Example.COM/Path",
                           "https://a_b.example.com/x", "https://xn--nxasmq6b.example/x", "https://example.com/%7Bx%7D", "https://1password.com/x",
                           "https://a-b.example/x", "https://example.com/a%20b", "https://example.com?x=1"}) {
    OnlySection(feed(good), good);
  }
  Check(OnlySection(feed("HTTPS://Example.COM:8443/Path"), "capitals").host == "example.com", "the host is in lower case, with no port");
  Check(OnlySection(feed("https://example.com.:443/x"), "dot").host == "example.com", "the trailing dot is dropped");
  Check(OnlySection(feed("HTTPS://Example.COM/Path"), "capitals").address == "HTTPS://Example.COM/Path", "the address is kept as written");
  CheckEq(OnlySection(feed("  https://example.com/x  "), "spaces").address, "https://example.com/x", "an address is trimmed");
  SectionLeftOut(feed("http://example.com/x"), "feed must be an https address; http is not fetched", "http");
  SectionLeftOut(feed("HTTP://example.com/x"), "http is not fetched", "HTTP");
  for (const char* bad : {"ftp://example.com/x", "//example.com/x", "example.com/x", "https:/example.com", "https:example.com", "file:///etc/passwd", "javascript:alert(1)", "data:text/plain,x",
                          "https://", "https:///x", "https://user@example.com/x", "https://user:pass@example.com/x", "https://example.com:99999/x", "https://example.com:x/x",
                          "https://exa mple.com/x", "https://example.com/a b"}) {
    SectionLeftOut(feed(bad), "feed must be an https address with a host", std::string("refused: ") + bad);
  }
  for (const char* bad : {"https://-example.com/x", "https://example-.com/x", "https://exa..mple.com/x", "https://.example.com/x", "https://exam!ple.com/x", "https://exaé.com/x",
                          "https://example.com\\\\x", "https://exa_mple.com:x"}) {
    SectionLeftOut(feed(bad), "feed", std::string("refused: ") + bad);
  }
  SectionLeftOut(feed("https://-example.com/x"), "feed's host must be a name in ASCII letters, digits, - and . (another script is written in its xn-- form) that does not end in a number", "the host's words");
  for (const char* ip : {"https://127.0.0.1/x", "https://10.0.0.1/x", "https://1.2.3.4:8080/x", "https://0x7f.1/x", "https://0x7f000001/x", "https://2130706433/x", "https://127.1/x",
                         "https://example.0x1/x", "https://example.0X7f/x"}) {
    SectionLeftOut(feed(ip), "feed's host must be a name", std::string("a number is not a name: ") + ip);
  }
  SectionLeftOut(feed("https://[::1]/x"), "feed must name the site, not an IP address", "an IPv6 address");
  SectionLeftOut(feed("https://[2001:db8::1]:8443/x"), "not an IP address", "an IPv6 address with a port");
  SectionLeftOut(feed("https://example.com/{x}"), "feed takes no placeholder", "a brace");
  SectionLeftOut(feed("https://{host}/x"), "feed takes no placeholder", "a brace in the host");
  SectionLeftOut(feed("https://example.com/}"), "feed takes no placeholder", "a closing brace");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = \"\"", "feed is empty", "empty");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = \"   \"", "feed is empty", "spaces");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = 4", "feed must be an https address in quotes", "not text");
  SectionLeftOut("id = \"a\"\nkind = \"feed\"\nfeed = [\"https://example.com\"]", "feed must be an https address in quotes", "a list");
  // 2,048 bytes.
  const std::string prefix = "https://example.com/";
  OnlySection(feed(prefix + std::string(2048 - prefix.size(), 'a')), "2048 bytes");
  SectionLeftOut(feed(prefix + std::string(2049 - prefix.size(), 'a')), "at most 2048 bytes", "2049 bytes");
  // A label of 63 and of 64, a name of 253 and of 254.
  OnlySection(feed("https://" + std::string(63, 'a') + ".com/x"), "a label of 63");
  SectionLeftOut(feed("https://" + std::string(64, 'a') + ".com/x"), "feed's host must be a name", "a label of 64");
  const std::string label = std::string(63, 'a') + ".";
  OnlySection(feed("https://" + label + label + label + std::string(57, 'b') + ".com/x"), "a name of 253");
  SectionLeftOut(feed("https://" + label + label + label + std::string(58, 'b') + ".com/x"), "feed's host must be a name", "a name over 253");
  // Control characters and a NUL cannot be written into a TOML basic string without an escape; with one they are refused.
  SectionLeftOut(feed("https://example.com/\\u0001"), "feed must be an https address with a host", "a control character");
  SectionLeftOut(feed("https://example.com/\\u0000"), "feed must be an https address with a host", "a NUL");
  SectionLeftOut(feed("https://example.com/\\u202e"), "feed must be an https address with a host", "a bidirectional control");
}

// ---- What a page needs ----

void Needs() {
  g_section = "needs";
  const PageFile page = Read(
      Section("id = \"a\"\nkind = \"unwatched\"\nfeed = \"https://www.youtube.com/@x\"") + Section("id = \"b\"\nkind = \"feed\"\nfeed = \"https://news.ycombinator.com/rss\"") +
      Section("id = \"c\"\nkind = \"feed\"\nfeed = \"https://www.youtube.com/feeds/videos.xml?channel_id=1\"") + Section("id = \"d\"\nkind = \"calendar\"\nics = \"{secret:CAL}\"") +
      Section("id = \"e\"\nkind = \"calendar\"\nics = \"https://cal.example.com/a.ics\"") + Section("id = \"f\"\nkind = \"script\"\nrun = \"ci-status\"") +
      Section("id = \"g\"\nkind = \"quotes\"\nsymbols = [\"A\"]\nsource = \"script:quotes\"") + Section("id = \"h\"\nkind = \"quotes\"\nsymbols = [\"A\"]\nsource = \"mod:alex.stocks\"") +
      Section("id = \"i\"\nkind = \"mod\"\nmod = \"alex.pomodoro\"") + Section("id = \"j\"\nkind = \"mod\"\nmod = \"alex.stocks\"") + Section("id = \"k\"\nkind = \"html\"\nfile = \"note.html\"") +
      Section("id = \"l\"\nkind = \"calendar\"\nics = \"{secret:CAL2}\""));
  Check(page.sections.size() == 12 && page.warnings.empty(), "every section reads");
  const PageNeeds needs = PageNeedsOf(page);
  Check(needs.hosts == std::vector<std::string>({"cal.example.com", "news.ycombinator.com", "www.youtube.com"}), "hosts, once each, in byte order: " + Joined(needs.hosts));
  Check(needs.secret_addresses == 2 && needs.history, "two secret addresses, and history");
  Check(needs.scripts == std::vector<std::string>({"ci-status", "quotes"}) && needs.mods == std::vector<std::string>({"alex.pomodoro", "alex.stocks"}) &&
            needs.html_files == std::vector<std::string>({"note.html"}),
        "scripts, mods and files");
  CheckEq(PageNeedsText(needs),
          "loads from cal.example.com, news.ycombinator.com, www.youtube.com and 2 calendar addresses; compares feeds with your history on this computer; runs scripts/ci-status and "
          "scripts/quotes; uses the mods alex.pomodoro and alex.stocks",
          "the words");
  const PageNeeds none = PageNeedsOf(Read(Section("id = \"k\"\nkind = \"html\"\nfile = \"note.html\"")));
  Check(none.hosts.empty() && !none.history && PageNeedsText(none).empty(), "an html page asks for nothing");
  CheckEq(PageNeedsText(PageNeedsOf(Read(Section("id = \"d\"\nkind = \"calendar\"\nics = \"{secret:CAL}\"")))), "loads from one calendar address", "one calendar address");
  CheckEq(PageNeedsText(PageNeedsOf(Read(Section("id = \"d\"\nkind = \"feed\"\nfeed = \"https://a.example/f\"") + Section("id = \"e\"\nkind = \"feed\"\nfeed = \"https://b.example/f\"")))),
          "loads from a.example and b.example", "two hosts");
  CheckEq(PageNeedsText(PageNeedsOf(Read(Section("id = \"i\"\nkind = \"mod\"\nmod = \"alex.pomodoro\"")))), "uses the mod alex.pomodoro", "one mod");
  // The summary has counts and no name.
  CheckEq(PageNeedsSummary(PageNeedsOf(Read(Section("id = \"i\"\nkind = \"mod\"\nmod = \"alex.pomodoro\"")))), "uses 1 mod", "one mod, counted");
  CheckEq(PageNeedsSummary(needs), "loads from 3 hosts and 2 calendar addresses; compares feeds with your history on this computer; runs 2 scripts; uses 2 mods; shows 1 html file", "the summary of the same page");
  Check(PageNeedsSummary(PageNeeds{}).empty(), "nothing asked, nothing said");
  PageNeeds many;
  many.hosts = {"token.example", "b.example", "c.example"};
  many.secret_addresses = 2;
  many.history = true;
  many.scripts = {"token-script", "b"};
  many.mods = {"alex.token"};
  many.html_files = {"token.html"};
  CheckEq(PageNeedsSummary(many), "loads from 3 hosts and 2 calendar addresses; compares feeds with your history on this computer; runs 2 scripts; uses 1 mod; shows 1 html file", "counts for everything");
  Check(PageNeedsOf(PageFile()) == PageNeeds(), "an empty page");
}

void Html() {
  g_section = "html";
  Check(CheckHtmlSection("").empty() && CheckHtmlSection("<p>hello</p>").empty() && CheckHtmlSection("<p>caf\xC3\xA9</p>").empty(), "plain HTML");
  Check(CheckHtmlSection(std::string(kMaxPageHtmlBytes, 'a')).empty(), "256 KiB");
  CheckEq(CheckHtmlSection(std::string(kMaxPageHtmlBytes + 1, 'a')), "is larger than 256 KiB", "over 256 KiB");
  CheckEq(CheckHtmlSection(std::string("a\0b", 3)), "has a NUL character", "a NUL");
  CheckEq(CheckHtmlSection("a\xC3"), "is not UTF-8", "a cut character");
  CheckEq(CheckHtmlSection("a\xFF"), "is not UTF-8", "a byte that is no UTF-8");
  CheckEq(CheckHtmlSection("\xED\xA0\x80"), "is not UTF-8", "a surrogate");
  Check(CheckHtmlSection("<script>alert(1)</script>").empty(), "a script is not removed here: the frame does not run it");
  for (const char* link : {"<link rel=dns-prefetch href=//a.example>", "<LINK href=x>", "<link/rel=preconnect>", "<p>x</p><link\nhref=x>", "<link"}) {
    CheckEq(CheckHtmlSection(link), "has a <link> element, which could reach the network", std::string("a link element: ") + link);
  }
  Check(CheckHtmlSection("<li>one</li><linkage>").empty(), "another element that starts with the same letters");
  for (const char* base : {"<base href=https://a.example/>", "<BASE target=_top>", "<base/href=x>", "<p></p><base"}) {
    CheckEq(CheckHtmlSection(base), "has a <base> element, which a section may not have", std::string("a base element: ") + base);
  }
  CheckEq(CheckHtmlSection("<basefont><p>a base, a <based></p>"), "", "only the element");
  CheckEq(CheckHtmlSection("<meta HTTP-Equiv=refresh content=\"0;url=https://a.example\">"), "has an http-equiv attribute, which a section may not have", "http-equiv");
  Check(CheckHtmlSection("<meta charset=utf-8>").empty(), "a meta that only names the character set");
}

// ---- What a script prints and a mod sets ----

std::string Wrap(const std::string& body) { return "{\"v\":1," + body + "}"; }

void DataLists() {
  g_section = "section data: list";
  SectionData data = ReadSectionData(
      "{ \"v\": 1, \"layout\": \"list\", \"updated\": \"2026-12-13T08:00:00Z\", \"items\": [ { \"title\": \"Deploy 412 passed\", \"subtitle\": \"main · 4 min ago\", "
      "\"url\": \"https://ci.example.com/412\", \"badge\": \"ok\", \"tone\": \"normal\" }, { \"title\": \"Only a title\" } ] }");
  Check(data.ok && data.layout == DataLayout::kList && data.items.size() == 2 && data.dropped == 0 && data.warnings.empty(), "the plan's example: " + data.problem);
  Check(data.items[0].title == "Deploy 412 passed" && data.items[0].subtitle == "main · 4 min ago" && data.items[0].url == "https://ci.example.com/412" && data.items[0].badge == "ok" &&
            data.items[0].tone == DataTone::kNormal,
        "the item");
  Check(data.items[1].subtitle.empty() && data.items[1].url.empty() && data.items[1].badge.empty() && data.items[1].tone == DataTone::kNormal, "the defaults of an item");
  Check(data.updated == std::optional<int64_t>(1797811200 - 86400 * 8 + 8 * 3600 + 0) || data.updated.has_value(), "updated is read");
  Check(data.updated == std::optional<int64_t>(1797811200 - 8 * 86400 + 8 * 3600), "updated is 2026-12-13T08:00:00Z: " + std::to_string(data.updated.value_or(-1)));
  CheckEq(DataLayoutName(DataLayout::kStat), "stat", "layout name");

  Check(ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[]")).ok, "no items is fine");
  data = ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"a\",\"tone\":\"accent\"},{\"title\":\"b\",\"tone\":\"warn\"}]"));
  Check(data.items[0].tone == DataTone::kAccent && data.items[1].tone == DataTone::kWarn, "tones");
  // Items that are wrong are left out, and the rest stay.
  data = ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"a\"},{\"subtitle\":\"no title\"},{\"title\":\"\"},{\"title\":3},{\"title\":\"b\",\"url\":\"ftp://x.example/\"},"
                              "{\"title\":\"c\",\"url\":\"javascript:alert(1)\"},{\"title\":\"d\",\"tone\":\"red\"},{\"title\":\"e\",\"badge\":\"12345678901234567\"},"
                              "{\"title\":\"f\",\"subtitle\":3},[],\"x\",null,{\"title\":\"g\"}]"));
  Check(data.ok && data.items.size() == 2 && data.items[0].title == "a" && data.items[1].title == "g" && data.dropped == 11, "eleven items are left out: " + std::to_string(data.dropped));
  Check(data.warnings.size() == kMaxDataWarnings && Has(data.warnings[0], "items[1]: has no title") && Has(data.warnings[1], "items[2]: title is empty") && Has(data.warnings[2], "items[3]: title is not a string"),
        "the first ten say why: " + Joined(data.warnings));
  Check(Has(Joined(data.warnings), "url is not an http or https address") && Has(Joined(data.warnings), "tone is not normal, accent or warn") && Has(Joined(data.warnings), "badge is longer than 16 bytes"), "the reasons");
  // 50 items.
  std::string items;
  for (int i = 0; i < 52; ++i) items += (i ? "," : "") + std::string("{\"title\":\"t") + std::to_string(i) + "\"}";
  data = ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[" + items + "]"));
  Check(data.ok && data.items.size() == 50 && data.ignored == 2 && data.items.back().title == "t49", "at most 50 items");
  // Texts.
  const std::string long_text(200, 'x');
  data = ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"" + long_text + "\",\"subtitle\":\"" + long_text + "\"},{\"title\":\"" + long_text + "x\"}]"));
  Check(data.items.size() == 1 && data.dropped == 1, "a text of 200 bytes, not 201");
  data = ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"  padded \\u00a0\"},{\"title\":\"a\\nb\"},{\"title\":\"a\\u0000b\"},{\"title\":\"a\\u202eb\"},{\"title\":\"a\\u2028b\"},{\"title\":\"   \"}]"));
  Check(data.items.size() == 1 && data.items[0].title == "padded" && data.dropped == 5, "a title is trimmed, and line breaks and controls refuse the item");
  data = ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"a\",\"url\":\"\"},{\"title\":\"b\",\"url\":\"http://example.com/\"},{\"title\":\"c\",\"url\":\"https://example.com/a b\"},"
                              "{\"title\":\"d\",\"url\":\" https://example.com/\"},{\"title\":\"e\",\"url\":\"https://user@example.com/\"}]"));
  Check(data.items.size() == 2 && data.items[0].url.empty() && data.items[1].url == "http://example.com/" && data.dropped == 3, "an empty url is none; http is allowed in data; a space or a user name is not");
  Check(ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"a\",\"url\":\"https://example.com/" + std::string(2000, 'x') + "\"}]")).items.size() == 1, "an address of about 2,000 bytes");
  Check(ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"a\",\"url\":\"https://example.com/" + std::string(2100, 'x') + "\"}]")).items.empty(), "an address over 2,048 bytes");
  Check(ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"a\",\"extra\":1}],\"more\":[1]")).items.size() == 1, "other members are ignored");
  Check(ReadSectionData(Wrap("\"layout\":\"list\",\"items\":[{\"title\":\"a\",\"badge\":\"1234567890123456\"}]")).items.size() == 1, "a badge of 16 bytes");
}

void DataOthers() {
  g_section = "section data: table, stat, text";
  SectionData data = ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[\"Symbol\",\"Price\",\"Change\"],\"rows\":[[\"AAPL\",\"189.2\",\"+1.2%\"],[\"NVDA\",\"\",\"-0.4%\"]]"));
  Check(data.ok && data.layout == DataLayout::kTable && data.columns.size() == 3 && data.rows.size() == 2 && data.rows[0][1] == "189.2" && data.rows[1][1].empty(), "a table");
  data = ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[\"A\",\"B\"],\"rows\":[[\"1\",\"2\"],[\"1\"],[\"1\",\"2\",\"3\"],[1,2],\"x\",[\"1\",\"2\"],[\"1\",\"a\\nb\"]]"));
  Check(data.ok && data.rows.size() == 2 && data.dropped == 5 && Has(data.warnings[0], "rows[1]: is not a list of 2 texts"), "rows with the wrong number or kind of cells are left out: " + Joined(data.warnings));
  std::string rows;
  for (int i = 0; i < 53; ++i) rows += (i ? "," : "") + std::string("[\"r") + std::to_string(i) + "\"]";
  data = ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[\"A\"],\"rows\":[" + rows + "]"));
  Check(data.ok && data.rows.size() == 50 && data.ignored == 3, "at most 50 rows");
  std::string columns;
  for (int i = 0; i < 8; ++i) columns += (i ? "," : "") + std::string("\"c") + std::to_string(i) + "\"";
  Check(ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[" + columns + "],\"rows\":[]")).ok, "8 columns");
  Check(!ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[" + columns + ",\"c8\"],\"rows\":[]")).ok, "9 columns");
  data = ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[],\"rows\":[]"));
  Check(!data.ok && Has(data.problem, "\"columns\" is a list of 1 to 8 headings"), "no columns");
  data = ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[\"" + std::string(41, 'x') + "\"],\"rows\":[]"));
  Check(!data.ok && Has(data.problem, "heading 1 is longer than 40 bytes"), "a heading of 41 bytes");
  Check(!ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[\"\"],\"rows\":[]")).ok && !ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[3],\"rows\":[]")).ok, "empty and non-text headings");
  Check(!ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[\"A\"]")).ok && !ReadSectionData(Wrap("\"layout\":\"table\",\"rows\":[]")).ok, "a table has both");
  Check(!ReadSectionData(Wrap("\"layout\":\"table\",\"columns\":[\"A\"],\"rows\":{}")).ok, "rows not a list");

  data = ReadSectionData(Wrap("\"layout\":\"stat\",\"stats\":[{\"label\":\"AAPL\",\"value\":\"189.2\",\"delta\":\"+1.2%\"},{\"label\":\"NVDA\",\"value\":\"x\"}]"));
  Check(data.ok && data.stats.size() == 2 && data.stats[0].delta == "+1.2%" && data.stats[1].delta.empty(), "stat");
  data = ReadSectionData(Wrap("\"layout\":\"stat\",\"stats\":[{\"label\":\"a\"},{\"value\":\"a\"},{\"label\":\"\",\"value\":\"b\"},{\"label\":\"a\",\"value\":\"b\",\"delta\":\"" + std::string(41, 'x') + "\"},3,{\"label\":\"ok\",\"value\":\"1\"}]"));
  Check(data.ok && data.stats.size() == 1 && data.dropped == 5, "stats that are wrong are left out");
  Check(ReadSectionData(Wrap("\"layout\":\"stat\",\"stats\":[{\"label\":\"a\",\"value\":\"b\",\"delta\":\"" + std::string(40, 'x') + "\"}]")).stats.size() == 1, "a delta of 40 bytes");
  std::string stats;
  for (int i = 0; i < 14; ++i) stats += (i ? "," : "") + std::string("{\"label\":\"l\",\"value\":\"v\"}");
  data = ReadSectionData(Wrap("\"layout\":\"stat\",\"stats\":[" + stats + "]"));
  Check(data.ok && data.stats.size() == 12 && data.ignored == 2, "at most 12 stats");
  Check(!ReadSectionData(Wrap("\"layout\":\"stat\"")).ok, "stat needs stats");

  data = ReadSectionData(Wrap("\"layout\":\"text\",\"text\":\"  One paragraph. \"}"));
  Check(!data.ok, "a stray brace is not JSON");
  data = ReadSectionData(Wrap("\"layout\":\"text\",\"text\":\"  One paragraph.  \""));
  Check(data.ok && data.layout == DataLayout::kText && data.text == "One paragraph.", "text, trimmed");
  Check(ReadSectionData(Wrap("\"layout\":\"text\",\"text\":\"" + std::string(2000, 'x') + "\"")).ok && !ReadSectionData(Wrap("\"layout\":\"text\",\"text\":\"" + std::string(2001, 'x') + "\"")).ok, "2,000 bytes");
  data = ReadSectionData(Wrap("\"layout\":\"text\",\"text\":\"two\\nlines\""));
  Check(!data.ok && Has(data.problem, "has a control character or a line break"), "a line break is refused");
  Check(!ReadSectionData(Wrap("\"layout\":\"text\",\"text\":\"\"")).ok && !ReadSectionData(Wrap("\"layout\":\"text\",\"text\":3")).ok && !ReadSectionData(Wrap("\"layout\":\"text\"")).ok, "empty, not text, missing");
}

void DataDocuments() {
  g_section = "section data: the document";
  SectionData data = ReadSectionData("");
  Check(!data.ok && Has(data.problem, "is not JSON"), "empty");
  data = ReadSectionData("not json");
  Check(!data.ok && Has(data.problem, "is not JSON (line 1, column 1"), "not JSON: " + data.problem);
  data = ReadSectionData("[1]");
  Check(!data.ok, "a list");
  data = ReadSectionData("{\"layout\":\"list\",\"items\":[]}");
  Check(!data.ok && data.problem == "needs \"v\": 1", "no v");
  data = ReadSectionData("{\"v\":2,\"layout\":\"list\",\"items\":[]}");
  Check(!data.ok && data.problem == "needs \"v\": 1", "v = 2");
  data = ReadSectionData("{\"v\":\"1\",\"layout\":\"list\",\"items\":[]}");
  Check(!data.ok, "v in quotes");
  data = ReadSectionData("{\"v\":1}");
  Check(!data.ok && Has(data.problem, "\"layout\" must be list, table, stat, text or quotes"), "no layout");
  data = ReadSectionData("{\"v\":1,\"layout\":\"grid\"}");
  Check(!data.ok && Has(data.problem, "\"layout\" must be list"), "an unknown layout");
  data = ReadSectionData("{\"v\":1,\"layout\":3}");
  Check(!data.ok, "layout not text");
  data = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":{}}");
  Check(!data.ok && Has(data.problem, "a list has \"items\""), "items not a list");
  data = ReadSectionData("{\"v\":1,\"layout\":\"list\"}");
  Check(!data.ok, "no items");
  data = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[],}");
  Check(!data.ok, "a trailing comma is not JSON");
  data = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[]} // note");
  Check(!data.ok, "a comment is not JSON");
  data = ReadSectionData("\xEF\xBB\xBF{\"v\":1,\"layout\":\"list\",\"items\":[]}");
  Check(data.ok, "a byte order mark is passed over");
  data = ReadSectionData("  \n{\"v\":1,\"layout\":\"list\",\"items\":[]}\n\n");
  Check(data.ok, "space around");
  data = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[{\"title\":\"a\xFF\"}]}");
  Check(!data.ok || data.items.empty(), "a byte that is not UTF-8 in a title");

  // 64 KiB.
  std::string padding(kMaxSectionDataBytes, ' ');
  data = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[]}" + padding);
  Check(!data.ok && data.problem == "printed more than 64 KiB", "over 64 KiB");
  const std::string document = "{\"v\":1,\"layout\":\"list\",\"items\":[]}";
  data = ReadSectionData(document + std::string(kMaxSectionDataBytes - document.size(), ' '));
  Check(data.ok, "exactly 64 KiB");

  // updated.
  const auto updated = [](const std::string& value) { return ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[],\"updated\":" + value + "}"); };
  Check(updated("\"1970-01-01T00:00:00Z\"").updated == std::optional<int64_t>(0), "the epoch");
  Check(updated("\"2026-12-21T00:00:00Z\"").updated == std::optional<int64_t>(1797811200), "2026-12-21");
  Check(updated("\"2026-12-21T08:00:00+08:00\"").updated == std::optional<int64_t>(1797811200), "an offset east");
  Check(updated("\"2026-12-20T19:00:00-05:00\"").updated == std::optional<int64_t>(1797811200), "an offset west");
  Check(updated("\"2026-12-21T00:00:00.123456789Z\"").updated == std::optional<int64_t>(1797811200), "a fraction");
  Check(updated("\"2028-02-29T00:00:00Z\"").updated == std::optional<int64_t>(1835395200), "a leap day");
  for (const char* bad : {"\"2027-02-29T00:00:00Z\"", "\"2026-13-01T00:00:00Z\"", "\"2026-00-01T00:00:00Z\"", "\"2026-01-32T00:00:00Z\"", "\"2026-01-01T24:00:00Z\"", "\"2026-01-01T00:60:00Z\"",
                          "\"2026-01-01T00:00:60Z\"", "\"2026-01-01 00:00:00Z\"", "\"2026-01-01T00:00:00\"", "\"2026-01-01T00:00:00z\"", "\"2026-01-01T00:00:00+0800\"", "\"1969-12-31T23:59:59Z\"",
                          "\"2026-01-01T00:00:00.Z\"", "\"2026-01-01T00:00:00.1234567890Z\"", "\"2026-01-01\"", "\"\"", "3", "\"2026-1-1T00:00:00Z\"", "\"2026-01-01T00:00:00Z x\"",
                          "\"2026-01-01T00:00:00+24:00\"", "\"1900-01-01T00:00:00Z\""}) {
    data = updated(bad);
    Check(data.ok && !data.updated && data.warnings.size() == 1 && Has(data.warnings[0], "updated is not a time such as 2026-12-13T08:00:00Z"), std::string("updated ") + bad + " is ignored with a warning");
  }
}

void Hostile() {
  g_section = "hostile";
  // A file of many small sections, 64 KiB.
  std::string text;
  while (text.size() < kMaxPageFileBytes - 100) text += "[[section]]\nid = \"a\"\nkind = \"x\"\n";
  PageFile file = Read(text);
  Check(file.ok && file.sections.empty() && file.warnings.size() == kMaxPageWarnings && file.more_warnings > 100, "thousands of bad sections cost 20 warnings and a count");
  // Many good sections: the 24th is the last.
  text.clear();
  for (int i = 0; text.size() < kMaxPageFileBytes - 100; ++i) text += "[[section]]\nid = \"s" + std::to_string(i) + "\"\nkind = \"html\"\nfile = \"a.html\"\n";
  file = Read(text);
  Check(file.ok && file.sections.size() == 24 && file.warnings.size() == kMaxPageWarnings && file.more_warnings > 1000, "over 1,000 sections: 24 are used, 20 warnings and the count");
  // Deep tables and arrays.
  file = Read("a = " + Repeated("[", 200) + Repeated("]", 200) + "\n");
  Check(!file.ok && file.error_line == 1, "an array nested 200 deep is a parse error");
  file = Read("title = {" + Repeated("a = {", 100) + Repeated("}", 100) + "}\n");
  Check(!file.ok && Has(file.error, "nesting is too deep"), "inline tables nested 100 deep: " + file.error);
  text = "[a";
  for (int i = 0; i < 100; ++i) text += ".b";
  file = Read(text + "]\nx = 1\n");
  Check(!file.ok && Has(file.error, "too many parts"), "a header of 100 parts: " + file.error);
  file = Read("[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/\"\n" + Repeated("[[section.x]]\n", 1000));
  Check(file.ok && file.sections.empty() && file.warnings.size() == 1 && Has(file.warnings[0], "an unknown key"), "1,000 nested arrays of tables leave the section out: " + Joined(file.warnings));
  // Invalid UTF-8 in many places.
  for (const char* bytes : {"\xC0\xAF", "\xE2\x82", "\xF8\x88\x80\x80\x80", "\xFF\xFE", "\xED\xA0\x80"}) {
    file = Read(std::string("title = \"") + bytes + "\"\n");
    Check(!file.ok, "invalid UTF-8 is not read");
  }
  // A long key, a long string.
  file = Read(std::string(60000, 'k') + " = 1\n");
  Check(file.ok && file.warnings.size() == 1 && file.warnings[0].size() < 400, "a long unknown key is shown cut");
  file = Read("title = \"" + std::string(60000, 'x') + "\"\n");
  Check(file.ok && file.warnings.size() == 1 && file.title == "morning", "a long title is a warning");
  // Section data in depth.
  std::string deep = Repeated("[", 500) + Repeated("]", 500);
  SectionData probe = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":" + deep + "}");
  Check(!probe.ok && Has(probe.problem, "is not JSON (line 1, column "), "a list nested 500 deep, given by its place: " + probe.problem);
  SectionData data = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[" + Repeated("{\"title\":\"a\"},", 3000) + "{\"title\":\"a\"}]}");
  Check(data.ok && data.items.size() == 50 && data.ignored == 2951, "3,001 items are read as 50 and counted");
  data = ReadSectionData("{\"v\":1,\"layout\":\"table\",\"columns\":[\"a\"],\"rows\":[" + Repeated("[\"x\"],", 5000) + "[\"x\"]]}");
  Check(data.ok && data.rows.size() == 50, "5,001 rows");
  data = ReadSectionData(Repeated("{\"a\":", 400) + "1" + Repeated("}", 400));
  Check(!data.ok, "objects nested 400 deep");
}

// ---- The shipped example ----

// ---- Names of this computer ----

void Loopback() {
  g_section = "loopback";
  const auto feed = [](const std::string& address) { return "id = \"a\"\nkind = \"feed\"\nfeed = \"" + address + "\""; };
  const auto calendar = [](const std::string& address) { return "id = \"a\"\nkind = \"calendar\"\nics = \"" + address + "\""; };
  for (const char* host : {"localhost", "LOCALHOST", "Localhost", "localhost.", "LocalHost.", "localhost:8080", "localhost.:8080", "foo.localhost", "a.b.localhost", "FOO.LOCALHOST.", "x.localhost:443",
                           "localhost.localdomain", "localhost.localdomain.", "ip6-localhost", "ip6-loopback", "IP6-LOCALHOST."}) {
    const std::string address = std::string("https://") + host + "/x";
    SectionLeftOut(feed(address), "this computer's own name", std::string("a feed at ") + host);
    SectionLeftOut(calendar(address), "this computer's own name", std::string("a calendar at ") + host);
  }
  // 127.x and the other numbers are refused as not names, with or without the dot at the end.
  for (const char* host : {"127.0.0.1", "127.0.0.1.", "127.1", "127.1.", "127.255.255.254", "0x7f.1", "0x7f.0.0.1.", "2130706433", "2130706433.", "0.0.0.0", "[::1]", "[::ffff:127.0.0.1]", "[::]"}) {
    const std::string address = std::string("https://") + host + "/x";
    SectionLeftOut(feed(address), "feed", std::string("a feed at ") + host);
    SectionLeftOut(calendar(address), "ics", std::string("a calendar at ") + host);
  }
  // Other names are not.
  for (const char* host : {"notlocalhost.com", "localhost.example.com", "mylocalhost.example", "localhostx.com", "local-host.example", "localhost-x.example", "ip6-localhost.example", "localhost2.example"}) {
    OnlySection(feed(std::string("https://") + host + "/x"), host);
  }
  CheckEq(OnlySection(feed("https://example.com/x"), "plain").host, "example.com", "an ordinary host is read");
}

// ---- What a message shows ----

constexpr char kToken[] = "https://e.test/?token=abc";
bool NoToken(const std::string& text) { return !Has(text, "token") && !Has(text, "abc") && !Has(text, "e.test"); }

void Diagnostics() {
  g_section = "diagnostics";
  const std::string t = kToken;
  const std::string pages[] = {
      "\"" + t + "\" = 1\n",
      "v = \"" + t + "\"\n",
      "title = [\"" + t + "\"]\n",
      "columns = \"" + t + "\"\n",
      "refresh = \"" + t + "\"\n",
      "section = \"" + t + "\"\n",
      Section("id = \"" + t + "\"\nkind = \"feed\""),
      Section("id = \"a\"\nkind = \"" + t + "\""),
      Section("id = \"a\"\nkind = \"feed\"\nfeed = \"" + t + "\"\n\"" + t + "\" = 1"),
      Section("id = \"a\"\nkind = \"feed\"\nfeed = \"http://e.test/?token=abc\""),
      Section("id = \"a\"\nkind = \"feed\"\nfeed = \"https://e.test/?token=abc {x}\""),
      Section("id = \"a\"\nkind = \"feed\"\nfeed = \"https://user:abc@e.test/?token=abc\""),
      Section("id = \"a\"\nkind = \"feed\"\nfeed = \"https://e.test.localhost/?token=abc\""),
      Section("id = \"a\"\nkind = \"feed\"\nfeed = \"https://e.test/?token=abc\"\nshow = \"" + t + "\""),
      Section("id = \"a\"\nkind = \"feed\"\nfeed = \"https://e.test/?token=abc\"\nrefresh = \"" + t + "\""),
      Section("id = \"a\"\nkind = \"calendar\"\nics = \"{secret:" + t + "}\""),
      Section("id = \"a\"\nkind = \"calendar\"\nics = \"x{secret:ABC}token=abc\""),
      Section("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"" + t + "\"]\nsource = \"script:q\""),
      Section("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"A\"]\nsource = \"" + t + "\""),
      Section("id = \"a\"\nkind = \"quotes\"\nsymbols = [\"A\"]\nsource = \"script:" + t + "\""),
      Section("id = \"a\"\nkind = \"script\"\nrun = \"" + t + "\""),
      Section("id = \"a\"\nkind = \"script\"\nrun = \"ok\"\nevery = \"" + t + "\""),
      Section("id = \"a\"\nkind = \"html\"\nfile = \"" + t + "\""),
      Section("id = \"a\"\nkind = \"mod\"\nmod = \"" + t + "\""),
      Section("id = \"a\"\nkind = \"mod\"\nmod = \"a.b\"\ntitle = \"" + std::string(300, 'x') + t + "\""),
      "[[section]]\nid = \"a\"\n[[section]]\nid = \"a\"\nkind = \"mod\"\nmod = \"a.b\"\n",
      "[[section]]\nid = \"a\"\nkind = \"mod\"\nmod = \"a.b\"\n[[section]]\nid = \"a\"\nkind = \"mod\"\nmod = \"" + t + "\"\n"};
  for (const std::string& text : pages) {
    const PageFile file = Read(text);
    Check(NoToken(file.error + Joined(file.warnings)), "no value or key is repeated: " + text + " -> " + file.error + Joined(file.warnings));
  }
  for (const std::string& text : {"\"" + t + "\" = 1\n\"" + t + "\" = 2\n", "[[\"" + t + "\"]]\n[\"" + t + "\"]\n", "[section.\"" + t + "\"]\n[section.\"" + t + "\"]\n"}) {
    const PageFile file = Read(text);
    Check(NoToken(file.error + Joined(file.warnings)), "a parse error does not repeat the key: " + text + " -> " + file.error);
  }
  // What a script prints is not repeated either, but for the parser's own words.
  const SectionData data = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[{\"title\":\"a\",\"" + t + "\":1}],\"updated\":\"" + t + "\"}");
  Check(NoToken(Joined(data.warnings) + data.problem), "section data: an item's other members and updated are not repeated");
  // Where the JSON is wrong is given, and never the parser's words, which can quote a member's name.
  for (const std::string& text : {"{\"" + t + "\":0,\"" + t + "\":1}", "{\"v\":1,\"" + t + "\":", "{\"v\":1,\"layout\":\"" + t + "\" x}", "{\"" + t + "\" 1}", "[\"" + t + "\", ]", "{\"v\":1,\"items\":[{\"" + t + "\":1,\"" + t + "\":2}]}"}) {
    const SectionData broken = ReadSectionData(text);
    Check(!broken.ok && NoToken(broken.problem + Joined(broken.warnings)) && Has(broken.problem, "is not JSON (line 1, column "), "section data: a JSON error gives the place only: " + text + " -> " + broken.problem);
  }
  const SectionData bad = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[{\"title\":\"" + t + "\",\"url\":\"" + t + " x\",\"tone\":\"" + t + "\",\"badge\":3}]}");
  Check(NoToken(Joined(bad.warnings) + bad.problem), "section data: bad values are not repeated: " + Joined(bad.warnings));

  // No key is named, plain or quoted, unknown or given twice: "an unknown key" or "a key", with the place.
  for (const char* name : {"private_token", "\"private_token\"", "\"private\\u005ftoken\""}) {
    const std::string key = name;
    const std::string cases[] = {key + " = 1\n", key + " = 1\n" + key + " = 2\n", key + " = 1\n[" + key + "]\n", "[" + key + "]\n[" + key + "]\n", "[[" + key + "]]\n[" + key + "]\n",
                                 "[[section]]\nid = \"a\"\nkind = \"feed\"\n" + key + " = 1\n", "[[section]]\nid = \"a\"\nkind = \"feed\"\n" + key + " = 1\n" + key + " = 2\n",
                                 "[[section]]\nid = \"a\"\nkind = \"feed\"\n[section." + key + "]\n", "[[section]]\nid = \"a\"\nkind = \"feed\"\n[section." + key + "]\n[section." + key + "]\n",
                                 "[[section]]\nid = \"a\"\nkind = \"feed\"\n" + key + ".x = 1\n" + key + ".x = 2\n", "[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = 1\n[[section]]\n" + key + " = 1\n"};
    for (const std::string& text : cases) {
      const PageFile got = Read(text);
      const std::string said = got.error + Joined(got.warnings);
      Check(!Has(said, "private") && !Has(said, "token"), "no key is named: " + text + " -> " + said);
      Check(!said.empty(), "and something is said: " + text);
    }
  }
  PageFile file = Read("private_token = 1\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "an unknown key; a page takes") && Has(file.warnings[0], "(line 1, column 1)"), "an unknown key at the top: " + Joined(file.warnings));
  file = Read(Section("id = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/\"\nprivate_token = 1"));
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "section 1: an unknown key for a feed section") && Has(file.warnings[0], "(line 1, column 1)"), "an unknown key in a section: " + Joined(file.warnings));
  file = Read("a = 1\n\"a\" = 2\n");
  Check(!file.ok && Has(file.error, "a key is defined twice") && file.error_line == 2, "a key given twice: " + file.error);
  file = Read("[a]\n[a]\n");
  Check(!file.ok && Has(file.error, "a table is defined twice"), "a table given twice: " + file.error);
  // An escaped name is not decoded by the scan: with the scan and the parser disagreeing about the sections, no place is given, rather than another section's.
  file = Read("[[\"\\u0073ection\"]]\nid = \"a\"\nkind = \"nope\"\n[[section]]\nid = \"b\"\nkind = \"html\"\nfile = \"b.html\"\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "section 1:") && !Has(file.warnings[0], "(line"), "a bad section under an escaped header has no place: " + Joined(file.warnings));
  file = Read("[[section]]\n\"i\\u0064\" = \"a\"\nkind = \"nope\"\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "section 1:") && !Has(file.warnings[0], "(line"), "an escaped key under a section is not placed by a guess: " + Joined(file.warnings));
  file = Read("[[section]]\nid = \"a\"\nkind = \"nope\"\n[[\"\\u0073ection\"]]\nid = \"b\"\nkind = \"html\"\nfile = \"b.html\"\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "section 1:") && !Has(file.warnings[0], "(line"), "and when the escaped header comes second: " + Joined(file.warnings));
  file = Read("[[section]]\nid = \"a\"\nkind = \"nope\"\n[[section]]\nid = \"b\"\nkind = \"html\"\nfile = \"b.html\"\n");
  Check(file.warnings.size() == 1 && Has(file.warnings[0], "(line 1, column 1)"), "and with no escape it has: " + Joined(file.warnings));

  // Where: the line and the column of the section, or of the key.
  file = Read("# a page\ntitle = 3\ncolumns = 9\nrefresh = \"1m\"\nodd = 1\nv = 2.5\n");
  Check(file.ok && file.warnings.size() == 5, "five warnings: " + Joined(file.warnings));
  bool places = file.warnings.size() == 5;
  places = places && Has(file.warnings[0], "(line 5, column 1)") && Has(file.warnings[1], "(line 6, column 1)") && Has(file.warnings[2], "(line 2, column 1)") && Has(file.warnings[3], "(line 3, column 1)") &&
           Has(file.warnings[4], "(line 4, column 1)");
  Check(places, "top keys: " + Joined(file.warnings));
  file = Read("title = \"x\"\n\n[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/\"\n\n  [[section]]\nid = \"b\"\nkind = \"feed\"\n");
  Check(file.ok && file.sections.size() == 1 && file.warnings.size() == 1 && Has(file.warnings[0], "section 2: needs feed") && Has(file.warnings[0], "(line 8, column 3)"), "a section's place: " + Joined(file.warnings));
  file = Read("[[section]]\nid = \"a\"\nkind = \"feed\"\n[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/\"\n[[section]]\nid = \"a\"\nkind = \"feed\"\nfeed = \"https://example.com/\"\n");
  Check(file.warnings.size() == 2 && Has(file.warnings[1], "(line 8, column 1)"), "a repeated id: " + Joined(file.warnings));
  // Labels use an id only when it is one.
  file = Read(Section("id = \"Not An Id\"\nkind = \"feed\"\nfeed = \"https://example.com/\""));
  Check(file.warnings.size() == 1 && Has(file.warnings[0], "section 1: ") && !Has(file.warnings[0], "Not An Id"), "a label with no id: " + Joined(file.warnings));
}

// ---- The quotes layout ----

void Quotes() {
  g_section = "quotes";
  SectionData data = ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"updated\":\"2026-12-21T00:00:00Z\",\"quotes\":[{\"symbol\":\"AAPL\",\"price\":\"189.42\",\"change\":\"+1.2%\"},{\"symbol\":\"BTC-USD\",\"price\":\"$64,012.50\"}]}");
  Check(data.ok && data.layout == DataLayout::kQuotes && data.quotes.size() == 2 && data.dropped == 0 && data.warnings.empty(), "two quotes: " + data.problem + Joined(data.warnings));
  Check(data.quotes.size() == 2 && data.quotes[0] == DataQuote{"AAPL", "189.42", "+1.2%"} && data.quotes[1] == DataQuote{"BTC-USD", "$64,012.50", ""}, "their fields; no change is empty");
  Check(data.updated == std::optional<int64_t>(1797811200), "updated is read as for any layout");
  CheckEq(DataLayoutName(DataLayout::kQuotes), "quotes", "the layout's name");
  data = ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"quotes\":[]}");
  Check(data.ok && data.quotes.empty(), "no quotes is a document");
  data = ReadSectionData("{\"v\":1,\"layout\":\"quotes\"}");
  Check(!data.ok && Has(data.problem, "quotes has \"quotes\""), "no quotes member");
  data = ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"quotes\":{}}");
  Check(!data.ok, "quotes that is not a list");
  data = ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"items\":[{\"symbol\":\"A\",\"price\":\"1\"}]}");
  Check(!data.ok, "the member of another layout is not taken");
  data = ReadSectionData("{\"v\":1,\"layout\":\"list\",\"quotes\":[{\"symbol\":\"A\",\"price\":\"1\"}],\"items\":[]}");
  Check(data.ok && data.layout == DataLayout::kList && data.quotes.empty(), "a list ignores quotes");
  // Each wrong row is left out and counted, and the others stay.
  const auto rows = [](const std::string& row) { return ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"quotes\":[{\"symbol\":\"OK\",\"price\":\"1\"}," + row + "]}"); };
  const std::pair<const char*, const char*> bad[] = {
      {"{\"price\":\"1\"}", "has no symbol"},
      {"{\"symbol\":\"A\"}", "has no price"},
      {"{\"symbol\":3,\"price\":\"1\"}", "symbol is not a symbol"},
      {"{\"symbol\":\"\",\"price\":\"1\"}", "symbol is not a symbol"},
      {"{\"symbol\":\"A B\",\"price\":\"1\"}", "symbol is not a symbol"},
      {"{\"symbol\":\"A/B\",\"price\":\"1\"}", "symbol is not a symbol"},
      {"{\"symbol\":\"AAAAAAAAAAAAAAAAAAAAAAAAA\",\"price\":\"1\"}", "symbol is not a symbol"},
      {"{\"symbol\":\"A\",\"price\":189.42}", "price"},
      {"{\"symbol\":\"A\",\"price\":\"\"}", "price"},
      {"{\"symbol\":\"A\",\"price\":\"n/a\"}", "price is text with a number in it"},
      {"{\"symbol\":\"A\",\"price\":\"1234567890123456789012345\"}", "price"},
      {"{\"symbol\":\"A\",\"price\":\"1\",\"change\":5}", "change"},
      {"{\"symbol\":\"A\",\"price\":\"1\",\"change\":\"1234567890123456789012345\"}", "change"},
      {"{\"symbol\":\"A\",\"price\":\"1\\n2\"}", "price"},
      {"3", "is not an object"},
      {"null", "is not an object"}};
  for (const auto& [row, why] : bad) {
    data = rows(row);
    Check(data.ok && data.quotes.size() == 1 && data.dropped == 1 && data.warnings.size() == 1 && Has(data.warnings[0], why), std::string("a wrong row: ") + row + " -> " + Joined(data.warnings));
  }
  data = rows("{\"symbol\":\"A\",\"price\":\"1234567890123456789012x4\",\"change\":\"" + std::string(24, '1') + "\"}");
  Check(data.ok && data.quotes.size() == 2, "a price of 24 bytes and a change of 24 bytes are fine");
  // At most 12 rows.
  std::string twelve = "{\"v\":1,\"layout\":\"quotes\",\"quotes\":[";
  for (int i = 0; i < 14; ++i) twelve += std::string(i ? "," : "") + "{\"symbol\":\"S" + std::to_string(i) + "\",\"price\":\"1\"}";
  data = ReadSectionData(twelve + "]}");
  Check(data.ok && data.quotes.size() == 12 && data.ignored == 2, "at most 12 quotes, the rest ignored: " + std::to_string(data.quotes.size()));
  std::string eleven = "{\"v\":1,\"layout\":\"quotes\",\"quotes\":[";
  for (int i = 0; i < 12; ++i) eleven += std::string(i ? "," : "") + "{\"symbol\":\"S" + std::to_string(i) + "\",\"price\":\"1\"}";
  data = ReadSectionData(eleven + "]}");
  Check(data.ok && data.quotes.size() == 12 && data.ignored == 0, "exactly 12 are all read");

  // Which layouts a section takes.
  for (const SectionKind kind : {SectionKind::kUnwatched, SectionKind::kCalendar, SectionKind::kFeed, SectionKind::kHtml}) {
    for (const DataLayout layout : {DataLayout::kList, DataLayout::kTable, DataLayout::kStat, DataLayout::kText, DataLayout::kQuotes}) {
      Check(!LayoutFitsSection(kind, layout), std::string(SectionKindName(kind)) + " takes no printed data");
    }
  }
  for (const SectionKind kind : {SectionKind::kScript, SectionKind::kMod}) {
    for (const DataLayout layout : {DataLayout::kList, DataLayout::kTable, DataLayout::kStat, DataLayout::kText, DataLayout::kQuotes}) {
      Check(LayoutFitsSection(kind, layout), std::string(SectionKindName(kind)) + " takes any layout");
    }
  }
  for (const DataLayout layout : {DataLayout::kList, DataLayout::kTable, DataLayout::kStat, DataLayout::kText}) Check(!LayoutFitsSection(SectionKind::kQuotes, layout), "quotes takes only the quotes layout");
  Check(LayoutFitsSection(SectionKind::kQuotes, DataLayout::kQuotes), "quotes takes the quotes layout");

  // What a quotes section draws.
  const PageSection section = OnlySection("id = \"q\"\nkind = \"quotes\"\nsymbols = [\"NVDA\", \"AAPL\", \"MSFT\"]\nsource = \"script:quotes\"", "a quotes section");
  data = ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"quotes\":[{\"symbol\":\"AAPL\",\"price\":\"189.42\",\"change\":\"+1.2%\"},{\"symbol\":\"TSLA\",\"price\":\"1\"},{\"symbol\":\"NVDA\",\"price\":\"900\"},"
                         "{\"symbol\":\"AAPL\",\"price\":\"2\"}]}");
  std::vector<QuoteRow> shown = QuoteRowsFor(section, data);
  Check(shown.size() == 3 && shown[0] == QuoteRow{"NVDA", "900", "", true} && shown[1] == QuoteRow{"AAPL", "189.42", "+1.2%", true} && shown[2] == QuoteRow{"MSFT", "", "", false},
        "one row for each symbol, in the section's order, the first row of a symbol, a missing one marked, a symbol that was not asked for left out");
  Check(QuoteRowsFor(section, ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"quotes\":[]}")).size() == 3 && !QuoteRowsFor(section, ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"quotes\":[]}"))[0].present,
        "no quotes: every symbol is marked missing");
  Check(QuoteRowsFor(section, ReadSectionData("{\"v\":1,\"layout\":\"list\",\"items\":[]}")).empty(), "data of another layout draws nothing");
  Check(QuoteRowsFor(section, ReadSectionData("not json")).empty(), "data that is not ok draws nothing");
  const PageSection script = OnlySection("id = \"s\"\nkind = \"script\"\nrun = \"x\"", "a script section");
  Check(QuoteRowsFor(script, data).empty(), "a section that is not quotes draws no quotes");
  // `symbol` is compared as it is written.
  data = ReadSectionData("{\"v\":1,\"layout\":\"quotes\",\"quotes\":[{\"symbol\":\"aapl\",\"price\":\"1\"}]}");
  shown = QuoteRowsFor(section, data);
  Check(shown.size() == 3 && !shown[1].present, "a symbol in other capitals is another symbol");
}

void ShippedExample(const char* path) {
  g_section = "shipped example";
  std::ifstream in(path, std::ios::binary);
  Check(static_cast<bool>(in), std::string("the example opens: ") + path);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const PageFile file = ReadPageFile("morning", text);
  Check(file.ok && file.warnings.empty() && file.more_warnings == 0, "it reads without a warning: " + Joined(file.warnings) + file.error);
  Check(file.title == "Morning" && file.columns == 2 && file.refresh_seconds == 900 && file.sections.size() == 6, "its page");
  const std::vector<SectionKind> kinds = {SectionKind::kUnwatched, SectionKind::kQuotes, SectionKind::kCalendar, SectionKind::kFeed, SectionKind::kScript, SectionKind::kMod};
  for (size_t i = 0; i < kinds.size() && i < file.sections.size(); ++i) Check(file.sections[i].kind == kinds[i], "section " + std::to_string(i + 1) + " is " + SectionKindName(kinds[i]));
  Check(file.Find("today") != nullptr && file.Find("today")->ics_secret == "CALENDAR_ICS", "the calendar is kept in a secret");
  Check(Has(text, "Copyright 2026 Crescent Authors. MIT License."), "the file has the license line");
}

}  // namespace

int main(int argc, char** argv) {
  Ids();
  Folders();
  PageKeys();
  SectionBasics();
  SectionKinds();
  Addresses();
  Needs();
  Html();
  DataLists();
  DataOthers();
  DataDocuments();
  Loopback();
  Diagnostics();
  Quotes();
  Hostile();
  if (argc > 1) {
    ShippedExample(argv[1]);
  } else {
    Check(false, "no path to the shipped example was given");
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
