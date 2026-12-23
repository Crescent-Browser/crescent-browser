// Copyright 2026 Crescent Authors. MIT License.
// The verbs that act on a page (docs/plans/v0.2/cli-and-agents.md, sections 4.1 and 4.6): `click`, `dblclick`, `fill`, `type`, `press`, `hover`, `focus`,
// `select`, `check`, `uncheck`, `scroll`, `scrollintoview` and `find`. This file holds what is plain data: the checks of their arguments, the keys that may be
// pressed, and the fixed functions that look at the page first. The steps that send the input are PageReader's (page_reader.h), defined in page_act.cc.
//
// The input is real input (the protocol's mouse, key and text methods, page_rules.h), so it also works in a tab that is behind. The functions run in an
// isolated world; no script of the page's own world is run. A verb acts once: a lost answer is never sent again.
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/page_read.h"
#include "native/core/control/protocol.h"

namespace crescent::control {

// The most `fill` writes and `type` types, in bytes.
inline constexpr size_t kMaxFillText = 100000;
inline constexpr size_t kMaxTypeText = 4096;
inline constexpr size_t kMaxSelectValue = 1024;
inline constexpr size_t kMaxFindQuery = 1024;
// How far `scroll` goes when it is not told, and at most, in CSS pixels.
inline constexpr int64_t kScrollDefaultPx = 300;
inline constexpr int64_t kScrollMaxPx = 10000;
// How long one verb waits for the page, all steps together.
inline constexpr int64_t kActLimitMs = 30000;
// After the input: how long to wait before the page is looked at, how long a navigation it began is waited for, and how often a dialog is looked for.
inline constexpr int64_t kSettleMs = 250;
inline constexpr int64_t kSettleMaxMs = 10000;
inline constexpr int64_t kSettlePollMs = 100;
inline constexpr int64_t kDialogPollMs = 200;

// `click` and the rest, `find.*` included.
bool IsActVerb(std::string_view verb);

// What `find … <action>` may do: click, dblclick, fill, type, hover, focus, check, uncheck.
bool IsFindAction(std::string_view action);

// What is wrong with an act verb's arguments beyond their types: a selector (bad_selector), a key, a direction, an action. Nothing for any other verb.
std::optional<Error> CheckActArgs(const Request& request);

// One key as `Input.dispatchKeyEvent` takes it.
struct KeyStroke {
  std::string key;   // the DOM key: "Enter", "a"
  std::string code;  // the DOM code: "Enter", "KeyA"; may be empty
  std::string text;  // what it types: empty for a key that types nothing
  int windows_virtual_key = 0;
  bool shift = false;
};
struct ParsedKey {
  std::optional<KeyStroke> stroke;
  std::optional<Error> error;
};
// "Enter", "Tab", "Shift+Tab", "Escape", "Backspace", "Delete", "Space", "Home", "End", "PageUp", "PageDown", the arrows, or one character. Shift is the only
// modifier: a key with Control, Meta, Alt or Command, and the function keys, are shortcuts of the browser or the system, and are `unsupported`.
ParsedKey ParseKey(std::string_view word);
// The stroke that types one character (one UTF-8 sequence); "\n" is Enter. Nothing for another control character or a broken sequence.
std::optional<KeyStroke> CharStroke(std::string_view character);
// The characters of a UTF-8 text, in order, each one UTF-8 sequence. False when the text is not valid UTF-8 or holds a control character other than "\n".
bool SplitCharacters(std::string_view text, std::vector<std::string>* out);
// Whether the text is one a number field takes: digits, a sign, a decimal point and an exponent.
bool IsNumberText(std::string_view text);

// ---- What runs inside the page ----

// As ReadFunction (page_read.h): each a fixed text that `Runtime.callFunctionOn` runs in the isolated world.
std::span<const ReadFunction> ActFunctions();
std::string_view ActFunctionSource(std::string_view name);

}  // namespace crescent::control
