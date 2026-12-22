// Copyright 2026 Crescent Authors. MIT License.
// Your own pages, the core (v0.2 step 7, row 19): the folders `pages/<name>/`, the `page.toml` in each, and the data a section is drawn from. The portable half:
// it reads no file and starts nothing. The caller passes names and text. **The browser does not read `pages/` yet, and nothing is drawn.** Which page opens when is in
// pages_schedule.h. Design: docs/plans/v0.2/themes-boosts-mods.md, B4.
//
//   # pages/morning/page.toml
//   v = 1
//   title = "Morning"
//   columns = 2                 # 1 to 3
//   refresh = "15m"             # 5m to 24h: the default for sections that fetch
//
//   [[section]]
//   id = "pint"
//   kind = "unwatched"
//   feed = "https://www.youtube.com/@cheekypint"
//   show = 1
//
// A page folder's name is the page's id (IsPageId). Each [[section]] has an `id` (IsEntryId, unique in the page), a `kind` and the keys of that kind:
//
//   unwatched  feed (https address), show (1 to 10, default 5), refresh
//   quotes     symbols (1 to 12), source ("script:<name>" or "mod:<id>"), refresh
//   calendar   ics (https address, or the whole value {secret:NAME}), days (1 to 14, default 1), refresh
//   feed       feed (https address), show (1 to 50, default 5), refresh
//   script     run (the name of a file in scripts/), every (30s to 24h)
//   html       file (a name in this folder, ending .html)
//   mod        mod (<user>.<name>)
//
// and `title` (one line, at most 200 bytes) on any of them. A section with any mistake is left out, with one warning ("section 2 \"stocks\": symbols needs at least
// one symbol"), and the page still reads; so does the key that is wrong at the top. A page that does not parse, is larger than kMaxPageFileBytes, has no page.toml or says
// it is for a later version is not loaded (`ok == false`): the caller keeps the last good one. Limits: kMaxPages pages, kMaxPageSections sections.
//
// What a section may do is in PageNeeds: the hosts it loads from, whether it compares with history, which scripts and mods it asks for. Nothing here fetches, runs
// or asks anyone: the consent, the fetcher and the renderer are rows 20 to 23.
//
// What a script prints and a mod sets for a section is checked by ReadSectionData. All text is plain, and every address is http or https.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

// ---- Names and limits ----

inline constexpr char kPagesFolderName[] = "pages";
inline constexpr char kPageFileName[] = "page.toml";

// The plan's limits.
inline constexpr size_t kMaxPages = 16;
inline constexpr size_t kMaxPageSections = 24;
inline constexpr size_t kMaxPageFileBytes = 64u * 1024;
inline constexpr size_t kMaxPageHtmlBytes = 256u * 1024;
inline constexpr size_t kMaxSectionDataBytes = 64u * 1024;
inline constexpr size_t kMaxPageIdBytes = 32;
inline constexpr int64_t kMinPageRefreshSeconds = 5 * 60;
inline constexpr int64_t kMaxPageRefreshSeconds = 24 * 60 * 60;
inline constexpr int64_t kDefaultPageRefreshSeconds = 15 * 60;
inline constexpr int64_t kMinPageColumns = 1;
inline constexpr int64_t kMaxPageColumns = 3;
inline constexpr int64_t kDefaultPageColumns = 1;
inline constexpr int64_t kMaxUnwatchedShow = 10;
inline constexpr size_t kMaxListLayoutItems = 50;
inline constexpr size_t kMaxTableLayoutRows = 50;
inline constexpr size_t kMaxStatLayoutRows = 12;

// Limits the plan does not give. They bound what one page can ask the browser to hold.
inline constexpr size_t kMaxPageFolderEntries = 256;  // entries of pages/ that the caller looks at
inline constexpr size_t kMaxSkippedPageFolders = 16;  // folders skipped for their names that are listed one by one
inline constexpr size_t kMaxPageWarnings = 20;
inline constexpr size_t kMaxPageTitleBytes = 200;
inline constexpr size_t kMaxPageAddressBytes = 2048;
inline constexpr size_t kMaxSectionIdBytes = 48;
inline constexpr int64_t kMaxFeedShow = 50;
inline constexpr int64_t kDefaultShow = 5;
inline constexpr size_t kMaxQuoteSymbols = kMaxStatLayoutRows;
inline constexpr size_t kMaxSymbolBytes = 24;
inline constexpr int64_t kMaxCalendarDays = 14;
inline constexpr int64_t kMinScriptEverySeconds = 30;
inline constexpr int64_t kMaxScriptEverySeconds = 24 * 60 * 60;
inline constexpr size_t kMaxScriptNameBytes = 128;
inline constexpr size_t kMaxHtmlFileNameBytes = 64;
inline constexpr size_t kMaxSecretNameBytes = 64;

// ---- Folders ----

// 1 to 32 of a-z, 0-9 and -, not starting with "-": the rule a theme's id follows.
bool IsPageId(std::string_view id);
// <user>.<name>, each 1 to 32 of a-z, 0-9 and -, starting with a letter or a digit: a mod's id.
bool IsPageModId(std::string_view id);
// What a schedule or a pin may name: a page id, or "mod:" and a mod's id (a mod's start page). An empty text is not one: it is Crescent's own start page, which a
// caller says apart.
bool IsPageRef(std::string_view ref);
// The name of a secret in {secret:NAME}: 1 to 64 of A-Z, 0-9 and _, not starting with a digit. The secrets store (step 5) has not said its own rule yet; this is the
// narrowest one, and a name it takes that this refuses can be added here.
bool IsPageSecretName(std::string_view name);

struct PageFolderSkip {
  std::string name;  // the folder's name when it is a page id (so it was checked); empty for any other name, and for a line about several folders or about pages/ itself
  size_t position = 0;  // the entry's place in the listing of pages/ (1-based, in name order), what says which folder when the name is not shown; 0 for a line about several
  std::string reason;
  bool operator==(const PageFolderSkip&) const = default;
};

struct PageFolders {
  std::vector<std::string> read;  // page ids, in byte order
  std::vector<std::string> unread;  // page ids that are not read only because of the limit of kMaxPages, in byte order (all of them, not only those listed in `skipped`)
  std::vector<PageFolderSkip> skipped;
};

// Which of the folders in pages/ are read. `names` are the folder names, in any order; hidden ones (a leading dot) are passed over in silence. A name that is not a
// page id is skipped with its reason (the first kMaxSkippedPageFolders, then one line for the rest); of the others the first kMaxPages in byte order are read, and
// the rest are skipped with the reason "at most 16 pages are read". `cut_short`: pages/ has more than kMaxPageFolderEntries entries and not all were looked at.
// A name that is not a page id is never put in a skip: it is text the person did not write for this, and may be anything. `positions` (one for each name, or none) are the
// places the names have in the listing; with none, a name's place is its place among `names` in byte order.
PageFolders SelectPageFolders(std::vector<std::string> names, bool cut_short = false, std::vector<size_t> positions = {});
// "pages/morning" for a skip that has a name, "entry 3 of pages/" for one that has only a place, "pages/" for the others.
std::string PageFolderSkipLabel(const PageFolderSkip& skip);

// ---- page.toml ----

enum class SectionKind { kUnwatched, kQuotes, kCalendar, kFeed, kScript, kHtml, kMod };
const char* SectionKindName(SectionKind kind);  // "unwatched", "quotes", "calendar", "feed", "script", "html", "mod"
std::optional<SectionKind> ParseSectionKind(std::string_view name);

// Where a `quotes` section's rows come from.
enum class SectionSource { kNone, kScript, kMod };

struct PageSection {
  size_t number = 0;  // 1-based place of its [[section]] in the file (a section that was left out counts), what a message calls it
  std::string id;
  SectionKind kind = SectionKind::kFeed;
  std::string title;  // trimmed; empty when not written
  // unwatched, feed, calendar: the address, as written but for its trimming, and its host (lowercase, no port, no trailing dot). `ics` is empty and `ics_secret` set
  // for a calendar whose address is {secret:NAME}: the host is then not known.
  std::string address;
  std::string host;
  std::string ics_secret;
  int64_t show = kDefaultShow;  // unwatched, feed
  int64_t days = 1;             // calendar
  std::vector<std::string> symbols;  // quotes
  SectionSource source = SectionSource::kNone;  // quotes
  std::string source_name;                      // the script's name, or the mod's id
  std::string run;                              // script: the name of the file in scripts/
  int64_t every_seconds = 0;                    // script
  std::string file;                             // html
  std::string mod;                              // mod
  int64_t refresh_seconds = 0;                  // unwatched, quotes, calendar, feed: the section's own, else the page's. 0 for the other kinds
  bool operator==(const PageSection&) const = default;
};

struct PageFile {
  bool ok = false;  // false: not loaded; `error` says why
  std::string error;
  size_t error_line = 0;    // 1-based, for a parse error; 0 for the other reasons
  size_t error_column = 0;  // 1-based
  std::string id;     // the folder's name
  std::string title;  // `title`, else the id
  int64_t columns = kDefaultPageColumns;
  int64_t refresh_seconds = kDefaultPageRefreshSeconds;
  std::vector<PageSection> sections;  // those that read cleanly, in the file's order, at most kMaxPageSections
  std::vector<std::string> warnings;  // at most kMaxPageWarnings
  size_t more_warnings = 0;
  const PageSection* Find(std::string_view section_id) const;
  bool operator==(const PageFile&) const = default;
};

// Reads one page. `id` is the folder's name (one SelectPageFolders chose), `text` its page.toml, none when it has none.
PageFile ReadPageFile(std::string_view id, std::optional<std::string_view> text);

// What a page would load or ask for, for the consent prompt and for Settings > Pages. Nothing here is decided by the page's own words about itself: it is read from
// its sections.
struct PageNeeds {
  std::vector<std::string> hosts;  // each host the sections fetch from, once, in byte order
  size_t secret_addresses = 0;     // calendars whose address is a secret: their host is not known here
  bool history = false;            // an `unwatched` section: it compares a feed with this Profile's history, in the browser only
  std::vector<std::string> scripts;     // the names of the files in scripts/ it runs, once each, in byte order
  std::vector<std::string> mods;        // the ids of the mods it needs (a `mod` section, or a quotes source), once each, in byte order
  std::vector<std::string> html_files;  // the files of its folder it shows, once each, in byte order
  bool operator==(const PageNeeds&) const = default;
};
PageNeeds PageNeedsOf(const PageFile& file);
// "loads from youtube.com, news.ycombinator.com and one calendar address; compares with your history; runs scripts/ci-status": what Settings and the prompt say.
// Empty when the page asks for nothing.
std::string PageNeedsText(const PageNeeds& needs);
// The same in counts, with no host, script, mod or file name in it: "loads from 3 hosts and one calendar address; compares feeds with your history; runs 2 scripts; uses 1 mod;
// shows 1 html file". For a report that is printed or pasted (`config check`): those names are text the person wrote, and may hold a secret. Empty when nothing.
std::string PageNeedsSummary(const PageNeeds& needs);

// An `html` section's file (the whole file's bytes): empty when it may be shown, else why not (over kMaxPageHtmlBytes, not UTF-8, a NUL, a <link> or <base> element or an
// http-equiv attribute, which could reach the network or navigate whatever the frame's policy says). The page is shown in a frame that runs no script; nothing is
// removed from it here.
std::string CheckHtmlSection(std::string_view bytes);

// ---- Addresses and times ----

// The rule of a section's `feed` and `ics`, for an address the browser comes to on its own (a redirect, a feed named by a page): https, a host that is a name and not
// this computer's, no user name or password, at most kMaxPageAddressBytes. The host, or none.
std::optional<std::string> PageFetchHost(std::string_view url);

// A time such as 2026-12-13T08:00:00Z (a Z or an offset, an optional fraction), as seconds since 1970-01-01 UTC. None when it is not one, or before 1970.
std::optional<int64_t> ParsePageTime(std::string_view text);

// ---- What a script prints and a mod sets ----

enum class DataLayout { kList, kTable, kStat, kText, kQuotes };
const char* DataLayoutName(DataLayout layout);  // "list", "table", "stat", "text", "quotes"

enum class DataTone { kNormal, kAccent, kWarn };

struct DataItem {  // list
  std::string title;
  std::string subtitle;
  std::string url;    // http or https; empty when none
  std::string badge;  // at most kMaxDataBadgeBytes; empty when none
  DataTone tone = DataTone::kNormal;
  bool operator==(const DataItem&) const = default;
};

struct DataStat {  // stat
  std::string label;
  std::string value;
  std::string delta;  // empty when none
  bool operator==(const DataStat&) const = default;
};

inline constexpr size_t kMaxQuoteRows = kMaxStatLayoutRows;
inline constexpr size_t kMaxQuotePriceBytes = 24;
inline constexpr size_t kMaxQuoteChangeBytes = 24;
struct DataQuote {  // quotes: one symbol's price. Both are text as the script wants them shown ("189.42", "+1.2%"): nothing here does arithmetic or formats a number
  std::string symbol;  // IsSymbol
  std::string price;   // 1 to kMaxQuotePriceBytes, with a digit in it
  std::string change;  // at most kMaxQuoteChangeBytes; empty when none
  bool operator==(const DataQuote&) const = default;
};
inline constexpr size_t kMaxDataTextBytes = 200;       // a title, a subtitle, a cell, a label, a value
inline constexpr size_t kMaxDataBadgeBytes = 16;
inline constexpr size_t kMaxDataDeltaBytes = 40;
inline constexpr size_t kMaxDataParagraphBytes = 2000;  // layout "text"
inline constexpr size_t kMaxTableColumns = 8;
inline constexpr size_t kMaxTableHeadingBytes = 40;
inline constexpr size_t kMaxDataWarnings = 10;

struct SectionData {
  bool ok = false;      // false: nothing of it is kept; `problem` says why
  std::string problem;  // "printed more than 64 KiB", "layout must be list, table, stat or text"
  DataLayout layout = DataLayout::kList;
  std::optional<int64_t> updated;  // the `updated` time, as seconds since 1970-01-01 UTC; none when not given or not readable
  std::vector<DataItem> items;                      // list
  std::vector<std::string> columns;                 // table
  std::vector<std::vector<std::string>> rows;       // table: each as many cells as `columns`
  std::vector<DataStat> stats;                      // stat
  std::vector<DataQuote> quotes;                    // quotes
  std::string text;                                 // text
  size_t dropped = 0;  // items, rows or stats left out for what was wrong with them
  size_t ignored = 0;  // items, rows or stats past the layout's limit, not read
  std::vector<std::string> warnings;  // what was wrong, for the first kMaxDataWarnings of those dropped, and `updated` if it was not read
  bool operator==(const SectionData&) const = default;
};

// Reads what a program printed or a mod set: JSON (RFC 8259 and nothing more) of at most kMaxSectionDataBytes, with "v": 1, a "layout" (list, table, stat or text), an
// optional "updated" (a time such as 2026-12-13T08:00:00Z, with a Z or an offset) and the layout's own member:
//   list   "items": up to 50 of { "title" (needed), "subtitle", "url", "badge", "tone" ("normal", "accent" or "warn") }
//   table  "columns": 1 to 8 headings, "rows": up to 50, each a list of exactly that many texts
//   stat   "stats": up to 12 of { "label" and "value" (needed), "delta" }
//   text   "text": one paragraph, no line break, up to 2,000 bytes
//   quotes "quotes": up to 12 of { "symbol" (needed, as in `symbols`), "price" (needed: text with a digit in it, up to 24 bytes), "change" (up to 24 bytes) }
// A text is UTF-8 with no control character, trimmed, and at most kMaxDataTextBytes (a badge 16, a delta 40, a heading 40). An item, row or stat that is wrong is left out
// and counted in `dropped`; the layout's member being missing, or the document not being JSON, is not readable. Other members are ignored.
SectionData ReadSectionData(std::string_view text);

// Which layouts a section takes from what a script prints or a mod sets. A `quotes` section takes the `quotes` layout and no other; a `script` or `mod` section takes any;
// the other kinds are fetched or shown by Crescent and take no printed data.
bool LayoutFitsSection(SectionKind kind, DataLayout layout);

// What a `quotes` section draws: one row for each of its `symbols`, in that order, with the price and change the data gave for it (the first row of that symbol). A symbol
// the data left out is a row with `present` false, to be shown as having no price. A row of the data for a symbol the section did not ask for is not drawn. Empty for a
// section that is not `quotes`, and for data that is not ok or not the `quotes` layout.
struct QuoteRow {
  std::string symbol;
  std::string price;
  std::string change;
  bool present = false;
  bool operator==(const QuoteRow&) const = default;
};
std::vector<QuoteRow> QuoteRowsFor(const PageSection& section, const SectionData& data);

}  // namespace crescent::config
