// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_site.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/reload_type.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/config_service.h"
#include "crescent/notices.h"
#include "crescent/page_bar_view.h"
#include "crescent/subtle_scroll.h"
#include "crescent/superboost_policy.h"
#include "crescent/superboost_service.h"
#include "crescent/superboost_zap.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/text_constants.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"

namespace crescent {
namespace {

constexpr int kPopoverWidth = 320;
constexpr int kPopoverListHeight = 400;  // past this the boosts scroll

content::WebContents* ActivePage(BrowserWindowInterface* browser) {
  auto* tab = browser ? browser->GetTabStripModel()->GetActiveTab() : nullptr;
  return tab ? tab->GetContents() : nullptr;
}

std::vector<SuperBoostRow> ActiveRows(BrowserWindowInterface* browser) {
  return browser ? SuperBoostRowsForPage(browser->GetProfile(), ActivePage(browser)) : std::vector<SuperBoostRow>();
}

void Written(base::WeakPtr<BrowserWindowInterface> browser, base::OnceCallback<void(bool)> done, ConfigWriteResult result) {
  if (!result.ok() && browser) ShowTextNotice(browser.get(), u"SuperBoost not changed: " + base::UTF8ToUTF16(result.message));
  std::move(done).Run(result.ok());
}

void ShowPopover(base::WeakPtr<BrowserWindowInterface> browser) {
  if (!browser) return;
  PageBar* bar = ActivePageBarView(browser.get());
  if (bar && bar->IsDrawn()) {
    bar->ShowSuperBoostPopover();
    return;
  }
  // No page bar to hang it on (full screen): say which boosts there are.
  std::u16string text = u"SuperBoosts for this page: ";
  bool first = true;
  for (const SuperBoostRow& row : ActiveRows(browser.get())) {
    if (!first) text += u", ";
    first = false;
    text += base::UTF8ToUTF16(row.name);
    if (!row.block.empty()) text += u" (" + base::UTF8ToUTF16(row.block) + u")";
  }
  if (!first) ShowTextNotice(browser.get(), text);
}

void StartZap(base::WeakPtr<BrowserWindowInterface> browser) {
  if (browser && !IsSuperBoostZapping(browser.get())) ToggleSuperBoostZap(browser.get());
}

std::unique_ptr<views::Label> PlainLabel(const std::u16string& text) {
  auto label = std::make_unique<views::Label>(text);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetSubpixelRenderingEnabled(false);
  return label;
}

// One boost of the popover: its name and switch, why the switch is off, "Edit CSS…", its Zaps with a button to take each back, and its Scripts switch. The view stays while the boost is listed and is brought up to date in place, so
// that the keyboard focus and a screen reader's place stay where they are.
class SuperBoostRowView : public views::View {
  METADATA_HEADER(SuperBoostRowView, views::View)

 public:
  using RemoveZap = base::RepeatingCallback<void(size_t index)>;
  SuperBoostRowView(SkColor dim, views::Button::PressedCallback toggled, views::Button::PressedCallback edit, RemoveZap remove,
                    views::Button::PressedCallback scripts_toggled, views::Button::PressedCallback reload);
  SuperBoostRowView(const SuperBoostRowView&) = delete;
  SuperBoostRowView& operator=(const SuperBoostRowView&) = delete;
  ~SuperBoostRowView() override;

  // `offer_reload`: the Scripts switch was moved while the popover was open, and a page takes the change when it is loaded again.
  void Update(const SuperBoostRow& row, bool offer_reload);
  // What is shown.
  const SuperBoostRow& row() const { return row_; }
  bool switched_on() const { return toggle_->GetIsOn(); }
  bool scripts_switched_on() const { return scripts_toggle_->GetIsOn(); }

 private:
  // A Zap's line, kept across a refresh by what it names (SuperBoostZapKeys).
  struct ZapLine {
    std::pair<std::string, size_t> key;
    raw_ptr<views::View> line;
    raw_ptr<views::MdTextButton> remove;
  };

  // Brings the lines up to date. One that stays keeps its view; where the one with the focus goes, the focus moves to the next.
  void ShowZaps(const std::vector<std::string>& zaps, bool can_remove);
  void RemovePressed(const std::pair<std::string, size_t>& key);

  const RemoveZap remove_;
  std::vector<ZapLine> lines_;
  SuperBoostRow row_;
  raw_ptr<views::View> zap_list_ = nullptr;
  raw_ptr<views::Label> name_ = nullptr;
  raw_ptr<views::ToggleButton> toggle_ = nullptr;
  raw_ptr<views::Label> block_ = nullptr;
  raw_ptr<views::Label> status_ = nullptr;
  raw_ptr<views::MdTextButton> edit_ = nullptr;
  // The Scripts switch (row 10), under its boost: shown for a boost with a script.js.
  raw_ptr<views::View> scripts_ = nullptr;
  raw_ptr<views::ToggleButton> scripts_toggle_ = nullptr;
  raw_ptr<views::Label> scripts_summary_ = nullptr;
  raw_ptr<views::Label> scripts_status_ = nullptr;
  raw_ptr<views::MdTextButton> reload_ = nullptr;
};

std::unique_ptr<views::Label> NoteLabel(SkColor dim) {
  auto label = PlainLabel(std::u16string());
  label->SetMultiLine(true);
  label->SetMaximumWidth(kPopoverWidth);
  label->SetEnabledColor(dim);
  return label;
}

void SetNote(views::Label* label, const std::string& text) {
  label->SetText(base::UTF8ToUTF16(text));
  label->SetVisible(!text.empty());
}

SuperBoostRowView::SuperBoostRowView(SkColor dim, views::Button::PressedCallback toggled, views::Button::PressedCallback edit, RemoveZap remove,
                                     views::Button::PressedCallback scripts_toggled, views::Button::PressedCallback reload)
    : remove_(std::move(remove)) {
  SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 10));
  auto* line = AddChildView(std::make_unique<views::View>());
  auto* line_layout = line->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 12));
  line_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  name_ = line->AddChildView(PlainLabel(std::u16string()));
  line_layout->SetFlexForView(name_, 1);
  auto toggle = std::make_unique<views::ToggleButton>();
  toggle->SetCallback(std::move(toggled));
  toggle_ = line->AddChildView(std::move(toggle));
  block_ = AddChildView(NoteLabel(dim));
  status_ = AddChildView(NoteLabel(dim));
  auto* buttons = AddChildView(std::make_unique<views::View>());
  buttons->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 8));
  edit_ = buttons->AddChildView(std::make_unique<views::MdTextButton>(std::move(edit), u"Edit CSS…"));
  zap_list_ = AddChildView(std::make_unique<views::View>());
  zap_list_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 4));
  zap_list_->SetVisible(false);
  auto* heading = zap_list_->AddChildView(NoteLabel(dim));
  SetNote(heading, "Zapped on this site:");
  scripts_ = AddChildView(std::make_unique<views::View>());
  scripts_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 6));
  auto* scripts_line = scripts_->AddChildView(std::make_unique<views::View>());
  auto* scripts_layout = scripts_line->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 12));
  scripts_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  scripts_layout->SetFlexForView(scripts_line->AddChildView(PlainLabel(u"Scripts")), 1);
  auto scripts_toggle = std::make_unique<views::ToggleButton>();
  scripts_toggle->SetCallback(std::move(scripts_toggled));
  scripts_toggle_ = scripts_line->AddChildView(std::move(scripts_toggle));
  scripts_summary_ = scripts_->AddChildView(NoteLabel(dim));
  scripts_status_ = scripts_->AddChildView(NoteLabel(dim));
  reload_ = scripts_->AddChildView(std::make_unique<views::MdTextButton>(std::move(reload), u"Reload"));
}

SuperBoostRowView::~SuperBoostRowView() = default;

void SuperBoostRowView::Update(const SuperBoostRow& row, bool offer_reload) {
  row_ = row;
  const std::u16string name = base::UTF8ToUTF16(row.name);
  name_->SetText(name);
  toggle_->GetViewAccessibility().SetName(u"SuperBoost " + name);
  toggle_->SetIsOn(row.on);
  toggle_->SetEnabled(row.block.empty());
  edit_->GetViewAccessibility().SetName(u"Edit CSS of " + name);
  SetNote(block_, row.block);
  SetNote(status_, row.status_line);
  ShowZaps(row.zaps, row.block.empty());
  scripts_->SetVisible(row.script.shown);
  scripts_toggle_->GetViewAccessibility().SetName(u"Scripts of " + name);
  scripts_toggle_->SetIsOn(row.script.on);
  scripts_toggle_->SetEnabled(row.script.on || row.script.block.empty());
  SetNote(scripts_summary_, row.script.summary);
  SetNote(scripts_status_, row.script.on || row.script.block.empty() ? row.script.status : row.script.block);
  reload_->SetVisible(offer_reload);
}

void SuperBoostRowView::ShowZaps(const std::vector<std::string>& zaps, bool can_remove) {
  const std::vector<std::pair<std::string, size_t>> keys = SuperBoostZapKeys(zaps);
  std::vector<std::pair<std::string, size_t>> before;
  std::optional<size_t> focused;
  views::FocusManager* focus = GetFocusManager();
  for (const ZapLine& line : lines_) {
    if (focus && focus->GetFocusedView() == line.remove) focused = before.size();
    before.push_back(line.key);
  }
  std::vector<ZapLine> kept;
  for (ZapLine& line : lines_) {
    if (std::ranges::find(keys, line.key) != keys.end()) {
      kept.push_back(line);
      continue;
    }
    views::View* gone = line.line;
    line.remove = nullptr;
    line.line = nullptr;
    zap_list_->RemoveChildViewT(gone);
  }
  lines_.clear();
  for (size_t index = 0; index < keys.size(); ++index) {
    auto found = std::ranges::find(kept, keys[index], &ZapLine::key);
    if (found == kept.end()) {
      const std::u16string selector = base::UTF8ToUTF16(keys[index].first);
      auto* line = zap_list_->AddChildView(std::make_unique<views::View>());
      auto* layout = line->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 8));
      layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
      // What it hides, as the file says it.
      auto* text = line->AddChildView(PlainLabel(selector));
      text->SetElideBehavior(gfx::ELIDE_MIDDLE);
      text->SetMaximumWidthSingleLine(kPopoverWidth - 90);  // room for the button
      text->SetCustomTooltipText(selector);
      layout->SetFlexForView(text, 1);
      auto* remove = line->AddChildView(std::make_unique<views::MdTextButton>(
          base::BindRepeating(&SuperBoostRowView::RemovePressed, base::Unretained(this), keys[index]), u"Remove"));
      remove->GetViewAccessibility().SetName(u"Remove the Zap of " + selector);
      lines_.push_back({keys[index], line, remove});
    } else {
      lines_.push_back(*found);
    }
    lines_.back().remove->SetEnabled(can_remove);
    zap_list_->ReorderChildView(lines_.back().line, index + 1);  // after the heading
  }
  zap_list_->SetVisible(!lines_.empty());
  if (!focused) return;
  if (const std::optional<size_t> next = SuperBoostZapFocusAfter(before, keys, *focused)) {
    lines_[*next].remove->RequestFocus();
  } else {
    edit_->RequestFocus();
  }
}

void SuperBoostRowView::RemovePressed(const std::pair<std::string, size_t>& key) {
  const auto found = std::ranges::find(lines_, key, &ZapLine::key);
  if (found != lines_.end()) remove_.Run(static_cast<size_t>(found - lines_.begin()));
}

BEGIN_METADATA(SuperBoostRowView)
END_METADATA

class SuperBoostPopover : public views::View, public content::WebContentsObserver {
  METADATA_HEADER(SuperBoostPopover, views::View)

 public:
  SuperBoostPopover(BrowserWindowInterface* browser, content::WebContents* page, SkColor dim)
      : content::WebContentsObserver(page), browser_(browser->GetWeakPtr()), dim_(dim) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 10));
    layout->set_minimum_cross_axis_size(kPopoverWidth);
    none_ = AddChildView(NoteLabel(dim_));
    auto* scroll = AddChildView(std::make_unique<views::ScrollView>());
    scroll->SetBackgroundColor(std::nullopt);
    scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
    scroll->ClipHeightTo(0, kPopoverListHeight);
    UseSubtleScrollBars(scroll);
    auto list = std::make_unique<views::View>();
    list->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 16));
    list_ = scroll->SetContents(std::move(list));
    zap_ = AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&SuperBoostPopover::Zap, weak_.GetWeakPtr()), u"Zap…"));
    zap_->SetTooltipText(u"Hide a part of this page for good");
    auto* footnote = AddChildView(NoteLabel(dim_));
    footnote->SetText(u"Looks saved for this site in Library › Boosts are separate. Both apply.");
    if (SuperBoostService* service = SuperBoostService::Get(browser->GetProfile())) {
      changed_ = service->engine()->Subscribe(base::BindRepeating(&SuperBoostPopover::Refresh, base::Unretained(this)));
    }
    Refresh();
  }

  // content::WebContentsObserver: a page that changes its own address may leave a boost's `paths`, or enter them. (The page bar closes the popover on a new document.)
  void DidFinishNavigation(content::NavigationHandle* navigation) override;

 private:
  std::vector<SuperBoostRow> PageRows() {
    return browser_ && web_contents() ? SuperBoostRowsForPage(browser_->GetProfile(), web_contents()) : std::vector<SuperBoostRow>();
  }

  void Toggled(const std::string& id) {
    const auto shown = rows_.find(id);
    if (!browser_ || shown == rows_.end()) return;
    // The page or the boost may have changed since the row was drawn.
    const std::vector<SuperBoostRow> now = PageRows();
    const auto current = std::ranges::find(now, id, &SuperBoostRow::id);
    if (current == now.end() || !current->block.empty()) {
      const std::string why = current == now.end() ? "It is not for this page any more." : current->block;
      // Not from inside the button's own call: the row may go.
      RefreshSoon();
      ShowTextNotice(browser_.get(), u"SuperBoost not changed: " + base::UTF8ToUTF16(why));
      return;
    }
    // A write that fails puts the switch back as the file has it.
    SetSuperBoostEnabled(browser_.get(), id, shown->second->switched_on(), shown->second->row().seen,
                         base::BindOnce(&SuperBoostPopover::Settled, weak_.GetWeakPtr()));
  }

  void Settled(bool written) {
    if (!written) RefreshSoon();
  }

  void RefreshSoon() {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&SuperBoostPopover::Refresh, weak_.GetWeakPtr()));
  }

  // Picking takes the page's clicks, so the popover goes first. Not from inside the button's own call: closing may take this view with it.
  void Zap() {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&StartZap, browser_));
    if (views::Widget* widget = GetWidget()) widget->Close();
  }

  void Remove(const std::string& id, size_t index) {
    const auto shown = rows_.find(id);
    if (!browser_ || shown == rows_.end()) return;
    const SuperBoostRow& row = shown->second->row();
    if (index >= row.zaps.size()) return;
    // The write is only over the two files this row was drawn from.
    RemoveSuperBoostZap(browser_.get(), id, index, row.zaps[index], row.seen, row.zap_seen);
  }

  // The person's click on a boost's Scripts switch.
  void ScriptsToggled(const std::string& id) {
    const auto shown = rows_.find(id);
    SuperBoostService* service = browser_ ? SuperBoostService::Get(browser_->GetProfile()) : nullptr;
    if (!service || shown == rows_.end()) return;
    const std::vector<SuperBoostRow> now = PageRows();
    const bool on = shown->second->scripts_switched_on();
    if (std::ranges::find(now, id, &SuperBoostRow::id) == now.end() || !service->SetScriptsOn(id, on, shown->second->row().script.seen)) {
      RefreshSoon();
      ShowTextNotice(browser_.get(), u"Scripts not changed: the boost or the page changed. Look again.");
      return;
    }
    reload_.insert(id);
    Refresh();
  }

  void Reload() {
    if (web_contents()) web_contents()->GetController().Reload(content::ReloadType::NORMAL, /*check_for_repost=*/true);
  }

  void Edit(const std::string& id) {
    if (browser_) OpenSuperBoostFolder(browser_->GetProfile(), id);
  }

  // Brings the rows up to date by boost id: one that stays keeps its view.
  void Refresh() {
    const std::vector<SuperBoostRow> rows = PageRows();
    for (auto found = rows_.begin(); found != rows_.end();) {
      if (std::ranges::find(rows, found->first, &SuperBoostRow::id) != rows.end()) {
        ++found;
        continue;
      }
      SuperBoostRowView* gone = found->second;
      found = rows_.erase(found);
      list_->RemoveChildViewT(gone);
    }
    size_t index = 0;
    for (const SuperBoostRow& row : rows) {
      auto found = rows_.find(row.id);
      if (found == rows_.end()) {
        auto view = std::make_unique<SuperBoostRowView>(dim_, base::BindRepeating(&SuperBoostPopover::Toggled, weak_.GetWeakPtr(), row.id),
                                                        base::BindRepeating(&SuperBoostPopover::Edit, weak_.GetWeakPtr(), row.id),
                                                        base::BindRepeating(&SuperBoostPopover::Remove, weak_.GetWeakPtr(), row.id),
                                                        base::BindRepeating(&SuperBoostPopover::ScriptsToggled, weak_.GetWeakPtr(), row.id),
                                                        base::BindRepeating(&SuperBoostPopover::Reload, weak_.GetWeakPtr()));
        found = rows_.emplace(row.id, list_->AddChildView(std::move(view))).first;
      }
      found->second->Update(row, reload_.contains(row.id));
      list_->ReorderChildView(found->second, index++);
    }
    SetNote(none_, rows.empty() ? "No SuperBoost is for this page." : "");
    zap_->SetVisible(browser_ && CanZapSuperBoost(browser_.get()));
    PreferredSizeChanged();
    if (views::Widget* widget = GetWidget()) {
      if (views::BubbleDialogDelegate* bubble = widget->widget_delegate()->AsBubbleDialogDelegate()) bubble->SizeToContents();
    }
  }

  const base::WeakPtr<BrowserWindowInterface> browser_;
  const SkColor dim_;
  raw_ptr<views::Label> none_ = nullptr;
  raw_ptr<views::MdTextButton> zap_ = nullptr;
  raw_ptr<views::View> list_ = nullptr;
  std::map<std::string, raw_ptr<SuperBoostRowView>> rows_;
  std::set<std::string> reload_;  // the boosts whose Scripts switch was moved here
  base::CallbackListSubscription changed_;
  base::WeakPtrFactory<SuperBoostPopover> weak_{this};
};

void SuperBoostPopover::DidFinishNavigation(content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted()) Refresh();
}

BEGIN_METADATA(SuperBoostPopover)
END_METADATA

}  // namespace

bool CanToggleSuperBoost(BrowserWindowInterface* browser) { return !ActiveRows(browser).empty(); }

void ToggleSuperBoost(BrowserWindowInterface* browser) {
  const std::vector<SuperBoostRow> rows = ActiveRows(browser);
  switch (DecideSuperBoostCommand(rows)) {
    case SuperBoostCommandAction::kNone:
      return;
    case SuperBoostCommandAction::kToggle:
      SetSuperBoostEnabled(browser, rows.front().id, !rows.front().on, rows.front().seen, base::DoNothing());
      return;
    case SuperBoostCommandAction::kOpenPopover:
      // After the command bar that asked has closed: its closing would take the popover with it.
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ShowPopover, browser->GetWeakPtr()));
      return;
  }
}

std::u16string SuperBoostCommandName(BrowserWindowInterface* browser) { return SuperBoostCommandTitle(ActiveRows(browser)); }

void SetSuperBoostEnabled(BrowserWindowInterface* browser, const std::string& id, bool on, const std::string& seen, base::OnceCallback<void(bool)> done) {
  ConfigService* config = ConfigService::Get();
  if (!config) {
    std::move(done).Run(false);
    return;
  }
  config->WriteBoostValue(id, {"enabled"}, config::Value::MakeBool(on), seen, base::BindOnce(&Written, browser->GetWeakPtr(), std::move(done)));
}

void OpenSuperBoostFolder(Profile* profile, const std::string& id) {
  ConfigService* config = ConfigService::Get();
  if (!profile || !config || config->config_folder().empty() || !config::IsBoostId(id)) return;
  platform_util::OpenItem(profile, config->config_folder().AppendASCII(config::kSuperBoostsFolderName).AppendASCII(id), platform_util::OPEN_FOLDER,
                          base::DoNothing());
}

std::unique_ptr<views::View> CreateSuperBoostPopoverContents(BrowserWindowInterface* browser, content::WebContents* page, SkColor dim) {
  return std::make_unique<SuperBoostPopover>(browser, page, dim);
}

}  // namespace crescent
