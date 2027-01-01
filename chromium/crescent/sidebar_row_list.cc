// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sidebar_row_list.h"

#include <algorithm>
#include <tuple>
#include <utility>

#include "base/auto_reset.h"
#include "base/containers/lru_cache.h"
#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/no_destructor.h"
#include "base/task/single_thread_task_runner.h"
#include "base/trace_event/trace_event.h"
#include "cc/paint/paint_flags.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/favicon/favicon_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "chrome/browser/ui/tab_ui_helper.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_controller.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_icon.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "components/favicon/content/content_favicon_driver.h"
#include "components/favicon/core/favicon_service.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/tabs/public/tab_interface.h"
#include "components/tabs/public/tab_network_state.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/favicon_status.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/web_contents.h"
#include "crescent/all_snoozed_policy.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "crescent/attention_dot.h"
#include "crescent/favorite_tile.h"
#include "crescent/snooze_icon.h"
#include "crescent/spaces_snoozed_policy.h"
#include "crescent/pinned_divider_policy.h"
#include "crescent/sidebar_row_metrics.h"
#include "crescent/split_close.h"
#include "crescent/split_row.h"
#include "crescent/settings_features.h"
#include "crescent/tab_appearance.h"
#include "ui/accessibility/ax_action_data.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/cursor/cursor.h"
#include "ui/base/cursor/mojom/cursor_type.mojom.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/resources/grit/ui_resources.h"
#include "ui/events/event.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/render_text.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/gfx/text_elider.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/style/platform_style.h"
#include "ui/views/style/typography.h"
#include "ui/views/style/typography_provider.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace crescent {
namespace {
constexpr int kLead = kSidebarListInset;  // the row's start to its first thing (sidebar_row_metrics.h)
constexpr int kIconSize = kSidebarIconSize;
constexpr int kIconGap = kSidebarIconGap;
constexpr int kTail = 6;          // the row's end to its last thing
constexpr int kButtonSize = 24;   // the "-" or "x" at the end
constexpr int kRowRadius = kFolderRowRadius;
constexpr int kDividerHeight = 13;  // the line between the pinned rows and Today, as far from them as in the sidebar
constexpr int kNewTabIcon = 18;     // the plus of "New Tab", in a page icon's place
constexpr int kPaneGap = 4;         // between two pages of a split view's row in a folder,
constexpr int kTabPaneGap = 2;      // and of one among the tabs (kSplitViewGap), and
constexpr int kPaneLine = 16;       // the line there
constexpr int kTabGap = 4;          // before the button, the alert and the end of a tab's title
constexpr char16_t kClearLabel[] = u"\u2193 Clear";
constexpr int kClearPad = 6;        // either side of the label
constexpr int kWakeIconSize = 18;   // the slashed alarm clock at the end of a snoozed row, and
constexpr int kWakeButtonSize = 28;  // its button
constexpr int kSnoozedWhereStart = 38;  // the name of the folder a snoozed pin wakes to, under its row
constexpr int kClockSize = 16;      // the alarm clock beside the time left
constexpr int kChipRoom = 70;       // what the clock and its time take from the title, however long they are
constexpr int kClockGap = 4;        // the clock to the time, and the time to the title

// Page icons found in the favicon database, kept across the page's rebuilds (a card lists every pin of its Space, a rebuild would ask the database for each again).
// The most recently used 5000 (several Profiles of ~600 pins each fit in one rebuild).
base::LRUCache<std::string, gfx::ImageSkia>& IconCache() {
  static base::NoDestructor<base::LRUCache<std::string, gfx::ImageSkia>> cache(5000);
  return *cache;
}

// What a row's button is called: a Today row's closes its page into the Archive (as a tab's own close does); a pin's is the sidebar's own.
std::u16string RowButtonName(const SpaceOutlineRow& row, PinRowButton kind) {
  if (row.kind == SpaceOutlineRow::Kind::kSnoozeHeader) return kWakeAllLabel;
  if (row.kind == SpaceOutlineRow::Kind::kSnoozed) return AllSnoozedWakeName();
  if (row.kind == SpaceOutlineRow::Kind::kToday) return std::u16string(SplitPageCloseName(/*off_the_record=*/false));
  return std::u16string(PinRowButtonName(kind));
}

const gfx::FontList& RowFont(bool folder) {
  // The font of the sidebar's own labels.
  static const base::NoDestructor<gfx::FontList> plain(views::TypographyProvider::Get().GetFont(views::style::CONTEXT_LABEL, views::style::STYLE_PRIMARY));
  static const base::NoDestructor<gfx::FontList> medium(plain->DeriveWithWeight(gfx::Font::Weight::MEDIUM));
  return folder ? *medium : *plain;
}

// The Snoozed header's "Wake All": its width from the label, within a row `row_width` wide (the same at the row's end and in the list's accessibility tree).
int WakeAllWidth(int row_width) {
  const int label = gfx::GetStringWidth(std::u16string(kWakeAllLabel), RowFont(false)) + 2 * kClearPad;
  return std::min(label, std::max(0, row_width - 2 * kLead));
}
}  // namespace

// ---- What a row says of its page ----

bool TabWantsAttention(tabs::TabInterface* tab) {
  const TabUIHelper* helper = TabUIHelper::From(tab);
  return (helper && helper->needs_attention()) || PinNeedsAttention(tab);
}

// (no dot while its icon is the loading animation or a crashed page's)
PageMarks PageMarksOf(tabs::TabInterface* tab) {
  PageMarks marks;
  if (!tab) return marks;
  content::WebContents* contents = tab->GetContents();
  const tabs::TabNetworkState state = tabs::TabNetworkStateForWebContents(contents);
  const bool loading = state == tabs::TabNetworkState::kWaiting || state == tabs::TabNetworkState::kLoading;
  marks.attention = ShowsAttentionDot(TabWantsAttention(tab), loading, contents->IsCrashed());
  if (auto* alerts = tabs::TabAlertController::From(tab); alerts && PinRowShowsAlert(tab->IsPinned(), IsPinUnloaded(tab)))
    if (const auto shown = alerts->GetAlertToShow()) marks.alert = static_cast<int>(*shown);
  return marks;
}

std::u16string FolderMarksWords(const PageMarks& marks) {
  std::u16string words = marks.attention ? u", a tab in it wants attention" : u"";
  if (marks.alert >= 0) words += u", " + tabs::TabAlertController::GetTabAlertStateText(static_cast<tabs::TabAlert>(marks.alert));
  return words;
}

void ReadOutlineFacts(SpaceOutlineRow& row) {
  tabs::TabInterface* tab = row.tab.get();
  row.active = row.selected = row.attention = row.loaded = false;
  row.alpha = 255;
  row.alert = -1;
  row.has_icon = false;
  row.handle = 0;
  // (a Favorite of a Profile with no window has no tab: its address is what it is known by)
  if (!tab) return;
  row.address.clear();
  row.active = tab->IsActivated();
  row.selected = tab->IsSelected();
  // Any page of a split view says it for the row.
  for (const SpaceRowPane& pane : row.panes) row.active = row.active || (pane.tab && pane.tab->IsActivated());
  // A pin in a folder has the folders' own row in the sidebar, which is not dimmed; one asleep or due says so there and nothing else.
  if (row.kind != SpaceOutlineRow::Kind::kSnoozed && row.list.empty()) row.alpha = TabOpacity(tab);
  const auto mark = [](tabs::TabInterface* page, auto& shown) {
    const PageMarks marks = PageMarksOf(page);
    shown.attention = marks.attention;
    shown.alert = marks.alert;
  };
  // (each page of a split view says its own, as its half of the sidebar's row does)
  if (row.kind != SpaceOutlineRow::Kind::kSnoozed && row.chip.empty()) {
    for (SpaceRowPane& pane : row.panes) mark(pane.tab.get(), pane);
    if (row.panes.empty()) mark(tab, row);
  }
  row.handle = static_cast<int64_t>(tab->GetHandle().raw_value());
  content::WebContents* contents = tab->GetContents();
  if (!contents) return;
  row.address = contents->GetVisibleURL().spec();
  auto* driver = favicon::ContentFaviconDriver::FromWebContents(contents);
  row.has_icon = driver && driver->FaviconIsValid() && !driver->GetFavicon().IsEmpty();
  row.loaded = !IsPinUnloaded(tab) && !contents->WasDiscarded() && !contents->GetController().NeedsReload();
}

OutlineEntry EntryOf(const SpaceOutlineRow& row) {
  OutlineEntry entry;
  entry.kind = row.kind == SpaceOutlineRow::Kind::kFolder    ? OutlineKind::kFolder
               : row.kind == SpaceOutlineRow::Kind::kPin     ? OutlineKind::kPin
               : row.kind == SpaceOutlineRow::Kind::kToday   ? OutlineKind::kToday
               : row.kind == SpaceOutlineRow::Kind::kDivider ? OutlineKind::kDivider
               : row.kind == SpaceOutlineRow::Kind::kSnoozeHeader ? OutlineKind::kSnoozeHeader
               : row.kind == SpaceOutlineRow::Kind::kSnoozed ? OutlineKind::kSnoozed
               : row.kind == SpaceOutlineRow::Kind::kNewTab ? OutlineKind::kNewTab
                                                             : OutlineKind::kPending;
  entry.id = row.id;
  // A snoozed row is in its section as a pin is in a folder: the fold hides it.
  entry.list = row.kind == SpaceOutlineRow::Kind::kSnoozed ? std::string(kSnoozedSectionId) : row.list;
  entry.depth = row.depth;
  entry.kept = row.kept;
  entry.data.title = row.title;
  entry.data.split = row.split;
  entry.data.ruled = row.ruled;
  entry.data.active = row.active;
  entry.data.selected = row.selected;
  entry.data.alpha = row.alpha;
  entry.data.attention = row.attention;
  entry.data.alert = row.alert;
  for (const SpaceRowPane& pane : row.panes) entry.data.panes.emplace_back(pane.attention, pane.alert);
  entry.data.address = row.address;
  entry.data.has_icon = row.has_icon;
  entry.data.handle = row.handle;
  entry.data.count = row.kind == SpaceOutlineRow::Kind::kSnoozeHeader ? row.snoozed_count : row.kind == SpaceOutlineRow::Kind::kFolder ? row.due_count : row.today_count;
  entry.data.chip = row.chip;
  entry.data.where = row.where;
  return entry;
}

bool RefreshOutlinePin(SpaceOutlineRow& row) {
  if (row.kind == SpaceOutlineRow::Kind::kSnoozed) {
    const OutlineEntry before = EntryOf(row);
    RefreshSnoozedRow(row);
    ReadOutlineFacts(row);
    return !(before == EntryOf(row));
  }
  if ((row.kind != SpaceOutlineRow::Kind::kPin && row.kind != SpaceOutlineRow::Kind::kToday && row.kind != SpaceOutlineRow::Kind::kFavorite) || !row.tab) return false;
  const OutlineEntry before = EntryOf(row);
  std::u16string title = row.kind == SpaceOutlineRow::Kind::kToday ? SpaceTodayRowTitle(row.tab.get()) : SpaceOutlinePinTitle(row.tab.get());
  if (!title.empty()) row.title = std::move(title);
  if (row.split) row.panes = SpaceRowPanes(row.tab.get());
  ReadOutlineFacts(row);
  return !(before == EntryOf(row));
}

// ---- A page's icon ----

PageIconFinder::PageIconFinder(base::RepeatingClosure found) : found_(std::move(found)) {}
PageIconFinder::~PageIconFinder() = default;

void PageIconFinder::Reset() {
  image_.reset();
  themify_ = false;
  key_.clear();
  tasks_.TryCancelAll();
}

void PageIconFinder::Look(Profile* profile, tabs::TabInterface* tab) {
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  if (!contents) {
    Reset();
    return;
  }
  if (auto* entry = contents->GetController().GetLastCommittedEntry(); entry && entry->GetFavicon().valid && !entry->GetFavicon().image.IsEmpty()) {
    image_ = entry->GetFavicon().image.AsImageSkia();
    key_ = "entry";
    TabUIHelper* helper = TabUIHelper::From(tab);
    themify_ = helper && helper->ShouldThemifyFavicon();
    return;
  }
  const GURL saved = SavedURL(contents);
  LookAddress(profile, saved.is_valid() ? saved : contents->GetVisibleURL());
}

void PageIconFinder::LookAddress(Profile* profile, const GURL& url) {
  if (!profile || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    Reset();
    return;
  }
  const std::string key = profile->GetPath().AsUTF8Unsafe() + "|" + url.spec();
  // The same address as before: what it has stays (or what is on its way).
  if (key == key_) return;
  Reset();
  key_ = key;
  if (const auto found = IconCache().Get(key); found != IconCache().end()) {
    image_ = found->second;
    return;
  }
  auto* service = FaviconServiceFactory::GetForProfile(profile, ServiceAccessType::EXPLICIT_ACCESS);
  if (!service) return;
  service->GetFaviconImageForPageURL(url, base::BindOnce(&PageIconFinder::OnImage, weak_.GetWeakPtr(), key), &tasks_);
}

void PageIconFinder::OnImage(const std::string& key, const favicon_base::FaviconImageResult& result) {
  if (result.image.IsEmpty()) return;
  IconCache().Put(key, result.image.AsImageSkia());
  // The view may have been given to another page since the lookup began.
  if (key != key_) return;
  image_ = result.image.AsImageSkia();
  found_.Run();
}

ui::ImageModel PageIconFinder::Model(SkColor ink) const {
  return image_ ? ui::ImageModel::FromImageSkia(*image_) : ui::ImageModel::FromVectorIcon(vector_icons::kGlobeIcon, ink, kIconSize);
}

void PageIconFinder::Paint(gfx::Canvas* canvas, const gfx::Rect& at, bool on_dark, const ThemeTokens& tokens, std::optional<SkColor> glyph) const {
  if (image_ || !glyph) {
    // (the icon of one of the browser's own pages takes the colour of the sidebar's icons where it would hardly show: tabs::ThemeFaviconForTab)
    const gfx::ImageSkia image = image_ && themify_ ? favicon::ThemeFavicon(*image_, SkColor(tokens.icon), SkColor(tokens.tab_selected), SkColor(tokens.frame)) : image_ ? *image_ : *ui::ResourceBundle::GetSharedInstance().GetNativeImageNamed(on_dark ? IDR_DEFAULT_FAVICON_DARK : IDR_DEFAULT_FAVICON).ToImageSkia();
    canvas->DrawImageInt(image, 0, 0, image.width(), image.height(), at.x(), at.y(), at.width(), at.height(), /*filter=*/true);
    return;
  }
  gfx::ScopedCanvas scoped(canvas);
  canvas->Translate(at.OffsetFromOrigin());
  gfx::PaintVectorIcon(canvas, vector_icons::kGlobeIcon, at.width(), *glyph);
}

// ---- One row ----

// The "-" or "x" at the end of a pin's row. It is always a child of the row, always laid out where it is, and only drawn while the pointer or the keyboard is on the row: nothing
// is shown or hidden, so the pointer arriving or leaving lays nothing out (the window's layout is not asked again). It is what assistive technology and the keyboard reach, as before.
class SidebarRowButton : public views::Button {
  METADATA_HEADER(SidebarRowButton, views::Button)
 public:
  SidebarRowButton(SidebarRowView* row, PressedCallback callback) : views::Button(std::move(callback)), row_(row) {
    // (no button yet: Configure makes it one)
    SetFocusBehavior(FocusBehavior::NEVER);
    GetViewAccessibility().SetIsIgnored(true);
  }
  // The button for `kind`, drawn in `color` and called `name`; none for kNone.
  void Configure(PinRowButton kind, SkColor color, const std::u16string& name = std::u16string()) {
    if (kind == kind_ && color == color_ && name == name_ && !icon_ && text_.empty()) return;
    kind_ = kind;
    icon_ = nullptr;
    text_.clear();
    color_ = color;
    name_ = name;
    GetViewAccessibility().SetName(name);
    SetTooltipText(name);
    SetReachable(reachable_);
    SchedulePaint();
  }
  // A button of the Snoozed section: a vector icon of `icon_size` (the slashed alarm clock that wakes a snoozed row), or a text (the header's "Wake All"); drawn in `color`, and in `accent` under
  // the pointer and when it has the keyboard.
  void ConfigureCustom(const gfx::VectorIcon* icon, int icon_size, std::u16string text, SkColor color, SkColor accent, const std::u16string& name) {
    if (kind_ == PinRowButton::kNone && icon == icon_ && icon_size == icon_size_ && text == text_ && color == color_ && accent == accent_ && name == name_) return;
    kind_ = PinRowButton::kNone;
    icon_ = icon;
    icon_size_ = icon_size;
    text_ = std::move(text);
    color_ = color;
    accent_ = accent;
    name_ = name;
    GetViewAccessibility().SetName(name);
    SetTooltipText(name);
    SetReachable(reachable_);
    SchedulePaint();
  }
  bool Active() const { return kind_ != PinRowButton::kNone || icon_ || !text_.empty(); }
  // Only a button that is drawn is a stop of the keyboard and a node of the accessibility tree (so a row is one stop of Tab, as in the sidebar).
  void SetReachable(bool reachable) {
    reachable_ = reachable;
    const bool on = reachable && Active();
    // The keyboard is on the button and it goes away (the pin's page was closed in another window, it was split): it stays with the row, and does not
    // go on to the next one (a view that cannot be focused any more passes the keyboard on).
    if (!on && HasFocus()) row_->RequestFocus();
    SetFocusBehavior(on ? views::PlatformStyle::kDefaultFocusBehavior : FocusBehavior::NEVER);
  }
  // A press on the button is the row's too: the row it belongs to is not given back to the pool between the press and the release.
  bool OnMousePressed(const ui::MouseEvent& event) override {
    held_ = views::Button::OnMousePressed(event);
    return held_;
  }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    held_ = false;
    views::Button::OnMouseReleased(event);
  }
  void OnMouseCaptureLost() override {
    held_ = false;
    views::Button::OnMouseCaptureLost();
  }
  bool held() const { return held_; }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    if (!Active() || !row_->ButtonDrawn()) return;
    if (icon_ || !text_.empty()) {
      const bool lit = GetState() == STATE_HOVERED || GetState() == STATE_PRESSED || HasFocus();
      const SkColor ink = lit ? accent_ : color_;
      if (!text_.empty()) {
        if (lit) {
          cc::PaintFlags wash;
          wash.setAntiAlias(true);
          wash.setColor(SkColorSetA(accent_, 36));
          canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), kRowRadius, wash);
        }
        canvas->DrawStringRectWithFlags(text_, RowFont(false), ink, GetLocalBounds(), gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
        if (HasFocus()) {
          cc::PaintFlags ring;
          ring.setAntiAlias(true);
          ring.setStyle(cc::PaintFlags::kStroke_Style);
          ring.setStrokeWidth(2);
          ring.setColor(accent_);
          gfx::RectF edge(GetLocalBounds());
          edge.Inset(1.f);
          canvas->DrawRoundRect(edge, kRowRadius, ring);
        }
        return;
      }
      gfx::ScopedCanvas scoped(canvas);
      canvas->Translate(gfx::Vector2d((width() - icon_size_) / 2, (height() - icon_size_) / 2));
      gfx::PaintVectorIcon(canvas, *icon_, icon_size_, ink);
      return;
    }
    if (GetState() == STATE_HOVERED || GetState() == STATE_PRESSED) {
      cc::PaintFlags disc;
      disc.setAntiAlias(true);
      disc.setColor(SkColorSetA(color_, static_cast<U8CPU>(255 * RowButtonHoverOpacity(color_))));
      canvas->DrawCircle(gfx::PointF(GetLocalBounds().CenterPoint()), std::min(width(), height()) / 2.f, disc);
    }
    gfx::ScopedCanvas scoped(canvas);
    canvas->Translate(gfx::Vector2d((width() - kIconSize) / 2, (height() - kIconSize) / 2));
    gfx::PaintVectorIcon(canvas, kind_ == PinRowButton::kUnload ? kRemoveIcon : vector_icons::kCloseIcon, kIconSize, color_);
  }
  void StateChanged(ButtonState old_state) override {
    views::Button::StateChanged(old_state);
    SchedulePaint();
  }
  void OnFocus() override {
    views::Button::OnFocus();
    // (this view is not in the tree: its virtual node is the one that has the keyboard)
    row_->FocusAX();
    SchedulePaint();
  }
  void OnBlur() override {
    views::Button::OnBlur();
    GetViewAccessibility().ClearActiveDescendant();
    SchedulePaint();
    // The keyboard moved on: the button stops being a stop unless the row is still hot.
    row_->UpdateButton();
  }

 private:
  raw_ptr<SidebarRowView> row_;
  bool reachable_ = false;
  bool held_ = false;
  std::u16string name_;
  PinRowButton kind_ = PinRowButton::kNone;
  raw_ptr<const gfx::VectorIcon> icon_ = nullptr;
  int icon_size_ = 0;
  std::u16string text_;
  SkColor color_ = SK_ColorBLACK;
  SkColor accent_ = SK_ColorBLACK;
};
BEGIN_METADATA(SidebarRowButton)
END_METADATA

SidebarRowView::SidebarRowView(SidebarRowList* list, bool folder) : list_(list), folder_(folder) {
  SetFocusBehavior(views::PlatformStyle::kDefaultFocusBehavior);
  GetViewAccessibility().SetRole(ax::mojom::Role::kButton);
  GetViewAccessibility().SetDefaultActionVerb(ax::mojom::DefaultActionVerb::kPress);
  // The list's virtual children stand for the rows (SidebarRowList::SyncAX); a row is in the tree itself only while it has the keyboard.
  GetViewAccessibility().SetIsIgnored(true);
  if (!folder_) {
    button_view_ = AddChildView(std::make_unique<SidebarRowButton>(
        this, base::BindRepeating(&SidebarRowView::PressButton, base::Unretained(this))));
    // The pointer moving from the row onto its button is still on the row.
    SetNotifyEnterExitOnChild(true);
  }
  set_context_menu_controller(this);
}

SidebarRowView::~SidebarRowView() { RenameRowRemoved(this); }

void SidebarRowView::AddedToWidget() {
  views::View::AddedToWidget();
  if (!key_.empty()) RenameRowAdded(this);
}

views::View* SidebarRowView::RenameView() { return this; }

// (asked at any time, also while the list is given other rows and this view's place is not told yet)
bool SidebarRowView::Bound() const {
  return !key_.empty() && index_ < list_->rows().size() && list_->keys()[index_] == key_;
}

RenameRow::Title SidebarRowView::RenameTitle() {
  if (!Bound()) return Title();
  return {row().title, RowFont(folder_), TitleInk()};
}

// A page on its own that is one of the Space's pins or Today tabs (a page of a split view, a snoozed row and a pin that is no tab yet are not renamed here, as in the sidebar).
tabs::TabInterface* SidebarRowView::RenameTab() {
  if (!Bound() || folder_ || (row().kind != SpaceOutlineRow::Kind::kPin && row().kind != SpaceOutlineRow::Kind::kToday) || !row().tab || row().tab->IsSplit()) return nullptr;
  return row().tab.get();
}

std::string SidebarRowView::RenameFolder() { return folder_ && Bound() ? row().id : std::string(); }

gfx::Rect SidebarRowView::RenameArea() {
  if (!Bound()) return gfx::Rect();
  const int start = Shape().icon + kIconSize + (folder_ ? kFolderTitleGap : kIconGap);
  const int end = HasEndButton() ? ButtonRect().x() - 2 : Highlight().right() - 6;
  return gfx::Rect(start, 0, std::max(0, end - start), BodyHeight());
}

void SidebarRowView::SetRenamePrefix(std::optional<std::u16string> prefix) {
  rename_prefix_ = std::move(prefix);
  elided_.clear();
  SchedulePaint();
  list_->RenameFieldChanged(rename_prefix_.has_value());
}

// The view stands for another row now, or for none.
void SidebarRowView::ForgetRenamePrefix() {
  if (!rename_prefix_) return;
  rename_prefix_.reset();
  list_->RenameFieldChanged(false);
}

const SpaceOutlineRow& SidebarRowView::row() const {
  return list_->rows()[index_];
}

void SidebarRowView::Bind(size_t index, bool reset) {
  index_ = index;
  const SpaceOutlineRow& data = list_->rows()[index];
  const bool other_row = key_ != list_->keys()[index];
  if (other_row && Renaming()) RenameRowRemoved(this, /*view_stays=*/true);
  if (other_row) ForgetRenamePrefix();
  key_ = list_->keys()[index];
  elided_.clear();
  if (reset) {
    hot_ = pressed_ = focus_visible_ = false;
    press_.reset();
    icons_.clear();
  }
  SetFocusBehavior(views::PlatformStyle::kDefaultFocusBehavior);
  SetTooltipText(data.title);
  button_ = PinRowButton::kNone;
  end_ = EndButton::kNone;
  switch (data.kind) {
    case SpaceOutlineRow::Kind::kFolder:
      SetFolderOpen(list_->IsOpen(data.id));
      break;
    case SpaceOutlineRow::Kind::kPin:
      GetViewAccessibility().SetName(u"Open pin: " + data.title);
      // (a due pin's row has "Due" there, and no button, as in the sidebar)
      if (data.tab && data.chip.empty()) button_ = PinRowButtonOf(data.tab.get());
      LoadIcons();
      break;
    case SpaceOutlineRow::Kind::kPending:
      // (with an address: a pin its Profile keeps while it has no window)
      GetViewAccessibility().SetName((data.address.empty() ? u"Open imported page: " : u"Open pin: ") + data.title);
      if (!data.address.empty()) LoadIcons();
      break;
    case SpaceOutlineRow::Kind::kToday:
      GetViewAccessibility().SetName(u"Open tab: " + data.title);
      // The "x" at its end closes the page (into the Archive).
      if (data.tab) button_ = PinRowButton::kRemove;
      LoadIcons();
      break;
    case SpaceOutlineRow::Kind::kDivider:
      // Clear is the row itself: with nothing in Today there is nothing to clear, and the row is not a stop of the keyboard.
      GetViewAccessibility().SetName(data.today_count > 0 ? u"Clear Today" : u"Today");
      SetFocusBehavior(data.today_count > 0 ? views::PlatformStyle::kDefaultFocusBehavior : FocusBehavior::NEVER);
      SetTooltipText(std::u16string());
      break;
    case SpaceOutlineRow::Kind::kNewTab:
      GetViewAccessibility().SetName(u"New Tab");
      break;
    case SpaceOutlineRow::Kind::kFavorite:  // (a tile: card_favorites.h)
      break;
    case SpaceOutlineRow::Kind::kSnoozeHeader: {
      // The line folds the section (a click, Return, Space; Right and Left); "Wake All" at its end is the row's button.
      const bool open = list_->IsOpen(data.id);
      GetViewAccessibility().SetName((open ? u"Collapse Snoozed tabs, " : u"Expand Snoozed tabs, ") + base::NumberToString16(data.snoozed_count));
      if (open) GetViewAccessibility().SetIsExpanded();
      else GetViewAccessibility().SetIsCollapsed();
      SetTooltipText(std::u16string());
      if (data.snoozed_count > 0) end_ = EndButton::kWakeAll;
      break;
    }
    case SpaceOutlineRow::Kind::kSnoozed:
      GetViewAccessibility().SetName(u"Open snoozed tab: " + data.title + (data.chip.empty() ? u"" : u", " + data.chip + u" left"));
      // The time left is the row's end; the slashed alarm clock (wake) takes its place while the pointer or the keyboard is on the row.
      if (data.tab) end_ = EndButton::kWake;
      LoadIcons();
      break;
  }
  if (button_view_) ConfigureButton();
  SchedulePaint();
  // (a name that waits for its row, a new folder's or one whose row was built again, finds it here)
  if (other_row && GetWidget()) RenameRowAdded(this);
}

// The end button as this row has it: a pin's "-" or "x", a snoozed row's wake, the Snoozed header's "Wake All"; none for the rest.
void SidebarRowView::ConfigureButton() {
  const ThemeTokens& tokens = list_->tokens();
  const SpaceOutlineRow& data = row();
  if (end_ == EndButton::kWake) {
    button_view_->ConfigureCustom(&kAlarmClockOffIcon, kWakeIconSize, std::u16string(), SkColor(tokens.tab_text), SkColor(tokens.accent), RowButtonName(data, button_));
  } else if (end_ == EndButton::kWakeAll) {
    button_view_->ConfigureCustom(nullptr, 0, std::u16string(kWakeAllLabel), SkColor(tokens.tab_text), SkColor(tokens.accent), RowButtonName(data, button_));
  } else {
    button_view_->Configure(button_, SkColor(tokens.tab_text), RowButtonName(data, button_));
  }
  button_view_->SetBoundsRect(HasEndButton() ? ButtonRect() : gfx::Rect());
  UpdateButton();
}

bool SidebarRowView::RefreshButtonKind() {
  if (!button_view_ || row().kind != SpaceOutlineRow::Kind::kPin || !row().tab) return false;
  const PinRowButton kind = row().chip.empty() ? PinRowButtonOf(row().tab.get()) : PinRowButton::kNone;
  if (kind == button_) return false;
  button_ = kind;
  ConfigureButton();
  SchedulePaint();
  return true;
}

bool SidebarRowView::Pressed() const {
  return pressed_ || press_.has_value() || (button_view_ && button_view_->held());
}

void SidebarRowView::UpdateButton() {
  if (button_view_) button_view_->SetReachable(ButtonDrawn());
}

void SidebarRowView::Park() {
  RenameRowRemoved(this, /*view_stays=*/true);
  ForgetRenamePrefix();
  rename_press_ = false;
  key_.clear();
  icons_.clear();
  hot_ = pressed_ = false;
  press_.reset();
  button_ = PinRowButton::kNone;
  end_ = EndButton::kNone;
  if (button_view_) {
    button_view_->Configure(PinRowButton::kNone, SK_ColorBLACK);
    button_view_->SetReachable(false);
    button_view_->SetBoundsRect(gfx::Rect());
  }
  SetFocusBehavior(FocusBehavior::NEVER);
  SetBoundsRect(gfx::Rect());
}

void SidebarRowView::Layout(PassKey) {
  if (button_view_) button_view_->SetBoundsRect(HasEndButton() ? ButtonRect() : gfx::Rect());
}

void SidebarRowView::PressButton(const ui::Event& event) {
  if (end_ != EndButton::kNone) {
    // (the later click of a double click would wake the row that moved up under the pointer)
    if (event.IsMouseEvent() && event.AsMouseEvent()->GetClickCount() > 1) return;
    if (end_ == EndButton::kWakeAll) {
      if (list_->hooks().wake_all) list_->hooks().wake_all.Run();
    } else if (list_->hooks().wake_row) {
      // (a copy: waking the pin gives the list other rows)
      const SpaceOutlineRow copy = row();
      list_->hooks().wake_row.Run(copy);
    }
    return;
  }
  if (!row().tab || button_ == PinRowButton::kNone) return;
  if (row().kind == SpaceOutlineRow::Kind::kToday) {
    // (the later click of a double click would close the row that moved up under the pointer)
    if (event.IsMouseEvent() && event.AsMouseEvent()->GetClickCount() > 1) return;
    if (!list_->hooks().close_row) return;
    // (a copy: closing the page gives the list other rows)
    const SpaceOutlineRow copy = row();
    list_->hooks().close_row.Run(copy);
    return;
  }
  PressPinRowButton(row().tab.get(), event, button_);
}

void SidebarRowView::SetFolderOpen(bool open) {
  if (!folder_) return;
  const std::u16string& title = row().title;
  GetViewAccessibility().SetName((open ? u"Collapse folder: " : u"Expand folder: ") + title);
  if (open) GetViewAccessibility().SetIsExpanded();
  else GetViewAccessibility().SetIsCollapsed();
  SchedulePaint();
}

ui::ImageModel SidebarRowView::IconModel() const {
  const ThemeTokens& tokens = list_->tokens();
  if (folder_)
    return ui::ImageModel::FromVectorIcon(list_->IsOpen(row().id) ? vector_icons::kFolderOpenIcon : vector_icons::kFolderFlippableIcon,
                                          SkColor(tokens.tab_text), kIconSize);
  return icons_.empty() ? ui::ImageModel::FromVectorIcon(vector_icons::kGlobeIcon, SkColor(tokens.tab_text), kIconSize) : icons_.front()->Model(SkColor(tokens.tab_text));
}

void SidebarRowView::RefreshIcons() {
  if (icons_.empty()) return;
  LoadIcons();
  SchedulePaint();
}

// The icon of each page of the row.
void SidebarRowView::LoadIcons() {
  const SpaceOutlineRow& data = row();
  const size_t pages = std::max<size_t>(1, data.panes.size());
  while (icons_.size() > pages) icons_.pop_back();
  while (icons_.size() < pages) icons_.push_back(std::make_unique<PageIconFinder>(base::BindRepeating(&views::View::SchedulePaint, base::Unretained(this))));
  for (size_t i = 0; i < pages; ++i) {
    // (a pin that no window holds is known by its address)
    if (!data.tab && !data.address.empty()) icons_[i]->LookAddress(list_->profile().get(), GURL(data.address));
    else icons_[i]->Look(list_->profile().get(), data.panes.empty() ? data.tab.get() : data.panes[i].tab.get());
  }
}

// Where the row's parts are: a snoozed pin's row is one of the folders' (FolderPinButton), in a list of their margin.
SidebarRowShape SidebarRowView::Shape() const {
  const SpaceOutlineRow& data = row();
  if (data.kind == SpaceOutlineRow::Kind::kSnoozed) return {kSidebarListInset, kSidebarListInset, false};
  return data.kind == SpaceOutlineRow::Kind::kFolder || data.kind == SpaceOutlineRow::Kind::kPin || data.kind == SpaceOutlineRow::Kind::kPending ? SidebarRowShapeFor(folder_, data.depth) : SidebarRowShape();
}

SidebarRowView::PageCells SidebarRowView::Cells() const {
  const bool tab_row = Shape().loose;
  const int panes = std::max(1, static_cast<int>(row().panes.size())), from = tab_row ? 0 : Shape().icon, gap = tab_row ? kTabPaneGap : kPaneGap;
  const int room = std::max(0, (ButtonDrawn() ? ButtonRect().x() - gap : width()) - from);
  return {from, std::max(0, (room - gap * (panes - 1)) / panes), gap, from + room};
}

int SidebarRowView::BodyHeight() const {
  return row().where.empty() ? height() : std::min(height(), list_->RowHeight());
}

gfx::Rect SidebarRowView::Highlight() const {
  const int start = Shape().start;
  return gfx::Rect(start, 0, std::max(0, width() - start), BodyHeight());
}

gfx::Rect SidebarRowView::ButtonRect() const {
  const bool loose = row().list.empty() && (row().kind == SpaceOutlineRow::Kind::kPin || row().kind == SpaceOutlineRow::Kind::kToday);
  const int end = std::max(0, Highlight().right() - (loose ? kLooseRowButtonEnd : kFolderRowButtonEnd));
  // (the child's own bounds are in the row's own order: the view mirrors them in a right-to-left window)
  if (end_ == EndButton::kWakeAll) {
    const int w = WakeAllWidth(width());
    return gfx::Rect(std::max(0, width() - w), 0, w, height());
  }
  const int size = end_ == EndButton::kWake ? kWakeButtonSize : kButtonSize;
  return gfx::Rect(std::max(0, end - size), (BodyHeight() - size) / 2, size, size);
}

// The pin's "-" or "x", at the trailing end while the pointer or the keyboard is on the row. It is always where it is; it is only drawn (or not): no layout changes when the pointer arrives.
bool SidebarRowView::ButtonDrawn() const {
  const bool hot = hot_ || pressed_ || HasFocus() || (button_view_ && button_view_->HasFocus());
  if (end_ != EndButton::kNone) return hot;
  // (a view that was given back has no button, and no row to ask: the pointer's leaving still comes to it)
  if (button_ == PinRowButton::kNone) return false;
  // The tab in front shows its close button all the time, as in the sidebar; so does a pin its "-".
  if (row().kind == SpaceOutlineRow::Kind::kToday && row().active) return true;
  return PinRowButtonDrawn(button_, row().active, hot, /*collapsed=*/false);
}

gfx::Size SidebarRowView::CalculatePreferredSize(const views::SizeBounds&) const {
  return gfx::Size(0, list_->RowHeight());  // (the list gives each row its own)
}

// Where "↓ Clear" is on the divider (at its end, where the sidebar's own Today line has it), as it shows.
gfx::Rect SidebarRowView::ClearRect() const {
  const int width_of_label = gfx::GetStringWidth(std::u16string(kClearLabel), RowFont(false)) + 2 * kClearPad;
  const int w = std::min(width_of_label, std::max(0, width() - 2 * kLead));
  return GetMirroredRect(gfx::Rect(std::max(0, width() - kTail - w), 0, w, height()));
}

// "↓ Clear" shows while the pointer or the keyboard is on the line and Today has something to clear.
bool SidebarRowView::ClearShown() const {
  return row().kind == SpaceOutlineRow::Kind::kDivider && row().today_count > 0 && (hot_ || HasFocus());
}

// The divider: a thin line the width of the list, in the card's text colour; while "↓ Clear" shows the line stops short of it.
void SidebarRowView::PaintDivider(gfx::Canvas* canvas) {
  const ThemeTokens& tokens = list_->tokens();
  const gfx::Rect local = GetLocalBounds();
  const bool clear = ClearShown();
  const gfx::Rect label = ClearRect();
  const int mid = local.height() / 2;
  // (in the row's own order: the start is the left in a left-to-right window)
  const int end = clear ? std::max(0, width() - kTail - label.width() - kClearPad) : width();
  canvas->FillRect(GetMirroredRect(gfx::Rect(0, mid, end, 1)), SkColor(tokens.separator));
  if (!clear) return;
  canvas->DrawStringRectWithFlags(std::u16string(kClearLabel), RowFont(false), SkColor(tokens.tab_text), label,
                                  gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  if (HasFocus() && focus_visible_) {
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(2);
    ring.setColor(SkColor(tokens.accent));
    gfx::RectF edge(label);
    edge.Inset(1.f);
    canvas->DrawRoundRect(edge, kRowRadius, ring);
  }
}

// The Snoozed header: the fold and the label ("▾ Snoozed  3") at the start, a line like Today's under the same look, and "Wake All" at the end while the pointer or the keyboard is on the line
// (the row's end button draws it; the line stops short of it).
void SidebarRowView::PaintSnoozeHeader(gfx::Canvas* canvas) {
  const ThemeTokens& tokens = list_->tokens();
  const SpaceOutlineRow& data = row();
  const gfx::Rect local = GetLocalBounds();
  const std::u16string text = SnoozedHeaderText(static_cast<size_t>(data.snoozed_count), list_->IsOpen(data.id));
  // (a plain button and a separator, as SnoozedHeaderBar lays them out)
  const gfx::FontList& font = RowFont(false);
  const int label_w = std::min(gfx::GetStringWidth(text, font), std::max(0, local.width() - 2 * (kLead + kClearPad)));
  const gfx::Rect label = GetMirroredRect(gfx::Rect(kLead + kClearPad, 0, label_w, local.height()));
  canvas->DrawStringRectWithFlags(text, font, list_->LabelColor(), label, gfx::Canvas::DefaultCanvasTextAlignment() | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  const int start = kLead + 2 * kClearPad + label_w + 6;
  const int end = ButtonDrawn() ? std::max(start, ButtonRect().x() - 8) : local.width() - 4;
  if (end > start) canvas->FillRect(GetMirroredRect(gfx::Rect(start, local.height() / 2, end - start, 1)), SkColor(tokens.separator));
  if (HasFocus() && focus_visible_) {
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(2);
    ring.setColor(SkColor(tokens.accent));
    gfx::RectF edge(local);
    edge.Inset(1.f);
    canvas->DrawRoundRect(edge, kRowRadius, ring);
  }
}

// A snoozed row's end while its wake button is not drawn: the alarm clock and the time left ("15h"); or "Due", on its own ground, on a pin in a folder. As the sidebar's rows show them
// (SnoozeRowIndicator). `text_end` is where the title may reach.
void SidebarRowView::PaintSnoozeIndicator(gfx::Canvas* canvas, int* text_end) {
  const ThemeTokens& tokens = list_->tokens();
  const SpaceOutlineRow& data = row();
  static const base::NoDestructor<gfx::FontList> small(gfx::FontList().DeriveWithSizeDelta(-1));
  const int chip_w = data.chip.empty() ? 0 : gfx::GetStringWidth(data.chip, *small);
  const int w = kClockSize + (chip_w ? kClockGap + chip_w : 0);
  const bool due = data.kind != SpaceOutlineRow::Kind::kSnoozed;
  const int pad = due ? 4 : 0;
  const int start = std::max(0, Highlight().right() - kTail - pad - w);
  const SkColor ink = SkColor(tokens.tab_text);
  if (due) {
    cc::PaintFlags ground;
    ground.setAntiAlias(true);
    ground.setColor(list_->colors().due_chip);
    canvas->DrawRoundRect(gfx::RectF(GetMirroredRect(gfx::Rect(start - pad, (BodyHeight() - kDueChipHeight) / 2, w + 2 * pad, kDueChipHeight))), 6, ground);
  }
  gfx::Rect clock = GetMirroredRect(gfx::Rect(start, (BodyHeight() - kClockSize) / 2, kClockSize, kClockSize));
  {
    gfx::ScopedCanvas scoped(canvas);
    canvas->Translate(clock.OffsetFromOrigin());
    gfx::PaintVectorIcon(canvas, kAlarmClockIcon, kClockSize, ink);
  }
  if (chip_w)
    canvas->DrawStringRectWithFlags(data.chip, *small, ink, GetMirroredRect(gfx::Rect(start + kClockSize + kClockGap, 0, chip_w, BodyHeight())),
                                    gfx::Canvas::DefaultCanvasTextAlignment() | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  *text_end = std::max(0, Highlight().right() - kChipRoom);
}

void SidebarRowView::OnPaint(gfx::Canvas* canvas) {
  const SpaceOutlineRow& data = row();
  const ThemeTokens& tokens = list_->tokens();
  const gfx::Rect local(0, 0, width(), BodyHeight());
  if (data.kind == SpaceOutlineRow::Kind::kDivider) {
    PaintDivider(canvas);
    return;
  }
  if (data.kind == SpaceOutlineRow::Kind::kSnoozeHeader) {
    PaintSnoozeHeader(canvas);
    return;
  }
  if (data.kind == SpaceOutlineRow::Kind::kNewTab) {
    PaintNewTab(canvas);
    return;
  }
  const SidebarRowShape shape = Shape();
  const float radius = shape.loose ? GetLayoutConstant(LayoutConstant::kVerticalTabCornerRadius) : kRowRadius;
  const gfx::Rect highlight = GetMirroredRect(Highlight());
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  // A page that is not loaded, drawn dimmer with all that is on its row (the pointer's highlight is not).
  if (data.alpha != 255) canvas->SaveLayerAlpha(data.alpha);
  // The page in front, and the other selected ones, as the sidebar marks them.
  if (data.active || data.selected) {
    flags.setColor(SkColor(tokens.tab_selected));
    canvas->DrawRoundRect(gfx::RectF(highlight), radius, flags);
  }
  const SkColor ink = TitleInk();
  const bool button = ButtonDrawn();
  // A tab's own row is laid out as its TabView does it (tab_view_vertical_layout.cc): kLead at both ends, the button, the alert and the title each kTabGap from the next. The rows of folders are
  // plain buttons.
  const bool tab_row = shape.loose;
  int text_end = tab_row ? width() - kLead - (button ? kIconSize + kTabGap : 0) : button ? ButtonRect().x() - 2 : Highlight().right();
  if (!button && !data.chip.empty()) PaintSnoozeIndicator(canvas, &text_end);
  // The page's speaker (or camera, ...), at the end, before the button.
  if (!tab_row && !button && data.panes.empty() && data.alert >= 0) text_end -= kFolderRowAlertEnd;
  PaintAlert(canvas, data.alert, data.active, ink, &text_end);
  if (folder_) {
    const gfx::Rect icon_at = GetMirroredRect(gfx::Rect(shape.icon, (local.height() - kIconSize) / 2, kIconSize, kIconSize));
    {
      gfx::ScopedCanvas scoped(canvas);
      canvas->Translate(icon_at.OffsetFromOrigin());
      gfx::PaintVectorIcon(canvas, list_->IsOpen(data.id) ? vector_icons::kFolderOpenIcon : vector_icons::kFolderFlippableIcon, kIconSize, ink);
    }
    if (data.due_count > 0) {
      // "2 due" in the accent colour, open or shut, as the sidebar's folders say it.
      const std::u16string due = base::NumberToString16(data.due_count) + u" due";
      static const base::NoDestructor<gfx::FontList> small(gfx::FontList().DeriveWithSizeDelta(-2));
      const int w = gfx::GetStringWidth(due, *small) + 14;
      const gfx::Rect pill = GetMirroredRect(gfx::Rect(Highlight().right() - 2 - w, (local.height() - kDuePillHeight) / 2, w, kDuePillHeight));
      flags.setColor(list_->colors().due);
      canvas->DrawRoundRect(gfx::RectF(pill), 9, flags);
      canvas->DrawStringRectWithFlags(due, *small, list_->colors().on_due, pill, gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
      text_end = Highlight().right() - 2 - w - 4;
    }
    // Shut, it shows what the pins in it do that have no row in view: the speaker where a pin's is, the dot on its icon.
    const PageMarks marks = list_->FolderMarksAt(index_);
    if (marks.alert >= 0) {
      if (!data.due_count) text_end -= kFolderRowAlertEnd + (FolderRowOverhangs(true, data.depth) ? kFolderRowOverhang : 0);
      PaintAlert(canvas, marks.alert, /*active=*/false, ink, &text_end);
    }
    if (marks.attention) PaintAttentionDot(canvas, RowIconDot(icon_at.x(), icon_at.y(), base::i18n::IsRTL()), AttentionRedFor(tokens.dark), SkColor(tokens.frame));
  }
  if (const int panes = static_cast<int>(data.panes.size()); panes < 2) {
    PaintPage(canvas, 0, shape.icon, text_end - (tab_row ? kTabGap : 0), ink);
  } else {
    // A split view is its pages side by side, each with its icon and title, and a thin line between two (SplitTabView, FolderSplitRow). The row's button takes its room after them all.
    const auto [from, cell, gap, last_end] = Cells();
    for (int i = 0; i < panes; ++i) {
      const int x = from + i * (cell + gap), end = i + 1 < panes ? x + cell : last_end;
      int page_end = tab_row ? std::min(end - kLead, text_end) : end;
      const SpaceRowPane& page = data.panes[static_cast<size_t>(i)];
      PaintAlert(canvas, page.alert, page.tab && page.tab->IsActivated(), ink, &page_end);
      PaintPage(canvas, static_cast<size_t>(i), x + (tab_row ? kLead : 0), page_end - (tab_row ? kTabGap : 0), ink);
      if (i) canvas->FillRect(GetMirroredRect(gfx::Rect(x - gap / 2, (local.height() - kPaneLine) / 2, 1, kPaneLine)), SkColorSetA(ink, tokens.increase_contrast ? 0xB0 : 0x4D));
    }
  }
  if (!data.where.empty()) {
    // The folder it wakes to, in the small print of the sidebar's own label under the row.
    static const base::NoDestructor<gfx::FontList> small(gfx::FontList().DeriveWithSizeDelta(-2));
    const gfx::Rect at(kSnoozedWhereStart, BodyHeight() + list_->RowGap(), std::max(0, width() - kSnoozedWhereStart), kSmallLabelHeight);
    canvas->DrawStringRectWithFlags(gfx::ElideText(data.where, *small, static_cast<float>(at.width()), gfx::ELIDE_TAIL), *small, SkColor(tokens.tab_text), GetMirroredRect(at),
                                    gfx::Canvas::DefaultCanvasTextAlignment() | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }
  if (data.alpha != 255) canvas->Restore();
  // The row under the pointer, as the sidebar's rows are highlighted (crescent/split_row.h).
  if (TabRowHoverShows(hot_ || pressed_, data.active, /*favorite=*/false)) {
    flags.setColor(SkColorSetA(tokens.tab_text, SplitRowHoverAlpha(tokens.increase_contrast)));
    canvas->DrawRoundRect(gfx::RectF(highlight), radius, flags);
  }
  if (HasFocus() && focus_visible_) {
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(2);
    ring.setColor(SkColor(tokens.accent));
    gfx::RectF edge(highlight);
    edge.Inset(1.f);
    canvas->DrawRoundRect(edge, radius, ring);
  }
}

SkColor SidebarRowView::TitleInk() const {
  const SpaceOutlineRow& data = row();
  const ThemeTokens& tokens = list_->tokens();
  if (data.active || data.selected) return SkColor(tokens.tab_selected_text);
  // (a pin in a folder, or asleep, is a plain button in the sidebar, with a button's text)
  return !folder_ && !Shape().loose ? list_->LabelColor() : SkColor(tokens.tab_text);
}

void SidebarRowView::PaintAlert(gfx::Canvas* canvas, int shown, bool active, SkColor ink, int* end) {
  if (shown < 0) return;
  const auto alert = static_cast<tabs::TabAlert>(shown);
  const auto color = list_->colors().alerts.find(tabs::GetAlertIndicatorColor(alert, active, !GetWidget() || GetWidget()->ShouldPaintAsActive()));
  const gfx::Rect at(*end - kIconSize, (BodyHeight() - kIconSize) / 2, kIconSize, kIconSize);
  gfx::ScopedCanvas scoped(canvas);
  canvas->Translate(GetMirroredRect(at).OffsetFromOrigin());
  gfx::PaintVectorIcon(canvas, tabs::GetAlertIcon(alert), kIconSize, color == list_->colors().alerts.end() ? ink : color->second);
  *end = at.x() - (Shape().loose ? kTabGap : kIconGap);
}

void SidebarRowView::PaintPage(gfx::Canvas* canvas, size_t pane, int x, int end, SkColor ink) {
  const SpaceOutlineRow& data = row();
  const ThemeTokens& tokens = list_->tokens();
  if (!folder_) {
    const gfx::Rect at = GetMirroredRect(gfx::Rect(x, (BodyHeight() - kIconSize) / 2, kIconSize, kIconSize));
    const bool marked = data.active || data.selected;
    const bool label = !marked && (!data.list.empty() || data.kind == SpaceOutlineRow::Kind::kSnoozed);
    const bool on_dark = marked ? color_utils::IsDark(SkColor(tokens.tab_selected)) : tokens.dark;
    const std::optional<SkColor> glyph = label ? std::optional<SkColor>(SkColor(tokens.icon)) : std::nullopt;
    if (pane < icons_.size()) icons_[pane]->Paint(canvas, at, on_dark, tokens, glyph);
    else PageIconFinder(base::DoNothing()).Paint(canvas, at, on_dark, tokens, glyph);
    if (data.panes.empty() ? data.attention : data.panes[pane].attention)
      PaintAttentionDot(canvas, RowIconDot(at.x(), at.y(), base::i18n::IsRTL()), AttentionRedFor(tokens.dark),
                        data.active || data.selected ? SkColor(tokens.tab_selected) : SkColor(tokens.frame));
  }
  const int gap = folder_ ? kFolderTitleGap : kIconGap;
  const gfx::Rect text_at = GetMirroredRect(gfx::Rect(x + kIconSize + gap, 0, std::max(0, end - x - kIconSize - gap), BodyHeight()));
  if (text_at.IsEmpty()) return;
  const gfx::FontList& font = RowFont(folder_);
  if (rename_prefix_) {
    // The name field stands where the name was; what comes before the name (a pin's emoji) stays.
    canvas->DrawStringRectWithFlags(*rename_prefix_, font, ink, text_at, gfx::Canvas::DefaultCanvasTextAlignment() | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    return;
  }
  if (!folder_ && Shape().loose) {
    // The title of a tab fades out (TabTitle), where a folder's rows end in an ellipsis.
    auto text = gfx::RenderText::CreateRenderText();
    text->SetFontList(font);
    text->SetText(data.panes.empty() ? data.title : data.panes[pane].title);
    text->SetElideBehavior(gfx::FADE_TAIL);
    text->SetHorizontalAlignment(gfx::ALIGN_TO_HEAD);
    text->SetVerticalAlignment(gfx::ALIGN_MIDDLE);
    text->SetColor(ink);
    text->set_subpixel_rendering_suppressed(true);
    text->SetDisplayRect(text_at);
    text->Draw(canvas);
    return;
  }
  if (elided_.size() <= pane) elided_.resize(pane + 1);
  Elided& elided = elided_[pane];
  if (elided.width != text_at.width()) {
    elided.text = gfx::ElideText(data.panes.empty() ? data.title : data.panes[pane].title, font, static_cast<float>(text_at.width()), gfx::ELIDE_TAIL);
    elided.width = text_at.width();
  }
  canvas->DrawStringRectWithFlags(elided.text, font, ink, text_at, gfx::Canvas::DefaultCanvasTextAlignment() | gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

// Today's first row, as the sidebar's own paints itself (tab_strip_buttons.cc TodayNewTabButton).
void SidebarRowView::PaintNewTab(gfx::Canvas* canvas) {
  const ThemeTokens& tokens = list_->tokens();
  const bool lit = hot_ || pressed_;
  const float radius = GetLayoutConstant(LayoutConstant::kVerticalTabCornerRadius);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  if (lit) {
    flags.setColor(SkColorSetA(tokens.tab_text, pressed_ ? SplitPartHighlightAlpha(tokens.increase_contrast) : SplitRowHoverAlpha(tokens.increase_contrast)));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), radius, flags);
  }
  const SkColor ink = SkColorSetA(tokens.tab_text, SkColorGetA(tokens.tab_text) * NewTabRowInkAlpha(lit || HasFocus(), tokens.increase_contrast) / 0xFF);
  const gfx::Rect icon = GetMirroredRect(gfx::Rect(kLead + (kIconSize - kNewTabIcon) / 2, (height() - kNewTabIcon) / 2, kNewTabIcon, kNewTabIcon));
  {
    gfx::ScopedCanvas scoped(canvas);
    canvas->Translate(icon.OffsetFromOrigin());
    gfx::PaintVectorIcon(canvas, kAddIcon, kNewTabIcon, ink);
  }
  const int x = kLead + kIconSize + kIconGap;
  canvas->DrawStringRectWithFlags(row().title, RowFont(false), ink, GetMirroredRect(gfx::Rect(x, 0, std::max(0, width() - x - kLead), height())),
                                  gfx::Canvas::DefaultCanvasTextAlignment() | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  if (HasFocus() && focus_visible_) {
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(2);
    flags.setColor(SkColor(tokens.accent));
    gfx::RectF edge(GetLocalBounds());
    edge.Inset(1.f);
    canvas->DrawRoundRect(edge, radius, flags);
  }
}

// A click on a pin shows its Space and the tab; a click on an imported pin that waits shows the Space; a click on a folder opens or shuts it here, in the card.
void SidebarRowView::Activate() {
  if (!list_->hooks().activate) return;
  // (a copy: what the owner does may give the list other rows)
  const SpaceOutlineRow copy = row();
  // The divider's click is Clear: with nothing in Today there is none.
  if (copy.kind == SpaceOutlineRow::Kind::kDivider && copy.today_count == 0) return;
  list_->hooks().activate.Run(copy);
}

bool SidebarRowView::OnMousePressed(const ui::MouseEvent& event) {
  press_.reset();
  if (!event.IsOnlyLeftMouseButton()) return false;
  // The divider is no row to lift: only its "↓ Clear" takes the press.
  if (row().kind == SpaceOutlineRow::Kind::kDivider) return ClearShown() && ClearRect().Contains(event.location());
  RowPress click;
  click.left_only = true;
  click.click_count = event.GetClickCount();
  click.modifier = event.IsShiftDown() || event.IsControlDown() || event.IsAltDown() || event.IsCommandDown();
  const bool second = IsSecondPressOnRow(this, click.click_count);
  rename_press_ = second && PressStartsRename(click);
  // The press shows at once: the row is painted pressed inside this event; what the click does follows its release.
  pressed_ = true;
  const bool draggable = row().kind != SpaceOutlineRow::Kind::kPending && row().kind != SpaceOutlineRow::Kind::kDivider && row().kind != SpaceOutlineRow::Kind::kSnoozeHeader &&
                         row().kind != SpaceOutlineRow::Kind::kNewTab;
  if (draggable) press_ = event.location();
  if (list_->hooks().pressed) list_->hooks().pressed.Run(draggable);
  focus_visible_ = false;
  SchedulePaint();
  return true;
}

bool SidebarRowView::OnMouseDragged(const ui::MouseEvent& event) {
  if (press_ && list_->hooks().dragged && list_->hooks().dragged.Run(this, row(), *press_, event)) return true;
  const bool inside = HitTestPoint(event.location());
  if (inside != pressed_) {
    pressed_ = inside;
    SchedulePaint();
  }
  return true;
}

void SidebarRowView::OnMouseReleased(const ui::MouseEvent& event) {
  const bool had_press = press_.has_value();
  const bool rename = std::exchange(rename_press_, false);
  press_.reset();
  pressed_ = false;
  SchedulePaint();
  if (had_press && list_->hooks().released && list_->hooks().released.Run(this, event)) return;
  if (!event.IsLeftMouseButton() || !HitTestPoint(event.location())) return;
  if (row().kind == SpaceOutlineRow::Kind::kDivider && !ClearRect().Contains(event.location())) return;
  if ((event.IsShiftDown() || IsSelectionModifierDown(event)) && (row().kind == SpaceOutlineRow::Kind::kPin || row().kind == SpaceOutlineRow::Kind::kToday) && row().tab && list_->hooks().select) {
    list_->hooks().select.Run(SpaceOutlineRow(row()), event.IsShiftDown(), IsSelectionModifierDown(event));
    return;
  }
  // The second click of a double click: the first one has shown the page; this one renames it, as in the sidebar.
  if (rename) {
    RequestRowRename(this);
    return;
  }
  Activate();
}

void SidebarRowView::OnMouseCaptureLost() {
  press_.reset();
  pressed_ = rename_press_ = false;
  if (list_->hooks().press_ended) list_->hooks().press_ended.Run();
  SchedulePaint();
}

void SidebarRowView::OnMouseEntered(const ui::MouseEvent&) {
  hot_ = true;
  RefreshButtonKind();
  UpdateButton();
  SchedulePaint();
  if (button_view_) button_view_->SchedulePaint();
}

void SidebarRowView::OnMouseExited(const ui::MouseEvent&) {
  hot_ = false;
  UpdateButton();
  SchedulePaint();
  if (button_view_) button_view_->SchedulePaint();
}

// Return or Space does what a click does; Up and Down move the keyboard to the row above or below (scrolling to it, and building it first); Right opens a folder and Left shuts it
// (the other way round in a right-to-left window).
bool SidebarRowView::OnKeyPressed(const ui::KeyEvent& event) {
  if (event.key_code() == ui::VKEY_F10 && event.IsShiftDown() && !event.IsControlDown() && !event.IsAltDown() && !event.IsCommandDown()) {
    ShowContextMenu(GetKeyboardContextMenuLocation(), ui::mojom::MenuSourceType::kKeyboard);
    return true;
  }
  if (event.flags() & (ui::EF_SHIFT_DOWN | ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN | ui::EF_COMMAND_DOWN)) return false;
  switch (event.key_code()) {
    case ui::VKEY_RETURN:
    case ui::VKEY_SPACE:
      Activate();
      return true;
    case ui::VKEY_UP:
      return list_->FocusNeighbour(index_, -1);
    case ui::VKEY_DOWN:
      return list_->FocusNeighbour(index_, 1);
    case ui::VKEY_LEFT:
    case ui::VKEY_RIGHT: {
      // (the Snoozed header folds its section as a folder's row folds its contents)
      if (!folder_ && row().kind != SpaceOutlineRow::Kind::kSnoozeHeader) return false;
      const bool opens = (event.key_code() == ui::VKEY_RIGHT) != base::i18n::IsRTL();
      if (opens != list_->IsOpen(row().id)) Activate();
      return true;
    }
    default:
      return false;
  }
}

// A row with no menu answers too: the card behind would open the Space's, with Delete Space in it.
void SidebarRowView::ShowContextMenuForViewImpl(views::View*, const gfx::Point& point, ui::mojom::MenuSourceType source_type) {
  if (!list_->hooks().menu) return;
  const SpaceOutlineRow copy = row();
  base::WeakPtr<tabs::TabInterface> page = copy.tab;
  if (const int panes = static_cast<int>(copy.panes.size()); panes > 1) {
    gfx::Point at = point;
    views::View::ConvertPointFromScreen(this, &at);
    const PageCells cells = Cells();
    // (half of a gap belongs to the page on each side)
    const int x = GetMirroredXInView(at.x()) - cells.from + cells.gap / 2;
    page = copy.panes[static_cast<size_t>(std::clamp(x / std::max(1, cells.cell + cells.gap), 0, panes - 1))].tab;
  }
  list_->hooks().menu.Run(copy, page, point, source_type);
}

void SidebarRowView::OnFocus() {
  views::View::OnFocus();
  focus_visible_ = !pressed_;
  RefreshButtonKind();
  UpdateButton();
  list_->RowFocused(this);
  list_->UpdateActiveDescendant();
  SchedulePaint();
}

void SidebarRowView::FocusAX() {
  list_->UpdateActiveDescendant();
}

// Gives the keyboard to this row's button (a press by assistive technology on the button's node, a "focus" of it).
bool SidebarRowView::FocusButton() {
  if (!button_view_ || !HasEndButton()) return false;
  RequestFocus();
  UpdateButton();
  button_view_->RequestFocus();
  return button_view_->HasFocus();
}

void SidebarRowView::OnBlur() {
  views::View::OnBlur();
  GetViewAccessibility().ClearActiveDescendant();
  UpdateButton();
  SchedulePaint();
}

ui::Cursor SidebarRowView::GetCursor(const ui::MouseEvent&) {
  return ui::Cursor(ui::mojom::CursorType::kPointer);
}

bool SidebarRowView::HandleAccessibleAction(const ui::AXActionData& action_data) {
  if (action_data.action != ax::mojom::Action::kDoDefault) return views::View::HandleAccessibleAction(action_data);
  Activate();
  return true;
}

BEGIN_METADATA(SidebarRowView)
END_METADATA

// ---- The list's accessibility tree ----

// One row (or one pin's button) as assistive technology sees it. Every row that shows has one, built or not, in the rows' order; what is done to it is done through the list.
// (A virtual node only hears of the actions it has said it takes: AXVirtualView::AccessibilityPerformAction.)
class SidebarRowAX : public views::AXVirtualView {
 public:
  SidebarRowAX(base::WeakPtr<SidebarRowList> list, std::string key, bool button, PinRowButton announced)
      : list_(std::move(list)), key_(std::move(key)), button_(button), announced_(announced) {
    AddAction(ax::mojom::Action::kDoDefault);
    AddAction(ax::mojom::Action::kFocus);
    AddAction(ax::mojom::Action::kScrollToMakeVisible);
    AddAction(ax::mojom::Action::kShowContextMenu);
  }
  bool HandleAccessibleAction(const ui::AXActionData& data) override {
    if (!list_) return false;
    switch (data.action) {
      case ax::mojom::Action::kDoDefault:
        // (what the node announced, as a press on the button the row drew: PressPinRowButton does nothing when the page's button has become another)
        if (button_) list_->PressButtonKey(key_, announced_);
        else list_->ActivateKey(key_);
        return true;
      case ax::mojom::Action::kFocus:
        if (button_) return list_->FocusButtonKey(key_);
        return list_->FocusRow(key_);
      case ax::mojom::Action::kScrollToMakeVisible:
        list_->ScrollToKey(key_);
        return true;
      case ax::mojom::Action::kShowContextMenu:
        return list_->ShowMenuOfKey(key_);
      default:
        return views::AXVirtualView::HandleAccessibleAction(data);
    }
  }
  const std::string& key() const { return key_; }
  // The button this node announced (a press of it is of that one).
  void Announce(PinRowButton kind) { announced_ = kind; }
  // What was told to assistive technology last, so that a refresh says only what changed.
  std::u16string last_name;
  std::optional<bool> last_open;
  bool last_selected = false;
  gfx::RectF last_bounds;
  int last_position = -1, last_size = -1, last_level = -1;
  PinRowButton button_kind = PinRowButton::kNone;
  raw_ptr<SidebarRowAX> button_node = nullptr;

 private:
  base::WeakPtr<SidebarRowList> list_;
  std::string key_;
  bool button_;
  PinRowButton announced_;
};

// ---- The list ----

SidebarRowList::SidebarRowList(const ThemeTokens& tokens, base::WeakPtr<Profile> profile, SidebarRowListHooks hooks)
    : tokens_(tokens), profile_(std::move(profile)), hooks_(std::move(hooks)) {
  ReadMetrics();
  // (only on the card of a Profile with no window, which has no Today)
  auto empty = std::make_unique<views::Label>(u"No pinned tabs yet");
  empty->SetSubpixelRenderingEnabled(false);
  empty->SetEnabledColor(SkColor(tokens_.text_dim));
  empty->SetVisible(false);
  empty_ = AddChildView(std::move(empty));
}

SidebarRowList::~SidebarRowList() = default;

void SidebarRowList::SetLabelColors(const SpaceLabelColors& colors) {
  colors_ = colors;
  for (const auto& [index, view] : built_) view->SchedulePaint();
}

SkColor SidebarRowList::LabelColor() const {
  return !GetWidget() || GetWidget()->ShouldPaintAsActive() ? colors_.front : colors_.behind;
}

void SidebarRowList::AddedToWidget() {
  painted_as_active_ = GetWidget()->RegisterPaintAsActiveChangedCallback(base::BindRepeating(
      [](SidebarRowList* list) {
        for (const auto& [index, view] : list->built_) view->SchedulePaint();
      },
      base::Unretained(this)));
}

void SidebarRowList::RemovedFromWidget() {
  painted_as_active_ = {};
}

void SidebarRowList::SetScrollView(views::ScrollView* scroll) {
  scrolled_ = base::CallbackListSubscription();
  scroll_observation_.Reset();
  scroll_ = scroll;
  if (!scroll) return;
  scrolled_ = scroll->AddContentsScrolledCallback(base::BindRepeating(&SidebarRowList::OnScrolled, base::Unretained(this)));
  scroll_observation_.Observe(scroll);
}

void SidebarRowList::OnViewBoundsChanged(views::View* observed) {
  if (observed == scroll_) Realize();
}

void SidebarRowList::OnViewIsDeleting(views::View* observed) {
  if (observed != scroll_) return;
  scrolled_ = base::CallbackListSubscription();
  scroll_observation_.Reset();
  scroll_ = nullptr;
}

void SidebarRowList::SetTokens(const ThemeTokens& tokens) {
  tokens_ = tokens;
  if (empty_) empty_->SetEnabledColor(SkColor(tokens_.text_dim));
  // (a row binds again to draw its button in the new ink)
  for (const auto& [index, view] : built_) view->Bind(index, /*reset=*/false);
}

const SpaceOutlineRow* SidebarRowList::FindFolder(const std::string& id) const {
  for (const SpaceOutlineRow& row : rows_)
    if (row.kind == SpaceOutlineRow::Kind::kFolder && row.id == id) return &row;
  return nullptr;
}

SidebarRowView* SidebarRowList::ViewFor(size_t index) const {
  const auto found = built_.find(index);
  return found == built_.end() ? nullptr : found->second.get();
}

// Where each tab's row is: a split view's by each of its pages.
void SidebarRowList::IndexHandles() {
  by_handle_.clear();
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (rows_[i].handle) by_handle_.emplace(rows_[i].handle, i);
    for (const SpaceRowPane& pane : rows_[i].panes)
      if (pane.tab) by_handle_.emplace(pane.tab->GetHandle().raw_value(), i);
  }
}

bool SidebarRowList::ReadMetrics() {
  const SidebarMetrics now = profile_ ? ReadSidebarMetrics(profile_->GetPrefs()) : metrics_;
  const bool changed = !(now == metrics_);
  metrics_ = now;
  row_height_ = metrics_.row_height;
  row_gap_ = metrics_.row_gap;
  return changed;
}

// Which rows show with the folders open as they are, and where each is.
void SidebarRowList::Reflatten() {
  shown_ = FlattenOutline(entries_, open_);
  shown_at_.assign(rows_.size(), -1);
  for (size_t at = 0; at < shown_.size(); ++at) shown_at_[shown_[at]] = static_cast<int>(at);
  ReadMetrics();
  // Each row is as tall as the sidebar has it. A Space with no pin at its top level ends in an empty row there (the place to drop one: EmptyPinDropRowFor).
  const bool no_loose_pins = std::ranges::none_of(rows_, [](const SpaceOutlineRow& row) { return row.kind == SpaceOutlineRow::Kind::kPin && row.list.empty(); });
  std::vector<int> heights;
  heights.reserve(shown_.size());
  for (const size_t index : shown_) heights.push_back(HeightOf(rows_[index], no_loose_pins));
  geometry_ = BuildRowGeometry(heights, row_gap_);
}

bool SidebarRowList::InSortedFolder(const std::string& list) const {
  // (also one further out: a rule can sort folders by what is in them)
  const SpaceOutlineRow* folder = FindFolder(list);
  for (size_t step = 0; folder && step <= rows_.size(); ++step) {
    if (folder->ruled) return true;
    folder = folder->list.empty() ? nullptr : FindFolder(folder->list);
  }
  return false;
}

OutlineDiff SidebarRowList::SetRows(std::vector<SpaceOutlineRow> rows, const std::set<std::string>& open) {
  TRACE_EVENT0("views", "Crescent.SidebarRowList.SetRows");
  std::vector<OutlineEntry> entries;
  entries.reserve(rows.size());
  for (const SpaceOutlineRow& row : rows) entries.push_back(EntryOf(row));
  OutlineDiff diff = DiffOutline(entries_, entries);
  // (rows of another height, or further apart, are all in other places)
  const bool resized = ReadMetrics();
  const bool open_changed = open_ != open || resized;
  // Nothing differs: nothing is built, moved or painted.
  if (initialized_ && diff.empty() && !open_changed) return diff;
  const bool first = !std::exchange(initialized_, true);
  // Only what rows say changed (a title, the page in front, an icon): the rows stay where they are, those that differ are painted again.
  if (!first && !diff.structural() && !open_changed) {
    rows_ = std::move(rows);
    entries_ = std::move(entries);
    IndexHandles();
    for (const OutlineOp& op : diff.ops)
      if (SidebarRowView* view = ViewFor(op.to)) view->Bind(op.to, /*reset=*/false);
    RepaintFolders();
    UpdateAX();
    return diff;
  }
  // The shown rows before, to keep the view where it is when rows come or go above it.
  std::vector<std::string> old_shown_keys;
  old_shown_keys.reserve(shown_.size());
  for (const size_t index : shown_) old_shown_keys.push_back(keys_[index]);
  const RowGeometry old_geometry = geometry_;
  const int scroll_top = scroll_ ? scroll_->GetVisibleRect().y() : 0;
  const int viewport = scroll_ ? scroll_->GetVisibleRect().height() : 0;
  rows_ = std::move(rows);
  entries_ = std::move(entries);
  IndexHandles();
  keys_ = OutlineKeys(entries_);
  key_index_.clear();
  for (size_t i = 0; i < keys_.size(); ++i) key_index_.emplace(keys_[i], i);
  open_ = open;
  Reflatten();
  RebindBuilt();
  UpdateEmptyLabel();
  if (scroll_top > 0) {
    std::vector<std::string> shown_keys;
    shown_keys.reserve(shown_.size());
    for (const size_t index : shown_) shown_keys.push_back(keys_[index]);
    // (a row that was dropped somewhere else is not what the view stays with)
    std::set<std::string> moved;
    for (const OutlineOp& op : diff.ops)
      if (op.type == OutlineOpType::kMove) moved.insert(op.key);
    const int anchored = AnchoredScrollTop(old_shown_keys, old_geometry, shown_keys, geometry_, scroll_top, viewport, moved);
    if (anchored != scroll_top) pending_scroll_top_ = anchored;
  }
  PreferredSizeChanged();
  Realize();
  SyncAX();
  return diff;
}

void SidebarRowList::SetOpenFolders(const std::set<std::string>& open) {
  if (open == open_) return;
  open_ = open;
  Reflatten();
  RebindBuilt();
  PreferredSizeChanged();
  Realize();
  SyncAX();
}

PageMarks SidebarRowList::FolderMarksAt(size_t index) const {
  const SpaceOutlineRow& folder = rows_[index];
  if (folder.kind != SpaceOutlineRow::Kind::kFolder || IsOpen(folder.id)) return PageMarks();
  constexpr int kSpeaker = static_cast<int>(tabs::TabAlert::kAudioPlaying);
  std::vector<RowInFolder> inside;
  for (size_t i = index + 1; i < rows_.size() && rows_[i].depth > folder.depth; ++i) {
    const SpaceOutlineRow& row = rows_[i];
    const bool in_view = shown_at_[i] >= 0;
    if (row.kind == SpaceOutlineRow::Kind::kFolder) {
      inside.push_back({.depth = row.depth, .folder = true, .speaks = in_view && !IsOpen(row.id)});
      continue;
    }
    PageMarks marks{row.attention, row.alert};
    for (const SpaceRowPane& pane : row.panes) marks = MarksTogether(marks, {pane.attention, pane.alert}, kSpeaker);
    inside.push_back({.depth = row.depth, .speaks = in_view, .marks = marks});
  }
  return MarksOutOfView(inside, kSpeaker);
}

void SidebarRowList::RepaintFolders() {
  for (const auto& [index, view] : built_) {
    if (rows_[index].kind != SpaceOutlineRow::Kind::kFolder || IsOpen(rows_[index].id)) continue;
    view->SchedulePaint();
    UpdateAXRow(index);
  }
}

bool SidebarRowList::RefreshFacts(const std::set<int64_t>* only) {
  TRACE_EVENT0("views", "Crescent.SidebarRowList.RefreshFacts");
  bool changed = false;
  // The rows of those tabs, or all.
  std::set<size_t> which;
  if (only) {
    for (const int64_t handle : *only)
      if (const auto found = by_handle_.find(handle); found != by_handle_.end()) which.insert(found->second);
  } else {
    for (size_t i = 0; i < rows_.size(); ++i) which.insert(which.end(), i);
  }
  for (const size_t i : which) {
    SpaceOutlineRow& row = rows_[i];
    if (row.kind != SpaceOutlineRow::Kind::kPin && row.kind != SpaceOutlineRow::Kind::kToday && row.kind != SpaceOutlineRow::Kind::kSnoozed) continue;
    const bool was_active = row.active, was_loaded = row.loaded;
    const bool differs = RefreshOutlinePin(row);
    if (row.kind == SpaceOutlineRow::Kind::kPin && !row.list.empty() && (row.active != was_active || row.loaded != was_loaded) && (shown_at_[i] < 0 || row.kept)) kept_stale_ = true;
    // In a folder that a rule sorts, what the page says (or that it was opened now) may give it another place.
    if (row.kind == SpaceOutlineRow::Kind::kPin && !row.list.empty() && (only || row.active != was_active) && InSortedFolder(row.list)) kept_stale_ = true;
    if (!differs) {
      // (its icon may be another picture, with the same title at the same address)
      if (SidebarRowView* view = only ? ViewFor(i) : nullptr) view->RefreshIcons();
      continue;
    }
    entries_[i] = EntryOf(row);
    changed = true;
    UpdateAXRow(i);
    if (SidebarRowView* view = ViewFor(i)) view->Bind(i, /*reset=*/false);
  }
  // A pin's "-" or "x" follows its page (another window may have closed or opened its copy): not only rows whose text changed.
  for (const auto& [index, view] : built_)
    if (view->RefreshButtonKind()) UpdateAXRow(index);
  if (changed) RepaintFolders();
  return changed;
}

bool SidebarRowList::RefreshSnoozed() {
  TRACE_EVENT0("views", "Crescent.SidebarRowList.RefreshSnoozed");
  bool changed = false;
  for (size_t i = 0; i < rows_.size(); ++i) {
    SpaceOutlineRow& row = rows_[i];
    if (row.kind != SpaceOutlineRow::Kind::kSnoozed || !RefreshSnoozedRow(row)) continue;
    entries_[i] = EntryOf(row);
    changed = true;
    if (SidebarRowView* view = ViewFor(i)) view->Bind(i, /*reset=*/false);
  }
  if (changed) UpdateAX();
  return changed;
}

// The built rows follow their rows by key into the new list; one whose row is gone, or hidden by a shut folder, goes to the pool.
void SidebarRowList::RebindBuilt() {
  std::map<size_t, raw_ptr<SidebarRowView>> kept;
  std::vector<SidebarRowView*> gone;
  for (const auto& [old_index, view] : built_) {
    const auto found = key_index_.find(view->key());
    if (found != key_index_.end() && shown_at_[found->second] >= 0) {
      view->Bind(found->second, /*reset=*/false);
      kept.emplace(found->second, view);
    } else {
      gone.push_back(view.get());
    }
  }
  built_ = std::move(kept);
  for (SidebarRowView* view : gone) Detach(view);
}

int SidebarRowList::HeightOf(const SpaceOutlineRow& row, bool no_loose_pins) const {
  switch (row.kind) {
    case SpaceOutlineRow::Kind::kDivider:
      return kDividerHeight + (no_loose_pins ? row_height_ + row_gap_ : 0);
    case SpaceOutlineRow::Kind::kSnoozeHeader:
      return kSnoozedHeaderHeight;
    case SpaceOutlineRow::Kind::kPin:
      return row.list.empty() ? metrics_.pinned_height : row_height_;
    case SpaceOutlineRow::Kind::kFolder:
      return row.due_count ? std::max(row_height_, kDuePillHeight + 16) : row_height_;
    case SpaceOutlineRow::Kind::kSnoozed:
      return row_height_ + (row.where.empty() ? 0 : row_gap_ + kSmallLabelHeight + 2);
    default:
      return row_height_;
  }
}

gfx::Rect SidebarRowList::RowBounds(size_t position) const {
  const SpaceOutlineRow& listed = rows_[shown_[position]];
  const bool overhangs = listed.kind == SpaceOutlineRow::Kind::kSnoozeHeader || listed.kind == SpaceOutlineRow::Kind::kSnoozed ||
                         FolderRowOverhangs(listed.kind == SpaceOutlineRow::Kind::kFolder, listed.depth);
  const gfx::Rect row(0, geometry_.tops[position], std::max(0, width() - (overhangs ? 0 : kFolderRowOverhang)), geometry_.heights[position]);
  if (listed.kind != SpaceOutlineRow::Kind::kDivider) return row;
  // The line's band is a little taller than the gap the line stands in, for its "↓ Clear" (ClearLineBandFor).
  const ClearLineBand band = ClearLineBandFor(row.bottom() - kDividerHeight / 2 - 1, 1);
  return gfx::Rect(0, band.top, row.width(), band.height);
}

// The rows kept built whatever the band says: the one that has the keyboard and the rows beside it (Tab goes on to a row that is there), and the row a drag lifted.
std::vector<size_t> SidebarRowList::HeldPositions() const {
  std::vector<size_t> held;
  const auto add = [&](size_t index, bool neighbours) {
    if (index >= shown_at_.size() || shown_at_[index] < 0) return;
    const size_t at = static_cast<size_t>(shown_at_[index]);
    if (neighbours && at > 0) held.push_back(at - 1);
    held.push_back(at);
    if (neighbours) held.push_back(at + 1);
  };
  if (const SidebarRowView* row = FocusedRow()) add(row->index(), true);
  // A row that is pressed stays (its release must find it), whatever a wheel scrolls; so does one whose name is being typed.
  for (const auto& [index, view] : built_)
    if (view->Pressed() || view->Renaming()) add(index, false);
  if (focus_hint_) add(*focus_hint_, true);
  if (!hold_key_.empty())
    if (const auto found = key_index_.find(hold_key_); found != key_index_.end()) add(found->second, false);
  return held;
}

// A row view for a row: one that was parked, or a new one (the only time a row is added to the list).
SidebarRowView* SidebarRowList::Acquire(bool folder) {
  auto& free = folder ? free_folders_ : free_pins_;
  if (!free.empty()) {
    SidebarRowView* view = free.back().get();
    free.pop_back();
    return view;
  }
  return AddChildView(std::make_unique<SidebarRowView>(this, folder));
}

// The row is given back, not removed: a child that came and went would lay the window out again at every step of a scroll.
void SidebarRowList::Detach(SidebarRowView* view) {
  view->Park();
  (view->folder() ? free_folders_ : free_pins_).push_back(view);
}

void SidebarRowList::Release(size_t index) {
  const auto found = built_.find(index);
  if (found == built_.end()) return;
  SidebarRowView* view = found->second.get();
  built_.erase(found);
  Detach(view);
}

// Builds the rows of the band the list shows (plus a screen above and below, and the held rows) and gives back the rest to the pool.
void SidebarRowList::Realize() {
  if (realizing_) return;
  base::AutoReset<bool> guard(&realizing_, true);
  TRACE_EVENT0("views", "Crescent.SidebarRowList.Realize");
  int top = 0, height = 0;
  if (scroll_ && scroll_->contents() == this) {
    const gfx::Rect visible = scroll_->GetVisibleRect();
    top = visible.y();
    height = visible.height();
  } else {
    const gfx::Rect visible = GetVisibleBounds();
    top = visible.y();
    height = visible.height();
  }
  const RowRange band = RowsInBand(geometry_, top, height, /*overscan=*/height);
  std::set<size_t> wanted;
  for (const size_t at : RowsToRealize(band, HeldPositions(), shown_.size())) wanted.insert(shown_[at]);
  std::vector<size_t> out;
  for (const auto& [index, view] : built_)
    if (!wanted.contains(index)) out.push_back(index);
  for (const size_t index : out) Release(index);
  for (const size_t index : wanted) {
    if (built_.contains(index)) continue;
    SidebarRowView* view = Acquire(rows_[index].kind == SpaceOutlineRow::Kind::kFolder);
    view->Bind(index, /*reset=*/true);
    built_.emplace(index, view);
  }
  // The keyboard goes through the built rows top to bottom, wherever their views are among the children (a view that was given back and bound to another row
  // keeps its place there). This moves pointers only; nothing is laid out.
  views::View* previous = empty_;
  for (const auto& [index, view] : built_) {
    if (previous) view->InsertAfterInFocusList(previous);
    previous = view.get();
  }
  PositionRows();
}

void SidebarRowList::PositionRows() {
  if (width() <= 0) return;
  for (const auto& [index, view] : built_) {
    const int at = shown_at_[index];
    if (at < 0) continue;
    view->SetBoundsRect(RowBounds(static_cast<size_t>(at)));
  }
}

void SidebarRowList::UpdateEmptyLabel() {
  if (empty_ && empty_->GetVisible() != rows_.empty()) empty_->SetVisible(rows_.empty());
}

gfx::Size SidebarRowList::CalculatePreferredSize(const views::SizeBounds&) const {
  int height = geometry_.total;
  if (rows_.empty() && empty_) height = std::max(height, empty_->GetPreferredSize().height());
  // (its scroll view takes this for the size of what it scrolls, but not an empty size: the width is the viewport's then)
  return gfx::Size(1, std::max(1, height));
}

void SidebarRowList::Layout(PassKey) {
  if (empty_ && empty_->GetVisible()) empty_->SetBoundsRect(gfx::Rect(0, 0, width(), empty_->GetPreferredSize().height()));
  Realize();
  if (width() != ax_width_) UpdateAX();
  // Rows came or went above what shows: the row in view stays where it was.
  if (pending_scroll_top_ && scroll_ && scroll_->contents() == this) {
    const int top = *std::exchange(pending_scroll_top_, std::nullopt);
    scroll_->ScrollToOffset(gfx::PointF(0, top));
  }
}

void SidebarRowList::FillAXRow(SidebarRowAX& node, size_t index, size_t position) {
  const SpaceOutlineRow& row = rows_[index];
  std::u16string name;
  switch (row.kind) {
    case SpaceOutlineRow::Kind::kFolder:
      name = (IsOpen(row.id) ? u"Collapse folder: " : u"Expand folder: ") + row.title;
      // The words of the sidebar's own folder: how many of its tabs it keeps in view while it is shut, and how many are due.
      if (!IsOpen(row.id) && !row.kept) {
        size_t kept = 0;
        for (size_t i = index + 1; i < rows_.size() && rows_[i].depth > row.depth; ++i)
          if (rows_[i].kind == SpaceOutlineRow::Kind::kPin && rows_[i].kept) kept += std::max<size_t>(1, rows_[i].panes.size());
        if (kept) name += u", " + base::NumberToString16(kept) + (kept == 1 ? u" tab shown" : u" tabs shown");
      }
      if (row.due_count) name += u", " + base::NumberToString16(row.due_count) + (row.due_count == 1 ? u" tab due" : u" tabs due");
      name += FolderMarksWords(FolderMarksAt(index));
      break;
    case SpaceOutlineRow::Kind::kPin:
      name = u"Open pin: " + row.title;
      if (row.chip == u"Due") name += u", due";
      break;
    case SpaceOutlineRow::Kind::kPending:
      name = (row.address.empty() ? u"Open imported page: " : u"Open pin: ") + row.title;
      break;
    case SpaceOutlineRow::Kind::kToday:
      name = u"Open tab: " + row.title;
      break;
    case SpaceOutlineRow::Kind::kDivider:
      name = row.today_count > 0 ? u"Clear Today" : u"Today";
      break;
    case SpaceOutlineRow::Kind::kNewTab:
      name = u"New Tab";
      break;
    case SpaceOutlineRow::Kind::kFavorite:
      break;
    case SpaceOutlineRow::Kind::kSnoozeHeader:
      name = (IsOpen(row.id) ? u"Collapse Snoozed tabs, " : u"Expand Snoozed tabs, ") + base::NumberToString16(row.snoozed_count);
      break;
    case SpaceOutlineRow::Kind::kSnoozed:
      name = u"Open snoozed tab: " + row.title + (row.chip.empty() ? u"" : u", " + row.chip + u" left");
      break;
  }
  if (node.last_name != name) {
    node.SetName(name);
    node.last_name = std::move(name);
  }
  if ((row.kind == SpaceOutlineRow::Kind::kFolder || row.kind == SpaceOutlineRow::Kind::kSnoozeHeader) && node.last_open != IsOpen(row.id)) {
    node.last_open = IsOpen(row.id);
    if (*node.last_open) node.SetIsExpanded();
    else node.SetIsCollapsed();
  }
  if (const bool selected = row.active || row.selected; node.last_selected != selected) node.SetIsSelected(node.last_selected = selected);
  const int set_size = static_cast<int>(shown_.size());
  const int level = static_cast<int>(row.depth) + 1;
  if (node.last_position != static_cast<int>(position) + 1) node.SetPosInSet(node.last_position = static_cast<int>(position) + 1);
  if (node.last_size != set_size) node.SetSetSize(node.last_size = set_size);
  if (node.last_level != level) node.SetHierarchicalLevel(node.last_level = level);
  gfx::Rect body = RowBounds(position);
  if (!row.where.empty()) body.set_height(row_height_);  // (not the line under it)
  const gfx::RectF bounds(body);
  if (node.last_bounds != bounds) {
    node.last_bounds = bounds;
    node.SetBounds(bounds);
  }
  // A pin's "-" or "x" is a child of its row.
  // (the Snoozed section's buttons, "Wake All" and a row's wake, are nodes of their rows as the "x" is: what kind they announce only says there is one)
  const PinRowButton kind = row.kind == SpaceOutlineRow::Kind::kSnoozeHeader ? (row.snoozed_count > 0 ? PinRowButton::kRemove : PinRowButton::kNone)
                            : !row.tab                                   ? PinRowButton::kNone
                            : row.kind == SpaceOutlineRow::Kind::kPin   ? (row.chip.empty() ? PinRowButtonOf(row.tab.get()) : PinRowButton::kNone)
                            : row.kind == SpaceOutlineRow::Kind::kToday ? PinRowButton::kRemove
                            : row.kind == SpaceOutlineRow::Kind::kSnoozed ? PinRowButton::kRemove
                                                                        : PinRowButton::kNone;
  if (kind != node.button_kind) {
    if (node.button_node && kind != PinRowButton::kNone) {
      // "-" became "x" (or the other way): the same node, say what it is now (the keyboard may be on it).
      node.button_kind = kind;
      node.button_node->button_kind = kind;
      node.button_node->Announce(kind);
      const std::u16string button_name = RowButtonName(row, kind);
      node.button_node->SetName(button_name);
      node.button_node->last_name = button_name;
    } else {
      if (SidebarRowAX* old = node.button_node.get()) {
        node.button_node = nullptr;
        node.RemoveChildView(old);
      }
      node.button_kind = kind;
    }
    if (kind != PinRowButton::kNone && !node.button_node) {
      auto button = std::make_unique<SidebarRowAX>(weak_.GetWeakPtr(), keys_[index], /*button=*/true, kind);
      button->SetRole(ax::mojom::Role::kButton);
      button->SetName(RowButtonName(row, kind));
      button->SetDefaultActionVerb(ax::mojom::DefaultActionVerb::kPress);
      node.button_node = button.get();
      node.AddChildView(std::move(button));
    }
  }
  if (node.button_node) {
    // (the button is at the row's end: the other side in a right-to-left list)
    const bool wake_all = row.kind == SpaceOutlineRow::Kind::kSnoozeHeader;
    const gfx::Rect line = RowBounds(position);
    const int size = row.kind == SpaceOutlineRow::Kind::kSnoozed ? kWakeButtonSize : kButtonSize;
    const int button_w = wake_all ? WakeAllWidth(line.width()) : size;
    const int button_h = wake_all ? line.height() : size;
    const int button_end = wake_all ? 0 : row.list.empty() && (row.kind == SpaceOutlineRow::Kind::kPin || row.kind == SpaceOutlineRow::Kind::kToday) ? kLooseRowButtonEnd : kFolderRowButtonEnd;
    const int line_height = row.where.empty() ? line.height() : row_height_;
    const gfx::Rect at = GetMirroredRect(gfx::Rect(std::max(0, line.width() - button_end - button_w), line.y() + (line_height - button_h) / 2, button_w, button_h));
    const gfx::RectF button_bounds(at);
    if (node.button_node->last_bounds != button_bounds) {
      node.button_node->last_bounds = button_bounds;
      node.button_node->SetBounds(button_bounds);
    }
  }
}

// The rows that show, as virtual children in their order, kept as they are where they can be: a node that is still wanted stays (and so does the one assistive technology is on),
// one that is not is taken out, one that is new is put in its place. (A folder opened by assistive technology does not replace the node it was on.)
void SidebarRowList::SyncAX() {
  views::ViewAccessibility& ax = GetViewAccessibility();
  ax_width_ = width();
  if (RowRenaming()) {
    if (ax_by_key_.empty()) return;
    ax_by_key_.clear();  // (the pointers first)
    ax.RemoveAllVirtualChildViews();
    return;
  }
  std::set<std::string> wanted;
  for (const size_t index : shown_) wanted.insert(keys_[index]);
  for (auto it = ax_by_key_.begin(); it != ax_by_key_.end();) {
    if (wanted.contains(it->first)) {
      ++it;
      continue;
    }
    // (the pointer first: what it points at is going)
    SidebarRowAX* gone = it->second.get();
    it = ax_by_key_.erase(it);
    std::ignore = ax.RemoveVirtualChildView(gone);
  }
  for (size_t at = 0; at < shown_.size(); ++at) {
    const size_t index = shown_[at];
    const auto found = ax_by_key_.find(keys_[index]);
    SidebarRowAX* node = found == ax_by_key_.end() ? nullptr : found->second.get();
    // A node that is not where it should be (a row moved): the fewest nodes are put in again. When it is the next one along, the node in its way is what moved (a row dragged down);
    // otherwise it is.
    if (node && (at >= ax.virtual_children().size() || ax.virtual_children()[at].get() != node)) {
      size_t distance = 1;
      while (at + distance < ax.virtual_children().size() && ax.virtual_children()[at + distance].get() != node) ++distance;
      if (distance == 1 && at < ax.virtual_children().size()) {
        auto* other = static_cast<SidebarRowAX*>(ax.virtual_children()[at].get());
        ax_by_key_.erase(other->key());
        std::ignore = ax.RemoveVirtualChildView(other);
      } else {
        ax_by_key_.erase(keys_[index]);
        std::ignore = ax.RemoveVirtualChildView(node);
        node = nullptr;
      }
    }
    if (!node) {
      auto made = std::make_unique<SidebarRowAX>(weak_.GetWeakPtr(), keys_[index], /*button=*/false, PinRowButton::kNone);
      made->SetRole(ax::mojom::Role::kButton);
      made->SetDefaultActionVerb(ax::mojom::DefaultActionVerb::kPress);
      node = made.get();
      FillAXRow(*node, index, at);
      ax_by_key_.emplace(keys_[index], node);
      ax.AddVirtualChildViewAt(std::move(made), at);
      continue;
    }
    FillAXRow(*node, index, at);
  }
  UpdateActiveDescendant();
}

bool SidebarRowList::RowRenaming() const {
  return std::ranges::any_of(built_, [](const auto& each) { return each.second->Renaming(); });
}

void SidebarRowList::RenameFieldChanged(bool shown) {
  // The field takes the keyboard right after this, and is announced only when it is in the tree by then. The way back can wait (it may be asked for inside the field's own key handler).
  if (shown) SyncAX();
  else base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&SidebarRowList::SyncAX, weak_.GetWeakPtr()));
}

// The node of one row whose facts changed: where it is and how many there are has not.
void SidebarRowList::UpdateAXRow(size_t index) {
  if (shown_at_[index] < 0) return;
  if (const auto found = ax_by_key_.find(keys_[index]); found != ax_by_key_.end()) FillAXRow(*found->second, index, static_cast<size_t>(shown_at_[index]));
}

void SidebarRowList::UpdateAX() {
  ax_width_ = width();
  for (size_t at = 0; at < shown_.size(); ++at) {
    const auto found = ax_by_key_.find(keys_[shown_[at]]);
    if (found == ax_by_key_.end()) continue;
    FillAXRow(*found->second, shown_[at], at);
  }
  // (a button that became another has a new node: the keyboard is on that one now)
  UpdateActiveDescendant();
}

void SidebarRowList::UpdateActiveDescendant() {
  auto* manager = GetFocusManager();
  views::View* focused = manager ? manager->GetFocusedView() : nullptr;
  const SidebarRowView* row = FocusedRow();
  if (!focused || !row) return;
  const auto found = ax_by_key_.find(row->key());
  if (found == ax_by_key_.end()) return;
  SidebarRowAX* node = found->second.get();
  // The keyboard is on the row, or on its button.
  views::AXVirtualView* target = (focused != row && node->button_node) ? static_cast<views::AXVirtualView*>(node->button_node.get()) : node;
  focused->GetViewAccessibility().SetActiveDescendant(*target);
}

void SidebarRowList::ActivateKey(const std::string& key) {
  const auto found = key_index_.find(key);
  if (found == key_index_.end() || !hooks_.activate) return;
  const SpaceOutlineRow copy = rows_[found->second];
  hooks_.activate.Run(copy);
}

void SidebarRowList::PressButtonKey(const std::string& key, PinRowButton announced) {
  const auto found = key_index_.find(key);
  if (found == key_index_.end() || announced == PinRowButton::kNone) return;
  if (rows_[found->second].kind == SpaceOutlineRow::Kind::kSnoozeHeader) {
    if (hooks_.wake_all) hooks_.wake_all.Run();
    return;
  }
  if (rows_[found->second].kind == SpaceOutlineRow::Kind::kSnoozed) {
    if (!hooks_.wake_row) return;
    const SpaceOutlineRow copy = rows_[found->second];
    hooks_.wake_row.Run(copy);
    return;
  }
  if (!rows_[found->second].tab) return;
  if (rows_[found->second].kind == SpaceOutlineRow::Kind::kToday) {
    if (!hooks_.close_row) return;
    const SpaceOutlineRow copy = rows_[found->second];
    hooks_.close_row.Run(copy);
    return;
  }
  // (assistive technology is no pointer: the press always acts. It is a press of the button it was told of: if the page's has become another, nothing happens, as for a click.)
  const ui::KeyEvent event(ui::EventType::kKeyPressed, ui::VKEY_RETURN, ui::EF_NONE);
  PressPinRowButton(rows_[found->second].tab.get(), event, announced);
}

void SidebarRowList::ScrollToKey(const std::string& key) {
  const auto found = key_index_.find(key);
  if (found == key_index_.end() || shown_at_[found->second] < 0) return;
  ScrollRectToVisible(RowBounds(static_cast<size_t>(shown_at_[found->second])));
  Realize();
}

bool SidebarRowList::FocusButtonKey(const std::string& key) {
  if (!FocusRow(key)) return false;
  const auto found = key_index_.find(key);
  SidebarRowView* view = found == key_index_.end() ? nullptr : ViewFor(found->second);
  return view && view->FocusButton();
}

bool SidebarRowList::ShowMenuOfKey(const std::string& key) {
  ScrollToKey(key);
  const auto found = key_index_.find(key);
  SidebarRowView* view = found == key_index_.end() ? nullptr : ViewFor(found->second);
  if (view) view->ShowContextMenu(view->GetKeyboardContextMenuLocation(), ui::mojom::MenuSourceType::kKeyboard);
  return view != nullptr;
}

std::vector<SidebarRowList::ShownRow> SidebarRowList::ShownRows() const {
  std::vector<ShownRow> out;
  out.reserve(shown_.size());
  const gfx::Point origin = GetBoundsInScreen().origin();
  for (size_t at = 0; at < shown_.size(); ++at) {
    const gfx::Rect row = RowBounds(at);
    out.push_back({shown_[at], gfx::Rect(origin.x(), origin.y() + row.y(), row.width(), row.height())});
  }
  return out;
}

// The row of this list that has the keyboard: itself, or its "-" or "x".
const SidebarRowView* SidebarRowList::FocusedRow() const {
  auto* manager = GetFocusManager();
  const views::View* focused = manager ? manager->GetFocusedView() : nullptr;
  if (!focused) return nullptr;
  const views::View* candidate = views::AsViewClass<SidebarRowView>(focused);
  if (!candidate && focused->parent()) candidate = views::AsViewClass<SidebarRowView>(focused->parent());
  return candidate && candidate->parent() == this ? static_cast<const SidebarRowView*>(candidate) : nullptr;
}

std::string SidebarRowList::FocusedKey() const {
  const SidebarRowView* row = FocusedRow();
  return row ? row->key() : std::string();
}

bool SidebarRowList::FocusRow(const std::string& key) {
  const auto found = key_index_.find(key);
  if (found == key_index_.end() || shown_at_[found->second] < 0) return false;
  focus_hint_ = found->second;
  ScrollRectToVisible(RowBounds(static_cast<size_t>(shown_at_[found->second])));
  Realize();
  SidebarRowView* view = ViewFor(found->second);
  focus_hint_.reset();
  if (!view) return false;
  view->RequestFocus();
  return view->HasFocus();
}

bool SidebarRowList::FocusNeighbour(size_t index, int step) {
  if (index >= shown_at_.size() || shown_at_[index] < 0) return false;
  const int to = shown_at_[index] + step;
  if (to < 0 || to >= static_cast<int>(shown_.size())) return false;
  return FocusRow(keys_[shown_[static_cast<size_t>(to)]]);
}

void SidebarRowList::RowFocused(SidebarRowView* row) {
  focus_hint_ = row->index();
  ScrollRectToVisible(row->bounds());
  Realize();
  focus_hint_.reset();
}

void SidebarRowList::HoldRow(const std::string& key) {
  hold_key_ = key;
}

void SidebarRowList::ReleaseHold() {
  hold_key_.clear();
}

BEGIN_METADATA(SidebarRowList)
END_METADATA

}  // namespace crescent
