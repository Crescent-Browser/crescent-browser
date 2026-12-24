// Copyright 2026 Crescent Authors. MIT License.
// The Library's Boosts page (crescent/boost_views.h).
#include "crescent/boost_views.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "cc/paint/paint_flags.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/favicon/core/favicon_service.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/web_contents.h"
#include "crescent/boost_editor.h"
#include "crescent/boost_policy.h"
#include "crescent/boost_store.h"
#include "crescent/library_controls.h"
#include "crescent/subtle_scroll.h"
#include "crescent/workspace_commands.h"
#include "ui/base/interaction/element_identifier.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/base/mojom/ui_base_types.mojom.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/layout_provider.h"
#include "ui/views/view.h"
#include "ui/views/window/dialog_delegate.h"
#include "url/gurl.h"

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kBoostNameField);

int64_t BoostNowMs() { return base::Time::Now().InMillisecondsSinceUnixEpoch(); }

// The site the page's icon is asked of.
GURL SiteOf(const std::string& host) { return GURL("https://" + host + "/"); }

// ---- A row's icon: the site's own icon in a rounded light tile; a Boost that is off shows it faded with a diagonal stroke over it ------------------------------------

class BoostIcon : public views::View {
  METADATA_HEADER(BoostIcon, views::View)

 public:
  static constexpr int kSize = 36;

  BoostIcon() {
    SetPreferredSize(gfx::Size(kSize, kSize));
    GetViewAccessibility().SetIsIgnored(true);
  }
  void SetImage(const gfx::ImageSkia& image) {
    image_ = image;
    SchedulePaint();
  }
  void SetOn(bool on) {
    on_ = on;
    SchedulePaint();
  }

  void OnPaint(gfx::Canvas* canvas) override {
    cc::PaintFlags tile;
    tile.setAntiAlias(true);
    tile.setColor(SkColorSetRGB(0xF3, 0xF3, 0xF6));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 10, tile);
    constexpr int kGlyph = 20;
    const int offset = (kSize - kGlyph) / 2;
    cc::PaintFlags glyph;
    glyph.setAlphaf(on_ ? 1.0f : 0.35f);
    if (!image_.isNull()) {
      canvas->DrawImageInt(image_, 0, 0, image_.width(), image_.height(), offset, offset, kGlyph, kGlyph, /*filter=*/true, glyph);
    } else {
      canvas->DrawImageInt(gfx::CreateVectorIcon(vector_icons::kGlobeIcon, kGlyph, SkColorSetRGB(0x6B, 0x6B, 0x78)), offset, offset, glyph);
    }
    if (!on_) {
      cc::PaintFlags stroke;
      stroke.setAntiAlias(true);
      stroke.setStyle(cc::PaintFlags::kStroke_Style);
      stroke.setStrokeWidth(2);
      stroke.setStrokeCap(cc::PaintFlags::kRound_Cap);
      stroke.setColor(SkColorSetRGB(0x55, 0x55, 0x62));
      canvas->DrawLine(gfx::PointF(9, kSize - 9), gfx::PointF(kSize - 9, 9), stroke);
    }
  }

 private:
  gfx::ImageSkia image_;
  bool on_ = true;
};
BEGIN_METADATA(BoostIcon)
END_METADATA

// The switch at a row's trailing edge. It tells its row when it takes or loses the keyboard, so the row can keep it in sight.
class BoostSwitch : public views::ToggleButton {
  METADATA_HEADER(BoostSwitch, views::ToggleButton)

 public:
  using views::ToggleButton::ToggleButton;
  void SetFocusChanged(base::RepeatingClosure changed) { changed_ = std::move(changed); }
  void OnFocus() override {
    views::ToggleButton::OnFocus();
    if (changed_) changed_.Run();
  }
  void OnBlur() override {
    views::ToggleButton::OnBlur();
    if (changed_) changed_.Run();
  }

 private:
  base::RepeatingClosure changed_;
};
BEGIN_METADATA(BoostSwitch)
END_METADATA

// ---- A row ----------------------------------------------------------------------------------------------------------------------------------------------------------

class BoostRow : public LibraryTextButton, public views::ContextMenuController {
  METADATA_HEADER(BoostRow, LibraryTextButton)

 public:
  using ToggledCallback = base::RepeatingCallback<void(const std::string& id, bool on)>;
  using MenuCallback = base::RepeatingCallback<void(const std::string& id, views::View* source, const gfx::Point&, ui::mojom::MenuSourceType)>;

  BoostRow(Profile* profile, const boost::Boost& b, base::RepeatingCallback<void(const std::string&)> open, ToggledCallback toggled, MenuCallback menu)
      : LibraryTextButton(base::BindRepeating(open, b.id), u""), id_(b.id), toggled_(std::move(toggled)), menu_(std::move(menu)) {
    label()->SetVisible(false);
    image_container_view()->SetVisible(false);
    SetBorder(views::CreateEmptyBorder(gfx::Insets()));
    SetMinSize(gfx::Size(0, 56));
    set_context_menu_controller(this);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, 10, 8, 8), 12));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    icon_ = AddChildView(std::make_unique<BoostIcon>());
    auto* labels = AddChildView(std::make_unique<views::View>());
    labels->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 3));
    labels->SetCanProcessEventsWithinSubtree(false);
    layout->SetFlexForView(labels, 1);
    name_ = labels->AddChildView(std::make_unique<views::Label>());
    name_->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
    name_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    name_->SetSubpixelRenderingEnabled(false);
    name_->SetEnabledColor(kColorToolbarButtonIcon);
    host_ = labels->AddChildView(std::make_unique<views::Label>());
    host_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    host_->SetSubpixelRenderingEnabled(false);
    host_->SetEnabledColor(kColorToolbarButtonIcon);
    // The switch has a place of its own, so the labels do not move when it shows.
    holder_ = AddChildView(std::make_unique<views::View>());
    holder_->SetPreferredSize(gfx::Size(46, 28));
    auto* holder_layout = holder_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
    holder_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
    holder_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    switch_ = holder_->AddChildView(std::make_unique<BoostSwitch>(base::BindRepeating(&BoostRow::SwitchPressed, base::Unretained(this))));
    switch_->SetFocusChanged(base::BindRepeating(&BoostRow::FocusChanged, weak_.GetWeakPtr()));
    Update(b);
    ShowSwitch();
    if (auto* service = FaviconServiceFactory::GetForProfile(profile, ServiceAccessType::EXPLICIT_ACCESS))
      service->GetFaviconImageForPageURL(
          SiteOf(b.host),
          base::BindOnce(
              [](base::WeakPtr<BoostRow> row, const favicon_base::FaviconImageResult& result) {
                if (row && !result.image.IsEmpty()) row->icon_->SetImage(result.image.AsImageSkia());
              },
              weak_.GetWeakPtr()),
          &tasks_);
  }

  const std::string& id() const { return id_; }

  // The row after the Boost changed elsewhere (renamed, switched on or off).
  void Update(const boost::Boost& b) {
    name_->SetText(base::UTF8ToUTF16(b.name));
    host_->SetText(base::UTF8ToUTF16(b.host));
    icon_->SetOn(b.enabled);
    switch_->SetIsOn(b.enabled);
    const std::u16string name = base::UTF8ToUTF16(b.name);
    GetViewAccessibility().SetName(name + u", " + base::UTF8ToUTF16(b.host) + (b.enabled ? u", on" : u", off"));
    switch_->GetViewAccessibility().SetName(std::u16string(b.enabled ? u"Turn off " : u"Turn on ") + name);
    SetTooltipText(base::UTF8ToUTF16(b.host));
  }

  // views::View:
  void OnMouseEntered(const ui::MouseEvent& event) override {
    LibraryTextButton::OnMouseEntered(event);
    ShowSwitch();
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    LibraryTextButton::OnMouseExited(event);
    ShowSwitch();
  }
  void OnFocus() override {
    LibraryTextButton::OnFocus();
    ShowSwitch();
  }
  void OnBlur() override {
    LibraryTextButton::OnBlur();
    FocusChanged();
  }

  // views::ContextMenuController:
  void ShowContextMenuForViewImpl(views::View* source, const gfx::Point& point, ui::mojom::MenuSourceType type) override { menu_.Run(id_, source, point, type); }

 private:
  void SwitchPressed() { toggled_.Run(id_, switch_->GetIsOn()); }
  // The switch shows while the pointer is over the row, the row has the keyboard, or the switch has it.
  void ShowSwitch() {
    views::FocusManager* focus = GetFocusManager();
    const views::View* focused = focus ? focus->GetFocusedView() : nullptr;
    switch_->SetVisible(IsMouseHovered() || (focused && Contains(focused)));
  }
  // Focus moves are settled when they are over: the one that left has no successor yet when it tells.
  void FocusChanged() {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce([](base::WeakPtr<BoostRow> row) { if (row) row->ShowSwitch(); }, weak_.GetWeakPtr()));
  }

  const std::string id_;
  ToggledCallback toggled_;
  MenuCallback menu_;
  raw_ptr<BoostIcon> icon_ = nullptr;
  raw_ptr<views::Label> name_ = nullptr;
  raw_ptr<views::Label> host_ = nullptr;
  raw_ptr<views::View> holder_ = nullptr;
  raw_ptr<BoostSwitch> switch_ = nullptr;
  base::CancelableTaskTracker tasks_;
  base::WeakPtrFactory<BoostRow> weak_{this};
};
BEGIN_METADATA(BoostRow)
END_METADATA

// ---- The page -----------------------------------------------------------------------------------------------------------------------------------------------------------

constexpr int kRename = 1;
constexpr int kDelete = 2;

class BoostsView : public views::View, public views::TextfieldController, public TabStripModelObserver, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(BoostsView, views::View)

 public:
  explicit BoostsView(BrowserWindowInterface* browser) : window_(browser->GetWeakPtr()), menu_(this) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(8, 8), 8));
    auto* header = AddChildView(std::make_unique<views::View>());
    auto* header_layout = header->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
    search_ = header->AddChildView(std::make_unique<LibrarySearchField>());
    search_->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
    header_layout->SetFlexForView(search_, 1);
    search_->SetPlaceholderText(u"Search Boosts…");
    search_->GetViewAccessibility().SetName(u"Search Boosts");
    search_->set_controller(this);
    new_ = header->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostsView::NewBoost, weak_.GetWeakPtr()), u"New Boost", true));
    new_->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(kAddIcon, kColorToolbarButtonIcon, 18));
    new_->GetViewAccessibility().SetName(u"New Boost for this site");
    auto scroll = std::make_unique<views::ScrollView>();
    crescent::UseSubtleScrollBars(scroll.get());
    scroll->SetBackgroundColor(std::nullopt);
    scroll->ClipHeightTo(0, 2000);
    auto rows = std::make_unique<views::View>();
    rows->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 6));
    rows_ = scroll->SetContents(std::move(rows));
    layout->SetFlexForView(AddChildView(std::move(scroll)), 1);
    if (window_) {
      prefs_.Init(window_->GetProfile()->GetPrefs());
      prefs_.Add(boost::kBoostsPref, base::BindRepeating(&BoostsView::ScheduleRefresh, base::Unretained(this)));
      window_->GetTabStripModel()->AddObserver(this);
    }
    Rebuild();
  }
  ~BoostsView() override = default;

  // views::TextfieldController:
  void ContentsChanged(views::Textfield*, const std::u16string&) override { Refresh(); }

  // TabStripModelObserver: "New Boost" follows the page that is in front.
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange&, const TabStripSelectionChange& selection) override {
    if (selection.active_tab_changed()) UpdateNewButton();
  }
  void OnTabChangedAt(tabs::TabInterface*, TabChangeType) override { UpdateNewButton(); }

  // ui::SimpleMenuModel::Delegate:
  void ExecuteCommand(int command, int) override {
    // After the menu is gone: a dialog opens over the window.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](Window window, std::string id, int command) {
                         if (!window) return;
                         if (command == kRename) ShowRenameBoost(window.get(), id);
                         else if (command == kDelete) ShowDeleteBoost(window.get(), id, base::DoNothing());
                       },
                       window_, menu_id_, command));
  }

 private:
  void NewBoost() {
    if (window_) NewBoostForActivePage(window_.get());
  }

  void UpdateNewButton() {
    if (!window_) return;
    const bool full = total_ >= boost::kMaxBoosts;
    const bool page = !HostForNewBoost(window_.get()).empty();
    new_->SetEnabled(page && !full);
    new_->SetTooltipText(full ? u"There is room for 200 Boosts; delete one to make another."
                              : page ? u"Make a Boost for this site" : u"Open a website to make a Boost for it");
  }

  // The rows of the Boosts that match the search, newest first, made again; the rest of the page stays.
  void Rebuild() {
    shown_ = Matching();
    UpdateNewButton();
    rows_->RemoveAllChildViews();
    row_views_.clear();
    if (!window_) return;
    if (shown_.empty()) {
      const bool searching = !search_->GetText().empty();
      auto* empty = rows_->AddChildView(std::make_unique<views::Label>(searching ? u"No Boosts match your search."
                                                                                : u"No Boosts yet. Open a website, then choose New Boost to change how that site looks."));
      empty->SetMultiLine(true);
      empty->SetHorizontalAlignment(gfx::ALIGN_CENTER);
      empty->SetSubpixelRenderingEnabled(false);
      empty->SetEnabledColor(kColorToolbarButtonIcon);
      empty->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(28, 20)));
      return;
    }
    for (const boost::Boost& b : shown_) {
      auto* row = rows_->AddChildView(std::make_unique<BoostRow>(
          window_->GetProfile(), b, base::BindRepeating(&BoostsView::Open, weak_.GetWeakPtr()),
          base::BindRepeating(&BoostsView::Toggled, weak_.GetWeakPtr()), base::BindRepeating(&BoostsView::ShowMenu, weak_.GetWeakPtr())));
      row_views_.push_back(row);
    }
  }

  std::vector<boost::Boost> Matching() {
    std::vector<boost::Boost> list;
    if (!window_) return list;
    const std::string query = base::UTF16ToUTF8(search_->GetText());
    std::vector<boost::Boost> all = boost::ReadBoosts(window_->GetProfile()->GetPrefs());
    total_ = all.size();
    for (boost::Boost& b : all)
      if (boost::MatchesSearch(b, query)) list.push_back(std::move(b));
    std::stable_sort(list.begin(), list.end(), [](const boost::Boost& a, const boost::Boost& b) { return a.created_ms > b.created_ms; });
    return list;
  }

  // The Boosts changed (a switch, a rename here or in the editor, a new one): the rows that are there are updated, so the one under the pointer or the keyboard stays; the
  // rows are made again only when which ones show, or their order, changed.
  void Refresh() {
    const std::vector<boost::Boost> now = Matching();
    UpdateNewButton();
    bool same = now.size() == shown_.size() && now.size() == row_views_.size();
    for (size_t i = 0; same && i < now.size(); ++i) same = now[i].id == shown_[i].id && row_views_[i] && row_views_[i]->id() == now[i].id;
    if (!same) {
      Rebuild();
      return;
    }
    for (size_t i = 0; i < now.size(); ++i) row_views_[i]->Update(now[i]);
    shown_ = now;
  }
  void ScheduleRefresh() {
    if (refresh_queued_) return;
    refresh_queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<BoostsView> view) {
                         if (!view) return;
                         view->refresh_queued_ = false;
                         view->Refresh();
                       },
                       weak_.GetWeakPtr()));
  }

  void Open(const std::string& id) {
    if (!window_) return;
    // After the click is over: the editor opens a card over the page.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce([](Window window, std::string id) { if (window) OpenBoostEditor(window.get(), id); }, window_, id));
  }
  void Toggled(const std::string& id, bool on) {
    if (window_) EditBoost(window_->GetProfile(), id, [on](boost::Boost& b) { b.enabled = on; });
  }
  void ShowMenu(const std::string& id, views::View* source, const gfx::Point& point, ui::mojom::MenuSourceType type) {
    menu_id_ = id;
    menu_.Clear();
    menu_.AddItem(kRename, u"Rename…");
    menu_.AddItem(kDelete, u"Delete…");
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::CONTEXT_MENU);
    runner_->RunMenuAt(source->GetWidget(), nullptr, gfx::Rect(point, gfx::Size()), views::MenuAnchorPosition::kTopLeft, type);
  }

  Window window_;
  raw_ptr<LibrarySearchField> search_ = nullptr;
  raw_ptr<LibraryTextButton> new_ = nullptr;
  raw_ptr<views::View> rows_ = nullptr;
  std::vector<raw_ptr<BoostRow>> row_views_;
  std::vector<boost::Boost> shown_;
  PrefChangeRegistrar prefs_;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
  std::string menu_id_;
  size_t total_ = 0;  // how many Boosts the Profile has, as last read
  bool refresh_queued_ = false;
  base::WeakPtrFactory<BoostsView> weak_{this};
};
BEGIN_METADATA(BoostsView)
END_METADATA

class RenameBoostDelegate : public ui::DialogModelDelegate {
 public:
  RenameBoostDelegate(Window window, std::string id) : window_(std::move(window)), id_(std::move(id)) {}
  bool Accept() {
    if (!window_) return true;
    const std::string name = boost::NameFrom(base::UTF16ToUTF8(dialog_model()->GetTextfieldByUniqueId(kBoostNameField)->text()));
    EditBoost(window_->GetProfile(), id_, [&name](boost::Boost& b) { b.name = name; });
    return true;
  }

 private:
  Window window_;
  const std::string id_;
};

}  // namespace

bool EditBoost(Profile* profile, const std::string& id, base::FunctionRef<void(boost::Boost&)> edit) {
  if (!profile) return false;
  PrefService* prefs = profile->GetPrefs();
  std::vector<boost::Boost> list = boost::ReadBoosts(prefs);
  boost::Boost* found = boost::FindBoost(list, id);
  if (!found) return false;
  edit(*found);
  return boost::WriteBoosts(prefs, list);
}

std::string HostForNewBoost(BrowserWindowInterface* browser) {
  if (!browser || browser->GetProfile()->IsOffTheRecord()) return {};
  content::WebContents* contents = browser->GetTabStripModel()->GetActiveWebContents();
  if (!contents) return {};
  const GURL& url = contents->GetLastCommittedURL();
  if (!url.SchemeIsHTTPOrHTTPS() || !boost::IsValidHost(url.host())) return {};
  return std::string(url.host());
}

bool NewBoostForActivePage(BrowserWindowInterface* browser) {
  const std::string host = HostForNewBoost(browser);
  if (host.empty()) return false;
  PrefService* prefs = browser->GetProfile()->GetPrefs();
  std::vector<boost::Boost> list = boost::ReadBoosts(prefs);
  boost::Boost made = boost::NewBoost(base::Uuid::GenerateRandomV4().AsLowercaseString(), host, BoostNowMs());
  const std::string id = made.id;
  if (boost::AddBoost(&list, std::move(made)) != boost::AddResult::kAdded || !boost::WriteBoosts(prefs, list)) return false;
  OpenBoostEditor(browser, id);
  return true;
}

void ShowBoostsPage(BrowserWindowInterface* browser) { ShowLibraryPage(browser, LibraryPage::kBoosts); }

void ShowRenameBoost(BrowserWindowInterface* browser, std::string id) {
  if (!browser) return;
  const std::vector<boost::Boost> list = boost::ReadBoosts(browser->GetProfile()->GetPrefs());
  const boost::Boost* found = boost::FindBoost(list, id);
  if (!found) return;
  auto delegate = std::make_unique<RenameBoostDelegate>(browser->GetWeakPtr(), id);
  auto* ptr = delegate.get();
  auto model = ui::DialogModel::Builder(std::move(delegate))
                   .SetTitle(u"Rename Boost")
                   .AddTextfield(kBoostNameField, u"Name", base::UTF8ToUTF16(found->name), ui::DialogModelTextfield::Params().SetAccessibleName(u"Boost name"))
                   .AddOkButton(base::BindRepeating(&RenameBoostDelegate::Accept, base::Unretained(ptr)), ui::DialogModel::Button::Params().SetLabel(u"Save"))
                   .AddCancelButton(base::DoNothing())
                   .SetInitiallyFocusedField(kBoostNameField)
                   .Build();
  constrained_window::ShowBrowserModal(std::move(model), browser->GetWindow()->GetNativeWindow());
}

void ShowDeleteBoost(BrowserWindowInterface* browser, std::string id, base::OnceClosure deleted) {
  if (!browser) return;
  const std::vector<boost::Boost> list = boost::ReadBoosts(browser->GetProfile()->GetPrefs());
  const boost::Boost* found = boost::FindBoost(list, id);
  if (!found) return;
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetTitle(u"Delete this Boost?");
  dialog->set_margins(views::LayoutProvider::Get()->GetDialogInsetsForContentType(views::DialogContentType::kText, views::DialogContentType::kText));
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Delete");
  auto text = std::make_unique<views::Label>(u"“" + base::UTF8ToUTF16(found->name) + u"” on " + base::UTF8ToUTF16(found->host) +
                                             u" will be removed from this Profile. It cannot be undone.");
  text->SetMultiLine(true);
  text->SetMaximumWidth(360);
  text->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  text->SetAllowCharacterBreak(true);
  text->SetSubpixelRenderingEnabled(false);
  dialog->SetContentsView(std::move(text));
  dialog->SetAcceptCallback(base::BindOnce(
      [](Window window, std::string id, base::OnceClosure deleted) {
        if (!window) return;
        PrefService* prefs = window->GetProfile()->GetPrefs();
        std::vector<boost::Boost> list = boost::ReadBoosts(prefs);
        if (!boost::RemoveBoost(&list, id) || !boost::WriteBoosts(prefs, list)) return;
        if (deleted) std::move(deleted).Run();
      },
      browser->GetWeakPtr(), std::move(id), std::move(deleted)));
  constrained_window::CreateBrowserModalDialogViews(std::move(dialog), browser->GetWindow()->GetNativeWindow())->Show();
}

std::unique_ptr<views::View> CreateBoostsPanel(BrowserWindowInterface* browser) { return std::make_unique<BoostsView>(browser); }

}  // namespace crescent
