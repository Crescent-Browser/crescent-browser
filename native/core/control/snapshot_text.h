// Copyright 2026 Crescent Authors. MIT License.
// The text of `crescent snapshot` (docs/plans/v0.2/cli-and-agents.md, section 4.6): the page's accessibility tree as one line to a node, two spaces to a level,
// in the form agent-browser's README shows:
//
//   - heading "Example Domain" [ref=e1] [level=1]
//   - paragraph: This domain is for use in documentation examples.
//   - link "Learn more" [ref=e2]
//
// The writer is portable and works on plain structs, so ctest checks it from recorded trees, with no browser. `ParseAxTree` reads what the protocol method
// `Accessibility.getFullAXTree` answers. The browser turns the reply into a Json value first (control::Json has no fractions, so it rounds them).
//
// Rules that are about what a page holds that is not the page's to give, and are tested:
//  * The value of an editable control is never shown: not of an input, a textarea, a select, a contenteditable, nor of anything the tree marks as editable. Such a
//    node has its line (role, name and states) and "[filled]" when it holds something, and nothing under it. The text inside it is its value, so it is not shown
//    either.
//  * A name that is made from another control's value is left out, and so is one that cannot be told apart from it (Chromium's name sources of the kinds
//    `relatedElement` and `contents`, and the related nodes it names, when they reach an editable control).
//  * No frame is entered. An iframe has its line and nothing under it; a node of another frame than the page's own is not shown.
//  * Every name and text is cut when it is long, and a tree is read for at most so many nodes and steps (kMaxSnapshotNodes, kMaxSnapshotVisits).
//
// C++20, standard library and the sync core's JSON only. Nothing here throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/control/protocol.h"

namespace crescent::control {

// A name, a text or a value longer than this many bytes is cut at a character, and ends with "…".
inline constexpr size_t kMaxSnapshotItem = 400;
// A snapshot longer than this many bytes is cut after a whole line, and says so in its last line.
inline constexpr size_t kMaxSnapshotBytes = size_t{2} << 20;
// A tree is not read deeper than this: what is below is left out.
inline constexpr size_t kMaxSnapshotDepth = 400;
// A snapshot shows at most this many nodes, and a walk of the tree (what is shown and what is looked at to decide it) takes at most this many steps, in all,
// whichever way it goes. What is left is cut, and the last line says so.
inline constexpr size_t kMaxSnapshotNodes = 20000;
inline constexpr size_t kMaxSnapshotVisits = 100000;
// The reply is read for at most this many nodes: a wider tree is cut when it is parsed.
inline constexpr size_t kMaxAxNodes = 50000;

// One node of the protocol's tree. Only what the text needs is kept.
struct AxNode {
  std::string id;
  std::string role;   // as the protocol gives it: "link", "heading", "StaticText", "RootWebArea", "Iframe" …
  std::string name;
  std::string value;  // the text of its value; empty with none. Never shown: it says only whether the node is filled.
  bool ignored = false;
  std::vector<std::string> children;  // the ids of the child nodes, in order
  int64_t backend = 0;                // the DOM node's backend id; 0 with none
  std::string frame;                  // the frame whose document the node is in; may be empty
  bool editable = false;              // the tree says the node is editable (a property `editable`, of any kind)
  // Where its name came from, as far as the tree says. A source of a kind that is not used, or that has nothing, is left out.
  struct NameSource {
    std::string type;       // "attribute", "contents", "relatedElement", "placeholder", "implicit", "style", …
    std::string attribute;  // for an "attribute" source, the attribute: "aria-label", "title", "alt", "aria-labelledby", …
    bool superseded = false;
    bool has_value = false;
    std::vector<int64_t> related;  // the backend ids of the nodes it is made from
  };
  std::vector<NameSource> name_sources;
  std::vector<int64_t> name_related;  // the backend ids of the nodes the name, or the node's `labelledby`, names
  std::optional<int64_t> level;
  std::string checked;   // "true", "false" or "mixed"; empty when it has none
  std::string pressed;   // the same
  std::optional<bool> expanded;
  std::optional<bool> selected;
  std::optional<bool> disabled;
  std::optional<bool> required;
  std::optional<bool> read_only;
};
struct AxTree {
  std::vector<AxNode> nodes;
  bool cut = false;  // the reply had more than kMaxAxNodes nodes, and the rest was left out
};
// Reads the reply of `Accessibility.getFullAXTree`: {"nodes":[…]}. Anything that is not as expected is left out.
AxTree ParseAxTree(const Json& reply);

// What a ref stands for: the DOM node it was given to. Never reused for another node (page_session.h numbers them, for the whole run of the browser).
struct SnapshotRef {
  uint64_t number = 0;  // "e<number>"
  int64_t backend = 0;
  std::string role;
};

struct SnapshotOptions {
  bool interactive = false;  // `-i`: only the nodes a script may act on, one to a line, with no nesting
  uint64_t first_ref = 1;    // the number of the first ref
  // The page's own frame. A node that says it is in another one is not shown. Empty when it is not known: then a node is in its parent's frame.
  std::string main_frame;
};
struct Snapshot {
  std::string text;
  std::vector<SnapshotRef> refs;
  bool truncated = false;  // the text was cut at kMaxSnapshotBytes
  size_t lines = 0;
};
Snapshot RenderSnapshot(const AxTree& tree, const SnapshotOptions& options);

// "@e12" is ref 12; nothing for any other word.
std::optional<uint64_t> ParseRefWord(std::string_view text);
std::string RefWord(uint64_t number);

// A text cut at kMaxSnapshotItem bytes, at a character, ending with "…"; whitespace runs are one space and the ends are trimmed.
std::string Tidy(std::string_view text);

}  // namespace crescent::control
