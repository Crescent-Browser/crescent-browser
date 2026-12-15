#include "native/core/model.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <map>
#include <set>
#include <string_view>
namespace crescent {
std::string Model::Id() {
  static std::atomic<unsigned long> counter{0};
  return "c" +
         std::to_string(
             std::chrono::system_clock::now().time_since_epoch().count()) +
         "-" + std::to_string(++counter);
}
Model Model::Fresh() {
  Model m;
  auto p = Id(), s = Id();
  m.profiles.push_back({p, "Personal"});
  m.spaces.push_back({s, p, "Home"});
  m.active_space = s;
  return m;
}
Profile* Model::FindProfile(const std::string& id) {
  for (auto& p : profiles)
    if (p.id == id)
      return &p;
  return nullptr;
}
Space* Model::FindSpace(const std::string& id) {
  for (auto& s : spaces)
    if (s.id == id)
      return &s;
  return nullptr;
}
Item* Model::FindItem(const std::string& id) {
  for (auto& t : items)
    if (t.id == id)
      return &t;
  return nullptr;
}
std::string Model::AddTab(const std::string& url, const std::string& title) {
  if (!FindSpace(active_space))
    return "";
  Item t;
  t.id = Id();
  t.space_id = active_space;
  t.title = title;
  t.url = url;
  items.push_back(t);
  active_item = t.id;
  return t.id;
}
void Model::TogglePin() {
  auto* t = FindItem(active_item);
  if (!t)
    return;
  t->pinned = !t->pinned;
  if (t->pinned) {
    // Each new pin captures the current page. Navigation while it remains
    // pinned must not change this saved address.
    t->saved_url = t->url;
    for (auto& id : t->children)
      if (auto* c = FindItem(id))
        c->saved_url = c->url;
  }
}
void Model::Close(std::string id) {
  auto* t = FindItem(id);
  if (!t)
    return;
  if (t->pinned) {
    if (active_item == id)
      active_item.clear();
    return;
  }
  auto children = t->children;
  auto parent = t->parent_id;
  items.erase(std::remove_if(items.begin(), items.end(),
                             [&](auto& i) { return i.id == id; }),
              items.end());
  for (auto& child : children) {
    if (auto* c = FindItem(child)) {
      c->pinned = false;
      Close(child);
    }
  }
  if (auto* p = FindItem(parent)) {
    auto it = std::find(p->children.begin(), p->children.end(), id);
    if (it != p->children.end()) {
      auto index = it - p->children.begin();
      p->children.erase(it);
      if (index < static_cast<long>(p->ratios.size()))
        p->ratios.erase(p->ratios.begin() + index);
      double sum = 0;
      for (double r : p->ratios)
        sum += r;
      if (sum > 0)
        for (double& r : p->ratios)
          r /= sum;
      if (p->focused_child == id)
        p->focused_child = p->children.empty() ? "" : p->children[0];
    }
    if (p->kind == "split" && p->children.size() == 1) {
      auto child = p->children[0], grandparent = p->parent_id,
           space = p->space_id;
      bool pin = p->pinned;
      if (auto* c = FindItem(child)) {
        c->parent_id = grandparent;
        c->pinned = pin;
        c->space_id = space;
      }
      if (auto* g = FindItem(grandparent))
        for (auto& link : g->children)
          if (link == parent)
            link = child;
      items.erase(std::remove_if(items.begin(), items.end(),
                                 [&](auto& i) { return i.id == parent; }),
                  items.end());
      if (active_item == parent)
        active_item = child;
    }
  }
  if (active_item == id)
    active_item.clear();
}
bool Model::SplitWith(const std::string& other) {
  auto* a = FindItem(active_item);
  auto* b = FindItem(other);
  if (!a || !b || a == b || (a->kind != "tab" && a->kind != "split") ||
      b->kind != "tab" || !a->parent_id.empty() || !b->parent_id.empty() ||
      a->space_id != b->space_id)
    return false;
  if (a->kind == "split") {
    if (a->children.size() >= 4)
      return false;
    double weight = 1.0 / (a->children.size() + 1);
    for (double& r : a->ratios)
      r *= 1.0 - weight;
    a->children.push_back(b->id);
    a->ratios.push_back(weight);
    a->focused_child = b->id;
    b->parent_id = a->id;
    return true;
  }
  Item s;
  s.id = Id();
  s.kind = "split";
  s.space_id = a->space_id;
  s.title = "Split view";
  s.pinned = a->pinned;
  s.children = {a->id, b->id};
  s.ratios = {0.5, 0.5};
  s.focused_child = a->id;
  a->parent_id = s.id;
  b->parent_id = s.id;
  items.push_back(s);
  active_item = s.id;
  return true;
}
std::vector<std::string> Model::Validate() const {
  std::vector<std::string> e;
  std::set<std::string> ids, ps, ss;
  std::map<std::string, const Item*> lookup;
  auto add = [&](const std::string& id) {
    if (id.empty() || id.size() > 128 ||
        !std::all_of(id.begin(), id.end(),
                     [](unsigned char c) {
                       return std::isalnum(c) || c == '-' || c == '_';
                     }) ||
        !ids.insert(id).second)
      e.push_back("Unsafe, empty or duplicate ID");
  };
  for (auto& p : profiles) {
    add(p.id);
    ps.insert(p.id);
  }
  for (auto& s : spaces) {
    add(s.id);
    ss.insert(s.id);
    if (!ps.count(s.profile_id))
      e.push_back("Space has missing Profile");
  }
  for (auto& i : items) {
    add(i.id);
    lookup[i.id] = &i;
    if (!ss.count(i.space_id))
      e.push_back("Item has missing Space");
    if (i.kind != "tab" && i.kind != "folder" && i.kind != "split")
      e.push_back("Unknown item kind");
    if (i.kind == "tab" && !i.children.empty())
      e.push_back("Tab has children");
  }
  for (auto& i : items) {
    std::set<std::string> children;
    for (auto& c : i.children) {
      auto it = lookup.find(c);
      if (!children.insert(c).second)
        e.push_back("Duplicate child");
      if (it == lookup.end() || it->second->parent_id != i.id ||
          it->second->space_id != i.space_id)
        e.push_back("Invalid child link");
    }
    if (!i.parent_id.empty()) {
      auto it = lookup.find(i.parent_id);
      if (it == lookup.end() ||
          std::find(it->second->children.begin(), it->second->children.end(),
                    i.id) == it->second->children.end())
        e.push_back("Invalid parent link");
    }
    if (i.kind == "split") {
      for (auto& c : i.children) {
        auto it = lookup.find(c);
        if (it != lookup.end() && it->second->kind != "tab")
          e.push_back("Split pane must be a tab");
      }
      if (!i.focused_child.empty() &&
          std::find(i.children.begin(), i.children.end(), i.focused_child) ==
              i.children.end())
        e.push_back("Invalid split focus");
      if (i.children.size() < 2 || i.children.size() > 4 ||
          i.ratios.size() != i.children.size())
        e.push_back("Invalid split structure");
      double sum = 0;
      for (auto r : i.ratios) {
        if (!(r > 0 && r <= 1))
          e.push_back("Invalid split ratio");
        sum += r;
      }
      if (!(sum > 0.99 && sum < 1.01))
        e.push_back("Split ratios must total one");
    }
    std::set<std::string> seen;
    auto* cur = &i;
    while (cur) {
      if (!seen.insert(cur->id).second) {
        e.push_back("Cycle");
        break;
      }
      auto it = lookup.find(cur->parent_id);
      cur = it == lookup.end() ? nullptr : it->second;
    }
  }
  if (!active_space.empty() && !ss.count(active_space))
    e.push_back("Missing active Space");
  if (!active_item.empty() && !lookup.count(active_item))
    e.push_back("Missing active item");
  return e;
}
std::string SafeFilename(const std::string& supplied) {
  std::string name = supplied;
  for (char& c : name)
    if (c == '/' || c == '\\' || static_cast<unsigned char>(c) < 32 || c == 127)
      c = '_';
  if (name.empty() || name == "." || name == "..")
    return "download";
  return name;
}
std::string EscapeHTML(const std::string& input) {
  std::string o;
  for (char c : input)
    switch (c) {
      case '&':
        o += "&amp;";
        break;
      case '<':
        o += "&lt;";
        break;
      case '>':
        o += "&gt;";
        break;
      case '"':
        o += "&quot;";
        break;
      case '\'':
        o += "&#39;";
        break;
      default:
        o += c;
    }
  return o;
}
std::string NavigationURL(const std::string& input) {
  auto start = input.find_first_not_of(" \t\r\n");
  if (start == std::string::npos)
    return "about:blank";
  auto q = input.substr(start, input.find_last_not_of(" \t\r\n") - start + 1);
  if (q.starts_with("https://") || q.starts_with("http://") ||
      q == "about:blank" || q.starts_with("chrome://"))
    return q;
  if (q.find(' ') == std::string::npos &&
      (q.find('.') != std::string::npos || q.starts_with("localhost")))
    return "https://" + q;
  std::string encoded;
  constexpr std::string_view hex = "0123456789ABCDEF";
  for (unsigned char c : q) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
      encoded += c;
    else {
      encoded += '%';
      encoded += hex[c >> 4];
      encoded += hex[c & 15];
    }
  }
  return "https://www.google.com/search?q=" + encoded;
}
}  // namespace crescent
