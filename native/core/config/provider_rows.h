// Copyright 2026 Crescent Authors. MIT License.
// What a command-bar provider prints (docs/plans/v0.2/files-and-rules.md, item b): rows of text, one on each line, read here and checked against the limits. The program
// is a person's own (commands_map.h's `provider.run`); this reads what it printed and decides which lines become rows. It starts nothing and shows nothing: the browser
// (chromium/crescent/command_providers.h) runs the program, calls this, and draws the rows.
//
// The output is UTF-8, one row for each line (LF or CRLF):
//
//   label TAB value TAB subtitle
//
// The subtitle is optional. A line with no TAB is a row whose value is its label. A line that is empty is skipped. A line with one TAB has a label and a value. A line
// with more than two TABs is dropped: the third field is the last. A field is kept exactly as the program printed it: nothing is trimmed (a value reaches the program or the
// address as it was printed), and a TAB ends a field.
//
// The limits (ProviderRowLimits holds them; its defaults are the table of the design). Each is checked on the field as it was printed:
//   - Output past 64 KiB fails the run: no rows, over_limit true. The browser stops reading at that size and ends the program, and this checks it again.
//   - At most 50 rows are read. The lines after them are counted in `ignored` and not read.
//   - A label or a subtitle may be 200 bytes, a value 2,048. A line over a limit is dropped, not cut.
//   - A CR is part of a line end only as CRLF. Any other CR is in the line, and the line is dropped (a CR is a control character).
//   - A line with bytes that are not UTF-8, or with a character that HasForbiddenRowCharacter names, in the label, the value or the subtitle, is dropped.
//   - A line whose label is empty or only spaces, or whose value is empty or only spaces, is dropped.
//   - When the entry has no open, run or steps, Return opens the value, so the value must be an http or https address (IsPlainWebAddress): a line whose value is not one
//     is dropped (ProviderRowLimits::value_is_address, set by ProviderRowLimitsFor).
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"

namespace crescent::config {

inline constexpr size_t kMaxProviderOutputBytes = 64u * 1024u;
inline constexpr size_t kMaxProviderRowsRead = 50;
inline constexpr size_t kMaxProviderLabelBytes = 200;
inline constexpr size_t kMaxProviderSubtitleBytes = 200;
inline constexpr size_t kMaxProviderValueBytes = 2048;

struct ProviderRowLimits {
  size_t max_bytes = kMaxProviderOutputBytes;
  size_t max_rows = kMaxProviderRowsRead;
  size_t max_label_bytes = kMaxProviderLabelBytes;
  size_t max_subtitle_bytes = kMaxProviderSubtitleBytes;
  size_t max_value_bytes = kMaxProviderValueBytes;
  bool value_is_address = false;  // the value is what Return opens, so it has to be an http(s) address with no login
};

// The table's limits for one provider entry: at most `provider.max_rows` rows (never more than 50), and the value has to be an address when the entry has no open, run
// or steps. For an entry that is not a provider, the table's limits.
ProviderRowLimits ProviderRowLimitsFor(const CommandEntry& entry);

struct ProviderRow {
  std::string label;
  std::string value;
  std::string subtitle;  // empty when the line had none
  bool operator==(const ProviderRow&) const = default;
};

struct ProviderRows {
  std::vector<ProviderRow> rows;  // in the order of the program's lines; empty when over_limit
  size_t dropped = 0;             // lines refused for a limit, a character, the number of fields or the value
  size_t ignored = 0;             // lines that were not read because `max_rows` rows were already read (empty lines are not counted)
  bool over_limit = false;        // the output was longer than `max_bytes`: the run fails ("printed more than 64 KiB")
};

ProviderRows ParseProviderRows(std::string_view output, const ProviderRowLimits& limits = ProviderRowLimits());

// True for an http or https address, written with // after the scheme, that has a site (a name or an IPv6 address in brackets, and an optional :port of digits), no user
// name or password, no space or character that HasForbiddenRowCharacter names, and is at most `max_bytes` long. The rule for a value that Return opens as it is. The
// browser still asks its own URL parser before it opens anything.
bool IsPlainWebAddress(std::string_view text, size_t max_bytes = kMaxProviderValueBytes);

// The one rule for the characters of a row's label, subtitle and value (a command's title keeps its own, narrower rule). True when `text` holds a character that a row may
// not hold, or bytes that are not UTF-8. These are refused:
//   - C0 controls (U+0000 to U+001F, so a TAB, LF and CR too), DEL (U+007F) and C1 controls (U+0080 to U+009F);
//   - the line and paragraph separators U+2028 and U+2029;
//   - the characters that are not seen or that change how text runs: U+061C (Arabic letter mark), U+200B to U+200F (zero-width space and joiners, direction marks),
//     U+202A to U+202E (embeddings and overrides), U+2060 to U+2064 (word joiner and invisible operators), U+2066 to U+206F (isolates and the deprecated format
//     characters) and U+FEFF (zero-width no-break space).
bool HasForbiddenRowCharacter(std::string_view text);

}  // namespace crescent::config
