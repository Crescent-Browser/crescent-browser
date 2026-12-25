// Copyright 2026 Crescent Authors. MIT License.
// "On your other computers" in the sidebar (crescent/other_computers.h). The rules are crescent/other_computers_policy.h; this file only draws them, opens a page, and asks before one is
// archived where it is open (crescent/archive_elsewhere.h).
#include "crescent/other_computers.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "cc/paint/paint_flags.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "crescent/archive_elsewhere.h"
#include "crescent/archive_elsewhere_text.h"
#include "crescent/page_icon.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/sidebar_keys.h"
#include "crescent/split_row.h"
#include "crescent/subtle_scroll.h"
#include "crescent/tab_appearance.h"
#include "crescent/url_display.h"
#include "crescent/workspace_commands.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/vector_icons/vector_icons.h"
#include "ui/base/base_window.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/models/image_model.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view_utils.h"
#include "url/gurl.h"

namespace crescent {
namespace {

using other_computers::Group;
using other_computers::Row;
using other_computers::Section;
using other_computers::Sections;

// What the Hub's computers last read, per source (a computer hosts the Hub or joined one: each fills its own). Every window's section looks here; there is one per browser, as the Hub is.
class Store {
 public:
  static Store& Get() {
    static base::NoDestructor<Store> store;
    return *store;
  }
  const Sections& sections() const { return merged_; }
  void Set(OtherComputersSource source, Sections sections) {
    Sections& mine = by_source_[source];
    if (sections == mine) return;
    mine = std::move(sections);
    Sections merged;
    for (const auto& [unused, one] : by_source_) {
      for (const auto& [key, section] : one) merged.emplace(key, section);  // (a computer is one or the other: the keys do not meet)
    }
    if (merged == merged_) return;
    merged_ = std::move(merged);
    changed_.Notify();
  }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return changed_.Add(std::move(callback)); }

 private:
  friend class base::NoDestructor<Store>;
  Store() = default;
  std::map<OtherComputersSource, Sections> by_source_;
  Sections merged_;
  base::RepeatingClosureList changed_;
};

// What the window shows now: the section of its Profile's active Space, or none. Looked up in the store as it is at this moment.
const Section* SectionOf(BrowserWindowInterface* window) {
  if (!window || !window->GetProfile()->IsRegularProfile()) return nullptr;
  const auto& sections = Store::Get().sections();
  if (sections.empty()) return nullptr;
  const std::string space = ActiveSpace(window);
  if (space.empty()) return nullptr;
  const auto found = sections.find({phone_sync::ProfileSyncIdOf(window->GetProfile()->GetPrefs()), space});
  if (found == sections.end() || found->second.groups.empty()) return nullptr;
  // A joined computer's rows are for the folders linked to the Hub's Profile: the window's Profile must be one of them, whatever its prefs and Spaces say.
  if (!other_computers::FolderMayShow(found->second, window->GetProfile()->GetPath().BaseName().AsUTF8Unsafe())) return nullptr;
  return &found->second;
}

// Whether the row the person acted on is still offered: a computer, and a tab of it, that the window's section has now. A menu or a click can outlive what it was made from (the computer was
// removed, the tab closed, the window's Space or Profile changed): nothing is then opened, pinned or copied.
bool StillOffered(BrowserWindowInterface* window, const std::string& device, const std::string& id, const std::string& url) {
  if (!other_computers::IsOpenable(url)) return false;  // the predicate a row is listed by, asked again of the address that is acted on
  const Section* section = SectionOf(window);
  if (!section) return false;
  for (const Group& group : section->groups) {
    if (group.device != device) continue;
    for (const Row& row : group.rows) {
      if (row.id == id && row.url == url) return true;
    }
  }
  return false;
}

// A page of another computer, opened here: a new Today tab (never a move of the other device's row). `pin` makes it a new pin, as Cmd+D would. `url` is the row's canonical address
// (other_computers::CanonicalUrl: a web page, no user name or password); anything else opens nothing.
void OpenHere(base::WeakPtr<BrowserWindowInterface> window, const std::string& url, bool pin) {
  const GURL address(url);
  if (!window || !other_computers::IsOpenable(url) || !address.is_valid() || !address.SchemeIsHTTPOrHTTPS() || address.has_username() || address.has_password()) return;
  NavigateParams params(window.get(), address, ui::PAGE_TRANSITION_AUTO_BOOKMARK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  Navigate(&params);
  if (!pin || !window || !params.navigated_or_inserted_contents) return;
  auto* model = window->GetTabStripModel();
  const int index = model->GetIndexOfWebContents(params.navigated_or_inserted_contents);
  if (index != TabStripModel::kNoTab) model->SetTabPinned(index, true);
}

void CopyLink(const std::string& url) {
  const GURL address(url);
  if (!other_computers::IsOpenable(url) || !address.is_valid() || !address.SchemeIsHTTPOrHTTPS()) return;
  // The address as the sidebar shows it elsewhere: never with a user name or a password.
  ui::ScopedClipboardWriter(ui::ClipboardBuffer::kCopyPaste).WriteText(base::UTF8ToUTF16(DisplaySpec(address)));
}

void Grayscale(views::View* view) {
  if (auto* label = views::AsViewClass<views::Label>(view)) label->SetSubpixelRenderingEnabled(false);
  if (auto* button = views::AsViewClass<views::LabelButton>(view)) button->SetTextSubpixelRenderingEnabled(false);
  for (views::View* child : view->children()) Grayscale(child);
}

// The rows stand where the sidebar's own do: 12 from its edges, the page's icon 8 further in, rounded by 8 under the pointer.
constexpr int kSectionInset = 12, kRowLead = 8, kRowRadius = 8;
// The device icon at a row's end, and the room it takes there (centred where the sidebar's rows have their button).
constexpr int kDeviceIconSize = 14, kDeviceIconTail = 9, kDeviceIconRoom = kDeviceIconSize + kDeviceIconTail + 6;
// The "×" that takes the icon's place while the pointer or the keyboard is on the row; the icon moves left by this much.
constexpr int kCrossSize = 20, kCrossIconSize = 14, kCrossStep = 22;
// Where a row's title starts: after the page's icon.
constexpr int kTitleStart = kRowLead + 24;
// A row's second line: its line height, how far it stands into the title's own line, and the room under it.
constexpr int kNoteLine = 14, kNoteUp = 6, kNoteGap = 2;

// The question before a tab is archived on the computer that has it. Escape, Cancel and closing it change nothing.
void AskBeforeArchiving(base::WeakPtr<BrowserWindowInterface> window, ArchiveElsewhereAsk ask, const std::string& shown_url) {
  if (!window || !window->GetWindow()) return;
  auto model = ui::DialogModel::Builder()
                   .SetInternalName("CrescentArchiveElsewhere")
                   .SetTitle(base::UTF8ToUTF16(archive_elsewhere::AskTitle(ask.title, ask.name)))
                   .AddParagraph(ui::DialogModelLabel(base::UTF8ToUTF16(archive_elsewhere::AskBody(ask.name))))
                   .AddOkButton(base::BindOnce(
                                    [](base::WeakPtr<BrowserWindowInterface> window, ArchiveElsewhereAsk ask, std::string shown_url) {
                                      // (the tab may have closed, or moved on, while the question was open)
                                      if (window && StillOffered(window.get(), ask.device, ask.tab, shown_url)) AskArchiveElsewhere(ask);
                                    },
                                    window, ask, shown_url),
                                ui::DialogModel::Button::Params().SetLabel(u"Archive"))
                   .AddCancelButton(base::DoNothing())
                   .Build();
  constrained_window::ShowBrowserModal(std::move(model), window->GetWindow()->GetNativeWindow());
}

// The "×" at a row's end. It says when the keyboard comes or goes, as the row shows it only then or under the pointer.
class ArchiveCross : public views::Button {
  METADATA_HEADER(ArchiveCross, views::Button)

 public:
  ArchiveCross(PressedCallback callback, const std::string& name, base::RepeatingClosure focus_changed) : views::Button(std::move(callback)), focus_changed_(std::move(focus_changed)) {
    SetTooltipText(base::UTF8ToUTF16(name));
    GetViewAccessibility().SetName(base::UTF8ToUTF16(name));
  }
  void OnFocus() override {
    views::Button::OnFocus();
    focus_changed_.Run();
  }
  void OnBlur() override {
    views::Button::OnBlur();
    focus_changed_.Run();
  }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    if (!GetColorProvider()) return;
    const SkColor ink = GetColorProvider()->GetColor(kColorTabForegroundInactiveFrameActive);
    if (GetState() == STATE_HOVERED || GetState() == STATE_PRESSED) {
      const ui::NativeTheme* theme = GetNativeTheme();
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(SkColorSetA(ink, SplitPartHighlightAlpha(theme && theme->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore)));
      canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 5, flags);
    }
    gfx::ScopedCanvas scoped(canvas);
    canvas->Translate(gfx::Vector2d((width() - kCrossIconSize) / 2, (height() - kCrossIconSize) / 2));
    gfx::PaintVectorIcon(canvas, vector_icons::kCloseIcon, kCrossIconSize, ink);
  }

 private:
  base::RepeatingClosure focus_changed_;
};
BEGIN_METADATA(ArchiveCross)
END_METADATA

// One page of another computer: grey, with its icon and title, and the icon of the device that has it. Return opens none (the sidebar's rows, crescent/sidebar_keys.h). Its menu: Open, Copy Link, Pin.
// With the pointer or the keyboard on it, a "×" that archives the page where it is open. While that waits, a second line says so, with Undo; it also says why a page was kept.
class OtherComputerRow : public views::LabelButton, public views::ContextMenuController, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(OtherComputerRow, views::LabelButton)

 public:
  // `menus` counts the open menus of the section (a menu is balanced once, whether it ended, never started, or was reset); `balanced` tells the section a menu was balanced.
  // `offer` is what the row offers for its page there, and `list_width` how wide the list is now, for the lines of its note.
  OtherComputerRow(BrowserWindowInterface* window, std::string device, std::string id, std::string url, std::string vault_url, const std::u16string& title, const std::string& label,
                   const std::string& date, bool phone, const ArchiveElsewhereRow& offer, int list_width, std::shared_ptr<other_computers::MenuTally> menus, base::RepeatingClosure balanced)
      : LabelButton(views::Button::PressedCallback(), title),
        window_(window->GetWeakPtr()),
        device_(std::move(device)),
        id_(std::move(id)),
        url_(std::move(url)),
        vault_url_(std::move(vault_url)),
        name_(label),
        menu_(this),
        menus_(std::move(menus)),
        balanced_(std::move(balanced)) {
    SetCallback(base::BindRepeating(&OtherComputerRow::Run, base::Unretained(this), /*pin=*/false));
    set_context_menu_controller(this);
    menu_.AddItem(kOpen, u"Open");
    menu_.AddItem(kCopyLink, u"Copy Link");
    menu_.AddItem(kPin, u"Pin");
    if (offer.state == ArchiveElsewhereRow::State::kMayAsk) menu_.AddItem(kArchive, base::UTF8ToUTF16(archive_elsewhere::MenuText(label)));
    MarkSidebarTabRow(this);
    SetTextSubpixelRenderingEnabled(false);
    SetHorizontalAlignment(gfx::ALIGN_LEFT);
    // Which device has the page: a computer's or a phone's icon, with its name when the pointer rests on it. A click on it is a click on the row.
    device_icon_ = AddChildView(std::make_unique<views::ImageView>(
        ui::ImageModel::FromVectorIcon(phone ? kMobileIcon : kDesktopWindowsIcon, kColorTabForegroundInactiveFrameActive, kDeviceIconSize)));
    device_icon_->SetTooltipText(base::UTF8ToUTF16(other_computers::DeviceTooltip(label, date)));
    device_icon_->GetViewAccessibility().SetIsIgnored(true);  // (the row's own name says it)
    SetNotifyEnterExitOnChild(true);
    const bool waiting = offer.state == ArchiveElsewhereRow::State::kWaiting;
    if (offer.state == ArchiveElsewhereRow::State::kMayAsk) {
      cross_ = AddChildView(std::make_unique<ArchiveCross>(base::BindRepeating(&OtherComputerRow::AskToArchive, base::Unretained(this)),
                                                           archive_elsewhere::CrossText(base::UTF16ToUTF8(title), label),
                                                           base::BindRepeating(&OtherComputerRow::ScheduleEnd, base::Unretained(this))));
      cross_->SetVisible(false);
    }
    int room = kDeviceIconRoom;
    if (waiting) {
      device_icon_->SetVisible(false);  // (the note names the computer)
      undo_ = AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&UndoArchiveElsewhere, id_), u"Undo"));
      undo_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(2, 4)));
      undo_->SetEnabledTextColors(kColorTabForegroundInactiveFrameActive);
      undo_->GetViewAccessibility().SetName(base::UTF8ToUTF16(archive_elsewhere::UndoText(base::UTF16ToUTF8(title))));
      room = undo_->GetPreferredSize().width() + kDeviceIconTail;
    }
    const std::string& note = offer.note;
    if (!note.empty()) {
      note_ = AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(note)));
      note_->SetFontList(note_->font_list().DeriveWithSizeDelta(-2));
      note_->SetEnabledColor(kColorTabForegroundInactiveFrameActive);
      note_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      note_->SetMultiLine(true);
      note_->SetMaxLines(3);
      note_->SetLineHeight(kNoteLine);
      note_->SetCanProcessEventsWithinSubtree(false);  // a click on it is a click on the row
      note_->GetViewAccessibility().SetIsIgnored(true);  // (the row's own name says it)
      note_width_ = std::max(60, list_width - kTitleStart - (waiting ? room + 4 : kDeviceIconTail));
      note_height_ = note_->GetHeightForWidth(note_width_) + kNoteGap;
    }
    room_ = room;
    SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(3, kRowLead, 3 + note_height_, room)));
    SetMinSize(gfx::Size(0, SidebarRowHeight() + note_height_));  // As the sidebar's other rows (Settings > Appearance > Tab size).
    // Another device's tab: dimmed, as a page that is not loaded is.
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    layer()->SetOpacity(other_computers::kRowOpacity);
    // The page's address without a user name or password.
    SetTooltipText(base::UTF8ToUTF16(DisplaySpec(GURL(url_))));
    GetViewAccessibility().SetName(base::UTF8ToUTF16(other_computers::RowAccessibleName(base::UTF16ToUTF8(title), label, date) + (note.empty() ? "" : ". " + note)));
    if (window_) LoadPageIcon(this, window_->GetProfile(), nullptr, GURL(url_), &icon_tasks_);
  }

  ~OtherComputerRow() override { EndMenu(); }

  // The row under the pointer, or pressed, as the sidebar's own rows show it (crescent/split_row.h).
  void OnPaintBackground(gfx::Canvas* canvas) override {
    views::LabelButton::OnPaintBackground(canvas);
    if ((GetState() != STATE_HOVERED && GetState() != STATE_PRESSED) || !GetColorProvider()) return;
    const ui::NativeTheme* theme = GetNativeTheme();
    const bool contrast = theme && theme->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(GetColorProvider()->GetColor(kColorTabForegroundInactiveFrameActive), SplitRowHoverAlpha(contrast)));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), kRowRadius, flags);
  }
  void Layout(PassKey) override {
    LayoutSuperclass<views::LabelButton>(this);
    title_ = label()->bounds();
    if (note_) {
      // The button centres its icon and title in all of the row: with a note under them they stand in the first line.
      title_.set_y((TitleLine() - title_.height()) / 2);
      image_container_view()->SetY((TitleLine() - image_container_view()->height()) / 2);
    }
    PlaceEnd();
  }

  void OnMouseEntered(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseEntered(event);
    UpdateEnd();
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseExited(event);
    ScheduleEnd();
  }
  void OnFocus() override {
    views::LabelButton::OnFocus();
    UpdateEnd();
  }
  void OnBlur() override {
    views::LabelButton::OnBlur();
    ScheduleEnd();
  }
  void AddedToWidget() override {
    views::LabelButton::AddedToWidget();
    ScheduleEnd();  // (a row made anew under a resting pointer)
  }

  KeyClickAction GetKeyClickActionForEvent(const ui::KeyEvent& event) override {
    const KeyClickAction action = views::LabelButton::GetKeyClickActionForEvent(event);
    return SidebarRowKeyPresses(event.key_code() == ui::VKEY_RETURN, action != KeyClickAction::kNone) ? action : KeyClickAction::kNone;
  }

  // The section has to hide while this row's menu is open (the row is not offered any more): the menu goes, and its closed callback tells the section.
  void DismissMenu() {
    if (runner_ && runner_->IsRunning()) runner_->Cancel();
  }

  // The part of the row that has the keyboard, if one has, and giving it to that part again after the list was made anew.
  enum class Part { kNone, kRow, kEnd };
  const std::string& id() const { return id_; }
  Part Focused() const { return HasFocus() ? Part::kRow : (cross_ && cross_->HasFocus()) || (undo_ && undo_->HasFocus()) ? Part::kEnd : Part::kNone; }
  void Focus(Part part) {
    if (part == Part::kEnd && cross_) {
      cross_->SetVisible(true);
      PlaceEnd();
      cross_->RequestFocus();
    } else if (part == Part::kEnd && undo_) {
      undo_->RequestFocus();
    } else if (part != Part::kNone) {
      RequestFocus();
    }
  }

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int command) const override { return window_ && other_computers::IsOpenable(url_) && (command == kOpen || command == kCopyLink || command == kPin || command == kArchive); }
  void ExecuteCommand(int command, int) override {
    if (!IsCommandIdEnabled(command)) return;
    if (command == kCopyLink) {
      if (StillThere()) CopyLink(url_);
    } else if (command == kArchive) {
      AskToArchive();
    } else {
      Run(command == kPin);
    }
  }

  // views::ContextMenuController:
  void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point, ui::mojom::MenuSourceType source) override {
    if (!window_ || !GetWidget()) return;
    // A menu this row still holds open is balanced first: a runner that is reset while it runs never says it closed.
    EndMenu();
    runner_.reset();
    const uint64_t token = menus_->Opened();
    token_ = token;
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::HAS_MNEMONICS, base::BindRepeating(&BalanceMenu, menus_, balanced_, token));
    const base::WeakPtr<OtherComputerRow> self = weak_.GetWeakPtr();
    const std::shared_ptr<other_computers::MenuTally> menus = menus_;
    const base::RepeatingClosure balanced = balanced_;
    runner_->RunMenuAt(GetWidget(), nullptr, gfx::Rect(point, gfx::Size()), views::MenuAnchorPosition::kTopLeft, source);
    // Chromium may decline to start the menu (it cancels one that is already active and returns): that runner never says it closed. A menu that did start and has ended has said so already, and
    // the second close is ignored (MenuTally::Closed): each open is balanced exactly once. (If the row has gone, its destructor balanced it.)
    if (self && self->runner_ && !self->runner_->IsRunning()) BalanceMenu(menus, balanced, token);
  }

 private:
  static constexpr int kOpen = 1, kCopyLink = 2, kPin = 3, kArchive = 4;
  // Balances a menu once (a token that is not open is ignored) and tells the section when one was.
  static void BalanceMenu(const std::shared_ptr<other_computers::MenuTally>& menus, const base::RepeatingClosure& balanced, uint64_t token) {
    if (menus->Closed(token)) balanced.Run();
  }
  // Balances the menu this row opened, if it has not been balanced yet (idempotent).
  void EndMenu() {
    if (token_ == 0) return;
    const uint64_t token = token_;
    token_ = 0;
    BalanceMenu(menus_, balanced_, token);
  }
  // The row may have outlived what it showed (a menu stays open while the store changes): it is looked up again, against the store, the window's Profile and its Space, at the moment of the act.
  bool StillThere() const { return window_ && StillOffered(window_.get(), device_, id_, url_); }
  void Run(bool pin) {
    if (StillThere()) OpenHere(window_, url_, pin);
  }
  void AskToArchive() {
    if (!StillThere()) return;
    AskBeforeArchiving(window_, {device_, id_, vault_url_, base::UTF16ToUTF8(std::u16string(GetText())), name_, window_->GetProfile()->GetPath().BaseName().AsUTF8Unsafe(), ActiveSpace(window_.get())}, url_);
  }

  // The "×" is there while the pointer or the keyboard is on the row or on it. Looked at after the event: the keyboard is on neither while it goes from one to the other.
  void ScheduleEnd() {
    if (cross_) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&OtherComputerRow::UpdateEnd, weak_.GetWeakPtr()));
  }
  void UpdateEnd() {
    if (!cross_) return;
    const bool shown = IsMouseHovered() || HasFocus() || cross_->HasFocus();
    if (shown == cross_->GetVisible()) return;
    cross_->SetVisible(shown);
    PlaceEnd();
  }
  // Places what is at the row's end, without a layout of the sidebar around it: this happens under the pointer. (Mirrored by the view system.)
  int TitleLine() const { return height() - note_height_; }  // how much of the row's height is the title's
  void PlaceEnd() {
    const int line = TitleLine();
    const int step = cross_ && cross_->GetVisible() ? kCrossStep : 0;
    device_icon_->SetBounds(width() - kDeviceIconTail - kDeviceIconSize - step, (line - kDeviceIconSize) / 2, kDeviceIconSize, kDeviceIconSize);
    if (cross_) cross_->SetBounds(width() - kDeviceIconTail - kDeviceIconSize - (kCrossSize - kDeviceIconSize) / 2, (line - kCrossSize) / 2, kCrossSize, kCrossSize);
    gfx::Rect title = title_;
    title.set_width(std::max(0, std::min(title.width(), width() - room_ - step - title.x())));
    label()->SetBoundsRect(title);
    if (undo_) {
      const gfx::Size size = undo_->GetPreferredSize();
      undo_->SetBounds(width() - kDeviceIconTail - size.width() + 4, (height() - size.height()) / 2, size.width(), size.height());
    }
    if (note_) note_->SetBounds(title_.x(), line - kNoteUp, note_width_, note_height_ - kNoteGap);
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  std::string device_, id_, url_;
  std::string vault_url_;  // the page's address as the vault has it
  std::string name_;       // what the row's computer is called here
  ui::SimpleMenuModel menu_;
  std::shared_ptr<other_computers::MenuTally> menus_;
  base::RepeatingClosure balanced_;
  raw_ptr<views::ImageView> device_icon_ = nullptr;
  raw_ptr<ArchiveCross> cross_ = nullptr;     // for a page that can be archived there
  raw_ptr<views::LabelButton> undo_ = nullptr;  // while that waits
  raw_ptr<views::Label> note_ = nullptr;      // the second line
  int note_width_ = 0, note_height_ = 0;      // the note's (with the room under it)
  int room_ = 0;                              // what the row's end takes from the title
  gfx::Rect title_;                           // where the title is with nothing but the device's icon beside it
  uint64_t token_ = 0;  // the open menu of this row that has not been balanced, 0 for none
  base::CancelableTaskTracker icon_tasks_;
  std::unique_ptr<views::MenuRunner> runner_;
  base::WeakPtrFactory<OtherComputerRow> weak_{this};
};
BEGIN_METADATA(OtherComputerRow)
END_METADATA

// The section's header: whose tabs these are, and how many at its end. A long computer name is cut, the count never is.
class OtherComputersHeader : public views::LabelButton {
  METADATA_HEADER(OtherComputersHeader, views::LabelButton)

 public:
  OtherComputersHeader(PressedCallback callback, const std::string& text, size_t count) : LabelButton(std::move(callback), base::UTF8ToUTF16(text)) {
    SetHorizontalAlignment(gfx::ALIGN_LEFT);
    SetMinSize(gfx::Size(0, 28));
    count_ = AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(other_computers::CountText(count))));
    count_->SetEnabledColor(kColorTabForegroundInactiveFrameActive);
    count_->SetCanProcessEventsWithinSubtree(false);  // a click on it is a click on the header
    count_->GetViewAccessibility().SetIsIgnored(true);  // (the header's own name says it)
    count_->SetPaintToLayer();
    count_->layer()->SetFillsBoundsOpaquely(false);
    count_->layer()->SetOpacity(other_computers::kRowOpacity);
    SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(0, kRowLead, 0, count_->GetPreferredSize().width() + kDeviceIconTail + 6)));
  }
  void Layout(PassKey) override {
    LayoutSuperclass<views::LabelButton>(this);
    const int width_of_count = count_->GetPreferredSize().width();
    count_->SetBounds(width() - kDeviceIconTail - width_of_count, 0, width_of_count, height());
  }

 private:
  raw_ptr<views::Label> count_ = nullptr;
};
BEGIN_METADATA(OtherComputersHeader)
END_METADATA

// The section: a header that folds it (closed until the person opens it, and the window remembers), and under it the computers' tabs, in a list that scrolls past kMaxVisibleRows.
class OtherComputersSection : public views::View {
  METADATA_HEADER(OtherComputersSection, views::View)

 public:
  explicit OtherComputersSection(BrowserWindowInterface* window) : window_(window->GetWeakPtr()) {
    SetID(kOtherComputersViewId);
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(0, kSectionInset), SidebarRowGap()));
    subscription_ = Store::Get().Subscribe(base::BindRepeating(&OtherComputersSection::ScheduleUpdate, base::Unretained(this)));
    archive_subscription_ = SubscribeArchiveElsewhere(base::BindRepeating(&OtherComputersSection::ScheduleUpdate, base::Unretained(this)));
    SetVisible(false);
  }

  // Looks again after what is under way has returned: a row's press or a Space's change must not remove the row it runs from. Calls that come before it runs are one.
  void ScheduleUpdate() {
    if (scheduled_) return;
    scheduled_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&OtherComputersSection::Update, weak_.GetWeakPtr()));
  }

  void Update() {
    scheduled_ = false;
    const Section* section = Find();
    std::string signature;
    bool differs;
    if (section) {
      signature = SignatureOf(*section);
      differs = signature != signature_ || !GetVisible();
    } else {
      differs = GetVisible() || !children().empty();
    }
    switch (other_computers::RefreshOf(menus_->AnyOpen(), differs)) {
      case other_computers::MenuRefresh::kNothing:
        return;
      case other_computers::MenuRefresh::kHideAndDismissMenu:
        // A menu belongs to a row, so no row is removed under it. But what is no longer to be shown (a computer that was removed, a pairing that closed, another Space) is not left on screen
        // until the menu closes: the section is hidden now, and the menu dismissed; it is built again from MenuBalanced, after the menu's own callback has returned.
        dirty_ = true;
        signature_.clear();
        SetVisible(false);
        PreferredSizeChanged();
        DismissMenus(this);
        return;
      case other_computers::MenuRefresh::kRedraw:
        break;
    }
    dirty_ = false;
    if (!section) {
      Empty();
      signature_.clear();
      SetVisible(false);
      PreferredSizeChanged();
      return;
    }
    signature_ = std::move(signature);
    Build(*section);
  }

 private:
  const Section* Find() const { return SectionOf(window_.get()); }

  // What the section would draw, as text: the open state, the row metrics, and every group and row.
  std::string SignatureOf(const Section& section) const {
    std::string signature = open_ ? "o" : "c";
    signature += std::to_string(SidebarRowHeight()) + "/" + std::to_string(SidebarRowGap());
    for (const Group& group : section.groups) {
      signature += "|" + group.device + "|" + group.label + (group.phone ? "p" : "") + (group.stale ? "s" : "") + std::to_string(group.updated_at);
      for (const Row& row : group.rows) {
        const ArchiveElsewhereRow offer = ArchiveElsewhereRowOf(group.device, group.label, row.id, group.stale, group.updated_at);
        signature += "\n" + row.id + "\t" + row.url + "\t" + row.title + "\t" + std::to_string(static_cast<int>(offer.state)) + offer.note;
        if (offer.state == ArchiveElsewhereRow::State::kWaiting || !offer.note.empty()) signature += "\t" + std::to_string(ListWidth());  // (its lines are made for a width)
      }
    }
    return signature;
  }

  int ListWidth() const { return (width() > 0 ? width() : 240) - 2 * kSectionInset; }
  void OnBoundsChanged(const gfx::Rect& before) override {
    if (before.width() != width()) ScheduleUpdate();
  }

  static void DismissMenus(views::View* view) {
    if (auto* row = views::AsViewClass<OtherComputerRow>(view)) row->DismissMenu();
    for (views::View* child : view->children()) DismissMenus(child);
  }

  void Build(const Section& section) {
    // The list is made anew: it stays where it was scrolled to, and the keyboard on the row (or the next one, when that row has gone) it was on.
    const gfx::Rect seen = scroll_ ? scroll_->GetVisibleRect() : gfx::Rect();
    const bool header_focused = header_ && header_->HasFocus();
    std::string focused;
    size_t focused_at = 0;
    auto part = OtherComputerRow::Part::kNone;
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (const auto has = rows_[i]->Focused(); has != OtherComputerRow::Part::kNone) {
        focused = rows_[i]->id();
        focused_at = i;
        part = has;
      }
    }
    Empty();
    if (auto* layout = static_cast<views::BoxLayout*>(GetLayoutManager())) layout->set_between_child_spacing(SidebarRowGap());
    const size_t count = section.count();
    const std::string where = other_computers::WhereText(section.groups);
    auto* header = AddChildView(std::make_unique<OtherComputersHeader>(base::BindRepeating(&OtherComputersSection::Toggle, base::Unretained(this)),
                                                                       other_computers::HeaderText(open_, where), count));
    header->SetTooltipText(base::UTF8ToUTF16(other_computers::NamesText(section.groups)));
    header->GetViewAccessibility().SetName(base::UTF8ToUTF16(other_computers::SectionAccessibleName(open_, where, count)));
    header_ = header;
    if (open_) {
      auto scroll = std::make_unique<views::ScrollView>();
      UseSubtleScrollBars(scroll.get());
      scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
      scroll->SetDrawOverflowIndicator(false);
      scroll->SetBackgroundColor(std::nullopt);
      scroll->ClipHeightTo(0, other_computers::kMaxVisibleRows * (SidebarRowHeight() + SidebarRowGap()));
      auto list = std::make_unique<views::View>();
      list->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), SidebarRowGap()));
      for (const Group& group : section.groups) {
        const std::string date = group.stale && group.updated_at > 0
            ? base::UTF16ToUTF8(base::TimeFormatShortDate(base::Time::FromMillisecondsSinceUnixEpoch(group.updated_at))) : std::string();
        for (const Row& row : group.rows) {
          const std::string title = other_computers::RowTitle(row.title, row.url);
          rows_.push_back(list->AddChildView(std::make_unique<OtherComputerRow>(window_.get(), group.device, row.id, row.url, row.vault_url, base::UTF8ToUTF16(title), group.label, date, group.phone,
                                                                ArchiveElsewhereRowOf(group.device, group.label, row.id, group.stale, group.updated_at), ListWidth(), menus_,
                                                                base::BindRepeating(&OtherComputersSection::MenuBalanced, weak_.GetWeakPtr()))));
        }
      }
      scroll->SetContents(std::move(list));
      scroll_ = AddChildView(std::move(scroll));
    }
    Grayscale(this);
    SetVisible(true);
    PreferredSizeChanged();
    if (scroll_ && seen.y() > 0) {
      if (GetWidget()) GetWidget()->LayoutRootViewIfNecessary();
      scroll_->ScrollToOffset(gfx::PointF(0, seen.y()));
    }
    if (part != OtherComputerRow::Part::kNone && !rows_.empty()) {
      const auto same = std::ranges::find_if(rows_, [&](const auto& row) { return row->id() == focused; });
      if (same != rows_.end()) (*same)->Focus(part);
      else rows_[std::min(focused_at, rows_.size() - 1)]->Focus(OtherComputerRow::Part::kRow);
    } else if (part != OtherComputerRow::Part::kNone || header_focused) {
      header_->RequestFocus();
    }
  }
  void Empty() {
    rows_.clear();
    header_ = nullptr;
    scroll_ = nullptr;
    RemoveAllChildViews();
  }

  void Toggle() {
    open_ = !open_;
    signature_.clear();  // the open state is in it, but a click must always redraw
    ScheduleUpdate();
  }
  // A menu was balanced (it ended, or it never started).
  void MenuBalanced() {
    if (!menus_->AnyOpen() && dirty_) {
      ScheduleUpdate();  // after the menu's own callback has returned: its row goes
    }
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  bool open_ = false;  // closed until the person opens it; the window keeps it
  bool dirty_ = false;
  bool scheduled_ = false;
  std::vector<raw_ptr<OtherComputerRow>> rows_;
  raw_ptr<views::View> header_ = nullptr;
  raw_ptr<views::ScrollView> scroll_ = nullptr;
  std::shared_ptr<other_computers::MenuTally> menus_ = std::make_shared<other_computers::MenuTally>();  // the row menus that are really open (never a count of "asked to open")
  std::string signature_;
  base::CallbackListSubscription subscription_;
  base::CallbackListSubscription archive_subscription_;  // what the rows offer changed
  base::WeakPtrFactory<OtherComputersSection> weak_{this};
};
BEGIN_METADATA(OtherComputersSection)
END_METADATA

}  // namespace

void SetOtherComputerTabs(OtherComputersSource source, Sections sections) {
  Store::Get().Set(source, std::move(sections));
}

OtherComputersFeed::OtherComputersFeed(OtherComputersSource source, MappingFn mapping) : source_(source), mapping_(std::move(mapping)) {}

OtherComputersFeed::~OtherComputersFeed() = default;

void OtherComputersFeed::Read(std::vector<crescent::sync::OtherSpaceTabs> tabs, std::optional<std::set<std::string>> members) {
  tabs_ = std::move(tabs);
  members_ = std::move(members);
}

void OtherComputersFeed::SetMembers(std::optional<std::set<std::string>> members) {
  if (members == members_) return;
  members_ = std::move(members);
  Project();
}

void OtherComputersFeed::Project() {
  const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  const OtherComputersMapping mapping = mapping_.Run();
  if (!mapping.ready) {
    SetOtherComputerTabs(source_, {});
    timer_.Stop();
    return;
  }
  SetOtherComputerTabs(source_, other_computers::Build(tabs_, mapping.ids, members_, now, mapping.links ? &*mapping.links : nullptr));
  // The next day a shown device turns "last updated" or is hidden changes what is shown with no read at all: wake then, on a clock that runs through sleep.
  if (const std::optional<int64_t> next = other_computers::NextAgeChange(tabs_, members_, now)) {
    timer_.Start(FROM_HERE, base::Time::FromMillisecondsSinceUnixEpoch(*next), base::BindOnce(&OtherComputersFeed::Project, base::Unretained(this)));
  } else {
    timer_.Stop();
  }
}

void OtherComputersFeed::Clear() {
  tabs_.clear();
  members_.reset();
  timer_.Stop();
  SetOtherComputerTabs(source_, {});
}

std::unique_ptr<views::View> CreateOtherComputersSection(BrowserWindowInterface* browser) {
  // It shows nothing until the first refresh of the window's Spaces (RefreshFoldersPanel), when the window's Space is known.
  return std::make_unique<OtherComputersSection>(browser);
}

void RefreshOtherComputers(BrowserWindowInterface* browser) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view) return;
  if (auto* section = views::AsViewClass<OtherComputersSection>(view->GetViewByID(kOtherComputersViewId))) section->ScheduleUpdate();
}

}  // namespace crescent
