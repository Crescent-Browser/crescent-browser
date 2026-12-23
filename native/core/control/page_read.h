// Copyright 2026 Crescent Authors. MIT License.
// The verbs that read a page (docs/plans/v0.2/cli-and-agents.md, sections 4.1, 4.5 and 4.6): `snapshot`, `get`, `is` and `wait`. This file holds what is plain
// data: the job a verb becomes, the selectors it takes, the checks of its arguments, the functions that run inside the page, and what is made of the answer
// (FinishRead). The reader that asks the page is page_reader.h.
//
// The reads act on no page. Everything read goes through the fixed protocol methods of page_rules.h and the fixed functions below, which run in an isolated
// world, so what a page does to its own objects cannot change what a script is told. `Runtime.enable` is never sent.
//
// `eval` is the one verb whose text a caller writes. It is a job like a read, runs in the page's own world, and only in a throwaway session: the plan refuses it
// anywhere else (PlanPageVerb), the reader does (PageReader), and so does the browser's client, by the page's own context.
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "native/core/control/page_session.h"
#include "native/core/control/protocol.h"
#include "native/core/control/snapshot_text.h"

namespace crescent::control {

// How long `wait` waits when it is not told, and at most.
inline constexpr int64_t kWaitDefaultMs = 25000;
inline constexpr int64_t kWaitMaxMs = 60000;
// How long any other read waits for the page.
inline constexpr int64_t kReadLimitMs = 20000;
// How often `wait` looks.
inline constexpr int64_t kWaitPollMs = 100;
// The most text `get` gives back; a longer one is cut and says so.
inline constexpr size_t kMaxReadText = size_t{1} << 20;
// The largest message from a page that is read: a bigger one is refused before it is parsed, and the read ends saying the page is too large.
inline constexpr size_t kMaxCdpMessage = size_t{8} << 20;
// `eval`: the longest script, how long it may take, and the most JSON it gives back.
inline constexpr size_t kMaxEvalScript = size_t{256} << 10;
inline constexpr int64_t kEvalLimitMs = 10000;
inline constexpr size_t kMaxEvalResult = size_t{1} << 20;
// The most of what a script threw that is said.
inline constexpr size_t kMaxEvalError = 1000;
// `screenshot`: the largest message that holds a picture (its bytes as base64), which leaves room in a reply's line; and the most a picture of the whole page has, a
// side and in all, in device pixels, as Crescent's own captures of a page (chromium/crescent/page_capture_policy.h): a longer page is cut and the reply says so.
inline constexpr size_t kMaxCdpPicture = size_t{24} << 20;
inline constexpr double kMaxPictureSide = 16000;
inline constexpr double kMaxPicturePixels = 32'000'000;
inline constexpr size_t kMaxSelector = 1024;
// The most a selector a script may use has.
inline constexpr size_t kMaxCssSelector = 512;
inline constexpr size_t kMaxWaitText = 1024;
inline constexpr size_t kMaxUrlGlob = 2048;
inline constexpr size_t kMaxAttributeName = 128;

// The verbs of this file: `snapshot`, `get.*`, `is.*`, `wait`, `eval` and `screenshot`.
bool IsReadVerb(std::string_view verb);

// What a verb names an element by: a ref of the tab's last snapshot ("@e3"), or a CSS selector.
struct Selector {
  enum class Kind { kNone, kRef, kCss };
  Kind kind = Kind::kNone;
  uint64_t ref = 0;
  std::string css;
};
// Nothing for an empty word, one with a line break or a NUL, or one longer than kMaxSelector. A word that is written like a ref is one.
std::optional<Selector> ParseSelector(std::string_view word);

// Whether `url` matches an agent-browser glob: "**" is any run of characters, "*" a run that has no "/", "?" one character that is not "/".
bool UrlMatches(std::string_view glob, std::string_view url);

// Why a CSS selector may not be used to read a page, or nothing when it may. A selector is parsed against a short grammar, and what is not in it is refused
// (fail closed): type selectors, #id, .class and `*`; attribute selectors on an attribute that `get attr` may read (IsReadableAttribute), as [a], [a=v], [a~=v],
// [a|=v], [a^=v], [a$=v] or [a*=v] with an optional ` i`; the combinators space, `>`, `+` and `~`; lists with `,`; and the pseudo-classes :checked, :disabled,
// :enabled, :first-child, :last-child, :only-child, :first-of-type, :last-of-type, and :nth-child() and :nth-of-type() with An+B, odd or even. No comment, no
// CSS escape, no namespace, no pseudo-element, no other pseudo-class (:is, :where, :not, :has, `of S` and the rest), and at most kMaxCssSelector bytes. A refused
// selector is never sent to the page.
std::optional<std::string> RefusedSelector(std::string_view css);

// Whether a script may read this attribute, with `get attr` or by naming it in a selector: id, class, name, type, role, href, src, alt, title, lang, dir, for,
// target, rel, width, height, colspan, rowspan, placeholder, disabled, checked, required, readonly, hidden, tabindex, and `aria-*` but aria-valuenow,
// aria-valuetext and aria-describedby. Any case.
bool IsReadableAttribute(std::string_view name);

// What is wrong with a read verb's arguments beyond their types (bad_args, and bad_selector for a selector that may not be used): a selector, an attribute's
// name, the one thing `wait` waits for. Nothing for any other verb.
std::optional<Error> CheckReadArgs(const Request& request);

// unknown_ref: this ref is not one of the last snapshot of this tab (it is of an earlier one, of another tab or session, or the page has changed since).
Error UnknownRefError(uint64_t number);

// The error for a read that found the tab on another site than the one the person allowed: site_not_allowed, naming the new site and the grant it would need.
Error SiteChangedError(const std::string& site, bool acting = false);

// eval_not_allowed: `eval` anywhere but in a throwaway session.
Error EvalNotAllowed();

// A read, ready to ask the page. Built by RunPageVerb from a request the person allowed.
struct ReadJob {
  std::string verb;  // "snapshot", "get.text", "is.visible", "wait", …
  std::string profile_dir;
  std::string live;       // the tab
  std::string site;       // the site the person allowed it for, when the call was planned: the read is of that site and no other. Empty in a throwaway session, where no site is asked about
  uint64_t session = 0;   // PageSession::serial of the session that holds it
  uint64_t document = 0;  // SessionTab::document when the call was planned
  // Whether the session still holds the tab with the document the call was planned for. Asked before every step. Empty: always (the tests).
  std::function<bool()> document_holds;
  // Whether what an act was allowed by is still held: asked before each input. Empty for what has no grant to take back.
  std::function<bool()> allowed;
  bool interactive = false;
  Selector selector;
  std::optional<SnapshotRef> ref;  // what a ref stands for, taken from the tab's table when the call was planned
  std::string name;                // `get attr`: the attribute
  std::string text;                // `wait --text`
  std::string url;                 // `wait --url`
  std::string load;                // `wait --load`: "load" or "domcontentloaded"
  int64_t ms = -1;                 // `wait <ms>`; -1 when it waits for something else
  int64_t timeout_ms = kWaitDefaultMs;
  // The verbs that act (page_act.h). `name` and `selector` and `ref` are used as above.
  std::string value;      // `fill`, `type`: the text; `select`: the option; `find`: what its action writes
  std::string key;        // `press`
  std::string direction;  // `scroll`
  int64_t px = 0;         // `scroll`
  std::string query;      // `find`: what is looked for
  std::string action;     // `find`: what is done with it
  bool exact = false;     // `find --exact`
  std::string script;     // `eval`
  bool full = false;      // `screenshot --full`
};

// The part of a page of this size, in device pixels, that a picture of the whole of it takes: from the top left, in the units the protocol's clip has (device pixels
// over `scale`). Nothing for a page with no size.
struct PictureArea {
  int64_t width = 0;
  int64_t height = 0;
  bool cut = false;  // the page is larger
};
std::optional<PictureArea> PictureAreaFor(int64_t width, int64_t height, double scale);

// What a snapshot was made from. The text is made when the call ends (FinishRead), so that its refs are numbered by what the tab holds then.
struct SnapshotRead {
  AxTree tree;
  std::string main_frame;  // the page's own frame (SnapshotOptions::main_frame)
};
struct ReadOutcome {
  std::optional<Error> error;
  Json data = Json::MakeObject();
  std::optional<SnapshotRead> snapshot;
  bool acted = false;  // an act's input was sent, or nothing needed sending
};

// The reply for a read that is over. `site_now` is the site the tab shows as the call ends, null when it is gone. A read gives nothing unless the session still holds the tab, the tab shows the
// site the call was planned for (else site_not_allowed) and has the document it was planned for (else unknown_ref for a ref, navigation_failed otherwise; a `wait`
// is held to its document too, but for one that waits for an address). A snapshot is rendered here and its refs are kept in the tab.
Reply FinishRead(Reply reply, ReadOutcome outcome, const ReadJob& job, PageSessions& sessions, const std::string* site_now);

// ---- What runs inside the page ----

// Each is a function the protocol's `Runtime.callFunctionOn` calls in an isolated world, with its arguments as values. A function that takes an element is
// called on it. They read, and nothing else: none touches cookies, storage, the network or script of the page, and each one is a fixed text (the test looks).
struct ReadFunction {
  std::string_view name;
  std::string_view source;
};
std::span<const ReadFunction> ReadFunctions();
std::string_view ReadFunctionSource(std::string_view name);

}  // namespace crescent::control
