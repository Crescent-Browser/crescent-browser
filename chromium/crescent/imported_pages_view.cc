// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/tab_appearance.h"
#include "base/trace_event/trace_event.h"
#include "crescent/page_icon.h"
#include "crescent/browser_import.h"
#include "crescent/other_device_file_policy.h"
#include "crescent/imported_state.h"
#include "crescent/split_layout.h"
#include "crescent/split_row_policy.h"
#include "crescent/sidebar_keys.h"
#include "crescent/url_display.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/strings/string_number_conversions.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/constrained_window/constrained_window_views.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/class_property.h"
#include "ui/base/models/dialog_model.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include <cmath>
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/gfx/canvas.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
namespace crescent {
namespace {
DEFINE_UI_CLASS_PROPERTY_KEY(int, kImportedCatalogPage, 0)
void ChangeImportedPage(base::WeakPtr<BrowserWindowInterface> window, int page) {
  if (!window) return;
  auto* view = BrowserView::GetBrowserViewForBrowser(window.get());
  if (!view) return;
  view->SetProperty(kImportedCatalogPage, page);
  RefreshSpaces(window.get(), false);
}
std::string Text(const base::DictValue& d,std::string_view key) {
  const auto* s=d.FindString(key); return s?*s:"";
}
void OpenImported(base::WeakPtr<BrowserWindowInterface> window,std::string id) {
  if(!window || !window->GetProfile()->IsRegularProfile()) return;
  auto* prefs=window->GetProfile()->GetPrefs(); const auto& library=prefs->GetDict(kImportedLibraryPref);
  if(!IsValidImportedLibrary(library)) return;
  const base::DictValue* node=nullptr;
  if(const auto* nodes=library.FindList("nodes")) for(const auto& value:*nodes)
    if(Text(value.GetDict(),"id")==id) { node=&value.GetDict();break; }
  if(!node || node->FindBool("removed").value_or(false) || !node->FindBool("openable").value_or(false) || Text(*node,"kind")!="tab" ||
      !HasSpaceID(prefs->GetDict(kWorkspaceRegistryPref),Text(*node,"space_id"))) return;
  // Clone before navigation: reentrant observers may replace Profile prefs.
  auto record=node->Clone(); auto* model=window->GetTabStripModel();
  std::string folder;
  for(const auto& value:*library.FindList("nodes")) {
    const auto& parent=value.GetDict();
    if(Text(parent,"id")==Text(record,"parent_id") && Text(parent,"kind")=="folder") {folder=Text(parent,"id");break;}
  }
  if(Text(record,"category")=="favorite") record.Set("space_id",ActiveSpace(window.get()));
  SwitchSpace(window.get(),Text(record,"space_id"));
  if(!window) return;
  for(auto* tab:*model) if(TabArchiveIdentity(tab->GetContents())==id) {
    auto target=tab->GetWeakPtr();
    model->ActivateTabAt(model->GetIndexOfTab(tab));
    if(window && target && target->GetBrowserWindowInterface()==window.get()) LoadStashed(target->GetContents());
    return;
  }
  NavigateParams params(window.get(),GURL(Text(record,"url")),ui::PAGE_TRANSITION_AUTO_BOOKMARK);
  params.disposition=WindowOpenDisposition::kNewForegroundTab;
  Navigate(&params);
  if(!window || !params.navigated_or_inserted_contents) return;
  // Compare the returned address against live tabs before dereferencing it;
  // navigation and pin observers can detach or destroy a captured target.
  base::WeakPtr<tabs::TabInterface> target;
  for(auto* candidate:*model) if(candidate->GetContents()==params.navigated_or_inserted_contents.get()) {
    target=candidate->GetWeakPtr();break;
  }
  if(!target || target->GetBrowserWindowInterface()!=window.get()) return;
  const bool pinned=Text(record,"category")!="today" && Text(record,"category")!="bookmark";
  if(pinned) model->SetTabPinned(model->GetIndexOfTab(target.get()),true);
  if(!window || !target || target->GetBrowserWindowInterface()!=window.get()) return;
  auto* contents=target->GetContents();
  // A pin goes by the title the import brought. A Today page shows its own title,
  // unless the import has a name the person gave it.
  RestoreStash(contents,{{kArchiveTabIdentityKey,id},{kSpaceIDKey,Text(record,"space_id")},
      {kFolderIDKey,folder},{kPinEmojiKey,Text(record,"emoji")},{kFavoriteKey,pinned && Text(record,"category")=="favorite" ? "1" : "0"},
      {kSavedURLKey,Text(record,"url")},{kPinNameKey,Text(record,pinned ? "title" : "custom_name")},{kStashedKey,"0"}});
  if(window) RefreshSpaces(window.get());
}
// A stored split view opens as Arc had it where Chromium can make it: its two pages as one split view. A layout Chromium cannot make (more than
// two pages here, a page with no usable address) opens what it can: the first two openable pages as one split view and every other
// openable page as a tab beside it (crescent/split_row_policy.h PlanSplitOpen). No page is dropped; one with no usable address stays in the
// import, shown greyed in its row.
constexpr size_t kImportedSplitPanes=2;
void OpenImportedSplitPages(base::WeakPtr<BrowserWindowInterface> window,std::string id) {
  if(!window) return;
  const auto library=window->GetProfile()->GetPrefs()->GetDict(kImportedLibraryPref).Clone();
  const auto pages=ImportedSplitPagesOf(library,id);
  if(!pages) return;
  const auto plan=PlanSplitOpen(pages->openable,kImportedSplitPanes);
  std::vector<size_t> order=plan.split;
  order.insert(order.end(),plan.tabs.begin(),plan.tabs.end());
  for(const size_t page:order) {OpenImported(window,pages->tabs[page]);if(!window) return;}
  auto* model=window->GetTabStripModel();
  if(plan.split.size()==kImportedSplitPanes) {
    std::vector<int> indices;
    for(const size_t page:plan.split) for(auto* tab:*model)
      if(TabArchiveIdentity(tab->GetContents())==pages->tabs[page]) {
        indices.push_back(model->GetIndexOfTab(tab));break;
      }
    if(indices.size()!=kImportedSplitPanes) return;
    const auto first_split=model->GetTabAtIndex(indices[0])->GetSplit();
    const auto second_split=model->GetTabAtIndex(indices[1])->GetSplit();
    if((first_split || second_split) && first_split!=second_split) return;
    if(!first_split) model->AddToNewSplit(indices,split_tabs::SplitTabVisualData(
        pages->stacked?split_tabs::SplitTabLayout::kStacked:split_tabs::SplitTabLayout::kSideBySide,pages->ratio),split_tabs::SplitTabCreatedSource::kBookmarkContextMenu);
    if(!window) return;
    for(auto* tab:*model) if(TabArchiveIdentity(tab->GetContents())==pages->focused) {
      model->ActivateTabAt(model->GetIndexOfTab(tab));break;
    }
  }
}
// The sidebar is refreshed whichever way the opening ends (pages opened as tabs beside a split view that could not be made show at once too).
void OpenImportedSplit(base::WeakPtr<BrowserWindowInterface> window,std::string id) {
  OpenImportedSplitPages(window,std::move(id));
  if(window) RefreshSpaces(window.get());
}
void ToggleImported(base::WeakPtr<BrowserWindowInterface> window,std::string id) {
  if(!window) return;
  auto* prefs=window->GetProfile()->GetPrefs();
  if(!prefs->FindPreference(kImportedLibraryPref)->IsUserModifiable()) return;
  auto library=prefs->GetDict(kImportedLibraryPref).Clone();
  if(!IsValidImportedLibrary(library)) return;
  for(auto& value:*library.FindList("nodes")) if(Text(value.GetDict(),"id")==id) {
    auto& n=value.GetDict(); n.Set("collapsed",!n.FindBool("collapsed").value_or(false));break;
  }
  prefs->SetDict(kImportedLibraryPref,std::move(library));
}
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kImportedNameField);
class RenameImportedDelegate : public ui::DialogModelDelegate {
 public:
  RenameImportedDelegate(base::WeakPtr<BrowserWindowInterface> window,std::string id)
      :window_(window),id_(std::move(id)) {}
  bool Accept() {
    if(!window_) return true;
    auto* prefs=window_->GetProfile()->GetPrefs();
    if(!prefs->FindPreference(kImportedLibraryPref)->IsUserModifiable()) return true;
    const auto title=dialog_model()->GetTextfieldByUniqueId(kImportedNameField)->text();
    auto library=prefs->GetDict(kImportedLibraryPref).Clone();
    if(!RenameImportedNode(library,id_,base::UTF16ToUTF8(title))) return false;
    prefs->SetDict(kImportedLibraryPref,std::move(library));
    for(auto* tab:*window_->GetTabStripModel()) if(TabArchiveIdentity(tab->GetContents())==id_) {
      SetPinName(tab,title);break;
    }
    if(window_) RefreshSpaces(window_.get(),false);
    return true;
  }
 private:
  base::WeakPtr<BrowserWindowInterface> window_;
  std::string id_;
};
void RenameImported(base::WeakPtr<BrowserWindowInterface> window,std::string id) {
  if(!window) return;
  const auto& library=window->GetProfile()->GetPrefs()->GetDict(kImportedLibraryPref);
  if(library.empty() || !IsValidImportedLibrary(library)) return;
  std::u16string name;
  for(const auto& n:*library.FindList("nodes")) if(Text(n.GetDict(),"id")==id && !n.GetDict().FindBool("removed").value_or(false)) name=base::UTF8ToUTF16(Text(n.GetDict(),"title"));
  if(name.empty()) return;
  auto delegate=std::make_unique<RenameImportedDelegate>(window,id);auto* ptr=delegate.get();
  auto model=ui::DialogModel::Builder(std::move(delegate)).SetTitle(u"Rename imported item")
      .AddTextfield(kImportedNameField,u"Name",name,ui::DialogModelTextfield::Params().SetAccessibleName(u"Imported item name"))
      .AddOkButton(base::BindRepeating(&RenameImportedDelegate::Accept,base::Unretained(ptr)),ui::DialogModel::Button::Params().SetLabel(u"Save"))
      .AddCancelButton(base::DoNothing()).SetInitiallyFocusedField(kImportedNameField).Build();
  constrained_window::ShowBrowserModal(std::move(model),window->GetWindow()->GetNativeWindow());
}
void RemoveImported(base::WeakPtr<BrowserWindowInterface> window,std::string id) {
  if(!window) return;
  auto model=ui::DialogModel::Builder().SetTitle(u"Remove imported item?")
      .AddParagraph(ui::DialogModelLabel(u"Remove this item and its saved children from Crescent. Pages already open stay open as unpinned tabs. The source browser stays intact."))
      .AddOkButton(base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window,std::string id) {
        if(!window) return;
        auto* prefs=window->GetProfile()->GetPrefs();
        if(!prefs->FindPreference(kImportedLibraryPref)->IsUserModifiable()) return;
        auto library=prefs->GetDict(kImportedLibraryPref).Clone();
        if(!RemoveImportedRow(library,id)) return;
        const std::set<std::string> removed=RemovedImportedIds(library);
        std::vector<base::WeakPtr<tabs::TabInterface>> live;
        auto* profile=window->GetProfile();
        ProfileBrowserCollection::GetForProfile(profile)->ForEach([&](BrowserWindowInterface* owner) {
          if(owner->GetProfile()==profile) for(auto* tab:*owner->GetTabStripModel())
            if(tab->IsPinned() && removed.contains(TabArchiveIdentity(tab->GetContents()))) live.push_back(tab->GetWeakPtr());
          return true;
        });
        for(const auto& tab:live) {
          if(!window) return;
          if(tab && tab->GetBrowserWindowInterface() && tab->GetBrowserWindowInterface()->GetProfile()==profile) {
            auto* tabs=tab->GetBrowserWindowInterface()->GetTabStripModel();const int index=tabs->GetIndexOfTab(tab.get());
            if(index!=TabStripModel::kNoTab) tabs->SetTabPinned(index,false);
          }
        }
        if(!window) return;
        // Re-read after native unpin observers; do not overwrite their changes.
        library=prefs->GetDict(kImportedLibraryPref).Clone();
        // (The reparenting of a split row's other pages is committed with the removal, not lost with the working copy.)
        if(ApplyRemovedRow(library,id,removed)) prefs->SetDict(kImportedLibraryPref,std::move(library));
        RefreshSpaces(window.get(),false);
      },window,id),ui::DialogModel::Button::Params().SetLabel(u"Remove"))
      .AddCancelButton(base::DoNothing()).Build();
  constrained_window::ShowBrowserModal(std::move(model),window->GetWindow()->GetNativeWindow());
}
class ImportedItemButton : public views::LabelButton,
                           public views::ContextMenuController,
                           public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(ImportedItemButton,views::LabelButton)
 public:
  // `page`: a page's row, not a folder's.
  ImportedItemButton(BrowserWindowInterface* window,std::string id,bool page,base::RepeatingClosure action,
      std::u16string title,base::RepeatingClosure opened,base::RepeatingClosure closed)
      :LabelButton(std::move(action),title),window_(window->GetWeakPtr()),id_(std::move(id)),page_(page),menu_(this),
       opened_(std::move(opened)),closed_(std::move(closed)) {
    set_context_menu_controller(this);menu_.AddItem(1,u"Rename…");menu_.AddItem(2,u"Remove…");
    if(page) MarkSidebarTabRow(this);
  }
  // Return opens no page's row of the sidebar (crescent/sidebar_keys.h).
  KeyClickAction GetKeyClickActionForEvent(const ui::KeyEvent& event) override {
    const KeyClickAction action=views::LabelButton::GetKeyClickActionForEvent(event);
    return !page_ || SidebarRowKeyPresses(event.key_code()==ui::VKEY_RETURN,action!=KeyClickAction::kNone)
        ? action : KeyClickAction::kNone;
  }
  // The page's icon from the icon store (imported from the source browser).
  void LoadIcon(Profile* profile,const GURL& url) {LoadPageIcon(this,profile,nullptr,url,&icon_tasks_);}
  bool IsCommandIdEnabled(int command) const override {
    if(!window_ || (command!=1 && command!=2)) return false;
    auto* prefs=window_->GetProfile()->GetPrefs();
    if(!prefs->FindPreference(kImportedLibraryPref)->IsUserModifiable()) return false;
    const auto& library=prefs->GetDict(kImportedLibraryPref);
    if(library.empty() || !IsValidImportedLibrary(library)) return false;
    for(const auto& n:*library.FindList("nodes")) if(Text(n.GetDict(),"id")==id_) return !n.GetDict().FindBool("removed").value_or(false);
    return false;
  }
  void ExecuteCommand(int command,int) override {
    if(!IsCommandIdEnabled(command)) return;
    if(command==1) RenameImported(window_,id_);else RemoveImported(window_,id_);
  }
  void ShowContextMenuForViewImpl(views::View*,const gfx::Point& point,ui::mojom::MenuSourceType source) override {
    if(!window_ || !GetWidget()) return;
    // Live pins retain Chromium's full pin/Space/URL context menu.
    for(auto* tab:*window_->GetTabStripModel()) if(TabArchiveIdentity(tab->GetContents())==id_ && tab->IsPinned()) {
      ShowFolderPinContext(tab,point,source);return;
    }
    runner_.reset();opened_.Run();
    runner_=std::make_unique<views::MenuRunner>(&menu_,views::MenuRunner::HAS_MNEMONICS,closed_);
    runner_->RunMenuAt(GetWidget(),nullptr,gfx::Rect(point,gfx::Size()),views::MenuAnchorPosition::kTopLeft,source);
  }
 private:
  base::WeakPtr<BrowserWindowInterface> window_;
  std::string id_;bool page_;ui::SimpleMenuModel menu_;
  base::RepeatingClosure opened_,closed_;
  base::CancelableTaskTracker icon_tasks_;
  std::unique_ptr<views::MenuRunner> runner_;
};
BEGIN_METADATA(ImportedItemButton)
END_METADATA
// An imported split view as one row (Arc's): each page's icon and short title, a thin bar between them, each elided to fit. A press on either
// page opens the split view (OpenImportedSplit); the row's menu is the split view's (Rename, Remove).
class ImportedSplitRow : public views::View {
  METADATA_HEADER(ImportedSplitRow,views::View)
 public:
  ImportedSplitRow() {
    layout_=SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),0));
  }
  // `weight`: the page's share of the room (its title's length), so a short title does not hold space a long one needs.
  void AddPage(views::LabelButton* page,int weight) {
    pages_.push_back(page);
    layout_->SetFlexForView(page,std::max(1,weight));
  }
  void OnPaint(gfx::Canvas* canvas) override {
    views::View::OnPaint(canvas);
    constexpr int kDividerHeight=16;
    const ui::ColorProvider* colors=GetColorProvider();
    if(!colors) return;
    const SkColor ink=colors->GetColor(ui::kColorLabelForeground);
    for(size_t i=1;i<pages_.size();++i) {
      const gfx::Rect before=pages_[i-1]->bounds(),after=pages_[i]->bounds();
      const int x=(before.right()+after.x())/2;
      canvas->FillRect(gfx::Rect(x,after.CenterPoint().y()-kDividerHeight/2,1,kDividerHeight),SkColorSetA(ink,0x4D));
    }
  }
 private:
  raw_ptr<views::BoxLayout> layout_=nullptr;
  std::vector<raw_ptr<views::LabelButton>> pages_;
};
BEGIN_METADATA(ImportedSplitRow)
END_METADATA
}
void OpenImportedSplitView(base::WeakPtr<BrowserWindowInterface> window,std::string id) { OpenImportedSplit(std::move(window),std::move(id)); }
void AppendImportedPages(views::View* parent,BrowserWindowInterface* browser,
    base::RepeatingClosure opened,base::RepeatingClosure closed) {
  TRACE_EVENT0("views", "Crescent.AppendImportedPages");
  const auto& library=browser->GetProfile()->GetPrefs()->GetDict(kImportedLibraryPref);
  // (Before the walk over every tab: a Profile with no imported library, most of them, has nothing to show.)
  if(library.empty() || !IsValidImportedLibrary(library)) return;
  std::set<std::string> live;
  for(auto* tab:*browser->GetTabStripModel()) live.insert(TabArchiveIdentity(tab->GetContents()));
  auto* browser_view=BrowserView::GetBrowserViewForBrowser(browser);
  const auto page=BuildImportedCatalogPage(library,ActiveSpace(browser),live,
      browser_view?std::max(0,browser_view->GetProperty(kImportedCatalogPage)):0);
  if(browser_view) browser_view->SetProperty(kImportedCatalogPage,static_cast<int>(page.page));
  if(page.rows.empty()) return;  // Everything is a native pin or folder now.
  auto* heading=parent->AddChildView(std::make_unique<views::Label>(u"Imported pages"));
  heading->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  if(page.total>kImportedCatalogPageSize) {
    auto* range=parent->AddChildView(std::make_unique<views::Label>(
        u"Items "+base::NumberToString16(page.page*kImportedCatalogPageSize+1)+u"–"+
        base::NumberToString16(page.page*kImportedCatalogPageSize+page.rows.size())+
        u" of "+base::NumberToString16(page.total)));
    range->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    auto* previous=parent->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&ChangeImportedPage,browser->GetWeakPtr(),static_cast<int>(page.page)-1),u"Previous imported pages"));
    previous->SetEnabled(page.page>0);
    auto* next=parent->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&ChangeImportedPage,browser->GetWeakPtr(),static_cast<int>(page.page)+1),u"Next imported pages"));
    next->SetEnabled((page.page+1)*kImportedCatalogPageSize<page.total);
  }
  for(const auto& row:page.rows) {
      const auto* n=&(*library.FindList("nodes"))[row.node_index].GetDict();
      const auto kind=Text(*n,"kind");
      if(kind=="split") if(auto pages=ImportedSplitPagesOf(library,Text(*n,"id"))) {
        // Each page's icon and short title, side by side; the row's menu is the split view's.
        const auto split_id=Text(*n,"id");
        auto* split_row=parent->AddChildView(std::make_unique<ImportedSplitRow>());
        split_row->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(0,std::min(row.depth,size_t{8})*12,0,0)));
        std::vector<std::u16string> titles;
        for(size_t i=0;i<pages->tabs.size();++i) {
          const base::DictValue* page_node=nullptr;
          for(const auto& value:*library.FindList("nodes")) if(Text(value.GetDict(),"id")==pages->tabs[i]) page_node=&value.GetDict();
          if(!page_node) continue;
          auto title=base::UTF8ToUTF16(Text(*page_node,"title"));
          if(title.empty()) title=base::UTF8ToUTF16(DisplaySpec(GURL(Text(*page_node,"url"))));
          titles.push_back(title);
          auto* button=split_row->AddChildView(std::make_unique<ImportedItemButton>(browser,split_id,true,
              base::BindRepeating(&OpenImportedSplit,browser->GetWeakPtr(),split_id),title,opened,closed));
          button->SetTextSubpixelRenderingEnabled(false);button->SetHorizontalAlignment(gfx::ALIGN_LEFT);
          button->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(3,6,3,6)));
          button->SetMinSize(gfx::Size(0,SidebarRowHeight()));
          button->LoadIcon(browser->GetProfile(),GURL(Text(*page_node,"url")));
          button->SetTooltipText(base::UTF8ToUTF16(DisplaySpec(GURL(Text(*page_node,"url")))));
          button->SetEnabled(pages->openable[i]);
          // Everything of a split view that cannot open stays in the import (shown greyed), and says so.
          if(!pages->openable[i]) button->SetTooltipText(u"This page has no address Crescent can open; it stays in the import");
          button->GetViewAccessibility().SetName(u"Open imported split view: "+title);
          split_row->AddPage(button,static_cast<int>(title.size()));
        }
        split_row->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
        split_row->GetViewAccessibility().SetName(u"Imported split view: "+JoinSplitTitles(titles));
        continue;
      }
      const bool folder=kind=="folder" || kind=="split";
      const bool collapsed=n->FindBool("collapsed").value_or(false);
      auto label=base::UTF8ToUTF16(Text(*n,"title"));
      if(folder) label=(collapsed?u"▸ ":u"▾ ")+label;
      else if(Text(*n,"category")=="today") label+=u" · Today";
      else if(Text(*n,"category")=="favorite") label=u"⭐ "+label;
      auto action=folder ? base::BindRepeating(&ToggleImported,browser->GetWeakPtr(),Text(*n,"id"))
          : base::BindRepeating(&OpenImported,browser->GetWeakPtr(),Text(*n,"id"));
      auto* button=parent->AddChildView(std::make_unique<ImportedItemButton>(browser,Text(*n,"id"),!folder,std::move(action),label,opened,closed));
      button->SetTextSubpixelRenderingEnabled(false); button->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      button->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(3,std::min(row.depth,size_t{8})*12,3,0)));
      button->SetMinSize(gfx::Size(0, SidebarRowHeight()));  // As the sidebar's other rows (Settings > Appearance > Tab size).
      if(!folder) button->LoadIcon(browser->GetProfile(),GURL(Text(*n,"url")));
      // The page's address without a user name or password (an inert saved tab can hold one: crescent/url_display.h).
      button->SetTooltipText(base::UTF8ToUTF16(DisplaySpec(GURL(Text(*n,"url")))));
      button->GetViewAccessibility().SetName((folder ? (collapsed?u"Expand imported folder: ":u"Collapse imported folder: ") : u"Open imported page: ")+base::UTF8ToUTF16(Text(*n,"title")));
      button->SetEnabled(folder || n->FindBool("openable").value_or(false));
  }
}
std::set<std::string> PresentedImportedIDs(BrowserWindowInterface* browser) {
  TRACE_EVENT0("views", "Crescent.PresentedImportedIDs");
  std::set<std::string> ids;
  auto* orientation=tabs::VerticalTabStripStateController::From(browser);
  auto* view=BrowserView::GetBrowserViewForBrowser(browser);
  // The imported list lives in the folders panel (view id 2198).
  if(!CanUseSpaces(browser) || !view || !view->GetViewByID(2198) || !orientation || !orientation->ShouldDisplayVerticalTabs()) return ids;
  const auto& library=browser->GetProfile()->GetPrefs()->GetDict(kImportedLibraryPref);
  if(library.empty() || !IsValidImportedLibrary(library)) return ids;
  for(const auto& value:*library.FindList("nodes")) {
    const auto& node=value.GetDict();const auto category=Text(node,"category");
    // Materialized pins are ordinary sidebar pins; only pending ones are
    // shown by the imported list instead.
    if(!node.FindBool("removed").value_or(false) && !node.FindBool("materialized").value_or(false) &&
        Text(node,"kind")=="tab" && (category=="saved" || category=="favorite") && !IsOtherDeviceLocalFile(Text(node,"url"))) ids.insert(Text(node,"id"));
  }
  return ids;
}

}
