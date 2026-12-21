// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/snapshot_text.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace crescent::control {

namespace {

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

template <size_t N>
bool In(const std::array<std::string_view, N>& words, std::string_view word) {
  return std::find(words.begin(), words.end(), word) != words.end();
}

// What a script may act on. `-i` keeps these, and the iframes.
constexpr auto kInteractive = std::to_array<std::string_view>(
    {"link", "button", "textbox", "searchbox", "checkbox", "radio", "combobox", "listbox", "menuitem", "menuitemcheckbox", "menuitemradio", "tab", "switch",
     "slider", "spinbutton", "option", "treeitem", "disclosuretriangle", "popupbutton", "comboboxselect", "comboboxmenubutton"});
// Roles whose name is the text inside them: that text is not said again.
constexpr auto kNameFromContent = std::to_array<std::string_view>(
    {"button", "link", "heading", "tab", "option", "menuitem", "menuitemcheckbox", "menuitemradio", "treeitem", "columnheader", "rowheader", "tooltip", "switch"});
// Roles that have no line of their own when they have no name: their content is shown in their place.
constexpr auto kTransparentWhenUnnamed = std::to_array<std::string_view>(
    {"generic", "genericcontainer", "none", "presentation", "section", "labeltext", "group", "region", "div", "span"});
// Roles that never have a line of their own.
constexpr auto kTransparent = std::to_array<std::string_view>({"rootwebarea", "webarea", "document"});
constexpr auto kSkipped = std::to_array<std::string_view>({"inlinetextbox", "linebreak", "listmarker"});
// Roles of the controls that hold something the person typed or chose: an input, a textarea, a select. Whatever the tree says of them, they are editable: they
// have a line and nothing under it, and their value is never shown.
constexpr auto kEditableRoles = std::to_array<std::string_view>({"textbox", "searchbox", "combobox", "comboboxselect", "comboboxmenubutton", "popupbutton",
                                                                 "spinbutton", "slider", "listbox", "textfield"});

enum class Kind { kSkip, kTransparent, kText, kIframe, kElement };

Kind KindOf(const AxNode& node, const std::string& lowered) {
  if (node.ignored) return Kind::kTransparent;
  if (In(kSkipped, lowered)) return Kind::kSkip;
  if (In(kTransparent, lowered)) return Kind::kTransparent;
  if (lowered == "statictext") return Kind::kText;
  if (lowered == "iframe" || lowered == "iframepresentational") return Kind::kIframe;
  if (In(kTransparentWhenUnnamed, lowered) && Tidy(node.name).empty()) return Kind::kTransparent;
  return Kind::kElement;
}

std::string DisplayRole(const std::string& lowered) {
  if (lowered == "image") return "img";
  return lowered;
}

std::string Quoted(const std::string& text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') out += '\\';
    out += c;
  }
  return out + "\"";
}

const std::string* PropertyText(const Json& value) {
  const Json* inner = value.is_object() ? value.Get("value") : nullptr;
  return inner && inner->is_string() ? &inner->as_string() : nullptr;
}

// The text of a protocol value ({"type":…,"value":…}): a string, or a number or a flag written out.
std::string ValueText(const Json* value) {
  const Json* inner = value && value->is_object() ? value->Get("value") : nullptr;
  if (!inner) return std::string();
  if (inner->is_string()) return inner->as_string();
  if (inner->is_int()) return std::to_string(inner->as_int());
  if (inner->is_bool()) return inner->as_bool() ? "true" : "false";
  return std::string();
}

std::optional<bool> FlagOf(const Json& value) {
  const Json* inner = value.is_object() ? value.Get("value") : nullptr;
  if (inner && inner->is_bool()) return inner->as_bool();
  if (const std::string* text = PropertyText(value)) return *text == "true" ? std::optional<bool>(true) : *text == "false" ? std::optional<bool>(false) : std::nullopt;
  return std::nullopt;
}

class Writer {
 public:
  Writer(const AxTree& tree, const SnapshotOptions& options) : tree_(tree), options_(options), seen_(tree.nodes.size(), false), next_ref_(options.first_ref) {
    for (size_t i = 0; i < tree.nodes.size(); ++i) {
      by_id_.emplace(tree.nodes[i].id, i);
      if (tree.nodes[i].backend != 0) by_backend_.emplace(tree.nodes[i].backend, i);
    }
    FindEditable();
  }

  Snapshot Run() {
    std::vector<bool> is_child(tree_.nodes.size(), false);
    for (const AxNode& node : tree_.nodes) {
      for (const std::string& child : node.children) {
        if (const auto found = by_id_.find(child); found != by_id_.end()) is_child[found->second] = true;
      }
    }
    // The roots: nodes nobody holds. A tree that is all one loop has none, and shows nothing. A root that says it is in another frame is not the page's.
    for (size_t i = 0; i < tree_.nodes.size() && !stop_; ++i) {
      if (is_child[i]) continue;
      const std::string& frame = tree_.nodes[i].frame;
      if (!options_.main_frame.empty() && !frame.empty() && frame != options_.main_frame) continue;
      Walk(i, 0, 0);
    }
    if (tree_.cut) truncated_ = true;
    if (truncated_) AddLine(0, "- (cut here: the page has more than this)", /*force=*/true);
    Snapshot out;
    out.text = std::move(text_);
    out.refs = std::move(refs_);
    out.truncated = truncated_;
    out.lines = lines_;
    return out;
  }

 private:
  bool Editable(const AxNode& node) const { return node.editable || In(kEditableRoles, Lower(node.role)); }

  // For each node, whether it or anything below it is editable. Done once, with no recursion: a tree may be made to be deep, or to hold a loop.
  void FindEditable() {
    const size_t count = tree_.nodes.size();
    below_.assign(count, false);
    std::vector<uint8_t> state(count, 0);  // 0 not seen, 1 on the stack, 2 done
    for (size_t first = 0; first < count; ++first) {
      if (state[first] != 0) continue;
      std::vector<std::pair<size_t, size_t>> stack;  // a node, and the next of its children to look at
      stack.emplace_back(first, 0);
      state[first] = 1;
      while (!stack.empty()) {
        const size_t at = stack.back().first;
        const size_t child_index = stack.back().second;
        const AxNode& node = tree_.nodes[at];
        if (child_index == 0 && Editable(node)) below_[at] = true;
        // What is in an iframe is another document: it is not what the iframe's name is made of, and it is never entered.
        const std::string lowered = Lower(node.role);
        const bool framed = lowered == "iframe" || lowered == "iframepresentational";
        if (!framed && child_index < node.children.size()) {
          ++stack.back().second;
          const auto found = by_id_.find(node.children[child_index]);
          if (found == by_id_.end()) continue;
          const size_t child = found->second;
          if (state[child] == 0) {
            state[child] = 1;
            stack.emplace_back(child, 0);
          } else if (state[child] == 2 && below_[child]) {
            below_[at] = true;
          }
          continue;
        }
        state[at] = 2;
        const bool found_below = below_[at];
        stack.pop_back();
        if (!stack.empty() && found_below) below_[stack.back().first] = true;
      }
    }
  }

  bool ChildrenBelowEditable(const AxNode& node) const {
    for (const std::string& id : node.children) {
      if (const auto found = by_id_.find(id); found != by_id_.end() && below_[found->second]) return true;
    }
    return false;
  }

  // Whether the name is left out (fail closed). It is shown only when the tree says where it came from and every source that gave it something is of a known safe
  // kind: the node's own `aria-label`, `title` or `alt`, its placeholder, or the text of what is in it; no source is another element (`aria-labelledby`, a
  // `<label>`, a caption), and no editable control is in what is below the node. A name through a relation is left out, a wrapped label too; so is any source
  // type this does not know, and a tree that has no `name.sources`.
  bool NameUnsafe(const AxNode& node) const {
    if (node.name.empty()) return false;
    if (!node.name_related.empty() || node.name_sources.empty()) return true;
    bool said = false;
    bool from_contents = false;
    for (const AxNode::NameSource& source : node.name_sources) {
      // A source with nothing in it gave nothing.
      if (!source.has_value) continue;
      said = true;
      if (!source.related.empty()) return true;
      const std::string type = Lower(source.type);
      if (type == "contents") {
        from_contents = true;
        continue;
      }
      if (type == "placeholder") continue;
      if (type == "attribute") {
        const std::string attribute = Lower(source.attribute);
        if (attribute == "aria-label" || attribute == "title" || attribute == "alt") continue;
      }
      return true;
    }
    if (!said) return true;
    // What is in an iframe is another document, never entered and no part of its name.
    const std::string role = Lower(node.role);
    if (role == "iframe" || role == "iframepresentational") return false;
    // A field always has its own editor below it. A name from the field's own aria-label, title, alt or placeholder is not what it holds; one from its contents is.
    if (Editable(node)) return from_contents;
    return ChildrenBelowEditable(node);
  }

  // One step of the walk, whatever it is for. When the steps are used up the snapshot ends there.
  bool Step() {
    if (++visits_ > kMaxSnapshotVisits) {
      truncated_ = true;
      stop_ = true;
      return false;
    }
    return true;
  }

  // A child that may be shown from this parent: never one under an iframe, and none that says it is in another frame than the page's own.
  bool MayEnter(const AxNode& parent, const AxNode& child) const {
    const std::string lowered = Lower(parent.role);
    if (lowered == "iframe" || lowered == "iframepresentational") return false;
    if (!options_.main_frame.empty()) return child.frame.empty() || child.frame == options_.main_frame;
    // The page's frame is not known: a node is in its parent's, and one that says another is not shown.
    return child.frame.empty() || child.frame == parent.frame;
  }

  const AxNode* Child(const AxNode& parent, const std::string& id, size_t* index) const {
    const auto found = by_id_.find(id);
    if (found == by_id_.end()) return nullptr;
    const AxNode& child = tree_.nodes[found->second];
    if (!MayEnter(parent, child)) return nullptr;
    *index = found->second;
    return &child;
  }

  // Whether what is below is text and nothing else, and that text. Nothing that may not be entered is read, and nothing editable is text.
  bool TextOnly(size_t at, size_t depth, std::string* joined) {
    if (depth > kMaxSnapshotDepth || !Step()) return false;
    const AxNode& node = tree_.nodes[at];
    if (Editable(node)) return false;
    const std::string lowered = Lower(node.role);
    switch (KindOf(node, lowered)) {
      case Kind::kSkip:
        if (lowered == "linebreak") *joined += "\n";
        return true;
      case Kind::kText:
        *joined += node.name;
        return true;
      case Kind::kTransparent:
        for (const std::string& id : node.children) {
          size_t index = 0;
          if (!Child(node, id, &index)) continue;
          if (!TextOnly(index, depth + 1, joined)) return false;
        }
        return true;
      case Kind::kIframe:
      case Kind::kElement:
        return false;
    }
    return false;
  }

  bool ChildrenTextOnly(const AxNode& node, size_t depth, std::string* joined) {
    for (const std::string& id : node.children) {
      size_t index = 0;
      if (!Child(node, id, &index)) continue;
      if (!TextOnly(index, depth + 1, joined)) return false;
    }
    return true;
  }

  void AddLine(size_t indent, const std::string& text, bool force = false) {
    if (stop_ && !force) return;
    if (!force && text_.size() + indent * 2 + text.size() > kMaxSnapshotBytes) {
      truncated_ = true;
      stop_ = true;
      return;
    }
    text_.append(indent * 2, ' ');
    text_ += text;
    text_ += '\n';
    ++lines_;
  }

  std::string States(const AxNode& node) const {
    std::string out;
    if (node.level) out += " [level=" + std::to_string(*node.level) + "]";
    if (node.checked == "true") out += " [checked]";
    if (node.checked == "mixed") out += " [checked=mixed]";
    if (node.pressed == "true") out += " [pressed]";
    if (node.pressed == "mixed") out += " [pressed=mixed]";
    if (node.expanded) out += *node.expanded ? " [expanded]" : " [expanded=false]";
    if (node.selected && *node.selected) out += " [selected]";
    if (node.disabled && *node.disabled) out += " [disabled]";
    if (node.required && *node.required) out += " [required]";
    if (node.read_only && *node.read_only) out += " [readonly]";
    return out;
  }

  void WalkChildren(const AxNode& node, size_t indent, size_t depth) {
    for (const std::string& id : node.children) {
      if (stop_) return;
      size_t index = 0;
      if (!Child(node, id, &index)) continue;
      Walk(index, indent, depth + 1);
    }
  }

  void Walk(size_t at, size_t indent, size_t depth) {
    if (stop_ || depth > kMaxSnapshotDepth || seen_[at] || !Step()) return;
    seen_[at] = true;
    if (++walked_ > kMaxSnapshotNodes) {
      truncated_ = true;
      stop_ = true;
      return;
    }
    const AxNode& node = tree_.nodes[at];
    const std::string lowered = Lower(node.role);
    const Kind kind = KindOf(node, lowered);
    // What is editable has its line, and nothing under it: what is inside it is what was typed or chosen.
    const bool editable = Editable(node);
    if (editable && (node.ignored || kind == Kind::kSkip || kind == Kind::kText)) return;
    if (kind == Kind::kSkip) return;
    if (kind == Kind::kTransparent && !editable) return WalkChildren(node, indent, depth);
    if (kind == Kind::kText) {
      if (options_.interactive) return;
      const std::string text = Tidy(node.name);
      if (!text.empty()) AddLine(indent, "- text: " + text);
      return;
    }

    const bool interactive = In(kInteractive, lowered);
    const bool is_frame = kind == Kind::kIframe;
    // `-i` says nothing of the rest, and flattens what it does say.
    if (options_.interactive && !interactive && !is_frame && !editable) return WalkChildren(node, indent, depth);
    const size_t at_indent = options_.interactive ? 0 : indent;

    const std::string name = NameUnsafe(node) ? std::string() : Tidy(node.name);
    std::string line = "- " + DisplayRole(lowered);
    if (!name.empty()) line += " " + Quoted(name);
    const bool wants_ref = node.backend != 0 && (interactive || is_frame || lowered == "heading" || lowered == "image" || lowered == "img");
    if (wants_ref) {
      const uint64_t number = next_ref_++;
      line += " [ref=" + RefWord(number).substr(1) + "]";
      refs_.push_back({number, node.backend, DisplayRole(lowered)});
    }
    const std::string states = States(node);
    line += states;
    // Whether a control holds something is all that is said of what it holds.
    if (editable && !node.value.empty()) line += " [filled]";

    std::string suffix;
    bool text_only = false;
    std::string joined;
    if (!options_.interactive && !editable && !is_frame) {
      text_only = ChildrenTextOnly(node, depth, &joined);
      joined = Tidy(joined);
    }
    if (!options_.interactive && name.empty() && text_only && !joined.empty() && !In(kNameFromContent, lowered)) suffix = ": " + joined;
    const size_t lines_before = lines_;
    const size_t size_before = text_.size();
    AddLine(at_indent, line + suffix);
    if (stop_) {
      // The line was not kept, and nor is the ref it would have had.
      if (wants_ref) {
        refs_.pop_back();
        --next_ref_;
      }
      return;
    }
    const bool boring = name.empty() && !wants_ref && suffix.empty() && states.empty() && !editable;

    // Its content: not again when it was said in the line, and not the text a name was made of. Never under an iframe, and never under an editable control.
    const bool name_is_text = !name.empty() && text_only && In(kNameFromContent, lowered) && joined == name;
    const bool merged = !suffix.empty();
    if (!merged && !name_is_text && !editable && !is_frame) WalkChildren(node, options_.interactive ? 0 : indent + 1, depth);
    // A line that says nothing, and has nothing under it, is not kept.
    if (boring && !stop_ && lines_ == lines_before + 1) {
      text_.resize(size_before);
      --lines_;
    }
  }

  const AxTree& tree_;
  const SnapshotOptions& options_;
  std::unordered_map<std::string, size_t> by_id_;
  std::unordered_map<int64_t, size_t> by_backend_;
  std::vector<bool> below_;
  std::vector<bool> seen_;
  std::string text_;
  std::vector<SnapshotRef> refs_;
  uint64_t next_ref_;
  size_t lines_ = 0;
  size_t visits_ = 0;
  size_t walked_ = 0;
  bool truncated_ = false;
  bool stop_ = false;
};

}  // namespace

std::string Tidy(std::string_view text) {
  std::string out;
  bool space = false;
  for (const char c : text) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r' || byte == '\f' || byte == '\v') {
      space = true;
      continue;
    }
    if (byte < 0x20 || byte == 0x7f) continue;
    if (space && !out.empty()) out += ' ';
    space = false;
    out += c;
  }
  if (out.size() <= kMaxSnapshotItem) return out;
  size_t end = kMaxSnapshotItem;
  while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
  out.resize(end);
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out + "\u2026";
}

std::optional<uint64_t> ParseRefWord(std::string_view text) {
  if (text.size() < 3 || text.size() > 12 || text[0] != '@' || text[1] != 'e') return std::nullopt;
  uint64_t number = 0;
  for (const char c : text.substr(2)) {
    if (c < '0' || c > '9') return std::nullopt;
    number = number * 10 + static_cast<uint64_t>(c - '0');
  }
  // No leading zero, and never ref 0.
  if (number == 0 || text[2] == '0') return std::nullopt;
  return number;
}

std::string RefWord(uint64_t number) { return "@e" + std::to_string(number); }

namespace {

// The backend ids of the nodes a protocol value names ({"relatedNodes":[{"backendDOMNodeId":…}]}). A node it names without an id is -1, which no tree has.
void RelatedOf(const Json* value, std::vector<int64_t>* out) {
  const Json* related = value && value->is_object() ? value->Get("relatedNodes") : nullptr;
  if (!related || !related->is_array()) return;
  for (const Json& item : related->items()) {
    const Json* backend = item.is_object() ? item.Get("backendDOMNodeId") : nullptr;
    out->push_back(backend && backend->is_int() ? backend->as_int() : int64_t{-1});
  }
}

}  // namespace

AxTree ParseAxTree(const Json& reply) {
  AxTree tree;
  const Json* nodes = reply.is_object() ? reply.Get("nodes") : nullptr;
  if (!nodes || !nodes->is_array()) return tree;
  for (const Json& item : nodes->items()) {
    if (tree.nodes.size() >= kMaxAxNodes) {
      tree.cut = true;
      break;
    }
    if (!item.is_object()) continue;
    const Json* id = item.Get("nodeId");
    if (!id || !id->is_string() || id->as_string().empty()) continue;
    AxNode node;
    node.id = id->as_string();
    if (const Json* ignored = item.Get("ignored"); ignored && ignored->is_bool()) node.ignored = ignored->as_bool();
    node.role = ValueText(item.Get("role"));
    node.name = ValueText(item.Get("name"));
    node.value = ValueText(item.Get("value"));
    if (const Json* name = item.Get("name"); name && name->is_object()) {
      RelatedOf(name, &node.name_related);
      const Json* sources = name->Get("sources");
      if (sources && sources->is_array()) {
        for (const Json& source : sources->items()) {
          if (!source.is_object()) continue;
          AxNode::NameSource made;
          if (const Json* type = source.Get("type"); type && type->is_string()) made.type = type->as_string();
          if (const Json* attribute = source.Get("attribute"); attribute && attribute->is_string()) made.attribute = attribute->as_string();
          if (const Json* superseded = source.Get("superseded"); superseded && superseded->is_bool()) made.superseded = superseded->as_bool();
          const Json* used = source.Get("value");
          made.has_value = !ValueText(used).empty();
          RelatedOf(used, &made.related);
          RelatedOf(source.Get("attributeValue"), &made.related);
          if (!made.related.empty()) made.has_value = true;
          if (made.type.empty()) made.type = "unknown";
          node.name_sources.push_back(std::move(made));
        }
      }
    }
    if (const Json* backend = item.Get("backendDOMNodeId"); backend && backend->is_int()) node.backend = backend->as_int();
    if (const Json* frame = item.Get("frameId"); frame && frame->is_string()) node.frame = frame->as_string();
    if (const Json* children = item.Get("childIds"); children && children->is_array()) {
      for (const Json& child : children->items()) {
        if (child.is_string()) node.children.push_back(child.as_string());
      }
    }
    if (const Json* properties = item.Get("properties"); properties && properties->is_array()) {
      for (const Json& property : properties->items()) {
        const Json* name = property.is_object() ? property.Get("name") : nullptr;
        const Json* value = property.is_object() ? property.Get("value") : nullptr;
        if (!name || !name->is_string() || !value) continue;
        const std::string& key = name->as_string();
        if (key == "editable") {
          node.editable = !ValueText(value).empty() && ValueText(value) != "false";
        } else if (key == "labelledby") {
          RelatedOf(value, &node.name_related);
        } else if (key == "level") {
          if (const Json* inner = value->is_object() ? value->Get("value") : nullptr; inner && inner->is_int()) node.level = inner->as_int();
        } else if (key == "checked") {
          node.checked = ValueText(value);
        } else if (key == "pressed") {
          node.pressed = ValueText(value);
        } else if (key == "expanded") {
          node.expanded = FlagOf(*value);
        } else if (key == "selected") {
          node.selected = FlagOf(*value);
        } else if (key == "disabled") {
          node.disabled = FlagOf(*value);
        } else if (key == "required") {
          node.required = FlagOf(*value);
        } else if (key == "readonly") {
          node.read_only = FlagOf(*value);
        }
      }
    }
    tree.nodes.push_back(std::move(node));
  }
  return tree;
}

Snapshot RenderSnapshot(const AxTree& tree, const SnapshotOptions& options) { return Writer(tree, options).Run(); }

}  // namespace crescent::control
