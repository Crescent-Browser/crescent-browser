// Copyright 2026 Crescent Authors. MIT License.
// Tests for provider_rows.h: what a provider prints, line by line, against every limit of the output table of docs/plans/v0.2/files-and-rules.md (item b).
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/provider_rows.h"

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

std::string Describe(const ProviderRows& result) {
  std::string out = std::to_string(result.rows.size()) + " rows, " + std::to_string(result.dropped) + " dropped, " + std::to_string(result.ignored) + " ignored" +
                    (result.over_limit ? ", over the limit" : "");
  for (const ProviderRow& row : result.rows) out += " [" + row.label + "|" + row.value + "|" + row.subtitle + "]";
  return out;
}

// One output that must give exactly these rows and nothing dropped.
void Rows(const std::string& output, const std::vector<ProviderRow>& want, const std::string& what, const ProviderRowLimits& limits = ProviderRowLimits()) {
  const ProviderRows got = ParseProviderRows(output, limits);
  Check(got.rows == want && got.dropped == 0 && got.ignored == 0 && !got.over_limit, what + ": " + Describe(got));
}

// One output that must give no row and drop `dropped` lines.
void Dropped(const std::string& output, size_t dropped, const std::string& what, const ProviderRowLimits& limits = ProviderRowLimits()) {
  const ProviderRows got = ParseProviderRows(output, limits);
  Check(got.rows.empty() && got.dropped == dropped && got.ignored == 0 && !got.over_limit, what + ": " + Describe(got));
}

void Fields() {
  g_section = "fields";
  Rows("Fix login\tPROJ-1\tIn progress\n", {{"Fix login", "PROJ-1", "In progress"}}, "label, value and subtitle");
  Rows("Fix login\tPROJ-1\n", {{"Fix login", "PROJ-1", ""}}, "label and value");
  Rows("https://example.com/a\n", {{"https://example.com/a", "https://example.com/a", ""}}, "no TAB: the value is the label");
  Rows("  Fix  \t  PROJ-1 \t  sub  \n", {{"  Fix  ", "  PROJ-1 ", "  sub  "}}, "nothing is trimmed: a field is what the program printed");
  Rows(" a\n", {{" a", " a", ""}}, "with no TAB the value is the label exactly as printed, a space included");
  Rows("a\t\xC2\xA0v\xC2\xA0\n", {{"a", "\xC2\xA0v\xC2\xA0", ""}}, "no-break spaces around a value stay");
  Rows("a\tb\t\n", {{"a", "b", ""}}, "two TABs and an empty subtitle: a row with no subtitle");
  Rows("a b c\n", {{"a b c", "a b c", ""}}, "spaces inside a label stay");
  Rows("one\ttwo\nthree\tfour\tfive\nsix\n", {{"one", "two", ""}, {"three", "four", "five"}, {"six", "six", ""}}, "the program's order is kept");
  Rows("", {}, "an empty output");
  Rows("\n\n\r\n\n", {}, "only empty lines");
  Rows("\xC3\xA9\xE2\x82\xAC\t\xE4\xB8\xAD\xE6\x96\x87\t\xF0\x9F\x98\x80\n", {{"\xC3\xA9\xE2\x82\xAC", "\xE4\xB8\xAD\xE6\x96\x87", "\xF0\x9F\x98\x80"}}, "UTF-8 of every length is kept");
  Dropped("\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB\tx\n", 1, "an emoji joined with a zero-width joiner (U+200D) is refused, as U+200B to U+200F are");
  Rows("a\xC2\xA0\x62\tv\n", {{"a\xC2\xA0\x62", "v", ""}}, "a no-break space is a character, not a control");
}

void TabCounts() {
  g_section = "TAB counts";
  Dropped("a\tb\tc\td\n", 1, "three TABs are one field too many");
  Dropped("a\tb\tc\t\n", 1, "three TABs with an empty fourth field");
  Dropped("a\t\t\t\n", 1, "only TABs after a label");
  Dropped("a\t\n", 1, "one TAB and an empty value");
  Dropped("a\t\tc\n", 1, "an empty value between two TABs");
  Dropped("\tb\n", 1, "an empty label");
  Dropped("\t\n", 1, "TAB alone");
  Dropped("   \tb\n", 1, "a label of spaces is dropped");
  Dropped(" \tb\n", 1, "a label of one space is dropped");
  Dropped("a\t   \n", 1, "a value of spaces is dropped");
  Dropped("   \n", 1, "with no TAB, a line of spaces is a label of spaces: dropped, and not skipped as an empty line");
  Rows("\xC2\xA0\tb\n", {{"\xC2\xA0", "b", ""}}, "a label of a no-break space is not only spaces (U+00A0 is shown)");
  const ProviderRows mixed = ParseProviderRows("good\tv\nbad\ta\tb\tc\nalso good\n", ProviderRowLimits());
  Check(mixed.rows.size() == 2 && mixed.dropped == 1 && mixed.rows[0].label == "good" && mixed.rows[1].label == "also good", "a dropped line does not take the others with it: " + Describe(mixed));
}

void LineEnds() {
  g_section = "line ends";
  const std::vector<ProviderRow> two = {{"a", "1", ""}, {"b", "2", ""}};
  Rows("a\t1\nb\t2\n", two, "LF");
  Rows("a\t1\r\nb\t2\r\n", two, "CRLF");
  Rows("a\t1\nb\t2", two, "no line end after the last line");
  Rows("a\t1\r\nb\t2", two, "CRLF, and no line end after the last line");
  Rows("a\t1\r\n\r\nb\t2\n\n", two, "empty lines between and after");
  Rows("a\t1\nb\t2\r\n", two, "LF and CRLF in one output");
  Dropped("a\t1\r\r\n", 1, "only the CR before the LF ends the line; another one is a control character");
  Dropped("a\t1\rb\t2\n", 1, "a CR alone does not end a line");
  Dropped("a\t1\r", 1, "a CR at the very end, with no LF after it, is a lone CR: the line is dropped");
  Dropped("\r", 1, "a CR alone, with no LF, is a line that holds a CR");
  Rows("\r\n", {}, "CRLF alone is an empty line");
  Dropped("a\r\t1\n", 1, "a CR before a TAB is inside the line");
  const ProviderRows two_crs = ParseProviderRows("a\t1\r\r\nb\t2\n", ProviderRowLimits());
  Check(two_crs.rows.size() == 1 && two_crs.rows[0].label == "b" && two_crs.dropped == 1, "two CRs before an LF: the first stays, the line is dropped, the next line is read: " + Describe(two_crs));
  const ProviderRows after_lone = ParseProviderRows("a\t1\rb\t2\nc\t3\r\n", ProviderRowLimits());
  Check(after_lone.rows.size() == 1 && after_lone.rows[0].label == "c" && after_lone.dropped == 1, "a lone CR drops its own line only: " + Describe(after_lone));
}

void Limits() {
  g_section = "limits";
  const std::string max_label(kMaxProviderLabelBytes, 'l');
  const std::string max_subtitle(kMaxProviderSubtitleBytes, 's');
  const std::string max_value(kMaxProviderValueBytes, 'v');
  Rows(max_label + "\tv\t" + max_subtitle + "\n", {{max_label, "v", max_subtitle}}, "a 200-byte label and a 200-byte subtitle");
  Rows("l\t" + max_value + "\n", {{"l", max_value, ""}}, "a 2,048-byte value");
  Dropped(max_label + "l\tv\n", 1, "a 201-byte label");
  Dropped("l\tv\t" + max_subtitle + "s\n", 1, "a 201-byte subtitle");
  Dropped("l\t" + max_value + "v\n", 1, "a 2,049-byte value");
  Dropped(max_label + "l\n", 1, "with no TAB the label is the value: a 201-byte one is over the label limit");
  Rows(max_label + "\n", {{max_label, max_label, ""}}, "with no TAB a 200-byte line is a row");
  // The limits count bytes: 100 two-byte characters are 200 bytes.
  std::string two_byte, over;
  for (int i = 0; i < 100; ++i) two_byte += "\xC3\xA9";
  over = two_byte + "\xC3\xA9";
  Rows(two_byte + "\tv\n", {{two_byte, "v", ""}}, "100 characters of two bytes are 200 bytes");
  Dropped(over + "\tv\n", 1, "101 characters of two bytes are over");
  // Not cut: a line over a limit is dropped whole, and the rows around it stay.
  const ProviderRows around = ParseProviderRows("a\t1\n" + max_label + "l\tv\nc\t3\n", ProviderRowLimits());
  Check(around.rows.size() == 2 && around.dropped == 1 && around.rows[0].label == "a" && around.rows[1].label == "c", "an over-long line is dropped, not cut: " + Describe(around));
  // The limits are the table's unless a caller gives others.
  ProviderRowLimits small;
  small.max_label_bytes = 3;
  small.max_value_bytes = 4;
  small.max_subtitle_bytes = 5;
  Rows("abc\tabcd\tabcde\n", {{"abc", "abcd", "abcde"}}, "a caller's limits are the ones used (at them)", small);
  Dropped("abcd\tv\n", 1, "...over the label limit", small);
  Dropped("a\tabcde\n", 1, "...over the value limit", small);
  Dropped("a\tb\tabcdef\n", 1, "...over the subtitle limit", small);
}

void RowsRead() {
  g_section = "rows read";
  std::string fifty;
  for (size_t i = 0; i < kMaxProviderRowsRead; ++i) fifty += "row" + std::to_string(i) + "\tv\n";
  ProviderRows got = ParseProviderRows(fifty, ProviderRowLimits());
  Check(got.rows.size() == 50 && got.ignored == 0 && got.dropped == 0, "50 rows are all read: " + Describe(got));
  got = ParseProviderRows(fifty + "row50\tv\nrow51\tv\n", ProviderRowLimits());
  Check(got.rows.size() == 50 && got.ignored == 2 && got.dropped == 0 && got.rows.back().label == "row49", "the rows after the 50th are ignored, and counted: " + Describe(got));
  // A dropped line is not a row, so it does not use one of the 50.
  std::string with_bad;
  for (int i = 0; i < 10; ++i) with_bad += "bad\ta\tb\tc\n";
  with_bad += fifty;
  got = ParseProviderRows(with_bad, ProviderRowLimits());
  Check(got.rows.size() == 50 && got.dropped == 10 && got.ignored == 0, "ten dropped lines do not take places: " + Describe(got));
  // A line after the 50th is ignored whatever it holds: it is not read, so it is not dropped.
  got = ParseProviderRows(fifty + "bad\ta\tb\tc\n\n\xff\xfe\n", ProviderRowLimits());
  Check(got.rows.size() == 50 && got.dropped == 0 && got.ignored == 2, "lines past the 50th are ignored, bad or not, and empty ones are not counted: " + Describe(got));
  ProviderRowLimits three;
  three.max_rows = 3;
  got = ParseProviderRows("a\nb\nc\nd\ne\n", three);
  Check(got.rows.size() == 3 && got.ignored == 2 && got.rows[2].label == "c", "a caller's row count is the one used: " + Describe(got));
}

void OutputSize() {
  g_section = "output size";
  // Exactly 64 KiB of rows is fine; 64 KiB and a byte fails the run.
  std::string rows;
  while (rows.size() + 16 <= kMaxProviderOutputBytes) rows += "0123456789abcd\n";
  while (rows.size() < kMaxProviderOutputBytes) rows += "\n";
  Check(rows.size() == kMaxProviderOutputBytes, "the test output is exactly 64 KiB");
  ProviderRows got = ParseProviderRows(rows, ProviderRowLimits());
  Check(!got.over_limit && got.rows.size() == 50 && got.ignored > 0, "64 KiB is not over the limit: " + Describe(got));
  got = ParseProviderRows(rows + "\n", ProviderRowLimits());
  Check(got.over_limit && got.rows.empty() && got.dropped == 0 && got.ignored == 0, "64 KiB and one byte is over, and gives no rows: " + Describe(got));
  // One MiB with no line end: the run failed, and nothing was read.
  got = ParseProviderRows(std::string(1024 * 1024, 'a'), ProviderRowLimits());
  Check(got.over_limit && got.rows.empty() && got.dropped == 0, "1 MiB with no line end is over the limit: " + Describe(got));
  // 64 KiB with no line end is one line, over every limit of a field.
  got = ParseProviderRows(std::string(kMaxProviderOutputBytes, 'a'), ProviderRowLimits());
  Check(!got.over_limit && got.rows.empty() && got.dropped == 1, "64 KiB with no line end is one dropped line: " + Describe(got));
  // Many short lines in one output, to the byte limit.
  std::string many;
  while (many.size() + 2 <= kMaxProviderOutputBytes) many += "x\n";
  got = ParseProviderRows(many, ProviderRowLimits());
  Check(!got.over_limit && got.rows.size() == 50 && got.ignored == many.size() / 2 - 50, "32,768 lines: 50 rows, the rest ignored: " + Describe(got));
  ProviderRowLimits tiny;
  tiny.max_bytes = 10;
  got = ParseProviderRows("0123456789\n", tiny);
  Check(got.over_limit, "a caller's byte limit is the one used (11 bytes against 10)");
  got = ParseProviderRows("012345678\n", tiny);
  Check(!got.over_limit && got.rows.size() == 1, "...and 10 bytes are fine");
}

void BadBytes() {
  g_section = "bytes that are not UTF-8";
  Dropped("\xFF\xFE\n", 1, "bytes that are never UTF-8");
  Dropped("\xC0\x80\n", 1, "an overlong NUL");
  Dropped("\xC1\xBF\n", 1, "an overlong two-byte form");
  Dropped("\xED\xA0\x80\n", 1, "a surrogate");
  Dropped("\xF4\x90\x80\x80\n", 1, "a code point past U+10FFFF");
  Dropped("a\xE2\x82\n", 1, "a character cut short at the end of the line");
  Dropped("a\x80\n", 1, "a continuation byte on its own");
  Dropped("a\tb\t\xFF\n", 1, "a bad byte in the subtitle");
  Dropped("a\t\xFF\n", 1, "a bad byte in the value");
  const ProviderRows around = ParseProviderRows("a\t1\n\xFF\xFE\nc\t3\n", ProviderRowLimits());
  Check(around.rows.size() == 2 && around.dropped == 1 && around.rows[1].label == "c", "the lines around a bad one are kept: " + Describe(around));
}

void Characters() {
  g_section = "characters";
  // One rule for a row's label, value and subtitle: C0, DEL, C1, the line and paragraph separators, and the characters that are not seen or that change how text runs.
  const std::vector<std::pair<std::string, const char*>> bad = {
      {"\x01", "SOH"},
      {"\x1F", "US"},
      {"\x7F", "DEL"},
      {std::string("\0", 1), "NUL"},
      {"\xC2\x80", "C1 start"},
      {"\xC2\x85", "NEL"},
      {"\xC2\x9F", "C1 end"},
      {"\xE2\x80\xA8", "line separator"},
      {"\xE2\x80\xA9", "paragraph separator"},
      {"\xE2\x80\x8E", "left-to-right mark"},
      {"\xE2\x80\x8F", "right-to-left mark"},
      {"\xE2\x80\xAA", "left-to-right embedding"},
      {"\xE2\x80\xAE", "right-to-left override"},
      {"\xE2\x81\xA6", "left-to-right isolate"},
      {"\xE2\x81\xA9", "pop directional isolate"},
      {"\x1B", "escape"},
      {"\xD8\x9C", "Arabic letter mark"},
      {"\xE2\x80\x8B", "zero-width space"},
      {"\xE2\x80\x8C", "zero-width non-joiner"},
      {"\xE2\x80\x8D", "zero-width joiner"},
      {"\xE2\x81\xA0", "word joiner"},
      {"\xE2\x81\xA4", "invisible plus"},
      {"\xE2\x81\xAA", "inhibit symmetric swapping"},
      {"\xE2\x81\xAF", "nominal digit shapes"},
      {"\xEF\xBB\xBF", "zero-width no-break space"},
  };
  for (const auto& [text, name] : bad) {
    Dropped("a" + text + "b\tv\n", 1, std::string("a ") + name + " in the label");
    Dropped("a\tb" + text + "c\n", 1, std::string("a ") + name + " in the value");
    Dropped("a\tb\tc" + text + "d\n", 1, std::string("a ") + name + " in the subtitle");
  }
  // Just outside the ranges.
  Rows("a\xC2\xA0\x62\tv\n", {{"a\xC2\xA0\x62", "v", ""}}, "U+00A0 is not a control");
  Rows("a\xE2\x80\xAF\x62\tv\n", {{"a\xE2\x80\xAF\x62", "v", ""}}, "U+202F is not a control");
  Rows("a\xE2\x81\xA5\x62\tv\n", {{"a\xE2\x81\xA5\x62", "v", ""}}, "U+2065 (not assigned) is between two ranges and is not one");
  Rows("a\xE2\x81\xB0\x62\tv\n", {{"a\xE2\x81\xB0\x62", "v", ""}}, "U+2070 is after the last range");
  Rows("a ~ z\tv\n", {{"a ~ z", "v", ""}}, "a tilde and spaces");
  // A label that shows nothing is not a label.
  Dropped("\xE2\x80\x8B\tv\n", 1, "a label of only U+200B");
  Dropped("\xD8\x9C\tv\n", 1, "a label of only U+061C");
  Dropped("\xE2\x80\x8B\xE2\x80\x8B\n", 1, "with no TAB, two zero-width spaces");
  Dropped("a\t\xE2\x80\x8B\n", 1, "a value of only U+200B");
  Dropped("a\tb\t\xEF\xBB\xBF\n", 1, "a subtitle of only a byte order mark");
  Rows("a\tb\t\n", {{"a", "b", ""}}, "an empty subtitle is not forbidden");
}

std::string Hex(uint32_t cp) {
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "U+%04X", static_cast<unsigned>(cp));
  return buffer;
}

std::string Utf8Of(uint32_t cp) {
  std::string out;
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
  return out;
}

// HasForbiddenRowCharacter at the edge of every range. The list is written out here, not read from the code.
void ForbiddenRanges() {
  g_section = "the character rule";
  struct Range {
    uint32_t first, last;
  };
  const Range forbidden[] = {{0x0000, 0x001F}, {0x007F, 0x009F}, {0x061C, 0x061C}, {0x200B, 0x200F}, {0x2028, 0x2029},
                             {0x202A, 0x202E}, {0x2060, 0x2064}, {0x2066, 0x206F}, {0xFEFF, 0xFEFF}};
  for (const Range& range : forbidden) {
    const std::string name = Hex(range.first) + " to " + Hex(range.last);
    Check(HasForbiddenRowCharacter(Utf8Of(range.first)), name + ": the first");
    Check(HasForbiddenRowCharacter(Utf8Of(range.last)), name + ": the last");
    Check(HasForbiddenRowCharacter("a" + Utf8Of(range.first) + "b") && HasForbiddenRowCharacter("a" + Utf8Of(range.last) + "b"), name + ": inside a text");
  }
  // Allowed: the character before and after each range (unless it is the next range's own edge).
  for (const uint32_t cp : {0x0020u, 0x007Eu, 0x00A0u, 0x061Bu, 0x061Du, 0x200Au, 0x2010u, 0x2027u, 0x202Fu, 0x205Fu, 0x2065u, 0x2070u, 0xFEFEu, 0xFF00u, 0x10FFFFu, 0x1F600u}) {
    Check(!HasForbiddenRowCharacter(Utf8Of(cp)), "allowed: " + Hex(cp));
  }
  // Every code point from 0 to U+FFFF is on one side or the other, as the lists say.
  for (uint32_t cp = 0; cp <= 0xFFFF; ++cp) {
    if (cp >= 0xD800 && cp <= 0xDFFF) continue;  // surrogates have no UTF-8
    bool in = false;
    for (const Range& range : forbidden) in = in || (cp >= range.first && cp <= range.last);
    if (HasForbiddenRowCharacter(Utf8Of(cp)) != in) {
      Check(false, Hex(cp) + " is on the wrong side");
      break;
    }
  }
  Check(!HasForbiddenRowCharacter("") && !HasForbiddenRowCharacter("plain text, 123 ~"), "text with nothing in it that a row may not hold");
  // Bytes that are not UTF-8 are refused too.
  for (const char* broken : {"\xFF", "\xC0\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "a\xE2\x82", "\x80"}) Check(HasForbiddenRowCharacter(broken), "bytes that are not UTF-8");
  Check(HasForbiddenRowCharacter(std::string("a\0b", 3)), "a NUL inside a text");
}

void Addresses() {
  g_section = "addresses";
  ProviderRowLimits address;
  address.value_is_address = true;
  Rows("Fix\thttps://acme.atlassian.net/browse/A-1\tIn progress\n", {{"Fix", "https://acme.atlassian.net/browse/A-1", "In progress"}}, "an https address", address);
  Rows("Fix\thttp://localhost:8080/x?y=1#z\n", {{"Fix", "http://localhost:8080/x?y=1#z", ""}}, "an http address with a port, a query and a fragment", address);
  Rows("Fix\tHTTPS://Example.com\n", {{"Fix", "HTTPS://Example.com", ""}}, "an upper-case scheme", address);
  Rows("https://example.com/a\n", {{"https://example.com/a", "https://example.com/a", ""}}, "no TAB: the label is the address", address);
  Dropped("Fix\tPROJ-1\n", 1, "a value that is not an address", address);
  Dropped("Fix\n", 1, "no TAB, and the label is not an address", address);
  Dropped("Fix\tftp://example.com/a\n", 1, "another scheme", address);
  Dropped("Fix\tjavascript:alert(1)\n", 1, "javascript:", address);
  Dropped("Fix\tfile:///etc/passwd\n", 1, "file:", address);
  Dropped("Fix\thttps://user:secret@example.com/\n", 1, "a user name and password", address);
  Dropped("Fix\thttps://user@example.com/\n", 1, "a user name", address);
  Dropped("Fix\thttps://\n", 1, "no site", address);
  Dropped("Fix\thttps:///path\n", 1, "no site before the path", address);
  Dropped("Fix\thttps://example.com/a b\n", 1, "a space inside", address);
  Dropped("Fix\t//example.com/a\n", 1, "no scheme", address);
  // The site: a name, or an IPv6 address in brackets, and an optional port.
  Dropped("Fix\thttps://:443/\n", 1, "a port and no host", address);
  Dropped("Fix\thttps://:443\n", 1, "a port and no host, and no path", address);
  Dropped("Fix\thttps://?q=1\n", 1, "a query and no host", address);
  Dropped("Fix\thttps://#top\n", 1, "a fragment and no host", address);
  Dropped("Fix\thttps:example.com\n", 1, "no // after the scheme", address);
  Dropped("Fix\thttps:/example.com\n", 1, "one / after the scheme", address);
  Dropped("Fix\thttps//example.com\n", 1, "no colon after the scheme", address);
  Dropped("Fix\thttp:example.com/a\n", 1, "http with no //", address);
  Rows("Fix\thttps://[::1]/\n", {{"Fix", "https://[::1]/", ""}}, "an IPv6 address in brackets", address);
  Rows("Fix\thttps://[::1]:8080/x\n", {{"Fix", "https://[::1]:8080/x", ""}}, "an IPv6 address with a port", address);
  Rows("Fix\thttps://[2001:db8::ff00:42:8329]\n", {{"Fix", "https://[2001:db8::ff00:42:8329]", ""}}, "an IPv6 address with no path", address);
  Rows("Fix\thttp://[::ffff:192.0.2.1]/\n", {{"Fix", "http://[::ffff:192.0.2.1]/", ""}}, "an IPv6 address with a dotted ending", address);
  Dropped("Fix\thttps://[]/\n", 1, "empty brackets", address);
  Dropped("Fix\thttps://[::1/\n", 1, "a bracket that is not closed", address);
  Dropped("Fix\thttps://[::1]x/\n", 1, "something after the closing bracket that is not a port", address);
  Dropped("Fix\thttps://[zz::1]/\n", 1, "a letter that is not a hex digit in an IPv6 address", address);
  Dropped("Fix\thttps://[example]/\n", 1, "a name in brackets", address);
  Dropped("Fix\thttps://[1.2.3.4]/\n", 1, "an IPv4 address in brackets", address);
  Dropped("Fix\thttps://exa]mple.com/\n", 1, "a stray bracket", address);
  Rows("Fix\thttps://example.com:8443/x\n", {{"Fix", "https://example.com:8443/x", ""}}, "a port", address);
  Rows("Fix\thttps://example.com:/x\n", {{"Fix", "https://example.com:/x", ""}}, "a colon and no port digits is the address's own business", address);
  Dropped("Fix\thttps://example.com:80a/\n", 1, "a port with a letter", address);
  Dropped("Fix\thttps://example.com:123456/\n", 1, "a port of six digits", address);
  Rows("Fix\thttps://example.com:000443/\n", {{"Fix", "https://example.com:000443/", ""}}, "a port with leading zeros is the same number", address);
  Rows("Fix\thttps://example.com:65535/\n", {{"Fix", "https://example.com:65535/", ""}}, "the highest port", address);
  Dropped("Fix\thttps://example.com:65536/\n", 1, "a port above 65535", address);
  Dropped("Fix\thttps://a:b:c/\n", 1, "two colons outside brackets", address);
  Dropped("Fix\thttps://example.com\xC2\x85/\n", 1, "a C1 control in the address", address);
  Dropped("Fix\thttps://exa\xE2\x80\x8Bmple.com/\n", 1, "a zero-width space in the host", address);
  Dropped("Fix\thttps://example.com/\x01\n", 1, "a control character in the path", address);
  // An @ after the site is the address's own: only the part before the first / ? or # is the authority.
  Rows("Fix\thttps://example.com/@user\n", {{"Fix", "https://example.com/@user", ""}}, "an @ in the path is fine", address);
  Rows("Fix\thttps://example.com?mail=a@b.c\n", {{"Fix", "https://example.com?mail=a@b.c", ""}}, "an @ in the query is fine", address);
  // Without the flag, any text is a value.
  Rows("Fix\tPROJ-1\n", {{"Fix", "PROJ-1", ""}}, "no address is needed when Return does something with the value");

  Check(IsPlainWebAddress("https://e.com") && IsPlainWebAddress("http://e.com/") && !IsPlainWebAddress("") && !IsPlainWebAddress("https://") && !IsPlainWebAddress("e.com"), "IsPlainWebAddress");
  Check(!IsPlainWebAddress("https://:443/") && !IsPlainWebAddress("https:///") && !IsPlainWebAddress("https:e.com") && IsPlainWebAddress("https://[::1]:443/"), "IsPlainWebAddress needs a host");
  Check(IsPlainWebAddress("https://e.com/" + std::string(2048 - 14, 'a')) && !IsPlainWebAddress("https://e.com/" + std::string(2048 - 13, 'a')), "an address is at most 2,048 bytes");
  Check(IsPlainWebAddress("https://e.com/" + std::string(100, 'a'), 200) && !IsPlainWebAddress("https://e.com/" + std::string(100, 'a'), 50), "...or the length the caller gives");
  Rows("Fix\thttps://example.com/" + std::string(2048 - 20, 'a') + "\n", {{"Fix", "https://example.com/" + std::string(2048 - 20, 'a'), ""}}, "a 2,048-byte address is a row", address);
  Dropped("Fix\thttps://example.com/" + std::string(2048 - 20 + 1, 'a') + "\n", 1, "a 2,049-byte address is dropped", address);
}

Value ParseText(const std::string& text) {
  ParseResult result = ParseJsonc(text);
  if (!result.ok) {
    std::fprintf(stderr, "test document does not parse: %s\n", result.error.message.c_str());
    ++g_failures;
  }
  return result.value;
}

void ForAnEntry() {
  g_section = "limits for an entry";
  const CommandsResolved r = ResolveCommands(ParseText(R"({"commands": [
    {"id": "user.plain", "title": "P", "url": "https://e.com"},
    {"id": "user.address", "title": "A", "aliases": ["a"], "provider": {"run": ["/bin/echo"], "max_rows": 3}},
    {"id": "user.open", "title": "O", "aliases": ["o"], "open": "https://e.com/{value}", "provider": {"run": ["/bin/echo"]}},
    {"id": "user.many", "title": "M", "aliases": ["m"], "open": "https://e.com/{value}", "provider": {"run": ["/bin/echo"], "max_rows": 20}}
  ]})"));
  Check(r.entries.size() == 4 && r.warnings.empty(), "the test entries are good: " + (r.warnings.empty() ? std::string() : r.warnings[0]));
  if (r.entries.size() != 4) return;
  ProviderRowLimits plain = ProviderRowLimitsFor(r.entries[0]);
  Check(plain.max_rows == kMaxProviderRowsRead && !plain.value_is_address && plain.max_bytes == kMaxProviderOutputBytes, "an entry that is not a provider gets the table's limits");
  ProviderRowLimits address = ProviderRowLimitsFor(r.entries[1]);
  Check(address.max_rows == 3 && address.value_is_address && address.max_label_bytes == 200 && address.max_value_bytes == 2048, "a provider with no action: its max_rows, and the value is an address");
  ProviderRowLimits open = ProviderRowLimitsFor(r.entries[2]);
  Check(open.max_rows == 6 && !open.value_is_address, "a provider with an open: the default 6 rows, and any value");
  Check(ProviderRowLimitsFor(r.entries[3]).max_rows == 20, "max_rows 20");
  const ProviderRows got = ParseProviderRows("a\thttps://e.com/1\nb\tPROJ-2\nc\thttps://e.com/3\nd\thttps://e.com/4\ne\thttps://e.com/5\n", address);
  Check(got.rows.size() == 3 && got.dropped == 1 && got.ignored == 1 && got.rows[1].label == "c" && got.rows[2].label == "d", "three rows shown, the second dropped for its value, the last ignored: " + Describe(got));
}

}  // namespace

int main() {
  Fields();
  TabCounts();
  LineEnds();
  Limits();
  RowsRead();
  OutputSize();
  BadBytes();
  Characters();
  Addresses();
  ForAnEntry();
  ForbiddenRanges();
  std::printf("provider_rows_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
