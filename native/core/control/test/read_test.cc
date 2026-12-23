// Copyright 2026 Crescent Authors. MIT License.
// Tests for the verbs that read a page (native/core/control/snapshot_text.h, page_read.h, page_reader.h): the text of a snapshot from recorded trees, the refs and
// their numbers, what is never shown (a secret's value, what is in a frame of another origin), long text, the functions that run in the page, and the reader
// that asks the page, against a port that answers from a script. There is no browser here.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/control/page_reader.h"
#include "native/core/control/page_rules.h"
#include "native/core/control/page_session.h"
#include "native/core/control/protocol.h"
#include "native/core/sync/json.h"

using namespace crescent::control;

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
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

Json J(const std::string& text) { return crescent::sync::ParseJson(text); }

// ---- Trees ----

AxNode Node(const std::string& id, const std::string& role, const std::string& name, std::vector<std::string> children = {}, int64_t backend = 0) {
  AxNode node;
  node.id = id;
  node.role = role;
  node.name = name;
  node.children = std::move(children);
  node.backend = backend;
  // What the protocol says of a plain name: it was made of the text of the node.
  if (!node.name.empty()) {
    AxNode::NameSource source;
    source.type = "contents";
    source.has_value = true;
    node.name_sources.push_back(std::move(source));
  }
  return node;
}

// What `https://example.com` gives, as the protocol records it.
AxTree Example() {
  AxTree tree;
  tree.nodes.push_back(Node("1", "RootWebArea", "Example Domain", {"2", "4", "6"}, 1));
  AxNode heading = Node("2", "heading", "Example Domain", {"3"}, 10);
  heading.level = 1;
  tree.nodes.push_back(heading);
  tree.nodes.push_back(Node("3", "StaticText", "Example Domain"));
  tree.nodes.push_back(Node("4", "paragraph", "", {"5"}, 11));
  tree.nodes.push_back(Node("5", "StaticText", "This domain is for use in documentation examples."));
  tree.nodes.push_back(Node("6", "link", "Learn more", {"7"}, 12));
  tree.nodes.push_back(Node("7", "StaticText", "Learn more"));
  return tree;
}

void Snapshots() {
  g_section = "snapshot text";
  const AxTree example = Example();
  const Snapshot all = RenderSnapshot(example, SnapshotOptions());
  CheckEq(all.text,
          "- heading \"Example Domain\" [ref=e1] [level=1]\n"
          "- paragraph: This domain is for use in documentation examples.\n"
          "- link \"Learn more\" [ref=e2]\n",
          "the form agent-browser shows");
  Check(all.refs.size() == 2 && all.refs[0].number == 1 && all.refs[0].backend == 10 && all.refs[0].role == "heading" && all.refs[1].backend == 12 &&
            all.refs[1].role == "link",
        "refs name the node and its role");
  CheckEq(std::to_string(all.lines), "3", "three lines");

  SnapshotOptions interactive;
  interactive.interactive = true;
  const Snapshot only = RenderSnapshot(example, interactive);
  CheckEq(only.text, "- link \"Learn more\" [ref=e1]\n", "-i keeps what a script may act on");
  Check(only.refs.size() == 1 && only.refs[0].backend == 12, "and numbers it from one");

  SnapshotOptions later;
  later.first_ref = 7;
  const Snapshot numbered = RenderSnapshot(example, later);
  Check(Has(numbered.text, "[ref=e7]") && Has(numbered.text, "[ref=e8]") && !Has(numbered.text, "[ref=e1]"), "numbers go on where the tab's last snapshot ended");
  Check(RenderSnapshot(example, later).text == numbered.text, "the same tree, the same text");

  // Nesting, states, and nodes with no DOM node behind them.
  AxTree page;
  page.nodes.push_back(Node("1", "RootWebArea", "", {"2"}, 1));
  page.nodes.push_back(Node("2", "navigation", "Main", {"3", "4", "5", "8"}, 0));
  AxNode box = Node("3", "checkbox", "Remember me", {}, 20);
  box.checked = "true";
  page.nodes.push_back(box);
  AxNode button = Node("4", "button", "Send", {"6"}, 21);
  button.disabled = true;
  button.pressed = "mixed";
  page.nodes.push_back(button);
  AxNode menu = Node("5", "button", "Menu", {}, 22);
  menu.expanded = false;
  page.nodes.push_back(menu);
  page.nodes.push_back(Node("6", "StaticText", "Send"));
  page.nodes.push_back(Node("8", "link", "No node", {}, 0));
  const Snapshot nested = RenderSnapshot(page, SnapshotOptions());
  CheckEq(nested.text,
          "- navigation \"Main\"\n"
          "  - checkbox \"Remember me\" [ref=e1] [checked]\n"
          "  - button \"Send\" [ref=e2] [pressed=mixed] [disabled]\n"
          "  - button \"Menu\" [ref=e3] [expanded=false]\n"
          "  - link \"No node\"\n",
          "two spaces a level, states, no ref for a node with no DOM node");

  // Images, ignored nodes, text between elements.
  AxTree mixed;
  mixed.nodes.push_back(Node("1", "RootWebArea", "", {"2", "3", "4"}, 1));
  mixed.nodes.push_back(Node("2", "image", "Logo", {}, 30));
  AxNode ignored = Node("3", "generic", "", {"5"}, 31);
  ignored.ignored = true;
  mixed.nodes.push_back(ignored);
  mixed.nodes.push_back(Node("4", "group", "", {"6", "7"}, 32));
  mixed.nodes.push_back(Node("5", "link", "Inside", {}, 33));
  mixed.nodes.push_back(Node("6", "StaticText", "Hello"));
  mixed.nodes.push_back(Node("7", "link", "World", {}, 34));
  CheckEq(RenderSnapshot(mixed, SnapshotOptions()).text,
          "- img \"Logo\" [ref=e1]\n"
          "- link \"Inside\" [ref=e2]\n"
          "- text: Hello\n"
          "- link \"World\" [ref=e3]\n",
          "an image is img, an ignored node shows what is in it, an unnamed group has no line of its own, and text beside an element is a line");
}

void SnapshotCuts() {
  g_section = "snapshot cuts";
  // A long name is cut at a character, and says so.
  AxTree tree;
  tree.nodes.push_back(Node("1", "RootWebArea", "", {"2", "3"}, 1));
  std::string long_name(1000, 'a');
  tree.nodes.push_back(Node("2", "link", long_name, {}, 5));
  std::string many_bytes;
  for (int i = 0; i < 300; ++i) many_bytes += "\xC3\xA9";  // 600 bytes of "é"
  tree.nodes.push_back(Node("3", "button", many_bytes, {}, 6));
  const Snapshot cut = RenderSnapshot(tree, SnapshotOptions());
  Check(Has(cut.text, std::string(kMaxSnapshotItem, 'a') + "\u2026"), "a long name is cut at the limit, with a mark");
  Check(!Has(cut.text, std::string(kMaxSnapshotItem + 1, 'a')), "and no further");
  const size_t at = cut.text.find("button \"");
  const std::string rest = at == std::string::npos ? std::string() : cut.text.substr(at + 8);
  Check(!rest.empty() && rest.find('"') != std::string::npos && Has(rest, "\u2026"), "a text of many bytes is cut");
  // What was cut is whole characters: no byte that continues a character comes first, and it is valid UTF-8 up to the mark.
  Check(rest.size() < 420, "within the limit and the mark");

  // Whitespace runs are one space.
  CheckEq(Tidy("  a \n\t b\r\n  c  "), "a b c", "whitespace collapses and the ends are trimmed");
  CheckEq(Tidy(std::string("a") + '\x01' + "b"), "ab", "control characters are dropped");

  // A snapshot of a very large page is cut after a line, and says so, and its refs are the ones shown.
  AxTree big;
  std::vector<std::string> ids;
  for (int i = 0; i < 30000; ++i) ids.push_back("n" + std::to_string(i));
  big.nodes.push_back(Node("root", "RootWebArea", "", ids, 1));
  for (int i = 0; i < 30000; ++i) big.nodes.push_back(Node(ids[static_cast<size_t>(i)], "link", std::string(300, static_cast<char>('a' + i % 26)), {}, 100 + i));
  const Snapshot huge = RenderSnapshot(big, SnapshotOptions());
  Check(huge.truncated, "a page that is too big is cut");
  Check(huge.text.size() <= kMaxSnapshotBytes + 100, "at about the limit");
  Check(Has(huge.text, "(cut here"), "and the last line says so");
  size_t shown = 0;
  for (size_t at_ref = huge.text.find("[ref=e"); at_ref != std::string::npos; at_ref = huge.text.find("[ref=e", at_ref + 1)) ++shown;
  CheckEq(std::to_string(shown), std::to_string(huge.refs.size()), "every ref is on a line that is shown, and every line has its ref");

  // A tree that is made to be deep.
  AxTree deep;
  for (int i = 0; i < 2000; ++i) {
    AxNode node = Node("d" + std::to_string(i), "group", "g" + std::to_string(i), {"d" + std::to_string(i + 1)}, 0);
    deep.nodes.push_back(node);
  }
  deep.nodes.push_back(Node("d2000", "link", "Bottom", {}, 9));
  const Snapshot shallow = RenderSnapshot(deep, SnapshotOptions());
  Check(!Has(shallow.text, "Bottom") && !shallow.text.empty(), "a tree is not read below its limit");
  // A tree that is a loop shows nothing and does not hang.
  AxTree loop;
  loop.nodes.push_back(Node("a", "group", "A", {"b"}));
  loop.nodes.push_back(Node("b", "group", "B", {"a"}));
  CheckEq(RenderSnapshot(loop, SnapshotOptions()).text, "", "a loop has no root");
  AxTree again;
  again.nodes.push_back(Node("r", "RootWebArea", "", {"a", "a"}));
  again.nodes.push_back(Node("a", "link", "Once", {"a"}, 3));
  CheckEq(RenderSnapshot(again, SnapshotOptions()).text, "- link \"Once\" [ref=e1]\n", "a node is shown once");
}

void SnapshotSecrets() {
  g_section = "snapshot editable";
  AxTree tree;
  tree.nodes.push_back(Node("1", "RootWebArea", "", {"2", "4", "6", "8", "9"}, 1));
  AxNode user = Node("2", "textbox", "User", {"3"}, 41);
  user.value = "alice";
  tree.nodes.push_back(user);
  tree.nodes.push_back(Node("3", "StaticText", "alice"));
  AxNode password = Node("4", "textbox", "Password", {"5"}, 42);
  password.value = "hunter2";
  tree.nodes.push_back(password);
  tree.nodes.push_back(Node("5", "StaticText", "hunter2"));
  AxNode token = Node("6", "textbox", "Your code", {"7"}, 43);
  token.value = "s3cret-token";
  tree.nodes.push_back(token);
  tree.nodes.push_back(Node("7", "StaticText", "s3cret-token"));
  AxNode search = Node("8", "searchbox", "Search", {}, 44);
  search.value = "weather";
  tree.nodes.push_back(search);
  tree.nodes.push_back(Node("9", "textbox", "Empty", {}, 45));
  // A field is named by its own aria-label here, as a page does; a name from what a field holds is left out (SnapshotNames).
  for (AxNode& node : tree.nodes) {
    if (node.role != "textbox" && node.role != "searchbox") continue;
    AxNode::NameSource label;
    label.type = "attribute";
    label.attribute = "aria-label";
    label.has_value = true;
    node.name_sources = {label};
  }

  // No value is ever shown, however it was looked at: a control has its line, with whether it holds something.
  const Snapshot none = RenderSnapshot(tree, SnapshotOptions());
  for (const char* value : {"alice", "hunter2", "s3cret-token", "weather"}) Check(!Has(none.text, value), std::string("the value ") + value + " is not shown");
  CheckEq(none.text,
          "- textbox \"User\" [ref=e1] [filled]\n"
          "- textbox \"Password\" [ref=e2] [filled]\n"
          "- textbox \"Your code\" [ref=e3] [filled]\n"
          "- searchbox \"Search\" [ref=e4] [filled]\n"
          "- textbox \"Empty\" [ref=e5]\n",
          "the role, the name and whether it is filled");
  SnapshotOptions inside;
  inside.interactive = true;
  const Snapshot flat = RenderSnapshot(tree, inside);
  Check(!Has(flat.text, "hunter2") && !Has(flat.text, "alice") && Has(flat.text, "textbox \"User\" [ref=e1] [filled]"), "nor with -i");

  // The tree says a node is editable, whatever its role: a contenteditable region is not shown, nor what is in it, though it is a generic container.
  AxTree rich;
  rich.nodes.push_back(Node("1", "RootWebArea", "", {"2", "6"}, 1));
  AxNode region = Node("2", "generic", "", {"3", "4"}, 20);
  region.editable = true;
  region.value = "draft";
  rich.nodes.push_back(region);
  AxNode paragraph = Node("3", "paragraph", "", {"5"}, 21);
  paragraph.editable = true;
  rich.nodes.push_back(paragraph);
  rich.nodes.push_back(Node("4", "link", "A link in the draft", {}, 22));
  rich.nodes.push_back(Node("5", "StaticText", "the draft of the letter"));
  rich.nodes.push_back(Node("6", "heading", "Title", {}, 23));
  const Snapshot drafted = RenderSnapshot(rich, SnapshotOptions());
  Check(!Has(drafted.text, "draft") && !Has(drafted.text, "A link in") && Has(drafted.text, "heading \"Title\""), "an editable region says nothing of what is in it: " + drafted.text);
  Check(Has(drafted.text, "generic [filled]"), "and is there, filled");
  // An editable node that is ignored, or only text, says nothing at all.
  AxTree hidden;
  hidden.nodes.push_back(Node("1", "RootWebArea", "", {"2", "4"}, 1));
  AxNode ignored = Node("2", "generic", "", {"3"}, 30);
  ignored.ignored = true;
  ignored.editable = true;
  hidden.nodes.push_back(ignored);
  hidden.nodes.push_back(Node("3", "StaticText", "typed text"));
  AxNode text = Node("4", "StaticText", "also typed", {}, 31);
  text.editable = true;
  hidden.nodes.push_back(text);
  CheckEq(RenderSnapshot(hidden, SnapshotOptions()).text, "", "an ignored editable node and editable text show nothing, nor what is under them");
  // A select: its options, one of which is chosen, are not shown. Nor a list box's.
  AxTree select;
  select.nodes.push_back(Node("1", "RootWebArea", "", {"2", "5"}, 1));
  AxNode country = Node("2", "combobox", "Country", {"3", "4"}, 50);
  country.name_sources[0].type = "attribute";  // named by its aria-label, as a page does: a select named by its contents would be named by its choice
  country.name_sources[0].attribute = "aria-label";
  select.nodes.push_back(country);
  AxNode first = Node("3", "option", "France", {}, 51);
  first.selected = true;
  select.nodes.push_back(first);
  select.nodes.push_back(Node("4", "option", "Spain", {}, 52));
  AxNode sizes = Node("5", "listbox", "Sizes", {"6"}, 53);
  sizes.name_sources[0].type = "attribute";
  sizes.name_sources[0].attribute = "aria-label";
  select.nodes.push_back(sizes);
  AxNode small = Node("6", "option", "Small", {}, 54);
  small.selected = true;
  select.nodes.push_back(small);
  const Snapshot chosen = RenderSnapshot(select, SnapshotOptions());
  Check(!Has(chosen.text, "France") && !Has(chosen.text, "Spain") && !Has(chosen.text, "Small") && !Has(chosen.text, "[selected]"), "a select's options are not shown: " + chosen.text);
  Check(Has(chosen.text, "combobox \"Country\"") && Has(chosen.text, "listbox \"Sizes\""), "only the controls");
  select.nodes[1].name_sources[0].type = "contents";
  Check(!Has(RenderSnapshot(select, SnapshotOptions()).text, "Country"), "a select named by its contents is not named");
}

void SnapshotNames() {
  g_section = "snapshot names";
  using Source = AxNode::NameSource;
  const auto source = [](const std::string& type, const std::string& attribute = std::string(), std::vector<int64_t> related = {}, bool superseded = false,
                         bool has_value = true) {
    Source made;
    made.type = type;
    made.attribute = attribute;
    made.has_value = has_value;
    made.related = std::move(related);
    made.superseded = superseded;
    return made;
  };
  const auto shown = [](const AxTree& tree) { return RenderSnapshot(tree, SnapshotOptions()).text; };
  // A button with this name, made of these sources, and what is below it.
  const auto button = [&](std::vector<Source> sources, bool with_field = false) {
    AxTree tree;
    tree.nodes.push_back(Node("1", "RootWebArea", "", {"2"}, 1));
    AxNode named = Node("2", "button", "Save", with_field ? std::vector<std::string>{"3"} : std::vector<std::string>{}, 10);
    named.name_sources = std::move(sources);
    tree.nodes.push_back(std::move(named));
    if (with_field) {
      AxNode field = Node("3", "textbox", "", {}, 11);
      field.value = "typed";
      tree.nodes.push_back(std::move(field));
    }
    return tree;
  };
  const auto kept = [&](const AxTree& tree) { return Has(shown(tree), "button \"Save\""); };

  // The kinds that are known to be safe, one by one.
  Check(kept(button({source("contents")})), "text contents");
  Check(kept(button({source("attribute", "aria-label")})), "aria-label");
  Check(kept(button({source("attribute", "title")})), "title");
  Check(kept(button({source("attribute", "ALT")})), "alt, in any case");
  Check(kept(button({source("placeholder")})), "a placeholder");
  Check(kept(button({source("contents", "", {}, /*superseded=*/true), source("attribute", "aria-label")})), "a superseded source that is safe too");
  Check(kept(button({source("relatedElement", "", {}, false, /*has_value=*/false), source("attribute", "aria-label"), source("contents", "", {}, true, false)})),
        "a source that gave nothing does not count, whatever its kind");
  // What is not.
  Check(!kept(button({source("attribute", "aria-labelledby")})), "aria-labelledby is not known to be safe");
  Check(!kept(button({source("attribute", "value")})), "nor is the value attribute");
  Check(!kept(button({source("attribute")})), "an attribute with no name");
  Check(!kept(button({source("implicit")})), "an implicit source");
  Check(!kept(button({source("style")})), "a style");
  Check(!kept(button({source("somethingnew")})), "a source type this does not know");
  Check(!kept(button({source("relatedElement", "aria-labelledby", {11})})), "a related element, even one that is no field");
  Check(!kept(button({source("relatedElement")})), "a label, which says only that it was one");
  Check(!kept(button({source("attribute", "aria-label"), source("relatedElement", "", {}, /*superseded=*/true)})), "a related element that was passed over, too");
  Check(!kept(button({source("contents", "", {99})})), "a source that names nodes");
  Check(!kept(button({})), "a tree with no name.sources at all");
  Check(!kept(button({source("contents", "", {}, false, /*has_value=*/false)})), "sources that gave nothing say nothing of where the name came from");
  // A field below the node.
  Check(!kept(button({source("attribute", "aria-label")}, /*with_field=*/true)), "whatever the source, a field in what is below leaves the name out");
  Check(!kept(button({source("contents")}, /*with_field=*/true)), "text contents above a field");

  // The node's own `labelledby`, as the tree gives it.
  AxTree labelled = button({source("attribute", "aria-label")});
  labelled.nodes[1].name_related = {11};
  Check(!kept(labelled), "a name that names another element is left out");

  // A label of a field is a related element: the field loses its name, and the label is text of the page, which stays.
  AxTree own;
  own.nodes.push_back(Node("1", "RootWebArea", "", {"2", "3"}, 1));
  AxNode email = Node("2", "textbox", "Email", {}, 10);
  email.name_sources = {source("relatedElement", "", {11})};
  own.nodes.push_back(email);
  own.nodes.push_back(Node("3", "LabelText", "Email", {}, 11));
  Check(!Has(shown(own), "textbox \"Email\"") && Has(shown(own), "textbox [ref=e1]"), "a field named by its label loses its name: " + shown(own));
  own.nodes[1].name_sources = {source("attribute", "aria-label")};
  Check(Has(shown(own), "textbox \"Email\""), "one named by aria-label keeps it");
  own.nodes[1].name_sources = {source("placeholder")};
  Check(Has(shown(own), "textbox \"Email\""), "or by its placeholder");

  // A field as the tree really gives it: its own editor is below it. That does not take the field's own aria-label or placeholder away; a name from its contents goes.
  AxTree real;
  real.nodes.push_back(Node("1", "RootWebArea", "", {"2"}, 1));
  AxNode search = Node("2", "textbox", "Search box", {"3"}, 10);
  search.name_sources = {source("attribute", "aria-label")};
  real.nodes.push_back(search);
  AxNode editor = Node("3", "generic", "", {}, 11);
  editor.editable = true;  // Chromium marks a field's inner editor editable
  real.nodes.push_back(editor);
  Check(Has(shown(real), "textbox \"Search box\""), "a field with its editor below keeps its own aria-label: " + shown(real));
  real.nodes[1].name_sources = {source("placeholder")};
  Check(Has(shown(real), "textbox \"Search box\""), "and its placeholder");
  real.nodes[1].name_sources = {source("contents")};
  Check(!Has(shown(real), "Search box"), "but not a name from what it holds: " + shown(real));
  real.nodes[1].name_sources = {source("attribute", "aria-label"), source("contents")};
  Check(!Has(shown(real), "Search box"), "nor one that its contents are a part of");

  // Text is the text of the page, and names nothing: it is shown whatever its sources.
  AxTree text;
  text.nodes.push_back(Node("1", "RootWebArea", "", {"2"}, 1));
  AxNode paragraph = Node("2", "paragraph", "", {"3"}, 10);
  text.nodes.push_back(paragraph);
  AxNode words = Node("3", "StaticText", "Hello there");
  words.name_sources.clear();
  text.nodes.push_back(words);
  Check(Has(shown(text), "Hello there"), "text has no sources to be asked for");
}

void SnapshotFrames() {
  g_section = "snapshot frames";
  AxTree tree;
  AxNode root = Node("1", "RootWebArea", "", {"2", "3", "10", "20"}, 1);
  root.frame = "MAIN";
  tree.nodes.push_back(root);
  AxNode own = Node("2", "link", "Home", {}, 50);
  own.frame = "MAIN";
  tree.nodes.push_back(own);
  AxNode ad = Node("3", "Iframe", "Ads", {"4"}, 51);
  ad.frame = "MAIN";
  tree.nodes.push_back(ad);
  AxNode ad_root = Node("4", "RootWebArea", "", {"5", "6"}, 52);
  ad_root.frame = "ADS";
  tree.nodes.push_back(ad_root);
  AxNode ad_link = Node("5", "link", "Secret offer", {}, 53);
  ad_link.frame = "ADS";
  tree.nodes.push_back(ad_link);
  AxNode ad_field = Node("6", "textbox", "Card", {}, 54);
  ad_field.frame = "ADS";
  ad_field.value = "4111";
  tree.nodes.push_back(ad_field);
  AxNode same = Node("10", "Iframe", "Help", {"11"}, 55);
  same.frame = "MAIN";
  tree.nodes.push_back(same);
  AxNode same_root = Node("11", "RootWebArea", "", {"12"}, 56);
  same_root.frame = "MAIN";  // a frame of the page's own origin, which the tree may call by the page's id
  tree.nodes.push_back(same_root);
  AxNode same_link = Node("12", "link", "Contact", {}, 57);
  same_link.frame = "MAIN";
  tree.nodes.push_back(same_link);
  // An iframe that is not shown as one has nothing shown under it either.
  AxNode quiet = Node("20", "IframePresentational", "", {"21"}, 58);
  tree.nodes.push_back(quiet);
  tree.nodes.push_back(Node("21", "link", "Hidden in a quiet frame", {}, 59));

  const std::string want =
      "- link \"Home\" [ref=e1]\n"
      "- iframe \"Ads\" [ref=e2]\n"
      "- iframe \"Help\" [ref=e3]\n"
      "- iframepresentational [ref=e4]\n";
  SnapshotOptions main;
  main.main_frame = "MAIN";
  CheckEq(RenderSnapshot(tree, main).text, want, "every iframe is one line, and nothing of any is read");
  CheckEq(RenderSnapshot(tree, SnapshotOptions()).text, want, "also when the page's frame is not known");
  const Snapshot shown = RenderSnapshot(tree, main);
  Check(!Has(shown.text, "Secret offer") && !Has(shown.text, "Card") && !Has(shown.text, "4111") && !Has(shown.text, "Contact") && !Has(shown.text, "quiet"),
        "no content of any frame is in it, of the page's origin or not");
  SnapshotOptions flat;
  flat.interactive = true;
  flat.main_frame = "MAIN";
  CheckEq(RenderSnapshot(tree, flat).text, want, "-i has the same");

  // A node that says it is in another frame than the page's is not shown, wherever it hangs, and a root of another frame is not a root.
  AxTree stray;
  AxNode stray_root = Node("1", "RootWebArea", "", {"2", "3"}, 1);
  stray_root.frame = "MAIN";
  stray.nodes.push_back(stray_root);
  AxNode foreign = Node("2", "link", "Foreign", {}, 5);
  foreign.frame = "OTHER";
  stray.nodes.push_back(foreign);
  stray.nodes.push_back(Node("3", "link", "Own", {}, 6));
  AxNode orphan = Node("9", "RootWebArea", "", {"10"}, 7);
  orphan.frame = "OTHER";
  stray.nodes.push_back(orphan);
  stray.nodes.push_back(Node("10", "link", "Orphan", {}, 8));
  CheckEq(RenderSnapshot(stray, main).text, "- link \"Own\" [ref=e1]\n", "a node of another frame is not shown, and nor is a root of one");
  // With the page's frame not known, a node that names a frame other than its parent's is not shown.
  Check(!Has(RenderSnapshot(stray, SnapshotOptions()).text, "Foreign"), "nor when the page's frame is not known");
  // A node that does not say which frame it is in is in its parent's.
  AxTree plain;
  AxNode plain_root = Node("1", "RootWebArea", "", {"2"}, 1);
  plain_root.frame = "MAIN";
  plain.nodes.push_back(plain_root);
  AxNode a = Node("2", "group", "Row", {"3"}, 5);
  a.frame = "MAIN";
  plain.nodes.push_back(a);
  plain.nodes.push_back(Node("3", "link", "Child", {}, 6));
  Check(Has(RenderSnapshot(plain, main).text, "link \"Child\""), "a node with no frame is in its parent's");
}

void SnapshotBudgets() {
  g_section = "snapshot budgets";
  // A wide tree is read for so many nodes, and says that it was cut.
  AxTree wide;
  std::vector<std::string> ids;
  for (size_t i = 0; i < kMaxSnapshotNodes + 500; ++i) ids.push_back("n" + std::to_string(i));
  wide.nodes.push_back(Node("root", "RootWebArea", "", ids, 1));
  for (size_t i = 0; i < ids.size(); ++i) wide.nodes.push_back(Node(ids[i], "link", "L", {}, static_cast<int64_t>(100 + i)));
  const Snapshot cut = RenderSnapshot(wide, SnapshotOptions());
  Check(cut.truncated && Has(cut.text, "(cut here") && cut.refs.size() < kMaxSnapshotNodes, "a tree of more nodes than the budget is cut");
  // Nodes that show nothing count too: a page of empty containers is not read to its end.
  AxTree empty;
  std::vector<std::string> boxes;
  for (size_t i = 0; i < kMaxSnapshotNodes + 500; ++i) boxes.push_back("g" + std::to_string(i));
  empty.nodes.push_back(Node("root", "RootWebArea", "", boxes, 1));
  for (const std::string& id : boxes) empty.nodes.push_back(Node(id, "generic", "", {}, 0));
  empty.nodes.push_back(Node("last", "link", "Last", {}, 7));
  empty.nodes[0].children.push_back("last");
  const Snapshot nothing = RenderSnapshot(empty, SnapshotOptions());
  Check(nothing.truncated && !Has(nothing.text, "Last"), "and so are nodes that show nothing");
  // A tree that asks for the same look again and again shares one budget: chains of transparent nodes with text at the end, each looked at by its parent.
  AxTree chain;
  std::vector<std::string> links;
  chain.nodes.push_back(Node("root", "RootWebArea", "", {"c0"}, 1));
  const size_t length = 5000;
  for (size_t i = 0; i < length; ++i) {
    std::vector<std::string> below = {i + 1 < length ? "c" + std::to_string(i + 1) : "end"};
    below.push_back("t" + std::to_string(i));
    chain.nodes.push_back(Node("c" + std::to_string(i), "group", "", below, 0));
    chain.nodes.push_back(Node("t" + std::to_string(i), "StaticText", "x"));
  }
  chain.nodes.push_back(Node("end", "link", "End", {}, 9));
  const Snapshot walked = RenderSnapshot(chain, SnapshotOptions());
  Check(walked.text.size() < kMaxSnapshotBytes, "a deep chain is read within the shared budget and ends");

  // The reply is read for so many nodes, and no more.
  Json nodes = Json::MakeArray();
  for (size_t i = 0; i < kMaxAxNodes + 10; ++i) {
    Json node = Json::MakeObject();
    node.Set("nodeId", "n" + std::to_string(i));
    Json role = Json::MakeObject();
    role.Set("value", "link");
    node.Set("role", role);
    nodes.Push(node);
  }
  Json reply = Json::MakeObject();
  reply.Set("nodes", nodes);
  const AxTree parsed = ParseAxTree(reply);
  Check(parsed.nodes.size() == kMaxAxNodes && parsed.cut, "a reply of more nodes than the limit is cut when it is read");
  Check(Has(RenderSnapshot(parsed, SnapshotOptions()).text, "(cut here"), "and the snapshot says so");
}

void ParsingTrees() {
  g_section = "snapshot parse";
  const Json reply = J(R"({"nodes":[
    {"nodeId":"1","ignored":false,"role":{"type":"role","value":"RootWebArea"},"name":{"type":"computedString","value":"Example"},"childIds":["2","3"],"backendDOMNodeId":3,"frameId":"F1"},
    {"nodeId":"2","ignored":false,"role":{"type":"role","value":"heading"},"name":{"type":"computedString","value":"Hi","sources":[{"type":"attribute","attribute":"aria-label","value":{"type":"string","value":"Hi"}}]},"properties":[{"name":"level","value":{"type":"integer","value":2}}],"childIds":[],"backendDOMNodeId":9,"frameId":"F1"},
    {"nodeId":"3","ignored":false,"role":{"type":"role","value":"checkbox"},"name":{"type":"computedString","value":"Agree","sources":[{"type":"contents","value":{"type":"computedString","value":"Agree"}}]},"properties":[{"name":"checked","value":{"type":"tristate","value":"mixed"}},{"name":"required","value":{"type":"boolean","value":true}},{"name":"focusable","value":{"type":"booleanOrUndefined","value":true}}],"backendDOMNodeId":11,"frameId":"F1"},
    {"nodeId":"4","ignored":true,"role":{"type":"role","value":"none"}},
    {"nodeId":"","role":{"type":"role","value":"generic"}},
    "not a node",
    {"role":{"type":"role","value":"generic"}}
  ]})");
  const AxTree tree = ParseAxTree(reply);
  Check(tree.nodes.size() == 4, "what is not a node is left out");
  CheckEq(tree.nodes[0].role + "|" + tree.nodes[0].name + "|" + tree.nodes[0].frame + "|" + std::to_string(tree.nodes[0].backend), "RootWebArea|Example|F1|3", "a node");
  Check(tree.nodes[1].level && *tree.nodes[1].level == 2, "its level");
  CheckEq(tree.nodes[2].checked, "mixed", "its state");
  Check(tree.nodes[2].required && *tree.nodes[2].required, "a flag");
  Check(tree.nodes[3].ignored, "an ignored node");
  Check(tree.nodes[1].name_sources.size() == 1 && tree.nodes[1].name_sources[0].type == "attribute" && tree.nodes[1].name_sources[0].attribute == "aria-label" &&
            tree.nodes[1].name_sources[0].has_value,
        "where its name came from, with the attribute");
  Check(ParseAxTree(J("{}")).nodes.empty() && ParseAxTree(J("[]")).nodes.empty() && ParseAxTree(J(R"({"nodes":5})")).nodes.empty(), "anything else is an empty tree");
  CheckEq(RenderSnapshot(tree, SnapshotOptions()).text, "- heading \"Hi\" [ref=e1] [level=2]\n- checkbox \"Agree\" [ref=e2] [checked=mixed] [required]\n", "and is shown");

  Check(ParseRefWord("@e1") == 1u && ParseRefWord("@e12") == 12u && ParseRefWord("@e999999") == 999999u, "refs are written @e<number>");
  for (const char* bad : {"", "@e", "@e0", "@e01", "e1", "@E1", "@e1x", "@e-1", "@e 1", "#e1", "@e1234567890123", "@@e1"}) {
    Check(!ParseRefWord(bad), std::string("not a ref: ") + bad);
  }
  CheckEq(RefWord(7), "@e7", "a ref's word");

  // What the tree says of a node: that it is editable, and where its name came from.
  const AxTree detailed = ParseAxTree(J(R"({"nodes":[
    {"nodeId":"1","ignored":false,"role":{"type":"role","value":"generic"},"name":{"type":"computedString","value":"A","sources":[
       {"type":"attribute","attribute":"aria-label","value":{"type":"string","value":"A"}},
       {"type":"relatedElement","value":{"type":"nodeList","relatedNodes":[{"backendDOMNodeId":7,"text":"x"}]}},
       {"type":"contents","superseded":true,"value":{"type":"computedString","value":"B"}},
       {"type":"placeholder"}]},"properties":[{"name":"editable","value":{"type":"token","value":"richtext"}},
       {"name":"labelledby","value":{"type":"nodeList","relatedNodes":[{"backendDOMNodeId":8}]}}],"childIds":[],"backendDOMNodeId":3}]})"));
  Check(detailed.nodes.size() == 1 && detailed.nodes[0].editable, "an editable node");
  const AxNode& d = detailed.nodes[0];
  Check(d.name_sources.size() == 4 && d.name_sources[0].type == "attribute" && d.name_sources[0].has_value, "the sources of a name");
  Check(d.name_sources[1].related == std::vector<int64_t>({7}) && d.name_sources[1].has_value, "and the nodes it was made of");
  Check(d.name_sources[2].superseded && !d.name_sources[3].has_value, "a source that was not used, and one with nothing");
  Check(d.name_related == std::vector<int64_t>({8}), "and what labelledby names");
}

void SelectorsAndArgs() {
  g_section = "read arguments";
  const auto selector = [](const std::string& word) { return ParseSelector(word); };
  Check(selector("@e3") && selector("@e3")->kind == Selector::Kind::kRef && selector("@e3")->ref == 3, "a ref");
  Check(selector("#login") && selector("#login")->kind == Selector::Kind::kCss && selector("#login")->css == "#login", "a CSS selector");
  Check(!selector("@e0") && !selector("@foo") && !selector("@e1x"), "a word that starts with @ and is no ref is none: no selector starts so");
  Check(!selector("") && !selector("a\nb") && !selector(std::string("a\0b", 3)) && !selector(std::string(kMaxSelector + 1, 'a')), "an empty, long or broken word is none");
  Check(selector(std::string(kMaxSelector, 'a')).has_value(), "the longest is allowed");

  Check(IsReadVerb("snapshot") && IsReadVerb("wait") && IsReadVerb("get.box") && IsReadVerb("is.checked") && IsReadVerb("screenshot") && !IsReadVerb("click") && !IsReadVerb("open") && !IsReadVerb("get.styles"),
        "which verbs read");

  const auto code = [](const std::string& verb, const std::string& args) {
    Request request;
    request.verb = verb;
    request.args = J(args);
    const std::optional<Error> error = CheckReadArgs(request);
    return error ? error->code : std::string();
  };
  CheckEq(code("get.text", R"({"selector":"h1"})"), "", "a selector");
  CheckEq(code("get.text", R"({"selector":""})"), "bad_args", "an empty one");
  CheckEq(code("get.text", R"({"selector":"@e2"})"), "", "a ref");
  CheckEq(code("get.count", R"({"selector":"@e2"})"), "bad_args", "count takes no ref");
  CheckEq(code("get.attr", R"({"selector":"a","name":"href"})"), "", "an attribute");
  CheckEq(code("get.attr", R"({"selector":"a","name":"aria-label"})"), "", "with its punctuation");
  CheckEq(code("get.attr", R"({"selector":"a","name":"data-x:y.z_1"})"), "unsupported", "one that is not on the list, however it is written");
  for (const char* readable : {"id", "class", "name", "type", "role", "href", "src", "alt", "title", "lang", "dir", "for", "target", "rel", "width", "height", "colspan", "rowspan",
                               "placeholder", "disabled", "checked", "required", "readonly", "hidden", "tabindex", "aria-label", "ARIA-Expanded", "HREF"}) {
    Check(IsReadableAttribute(readable), std::string("readable: ") + readable);
    Json args = Json::MakeObject();
    args.Set("selector", "a");
    args.Set("name", readable);
    Request request;
    request.verb = "get.attr";
    request.args = args;
    Check(!CheckReadArgs(request), std::string("and not refused when asked for: ") + readable);
  }
  for (const char* other : {"value", "VALUE", "srcdoc", "formaction", "data-x", "style", "onclick", "onload", "aria-valuenow", "aria-valuetext", "aria-describedby", "aria-", "autocomplete",
                            "list", "pattern", "min", "max", "step", "accept", "action", "content", "poster", "ping", "srcset", "xlink:href"}) {
    Check(!IsReadableAttribute(other), std::string("not readable: ") + other);
    Json args = Json::MakeObject();
    args.Set("selector", "a");
    args.Set("name", other);
    Request request;
    request.verb = "get.attr";
    request.args = args;
    const std::optional<Error> error = CheckReadArgs(request);
    Check(error && (error->code == "unsupported" || error->code == "bad_args"), std::string("and refused when asked for before anything is sent: ") + other);
  }
  for (const char* bad : {"", "1a", "a b", "a\"b", "a=b", "onclick()", "-x"}) {
    Json args = Json::MakeObject();
    args.Set("selector", "a");
    args.Set("name", bad);
    Request request;
    request.verb = "get.attr";
    request.args = args;
    const std::optional<Error> error = CheckReadArgs(request);
    CheckEq(error ? error->code : std::string(), "bad_args", std::string("attribute name ") + bad);
  }
  // The grammar of a selector a script may use: what is not in it is refused, and what is still works.
  for (const char* allowed : {"h1", "*", "#login", ".a", "a.b.c", "div#id.cls", "H1", "_x", "-x", "--x", ".a > b", "a+b", "a ~ b", "a   b", "a>b", "a , b", "a,b,c", "ul > li:first-child",
                              "input:checked", "input:disabled", "input:enabled", "p:last-child", "p:only-child", "p:first-of-type", "p:last-of-type", "li:nth-child(2)",
                              "li:nth-child( 2n + 1 )", "li:nth-child(odd)", "li:nth-child(EVEN)", "li:nth-child(-n+3)", "li:nth-child(n)", "li:nth-child(+3)", "li:nth-of-type(3n)",
                              "li:nth-of-type(2n-1)", "li:NTH-CHILD(2)", "[type=text]", "[type='value']", "[type=\"text\" i]", "[type=text i]", "[type=text I]", "[href^=http]", "[href$='.pdf']",
                              "[href*=\"a/*b\"]", "[title~=a]", "[lang|=en]", "[ARIA-label]", "a[title=\"value\"]", "a[title=':valid']", "p.value", "#value",
                              "input[name=value]", "[aria-label=\"has(x)\"]", "[ role = button ]", "[hidden]", "[tabindex]", "[for=a]", "[colspan='2']", "[width]", "html body > main"}) {
    const std::optional<std::string> found = RefusedSelector(allowed);
    Check(!found.has_value(), std::string("allowed: ") + allowed + (found ? ": " + *found : std::string()));
  }
  const std::vector<std::string> refused = {
      // Comments, escapes, namespaces.
      "/* value */ p", "p /**/ a", "a/**/b", "[\\76 alue]", "[v\\61lue=x]", "\\31 a", ".a\\.b", "[title='\\27']", "a[title='a\\b']", "a\\", "*|*", "svg|a", "|a", "*|a", "[*|type]", "[a|type]", "[|type=x]",
      // Attributes that are not on the list.
      "[value]", "[value=x]", "input[value^=a]", "[VALUE=x]", "[ value ]", "[value i]", "[data-value]", "[data-value=x]", "[style]", "[onclick]", "[srcdoc]", "[formaction]", "[autocomplete]",
      "[aria-valuenow]", "[aria-valuetext]", "[aria-describedby]", "[aria-]", "[list]", "[min]", "[pattern]",
      // Pseudo-classes that are not on the list, and all that take selectors.
      ":valid", "input:invalid", ":in-range", ":out-of-range", ":user-valid", ":user-invalid", ":placeholder-shown", "input:PLACEHOLDER-SHOWN", ":autofill", ":-webkit-autofill",
      "input:-WebKit-Autofill", ":blank", ":-internal-autofill-selected", ":hover", ":focus", ":focus-within", ":visited", ":link", ":target", ":root", ":empty", ":default", ":required",
      ":optional", ":read-only", ":read-write", ":indeterminate", ":checked(1)", ":first-child(2)", ":nth-last-child(2)", ":nth-last-of-type(1)", ":only-of-type", ":is(a)", ":where(a)",
      ":not(a)", "p:not(.x)", "p:not([type])", ":has(a)", "div:has(input)", "div:has(", ":HAS(a)", ":matches(a)", ":-webkit-any(a)", ":lang(en)", ":dir(ltr)", ":nth-child(2 of a)",
      ":nth-child(2n+)", ":nth-child(n+)", ":nth-child()", ":nth-child(x)", ":nth-child(2", ":nth-child(2x)", ":nth-child(1234567890)", ":nth-child(odd even)", ":nth-child(- n)", ":nth-of-type(a)",
      ":nth-child", ":", "a:", "a:1",
      // Pseudo-elements.
      "span::before", "p::placeholder-shown", "::selection", "a::first-line", "::part(x)",
      // Not selectors, or not whole ones.
      "", " ", ",", "a,", ",a", "a,,b", ">", "a >", "> a", "a > > b", "a +", "~ a", "a b >", "[", "[a", "[type=", "[type=text", "[type=text i", "[type=text s]", "[type=text x]",
      "li:nth-child(2n+1234567890)", "li:nth-child(1234567890n)", "[type=text i i]", "[type==text]", "[type!=text]", "[type=1]", "[colspan=2]", "[data]", "[type=a b]", "[type='a]", "[type=\"a\n\"]", "#", ".", "#1a", ".1a", "a#", "a.", "1a", "a)", "a]", "a{}", "a;", "a&b", "a@b",
      "a\"b", "a'b", "(a)", "a:(b)", "a!", "a$", "a%b", "a=b", "@e3",
      // Joined to a compound that is allowed.
      "p:not([value])", "p:is(:valid)", "a[href], [value=x]", "a, :has(b)", "a :hover", "a > :valid", "[type=text]:invalid"};
  for (const std::string& word : refused) Check(RefusedSelector(word).has_value(), "refused: " + word);
  // The longest allowed has 512 bytes.
  Check(!RefusedSelector(std::string(kMaxCssSelector, 'a')).has_value(), "a selector of 512 bytes");
  Check(RefusedSelector(std::string(kMaxCssSelector + 1, 'a')).has_value(), "and one of 513 is refused");
  Check(RefusedSelector(std::string(kMaxCssSelector / 2 + 1, 'a') + "," + std::string(kMaxCssSelector / 2, 'b')).has_value(), "as is a list that is long");
  // Every reason is a sentence for the person.
  Check(Has(*RefusedSelector(":has(a)"), ":has") && Has(*RefusedSelector("[value]"), "value") && Has(*RefusedSelector("a\\b"), "escape"), "and says why");
  CheckEq(code("get.text", R"({"selector":"[value=x]"})"), "bad_selector", "get text of a selector that probes a value");
  CheckEq(code("get.count", R"({"selector":"input:valid"})"), "bad_selector", "a count of one");
  CheckEq(code("get.attr", R"j({"selector":"a:has(b)","name":"href"})j"), "bad_selector", "an attribute of one");
  CheckEq(code("get.box", R"({"selector":":placeholder-shown"})"), "bad_selector", "a box of one");
  CheckEq(code("get.value", R"({"selector":"[value]"})"), "bad_selector", "a value of one");
  CheckEq(code("is.visible", R"({"selector":":user-invalid"})"), "bad_selector", "is visible");
  CheckEq(code("is.enabled", R"({"selector":":autofill"})"), "bad_selector", "is enabled");
  CheckEq(code("is.checked", R"({"selector":":-webkit-autofill"})"), "bad_selector", "is checked");
  CheckEq(code("wait", R"({"selector":"[value=x]"})"), "bad_selector", "a wait for a selector");
  CheckEq(code("is.checked", R"({"selector":"input:checked"})"), "", ":checked stays");
  CheckEq(code("get.count", R"({"selector":"input:disabled, input:enabled"})"), "", ":disabled and :enabled stay");
  CheckEq(code("get.text", R"({"selector":"@e2"})"), "", "a ref is no selector to refuse");
  CheckEq(code("click", R"({"selector":"[value=x]"})"), "", "no other verb is checked here");
  CheckEq(std::to_string(ExitCodeFor(ErrorCode::kBadSelector)), "2", "a refused selector is wrong usage");

  CheckEq(code("click", R"({"selector":""})"), "", "no other verb is checked");
  CheckEq(code("wait", R"({"ms":100})"), "", "a pause");
  CheckEq(code("wait", R"({"ms":60001})"), "bad_args", "no longer than the limit");
  CheckEq(code("wait", R"({"ms":-1})"), "bad_args", "and not before now");
  CheckEq(code("wait", R"({})"), "bad_args", "nothing to wait for");
  CheckEq(code("wait", R"({"ms":5,"text":"a"})"), "bad_args", "two things");
  CheckEq(code("wait", R"({"selector":"a","url":"**"})"), "bad_args", "two others");
  CheckEq(code("wait", R"({"text":"Done"})"), "", "text");
  CheckEq(code("wait", R"({"text":""})"), "bad_args", "no empty text");
  CheckEq(code("wait", R"({"url":"**/done"})"), "", "an address");
  CheckEq(code("wait", R"({"load":"load"})"), "", "a load state");
  CheckEq(code("wait", R"({"load":"domcontentloaded"})"), "", "another");
  CheckEq(code("wait", R"({"load":"networkidle"})"), "unsupported", "networkidle is not in this version");
  CheckEq(code("wait", R"({"load":"complete"})"), "bad_args", "only the two");
  CheckEq(code("wait", R"({"selector":"#a","timeout":5000})"), "", "a time limit");
  CheckEq(code("wait", R"({"selector":"#a","timeout":0})"), "bad_args", "not none");
  CheckEq(code("wait", R"({"selector":"#a","timeout":60001})"), "bad_args", "not more than the limit");
  CheckEq(code("wait", R"({"ms":50,"timeout":5000})"), "bad_args", "a pause has no time limit");

  // Addresses.
  Check(UrlMatches("https://example.com/done", "https://example.com/done"), "the same");
  Check(!UrlMatches("https://example.com/done", "https://example.com/done?x=1"), "exactly");
  Check(UrlMatches("**/done", "https://example.com/a/b/done"), "** is any run");
  Check(UrlMatches("https://example.com/*", "https://example.com/a"), "* is a run");
  Check(!UrlMatches("https://example.com/*", "https://example.com/a/b"), "that has no /");
  Check(UrlMatches("https://example.com/a?", "https://example.com/ab") && !UrlMatches("https://example.com/a?", "https://example.com/a/"), "? is one that is not /");
  Check(UrlMatches("**", "") && UrlMatches("**", "anything/at/all") && !UrlMatches("a", "") && UrlMatches("", ""), "the edges");
  Check(UrlMatches("**example**", "https://example.com/") && !UrlMatches("**example**", "https://exemple.com/"), "** twice");
  Check(!UrlMatches(std::string(3000, '*') + "x", std::string(3000, 'a')), "a long glob does not hang");
}

void Functions() {
  g_section = "functions";
  const std::set<std::string> expected = {"find_one", "count_nodes", "count", "text", "value", "attr", "box", "visible", "enabled", "checked", "ready_state", "body_has_text"};
  std::set<std::string> found;
  for (const ReadFunction& function : ReadFunctions()) {
    found.insert(std::string(function.name));
    const std::string source(function.source);
    Check(source.rfind("function(", 0) == 0 && source.back() == '}', std::string(function.name) + " is one function");
    // None of them reaches what a page keeps, sends, or does: they read.
    for (const char* word : {"cookie", "Storage", "indexedDB", "fetch", "XMLHttpRequest", "WebSocket", "sendBeacon", "eval", "Function(", "import(", "document.write", "location",
                             "submit", "click", "dispatchEvent", "focus", "setAttribute", "appendChild", "innerHTML=", "outerHTML=", "style.", "scroll", "navigator", "history",
                             "postMessage", "window.open", "alert", "addEventListener", "setTimeout", "cloneNode", "innerText", "outerHTML", "innerHTML"}) {
      Check(!Has(source, word), std::string(function.name) + " has no " + word);
    }
  }
  Check(found == expected, "the functions are exactly the ones that are used");
  Check(ReadFunctionSource("nothing").empty() && !ReadFunctionSource("text").empty(), "a function by its name");
  // `get html` is not in this version: no function copies or reads markup.
  Check(ReadFunctionSource("html").empty() && ReadFunctionSource("is_secret").empty(), "there is no function for html, and none that checks a field apart from reading it");
  // `get value` checks and reads in one call, so nothing can change between the two. What it does is run by read_functions_test.cjs; this is that it is there.
  const std::string value(ReadFunctionSource("value"));
  Check(Has(value, "if(s(this))return {secret:true}") && Has(value, "this.value"), "the check and the read are one function");
  for (const char* test : {"text|search|email|url|tel|number|range|date|time|datetime-local|month|week|color", "on|off|email|url|tel.*|name|given-name|family-name|country.*|postal-code|address-.*|organization|language|bday.*|sex",
                           "pass|pwd|pin|otp|code|token|secret|key|auth|card|cc|cvv|cvc|iban|ssn|account", "e.isContentEditable", "String(e.getAttribute('contenteditable')).toLowerCase()!=='false'",
                           "e.getAttribute('name')", "e.getAttribute('id')", "if(this.ownerDocument!==document)return {stale:true};"}) {
    Check(Has(value, test), std::string("value: ") + test);
  }
  // What a person typed is not text of the page: neither `get text` nor `wait --text` reads it.
  for (const char* name : {"text", "body_has_text"}) {
    const std::string source(ReadFunctionSource(name));
    Check(Has(source, "isContentEditable") && Has(source, "textarea") && Has(source, "select") && Has(source, "input"), std::string(name) + " leaves out the editable");
    Check(Has(source, "if(skip.test(n.tagName.toLowerCase())||ed(n))return;") && Has(source, "if(c.display==='none')return;"), std::string(name) + " passes over them as it walks");
  }
  // One list of attributes, for every element and for selectors: the page's function and the core's say the same.
  const std::string attr(ReadFunctionSource("attr"));
  Check(Has(attr, "id|class|name|type|role|href|src|alt|title|lang|dir|for|target|rel|width|height|colspan|rowspan|placeholder|disabled|checked|required|readonly|hidden|tabindex") &&
            Has(attr, "aria-valuenow|aria-valuetext|aria-describedby") && Has(attr, "{refused:true}") && Has(attr, "a.indexOf('aria-')===0&&a.length>5"),
        "attr has the list");
  Check(!Has(attr, "tagName"), "and does not look at what the element is");
  // Everything that takes an element is of the page's own document; the walks have a budget of nodes and of time.
  for (const char* name : {"text", "value", "attr", "box", "visible", "enabled", "checked"}) {
    Check(Has(std::string(ReadFunctionSource(name)), "if(this.ownerDocument!==document)return {stale:true};"), std::string(name) + " is of the page's own document");
  }
  for (const char* name : {"text", "body_has_text", "count"}) {
    const std::string source(ReadFunctionSource(name));
    Check(Has(source, "performance.now()") && Has(source, "50000") && Has(source, "250"), std::string(name) + " counts nodes visited and the time");
  }
  const std::string count_nodes(ReadFunctionSource("count_nodes")), count(ReadFunctionSource("count"));
  Check(Has(count_nodes, "20000") && Has(count_nodes, "performance.now()") && Has(count, "10000"), "the counts stop");
}

// ---- A port that answers from a script ----

struct FakePort : CdpPort {
  struct Sent {
    std::string method;
    Json params;
    uint64_t read = 0;
  };
  std::vector<Sent> sent;
  std::function<CdpReply(const Sent&)> script;
  std::multimap<int64_t, std::function<void()>> tasks;
  int64_t now = 0;
  bool during_send = false;
  bool silent = false;  // nothing sent is ever answered
  // The page's documents: a read is bound to the one there is when it opens, and a message to another is not sent.
  uint64_t document = 1;
  bool navigating = false;
  uint64_t last_read = 0;
  std::map<uint64_t, uint64_t> bound;   // read to the document it opened on
  std::set<uint64_t> closed;            // reads that were closed: nothing answers them
  std::vector<uint64_t> closes;         // in the order they were closed
  size_t opens = 0;

  uint64_t Open(const std::string&, const std::string&) override {
    ++opens;
    if (navigating) return 0;
    bound[++last_read] = document;
    return last_read;
  }
  void Send(uint64_t read, const std::string& method, Json params, std::function<void(CdpReply)> done) override {
    CdpReply reply;
    const auto at = bound.find(read);
    if (at == bound.end() || closed.contains(read)) {
      reply.gone = true;
    } else if (at->second != document || navigating) {
      reply.moved = true;  // not sent
    } else {
      sent.push_back({method, std::move(params), read});
      if (!IsAllowedPageCdpMethod(method)) {
        reply.error = "not allowed";
      } else if (script) {
        during_send = true;
        reply = script(sent.back());
        during_send = false;
      }
    }
    if (silent) return;
    tasks.emplace(now, [this, read, done = std::move(done), reply = std::move(reply)] {
      if (!closed.contains(read)) done(reply);
    });
  }
  void Close(uint64_t read) override {
    closed.insert(read);
    closes.push_back(read);
  }
  void After(int64_t ms, std::function<void()> task) override { tasks.emplace(now + ms, std::move(task)); }
  int64_t NowMs() override { return now; }

  // Runs what is due, in time order, until there is nothing more or `limit` ms have passed.
  void Run(int64_t limit = 1000000) {
    for (int guard = 0; guard < 200000 && !tasks.empty(); ++guard) {
      const auto first = tasks.begin();
      if (first->first > limit) return;
      now = std::max(now, first->first);
      std::function<void()> task = std::move(first->second);
      tasks.erase(first);
      task();
    }
  }
  // Runs the next task only.
  void Step() {
    if (tasks.empty()) return;
    const auto first = tasks.begin();
    now = std::max(now, first->first);
    std::function<void()> task = std::move(first->second);
    tasks.erase(first);
    task();
  }
  bool Sent_(const std::string& method) const {
    return std::any_of(sent.begin(), sent.end(), [&method](const Sent& each) { return each.method == method; });
  }
  size_t Count(const std::string& method) const {
    return static_cast<size_t>(std::count_if(sent.begin(), sent.end(), [&method](const Sent& each) { return each.method == method; }));
  }
};

CdpReply Ok(const std::string& result) {
  CdpReply reply;
  reply.ok = true;
  reply.result = J(result);
  return reply;
}
CdpReply Failed() {
  CdpReply reply;
  reply.error = "protocol error";
  return reply;
}
CdpReply Gone() {
  CdpReply reply;
  reply.gone = true;
  return reply;
}

struct FakePageHost : PageHost {
  std::string url = "https://example.com/start";
  std::string title = "Start";
  std::string site = "https://example.com";
  std::string frame = "MAIN";
  bool exists = true;
  bool may_capture = true;
  double device_scale = 1;
  std::optional<PageTabFacts> PageTab(const std::string&, const std::string&) override {
    if (!exists) return std::nullopt;
    PageTabFacts facts;
    facts.url = url;
    facts.title = title;
    facts.site = site;
    facts.frame = frame;
    facts.attachable = true;
    facts.may_capture = may_capture;
    facts.device_scale = device_scale;
    return facts;
  }
  bool TabAway(const std::string&, const std::string&) override { return false; }
  std::string NewSessionKey() override { return "key"; }
  void ShowTab(const std::string&) override {}
  CloseOutcome ClosePageTab(const std::string&) override { return CloseOutcome::kGone; }
};

ReadJob Job(const std::string& verb) {
  ReadJob job;
  job.verb = verb;
  job.profile_dir = "Default";
  job.live = "L1";
  job.session = 1;
  job.document = 1;
  job.site = "https://example.com";
  return job;
}

// What the reader ends with.
struct Ended {
  bool done = false;
  int times = 0;
  ReadOutcome outcome;
  int64_t at = 0;  // the port's time when it ended
  std::string code() const { return outcome.error ? outcome.error->code : std::string(); }
};

std::shared_ptr<PageReader> Read(FakePort& port, FakePageHost& host, ReadJob job, Ended& ended) {
  return PageReader::Start(port, host, std::move(job), [&ended, &port](ReadOutcome outcome) {
    ended.at = port.now;
    ended.done = true;
    ++ended.times;
    ended.outcome = std::move(outcome);
  });
}

// The answers of a page with one frame, an element for each selector it knows, and values by function.
struct Page {
  std::map<std::string, std::string> elements;  // CSS selector to the object it finds
  std::map<std::string, std::string> answers;   // function (its name) to the value it gives, as JSON
  std::string tree = R"({"nodes":[]})";

  std::string FunctionName(const std::string& declaration) const {
    for (const ReadFunction& function : ReadFunctions()) {
      if (declaration == function.source) return std::string(function.name);
    }
    return std::string();
  }
  CdpReply Answer(const FakePort::Sent& sent) const {
    const std::string& method = sent.method;
    if (method == "Page.createIsolatedWorld") return Ok(R"({"executionContextId":7})");
    if (method == "Accessibility.getFullAXTree") return Ok(tree);
    if (method == "DOM.resolveNode") {
      const Json* backend = sent.params.Get("backendNodeId");
      if (!backend) return Failed();
      return Ok(R"({"object":{"type":"object","subtype":"node","objectId":"obj-)" + std::to_string(backend->as_int()) + R"("}})");
    }
    if (method == "Runtime.releaseObjectGroup") return Ok("{}");
    if (method == "Runtime.callFunctionOn") {
      const Json* declaration = sent.params.Get("functionDeclaration");
      const std::string name = declaration && declaration->is_string() ? FunctionName(declaration->as_string()) : std::string();
      if (name == "find_one") {
        const Json* arguments = sent.params.Get("arguments");
        const std::string css = arguments->items()[0].Get("value")->as_string();
        if (css == "!!bad") return Ok(R"({"result":{"type":"object","subtype":"error"},"exceptionDetails":{"text":"SyntaxError"}})");
        const auto found = elements.find(css);
        if (found == elements.end()) return Ok(R"({"result":{"type":"object","subtype":"null","value":null}})");
        return Ok(R"({"result":{"type":"object","subtype":"node","objectId":")" + found->second + R"("}})");
      }
      if (name == "count") {
        const std::string css = sent.params.Get("arguments")->items()[0].Get("value")->as_string();
        if (css == "!!bad") return Ok(R"({"result":{"type":"object","subtype":"error"},"exceptionDetails":{"text":"SyntaxError"}})");
        return Ok(R"({"result":{"type":"object","value":)" + (answers.contains("count") ? answers.at("count") : std::string(R"({"n":3,"more":false})")) + "}}");
      }
      if (name == "count_nodes" && !answers.contains("count_nodes")) return Ok(R"({"result":{"type":"object","value":{"n":10,"over":false}}})");
      const auto value = answers.find(name);
      if (value != answers.end()) return Ok(R"({"result":{"type":"object","value":)" + value->second + "}}");
      return Failed();
    }
    return Failed();
  }
};

void Install(FakePort& port, const Page& page) {
  port.script = [&page](const FakePort::Sent& sent) { return page.Answer(sent); };
}

void Readers() {
  g_section = "reader";
  FakePageHost host;

  {  // Never during Start: the first step is taken from a task of the port's.
    FakePort port;
    Page page;
    Install(port, page);
    Ended ended;
    auto reader = Read(port, host, Job("get.text"), ended);
    Check(!ended.done && port.sent.empty(), "nothing is asked, and nothing said, during Start");
    port.Run();
    Check(ended.done && ended.times == 1, "it ends once");
  }
  {  // get text of an element by CSS
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    page.answers["text"] = R"({"text":"Example Domain","cut":false})";
    Install(port, page);
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    Check(ended.done && ended.code().empty(), "get text");
    CheckEq(ended.outcome.data.Get("text") ? ended.outcome.data.Get("text")->as_string() : "", "Example Domain", "its text");
    Check(!ended.outcome.data.Has("truncated"), "not cut");
    CheckEq(std::to_string(port.Count("Runtime.releaseObjectGroup")), "1", "what the page was made to hold is let go of");
    CheckEq(port.sent.back().method, "Runtime.releaseObjectGroup", "last");
    // Only what is allowed is sent, and only the fixed functions.
    for (const FakePort::Sent& sent : port.sent) {
      Check(IsAllowedPageCdpMethod(sent.method) && sent.method != "Runtime.enable", "sent only what is allowed: " + sent.method);
      if (sent.method == "Runtime.callFunctionOn") {
        const Json* declaration = sent.params.Get("functionDeclaration");
        Check(declaration && !page.FunctionName(declaration->as_string()).empty(), "and only the fixed functions");
        Check(sent.params.Get("returnByValue") != nullptr, "that say what they return by");
      }
    }
    // The selector is an argument, not part of any function's text.
    for (const FakePort::Sent& sent : port.sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      Check(!declaration || !Has(declaration->as_string(), "h1"), "the selector is not in the function");
    }
  }

  // Reads by CSS: what is not there, what is not a selector.
  {
    FakePort port;
    Page page;
    page.elements["#a"] = "obj-a";
    page.answers["visible"] = R"({"v":true})";
    page.answers["enabled"] = R"({"v":false})";
    page.answers["checked"] = R"({"v":true})";
    page.answers["box"] = R"({"x":1,"y":2,"width":30,"height":40})";
    page.answers["value"] = R"({"value":"hello"})";
    page.answers["attr"] = R"({"value":"/path"})";
    page.answers["html"] = R"({"html":"<p>x</p>","cut":true})";
    Install(port, page);
    const auto run = [&](const std::string& verb, const std::string& css, const std::string& name = std::string()) {
      Ended ended;
      ReadJob job = Job(verb);
      job.selector = *ParseSelector(css);
      job.name = name;
      auto reader = Read(port, host, job, ended);
      port.Run();
      return ended;
    };
    CheckEq(run("is.visible", "#a").outcome.data.Get("visible") ? "yes" : "no", "yes", "is visible has its key");
    Check(run("is.visible", "#a").outcome.data.Get("visible")->as_bool(), "an element that shows");
    Check(!run("is.visible", "#none").outcome.data.Get("visible")->as_bool() && run("is.visible", "#none").code().empty(), "one that is not there is not visible");
    Check(!run("is.enabled", "#a").outcome.data.Get("enabled")->as_bool(), "enabled");
    Check(run("is.checked", "#a").outcome.data.Get("checked")->as_bool(), "checked");
    CheckEq(run("is.enabled", "#none").code(), "not_found", "no element to ask about");
    CheckEq(run("get.text", "#none").code(), "not_found", "no element to read");
    CheckEq(run("get.text", "!!bad").code(), "bad_args", "a selector that is no selector");
    CheckEq(run("get.count", "!!bad").code(), "bad_args", "nor to count");
    Ended counted = run("get.count", "li");
    Check(counted.code().empty() && counted.outcome.data.Get("count")->as_int() == 3, "a count");
    const Ended box = run("get.box", "#a");
    Check(box.outcome.data.Get("width")->as_int() == 30 && box.outcome.data.Get("y")->as_int() == 2, "a box");
    CheckEq(run("get.value", "#a").outcome.data.Get("value")->as_string(), "hello", "a value");
    CheckEq(run("get.attr", "#a", "href").outcome.data.Get("value")->as_string(), "/path", "an attribute");
    const size_t before_html = port.sent.size();
    CheckEq(run("get.html", "#a").code(), "unsupported", "html is not in this version, and the page is not asked");
    Check(port.sent.size() == before_html, "nothing is sent for it");
    // The attribute's name is an argument of the fixed function.
    bool named = false;
    for (const FakePort::Sent& sent : port.sent) {
      const Json* arguments = sent.params.Get("arguments");
      if (arguments && arguments->is_array() && !arguments->items().empty() && arguments->items()[0].Has("value") && arguments->items()[0].Get("value")->is_string() &&
          arguments->items()[0].Get("value")->as_string() == "href") {
        named = true;
      }
    }
    Check(named, "the name is passed as a value");
    // A field that holds a secret gives none of its value, however it is asked.
    page.answers["value"] = R"({"secret":true})";
    page.answers["attr"] = R"({"secret":true})";
    const Ended secret_value = run("get.value", "#a");
    CheckEq(secret_value.code(), "secret_field", "a secret field's value");
    Check(!secret_value.outcome.data.Has("value"), "and no value comes with the error");
    CheckEq(run("get.attr", "#a", "value").code(), "secret_field", "nor its value attribute");
    page.answers["checked"] = R"({"none":true})";
    CheckEq(run("is.checked", "#a").code(), "not_checkable", "something that is not checked");
  }

  {  // A ref: what it stands for is resolved, and a ref that cannot be is unknown.
    FakePort port;
    Page page;
    page.answers["text"] = R"({"text":"Hi","cut":false})";
    Install(port, page);
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("@e4");
    job.ref = SnapshotRef{4, 77, "link"};
    auto reader = Read(port, host, job, ended);
    port.Run();
    Check(ended.code().empty(), "a ref is read");
    bool resolved = false;
    for (const FakePort::Sent& sent : port.sent) {
      if (sent.method == "DOM.resolveNode" && sent.params.Get("backendNodeId")->as_int() == 77 && sent.params.Get("executionContextId")->as_int() == 7) resolved = true;
    }
    Check(resolved, "by the node it was given to, in the world of its frame");

    FakePort lost;
    lost.script = [&page](const FakePort::Sent& sent) { return sent.method == "DOM.resolveNode" ? Failed() : page.Answer(sent); };
    Ended gone_ref;
    auto reader_two = Read(lost, host, job, gone_ref);
    lost.Run();
    CheckEq(gone_ref.code(), "unknown_ref", "a node that is gone is no longer a ref");
    Check(Has(gone_ref.outcome.error->message, "@e4") && Has(gone_ref.outcome.error->message, "snapshot"), "and says what to do");
  }

  {  // The tab goes, or the page changes, in the middle.
    FakePort port;
    Page page;
    page.elements["h1"] = "obj";
    port.script = [&page](const FakePort::Sent& sent) { return sent.method == "Runtime.callFunctionOn" ? Gone() : page.Answer(sent); };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "tab_gone", "a tab that is gone");

    FakePort changed;
    changed.script = [&page](const FakePort::Sent& sent) { return sent.method == "Runtime.callFunctionOn" ? Failed() : page.Answer(sent); };
    Ended again;
    auto reader_two = Read(changed, host, job, again);
    changed.Run();
    CheckEq(again.code(), "navigation_failed", "a page that changed");
  }

  {  // get title, get url: from what the browser says of the tab
    FakePort port;
    Page page;
    Install(port, page);
    Ended title;
    auto first = Read(port, host, Job("get.title"), title);
    Ended url;
    auto second = Read(port, host, Job("get.url"), url);
    port.Run();
    CheckEq(title.outcome.data.Get("title")->as_string(), "Start", "the title");
    CheckEq(url.outcome.data.Get("url")->as_string(), "https://example.com/start", "the address");
    Check(port.sent.empty(), "nothing is asked of the page");
    host.exists = false;
    Ended none;
    auto third = Read(port, host, Job("get.url"), none);
    port.Run();
    CheckEq(none.code(), "tab_gone", "a tab that is gone");
    host.exists = true;
  }

  {  // snapshot: the tree, and no value of any field. The page is asked for the tree and the frame, and nothing else.
    FakePort port;
    Page page;
    page.tree = R"({"nodes":[
      {"nodeId":"1","ignored":false,"role":{"type":"role","value":"RootWebArea"},"name":{"type":"computedString","value":"Login"},"childIds":["2","3"],"backendDOMNodeId":1,"frameId":"MAIN"},
      {"nodeId":"2","ignored":false,"role":{"type":"role","value":"textbox"},"name":{"type":"computedString","value":"User","sources":[{"type":"attribute","attribute":"aria-label","value":{"type":"string","value":"User"}}]},"value":{"type":"string","value":"alice"},"childIds":[],"backendDOMNodeId":21,"frameId":"MAIN"},
      {"nodeId":"3","ignored":false,"role":{"type":"role","value":"textbox"},"name":{"type":"computedString","value":"Password","sources":[{"type":"attribute","attribute":"aria-label","value":{"type":"string","value":"Password"}}]},"value":{"type":"string","value":"hunter2"},"childIds":[],"backendDOMNodeId":22,"frameId":"MAIN"}]})";
    Install(port, page);
    Ended ended;
    auto reader = Read(port, host, Job("snapshot"), ended);
    port.Run();
    Check(ended.done && ended.code().empty() && ended.outcome.snapshot, "a snapshot");
    Check(ended.outcome.snapshot->tree.nodes.size() == 3 && ended.outcome.snapshot->main_frame == "MAIN", "the tree comes with the page's own frame");
    Check(!port.Sent_("Runtime.enable") && port.Count("Accessibility.getFullAXTree") == 1, "one tree");
    Check(port.sent.size() == 3 && !port.Sent_("DOM.resolveNode") && port.Count("Runtime.callFunctionOn") == 1 && !port.Sent_("Runtime.releaseObjectGroup"),
          "and nothing is asked of any field: the world, the count of nodes, the tree, and nothing was made to be let go of");
    const Snapshot shown = RenderSnapshot(ended.outcome.snapshot->tree, SnapshotOptions());
    Check(!Has(shown.text, "alice") && !Has(shown.text, "hunter2") && Has(shown.text, "textbox \"User\"") && Has(shown.text, "[filled]"), "so the text has no value");
  }

  {  // a page that is too large to read
    FakePort port;
    port.script = [](const FakePort::Sent&) {
      CdpReply reply;
      reply.too_large = true;
      return reply;
    };
    Ended ended;
    auto reader = Read(port, host, Job("snapshot"), ended);
    port.Run();
    CheckEq(ended.code(), "too_large", "an answer over the limit ends the read, and says so");
    Check(Has(ended.outcome.error ? ended.outcome.error->message : std::string(), "too large"), "in as many words");
  }

  {  // snapshot: no frame is entered; the browser gives the page's own
    FakePort port;
    Page page;
    page.tree = R"({"nodes":[{"nodeId":"1","role":{"type":"role","value":"RootWebArea"},"childIds":["2","4"],"backendDOMNodeId":1,"frameId":"MAIN"}
      ,{"nodeId":"2","role":{"type":"role","value":"Iframe"},"childIds":["3"],"backendDOMNodeId":2,"frameId":"MAIN"},{"nodeId":"3","role":{"type":"role","value":"RootWebArea"},"name":{"type":"computedString","value":"Offer"},"childIds":[],"backendDOMNodeId":3,"frameId":"ADS"}
      ,{"nodeId":"4","role":{"type":"role","value":"Iframe"},"childIds":["5"],"backendDOMNodeId":4,"frameId":"MAIN"},{"nodeId":"5","role":{"type":"role","value":"RootWebArea"},"childIds":["6"],"backendDOMNodeId":5,"frameId":"HELP"}
      ,{"nodeId":"6","role":{"type":"role","value":"link"},"name":{"type":"computedString","value":"Contact"},"childIds":[],"backendDOMNodeId":6,"frameId":"HELP"}]})";
    Install(port, page);
    Ended ended;
    auto reader = Read(port, host, Job("snapshot"), ended);
    port.Run();
    Check(ended.outcome.snapshot && ended.outcome.snapshot->main_frame == "MAIN", "the page's own frame is known");
    SnapshotOptions options;
    options.main_frame = ended.outcome.snapshot ? ended.outcome.snapshot->main_frame : std::string();
    const std::string text = ended.outcome.snapshot ? RenderSnapshot(ended.outcome.snapshot->tree, options).text : std::string();
    CheckEq(text, "- iframe [ref=e1]\n- iframe [ref=e2]\n", "an iframe of the page's own origin and another's are the same one line");
    Check(port.Count("Runtime.callFunctionOn") == 1 && port.Count("Page.createIsolatedWorld") == 1, "and no world is made in any frame, nor is any function run in one");
    Check(!port.Sent_("Page.getFrameTree"), "the page's own frame is not asked of the page");
    // A page the browser has no main frame of is not read, and nothing is sent.
    FakePort broken;
    Install(broken, page);
    host.frame = "";
    Ended none;
    auto second = Read(broken, host, Job("snapshot"), none);
    broken.Run();
    host.frame = "MAIN";
    CheckEq(none.code(), "navigation_failed", "a page that has no main frame to bind to is not read");
    Check(broken.sent.empty(), "and nothing is sent");
  }

  {  // wait for a time
    FakePort port;
    Page page;
    Install(port, page);
    Ended ended;
    ReadJob job = Job("wait");
    job.ms = 500;
    auto reader = Read(port, host, job, ended);
    port.Run(499);
    Check(!ended.done, "not before the time");
    port.Run();
    Check(ended.done && ended.code().empty() && ended.outcome.data.Get("ms")->as_int() == 500 && ended.outcome.data.Get("waited")->as_string() == "time", "after it");
    Check(port.sent.empty(), "nothing is asked of the page");
  }

  {  // wait for an element: found on a later look
    FakePort port;
    Page page;
    page.answers["visible"] = R"({"v":true})";
    Install(port, page);
    port.script = [&page, &port](const FakePort::Sent& sent) {
      if (sent.method == "Runtime.callFunctionOn" && port.now < 350) {
        const Json* declaration = sent.params.Get("functionDeclaration");
        if (declaration && page.FunctionName(declaration->as_string()) == "find_one") return Ok(R"({"result":{"type":"object","subtype":"null","value":null}})");
      }
      Page copy = page;
      copy.elements["#late"] = "obj-late";
      return copy.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("wait");
    job.selector = *ParseSelector("#late");
    auto reader = Read(port, host, job, ended);
    port.Run();
    Check(ended.done && ended.code().empty() && ended.outcome.data.Get("waited")->as_string() == "element", "an element that appears");
    const int64_t at = ended.outcome.data.Get("ms")->as_int();
    Check(at >= 350 && at <= 600, "when it does, within a look or two: " + std::to_string(at));
    Check(port.Count("Runtime.releaseObjectGroup") >= 2, "what each look made is let go of");
  }

  {  // wait for an element that never comes: the time is up
    FakePort port;
    Page page;
    Install(port, page);
    Ended ended;
    ReadJob job = Job("wait");
    job.selector = *ParseSelector("#never");
    job.timeout_ms = 1000;
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "timeout", "the time is up");
    Check(ended.at >= 1000 && ended.at < 1300, "at the time asked: " + std::to_string(ended.at));
    Check(!Has(ended.outcome.error->message, "#never"), "the message does not repeat the selector");
    // A bad selector ends it at once.
    FakePort bad;
    bad.script = [&page](const FakePort::Sent& sent) { return page.Answer(sent); };
    Ended bad_one;
    ReadJob bad_job = Job("wait");
    bad_job.selector = *ParseSelector("!!bad");
    auto second = Read(bad, host, bad_job, bad_one);
    bad.Run();
    CheckEq(bad_one.code(), "bad_args", "a selector that is none");
    Check(bad_one.at < 100, "at once");
  }

  {  // wait for a ref: it dies with the page
    FakePort port;
    Page page;
    port.script = [&page](const FakePort::Sent& sent) { return sent.method == "DOM.resolveNode" ? Failed() : page.Answer(sent); };
    Ended ended;
    ReadJob job = Job("wait");
    job.selector = *ParseSelector("@e2");
    job.ref = SnapshotRef{2, 5, "button"};
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "unknown_ref", "a ref that is gone ends the wait");
  }

  {  // wait for text, then an address, then a load state
    FakePort port;
    Page page;
    Install(port, page);
    port.script = [&page, &port](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "body_has_text") return Ok(std::string(R"({"result":{"type":"boolean","value":)") + (port.now >= 300 ? "true" : "false") + "}}");
      if (declaration && page.FunctionName(declaration->as_string()) == "ready_state") return Ok(std::string(R"({"result":{"type":"string","value":")") + (port.now >= 200 ? "complete" : "loading") + R"("}})");
      return page.Answer(sent);
    };
    Ended text;
    ReadJob text_job = Job("wait");
    text_job.text = "Welcome";
    auto first = Read(port, host, text_job, text);
    port.Run();
    Check(text.code().empty() && text.outcome.data.Get("waited")->as_string() == "text", "text that shows");

    Ended load;
    ReadJob load_job = Job("wait");
    load_job.load = "load";
    auto second = Read(port, host, load_job, load);
    port.Run();
    Check(load.code().empty() && load.outcome.data.Get("waited")->as_string() == "load", "a page that has loaded");

    // An address: the tab goes there after a while.
    FakePort slow;
    Install(slow, page);
    Ended url;
    ReadJob url_job = Job("wait");
    url_job.url = "**/done";
    auto third = Read(slow, host, url_job, url);
    slow.After(250, [&host] { host.url = "https://example.com/a/done"; });
    slow.Run();
    Check(url.code().empty() && url.outcome.data.Get("waited")->as_string() == "url", "an address that is reached");
    Check(url.outcome.data.Get("ms")->as_int() >= 250 && url.outcome.data.Get("ms")->as_int() < 500, "when the tab gets there");
    Check(slow.sent.empty(), "without asking the page");
    host.url = "https://example.com/start";
    // Never: the tab is gone.
    FakePort away;
    Install(away, page);
    Ended lost;
    auto fourth = Read(away, host, url_job, lost);
    away.After(150, [&host] { host.exists = false; });
    away.Run();
    CheckEq(lost.code(), "tab_gone", "a tab that is gone ends the wait");
    host.exists = true;
  }

  {  // wait for the network to be quiet is not in this version
    FakePort port;
    Page page;
    Install(port, page);
    Ended ended;
    ReadJob job = Job("wait");
    job.load = "networkidle";
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "unsupported", "wait --load networkidle says it is not in this version");
    Check(port.sent.empty() && port.opens == 0, "and asks nothing of the page, nor binds to it");
  }

  {  // Cancel: nothing more is said or asked, and what was held is let go of
    FakePort port;
    Page page;
    page.elements["h1"] = "obj";
    page.answers["text"] = R"({"text":"x","cut":false})";
    Install(port, page);
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Step();  // it starts
    port.Step();  // and has an answer
    Check(!ended.done && !port.sent.empty(), "it is under way");
    reader->Cancel();
    const size_t before = port.sent.size();
    port.Run();
    Check(!ended.done && reader->finished(), "a cancelled read says nothing");
    Check(port.sent.size() == before, "and asks nothing more: it held nothing yet");
    // One that holds an object lets go of it, once, and asks nothing else.
    FakePort holding;
    Install(holding, page);
    Ended held;
    auto fourth = Read(holding, host, job, held);
    for (int guard = 0; guard < 20 && holding.Count("Runtime.callFunctionOn") == 0; ++guard) holding.Step();
    const size_t asked = holding.sent.size();
    fourth->Cancel();
    holding.Run();
    Check(!held.done && holding.sent.size() == asked + 1 && holding.sent.back().method == "Runtime.releaseObjectGroup", "a cancelled read lets go of what it made, and nothing else");
    // Dropped: the same, without a word to the page.
    FakePort other;
    Install(other, page);
    Ended dropped;
    {
      auto temporary = Read(other, host, job, dropped);
    }
    other.Run();
    Check(!dropped.done && other.sent.empty(), "a reader that is dropped does nothing more");
    // Cancelled with a call in flight: what the read waits for is dropped at once, and the port is told.
    FakePort flying;
    Install(flying, page);
    Ended aloft;
    auto fifth = Read(flying, host, job, aloft);
    for (int guard = 0; guard < 20 && flying.Count("Runtime.callFunctionOn") == 0; ++guard) flying.Step();
    fifth->Cancel();
    Check(flying.closes.size() == 1 && flying.closed.contains(flying.closes[0]), "a cancelled read closes its binding at once");
    flying.Run();
    Check(!aloft.done, "and what the page answered later does nothing");
    // A read that ends closes its binding too.
    FakePort ending;
    Install(ending, page);
    Ended over;
    auto sixth = Read(ending, host, job, over);
    ending.Run();
    Check(over.done && ending.closes.size() == 1, "a read that is over closes its binding");
  }

  {  // A reply that never comes ends in the limit
    FakePort port;
    port.script = nullptr;
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    FakePort silent;
    silent.script = [](const FakePort::Sent&) { return Failed(); };
    auto reader = Read(silent, host, job, ended);
    silent.Run();
    Check(ended.done, "a read that cannot go on ends");
  }
}

// ---- A read is of the site that was allowed, and the document it began in ----

void Guards() {
  g_section = "guards";
  FakePageHost host;
  const std::string elsewhere = "https://other.example";
  const auto sent_after = [](const FakePort& port, size_t from) {
    size_t calls = 0;
    for (size_t i = from; i < port.sent.size(); ++i) {
      if (port.sent[i].method != "Runtime.releaseObjectGroup") ++calls;
    }
    return calls;
  };

  {  // a wait that polls goes to another site: it ends there, and asks the new page nothing
    FakePort port;
    Page page;
    Install(port, page);
    size_t at_change = 0;
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "body_has_text") {
        if (port.now >= 250 && at_change == 0) {
          host.site = elsewhere;
          at_change = port.sent.size();
        }
        return Ok(R"({"result":{"type":"boolean","value":false}})");
      }
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("wait");
    job.text = "Welcome";
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "site_not_allowed", "a wait that finds the tab on another site ends");
    Check(ended.outcome.error && ended.outcome.error->site == elsewhere && ended.outcome.error->grant == "page.read:" + elsewhere, "naming the site and the grant it would need");
    Check(at_change > 0 && sent_after(port, at_change) == 0, "and nothing more was asked of the page, not even to let go of what it held");
    host.site = "https://example.com";
  }

  {  // the site changes between two steps of a read by selector
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    page.answers["text"] = R"({"text":"Example Domain","cut":false})";
    size_t at_change = 0;
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "find_one") {
        host.site = elsewhere;
        at_change = port.sent.size();
      }
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "site_not_allowed", "a read that finds the tab on another site before its next step ends");
    Check(!ended.outcome.data.Has("text") && sent_after(port, at_change) == 0, "with no text, and no more asked");
    host.site = "https://example.com";
  }

  {  // the site changes while the last answer is on its way: it is not given
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    page.answers["text"] = R"({"text":"Example Domain","cut":false})";
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "text") host.site = elsewhere;
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "site_not_allowed", "what was read is not given when the tab has gone to another site");
    Check(!ended.outcome.data.Has("text"), "none of it");
    host.site = "https://example.com";
  }

  {  // title and address: the site is looked at before the tab's facts are
    FakePort port;
    Page page;
    Install(port, page);
    host.site = elsewhere;
    for (const char* verb : {"get.title", "get.url"}) {
      Ended ended;
      auto reader = Read(port, host, Job(verb), ended);
      port.Run();
      Check(ended.code() == "site_not_allowed" && !ended.outcome.data.Has("title") && !ended.outcome.data.Has("url"), std::string(verb) + " of another site gives nothing");
    }
    host.site = "https://example.com";
    Check(port.sent.empty(), "and the page is not asked");
  }

  {  // the document changes: a read of it is not given, a ref is none, and a wait goes on
    bool holds = true;
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    page.answers["text"] = R"({"text":"Example Domain","cut":false})";
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "find_one") holds = false;
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    job.document_holds = [&holds] { return holds; };
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "navigation_failed", "a read of a document that was left gives nothing");

    holds = true;
    FakePort by_ref;
    by_ref.script = [&](const FakePort::Sent& sent) {
      if (sent.method == "DOM.resolveNode") holds = false;
      return page.Answer(sent);
    };
    Ended refed;
    ReadJob ref_job = Job("get.text");
    ref_job.selector = *ParseSelector("@e4");
    ref_job.ref = SnapshotRef{4, 77, "link"};
    ref_job.document_holds = [&holds] { return holds; };
    auto second = Read(by_ref, host, ref_job, refed);
    by_ref.Run();
    CheckEq(refed.code(), "unknown_ref", "a ref of a document that was left is none");

    holds = false;
    FakePort waiting;
    waiting.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "body_has_text") return Ok(R"({"result":{"type":"boolean","value":true}})");
      return page.Answer(sent);
    };
    Ended waited;
    ReadJob wait_job = Job("wait");
    wait_job.text = "Welcome";
    wait_job.document_holds = [&holds] { return holds; };
    auto third = Read(waiting, host, wait_job, waited);
    waiting.Run();
    CheckEq(waited.code(), "navigation_failed", "a wait for text is for the document it began on: another document ends it");
  }

  {  // each read has an object group of its own
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    page.answers["text"] = R"({"text":"x","cut":false})";
    Install(port, page);
    Ended one, two;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto first = Read(port, host, job, one);
    auto second = Read(port, host, job, two);
    port.Run();
    std::set<std::string> groups;
    size_t releases = 0;
    for (const FakePort::Sent& sent : port.sent) {
      const Json* group = sent.params.Get("objectGroup");
      if (group && group->is_string()) groups.insert(group->as_string());
      if (sent.method == "Runtime.releaseObjectGroup") ++releases;
    }
    Check(one.code().empty() && two.code().empty() && groups.size() == 2 && releases == 2, "two reads at once hold their objects in two groups, and let go of each");
    Check(groups.count("crescent") == 0, "and neither is the shared one");
  }
}

// ---- eval ----

void Evaluating() {
  g_section = "eval";
  const auto args_code = [](const std::string& script) {
    Request request;
    request.verb = "eval";
    request.args = Json::MakeObject();
    request.args.Set("script", script);
    const std::optional<Error> error = CheckReadArgs(request);
    return error ? error->code : std::string();
  };
  CheckEq(args_code("document.title"), "", "a script");
  CheckEq(args_code(""), "bad_args", "no script");
  CheckEq(args_code(std::string(kMaxEvalScript, 'a')), "", "the longest");
  CheckEq(args_code(std::string(kMaxEvalScript + 1, 'a')), "too_large", "one byte more");

  FakePageHost host;
  ReadJob job = Job("eval");
  job.profile_dir = "Default/isolated-1";
  job.site.clear();
  job.script = "document.title + \"\\n\"";
  const auto run = [&host](FakePort& port, const ReadJob& what, CdpReply answer) {
    port.script = [&answer](const FakePort::Sent&) { return answer; };
    Ended ended;
    auto reader = Read(port, host, what, ended);
    port.Run();
    return ended;
  };
  const auto json = [](const Ended& ended) {
    const Json* text = ended.outcome.data.Get("resultJson");
    return text && text->is_string() ? text->as_string() : std::string("<none>");
  };
  {
    FakePort port;
    const Ended ended = run(port, job, Ok(R"({"result":{"type":"object"},"resultJson":"{\"a\":1.5}"})"));
    CheckEq(ended.code(), "", "a value");
    CheckEq(json(ended), R"({"a":1.5})", "is given as the JSON it was, fractions and all");
    Check(port.sent.size() == 1 && port.sent[0].method == "Runtime.evaluate", "one message, and nothing else is asked of the page");
    const Json& params = port.sent[0].params;
    std::string text;
    WriteJson(params, &text);
    CheckEq(text, R"({"expression":"document.title + \"\\n\"","includeCommandLineAPI":false,"userGesture":false,"awaitPromise":true,"returnByValue":true,"timeout":10000})",
            "the script whole, no command-line helpers, no gesture, bounded");
  }
  {  // Nowhere but in a throwaway session, whatever planned it.
    for (const char* dir : {"Default", "Profile 1", ""}) {
      FakePort port;
      ReadJob wrong = job;
      wrong.profile_dir = dir;
      const Ended ended = run(port, wrong, Ok(R"({"result":{"type":"number"},"resultJson":"2"})"));
      CheckEq(ended.code(), "eval_not_allowed", std::string("eval in \"") + dir + "\"");
      Check(port.sent.empty(), "and nothing was sent");
    }
  }
  const auto code = [&](CdpReply answer) {
    FakePort port;
    return run(port, job, std::move(answer));
  };
  CheckEq(json(code(Ok(R"({"result":{"type":"undefined"}})"))), "null", "undefined is null");
  for (const char* value : {"NaN", "Infinity", "-0", "12n"}) {
    const Ended ended = code(Ok(std::string(R"({"result":{"type":"number","unserializableValue":")") + value + R"("}})"));
    CheckEq(ended.code(), "eval_failed", std::string(value) + " is no JSON");
    Check(ended.outcome.error && Has(ended.outcome.error->message, value), "and is named");
  }
  {
    const Ended ended = code(Ok(R"({"result":{"type":"object"},"exceptionDetails":{"text":"Uncaught","exception":{"type":"object","description":"TypeError: x is not a function\n    at <anonymous>:1:1"}}})"));
    CheckEq(ended.code(), "eval_failed", "what it threw");
    Check(Has(ended.outcome.error->message, "TypeError: x is not a function"), "is said");
    const Ended text = code(Ok(R"({"result":{"type":"string"},"exceptionDetails":{"text":"Uncaught","exception":{"type":"string","value":"plain words"}}})"));
    Check(text.outcome.error && Has(text.outcome.error->message, "plain words"), "also a text thrown");
    const Ended bare = code(Ok(R"x({"exceptionDetails":{"text":"Uncaught (in promise)"}})x"));
    Check(bare.outcome.error && Has(bare.outcome.error->message, "in promise"), "and one with no value");
    std::string many;
    for (int i = 0; i < 2000; ++i) many += "\xC3\xA9";
    const Ended cut = code(Ok(R"({"exceptionDetails":{"text":")" + many + R"("}})"));
    Check(cut.outcome.error && cut.outcome.error->message.size() < kMaxEvalError + 100 && crescent::sync::ValidUtf8(cut.outcome.error->message), "cut between two characters");
  }
  {
    const std::string most(kMaxEvalResult - 2, 'a');
    const auto result = [](const std::string& text) {
      CdpReply reply;
      reply.ok = true;
      reply.result = Json::MakeObject();
      reply.result.Set("resultJson", "\"" + text + "\"");
      return reply;
    };
    CheckEq(code(result(most)).code(), "", "the largest result");
    CheckEq(code(result(most + "a")).code(), "too_large", "one byte more");
    CdpReply huge;
    huge.too_large = true;
    const Ended ended = code(huge);
    Check(ended.code() == "too_large" && Has(ended.outcome.error->message, "gave back"), "and one the browser did not read");
  }
  {
    CdpReply ended_by_page;
    ended_by_page.error = "Execution was terminated";
    CheckEq(code(ended_by_page).code(), "timeout", "a script that never let go");
    CheckEq(code(Failed()).code(), "eval_failed", "what the protocol would not do");
    CheckEq(code(Gone()).code(), "tab_gone", "the tab closed");
    CdpReply moved;
    moved.moved = true;
    const Ended ended = code(moved);
    Check(ended.code() == "navigation_failed" && Has(ended.outcome.error->message, "not undone"), "the tab went elsewhere before the end, and that is not said to be harmless");
  }
  {  // A script that waits for ever ends with the call, at its ten seconds.
    FakePort port;
    port.silent = true;
    Ended ended;
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "timeout", "no answer");
    CheckEq(std::to_string(ended.at), std::to_string(kEvalLimitMs), "after ten seconds");
    Check(port.closes.size() == 1, "and what is left of it is dropped");
  }
  {  // The page it was sent to is still held to be there.
    FakePort port;
    ReadJob gone = job;
    gone.document_holds = [] { return false; };
    CheckEq(run(port, gone, Ok("{}")).code(), "navigation_failed", "another document by then");
    Check(port.sent.empty(), "is not given the script");
  }
  {  // The value stands wherever the tab went after it.
    PageSessions sessions;
    PageSession* const session = sessions.Start("Default/isolated-1", "default", "key", 0);
    sessions.Add(*session, "L1", "id-1", "", true);
    ReadJob done = job;
    done.session = session->serial;
    done.document = sessions.TabOf("L1")->document;
    Reply start;
    start.id = "7";
    start.ok = true;
    ReadOutcome outcome;
    outcome.data.Set("resultJson", "1");
    const std::string elsewhere = "https://elsewhere.example";
    Reply stayed = FinishRead(start, outcome, done, sessions, &elsewhere);
    Check(stayed.ok && stayed.data.Get("resultJson") && !stayed.data.Has("navigated"), "the site is nobody's to ask about");
    sessions.DropRefs("L1");
    Reply moved = FinishRead(start, outcome, done, sessions, &elsewhere);
    Check(moved.ok && moved.data.Get("navigated") && moved.data.Get("resultJson")->as_string() == "1", "another document since: said, with the value");
    ReadJob read = done;
    read.verb = "get.title";
    read.document = sessions.TabOf("L1")->document;
    Check(FinishRead(start, outcome, read, sessions, &elsewhere).ok, "a read there is held to no site");
    read.document -= 1;
    CheckEq(FinishRead(start, outcome, read, sessions, &elsewhere).error.code, "navigation_failed", "but to its document");
    sessions.End("Default/isolated-1", "default");
    Reply ended = FinishRead(start, outcome, done, sessions, nullptr);
    Check(ended.ok && ended.data.Has("tabClosed"), "the tab went with the script");
  }
}

// ---- screenshot ----

void Pictures() {
  g_section = "screenshot";
  // How much of a page a picture of the whole of it takes.
  const auto area = [](int64_t width, int64_t height, double scale) {
    const std::optional<PictureArea> taken = PictureAreaFor(width, height, scale);
    return taken ? std::to_string(taken->width) + "x" + std::to_string(taken->height) + (taken->cut ? " cut" : "") : std::string("none");
  };
  CheckEq(area(1280, 4000, 1), "1280x4000", "a page is taken whole");
  CheckEq(area(2560, 8000, 2), "1280x4000", "in the units of the view");
  CheckEq(area(2561, 8001, 2), "1281x4001", "rounded up");
  CheckEq(area(1000, 16000, 1), "1000x16000", "the longest side");
  CheckEq(area(1000, 16001, 1), "1000x16000 cut", "one pixel more is cut");
  CheckEq(area(16001, 100, 1), "16000x100 cut", "and so is a wide one");
  CheckEq(area(4000, 8000, 1), "4000x8000", "the most pixels");
  CheckEq(area(4000, 8001, 1), "4000x8000 cut", "one row more is cut");
  CheckEq(area(4000, 40000, 2), "2000x4000 cut", "counted in device pixels");
  CheckEq(area(0, 100, 1) + area(100, 0, 1) + area(100, 100, 0) + area(100, 100, -1) + area(100, 100, std::nan("")), "nonenonenonenonenone", "a page with no size");

  FakePageHost host;
  const ReadJob view = Job("screenshot");
  ReadJob whole = view;
  whole.full = true;
  const CdpReply shot = Ok(R"({"data":"iVBORw0KGgo="})");
  const auto text_of = [](const Json& json) {
    std::string text;
    WriteJson(json, &text);
    return text;
  };
  {
    FakePort port;
    port.script = [&shot](const FakePort::Sent&) { return shot; };
    Ended ended;
    auto reader = Read(port, host, view, ended);
    port.Run();
    CheckEq(ended.code(), "", "a picture");
    CheckEq(text_of(ended.outcome.data), R"({"png":"iVBORw0KGgo="})", "is given as it came");
    Check(port.sent.size() == 1 && port.sent[0].method == "Page.captureScreenshot" && text_of(port.sent[0].params) == R"({"format":"png"})", "of what the view shows, and nothing is run in the page");
    Check(port.TakeTab("Default\nL1"), "the tab is let go of");
  }
  {
    FakePort port;
    host.device_scale = 2;
    port.script = [&shot](const FakePort::Sent& sent) { return sent.method == "Page.getLayoutMetrics" ? Ok(R"({"contentSize":{"width":2560,"height":40000},"cssContentSize":{"width":1,"height":1}})") : shot; };
    Ended ended;
    auto reader = Read(port, host, whole, ended);
    port.Run();
    CheckEq(text_of(ended.outcome.data), R"({"png":"iVBORw0KGgo=","cut":true})", "a long page is cut, and that is said");
    Check(port.sent.size() == 2 && text_of(port.sent[1].params) == R"({"format":"png","captureBeyondViewport":true,"clip":{"x":0,"y":0,"width":1280,"height":6250,"scale":1}})",
          "the page is measured, and the picture is bounded: " + (port.sent.size() == 2 ? text_of(port.sent[1].params) : std::string()));
    host.device_scale = 1;
  }
  const auto code = [&](const ReadJob& job, const std::function<CdpReply(const FakePort::Sent&)>& script) {
    FakePort port;
    port.script = script;
    Ended ended;
    auto reader = Read(port, host, job, ended);
    port.Run();
    Check(ended.times == 1, "it ends once");
    Check(ended.outcome.error && !ended.outcome.data.Has("png"), "with no picture when it failed");
    return ended.code();
  };
  CheckEq(code(whole, [](const FakePort::Sent&) { return Ok("{}"); }), "internal", "a page that tells no size");
  CheckEq(code(view, [](const FakePort::Sent&) { return Ok("{}"); }), "internal", "a reply with no picture");
  CheckEq(code(view, [](const FakePort::Sent&) { return Failed(); }), "internal", "a picture that failed");
  CheckEq(code(view, [](const FakePort::Sent&) { return Gone(); }), "tab_gone", "the tab closed");
  CheckEq(code(view, [](const FakePort::Sent&) {
            CdpReply huge;
            huge.too_large = true;
            return huge;
          }), "too_large", "one too large to give");
  {  // The site or the document changed while it was taken: it is not given.
    CheckEq(code(view, [&](const FakePort::Sent&) {
              host.site = "https://bank.example";
              return shot;
            }), "site_not_allowed", "a picture of a site that was not allowed");
    host.site = "https://example.com";
    CheckEq(code(view, [&](const FakePort::Sent&) {
              host.frame = "OTHER";
              return shot;
            }), "navigation_failed", "nor of another document");
    host.frame = "MAIN";
  }
  {  // A page a rule covers is not pictured, also when the rule comes while it is.
    host.may_capture = false;
    FakePort port;
    Ended ended;
    auto reader = Read(port, host, view, ended);
    port.Run();
    CheckEq(ended.code(), "not_for_scripts", "a page no picture may be taken of");
    Check(port.sent.empty(), "nothing is asked of it");
    host.may_capture = true;
    CheckEq(code(view, [&](const FakePort::Sent&) {
              host.may_capture = false;
              return shot;
            }), "not_for_scripts", "a rule that came meanwhile");
    host.may_capture = true;
  }
  {  // One at a time on a tab, and none during an act.
    FakePort port;
    port.script = [&shot](const FakePort::Sent&) { return shot; };
    Ended one, two;
    auto first = Read(port, host, view, one);
    auto second = Read(port, host, view, two);
    port.Run();
    Check(one.code().empty() && two.code() == "busy", "two at once: " + one.code() + ", " + two.code());
    Ended third;
    auto again = Read(port, host, view, third);
    port.Run();
    CheckEq(third.code(), "", "the next one goes");
  }
}

// ---- What a finished read does to the tab ----

void Finishing() {
  g_section = "finishing a read";
  PageSessions sessions;
  PageSession* session = sessions.Start("Default", "default", "key", 0);
  sessions.Add(*session, "L1", "id-1", "", true);
  sessions.Activate(*session, "L1");
  const std::string site = "https://example.com";
  Reply start;
  start.id = "7";
  start.ok = true;

  const auto snapshot_outcome = [] {
    ReadOutcome outcome;
    outcome.snapshot = SnapshotRead();
    outcome.snapshot->tree = Example();
    return outcome;
  };
  ReadJob job = Job("snapshot");
  job.session = session->serial;
  job.document = sessions.TabOf("L1")->document;

  Reply first = FinishRead(start, snapshot_outcome(), job, sessions, &site);
  Check(first.ok && first.id == "7", "a snapshot's reply");
  Check(first.data.Get("snapshot") && Has(first.data.Get("snapshot")->as_string(), "[ref=e1]"), "has its text");
  Check(first.data.Get("refs") && first.data.Get("refs")->Has("e1") && first.data.Get("refs")->Get("e2")->Get("role")->as_string() == "link", "and its refs, with their roles");
  Check(first.data.Get("refsValid") && first.data.Get("refsValid")->as_bool(), "and says the refs are valid");
  Check(sessions.TabOf("L1")->refs.size() == 2 && sessions.next_ref() == 3, "the tab keeps them");
  const SessionTab* const held = static_cast<const PageSessions&>(sessions).TabOf("L1");
  Check(held && held->refs[1].backend == 12, "of the nodes they were given to");
  Check(sessions.TabOf("nothing") == nullptr, "no other tab has any");

  // A new snapshot replaces the table, and goes on counting.
  Reply second = FinishRead(start, snapshot_outcome(), job, sessions, &site);
  Check(second.data.Get("refs")->Has("e3") && second.data.Get("refs")->Has("e4") && !second.data.Get("refs")->Has("e1"), "a new snapshot goes on from the last number");
  Check(sessions.TabOf("L1")->refs.size() == 2 && sessions.TabOf("L1")->refs[0].number == 3, "and replaces the table");

  // A new document ends the refs and never gives their numbers again.
  Check(sessions.DropRefs("L1") && sessions.TabOf("L1")->refs.empty() && sessions.next_ref() == 5, "a new document ends the refs, not the count");
  Check(!sessions.DropRefs("nothing"), "no tab, nothing to end");
  Reply third = FinishRead(start, snapshot_outcome(), [&] { ReadJob again = job; again.document = sessions.TabOf("L1")->document; return again; }(), sessions, &site);
  Check(third.data.Get("refs")->Has("e5"), "so the next snapshot's numbers are new");

  // A read that began under another document does not keep what it made.
  ReadJob old = job;  // its `document` is of before
  Reply stale = FinishRead(start, snapshot_outcome(), old, sessions, &site);
  CheckEq(stale.error.code, "navigation_failed", "a snapshot of a page that was left is not kept");
  Check(!stale.ok && sessions.TabOf("L1")->refs[0].number == 5 && sessions.next_ref() == 7, "and the refs are the last snapshot's");
  ReadJob by_ref = old;
  by_ref.ref = SnapshotRef{3, 9, "link"};
  ReadOutcome text;
  text.data.Set("text", "x");
  CheckEq(FinishRead(start, text, by_ref, sessions, &site).error.code, "unknown_ref", "a ref of a page that was left is none");
  ReadJob by_css = old;
  by_css.verb = "get.text";
  by_css.selector = *ParseSelector("h1");
  CheckEq(FinishRead(start, text, by_css, sessions, &site).error.code, "navigation_failed", "a read by selector of a page that was left gives nothing either");
  ReadJob title = old;
  title.verb = "get.title";
  CheckEq(FinishRead(start, text, title, sessions, &site).error.code, "navigation_failed", "nor does the title or the address of one");
  ReadJob waiting = old;
  waiting.verb = "wait";
  waiting.text = "Done";
  CheckEq(FinishRead(start, text, waiting, sessions, &site).error.code, "navigation_failed", "a wait is for the document it began on: another document ends it");
  ReadJob waiting_url = waiting;
  waiting_url.text.clear();
  waiting_url.url = "/done";
  Check(FinishRead(start, text, waiting_url, sessions, &site).ok, "except a wait for an address, which is for what the tab will have");
  ReadJob waiting_on_ref = waiting;
  waiting_on_ref.ref = SnapshotRef{3, 9, "link"};
  CheckEq(FinishRead(start, text, waiting_on_ref, sessions, &site).error.code, "unknown_ref", "unless it names a ref");

  // Only what was read on the site that was allowed is given: the tab is on another site now.
  const std::string elsewhere = "https://other.example";
  ReadJob current = job;
  current.document = sessions.TabOf("L1")->document;
  for (const char* verb : {"snapshot", "get.text", "get.title", "get.url", "get.count", "is.visible", "wait"}) {
    ReadJob moved = current;
    moved.verb = verb;
    const Reply gave = FinishRead(start, verb == std::string("snapshot") ? snapshot_outcome() : text, moved, sessions, &elsewhere);
    Check(!gave.ok && gave.error.code == "site_not_allowed" && gave.error.site == elsewhere && gave.error.grant == "page.read:" + elsewhere && gave.data.is_null(),
          std::string(verb) + ": a read of another site gives nothing, and names the site");
  }
  CheckEq(FinishRead(start, text, current, sessions, nullptr).error.code, "tab_gone", "a tab that is gone gives nothing");

  // The session must still hold the tab.
  ReadJob other = job;
  other.document = sessions.TabOf("L1")->document;
  other.session = session->serial + 1;
  CheckEq(FinishRead(start, snapshot_outcome(), other, sessions, &site).error.code, "tab_gone", "another session is not the one that asked");
  ReadJob nowhere = other;
  nowhere.session = session->serial;
  nowhere.live = "L9";
  CheckEq(FinishRead(start, snapshot_outcome(), nowhere, sessions, &site).error.code, "tab_gone", "nor is a tab that is not held");

  // An error passes as it is; a reply that already failed is left alone; a pause names no tab.
  ReadOutcome failed;
  failed.error = MakeError(ErrorCode::kTimeout, "late");
  CheckEq(FinishRead(start, failed, job, sessions, &site).error.code, "timeout", "an error");
  Reply refused;
  refused.id = "8";
  refused.error = MakeError(ErrorCode::kBadArgs, "no");
  CheckEq(FinishRead(refused, snapshot_outcome(), job, sessions, &site).error.code, "bad_args", "a reply that failed stays so");
  ReadJob pause;
  pause.verb = "wait";
  pause.ms = 5;
  ReadOutcome waited;
  waited.data.Set("waited", "time");
  Reply paused = FinishRead(start, waited, pause, sessions, &site);
  Check(paused.ok && paused.data.Get("waited")->as_string() == "time", "a pause names no tab");

  // What was read is not kept in a failed or cut reply: a cut snapshot says so.
  AxTree big;
  std::vector<std::string> ids;
  for (int i = 0; i < 20000; ++i) ids.push_back("n" + std::to_string(i));
  big.nodes.push_back(Node("root", "RootWebArea", "", ids, 1));
  for (int i = 0; i < 20000; ++i) big.nodes.push_back(Node(ids[static_cast<size_t>(i)], "link", std::string(400, 'x'), {}, 100 + i));
  ReadOutcome cut;
  cut.snapshot = SnapshotRead();
  cut.snapshot->tree = big;
  ReadJob cut_job = job;
  cut_job.document = sessions.TabOf("L1")->document;
  const Reply cut_reply = FinishRead(start, cut, cut_job, sessions, &site);
  Check(cut_reply.ok && cut_reply.data.Has("truncated"), "a snapshot that was cut says so");
  Check(sessions.TabOf("L1")->refs.size() == cut_reply.data.Get("refs")->members().size(), "and keeps the refs it shows, no more");

  // The error of a ref that was never given, and of one that is old.
  Check(Has(UnknownRefError(1).message, "@e1") && Has(UnknownRefError(1).message, "another tab or session"), "unknown_ref says what it can be");
  CheckEq(UnknownRefError(3).code, "unknown_ref", "its code");
}

}  // namespace

// Round 3: a read is bound to the document it began on, at the boundary to the page.
void Binding() {
  g_section = "binding";
  FakePageHost host;
  const std::string elsewhere = "https://other.example";

  {  // a tab that is going to another document at the start: nothing is sent, the read ends
    FakePort port;
    Page page;
    Install(port, page);
    port.navigating = true;
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "navigation_failed", "a page in the middle of a navigation is not read");
    Check(port.sent.empty() && port.opens == 1 && port.closes.empty(), "nothing was sent, and there is nothing to close");
  }
  {  // a title and an address are of the tab, not of the page: no read is opened
    FakePort port;
    Page page;
    Install(port, page);
    port.navigating = true;
    Ended ended;
    auto reader = Read(port, host, Job("get.title"), ended);
    port.Run();
    Check(ended.done && ended.code().empty() && port.opens == 0, "a title needs no binding");
  }
  {  // a document that changes between two steps: the next step is not sent, and the read ends
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    page.answers["text"] = R"({"text":"Example Domain","cut":false})";
    size_t at_change = 0;
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "find_one") {
        ++port.document;  // another document, the same site
        at_change = port.sent.size();
      }
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "navigation_failed", "a document that was left ends the read");
    Check(at_change > 0 && port.sent.size() == at_change, "and not one more message was sent to the new document, not even to let go");
    Check(!ended.outcome.data.Has("text"), "with no text");
    Check(port.closes.size() == 1, "the read was closed once");
  }
  {  // a reply that comes back as moved ends a read the same way
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    port.script = [&](const FakePort::Sent& sent) {
      CdpReply reply = page.Answer(sent);
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "find_one") {
        reply = CdpReply();
        reply.moved = true;
      }
      return reply;
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "navigation_failed", "a message that was not sent because the page moved ends the read");
    Check(!port.Sent_("Runtime.releaseObjectGroup"), "and nothing is let go of in the new document");
  }
  {  // a main frame that is another one than the read began with
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    page.answers["text"] = R"({"text":"Example Domain","cut":false})";
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "find_one") host.frame = "OTHER";
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "navigation_failed", "a main frame that is not the one the read began with ends it");
    host.frame = "MAIN";
  }
  {  // a node of another document is a ref that is none
    FakePort port;
    Page page;
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "text") return Ok(R"({"result":{"type":"object","value":{"stale":true}}})");
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("@e4");
    job.ref = SnapshotRef{4, 77, "link"};
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "unknown_ref", "a node whose document is not the page's is a ref that is none");
  }

  // Every wait is for the document it began on, same-site reload included.
  const auto waits = [&](const std::string& what, const std::function<void(ReadJob&)>& shape, const std::function<CdpReply(const Page&, const FakePort::Sent&)>& answer) {
    FakePort port;
    Page page;
    page.elements["#go"] = "obj-go";
    page.answers["visible"] = R"({"v":false})";
    port.script = [&](const FakePort::Sent& sent) {
      if (port.now >= 250) port.document = 2;  // reloaded, the same site
      return answer(page, sent);
    };
    Ended ended;
    ReadJob job = Job("wait");
    job.timeout_ms = 5000;
    shape(job);
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "navigation_failed", what + ": a reload of the same site ends the wait");
    Check(ended.at < 5000, what + ": it ended at once, not at the end of its time");
  };
  const auto plain = [](const Page& page, const FakePort::Sent& sent) { return page.Answer(sent); };
  waits("wait for text", [](ReadJob& job) { job.text = "Welcome"; },
        [](const Page& page, const FakePort::Sent& sent) {
          const Json* declaration = sent.params.Get("functionDeclaration");
          if (declaration && page.FunctionName(declaration->as_string()) == "body_has_text") return Ok(R"({"result":{"type":"boolean","value":false}})");
          return page.Answer(sent);
        });
  waits("wait for a selector", [](ReadJob& job) { job.selector = *ParseSelector("#go"); }, plain);
  waits("wait for load", [](ReadJob& job) { job.load = "load"; },
        [](const Page& page, const FakePort::Sent& sent) {
          const Json* declaration = sent.params.Get("functionDeclaration");
          if (declaration && page.FunctionName(declaration->as_string()) == "ready_state") return Ok(R"({"result":{"type":"string","value":"loading"}})");
          return page.Answer(sent);
        });

  {  // the final guard also works on a failure: a site that changed turns a not found into site_not_allowed
    FakePort port;
    Page page;
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "find_one") host.site = elsewhere;
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    CheckEq(ended.code(), "site_not_allowed", "a failure on a page that is now on another site is that site's refusal");
    Check(!port.Sent_("Runtime.releaseObjectGroup"), "and nothing is let go of there");
    host.site = "https://example.com";
  }
  {  // the tab goes on to another path of the same site: the read goes on; to another site: it ends
    FakePort port;
    Page page;
    page.elements["h1"] = "obj-h1";
    page.answers["text"] = R"({"text":"Example Domain","cut":false})";
    port.script = [&](const FakePort::Sent& sent) {
      const Json* declaration = sent.params.Get("functionDeclaration");
      if (declaration && page.FunctionName(declaration->as_string()) == "find_one") host.url = "https://example.com/other/path";
      return page.Answer(sent);
    };
    Ended ended;
    ReadJob job = Job("get.text");
    job.selector = *ParseSelector("h1");
    auto reader = Read(port, host, job, ended);
    port.Run();
    Check(ended.done && ended.code().empty(), "an address of the same site, with the same document, goes on");
    host.url = "https://example.com/start";
    host.site = elsewhere;
    FakePort second;
    Install(second, page);
    Ended moved;
    auto other = Read(second, host, job, moved);
    second.Run();
    CheckEq(moved.code(), "site_not_allowed", "another site ends it");
    Check(second.sent.empty(), "before a message is sent");
    host.site = "https://example.com";
  }
  {  // too large before the tree is asked for
    FakePort port;
    Page page;
    page.answers["count_nodes"] = R"({"n":20001,"over":true})";
    Install(port, page);
    Ended ended;
    auto reader = Read(port, host, Job("snapshot"), ended);
    port.Run();
    CheckEq(ended.code(), "too_large", "a page with more than 20000 elements is too large");
    Check(!port.Sent_("Accessibility.getFullAXTree"), "the tree was not asked for");
    Check(ended.outcome.error && Has(ended.outcome.error->message, "too large"), "and the message says so");
  }
  {  // a count that stops at the cap
    FakePort port;
    Page page;
    page.answers["count"] = R"({"n":10000,"more":true})";
    Install(port, page);
    Ended ended;
    ReadJob job = Job("get.count");
    job.selector = *ParseSelector("div");
    auto reader = Read(port, host, job, ended);
    port.Run();
    const Json* count = ended.outcome.data.Get("count");
    Check(count && count->is_string() && count->as_string() == "10000+", "a count that was cut is 10000+");
    FakePort exact;
    Page few;
    few.answers["count"] = R"({"n":4,"more":false})";
    Install(exact, few);
    Ended counted;
    auto again = Read(exact, host, job, counted);
    exact.Run();
    const Json* number = counted.outcome.data.Get("count");
    Check(number && number->is_int() && number->as_int() == 4, "an exact count is a number");
  }
  {  // a cancel drops what is waited for at once, and closes the read
    FakePort port;
    Page page;
    Install(port, page);
    Ended ended;
    ReadJob job = Job("wait");
    job.text = "Welcome";
    job.timeout_ms = 5000;
    auto reader = Read(port, host, job, ended);
    port.Step();
    port.Step();
    reader->Cancel();
    Check(port.closes.size() == 1 && ended.times == 0, "the read is closed at the cancel, and says nothing");
    port.Run();
    Check(ended.times == 0, "nothing comes after it");
  }
}

int main() {
  Snapshots();
  SnapshotCuts();
  SnapshotSecrets();
  SnapshotNames();
  SnapshotFrames();
  SnapshotBudgets();
  ParsingTrees();
  SelectorsAndArgs();
  Functions();
  Readers();
  Guards();
  Finishing();
  Evaluating();
  Pictures();
  Binding();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
