#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include "native/core/arc_import_result.h"

namespace crescent {

// Read supplies borrowed, type-checked dictionary/list views. Keeping the
// parser independent of CEF and base::Value gives both adapters the same import
// rules. The input tree must outlive this call and is never mutated.
template <class Read>
ImportResult ImportArcValue(typename Read::Dict root) {
  using Dict = typename Read::Dict;
  using List = typename Read::List;
  ImportResult out;
  auto pairs = [](List list) { return list && Read::Size(list) % 2 == 0; };
  auto containers = Read::ListIn(Read::DictIn(root, "sidebar"), "containers");
  if (!pairs(containers)) {
    out.error = "Unsupported Arc container array";
    return out;
  }

  std::map<std::string, std::string> profiles;
  std::set<std::string> source_spaces;
  for (size_t ci = 0; ci < Read::Size(containers); ci += 2) {
    auto marker = Read::DictAt(containers, ci);
    if (!Read::Contains(marker, "global"))
      continue;
    auto container = Read::DictAt(containers, ci + 1);
    auto rows = Read::ListIn(container, "items");
    auto spaces = Read::ListIn(container, "spaces");
    if (!container || !pairs(rows) || !pairs(spaces)) {
      out.error = "Odd or missing Arc item/Space arrays";
      return out;
    }

    std::map<std::string, Dict> items;
    for (size_t i = 0; i < Read::Size(rows); i += 2) {
      auto item = Read::DictAt(rows, i + 1);
      auto key = Read::StringAt(rows, i);
      if (!item || key.empty() || Read::Text(item, "id") != key ||
          !items.emplace(key, item).second) {
        out.error = "Inconsistent or duplicate Arc item identity";
        return out;
      }
    }

    for (size_t si = 0; si < Read::Size(spaces); si += 2) {
      auto space = Read::DictAt(spaces, si + 1);
      auto source_id = Read::StringAt(spaces, si);
      if (!space || source_id.empty() || Read::Text(space, "id") != source_id ||
          !source_spaces.insert(source_id).second) {
        out.error = "Inconsistent or duplicate Arc Space identity";
        return out;
      }
      auto profile = Read::DictIn(space, "profile");
      std::string profile_key;
      if (Read::Contains(profile, "default")) {
        profile_key = "Default";
      } else {
        auto custom = Read::DictIn(profile, "custom");
        if (Read::Contains(custom, "_0"))
          custom = Read::DictIn(custom, "_0");
        profile_key = Read::Text(custom, "directoryBasename");
      }
      // Source directories are adapter metadata, never a path to trust from
      // the sidebar file. Known Arc basenames are ASCII identifiers or
      // Chromium's "Profile N" form; reject traversal and unknown encodings.
      if (profile_key.empty() || profile_key.size() > 255 ||
          profile_key.front() == ' ' || profile_key.back() == ' ' ||
          !std::all_of(
              profile_key.begin(), profile_key.end(), [](unsigned char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                       c == ' ';
              })) {
        out.error = "Unknown or unsafe Arc Profile directory marker";
        return out;
      }
      if (!profiles.count(profile_key)) {
        profiles[profile_key] = Model::Id();
        out.model.profiles.push_back(
            {profiles[profile_key], "Arc " + profile_key});
        out.source_profiles.push_back({profile_key, profiles[profile_key]});
      }
      auto space_id = Model::Id();
      auto name = Read::Text(space, "title");
      out.model.spaces.push_back({space_id, profiles[profile_key],
                                  name.empty() ? "Imported Space" : name});
      auto roots = Read::ListIn(space, "newContainerIDs");
      if (!pairs(roots) || Read::Size(roots) == 0)
        roots = Read::ListIn(space, "containerIDs");
      if (!pairs(roots)) {
        out.error = "Unsupported Space container mapping";
        return out;
      }

      std::set<std::string> visiting, used;
      std::function<std::string(const std::string&, const std::string&, bool,
                                int)>
          walk;
      walk = [&](const std::string& old, const std::string& parent, bool pinned,
                 int depth) -> std::string {
        if (depth > 64 || visiting.count(old) || used.count(old)) {
          out.error = "Cycle or repeated Arc tree node";
          return "";
        }
        auto it = items.find(old);
        if (it == items.end()) {
          out.error = "Dangling Arc child reference";
          return "";
        }
        auto source = it->second;
        auto data = Read::DictIn(source, "data");
        if (!data) {
          out.error = "Missing item data";
          return "";
        }
        visiting.insert(old);
        used.insert(old);
        Item item;
        item.id = Model::Id();
        item.space_id = space_id;
        item.parent_id = parent;
        item.pinned = pinned;
        item.title = Read::Text(source, "title");
        auto tab = Read::DictIn(data, "tab");
        auto split = Read::DictIn(data, "splitView");
        if (tab) {
          item.saved_url = Read::Text(tab, "savedURL");
          item.url = item.saved_url;
          if (item.title.empty())
            item.title = Read::Text(tab, "savedTitle");
          if (!(item.url.starts_with("http://") ||
                item.url.starts_with("https://") ||
                item.url == "about:blank")) {
            out.warnings.push_back("Unsupported tab URL omitted");
            visiting.erase(old);
            return "";
          }
        } else if (Read::Contains(data, "list")) {
          item.kind = "folder";
        } else if (split) {
          item.kind = "split";
          item.orientation = Read::Text(split, "layoutOrientation");
          if (item.orientation != "horizontal" &&
              item.orientation != "vertical") {
            out.error =
                "Unrecognized split orientation; source needs a "
                "version adapter";
            return "";
          }
        } else {
          out.warnings.push_back("Unsupported non-tab item omitted");
          visiting.erase(old);
          return "";
        }
        if (item.title.empty()) {
          item.title = item.kind == "split"    ? "Split view"
                       : item.kind == "folder" ? "Folder"
                                               : "Untitled";
        }

        std::map<std::string, double> ratios;
        if (split) {
          auto factors = Read::ListIn(split, "itemWidthFactors");
          if (!pairs(factors)) {
            out.error = "Unsupported split-ratio encoding";
            return "";
          }
          for (size_t k = 0; k < Read::Size(factors); k += 2) {
            auto key = Read::StringAt(factors, k);
            if (key.empty() ||
                !ratios.emplace(key, Read::NumberAt(factors, k + 1)).second) {
              out.error = "Duplicate or invalid split-ratio identity";
              return "";
            }
          }
        }
        auto children = Read::ListIn(source, "childrenIds");
        if (children) {
          for (size_t k = 0; k < Read::Size(children); ++k) {
            auto old_child = Read::StringAt(children, k);
            auto child = walk(old_child, item.id, pinned, depth + 1);
            if (!out.error.empty())
              return "";
            if (!child.empty()) {
              item.children.push_back(child);
              if (split) {
                item.ratios.push_back(
                    ratios.count(old_child) ? ratios[old_child] : 0);
                if (Read::Text(split, "focusItemID") == old_child)
                  item.focused_child = child;
              }
            }
          }
        }
        if (split) {
          if (!Read::Text(split, "focusItemID").empty() &&
              item.focused_child.empty()) {
            out.error = "Dangling split focus";
            return "";
          }
          if (item.focused_child.empty() && !item.children.empty())
            item.focused_child = item.children[0];
          double sum = 0;
          for (double ratio : item.ratios) {
            if (!std::isfinite(ratio) || ratio <= 0) {
              out.error = "Invalid or missing split ratio";
              return "";
            }
            sum += ratio;
          }
          if (!std::isfinite(sum) || sum <= 0) {
            out.error = "Empty or invalid split";
            return "";
          }
          for (double& ratio : item.ratios)
            ratio /= sum;
        }
        out.model.items.push_back(item);
        visiting.erase(old);
        return item.id;
      };

      bool found = false;
      std::set<std::string> root_kinds;
      for (size_t ri = 0; ri < Read::Size(roots); ri += 2) {
        auto kind = Read::StringAt(roots, ri);
        if (kind != "pinned" && kind != "unpinned")
          continue;
        if (!root_kinds.insert(kind).second) {
          out.error = "Duplicate pinned/Today container mapping";
          return out;
        }
        found = true;
        auto root_id = Read::StringAt(roots, ri + 1);
        if (!items.count(root_id)) {
          out.error = "Missing pinned/Today container";
          return out;
        }
        auto children = Read::ListIn(items[root_id], "childrenIds");
        if (!children)
          continue;
        for (size_t k = 0; k < Read::Size(children); ++k) {
          walk(Read::StringAt(children, k), "", kind == "pinned", 0);
          if (!out.error.empty())
            return out;
        }
      }
      if (!found) {
        out.error = "No recognized pinned/Today container mapping";
        return out;
      }
    }
  }
  if (out.model.spaces.empty()) {
    out.error = "No global Arc Spaces found";
    return out;
  }
  out.model.active_space = out.model.spaces[0].id;
  auto invalid = out.model.Validate();
  if (!invalid.empty()) {
    out.error = invalid[0];
    return out;
  }
  out.warnings.push_back(
      "This first importer handles sidebar Profiles, Spaces, folders, splits "
      "and "
      "Today tabs only. Favorites, themes, shortcuts, history and installed "
      "extensions are not yet imported. No credentials or site storage read.");
  return out;
}

}  // namespace crescent
