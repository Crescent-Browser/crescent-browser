// Copyright 2026 Crescent Authors. MIT License.
// A Boost's editor (crescent/boost_editor.h): a Peek of the Boost's site and, beside its card, a compact panel of controls. Every change is applied through the preference:
// the Profile's pages of that host (the card's page too, which has the helper like any tab's) restyle from it at once (crescent/boost_engine.h). The zap picker runs in the
// card's page; the panel asks it every 250 ms what was picked (a script's result comes back once, so a page cannot be waited on).
#include "crescent/boost_editor.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/auto_reset.h"
#include "base/functional/function_ref.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "build/build_config.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "crescent/boost_engine.h"
#include "crescent/boost_policy.h"
#include "crescent/boost_store.h"
#include "crescent/boost_views.h"
#include "crescent/library_controls.h"
#include "crescent/peek.h"
#include "crescent/subtle_scroll.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/base/mojom/ui_base_types.mojom.h"
#include "ui/color/color_id.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/controls/textarea/textarea.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/layout_provider.h"
#include "ui/views/view.h"
#include "ui/views/window/dialog_delegate.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;

constexpr int kInner = 180;           // the panel is 200 wide with 10 around it
constexpr int kFieldHeight = 84;      // the hue and saturation field
constexpr int kTileSize = 26;         // a font tile: 6 of them and 5 gaps of 4 are 176, inside the 180
constexpr int kTilesPerRow = 6;       // 18 fonts in 3 rows
constexpr int kMenuRename = 1;
constexpr int kMenuDelete = 2;

// The panel's compact buttons.
LibraryTextButton* Compact(LibraryTextButton* button) {
  button->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(3, 6)));
  button->SetMinSize(gfx::Size(0, 26));
  button->SetTextSizeDelta(-1);
  return button;
}

// Highlights `button` or not, as one of a group where only the current choice is lit. A button the pointer is not over is put back to its resting state first, so a hover
// highlight that was left from an earlier click (a pointer that jumped, a click made without moving over it) is never taken for a choice.
void Mark(LibraryTextButton* button, bool selected) {
  if (button->GetState() != views::Button::STATE_NORMAL && button->GetState() != views::Button::STATE_DISABLED && !button->IsMouseHovered())
    button->SetState(views::Button::STATE_NORMAL);
  button->SetSelected(selected);
}

// ---- The hue and saturation field ----------------------------------------------------------------------------------------------------------------------------------

// Hue along the field, saturation down it (full at the top); a ring marks the colour. Dragging, or the arrow keys, change it.
class HueField : public views::View {
  METADATA_HEADER(HueField, views::View)

 public:
  // `released` is true when the person let go (or pressed a key): the moment to save, where a change while dragging only needs showing.
  using Changed = base::RepeatingCallback<void(double hue, double saturation, bool released)>;

  explicit HueField(Changed changed) : changed_(std::move(changed)) {
    SetPreferredSize(gfx::Size(kInner, kFieldHeight));
    SetFocusBehavior(FocusBehavior::ALWAYS);
    GetViewAccessibility().SetName(u"Colour: hue across, saturation down. Arrow keys move it.");
  }
  void Set(double hue, double saturation) {
    hue_ = hue;
    saturation_ = saturation;
    SchedulePaint();
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::RectF rect(GetLocalBounds());
    {
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      const SkPoint points[2] = {{0, 0}, {rect.width(), 0}};
      std::array<SkColor4f, 7> colors;
      std::array<SkScalar, 7> stops;
      for (size_t i = 0; i < colors.size(); ++i) {
        const SkScalar hsv[3] = {static_cast<SkScalar>(i * 60), 0.85f, 1.0f};
        colors[i] = SkColor4f::FromColor(SkHSVToColor(hsv));
        stops[i] = static_cast<SkScalar>(i) / 6;
      }
      flags.setShader(cc::PaintShader::MakeLinearGradient(points, colors.data(), stops.data(), 7, SkTileMode::kClamp));
      canvas->DrawRoundRect(rect, 8, flags);
    }
    {
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      const SkPoint points[2] = {{0, 0}, {0, rect.height()}};
      const SkColor4f colors[2] = {SkColor4f::FromColor(SkColorSetARGB(0, 235, 235, 235)), SkColor4f::FromColor(SkColorSetARGB(255, 235, 235, 235))};
      const SkScalar stops[2] = {0, 1};
      flags.setShader(cc::PaintShader::MakeLinearGradient(points, colors, stops, 2, SkTileMode::kClamp));
      canvas->DrawRoundRect(rect, 8, flags);
    }
    const gfx::PointF center(static_cast<float>(hue_ / 360.0) * rect.width(), static_cast<float>(1.0 - saturation_) * rect.height());
    const SkScalar hsv[3] = {static_cast<SkScalar>(hue_), static_cast<SkScalar>(saturation_), 1.0f};
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(SkHSVToColor(hsv));
    canvas->DrawCircle(center, 6, fill);
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(2);
    ring.setColor(SK_ColorWHITE);
    canvas->DrawCircle(center, 7, ring);
    ring.setStrokeWidth(1);
    ring.setColor(SkColorSetA(SK_ColorBLACK, 90));
    canvas->DrawCircle(center, 8.5f, ring);
  }
  bool OnMousePressed(const ui::MouseEvent& event) override {
    if (!event.IsOnlyLeftMouseButton()) return false;
    RequestFocus();
    Pick(event.location_f(), false);
    return true;
  }
  bool OnMouseDragged(const ui::MouseEvent& event) override {
    Pick(event.location_f(), false);
    return true;
  }
  void OnMouseReleased(const ui::MouseEvent& event) override { Pick(event.location_f(), true); }
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    double hue = hue_, saturation = saturation_;
    switch (event.key_code()) {
      case ui::VKEY_LEFT: hue -= 5; break;
      case ui::VKEY_RIGHT: hue += 5; break;
      case ui::VKEY_UP: saturation += 0.05; break;
      case ui::VKEY_DOWN: saturation -= 0.05; break;
      default: return false;
    }
    Set(std::clamp(hue, 0.0, 360.0), std::clamp(saturation, 0.0, 1.0));
    changed_.Run(hue_, saturation_, true);
    return true;
  }

 private:
  void Pick(const gfx::PointF& point, bool released) {
    const float w = std::max(1.0f, static_cast<float>(width()) - 1);
    const float h = std::max(1.0f, static_cast<float>(height()) - 1);
    Set(std::clamp(static_cast<double>(point.x() / w), 0.0, 1.0) * 360, 1.0 - std::clamp(static_cast<double>(point.y() / h), 0.0, 1.0));
    changed_.Run(hue_, saturation_, released);
  }

  Changed changed_;
  double hue_ = boost::kDefaultHue;
  double saturation_ = boost::kDefaultSaturation;
};
BEGIN_METADATA(HueField)
END_METADATA

// ---- The code dialog -------------------------------------------------------------------------------------------------------------------------------------------------

// Two text areas, CSS and JavaScript, in a monospace font.
class CodeView : public views::View {
  METADATA_HEADER(CodeView, views::View)

 public:
  CodeView(const std::string& css, const std::string& js) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 6));
    const gfx::FontList mono({"Menlo", "Consolas", "DejaVu Sans Mono", "Courier New"}, gfx::Font::NORMAL, 12, gfx::Font::Weight::NORMAL);
    css_ = AddField(u"CSS (added to this site's pages)", u"/* for example: .sidebar { display: none !important; } */", css, mono);
    js_ = AddField(u"JavaScript (runs once each time a page of this site loads, in its own world: it sees the page's DOM, not its variables)", u"// for example: document.title = 'Reading';", js, mono);
    error_ = AddChildView(std::make_unique<views::Label>());
    error_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    error_->SetEnabledColor(SK_ColorRED);
    error_->SetVisible(false);
  }
  std::string Css() const { return base::UTF16ToUTF8(css_->GetText()); }
  std::string Js() const { return base::UTF16ToUTF8(js_->GetText()); }
  void ShowError(const std::u16string& text) {
    error_->SetText(text);
    error_->SetVisible(true);
  }

 private:
  views::Textarea* AddField(const std::u16string& title, const std::u16string& placeholder, const std::string& text, const gfx::FontList& font) {
    auto* label = AddChildView(std::make_unique<views::Label>(title));
    label->SetMultiLine(true);
    label->SetMaximumWidth(480);
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    auto* area = AddChildView(std::make_unique<views::Textarea>());
    area->SetPreferredSize(gfx::Size(480, 132));
    area->SetFontList(font);
    area->SetPlaceholderText(placeholder);
    area->SetText(base::UTF8ToUTF16(text));
    area->GetViewAccessibility().SetName(title);
    return area;
  }

  raw_ptr<views::Textarea> css_ = nullptr;
  raw_ptr<views::Textarea> js_ = nullptr;
  raw_ptr<views::Label> error_ = nullptr;
};
BEGIN_METADATA(CodeView)
END_METADATA

// A font tile: "Aa" in the family it stands for.
class FontTile : public LibraryTextButton {
  METADATA_HEADER(FontTile, LibraryTextButton)

 public:
  FontTile(PressedCallback callback, const gfx::FontList& font) : LibraryTextButton(std::move(callback), u"Aa") {
    label()->SetFontList(font);
    SetBorder(views::CreateEmptyBorder(gfx::Insets()));
    SetPreferredSize(gfx::Size(kTileSize, kTileSize));
    SetMinSize(gfx::Size(kTileSize, kTileSize));
  }
};
BEGIN_METADATA(FontTile)
END_METADATA

// ---- The panel ---------------------------------------------------------------------------------------------------------------------------------------------------------

std::u16string Shortened(const std::string& name) {
  constexpr size_t kShown = 12;
  if (boost::CountChars(name) <= kShown) return base::UTF8ToUTF16(name);
  return base::UTF8ToUTF16(boost::TruncateChars(name, kShown)) + u"…";
}

// The editor shows `boost_`, a copy of the stored Boost. It never writes the copy back: each change is an operation that is applied to the latest stored record (read again at
// the moment of the write) and saved, so another editor of the same Boost, or a rename or a switch elsewhere, is never undone by this one; after a write the copy is the
// record as it was stored. A colour drag is the one change that waits (at most 100 ms) and keeps only its newest values.
class BoostEditorPanel : public views::View, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(BoostEditorPanel, views::View)

 public:
  BoostEditorPanel(BrowserWindowInterface* browser, boost::Boost boost, PeekPanelHooks hooks)
      : window_(browser->GetWeakPtr()), id_(boost.id), boost_(std::move(boost)), hooks_(std::move(hooks)), menu_(this) {
    SetBorder(views::CreateRoundedRectBorder(1, 14, ui::kColorSeparator));
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(9), 7));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);

    // The header: close, the name with its menu, Reset.
    auto* header = AddChildView(std::make_unique<views::View>());
    auto* header_layout = header->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 2));
    header_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    close_ = header->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::Close, base::Unretained(this)), u""));
    close_->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(vector_icons::kCloseIcon, kColorToolbarButtonIcon, 14));
    close_->SetBorder(views::CreateEmptyBorder(gfx::Insets(5)));
    close_->SetMinSize(gfx::Size(26, 26));
    close_->SetTooltipText(u"Close the Boost editor (Esc)");
    close_->GetViewAccessibility().SetName(u"Close the Boost editor");
    name_ = header->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::ShowMenu, base::Unretained(this)), u""));
    Compact(name_);
    name_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    header_layout->SetFlexForView(name_, 1);
    name_->GetViewAccessibility().SetName(u"Boost name and menu");
    reset_ = header->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::Reset, base::Unretained(this)), u"Reset"));
    Compact(reset_);
    reset_->SetTooltipText(u"Back to the defaults: no colour, font, size, case, zapped elements or code");

    // Why the last change was not saved, when it was not.
    status_ = AddChildView(std::make_unique<views::Label>());
    status_->SetMultiLine(true);
    status_->SetMaximumWidth(kInner);
    status_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    status_->SetFontList(gfx::FontList().DeriveWithSizeDelta(-2));
    status_->SetEnabledColor(SK_ColorRED);
    status_->SetSubpixelRenderingEnabled(false);
    status_->SetVisible(false);

    // The controls scroll when the card is shorter than they are.
    auto scroll = std::make_unique<views::ScrollView>();
    crescent::UseSubtleScrollBars(scroll.get());
    scroll->SetBackgroundColor(std::nullopt);
    scroll->SetDrawOverflowIndicator(false);
    scroll->ClipHeightTo(0, 2000);
    auto body = std::make_unique<views::View>();
    auto* body_layout = body->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 7));
    body_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);

    body->AddChildView(Caption(u"Colour"));
    field_ = body->AddChildView(std::make_unique<HueField>(base::BindRepeating(&BoostEditorPanel::ColourPicked, base::Unretained(this))));
    auto* modes = body->AddChildView(std::make_unique<views::View>());
    auto* modes_layout = modes->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    modes_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
    tint_ = AddMode(modes, modes_layout, u"Tint", u"Tint the site with the colour", boost::ColorMode::kTint);
    invert_ = AddMode(modes, modes_layout, u"Invert", u"Invert (dark): a dark version of the site", boost::ColorMode::kInvert);
    off_ = AddMode(modes, modes_layout, u"Off", u"No colour change", boost::ColorMode::kOff);

    body->AddChildView(Caption(u"Fonts"));
    auto* grid = body->AddChildView(std::make_unique<views::View>());
    grid->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 4));
    views::View* row = nullptr;
    int index = 0;
    for (const boost::Font& font : boost::Fonts()) {
      if (index++ % kTilesPerRow == 0) {
        row = grid->AddChildView(std::make_unique<views::View>());
        row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
      }
#if BUILDFLAG(IS_WIN)
      // The previews are families a Mac has: here the first of the page's own list that this computer has.
      std::string preview = font.stack;
      std::erase(preview, '"');
      if (preview.ends_with(", serif")) preview += ", Times New Roman";  // what the page's `serif` is here
      preview = *font.preview ? gfx::FontList::FirstAvailableOrFirst(preview) : std::string();
#else
      const std::string preview = font.preview;
#endif
      auto* tile = row->AddChildView(std::make_unique<FontTile>(
          base::BindRepeating(&BoostEditorPanel::FontPicked, base::Unretained(this), std::string(font.key)),
          preview.empty() ? gfx::FontList().DeriveWithSizeDelta(1) : gfx::FontList({preview}, gfx::Font::NORMAL, 14, gfx::Font::Weight::NORMAL)));
      tile->SetTooltipText(base::UTF8ToUTF16(font.key));
      tile->GetViewAccessibility().SetName(u"Font: " + base::UTF8ToUTF16(font.key));
      tiles_.push_back({font.key, tile});
    }

    auto* size_case = body->AddChildView(std::make_unique<views::View>());
    auto* size_layout = size_case->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    size_ = size_case->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::CycleSize, base::Unretained(this)), u""));
    case_ = size_case->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::CycleCase, base::Unretained(this)), u""));
    for (auto* button : {size_.get(), case_.get()}) {
      Compact(button);
      size_layout->SetFlexForView(button, 1);
    }
    size_->SetTooltipText(u"Text size of this site: 90%, 100%, 110%, 125%, 150%");
    case_->SetTooltipText(u"Letter case: as written, UPPER or lower");

    zap_ = body->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::ToggleZap, base::Unretained(this)), u"Zap"));
    Compact(zap_);
    zap_->SetTooltipText(u"Click things on the page to hide them. Esc to stop.");
    zapped_row_ = body->AddChildView(std::make_unique<views::View>());
    auto* zapped_layout = zapped_row_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    zapped_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    zapped_label_ = zapped_row_->AddChildView(std::make_unique<views::Label>());
    zapped_label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    zapped_label_->SetEnabledColor(kColorToolbarButtonIcon);
    zapped_label_->SetSubpixelRenderingEnabled(false);
    zapped_layout->SetFlexForView(zapped_label_, 1);
    undo_ = zapped_row_->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::UndoZap, base::Unretained(this)), u"Undo"));
    Compact(undo_);
    undo_->SetTooltipText(u"Bring back the element zapped last");

    code_ = body->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::ShowCode, base::Unretained(this)), u"Code…"));
    Compact(code_);
    code_->SetTooltipText(u"Your own CSS and JavaScript for this site");

    scroll->SetContents(std::move(body));
    layout->SetFlexForView(AddChildView(std::move(scroll)), 1);

    GetViewAccessibility().SetName(u"Boost editor");
    GetViewAccessibility().SetRole(ax::mojom::Role::kDialog);
    if (window_) {
      prefs_.Init(window_->GetProfile()->GetPrefs());
      prefs_.Add(boost::kBoostsPref, base::BindRepeating(&BoostEditorPanel::PrefsChanged, base::Unretained(this)));
    }
    Sync();
  }

  ~BoostEditorPanel() override {
    // A colour that is still waiting is written, and the picker leaves the page (which may live on as a tab).
    FlushColour();
    if (zapping_ && page_ && zap_document_) RunBoostScript(page_.get(), *zap_document_, boost::ZapStopScript(boost_.host), base::DoNothing());
  }

  // Called by the code dialog's Save: empty when it is saved, else why it is not.
  std::u16string SaveCode(const std::string& css, const std::string& js) {
    if (css.size() > boost::kMaxCodeBytes || js.size() > boost::kMaxCodeBytes) return u"The CSS and the JavaScript can each be up to 64 KiB.";
    bool script_changed = false;
    const bool saved = Write([&](boost::Boost& b) {
      script_changed = b.js != js;
      b.css = css;
      b.js = js;
    });
    if (!saved) return status_->GetVisible() ? std::u16string(status_->GetText()) : std::u16string(u"Not saved.");
    Sync();
    // The script runs once for each document: the card's page loads again so that the new one runs.
    if (script_changed && !js.empty()) {
      if (content::WebContents* page = Page()) page->GetController().Reload(content::ReloadType::NORMAL, /*check_for_repost=*/true);
    }
    return std::u16string();
  }
  const boost::Boost& boost() const { return boost_; }

  // views::View:
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    SetBackground(views::CreateRoundedRectBackground(ui::kColorDialogBackground, 14));
  }
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    // Esc from anywhere in the panel ends the zap picker, or else closes the editor.
    if (event.key_code() != ui::VKEY_ESCAPE || event.IsShiftDown() || event.IsControlDown() || event.IsAltDown() || event.IsCommandDown()) return false;
    if (zapping_) StopZap();
    else Close();
    return true;
  }

  // ui::SimpleMenuModel::Delegate:
  void ExecuteCommand(int command, int) override {
    // After the menu is gone: a dialog opens over the window.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](Window window, std::string id, int command) {
                         if (!window) return;
                         if (command == kMenuRename) ShowRenameBoost(window.get(), id);
                         else if (command == kMenuDelete) ShowDeleteBoost(window.get(), id, base::DoNothing());
                       },
                       window_, id_, command));
  }

 private:
  std::unique_ptr<views::Label> Caption(const std::u16string& text) {
    auto label = std::make_unique<views::Label>(text);
    label->SetFontList(gfx::FontList().DeriveWithSizeDelta(-2).DeriveWithWeight(gfx::Font::Weight::BOLD));
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    label->SetEnabledColor(kColorToolbarButtonIcon);
    label->SetSubpixelRenderingEnabled(false);
    return label;
  }
  LibraryTextButton* AddMode(views::View* parent, views::BoxLayout* layout, const std::u16string& text, const std::u16string& tooltip, boost::ColorMode mode) {
    auto* button = parent->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::ModePicked, base::Unretained(this), mode), text));
    Compact(button);
    button->SetTooltipText(tooltip);
    layout->SetFlexForView(button, 1);
    return button;
  }

  content::WebContents* Page() {
    content::WebContents* page = hooks_.page ? hooks_.page.Run() : nullptr;
    if (page) page_ = page->GetWeakPtr();
    return page;
  }

  void Close() {
    if (zapping_) StopZap();
    if (hooks_.close) hooks_.close.Run();
  }

  void ShowStatus(const std::u16string& text) {
    status_->SetText(text);
    status_->SetVisible(!text.empty());
    InvalidateLayout();
  }

  // ---- State and the preference

  // Every control as the Boost has it now.
  void Sync() {
    name_->SetText(Shortened(boost_.name) + u" ▾");
    name_->SetTooltipText(base::UTF8ToUTF16(boost_.name + " on " + boost_.host));
    field_->Set(boost_.hue, boost_.saturation);
    // The colour mode is a group: only the current one is lit (Off when there is no colour).
    Mark(tint_, boost_.color_mode == boost::ColorMode::kTint);
    Mark(invert_, boost_.color_mode == boost::ColorMode::kInvert);
    Mark(off_, boost_.color_mode == boost::ColorMode::kOff);
    for (auto& [key, tile] : tiles_) Mark(tile, boost_.font == key);  // the fonts too: at most one
    size_->SetText(u"Size " + base::UTF8ToUTF16(boost::Percent(boost_.font_scale_percent)));
    Mark(size_, boost_.font_scale_percent != boost::kDefaultScalePercent);
    switch (boost_.text_case) {
      case boost::TextCase::kUpper: case_->SetText(u"UPPER"); break;
      case boost::TextCase::kLower: case_->SetText(u"lower"); break;
      case boost::TextCase::kNone: case_->SetText(u"Case"); break;
    }
    Mark(case_, boost_.text_case != boost::TextCase::kNone);
    Mark(zap_, zapping_);
    zap_->SetText(zapping_ ? u"Zapping… (Esc to stop)" : u"Zap");
    zapped_row_->SetVisible(!boost_.zapped.empty());
    zapped_label_->SetText(u"Zapped: " + base::NumberToString16(boost_.zapped.size()));
    undo_->SetEnabled(!boost_.zapped.empty());
    Mark(code_, !boost_.css.empty() || !boost_.js.empty());
    InvalidateLayout();
  }

  // The stored record, with the colour that is waiting to be written laid over it.
  void TakeStored(const boost::Boost& stored) {
    boost_ = stored;
    if (pending_colour_) {
      boost_.color_mode = boost::ColorMode::kTint;
      boost_.hue = pending_colour_->first;
      boost_.saturation = pending_colour_->second;
    }
  }

  // Applies `edit` to the latest stored record and saves it. False, and nothing saved (the reason shows in the panel), when the Boost is gone, the result breaks a rule, or all the
  // Boosts together would be over the budget; the panel then shows the stored record as it is.
  bool Write(base::FunctionRef<void(boost::Boost&)> edit) {
    if (!window_) return false;
    PrefService* prefs = window_->GetProfile()->GetPrefs();
    std::vector<boost::Boost> list = boost::ReadBoosts(prefs);
    boost::Boost* stored = boost::FindBoost(list, id_);
    if (!stored) {
      if (hooks_.close) hooks_.close.Run();  // deleted elsewhere: the editor goes
      return false;
    }
    edit(*stored);
    const boost::Boost result = *stored;
    std::u16string problem;
    if (!boost::IsValid(result)) problem = u"Not saved: that change is not allowed.";
    else if (!boost::FitsBudget(list)) problem = base::UTF8ToUTF16(std::string_view(boost::kBudgetMessage));
    if (problem.empty()) {
      base::AutoReset<bool> writing(&writing_, true);
      if (!boost::WriteBoosts(prefs, list)) problem = u"Not saved.";
    }
    if (!problem.empty()) {
      ShowStatus(problem);
      const std::vector<boost::Boost> now = boost::ReadBoosts(prefs);
      if (const boost::Boost* current = boost::FindBoost(now, id_)) TakeStored(*current);
      Sync();
      return false;
    }
    ShowStatus(std::u16string());
    TakeStored(result);
    return true;
  }

  // The colour waits for the timer, so a drag writes at most every 100 ms (the first change at once); letting go writes the last one.
  void FlushColour() {
    if (!pending_colour_) return;
    const auto colour = *pending_colour_;
    Write([&colour](boost::Boost& b) {
      b.color_mode = boost::ColorMode::kTint;
      b.hue = colour.first;
      b.saturation = colour.second;
    });
    pending_colour_.reset();
  }

  // The preference changed from outside (a rename in the menu, a switch on the page, another editor, the Boost deleted).
  void PrefsChanged() {
    if (writing_ || !window_) return;
    const std::vector<boost::Boost> list = boost::ReadBoosts(window_->GetProfile()->GetPrefs());
    const boost::Boost* now = boost::FindBoost(list, id_);
    if (!now) {
      if (hooks_.close) hooks_.close.Run();  // deleted: the editor goes
      return;
    }
    TakeStored(*now);
    Sync();
  }

  // ---- Controls

  void ColourPicked(double hue, double saturation, bool released) {
    // Choosing a colour is asking for it.
    pending_colour_ = std::make_pair(hue, saturation);
    boost_.color_mode = boost::ColorMode::kTint;
    boost_.hue = hue;
    boost_.saturation = saturation;
    Mark(tint_, true);
    Mark(invert_, false);
    Mark(off_, false);
    if (released || !colour_timer_.IsRunning()) {
      FlushColour();
      colour_timer_.Start(FROM_HERE, base::Milliseconds(100), base::BindOnce(&BoostEditorPanel::FlushColour, base::Unretained(this)));
    }
  }
  void ModePicked(boost::ColorMode mode) {
    FlushColour();
    Write([mode](boost::Boost& b) { b.color_mode = mode; });
    Sync();
  }
  void FontPicked(const std::string& key) {
    // The chosen one again takes it off.
    Write([&key](boost::Boost& b) { b.font = b.font == key ? std::string() : key; });
    Sync();
  }
  void CycleSize() {
    Write([](boost::Boost& b) { b.font_scale_percent = boost::NextScale(b.font_scale_percent); });
    Sync();
  }
  void CycleCase() {
    Write([](boost::Boost& b) { b.text_case = boost::NextCase(b.text_case); });
    Sync();
  }
  void Reset() {
    // Whatever the picker or a drag had under way is over: a late answer of either is not used.
    CancelZap(/*stop_script=*/true);
    pending_colour_.reset();
    colour_timer_.Stop();
    Write([](boost::Boost& b) { boost::ResetLook(&b); });
    Sync();
  }
  void UndoZap() {
    Write([](boost::Boost& b) { boost::UndoZapped(&b); });
    Sync();
  }
  void ShowMenu() {
    menu_.Clear();
    menu_.AddItem(kMenuRename, u"Rename…");
    menu_.AddItem(kMenuDelete, u"Delete…");
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::CONTEXT_MENU);
    runner_->RunMenuAt(GetWidget(), nullptr, name_->GetBoundsInScreen(), views::MenuAnchorPosition::kTopLeft, ui::mojom::MenuSourceType::kMouse);
  }
  void ShowCode();

  // ---- Zap
  //
  // A picker session belongs to one document of the card's page (zap_document_) and to one epoch: every answer carries the epoch it was asked in, and Reset, a new session or
  // the page changing under the picker moves the epoch on, so an answer from before is dropped. Nothing is ever run in another document.

  void ToggleZap() {
    if (zapping_) StopZap();
    else StartZap();
  }
  void StartZap() {
    content::WebContents* page = Page();
    if (!page) return;
    zap_document_ = BoostDocumentFor(page, boost_.host);
    if (!zap_document_) {
      ShowStatus(u"Zap needs the card to show a page of this site.");
      return;
    }
    ShowStatus(std::u16string());
    ++epoch_;
    zapping_ = true;
    poll_in_flight_ = false;
    poll_.Start(FROM_HERE, base::Milliseconds(250), base::BindRepeating(&BoostEditorPanel::Poll, base::Unretained(this)));
    RunBoostScript(page, *zap_document_, boost::ZapStartScript(boost_.host), base::BindOnce(&BoostEditorPanel::ZapStarted, weak_.GetWeakPtr(), epoch_));
    Sync();
  }
  void ZapStarted(int epoch, base::Value result) {
    if (epoch != epoch_) return;
    const std::string* text = result.GetIfString();
    // Not started: the page is gone, or is not of this Boost's site any more.
    if (!text || (*text != "started" && *text != "active")) CancelZap(/*stop_script=*/false);
  }
  void Poll() {
    if (poll_in_flight_) return;
    content::WebContents* page = Page();
    if (!page || !zap_document_) {
      CancelZap(/*stop_script=*/false);
      return;
    }
    poll_in_flight_ = true;
    RunBoostScript(page, *zap_document_, boost::ZapPollScript(boost_.host), base::BindOnce(&BoostEditorPanel::Polled, weak_.GetWeakPtr(), epoch_));
  }
  void Polled(int epoch, base::Value result) {
    if (epoch != epoch_) return;
    poll_in_flight_ = false;
    TakePicks(result);
  }
  void StopZap() {
    poll_.Stop();
    zapping_ = false;
    content::WebContents* page = Page();
    if (page && zap_document_) RunBoostScript(page, *zap_document_, boost::ZapStopScript(boost_.host), base::BindOnce(&BoostEditorPanel::Stopped, weak_.GetWeakPtr(), epoch_));
    Sync();
  }
  void Stopped(int epoch, base::Value result) {
    if (epoch != epoch_) return;
    TakePicks(result);
    zap_document_.reset();
  }
  // The session is over without an answer to wait for (Reset, or the page changed): late answers are dropped.
  void CancelZap(bool stop_script) {
    ++epoch_;
    poll_.Stop();
    poll_in_flight_ = false;
    const bool was_zapping = zapping_;
    zapping_ = false;
    if (stop_script && was_zapping && zap_document_) {
      if (content::WebContents* page = Page()) RunBoostScript(page, *zap_document_, boost::ZapStopScript(boost_.host), base::DoNothing());
    }
    zap_document_.reset();
    if (was_zapping) Sync();
  }
  // The picker's answer: {"active": bool, "picked": [selectors]} (nothing at all when the document has gone). What was picked is zapped for good, added to the latest stored
  // record; the picker having ended ends the mode here too.
  void TakePicks(const base::Value& result) {
    const std::string* text = result.GetIfString();
    std::optional<base::DictValue> dict = text ? base::JSONReader::ReadDict(*text, base::JSON_PARSE_RFC) : std::nullopt;
    if (!dict) {
      CancelZap(/*stop_script=*/false);
      return;
    }
    std::vector<std::string> picks;
    if (const base::ListValue* picked = dict->FindList("picked")) {
      for (const base::Value& selector : *picked) {
        if (picks.size() >= boost::kMaxPickQueue) break;
        if (selector.is_string()) picks.push_back(selector.GetString());
      }
    }
    if (!picks.empty()) {
      bool refused = false;
      const bool saved = Write([&](boost::Boost& b) {
        for (const std::string& selector : picks)
          if (!boost::AddZapped(&b, selector)) refused = true;
      });
      Sync();
      // A pick that could not be kept is shown again.
      if ((refused || !saved) && zap_document_) {
        if (content::WebContents* page = Page())
          RunBoostScript(page, *zap_document_, "(function(){var z=globalThis.__crescentZap;if(z&&z.sheet)z.sheet.replaceSync('');})()", base::DoNothing());
      }
    }
    if (!dict->FindBool("active").value_or(false)) CancelZap(/*stop_script=*/false);
  }

  Window window_;
  const std::string id_;
  boost::Boost boost_;
  PeekPanelHooks hooks_;
  PrefChangeRegistrar prefs_;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
  base::WeakPtr<content::WebContents> page_;  // the card's page, last time it was asked for (the zap picker is stopped on it)
  base::OneShotTimer colour_timer_;
  base::RepeatingTimer poll_;
  std::optional<std::pair<double, double>> pending_colour_;  // hue and saturation of a drag, not written yet
  std::optional<blink::DocumentToken> zap_document_;
  int epoch_ = 0;
  bool writing_ = false;
  bool zapping_ = false;
  bool poll_in_flight_ = false;

  raw_ptr<LibraryTextButton> close_ = nullptr;
  raw_ptr<LibraryTextButton> name_ = nullptr;
  raw_ptr<LibraryTextButton> reset_ = nullptr;
  raw_ptr<views::Label> status_ = nullptr;
  raw_ptr<HueField> field_ = nullptr;
  raw_ptr<LibraryTextButton> tint_ = nullptr;
  raw_ptr<LibraryTextButton> invert_ = nullptr;
  raw_ptr<LibraryTextButton> off_ = nullptr;
  std::vector<std::pair<std::string, raw_ptr<FontTile>>> tiles_;
  raw_ptr<LibraryTextButton> size_ = nullptr;
  raw_ptr<LibraryTextButton> case_ = nullptr;
  raw_ptr<LibraryTextButton> zap_ = nullptr;
  raw_ptr<views::View> zapped_row_ = nullptr;
  raw_ptr<views::Label> zapped_label_ = nullptr;
  raw_ptr<LibraryTextButton> undo_ = nullptr;
  raw_ptr<LibraryTextButton> code_ = nullptr;
  base::WeakPtrFactory<BoostEditorPanel> weak_{this};
};
BEGIN_METADATA(BoostEditorPanel)
END_METADATA

void BoostEditorPanel::ShowCode() {
  if (!window_) return;
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetTitle(u"Code for " + base::UTF8ToUTF16(boost_.host));
  dialog->set_margins(views::LayoutProvider::Get()->GetDialogInsetsForContentType(views::DialogContentType::kControl, views::DialogContentType::kControl));
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Save");
  dialog->SetButtonLabel(ui::mojom::DialogButton::kCancel, u"Cancel");
  CodeView* view = dialog->SetContentsView(std::make_unique<CodeView>(boost_.css, boost_.js));
  dialog->SetAcceptCallbackWithClose(base::BindRepeating(
      [](base::WeakPtr<BoostEditorPanel> panel, CodeView* view) -> bool {
        if (!panel) return true;
        const std::u16string problem = panel->SaveCode(view->Css(), view->Js());
        if (problem.empty()) return true;
        view->ShowError(problem);
        return false;
      },
      weak_.GetWeakPtr(), base::Unretained(view)));
  constrained_window::CreateBrowserModalDialogViews(std::move(dialog), window_->GetWindow()->GetNativeWindow())->Show();
}

}  // namespace

bool OpenBoostEditor(BrowserWindowInterface* browser, const std::string& id) {
  if (!browser) return false;
  const std::vector<boost::Boost> list = boost::ReadBoosts(browser->GetProfile()->GetPrefs());
  const boost::Boost* found = boost::FindBoost(list, id);
  if (!found) return false;
  // The site's front page. A Boost knows the host alone: the page in front, if it is one of that site, also says whether the site is on plain http or a port of its own (a computer's own server).
  GURL site("https://" + found->host + "/");
  content::WebContents* const page = browser->GetTabStripModel()->GetActiveWebContents();
  if (page && page->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() && page->GetLastCommittedURL().host() == found->host) site = url::Origin::Create(page->GetLastCommittedURL()).GetURL();  // (no name and password with it)
  return OpenPeekWithPanel(
      browser, site,
      base::BindOnce(
          [](Window window, boost::Boost boost, PeekPanelHooks hooks) -> std::unique_ptr<views::View> {
            if (!window) return nullptr;
            return std::make_unique<BoostEditorPanel>(window.get(), std::move(boost), std::move(hooks));
          },
          browser->GetWeakPtr(), *found));
}

}  // namespace crescent
