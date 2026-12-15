#include <cstdlib>
#include <iostream>
#include "native/core/model.h"
using namespace crescent;
void Check(bool c, const char* m) {
  if (!c) {
    std::cerr << m << "\n";
    std::exit(1);
  }
}
int main() {
  auto m = Model::Fresh();
  auto a = m.AddTab("https://example.com", "First"),
       b = m.AddTab("https://example.org", "Second");
  m.active_item = a;
  m.TogglePin();
  m.FindItem(a)->url = "https://example.com/next";
  Check(m.FindItem(a)->saved_url == "https://example.com",
        "Pin retains initial URL");
  m.TogglePin();
  Check(!m.FindItem(a)->pinned, "Cmd+D unpins");
  m.TogglePin();
  Check(m.FindItem(a)->saved_url == "https://example.com/next",
        "A new pin captures the current page after unpinning");
  m.TogglePin();
  Check(m.SplitWith(b), "Create split");
  Check(m.Validate().empty(), "Valid split model");
  Check(m.FindItem(m.active_item)->focused_child == a,
        "New split retains focused pane");
  m.FindItem(m.active_item)->focused_child = "missing";
  Check(!m.Validate().empty(), "Reject dangling split focus");
  m.FindItem(m.active_item)->focused_child = a;
  auto split = m.active_item;
  m.TogglePin();
  m.Close(split);
  Check(m.FindItem(split) != nullptr, "Closing pin keeps it");
  m.active_item = split;
  m.TogglePin();
  m.Close(split);
  Check(m.items.empty(), "Closing unpinned split removes its children");
  m = Model::Fresh();
  a = m.AddTab("https://a.example");
  b = m.AddTab("https://b.example");
  m.active_item = a;
  m.SplitWith(b);
  m.Close(a);
  Check(m.FindItem(b)->parent_id.empty(),
        "Closing pane promotes remaining tab");
  Check(m.Validate().empty(), "Promotion remains valid");
  m = Model::Fresh();
  auto one = m.AddTab("https://one.example"),
       two = m.AddTab("https://two.example"),
       three = m.AddTab("https://three.example"),
       four = m.AddTab("https://four.example"),
       five = m.AddTab("https://five.example");
  m.active_item = one;
  Check(m.SplitWith(two), "Initial two-pane split");
  Check(m.SplitWith(three) && m.SplitWith(four),
        "Extend split up to four panes");
  Check(!m.SplitWith(five), "Reject fifth split pane");
  Check(m.Validate().empty(), "Four-pane layout valid");
  m.Close(four);
  Check(m.Validate().empty(),
        "Closing focused pane normalizes ratios and focus");
  Check(SafeFilename("Report final (2).pdf") == "Report final (2).pdf",
        "Preserve download name");
  Check(SafeFilename("../unsafe") == ".._unsafe", "Prevent filename traversal");
  Check(NavigationURL("javascript:alert(1)")
            .starts_with("https://www.google.com/search?"),
        "Never execute URL-bar script schemes");
  m.FindItem(five)->parent_id = five;
  m.FindItem(five)->children = {five};
  Check(!m.Validate().empty(), "Detect corrupt graph");
  m = Model::Fresh();
  a = m.AddTab("https://a.example");
  b = m.AddTab("https://b.example");
  m.active_item = a;
  m.SplitWith(b);
  split = m.active_item;
  Item folder;
  folder.id = Model::Id();
  folder.space_id = m.active_space;
  folder.kind = "folder";
  folder.children = {split};
  m.FindItem(split)->parent_id = folder.id;
  m.items.push_back(folder);
  m.Close(m.FindItem(a)->id);
  Check(m.FindItem(folder.id)->children == std::vector<std::string>{b},
        "Split promotion replaces its link inside a folder");
  Check(m.FindItem(b)->parent_id == folder.id && m.Validate().empty(),
        "Nested split promotion retains folder membership");
  a = m.AddTab("https://a.example");
  m.FindItem(a)->parent_id = folder.id;
  m.FindItem(folder.id)->children.push_back(a);
  m.Close(a);
  Check(m.FindItem(folder.id) != nullptr,
        "A folder with one child is preserved");
  Check(m.Validate().empty(), "Folder close leaves a valid tree");
  std::cout << "Core invariants passed\n";
}
