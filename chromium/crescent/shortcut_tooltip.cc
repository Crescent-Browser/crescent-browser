// Copyright 2026 Crescent Authors. MIT License.
// Shortcut bubbles (crescent/shortcut_tooltip.h). Each window with such a
// button has one host that follows the pointer as the system tooltip does
// (disabled buttons included) and shows the bubble of the button under it; the
// buttons keep their tooltip text for screen readers but draw no system
// tooltip (ui/views/crescent_native_tooltip.h).
// Compiled into //chrome/browser/ui/views/frame:browser_view.
#include "crescent/shortcut_tooltip.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/shortcut_tooltip_policy.h"
#include "crescent/split_close.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/class_property.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/text_utils.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/crescent_native_tooltip.h"
#include "ui/views/event_monitor.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

namespace crescent {
class ShortcutTipBinding;
class ShortcutTipHost;
}  // namespace crescent

DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::ShortcutTipBinding*)
DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::ShortcutTipHost*)

namespace crescent {

namespace {

constexpr int kRadius = 9;
constexpr int kKeycapSize = 20;
// How often a shown bubble checks that the pointer is still there: it may leave
// without an event for this window (onto another window, or a popup that opens
// over the button).
constexpr base::TimeDelta kWatch = base::Milliseconds(150);

// The bubble is dark in every theme, light and dark, as in Arc; with Increase
// Contrast it is black with a white edge.
struct TipColors {
  SkColor bubble, text, detail_fill, cap, cap_text, edge;
};
TipColors Colors() {
  const auto* theme = ui::NativeTheme::GetInstanceForNativeUi();
  if (theme && theme->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore) {
    return {SK_ColorBLACK, SK_ColorWHITE, SkColorSetA(SK_ColorWHITE, 0x40),
            SK_ColorWHITE, SK_ColorBLACK, SK_ColorWHITE};
  }
  return {SkColorSetRGB(0x1E, 0x1E, 0x21), SkColorSetRGB(0xF4, 0xF4, 0xF5), SkColorSetA(SK_ColorWHITE, 0x24),
          SkColorSetRGB(0xE4, 0xE4, 0xE7), SkColorSetRGB(0x1C, 0x1C, 0x1F), SkColorSetA(SK_ColorWHITE, 0x2E)};
}

void SetUpLabel(views::Label* label, SkColor ink, SkColor behind) {
  label->SetAutoColorReadabilityEnabled(false);
  label->SetSubpixelRenderingEnabled(false);
  label->SetEnabledColor(ink);
  label->SetBackgroundColor(behind);
}

std::unique_ptr<views::Label> MakeKeycap(const std::u16string& text) {
  auto label = std::make_unique<views::Label>(text);
  label->SetFontList(label->font_list().DeriveWithSizeDelta(-1).DeriveWithWeight(gfx::Font::Weight::MEDIUM));
  label->SetHorizontalAlignment(gfx::ALIGN_CENTER);
  label->SetPreferredSize(
      gfx::Size(std::max(kKeycapSize, gfx::GetStringWidth(text, label->font_list()) + 10), kKeycapSize));
  return label;
}

std::unique_ptr<views::View> MakeKeyRow() {
  auto row = std::make_unique<views::View>();
  row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                           gfx::Insets(), 3))
      ->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  return row;
}

// A keycap in another popup, in that popup's colours.
class SurfaceKeycap : public views::Label {
  METADATA_HEADER(SurfaceKeycap, views::Label)

 public:
  explicit SurfaceKeycap(const std::u16string& text) : views::Label(text) {
    SetFontList(font_list().DeriveWithSizeDelta(-1).DeriveWithWeight(gfx::Font::Weight::MEDIUM));
    SetHorizontalAlignment(gfx::ALIGN_CENTER);
    SetPreferredSize(gfx::Size(std::max(kKeycapSize, gfx::GetStringWidth(text, font_list()) + 10), kKeycapSize));
    SetAutoColorReadabilityEnabled(false);
    SetSubpixelRenderingEnabled(false);
  }
  void OnThemeChanged() override {
    views::Label::OnThemeChanged();
    const SkColor ink = GetColorProvider()->GetColor(ui::kColorLabelForeground);
    SetEnabledColor(ink);
    SetBackground(views::CreateRoundedRectBackground(SkColorSetA(ink, 0x1C), 5));
  }
};
BEGIN_METADATA(SurfaceKeycap)
END_METADATA

// Everything a bubble shows, to tell whether a shown one is out of date.
std::u16string ShownText(const std::optional<ShortcutTip>& tip) {
  if (!tip) return std::u16string();
  return tip->name + u"\n" + tip->detail + u"\n" + ShortcutInlineText(tip->shortcut, ThisShortcutPlatform());
}

std::unique_ptr<views::View> BubbleContents(const ShortcutTip& tip, const TipColors& colors) {
  auto contents = std::make_unique<views::View>();
  contents->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                                gfx::Insets::VH(5, 9), 8))
      ->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  contents->SetBackground(views::CreateRoundedRectBackground(colors.bubble, kRadius));
  contents->SetBorder(views::CreateRoundedRectBorder(1, kRadius, colors.edge));

  auto* name = contents->AddChildView(std::make_unique<views::Label>(tip.name));
  SetUpLabel(name, colors.text, colors.bubble);
  name->SetFontList(name->font_list().DeriveWithWeight(gfx::Font::Weight::MEDIUM));
  name->SetMaximumWidthSingleLine(260);
  // A name alone is as tall as one with keys.
  name->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(
      std::max(0, (kKeycapSize - name->GetPreferredSize().height()) / 2), 0,
      std::max(0, (kKeycapSize - name->GetPreferredSize().height() + 1) / 2), 0)));

  if (!tip.detail.empty()) {
    auto* detail = contents->AddChildView(std::make_unique<views::Label>(tip.detail));
    SetUpLabel(detail, colors.text, colors.bubble);
    detail->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(2, 8)));
    detail->SetBackground(views::CreateRoundedRectBackground(colors.detail_fill, 10));
    detail->SetMaximumWidthSingleLine(180);
  }
  if (tip.shortcut) {
    const auto caps = ShortcutKeycaps(*tip.shortcut, ThisShortcutPlatform());
    if (!caps.empty()) {
      auto* row = contents->AddChildView(MakeKeyRow());
      for (const std::u16string& cap : caps) {
        auto* key = row->AddChildView(MakeKeycap(cap));
        SetUpLabel(key, colors.cap_text, colors.cap);
        key->SetBackground(views::CreateRoundedRectBackground(colors.cap, 5));
      }
    }
  }
  return contents;
}

}  // namespace

// What a button says in its bubble, owned by the button.
class ShortcutTipBinding : public views::ViewObserver {
 public:
  ShortcutTipBinding(views::View* view, ShortcutTipSource source) : view_(view), source_(std::move(source)) {
    observation_.Observe(view);
    file_keys_ = SubscribeFileKeymap(base::BindRepeating(&ShortcutTipBinding::KeysChanged, base::Unretained(this)));
    PrefService* state = g_browser_process ? g_browser_process->local_state() : nullptr;
    if (state && state->FindPreference(kShortcutOverrides)) {
      prefs_.Init(state);
      prefs_.Add(kShortcutOverrides,
                 base::BindRepeating(&ShortcutTipBinding::KeysChanged, base::Unretained(this)));
    }
  }

  std::optional<ShortcutTip> Tip() const { return view_ ? source_.Run() : std::nullopt; }

  // The screen reader's description: the tip's key.
  void Refresh() {
    if (!view_) return;
    const std::optional<ShortcutTip> tip = source_.Run();
    const std::u16string description =
        tip ? ShortcutDescription(tip->help, tip->shortcut, ThisShortcutPlatform()) : std::u16string();
    if (description != view_->GetViewAccessibility().GetCachedDescription())
      view_->GetViewAccessibility().SetDescription(description);
  }

  // views::ViewObserver:
  void OnViewAddedToWidget(views::View* view) override;
  void OnViewIsDeleting(views::View*) override {
    prefs_.RemoveAll();
    observation_.Reset();
    view_ = nullptr;
  }

 private:
  void KeysChanged() {
    if (view_) RefreshShortcutTooltip(view_);
  }

  raw_ptr<views::View> view_;
  ShortcutTipSource source_;
  base::CallbackListSubscription file_keys_;
  PrefChangeRegistrar prefs_;
  base::ScopedObservation<views::View, views::ViewObserver> observation_{this};
};

// The bubbles of one window: the one for the button under the pointer.
class ShortcutTipHost : public ui::EventObserver, public views::WidgetObserver, public views::ViewObserver {
 public:
  // The window's host, made when its first such button joins it.
  static void Ensure(views::Widget* widget);

  explicit ShortcutTipHost(views::Widget* widget) : widget_(widget) {
    widget_observation_.Observe(widget);
    monitor_ = views::EventMonitor::CreateWindowMonitor(
        this, widget->GetNativeWindow(),
        {ui::EventType::kMouseMoved, ui::EventType::kMouseEntered, ui::EventType::kMouseExited,
         ui::EventType::kMousePressed, ui::EventType::kMouseDragged, ui::EventType::kMousewheel,
         ui::EventType::kScroll, ui::EventType::kKeyPressed});
  }
  ShortcutTipHost(const ShortcutTipHost&) = delete;
  ShortcutTipHost& operator=(const ShortcutTipHost&) = delete;
  ~ShortcutTipHost() override { SetTarget(nullptr); }

  // `view`'s tip may have changed: a bubble showing for it follows.
  void Update(views::View* view);

  // ui::EventObserver:
  void OnEvent(const ui::Event& event) override {
    switch (event.type()) {
      case ui::EventType::kMouseMoved:
      case ui::EventType::kMouseEntered:
      case ui::EventType::kMouseExited:
        Follow();
        break;
      default:
        // A press, drag, key or scroll: no bubble until the pointer leaves.
        dismissed_.SetView(ViewUnderPointer());
        SetTarget(nullptr);
        break;
    }
  }

  // views::WidgetObserver:
  void OnWidgetActivationChanged(views::Widget*, bool active) override {
    if (!active) SetTarget(nullptr);
  }
  void OnWidgetDestroying(views::Widget*) override {
    SetTarget(nullptr);
    monitor_.reset();
    widget_observation_.Reset();
    widget_ = nullptr;
  }

  // views::ViewObserver (the target):
  void OnViewIsDeleting(views::View*) override { SetTarget(nullptr); }
  void OnViewRemovedFromWidget(views::View*) override { SetTarget(nullptr); }

 private:
  // The view with a bubble under the pointer, as the system tooltip finds it.
  views::View* ViewUnderPointer() const;

  // Like the system tooltip, only over the active window (a popup of it too,
  // whether or not the popup has the focus).
  bool CanShow() const {
    return widget_ && widget_->GetPrimaryWindowWidget()->ShouldPaintAsActive() &&
           !views::MenuController::GetActiveInstance();
  }

  void Follow() {
    views::View* view = ViewUnderPointer();
    if (view != dismissed_.view()) dismissed_.SetView(nullptr);
    if (view && view == dismissed_.view()) return;
    if (view != target_) SetTarget(view);
  }

  void SetTarget(views::View* view) {
    delay_.Stop();
    watch_.Stop();
    target_observation_.Reset();
    target_ = nullptr;
    Close();
    if (!view) return;
    target_ = view;
    target_observation_.Observe(view);
    delay_.Start(FROM_HERE, kShortcutTipDelay, base::BindOnce(&ShortcutTipHost::Show, base::Unretained(this)));
  }

  void Watch() {
    if (ViewUnderPointer() != target_ || (bubble_ && !CanShow())) SetTarget(nullptr);
  }

  void Show();

  void Close() {
    if (bubble_ && !bubble_->IsClosed()) bubble_->CloseNow();
    bubble_.reset();
    delegate_.reset();
  }

  raw_ptr<views::Widget> widget_;
  std::unique_ptr<views::EventMonitor> monitor_;
  raw_ptr<views::View> target_ = nullptr;  // Observed: its bubble is pending or shown.
  views::ViewTracker dismissed_;
  std::u16string shown_;  // What the shown bubble says (ShownText).
  base::OneShotTimer delay_;
  base::RepeatingTimer watch_;
  std::unique_ptr<views::BubbleDialogDelegate> delegate_;
  std::unique_ptr<views::Widget> bubble_;
  base::ScopedObservation<views::View, views::ViewObserver> target_observation_{this};
  base::ScopedObservation<views::Widget, views::WidgetObserver> widget_observation_{this};
};

DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(ShortcutTipBinding, kShortcutTipKey)
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(ShortcutTipHost, kShortcutTipHostKey)

void ShortcutTipBinding::OnViewAddedToWidget(views::View* view) {
  ShortcutTipHost::Ensure(view->GetWidget());
  Refresh();  // Its window, and so its key, may be known only now.
}

void ShortcutTipHost::Ensure(views::Widget* widget) {
  views::View* root = widget ? widget->GetRootView() : nullptr;
  if (!root || widget->IsClosed() || root->GetProperty(kShortcutTipHostKey)) return;
  root->SetProperty(kShortcutTipHostKey, std::make_unique<ShortcutTipHost>(widget));
}

views::View* ShortcutTipHost::ViewUnderPointer() const {
  if (!widget_ || widget_->IsClosed() || !widget_->IsVisible()) return nullptr;
  const gfx::Point screen = display::Screen::Get()->GetCursorScreenPoint();
  if (!widget_->GetWindowBoundsInScreen().Contains(screen)) return nullptr;
  // A popup of the window over the pointer covers the button under it. (A bubble that takes no events, as this one and
  // other tooltips, covers nothing the pointer can't reach.)
  for (views::Widget* popup : views::Widget::GetAllOwnedWidgets(widget_->GetNativeView())) {
    if (popup == widget_ || popup == bubble_.get() || !popup->IsVisible() ||
        !popup->GetWindowBoundsInScreen().Contains(screen))
      continue;
    auto* delegate = popup->widget_delegate() ? popup->widget_delegate()->AsBubbleDialogDelegate() : nullptr;
    if (delegate && !delegate->accept_events()) continue;
    return nullptr;
  }
  views::View* root = widget_->GetRootView();
  gfx::Point point = screen;
  views::View::ConvertPointFromScreen(root, &point);
  for (views::View* view = root->GetTooltipHandlerForPoint(point); view; view = view->parent()) {
    if (view->GetProperty(kShortcutTipKey)) return view->IsDrawn() ? view : nullptr;
  }
  return nullptr;
}

void ShortcutTipHost::Show() {
  // Nothing to show: nothing is waited for either, and the next move over a button asks again.
  if (!target_ || ViewUnderPointer() != target_ || !CanShow()) return SetTarget(nullptr);
  auto* binding = target_->GetProperty(kShortcutTipKey);
  const std::optional<ShortcutTip> tip = binding ? binding->Tip() : std::nullopt;
  if (!tip || tip->name.empty()) return SetTarget(nullptr);
  if (tip->before_show) tip->before_show.Run();

  const gfx::Rect button = target_->GetBoundsInScreen();
  const gfx::Rect window = widget_->GetWindowBoundsInScreen();
  const ShortcutTipPlace place = PlaceShortcutTip(button.x(), button.right(), button.bottom(), window.x(),
                                                  window.right(), window.bottom());
  using Arrow = views::BubbleBorder::Arrow;
  Arrow arrow = place.above ? Arrow::BOTTOM_CENTER : Arrow::TOP_CENTER;
  if (place.align != ShortcutTipSideAlign::kCenter) {
    // The delegate mirrors arrows in a right-to-left system; the place is as painted.
    const bool left = (place.align == ShortcutTipSideAlign::kLeft) != base::i18n::IsRTL();
    arrow = place.above ? (left ? Arrow::BOTTOM_LEFT : Arrow::BOTTOM_RIGHT)
                        : (left ? Arrow::TOP_LEFT : Arrow::TOP_RIGHT);
  }
  const TipColors colors = Colors();
  delegate_ = std::make_unique<views::BubbleDialogDelegate>(target_, arrow);
  delegate_->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  delegate_->SetShowCloseButton(false);
  delegate_->SetShowTitle(false);
  delegate_->SetCanActivate(false);
  delegate_->set_accept_events(false);
  delegate_->set_highlight_button_when_shown(false);
  delegate_->set_margins(gfx::Insets());
  delegate_->set_corner_radius(kRadius);
  delegate_->SetBackgroundColor(colors.bubble);
  delegate_->SetAccessibleWindowRole(ax::mojom::Role::kTooltip);
  delegate_->SetAccessibleTitle(tip->name);
  delegate_->SetContentsView(BubbleContents(*tip, colors));
  bubble_ = views::BubbleDialogDelegate::CreateBubble(delegate_.get());
  bubble_->SetVisibilityAnimationTransition(views::Widget::ANIMATE_NONE);
  shown_ = ShownText(tip);  // before showing: a refresh during it compares with this bubble
  bubble_->ShowInactive();
  // Only a shown bubble is watched: no timer runs for nothing.
  watch_.Start(FROM_HERE, kWatch, base::BindRepeating(&ShortcutTipHost::Watch, base::Unretained(this)));
}

void ShortcutTipHost::Update(views::View* view) {
  if (target_ != view || !bubble_) return;
  auto* binding = view->GetProperty(kShortcutTipKey);
  if (binding && ShownText(binding->Tip()) == shown_) return;
  Close();
  // On a later task: the change may come from the middle of a tab or page update.
  delay_.Start(FROM_HERE, base::TimeDelta(), base::BindOnce(&ShortcutTipHost::Show, base::Unretained(this)));
}

std::optional<ui::Accelerator> CurrentShortcut(BrowserWindowInterface* browser, int command) {
  std::vector<ShortcutOverride> overrides;
  PrefService* state = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (state && browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL) {
    if (const auto chosen = ChosenShortcut(state, command)) return *chosen;
    if (auto saved = ReadShortcutOverrides(state)) overrides = std::move(*saved);
  }
  return EffectiveShortcut(overrides, command, PlatformShortcutsFor(command));
}

std::u16string CurrentShortcutText(BrowserWindowInterface* browser, int command) {
  return ShortcutInlineText(CurrentShortcut(browser, command), ThisShortcutPlatform());
}

void SetShortcutTooltip(views::View* view, ShortcutTipSource source) {
  if (!view) return;
  view->SetProperty(views::kCrescentNoNativeTooltipKey, true);
  view->SetProperty(kShortcutTipKey, std::make_unique<ShortcutTipBinding>(view, std::move(source)));
  ShortcutTipHost::Ensure(view->GetWidget());
  view->GetProperty(kShortcutTipKey)->Refresh();
}

void SetShortcutTooltip(views::View* view, BrowserWindowInterface* browser, std::u16string name, int command) {
  SetShortcutTooltip(view, base::BindRepeating(
                               [](base::WeakPtr<BrowserWindowInterface> window, const std::u16string& name,
                                  int command) -> std::optional<ShortcutTip> {
                                 if (!window) return std::nullopt;
                                 return ShortcutTip{.name = name,
                                                    .shortcut = CurrentShortcut(window.get(), command)};
                               },
                               browser ? browser->GetWeakPtr() : base::WeakPtr<BrowserWindowInterface>(),
                               std::move(name), command));
}

void SetShortcutTooltip(views::View* view, BrowserWindowInterface* browser, int command) {
  SetShortcutTooltip(view, base::BindRepeating(
                               [](views::View* button, base::WeakPtr<BrowserWindowInterface> window,
                                  int command) -> std::optional<ShortcutTip> {
                                 if (!window) return std::nullopt;
                                 // A tooltip that says more than the button's name stays in its description.
                                 const std::u16string tip = button->GetTooltipText();
                                 return ShortcutTip{.name = tip,
                                                    .shortcut = CurrentShortcut(window.get(), command),
                                                    .help = tip == button->GetViewAccessibility().GetCachedName()
                                                                ? std::u16string()
                                                                : tip};
                               },
                               // The button owns the source.
                               base::Unretained(view),
                               browser ? browser->GetWeakPtr() : base::WeakPtr<BrowserWindowInterface>(), command));
}

void SetWindowShortcutTooltip(views::View* view, int command) {
  SetShortcutTooltip(view, base::BindRepeating(
                               [](views::View* button, int command) -> std::optional<ShortcutTip> {
                                 views::Widget* widget = button->GetWidget();
                                 views::Widget* primary = widget ? widget->GetPrimaryWindowWidget() : nullptr;
                                 BrowserView* window = primary ? BrowserView::GetBrowserViewForNativeWindow(
                                                                     primary->GetNativeWindow())
                                                               : nullptr;
                                 ShortcutTip tip{.name = button->GetTooltipText()};
                                 if (window) tip.shortcut = CurrentShortcut(window->browser(), command);
                                 return tip;
                               },
                               base::Unretained(view), command));
}

void SetKeyShortcutTooltip(views::View* view, const ui::Accelerator& shortcut) {
  SetShortcutTooltip(view, base::BindRepeating(
                               [](const views::View* button, const ui::Accelerator& shortcut)
                                   -> std::optional<ShortcutTip> {
                                 return ShortcutTip{.name = button->GetTooltipText(), .shortcut = shortcut};
                               },
                               base::Unretained(view), shortcut));
}

void RefreshShortcutTooltip(views::View* view) {
  auto* binding = view ? view->GetProperty(kShortcutTipKey) : nullptr;
  if (!binding) return;
  binding->Refresh();
  views::Widget* widget = view->GetWidget();
  views::View* root = widget ? widget->GetRootView() : nullptr;
  if (auto* host = root ? root->GetProperty(kShortcutTipHostKey) : nullptr) host->Update(view);
}

void SetTabCloseShortcutTooltip(views::View* close_button,
                                base::RepeatingCallback<const tabs::TabInterface*()> tab,
                                base::RepeatingClosure before_show) {
  SetShortcutTooltip(
      close_button,
      base::BindRepeating(
          [](const base::RepeatingCallback<const tabs::TabInterface*()>& row,
             const base::RepeatingClosure& before_show) -> std::optional<ShortcutTip> {
            const tabs::TabInterface* found = row.Run();
            if (!found) return std::nullopt;
            auto* browser = const_cast<tabs::TabInterface*>(found)->GetBrowserWindowInterface();
            if (!browser) return std::nullopt;
            TabStripModel* model = browser->GetTabStripModel();
            const std::optional<TabCloseTip> tip = TabCloseTipFor(
                found->IsPinned(), browser->GetProfile()->IsOffTheRecord(), found->IsSplit(), found->IsActivated(),
                model->IsTabInForeground(model->GetIndexOfTab(found)),
                PinRowButtonOf(const_cast<tabs::TabInterface*>(found)));
            if (!tip) return std::nullopt;
            return ShortcutTip{
                .name = tip->name,
                .shortcut = tip->key ? CurrentShortcut(browser, IDC_CLOSE_TAB) : std::nullopt,
                .before_show = before_show};
          },
          std::move(tab), std::move(before_show)));
}

std::unique_ptr<views::View> CreateShortcutKeycaps(const std::optional<ui::Accelerator>& shortcut) {
  if (!shortcut) return nullptr;
  const auto caps = ShortcutKeycaps(*shortcut, ThisShortcutPlatform());
  if (caps.empty()) return nullptr;
  auto row = MakeKeyRow();
  for (const std::u16string& cap : caps) {
    auto* key = row->AddChildView(std::make_unique<SurfaceKeycap>(cap));
    key->GetViewAccessibility().SetIsIgnored(true);  // The row says it in words.
  }
  row->GetViewAccessibility().SetRole(ax::mojom::Role::kStaticText);
  row->GetViewAccessibility().SetName(ShortcutDescription(u"", shortcut, ThisShortcutPlatform()),
                                      ax::mojom::NameFrom::kAttribute);
  return row;
}

}  // namespace crescent
