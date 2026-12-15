#pragma once
#include <string>
#include <vector>
namespace crescent {
struct Profile {
  std::string id, name;
};
struct Space {
  std::string id, profile_id, name;
};
struct Item {
  std::string id, space_id, parent_id, title, url, saved_url;
  bool pinned = false;
  std::string kind = "tab";
  std::string orientation = "horizontal";
  std::string focused_child;
  std::vector<std::string> children;
  std::vector<double> ratios;
};
class Model {
 public:
  std::vector<Profile> profiles;
  std::vector<Space> spaces;
  std::vector<Item> items;
  std::string active_space, active_item;
  bool sidebar_visible = true;
  static std::string Id();
  static Model Fresh();
  Profile* FindProfile(const std::string& id);
  Space* FindSpace(const std::string& id);
  Item* FindItem(const std::string& id);
  std::string AddTab(const std::string& url,
                     const std::string& title = "New tab");
  void TogglePin();
  void Close(std::string id);
  bool SplitWith(const std::string& other);
  std::vector<std::string> Validate() const;
};
std::string SafeFilename(const std::string& supplied);
std::string NavigationURL(const std::string& input);
std::string EscapeHTML(const std::string& input);
}  // namespace crescent
