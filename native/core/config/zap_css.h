// Copyright 2026 Crescent Authors. MIT License.
// Zap (v0.2 step 6, PR 7): the portable half of hiding a part of a page for good. A Zap is one rule in superboosts/<site>/zap.css:
//
//   /* zapped 2026-12-22 */
//   [data-testid="meet-sidebar"] { display: none !important; }
//
// The selector comes from a script in a page that may be hostile, so it is untrusted text. It is parsed with a strict grammar and only what is built again from the parsed
// form is ever written (CanonicalZapSelector). The file may also have been edited by hand: a rule is only ever added at the end of a file that ends cleanly, and only one
// rule that reads exactly as Zap writes it is ever taken out. Every other byte stays as it was.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/loader.h"  // PreparedWrite

namespace crescent::config {

inline constexpr size_t kMaxZapSelectorBytes = 512;  // of what is read and of what is written
inline constexpr size_t kMaxZapRules = 500;
inline constexpr size_t kMaxZapCompounds = 8;  // the parts of a child chain
inline constexpr size_t kMaxZapSimples = 16;   // the #id, .class, [attribute] and :nth-of-type() of one part

// The selector written the way Crescent writes it, or none when it is not one Zap accepts:
//   selector  = compound (">" compound){0,7}                 a child chain; spaces and tabs may stand around ">" and nowhere else
//   compound  = [type] ("#"ident | "."ident | "["name"=""string""]")* [":nth-of-type(" 1-999999 ")"]     at least one of them, and a type in the last part
//   name      = data-testid | data-test | aria-label | role
//   type      = [A-Za-z][A-Za-z0-9-]*
//   ident     = a CSS identifier, escapes and all; string is in double quotes
// Refused, anywhere, also when an escape would hide it: { } ; @, "/*" and "*/", a control character (a newline too), U+2028, U+2029 and the characters that reorder
// text, and a NUL or a surrogate. The last part must have a type, and not html, head or body (so never the whole page); more than kMaxZapSelectorBytes in or out is
// refused too.
std::optional<std::string> CanonicalZapSelector(std::string_view text);

// The selector as the picker reported it, accepted only when it is byte for byte what CanonicalZapSelector writes: then what the picker tested against the page, in the
// same task as the press, is exactly what is written.
std::optional<std::string> ReportedZapSelector(std::string_view text);

// The boost.toml Zap makes for a new boost on a site that is visited over http (a boost takes https pages only unless it says so). A new boost on an https page has none.
std::string NewZapBoostToml();

// The line Crescent puts before a rule. `date` is "YYYY-MM-DD".
std::string ZapMarkerLine(std::string_view date);
// The rule's own line, without a line end.
std::string ZapRuleLine(std::string_view canonical_selector);

struct ZapRule {
  std::string selector;  // canonical
  std::string date;      // from the marker line before it; empty when it has none
  size_t begin = 0;      // the bytes that Remove takes out: the marker line if it has one, the rule's line and its line end
  size_t end = 0;
  bool operator==(const ZapRule&) const = default;
};

// The rules of `css` that read exactly as Zap writes them, in order. A rule inside a comment, a string, a block (@media) or anything else is not one. Listing stops at the
// first thing that cannot be read for sure (a stray "}", an unfinished string): what follows it might not be a rule.
std::vector<ZapRule> ListZaps(std::string_view css);

// The file with the Zap added at its end. `existing` is none when there is no zap.css. kUnchanged when the file holds the selector already. kEditRefused when the
// selector is not accepted, when the file does not end cleanly (an open comment, block or string, a rule with no block, a stray closing bracket: a rule added there
// would mean something else) or has kMaxZapRules rules already; kRefusedTooLarge past the size a boost's CSS may have. The file's own line endings are kept.
PreparedWrite AddZap(const std::optional<std::string>& existing, std::string_view selector, std::string_view date);

// The file without one Zap: the `index`th of ListZaps, which must have this selector, or with no index the last one that has it. kUnchanged when there is none.
PreparedWrite RemoveZap(std::string_view existing, std::string_view selector, std::optional<size_t> index);

}  // namespace crescent::config
