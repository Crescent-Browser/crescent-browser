// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/imported_state.h"
#include "crescent/archive_export.h"
#include "crescent/browser_import.h"
#include "crescent/workspace_registry.h"
#include "crescent/folder_registry.h"
#include "crescent/other_device_file_policy.h"
#include "crescent/space_icon_policy.h"
#include "crescent/themes.h"
#include "base/strings/utf_string_conversions.h"
#include "url/gurl.h"
#include <set>
#include <limits>
#include <map>
#include <vector>
#include <cmath>
#include <algorithm>
#include <functional>
namespace crescent {
namespace {
// A tab the materializer turns into a native pin (see PendingImportedPins).
bool BecomesPin(const base::DictValue& n) {
  const auto* kind = n.FindString("kind");
  const auto* category = n.FindString("category");
  return kind && category && *kind == "tab" && (*category == "saved" || *category == "favorite") &&
         !n.FindBool("removed").value_or(false) && n.FindBool("openable").value_or(false);
}
// A page that was open in the source: the materializer makes it a tab of Today.
bool BecomesTodayTab(const base::DictValue& n) {
  const auto* kind = n.FindString("kind");
  const auto* category = n.FindString("category");
  return kind && category && *kind == "tab" && *category == "today" && !n.FindBool("removed").value_or(false) &&
         n.FindBool("openable").value_or(false);
}
// A site's page that was open in the source and that Crescent must not open by itself (it was signed in inside a container): the one kind of open page that stays a greyed row, so that
// its address is not lost. A browser's own page (its settings, an empty tab) is nothing without that browser.
bool InertTodayPage(const base::DictValue& n) {
  const auto* kind = n.FindString("kind");
  const auto* category = n.FindString("category");
  const auto* url = n.FindString("url");
  return kind && category && url && *kind == "tab" && *category == "today" && !n.FindBool("openable").value_or(false) &&
         GURL(*url).SchemeIsHTTPOrHTTPS();
}
// The split views the Imported pages list shows as one row (SplitRowOf), by id, and the pages in those rows.
struct SplitRows {
  std::map<std::string, ImportedSplitPages> rows;
  std::map<std::string, std::string> panes;  // a page in a row, with its split
};
SplitRows SplitRowsOf(const base::DictValue& library);
}  // namespace
ImportedCatalogPage BuildImportedCatalogPage(
    const base::DictValue& library, const std::string& space, size_t requested_page) {
  ImportedCatalogPage out;
  if (library.empty() || !IsValidImportedLibrary(library)) return out;
  const auto& nodes = *library.FindList("nodes");
  const SplitRows split_rows = SplitRowsOf(library);
  std::map<std::string, std::vector<size_t>> children;
  // Materialized items are native pins/folders now; only what is left
  // (inert pages, items of Spaces not opened yet) stays in this
  // list.
  std::set<std::string> materialized;
  std::map<std::string, std::string> parent_of;
  for (const auto& value : nodes) {
    const auto& n = value.GetDict();
    parent_of.emplace(*n.FindString("id"), *n.FindString("parent_id"));
    if (n.FindBool("materialized").value_or(false)) materialized.insert(*n.FindString("id"));
  }
  // The nearest ancestor that is still listed here ("" = top level). `passing`: ancestors that are not listed either (they are native, or
  // waiting to be).
  auto listed_parent_through = [&](const std::set<std::string>& passing, std::string parent, bool& under_native) {
    under_native = false;
    for (size_t guard = 0; !parent.empty() && guard <= kImportMaxDepth + 1; ++guard) {
      if (!passing.contains(parent)) return parent;
      under_native = true;
      const auto it = parent_of.find(parent);
      parent = it == parent_of.end() ? std::string() : it->second;
    }
    return std::string();
  };
  // A pinned split view inside a folder that is native now waits there, with its two pages, to be made when the folder is first opened (the
  // pages become pins in it, joined into a split view once: import_materializer.cc). It is not listed here as a group of pages: it would
  // show outside the folder it came from.
  std::set<std::string> holds_a_pin;  // splits with a page that will become a pin (one with none is never made, and stays listed)
  for (const auto& value : nodes)
    if (BecomesPin(value.GetDict())) holds_a_pin.insert(*value.GetDict().FindString("parent_id"));
  std::set<std::string> waiting_splits;
  for (const auto& value : nodes) {
    const auto& n = value.GetDict();
    if (*n.FindString("kind") != "split" || *n.FindString("category") != "saved" || n.FindBool("removed").value_or(false) ||
        materialized.contains(*n.FindString("id")) || !holds_a_pin.contains(*n.FindString("id"))) continue;
    bool under_native = false;
    listed_parent_through(materialized, *n.FindString("parent_id"), under_native);
    if (under_native) waiting_splits.insert(*n.FindString("id"));
  }
  std::set<std::string> not_listed = materialized;
  not_listed.insert(waiting_splits.begin(), waiting_splits.end());
  auto listed_parent = [&](std::string parent, bool& under_native) { return listed_parent_through(not_listed, std::move(parent), under_native); };
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto& n = nodes[i].GetDict();
    const auto& category = *n.FindString("category");
    if (n.FindBool("removed").value_or(false) || category == "bookmark" || (category == "today" && !InertTodayPage(n)) ||
        materialized.contains(*n.FindString("id"))) continue;
    // A page that was another device's local file (an earlier import kept it, greyed) is not shown; the item stays in the data.
    if (const auto* url = n.FindString("url"); *n.FindString("kind") == "tab" && url && IsOtherDeviceLocalFile(*url)) continue;
    if (category == "today") {  // a row of its own: the folder or split view it was open in is made of tabs
      if (*n.FindString("space_id") == space) children[""].push_back(i);
      continue;
    }
    bool under_native = false;
    const std::string parent = listed_parent(*n.FindString("parent_id"), under_native);
    // A future pin inside a native folder waits in that folder (its pin is
    // created when the folder is expanded). Anything there that can never
    // become a pin (an inert page) stays listed, moved up to
    // the nearest listed ancestor.
    if (under_native && BecomesPin(n)) continue;
    if (waiting_splits.contains(*n.FindString("id"))) continue;
    // The pages of a split view that is one row are in the row, not rows of their own (so that a page of the next list page never shows alone).
    if (const auto pane = split_rows.panes.find(*n.FindString("id")); pane != split_rows.panes.end() && !not_listed.contains(pane->second)) continue;
    if (*n.FindString("space_id") == space || category == "favorite")
      children[parent].push_back(i);
  }
  // Folders with nothing left to list are not shown.
  std::map<std::string, bool> has_content;
  std::function<bool(size_t, size_t)> shows = [&](size_t index, size_t depth) {
    const auto& n = nodes[index].GetDict();
    if (*n.FindString("kind") == "tab") return true;
    const auto& id = *n.FindString("id");
    if (split_rows.rows.contains(id)) return true;  // a split view is one row
    if (const auto it = has_content.find(id); it != has_content.end()) return it->second;
    bool result = false;
    if (depth <= kImportMaxDepth)
      if (const auto it = children.find(id); it != children.end())
        result = std::ranges::any_of(it->second, [&](size_t child) { return shows(child, depth + 1); });
    has_content[id] = result;
    return result;
  };
  std::vector<ImportedCatalogRow> visible;
  std::function<void(const std::string&, size_t)> walk =
      [&](const std::string& parent, size_t depth) {
        if (depth > kImportMaxDepth) return;
        const auto it = children.find(parent);
        if (it == children.end()) return;
        for (size_t index : it->second) {
          const auto& n = nodes[index].GetDict();
          if (!shows(index, depth)) continue;
          visible.push_back({index, depth});
          // A split view is one row; what else sat under it (a page of a split of more than two that stays a pin) follows it, level with it.
          if (split_rows.rows.contains(*n.FindString("id")))
            walk(*n.FindString("id"), depth);
          else if (*n.FindString("kind") != "tab" &&
              !n.FindBool("collapsed").value_or(false))
            walk(*n.FindString("id"), depth + 1);
        }
      };
  walk("", 0);
  out.total = visible.size();
  if (visible.empty()) return out;
  out.page = std::min(requested_page, (visible.size() - 1) / kImportedCatalogPageSize);
  const size_t begin = out.page * kImportedCatalogPageSize;
  const size_t end = std::min(begin + kImportedCatalogPageSize, visible.size());
  out.rows.assign(visible.begin() + begin, visible.begin() + end);
  return out;
}
namespace {
base::DictValue* Find(base::DictValue& library,const std::string& id) {
  if(auto* nodes=library.FindList("nodes")) for(auto& value:*nodes) {
    auto& node=value.GetDict();
    if(*node.FindString("id")==id) return &node;
  }
  return nullptr;
}
void Revised(base::DictValue& node) {
  const int previous=node.FindInt("revision").value_or(0);
  node.Set("revision",previous==std::numeric_limits<int>::max()?previous:previous+1);
  node.Set("modified_after_import",true);
}
}
bool UpdateImportedTab(base::DictValue& library,const std::string& id,bool pinned,
    const std::string& saved_url,const std::string& title,const std::string& emoji,
    const std::string& space,const std::string& folder,const base::DictValue& registry) {
  if(library.empty() || !IsValidImportedLibrary(library) || !IsValidWorkspaceRegistry(registry) ||
      !HasSpaceID(registry,space)) return false;
  auto draft=library.Clone(); auto* node=Find(draft,id);
  if(!node || *node->FindString("kind")!="tab" || *node->FindString("category")=="bookmark" ||
      (node->FindBool("removed").value_or(false) && !pinned)) return false;
  auto before=node->Clone();
  // Keep source metadata on the existing Space records when adding native
  // Spaces created after import. Display names never determine identity.
  auto* spaces=draft.FindList("spaces");
  for(const auto& current:*registry.FindList("spaces")) {
    bool found=false;
    for(auto& existing:*spaces) if(*existing.GetDict().FindString("id")==*current.GetDict().FindString("id")) {
      existing.GetDict().Set("name",*current.GetDict().FindString("name"));found=true;break;
    }
    if(!found) spaces->Append(current.Clone());
  }
  node->Set("space_id",space);
  std::string parent;
  if(pinned && !folder.empty()) if(const auto* f=Find(draft,folder))
    if(*f->FindString("kind")=="folder" && *f->FindString("space_id")==space) parent=folder;
  // Preserve a saved split parent while its panes remain pinned. Moving to a
  // folder/Space explicitly detaches that occurrence from the old layout.
  const auto old_parent=*node->FindString("parent_id");
  const auto* split=Find(draft,old_parent);
  if(pinned && (folder.empty() || folder==old_parent) && split && *split->FindString("kind")=="split" &&
      *split->FindString("space_id")==space) parent=old_parent;
  node->Set("parent_id",parent);
  const auto category=*node->FindString("category");
  const std::string next=pinned ? (category=="favorite"?"favorite":"saved") : "today";
  // What the import brought the page as, kept from the first time it changes.
  if(next!=category && !node->FindString("imported_category")) node->Set("imported_category",category);
  node->Set("category",next);
  node->Set("removed",false);
  if(!saved_url.empty()) {
    const GURL url(saved_url);
    if(url.is_valid() && url.SchemeIsHTTPOrHTTPS() && !url.has_username() && !url.has_password()) {
      if(!node->FindString("imported_url")) node->Set("imported_url",*node->FindString("url"));
      node->Set("url",saved_url);node->Set("openable",true);
    }
  }
  node->Set("title",title.empty()?*node->FindString("title"):title);
  node->Set("emoji",emoji);
  if(*node==before && draft==library) return false;
  Revised(*node);
  if(!IsValidImportedLibrary(draft)) return false;
  library=std::move(draft);return true;
}
bool RemoveImportedNode(base::DictValue& library,const std::string& id) {
  if(library.empty() || !IsValidImportedLibrary(library)) return false;
  auto draft=library.Clone();const auto* initial=Find(draft,id);
  if(!initial || initial->FindBool("removed").value_or(false)) return false;
  std::map<std::string,std::vector<std::string>> children;
  for(const auto& value:*draft.FindList("nodes")) children[*value.GetDict().FindString("parent_id")].push_back(*value.GetDict().FindString("id"));
  std::set<std::string> removed;std::vector<std::string> pending{id};
  while(!pending.empty()) {
    auto current=std::move(pending.back());pending.pop_back();
    if(!removed.insert(current).second) continue;
    if(const auto it=children.find(current);it!=children.end()) pending.insert(pending.end(),it->second.begin(),it->second.end());
  }
  return TombstoneImportedNodes(library,removed);
}
bool TombstoneImportedNodes(base::DictValue& library,const std::set<std::string>& ids) {
  if(library.empty() || !IsValidImportedLibrary(library)) return false;
  bool changed=false;
  for(auto& value:*library.FindList("nodes")) {
    auto& n=value.GetDict();
    if(ids.contains(*n.FindString("id")) && !n.FindBool("removed").value_or(false)) {
      n.Set("removed",true);Revised(n);changed=true;
    }
  }
  return changed;
}
bool RetireImportedSpaceNodes(base::DictValue& library,std::string_view space,const std::set<std::string>& keep) {
  if(library.empty() || !IsValidImportedLibrary(library)) return false;
  std::set<std::string> retire,reported;
  if(const auto* issues=library.FindList("issues"))
    for(const auto& value:*issues)
      if(const auto* issue=value.GetIfDict(); issue && issue->FindString("reason") && *issue->FindString("reason")=="oversized-field-not-imported" && issue->FindString("source_key"))
        reported.insert(*issue->FindString("source_key"));
  std::vector<std::string> too_long;
  for(const auto& value:*library.FindList("nodes")) {
    const auto& n=value.GetDict();
    if(*n.FindString("space_id")!=space) continue;
    const std::string id=*n.FindString("id");
    // An inert page (the import keeps it unopenable: a file: page, a browser page, one with a sign-in in its address) is never a page the Archive
    // takes (UnopenedImportedPages skips it), so it is not retired as if it had been: it stays with the import, which reported it as inert.
    const bool inert_saved_page=*n.FindString("kind")=="tab" && *n.FindString("category")!="bookmark" && !n.FindBool("removed").value_or(false) &&
        !n.FindBool("materialized").value_or(false) && !n.FindBool("openable").value_or(false) && !IsBlankImportedPage(n.FindString("url") ? *n.FindString("url") : std::string());
    if(!keep.contains(id) && !inert_saved_page) { retire.insert(id); continue; }
    if(!keep.contains(id)) continue;
    const auto* url=n.FindString("url");
    const std::string key=*n.FindString("source_key");
    if(url && url->size()>kMaxPageURLBytes && !reported.contains(key)) { reported.insert(key); too_long.push_back(key); }
  }
  bool changed=TombstoneImportedNodes(library,retire);
  if(!too_long.empty()) {
    auto* issues=library.FindList("issues");
    if(!issues) { library.Set("issues",base::ListValue()); issues=library.FindList("issues"); }
    for(const std::string& key:too_long) {
      base::DictValue issue;issue.Set("source_key",key);issue.Set("reason","oversized-field-not-imported");
      if(issues->size()<4096) { issues->Append(std::move(issue));changed=true; }
    }
  }
  return changed;
}
namespace {
// The pages of Space `from` an export would move: a page (not a bookmark or a folder), not removed, not made natively.
bool IsMovableImportedPage(const base::DictValue& n,std::string_view from) {
  return *n.FindString("space_id")==from && *n.FindString("kind")=="tab" && *n.FindString("category")!="bookmark" &&
      !n.FindBool("removed").value_or(false) && !n.FindBool("materialized").value_or(false);
}
}
bool MoveImportedPagesToSpace(base::DictValue& library,std::string_view from,const std::string& to,const base::DictValue& registry) {
  if(library.empty() || !IsValidImportedLibrary(library) || from==to || !HasSpaceID(registry,to)) return false;
  auto draft=library.Clone();
  // The library learns the receiving Space (a Space made after the import), as UpdateImportedTab does.
  auto* spaces=draft.FindList("spaces");
  for(const auto& current:*registry.FindList("spaces")) {
    bool found=false;
    for(auto& existing:*spaces) if(*existing.GetDict().FindString("id")==*current.GetDict().FindString("id")) {
      existing.GetDict().Set("name",*current.GetDict().FindString("name"));found=true;break;
    }
    if(!found) spaces->Append(current.Clone());
  }
  bool moved=false;
  for(auto& value:*draft.FindList("nodes")) {
    auto& n=value.GetDict();
    if(!IsMovableImportedPage(n,from)) continue;
    // At the top of the receiving Space's list: the folders it sat in belong to the Space that leaves. The person's own change: a re-import keeps it.
    n.Set("space_id",std::string(to));n.Set("parent_id",std::string());
    Revised(n);moved=true;
  }
  if(!moved || !IsValidImportedLibrary(draft)) return false;
  library=std::move(draft);return true;
}
bool RetireExportedSpaceNodes(base::DictValue& library,std::string_view from,const std::string& to,const base::DictValue& registry) {
  // Nothing leaves when there is no Space to go into (the same Space, or one the registry does not hold): nothing is moved, so nothing is retired.
  if(library.empty() || !IsValidImportedLibrary(library) || from==to || !HasSpaceID(registry,to)) return false;
  // Pages never opened (a Today page, an inert page) join the Space the export goes into before the Space's records are retired. What the export could not move (a
  // library that cannot take one more Space, say) stays with the import: what it did not move, archive or keep is not retired.
  std::set<std::string> movable;
  for(const auto& value:*library.FindList("nodes"))
    if(IsMovableImportedPage(value.GetDict(),from)) movable.insert(*value.GetDict().FindString("id"));
  const bool moved=MoveImportedPagesToSpace(library,from,to,registry);
  return RetireImportedSpaceNodes(library,from,moved ? std::set<std::string>() : movable) || moved;
}
ImportedMove MoveImportedSpaceNodes(base::DictValue& library,std::string_view from,const std::string& to,const base::DictValue& registry) {
  if(library.empty() || !IsValidImportedLibrary(library) || from==to || !HasSpaceID(registry,to)) return ImportedMove::kInvalid;
  auto draft=library.Clone();
  // The library learns the receiving Space (a Space made after the import), as UpdateImportedTab does.
  auto* spaces=draft.FindList("spaces");
  for(const auto& current:*registry.FindList("spaces")) {
    bool found=false;
    for(auto& existing:*spaces) if(*existing.GetDict().FindString("id")==*current.GetDict().FindString("id")) {
      existing.GetDict().Set("name",*current.GetDict().FindString("name"));found=true;break;
    }
    if(!found) spaces->Append(current.Clone());
  }
  auto* nodes=draft.FindList("nodes");
  std::map<std::string,base::DictValue*> by_id;
  for(auto& value:*nodes) by_id.emplace(*value.GetDict().FindString("id"),&value.GetDict());
  // What follows the Space: every page not made native (and not a bookmark), with the folders and split views it sits in, up to the top.
  std::set<std::string> moving;
  for(auto& value:*nodes) {
    const auto& n=value.GetDict();
    if(!IsMovableImportedPage(n,from)) continue;
    moving.insert(*n.FindString("id"));
    std::string parent=*n.FindString("parent_id");
    for(size_t guard=0;!parent.empty() && guard<=kImportMaxDepth+1;++guard) {
      const auto it=by_id.find(parent);
      if(it==by_id.end()) break;
      const auto& holder=*it->second;
      if(*holder.FindString("space_id")!=from || holder.FindBool("removed").value_or(false) || holder.FindBool("materialized").value_or(false) ||
         (*holder.FindString("kind")!="folder" && *holder.FindString("kind")!="split")) break;
      if(!moving.insert(parent).second) break;
      parent=*holder.FindString("parent_id");
    }
  }
  // A record already retired (the person removed the page) that hangs under a folder or split view that moves goes to the receiving Space with it, and so does everything retired under it, to any depth
  // (a removed subfolder with a removed page in it): a record under a parent of another Space is no valid library, and the whole move would be refused every time.
  std::set<std::string> retired_moving;
  for(bool grew=true;grew;) {
    grew=false;
    for(const auto& value:*nodes) {
      const auto& n=value.GetDict();
      if(*n.FindString("space_id")!=from || !n.FindBool("removed").value_or(false)) continue;
      const std::string& parent=*n.FindString("parent_id");
      if((moving.contains(parent) || retired_moving.contains(parent)) && retired_moving.insert(*n.FindString("id")).second) grew=true;
    }
  }
  bool changed=false;
  for(auto& value:*nodes) {
    auto& n=value.GetDict();
    if(*n.FindString("space_id")!=from) continue;
    if(n.FindBool("removed").value_or(false)) {
      if(retired_moving.contains(*n.FindString("id"))) { n.Set("space_id",std::string(to));changed=true; }
      continue;
    }
    const std::string id=*n.FindString("id");
    if(!moving.contains(id)) {
      // Made native (its pin, its folder) or a bookmark: the Space's record of it goes with the Space.
      // (At the top of its list, so that no record of the Space stays under a parent that has moved on to another Space.)
      n.Set("removed",true);n.Set("parent_id",std::string());Revised(n);changed=true;
      continue;
    }
    // It keeps its place under a parent that moves too (its folder, its split view); under one that does not, it is at the top of the receiving
    // Space's list. The person's own change: a re-import keeps it.
    n.Set("space_id",std::string(to));
    if(!moving.contains(*n.FindString("parent_id"))) n.Set("parent_id",std::string());
    Revised(n);changed=true;
  }
  if(!changed) return ImportedMove::kNothingToMove;
  if(!IsValidImportedLibrary(draft)) return ImportedMove::kInvalid;
  library=std::move(draft);return ImportedMove::kMoved;
}
bool RenameImportedNode(base::DictValue& library,const std::string& id,const std::string& title) {
  if(library.empty() || !IsValidImportedLibrary(library) || !NormalizeSpaceName(base::UTF8ToUTF16(title))) return false;
  auto draft=library.Clone();auto* node=Find(draft,id);
  if(!node || node->FindBool("removed").value_or(false)) return false;
  node->Set("title",title);
  const auto* kind=node->FindString("kind");
  if(kind && *kind=="tab") node->Set("custom_name",title);
  Revised(*node);library=std::move(draft);return true;
}
bool IsImportTitleName(const base::DictValue& library,const std::string& id,const std::string& name) {
  const auto* nodes=library.FindList("nodes");
  if(!nodes || id.empty() || name.empty()) return false;
  // Read without checking the whole library: this runs for each restored tab.
  const auto is=[](const base::DictValue& node,std::string_view key,const std::string& value) {
    const auto* found=node.FindString(key);
    return found && *found==value;
  };
  for(const auto& value:*nodes) {
    const auto* node=value.GetIfDict();
    if(!node || !is(*node,"id",id)) continue;
    return is(*node,"kind","tab") && is(*node,"category","today") && is(*node,"title",name) &&
        !is(*node,"custom_name",name);
  }
  return false;
}
namespace {
using SplitChildren = std::vector<const base::DictValue*>;

// A split's layout from its live children: two openable pages, side by side or
// stacked, as Arc saved them. Arc's weights and focus name the source's items, which are the children's source keys, so they are read for the two pages
// that are left: a split of three whose first page is not imported (another device's file) keeps the other two pages' weights, scaled to share the
// width, and the focus when it is one of them.
std::optional<ImportedSplitState> SplitLayout(const base::DictValue& split, const SplitChildren& children) {
  if(children.size()!=2) return std::nullopt;
  ImportedSplitState result;
  for(const auto* n:children) {
    if(*n->FindString("kind")!="tab" || !n->FindBool("openable").value_or(false)) return std::nullopt;
    result.tabs.push_back(*n->FindString("id"));
  }
  const auto source_key=[](const base::DictValue* n) {
    const auto* key=n->FindString("source_key");
    return key ? *key : std::string();
  };
  if(const auto* layout=split.FindDict("layout")) {
    if(const auto* orientation=layout->FindString("layoutOrientation")) result.stacked=*orientation=="vertical";
    if(const auto ratio=layout->FindDouble("ratio")) result.ratio=*ratio;
    else if(const auto* factors=layout->FindList("itemWidthFactors")) {
      std::map<std::string,double> widths;
      if(factors->size()%2!=0 || factors->size()>8) return std::nullopt;
      for(size_t i=0;i<factors->size();i+=2) {
        const auto* key=(*factors)[i].GetIfString();const auto width=(*factors)[i+1].GetIfDouble();
        if(!key || !width || !std::isfinite(*width) || *width<=0 || !widths.emplace(*key,*width).second) return std::nullopt;
      }
      const auto first=widths.find(source_key(children[0])),second=widths.find(source_key(children[1]));
      if(first!=widths.end() && second!=widths.end()) {
        result.ratio=first->second/(first->second+second->second);
      } else {
        // The weights of a split whose children carry no source keys: in the order of the source's children.
        if(factors->size()!=4) return std::nullopt;
        const auto* order=split.FindList("source_children");
        if(!order || order->size()!=2 || !(*order)[0].is_string() || !(*order)[1].is_string()) return std::nullopt;
        const auto before=widths.find((*order)[0].GetString()),after=widths.find((*order)[1].GetString());
        if(before==widths.end() || after==widths.end()) return std::nullopt;
        result.ratio=before->second/(before->second+after->second);
      }
    }
    if(const auto* focus=layout->FindString("focusItemID")) {
      for(size_t i=0;i<children.size();++i)
        if(source_key(children[i])==*focus) result.focused=result.tabs[i];
      // By position only in a split that is all here: with a page left out, a position in the source is not a position among the pages left.
      const auto* order=split.FindList("source_children");
      if(result.focused.empty() && order && order->size()==children.size()) for(size_t i=0;i<order->size() && i<result.tabs.size();++i)
        if((*order)[i].is_string() && (*order)[i].GetString()==*focus) result.focused=result.tabs[i];
    }
  }
  if(!std::isfinite(result.ratio) || result.ratio<=0 || result.ratio>=1) return std::nullopt;
  if(result.focused.empty()) result.focused=result.tabs.front();
  return result;
}

// A node a split view counts as one of its children: not removed, and not a page that is another device's local file (such a page is not listed, so it
// is not a pane of a split row, and it does not count towards the two pages a split view needs).
bool IsLiveSplitChild(const base::DictValue& n) {
  if(n.FindBool("removed").value_or(false)) return false;
  const auto* url=n.FindString("url");
  return !(*n.FindString("kind")=="tab" && url && IsOtherDeviceLocalFile(*url));
}

// A pinned split's layout, falling back to side by side at half. A split of two openable pages is one split view. A split of more pages (Arc keeps up to four)
// is a split view of its first two openable pages, in the source's order: Chromium makes only two-pane split views, and the others stay ordinary pins beside it
// (owner decision 2026-12-13). Fewer than two openable pages is no split view (the split becomes a folder of what opens).
std::optional<ImportedSplitState> PinnedLayout(const base::DictValue& split, const SplitChildren& children) {
  if(auto state=SplitLayout(split,children)) return state;
  ImportedSplitState fallback;
  for(const auto* n:children) {
    if(*n->FindString("kind")!="tab" || !n->FindBool("openable").value_or(false)) continue;
    fallback.tabs.push_back(*n->FindString("id"));
    if(fallback.tabs.size()==2) break;
  }
  if(fallback.tabs.size()!=2) return std::nullopt;
  fallback.focused=fallback.tabs.front();
  return fallback;
}

// Every live split of a valid library with its live children, in one pass.
std::vector<std::pair<const base::DictValue*, SplitChildren>> LiveSplits(const base::DictValue& library) {
  std::map<std::string, SplitChildren> children;
  for(const auto& value:*library.FindList("nodes")) {
    const auto& n=value.GetDict();
    if(IsLiveSplitChild(n)) children[*n.FindString("parent_id")].push_back(&n);
  }
  std::vector<std::pair<const base::DictValue*, SplitChildren>> splits;
  for(const auto& value:*library.FindList("nodes")) {
    const auto& n=value.GetDict();
    if(n.FindBool("removed").value_or(false) || *n.FindString("kind")!="split") continue;
    const auto found=children.find(*n.FindString("id"));
    splits.emplace_back(&n,found==children.end()?SplitChildren():found->second);
  }
  return splits;
}

// ImportedPinnedSplits of a library already checked.
std::map<std::string, ImportedSplitState> PinnedSplitsOf(const base::DictValue& library) {
  std::map<std::string, ImportedSplitState> out;
  for(const auto& [split,children]:LiveSplits(library)) {
    if(*split->FindString("category")!="saved") continue;
    if(auto state=PinnedLayout(*split,children)) out.emplace(*split->FindString("id"),std::move(*state));
  }
  return out;
}

// A split view as the Imported pages list shows it, as one row: a saved one that stays a split view natively (PinnedLayout) shows its two panes (the others of a larger one are
// pins, rows of their own); any other (a Today split, a saved one that is a folder of what opens) shows its two to four pages, whatever their layout.
std::optional<ImportedSplitPages> SplitRowOf(const base::DictValue& split, const SplitChildren& children) {
  ImportedSplitPages out;
  if(*split.FindString("category")=="saved") {
    if(const auto pair=PinnedLayout(split,children)) {
      out.tabs=pair->tabs;out.openable.assign(pair->tabs.size(),true);
      out.ratio=pair->ratio;out.stacked=pair->stacked;out.focused=pair->focused;
      return out;
    }
  }
  for(const auto* n:children) {
    if(*n->FindString("kind")!="tab") continue;
    out.tabs.push_back(*n->FindString("id"));
    out.openable.push_back(n->FindBool("openable").value_or(false));
  }
  if(out.tabs.size()<2 || out.tabs.size()>4) return std::nullopt;
  out.focused=out.tabs.front();
  // Two openable pages carry Arc's layout, when it can be read.
  if(const auto layout=SplitLayout(split,children)) {
    out.ratio=layout->ratio;out.stacked=layout->stacked;out.focused=layout->focused;
  }
  return out;
}

SplitRows SplitRowsOf(const base::DictValue& library) {
  SplitRows out;
  for(const auto& [split,children]:LiveSplits(library))
    if(auto row=SplitRowOf(*split,children)) {
      for(const std::string& pane:row->tabs) out.panes.emplace(pane,*split->FindString("id"));
      out.rows.emplace(*split->FindString("id"),std::move(*row));
    }
  return out;
}
}  // namespace

bool RemoveImportedRow(base::DictValue& library,const std::string& id) {
  if(library.empty() || !IsValidImportedLibrary(library)) return false;
  const auto pinned=PinnedSplitsOf(library);
  const auto found=pinned.find(id);
  if(found==pinned.end()) return RemoveImportedNode(library,id);
  std::set<std::string> removed(found->second.tabs.begin(),found->second.tabs.end());
  removed.insert(id);
  return ApplyRemovedRow(library,id,removed);
}

std::set<std::string> RemovedImportedIds(const base::DictValue& library) {
  std::set<std::string> out;
  if(library.empty() || !IsValidImportedLibrary(library)) return out;
  for(const auto& n:*library.FindList("nodes")) if(n.GetDict().FindBool("removed").value_or(false)) out.insert(*n.GetDict().FindString("id"));
  return out;
}

std::set<std::string> WaitingImportedPins(const base::DictValue& library) {
  std::set<std::string> out;
  if(library.empty() || !IsValidImportedLibrary(library)) return out;
  for(const auto& n:*library.FindList("nodes"))
    if(BecomesPin(n.GetDict()) && !n.GetDict().FindBool("materialized").value_or(false)) out.insert(*n.GetDict().FindString("id"));
  return out;
}
std::set<std::string> ImportedPinsGoneBetween(const base::DictValue& before,const base::DictValue& after) {
  std::set<std::string> out=WaitingImportedPins(before);
  if(out.empty() || after.empty() || !IsValidImportedLibrary(after)) return out;  // (an `after` that is not a library holds nothing)
  for(const auto& n:*after.FindList("nodes")) {
    const auto& node=n.GetDict();
    // Still there, or made into a pin of the browser: not deleted. Only a record that says "removed" (and was not made) counts.
    if(!node.FindBool("removed").value_or(false) || node.FindBool("materialized").value_or(false)) out.erase(*node.FindString("id"));
  }
  return out;
}

bool ApplyRemovedRow(base::DictValue& library,const std::string& id,const std::set<std::string>& removed) {
  if(library.empty() || !IsValidImportedLibrary(library)) return false;
  auto draft=library.Clone();
  std::string parent;
  for(const auto& value:*draft.FindList("nodes"))
    if(*value.GetDict().FindString("id")==id) parent=*value.GetDict().FindString("parent_id");
  // The pages the row did not show stay, in their folder (under the split's parent), at the place the split had.
  for(auto& value:*draft.FindList("nodes")) {
    auto& n=value.GetDict();
    if(*n.FindString("parent_id")!=id || n.FindBool("removed").value_or(false) || removed.contains(*n.FindString("id"))) continue;
    n.Set("parent_id",parent);Revised(n);
  }
  TombstoneImportedNodes(draft,removed);
  if(draft==library || !IsValidImportedLibrary(draft)) return false;
  library=std::move(draft);return true;
}

std::optional<ImportedSplitState> ResolveImportedSplit(const base::DictValue& library,const std::string& id) {
  if(library.empty() || !IsValidImportedLibrary(library)) return std::nullopt;
  const base::DictValue* split=nullptr;
  SplitChildren children;
  for(const auto& value:*library.FindList("nodes")) {
    const auto& n=value.GetDict();if(n.FindBool("removed").value_or(false)) continue;
    if(*n.FindString("id")==id && *n.FindString("kind")=="split") split=&n;
    if(*n.FindString("parent_id")==id && IsLiveSplitChild(n)) children.push_back(&n);
  }
  if(!split) return std::nullopt;
  return SplitLayout(*split,children);
}

std::optional<ImportedSplitPages> ImportedSplitPagesOf(const base::DictValue& library, const std::string& id) {
  if(library.empty() || !IsValidImportedLibrary(library)) return std::nullopt;
  const base::DictValue* split=nullptr;
  SplitChildren children;
  for(const auto& value:*library.FindList("nodes")) {
    const auto& n=value.GetDict();if(n.FindBool("removed").value_or(false)) continue;
    if(*n.FindString("id")==id && *n.FindString("kind")=="split") split=&n;
    if(*n.FindString("parent_id")==id && IsLiveSplitChild(n)) children.push_back(&n);
  }
  if(!split) return std::nullopt;
  return SplitRowOf(*split,children);
}

std::map<std::string, ImportedSplitPages> ImportedSplitRows(const base::DictValue& library) {
  if(library.empty() || !IsValidImportedLibrary(library)) return {};
  return SplitRowsOf(library).rows;
}

std::map<std::string, ImportedSplitState> ResolveImportedSplits(const base::DictValue& library) {
  std::map<std::string, ImportedSplitState> out;
  if(library.empty() || !IsValidImportedLibrary(library)) return out;
  for(const auto& [split,children]:LiveSplits(library))
    if(auto state=SplitLayout(*split,children)) out.emplace(*split->FindString("id"),std::move(*state));
  return out;
}

std::map<std::string, ImportedSplitState> ImportedPinnedSplits(const base::DictValue& library) {
  if(library.empty() || !IsValidImportedLibrary(library)) return {};
  return PinnedSplitsOf(library);
}

namespace {
std::string NodeText(const base::DictValue& d, std::string_view key) {
  const auto* s = d.FindString(key); return s ? *s : std::string();
}
bool IsColor(const std::string& value) {
  return value.size() == 7 && value[0] == '#' &&
         std::all_of(value.begin() + 1, value.end(), [](char c) { return base::IsHexDigit(c); });
}
}  // namespace

ImportedOrganization BuildImportedOrganization(const base::DictValue& library) {
  ImportedOrganization out;
  if (library.empty() || !IsValidImportedLibrary(library)) return out;
  base::ListValue spaces;
  for (const auto& value : *library.FindList("spaces")) {
    const auto& source = value.GetDict();
    base::DictValue space;
    space.Set("id", NodeText(source, "id"));
    const auto name = NormalizeSpaceName(base::UTF8ToUTF16(NodeText(source, "name")));
    space.Set("name", name ? base::UTF16ToUTF8(*name) : "Imported Space");
    const auto icon = NodeText(source, "icon");
    if (base::IsStringUTF8(icon) && IsSpaceIcon(base::UTF8ToUTF16(icon))) {
      space.Set("icon", icon);
      if (out.profile_icon.empty()) out.profile_icon = icon;
    }
    for (const char* key : {"color", "color2"}) {
      const auto color = NodeText(source, key);
      if (IsColor(color)) space.Set(key, color);
    }
    // A Space's own look (a Crescent export's, or the one an Arc Space's background makes), kept only as a valid look.
    if (const auto* look = source.FindDict("look")) {
      base::DictValue stored = look->Clone();
      // From an older export or from Arc (the parser marks it with its version; a library kept by an earlier version of Crescent says only true).
      const int version = source.FindInt(kImportOldDefaultsKey).value_or(source.FindBool(kImportOldDefaultsKey).value_or(false) ? 0 : kThemeDefaultsVersion);
      if (const auto* id = stored.FindString("theme")) MigrateStoredLook(version, std::string(*id), stored);
      base::DictValue holder;
      holder.Set("look", std::move(stored));
      if (const auto settings = SpaceLookSettings(holder, AppearanceMode::kSpectrum))
        space.Set("look", SpaceLookDict(*settings));
    }
    if (out.profile_color.empty() && IsColor(NodeText(source, "color")))
      out.profile_color = NodeText(source, "color");
    spaces.Append(std::move(space));
    if (spaces.size() >= kMaxSpaces) break;
  }
  out.registry.Set("version", 1);
  out.registry.Set("spaces", std::move(spaces));
  if (!IsValidWorkspaceRegistry(out.registry)) { out.registry.clear(); return out; }

  // Folders: keep folder/split nodes within depth and count limits; a node
  // that cannot be kept hands its children to its nearest kept ancestor.
  std::map<std::string, const base::DictValue*> nodes;
  for (const auto& value : *library.FindList("nodes")) nodes.emplace(NodeText(value.GetDict(), "id"), &value.GetDict());
  std::map<std::string, size_t> depth;
  // Only folders that will hold pins become native folders: an ancestor of a
  // saved tab that becomes a pin. Favorites are not foldered, and folders or
  // splits of Today tabs stay in the imported list. A Crescent export's
  // sidebar folders ("keep") come across even when empty.
  std::set<std::string> holds_pins;
    for (const auto& [id, node] : nodes) {
    const bool keep = node->FindBool("keep").value_or(false) && NodeText(*node, "kind") == "folder";
    if (!keep && (!BecomesPin(*node) || NodeText(*node, "category") != "saved")) continue;
    std::string current = keep ? id : NodeText(*node, "parent_id");
    for (size_t guard = 0; !current.empty() && guard <= kImportMaxDepth + 1; ++guard) {
      if (!holds_pins.insert(current).second) break;
      const auto it = nodes.find(current);
      if (it == nodes.end()) break;
      current = NodeText(*it->second, "parent_id");
    }
  }
  base::ListValue folders;
  std::function<std::string(const std::string&)> folder_of = [&](const std::string& id) -> std::string {
    // Nearest kept folder at or above `id`.
    std::string current = id;
    for (size_t guard = 0; !current.empty() && guard <= kImportMaxDepth + 1; ++guard) {
      if (depth.contains(current)) return current;
      auto it = nodes.find(current);
      if (it == nodes.end()) return {};
      current = NodeText(*it->second, "parent_id");
    }
    return {};
  };
  std::set<std::string> second_panes;
  const auto splits = PinnedSplitsOf(library);
  for (const auto& value : *library.FindList("nodes")) {
    const auto id = NodeText(value.GetDict(), "id");
    if (const auto split = splits.find(id); split != splits.end()) {
      out.pinned_splits.push_back(id);
      second_panes.insert(split->second.tabs.begin() + 1, split->second.tabs.end());
    }
  }
  const std::set<std::string> pinned_splits(out.pinned_splits.begin(), out.pinned_splits.end());
  for (const auto& value : *library.FindList("nodes")) {
    const auto& node = value.GetDict();
    const auto kind = NodeText(node, "kind");
    if ((kind != "folder" && kind != "split") || node.FindBool("removed").value_or(false)) continue;
    const auto id = NodeText(node, "id");
    if (!holds_pins.contains(id) || pinned_splits.contains(id)) continue;
    const auto parent = folder_of(NodeText(node, "parent_id"));
    const size_t level = parent.empty() ? 1 : depth[parent] + 1;
    if (level > kMaxSidebarFolderDepth || folders.size() >= kMaxSidebarFolders) continue;
    auto name = NormalizeSpaceName(base::UTF8ToUTF16(NodeText(node, "title")));
    if (!name) name = kind == "split" ? u"Split view" : u"Folder";
    base::DictValue folder;
    folder.Set("id", id);
    folder.Set("name", base::UTF16ToUTF8(*name));
    folder.Set("space_id", NodeText(node, "space_id"));
    folder.Set("parent_id", parent);
    // Pins in a collapsed folder wait until it opens; a Crescent export's
    // folder keeps the state it had.
    folder.Set("collapsed", !node.FindBool("keep").value_or(false) || node.FindBool("collapsed").value_or(true));
    folders.Append(std::move(folder));
    depth[id] = level;
  }
  // Arc interleaves folders and pins; each folder keeps its place among its
  // list's pins (sidebar_outline.h). Nodes are in source order, depth first,
  // so a list's items appear in the order Arc shows them.
  {
    std::map<std::pair<std::string, std::string>, std::vector<SourceItem>> lists;
    for (const auto& value : *library.FindList("nodes")) {
      const auto& node = value.GetDict();
      const auto id = NodeText(node, "id");
      if (depth.contains(id)) {
        lists[{NodeText(node, "space_id"), folder_of(NodeText(node, "parent_id"))}].push_back({id, true});
      } else if (BecomesPin(node) && NodeText(node, "category") == "saved" && !second_panes.contains(id)) {
        // A split view is one row: its first pane stands for it.
        lists[{NodeText(node, "space_id"), folder_of(NodeText(node, "parent_id"))}].push_back({id, false});
      }
    }
    std::map<std::string, OutlinePlacement> placements;
    for (const auto& [list, items] : lists) placements.merge(PlacementsForOrder(items));
    for (auto& value : folders) {
      auto& folder = value.GetDict();
      if (const auto it = placements.find(NodeText(folder, "id")); it != placements.end())
        WriteOutlinePlacement(folder, it->second);
    }
  }
  if (!folders.empty()) {
    out.folders.Set("version", 1);
    out.folders.Set("folders", std::move(folders));
    if (!IsValidSidebarFolders(out.folders, out.registry)) {
      out.folders.clear();
      depth.clear();
    }
  }
  for (const auto& [id, node] : nodes) {
    if (NodeText(*node, "kind") != "tab") continue;
    const auto folder = folder_of(NodeText(*node, "parent_id"));
    if (!folder.empty()) out.tab_folder[id] = folder;
  }
  return out;
}

std::vector<ImportedPin> PendingImportedPins(const base::DictValue& library,
                                             const std::map<std::string, std::string>& tab_folder,
                                             const std::set<std::string>& live_ids) {
  std::vector<ImportedPin> favorites, pins;
  if (library.empty() || !IsValidImportedLibrary(library)) return pins;
    for (const auto& value : *library.FindList("nodes")) {
    const auto& node = value.GetDict();
    const auto category = NodeText(node, "category");
    if (!BecomesPin(node) || node.FindBool("materialized").value_or(false)) continue;
    ImportedPin pin;
    pin.id = NodeText(node, "id");
    if (live_ids.contains(pin.id)) continue;
    pin.space_id = NodeText(node, "space_id");
    pin.url = NodeText(node, "url");
    pin.title = NodeText(node, "title");
    pin.custom_name = NodeText(node, "custom_name");
    if (const auto emoji = NodeText(node, "emoji");
        base::IsStringUTF8(emoji) && IsSpaceIcon(base::UTF8ToUTF16(emoji)))
      pin.emoji = emoji;
    pin.favorite = category == "favorite";
    if (!pin.favorite)
      if (auto it = tab_folder.find(pin.id); it != tab_folder.end()) pin.folder_id = it->second;
    (pin.favorite ? favorites : pins).push_back(std::move(pin));
  }
  favorites.insert(favorites.end(), std::make_move_iterator(pins.begin()), std::make_move_iterator(pins.end()));
  return favorites;
}

std::vector<ImportedPin> PendingImportedToday(const base::DictValue& library, const std::set<std::string>& live_ids) {
  std::vector<ImportedPin> tabs;
  if (library.empty() || !IsValidImportedLibrary(library)) return tabs;
  for (const auto& value : *library.FindList("nodes")) {
    const auto& node = value.GetDict();
    if (!BecomesTodayTab(node) || node.FindBool("materialized").value_or(false)) continue;
    ImportedPin tab;
    tab.id = NodeText(node, "id");
    if (live_ids.contains(tab.id)) continue;
    tab.space_id = NodeText(node, "space_id");
    tab.url = NodeText(node, "url");
    tab.title = NodeText(node, "title");
    tab.custom_name = NodeText(node, "custom_name");
    tab.today = true;
    tabs.push_back(std::move(tab));
  }
  return tabs;
}

bool ImportedTodayWaiting(const base::DictValue& library, const std::string& space) {
  if (library.empty() || !IsValidImportedLibrary(library)) return false;
  return std::ranges::any_of(*library.FindList("nodes"), [&](const base::Value& value) {
    const auto& node = value.GetDict();
    return BecomesTodayTab(node) && !node.FindBool("materialized").value_or(false) && NodeText(node, "space_id") == space;
  });
}

std::map<std::string, ImportedSplitPages> ImportedTodaySplits(const base::DictValue& library) {
  auto splits = ImportedSplitRows(library);
  if (splits.empty()) return splits;
  std::set<std::string> today;
  for (const auto& value : *library.FindList("nodes"))
    if (NodeText(value.GetDict(), "category") == "today") today.insert(NodeText(value.GetDict(), "id"));
  std::erase_if(splits, [&](const auto& entry) { return !today.contains(entry.first); });
  return splits;
}

bool ImportedPinsWaiting(const base::DictValue& library) {
  if (library.empty() || !IsValidImportedLibrary(library)) return false;
    return std::ranges::any_of(*library.FindList("nodes"), [&](const base::Value& value) {
    return BecomesPin(value.GetDict()) && !value.GetDict().FindBool("materialized").value_or(false);
  });
}

std::map<std::string, std::string> ImportedPinsStillWanted(const base::DictValue& library, const base::DictValue& registry,
                                                           const std::set<std::string>& live_ids) {
  std::map<std::string, std::string> wanted;
  if (library.empty() || !IsValidImportedLibrary(library)) return wanted;
    for (const auto& value : *library.FindList("nodes")) {
    const auto& node = value.GetDict();
    if ((!BecomesPin(node) && !BecomesTodayTab(node)) || node.FindBool("materialized").value_or(false)) continue;
    const std::string id = NodeText(node, "id"), space = NodeText(node, "space_id");
    const bool favorite = NodeText(node, "category") == "favorite";
    if (live_ids.contains(id) || (!favorite && !HasSpaceID(registry, space))) continue;
    wanted.emplace(id, favorite ? std::string() : space);
  }
  return wanted;
}

bool MarkImportedMaterialized(base::DictValue& library, const std::set<std::string>& ids) {
  base::ListValue* nodes = library.empty() || ids.empty() ? nullptr : library.FindList("nodes");
  if (!nodes) return false;  // (a library with no node list is invalid; nothing here to mark)
  bool changed = false;
  for (auto& value : *nodes) {
    if (!value.is_dict()) continue;
    auto& node = value.GetDict();
    if (ids.contains(NodeText(node, "id")) && !node.FindBool("materialized").value_or(false)) {
      node.Set("materialized", true);
      changed = true;
    }
  }
  return changed;
}

std::set<std::string> PendingImportedBookmarks(const base::DictValue& library) {
  std::set<std::string> listed, ids;
  const auto* pending = library.FindList(kPendingBookmarksKey);
  const auto* nodes = library.FindList("nodes");
  if (!pending || !nodes) return ids;
  for (const auto& value : *pending)
    if (value.is_string()) listed.insert(value.GetString());
  for (const auto& value : *nodes) {
    const auto* node = value.GetIfDict();
    if (node && NodeText(*node, "category") == "bookmark" && !node->FindBool("removed").value_or(false) &&
        listed.contains(NodeText(*node, "id")))
      ids.insert(NodeText(*node, "id"));
  }
  return ids;
}

void SetPendingImportedBookmarks(base::DictValue& library, const std::set<std::string>& ids) {
  if (ids.empty()) {
    library.Remove(kPendingBookmarksKey);
    return;
  }
  base::ListValue list;
  for (const auto& id : ids) list.Append(id);
  library.Set(kPendingBookmarksKey, std::move(list));
}

base::DictValue MergeImportedLibrary(const base::DictValue& stored,
                                     const base::DictValue& incoming, size_t* added) {
  *added = 0;
  if (stored.empty() || incoming.empty() || !IsValidImportedLibrary(stored) ||
      !IsValidImportedLibrary(incoming)) {
    return {};
  }
  std::map<std::string, const base::DictValue*> previous;
  for (const auto& value : *stored.FindList("nodes")) previous.emplace(NodeText(value.GetDict(), "id"), &value.GetDict());
  auto merge = [&](bool keep_user_versions) {
    base::DictValue out = incoming.Clone();
    std::set<std::string> present;
    size_t fresh = 0;
    for (auto& value : *out.FindList("nodes")) {
      auto& node = value.GetDict();
      const auto id = NodeText(node, "id");
      present.insert(id);
      const auto it = previous.find(id);
      if (it == previous.end()) {
        ++fresh;
        continue;
      }
      const auto& old = *it->second;
      if (keep_user_versions && (old.FindBool("modified_after_import").value_or(false) ||
                                 old.FindBool("removed").value_or(false))) {
        node = old.Clone();
        continue;
      }
      for (const char* flag : {"materialized", "removed"})
        if (old.FindBool(flag).value_or(false)) node.Set(flag, true);
    }
    if (keep_user_versions) {
      // Kept in stored order so parents precede children as before.
      for (const auto& value : *stored.FindList("nodes"))
        if (!present.contains(NodeText(value.GetDict(), "id"))) out.FindList("nodes")->Append(value.Clone());
      // Spaces only the earlier import had (still referenced by kept items).
      std::set<std::string> spaces;
      for (const auto& value : *out.FindList("spaces")) spaces.insert(NodeText(value.GetDict(), "id"));
      for (const auto& value : *stored.FindList("spaces"))
        if (!spaces.contains(NodeText(value.GetDict(), "id"))) out.FindList("spaces")->Append(value.Clone());
    }
    // Extension receipts progress after import; keep their state.
    if (const auto* old_extensions = stored.FindList("extensions"))
      if (auto* extensions = out.FindList("extensions")) {
        std::map<std::string, const base::DictValue*> receipts;
        for (const auto& value : *old_extensions)
          if (value.is_dict()) receipts.emplace(NodeText(value.GetDict(), "id"), &value.GetDict());
        for (auto& value : *extensions)
          if (value.is_dict())
            if (const auto it = receipts.find(NodeText(value.GetDict(), "id")); it != receipts.end()) {
              const bool blocklisted = value.GetDict().FindBool("blocklisted").value_or(false);
              value.GetDict() = it->second->Clone();
              // A blocklist verdict the source reached since still holds.
              if (blocklisted) {
                value.GetDict().Set("blocklisted", true);
                value.GetDict().Set("disabled", true);
              }
            }
      }
    *added = fresh;
    return out;
  };
  auto out = merge(true);
  if (IsValidImportedLibrary(out)) return out;
  // The user's edits no longer fit the source's new shape (for example a
  // kept item's folder moved Space): take the source's shape.
  out = merge(false);
  if (IsValidImportedLibrary(out)) return out;
  *added = 0;
  return {};
}
}  // namespace crescent
