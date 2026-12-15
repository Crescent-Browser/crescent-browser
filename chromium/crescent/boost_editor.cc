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
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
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
#include "ui/views/controls/textarea/textarea.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/window/dialog_delegate.h"
#include "url/gurl.h"

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;

constexpr int kInner = 180;           // the panel is 200 wide with 10 around it
constexpr int kFieldHeight = 84;      // the hue and saturation field
constexpr int kTileSize = 28;         // a font tile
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

// The editor's own state is `boost_`, a copy of the stored Boost that it changes and writes back (at once for a click, at most every 100 ms for a drag).
void CopyEditable(const boost::Boost& from, boost::Boost* to) {
  to->name = from.name;
  to->color_mode = from.color_mode;
  to->hue = from.hue;
  to->saturation = from.saturation;
  to->font = from.font;
  to->font_scale_percent = from.font_scale_percent;
  to->text_case = from.text_case;
  to->zapped = from.zapped;
  to->css = from.css;
  to->js = from.js;
}

std::u16string Shortened(const std::string& name) {
  constexpr size_t kShown = 12;
  if (boost::CountChars(name) <= kShown) return base::UTF8ToUTF16(name);
  return base::UTF8ToUTF16(boost::TruncateChars(name, kShown)) + u"…";
}

class BoostEditorPanel : public views::View, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(BoostEditorPanel, views::View)

 public:
  BoostEditorPanel(BrowserWindowInterface* browser, boost::Boost boost, PeekPanelHooks hooks)
      : window_(browser->GetWeakPtr()), id_(boost.id), boost_(std::move(boost)), hooks_(std::move(hooks)), menu_(this) {
    SetBorder(views::CreateRoundedRectBorder(1, 14, ui::kColorSeparator));
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(9), 7));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    SetPreferredSize(gfx::Size(200, 0));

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

    AddChildView(Caption(u"Colour"));
    field_ = AddChildView(std::make_unique<HueField>(base::BindRepeating(&BoostEditorPanel::ColourPicked, base::Unretained(this))));
    auto* modes = AddChildView(std::make_unique<views::View>());
    auto* modes_layout = modes->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    modes_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
    tint_ = AddMode(modes, modes_layout, u"Tint", u"Tint the site with the colour", boost::ColorMode::kTint);
    invert_ = AddMode(modes, modes_layout, u"Invert", u"Invert (dark): a dark version of the site", boost::ColorMode::kInvert);
    off_ = AddMode(modes, modes_layout, u"Off", u"No colour change", boost::ColorMode::kOff);

    AddChildView(Caption(u"Fonts"));
    auto* grid = AddChildView(std::make_unique<views::View>());
    grid->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 4));
    views::View* row = nullptr;
    int index = 0;
    for (const boost::Font& font : boost::Fonts()) {
      if (index++ % kTilesPerRow == 0) {
        row = grid->AddChildView(std::make_unique<views::View>());
        row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
      }
      const std::string preview = font.preview;
      auto* tile = row->AddChildView(std::make_unique<FontTile>(
          base::BindRepeating(&BoostEditorPanel::FontPicked, base::Unretained(this), std::string(font.key)),
          preview.empty() ? gfx::FontList().DeriveWithSizeDelta(1) : gfx::FontList({preview}, gfx::Font::NORMAL, 14, gfx::Font::Weight::NORMAL)));
      tile->SetTooltipText(base::UTF8ToUTF16(font.key));
      tile->GetViewAccessibility().SetName(u"Font: " + base::UTF8ToUTF16(font.key));
      tiles_.push_back({font.key, tile});
    }

    auto* size_case = AddChildView(std::make_unique<views::View>());
    auto* size_layout = size_case->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    size_ = size_case->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::CycleSize, base::Unretained(this)), u""));
    case_ = size_case->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::CycleCase, base::Unretained(this)), u""));
    for (auto* button : {size_.get(), case_.get()}) {
      Compact(button);
      size_layout->SetFlexForView(button, 1);
    }
    size_->SetTooltipText(u"Text size of this site: 90%, 100%, 110%, 125%, 150%");
    case_->SetTooltipText(u"Letter case: as written, UPPER or lower");

    zap_ = AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::ToggleZap, base::Unretained(this)), u"Zap"));
    Compact(zap_);
    zap_->SetTooltipText(u"Click things on the page to hide them. Esc to stop.");
    zapped_row_ = AddChildView(std::make_unique<views::View>());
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

    code_ = AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&BoostEditorPanel::ShowCode, base::Unretained(this)), u"Code…"));
    Compact(code_);
    code_->SetTooltipText(u"Your own CSS and JavaScript for this site");

    GetViewAccessibility().SetName(u"Boost editor");
    GetViewAccessibility().SetRole(ax::mojom::Role::kDialog);
    if (window_) {
      prefs_.Init(window_->GetProfile()->GetPrefs());
      prefs_.Add(boost::kBoostsPref, base::BindRepeating(&BoostEditorPanel::PrefsChanged, base::Unretained(this)));
    }
    Sync();
  }

  ~BoostEditorPanel() override {
    // A change not written yet is, and the picker leaves the page (which may live on as a tab).
    if (dirty_) Save();
    if (zapping_ && page_) RunBoostScript(page_.get(), boost::ZapStopScript(), base::DoNothing());
  }

  // Called by the code dialog's Save.
  bool SaveCode(const std::string& css, const std::string& js) {
    if (css.size() > boost::kMaxCodeBytes || js.size() > boost::kMaxCodeBytes) return false;
    const bool script_changed = js != boost_.js;
    boost_.css = css;
    boost_.js = js;
    Commit(true);
    Sync();
    // Script runs once for each load: the card's page loads again so that the new one runs.
    if (script_changed && !js.empty()) {
      if (content::WebContents* page = Page()) page->GetController().Reload(content::ReloadType::NORMAL, /*check_for_repost=*/false);
    }
    return true;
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

  // ---- State and the preference

  // Every control as the Boost has it now.
  void Sync() {
    name_->SetText(Shortened(boost_.name) + u" ▾");
    name_->SetTooltipText(base::UTF8ToUTF16(boost_.name + " on " + boost_.host));
    field_->Set(boost_.hue, boost_.saturation);
    tint_->SetSelected(boost_.color_mode == boost::ColorMode::kTint);
    invert_->SetSelected(boost_.color_mode == boost::ColorMode::kInvert);
    off_->SetSelected(boost_.color_mode == boost::ColorMode::kOff);
    for (auto& [key, tile] : tiles_) tile->SetSelected(boost_.font == key);
    size_->SetText(u"Size " + base::UTF8ToUTF16(boost::Percent(boost_.font_scale_percent)));
    size_->SetSelected(boost_.font_scale_percent != boost::kDefaultScalePercent);
    switch (boost_.text_case) {
      case boost::TextCase::kUpper: case_->SetText(u"UPPER"); break;
      case boost::TextCase::kLower: case_->SetText(u"lower"); break;
      case boost::TextCase::kNone: case_->SetText(u"Case"); break;
    }
    case_->SetSelected(boost_.text_case != boost::TextCase::kNone);
    zap_->SetSelected(zapping_);
    zap_->SetText(zapping_ ? u"Zapping… (Esc to stop)" : u"Zap");
    zapped_row_->SetVisible(!boost_.zapped.empty());
    zapped_label_->SetText(u"Zapped: " + base::NumberToString16(boost_.zapped.size()));
    undo_->SetEnabled(!boost_.zapped.empty());
    code_->SetSelected(!boost_.css.empty() || !boost_.js.empty());
    InvalidateLayout();
  }

  void Commit(bool immediate) {
    dirty_ = true;
    if (!immediate && save_timer_.IsRunning()) return;  // the timer saves what changed meanwhile
    Save();
    save_timer_.Start(FROM_HERE, base::Milliseconds(100), base::BindOnce(&BoostEditorPanel::Flush, base::Unretained(this)));
  }
  void Flush() {
    if (dirty_) Save();
  }
  void Save() {
    dirty_ = false;
    if (!window_) return;
    base::AutoReset<bool> writing(&writing_, true);
    const boost::Boost copy = boost_;
    EditBoost(window_->GetProfile(), id_, [&copy](boost::Boost& stored) { CopyEditable(copy, &stored); });
  }
  // The preference changed from outside (a rename in the menu, a switch on the page, the Boost deleted).
  void PrefsChanged() {
    if (writing_ || !window_) return;
    const std::vector<boost::Boost> list = boost::ReadBoosts(window_->GetProfile()->GetPrefs());
    const boost::Boost* now = boost::FindBoost(list, id_);
    if (!now) {
      if (hooks_.close) hooks_.close.Run();  // deleted: the editor goes
      return;
    }
    if (dirty_) {
      boost_.name = now->name;
      boost_.enabled = now->enabled;
    } else {
      boost_ = *now;
    }
    Sync();
  }

  // ---- Controls

  void ColourPicked(double hue, double saturation, bool released) {
    boost_.hue = hue;
    boost_.saturation = saturation;
    // Choosing a colour is asking for it.
    boost_.color_mode = boost::ColorMode::kTint;
    Commit(released);
    tint_->SetSelected(true);
    invert_->SetSelected(false);
    off_->SetSelected(false);
  }
  void ModePicked(boost::ColorMode mode) {
    boost_.color_mode = mode;
    Commit(true);
    Sync();
  }
  void FontPicked(const std::string& key) {
    // The chosen one again takes it off.
    boost_.font = boost_.font == key ? std::string() : key;
    Commit(true);
    Sync();
  }
  void CycleSize() {
    boost_.font_scale_percent = boost::NextScale(boost_.font_scale_percent);
    Commit(true);
    Sync();
  }
  void CycleCase() {
    boost_.text_case = boost::NextCase(boost_.text_case);
    Commit(true);
    Sync();
  }
  void Reset() {
    if (zapping_) StopZap();
    boost::ResetLook(&boost_);
    Commit(true);
    Sync();
  }
  void UndoZap() {
    if (!boost::UndoZapped(&boost_)) return;
    Commit(true);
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

  void ToggleZap() {
    if (zapping_) StopZap();
    else StartZap();
  }
  void StartZap() {
    content::WebContents* page = Page();
    if (!page) return;
    zapping_ = true;
    poll_.Start(FROM_HERE, base::Milliseconds(250), base::BindRepeating(&BoostEditorPanel::Poll, base::Unretained(this)));
    RunBoostScript(page, boost::ZapStartScript(boost_.host), base::BindOnce(&BoostEditorPanel::ZapStarted, weak_.GetWeakPtr()));
    Sync();
  }
  void ZapStarted(base::Value result) {
    const std::string* text = result.GetIfString();
    // Not started: the page is gone, or is not of this Boost's site.
    if (!text || (*text != "started" && *text != "active")) EndZap();
  }
  void Poll() {
    if (poll_in_flight_) return;
    content::WebContents* page = Page();
    if (!page) {
      EndZap();
      return;
    }
    poll_in_flight_ = true;
    RunBoostScript(page, boost::ZapPollScript(), base::BindOnce(&BoostEditorPanel::Polled, weak_.GetWeakPtr()));
  }
  void Polled(base::Value result) {
    poll_in_flight_ = false;
    TakePicks(result);
  }
  void StopZap() {
    poll_.Stop();
    zapping_ = false;
    content::WebContents* page = Page();
    if (page) RunBoostScript(page, boost::ZapStopScript(), base::BindOnce(&BoostEditorPanel::Stopped, weak_.GetWeakPtr()));
    Sync();
  }
  void Stopped(base::Value result) { TakePicks(result); }
  void EndZap() {
    poll_.Stop();
    if (!zapping_) return;
    zapping_ = false;
    Sync();
  }
  // The picker's answer: {"active": bool, "picked": [selectors]} (nothing at all when the page has gone). What was picked is zapped for good; the picker having ended ends
  // the mode here too.
  void TakePicks(const base::Value& result) {
    const std::string* text = result.GetIfString();
    std::optional<base::DictValue> dict = text ? base::JSONReader::ReadDict(*text, base::JSON_PARSE_RFC) : std::nullopt;
    if (!dict) {
      EndZap();
      return;
    }
    bool added = false, refused = false;
    if (const base::ListValue* picked = dict->FindList("picked")) {
      for (const base::Value& selector : *picked) {
        if (!selector.is_string()) continue;
        if (boost::AddZapped(&boost_, selector.GetString())) added = true;
        else refused = true;
      }
    }
    if (added) {
      Commit(true);
      Sync();
    }
    // A pick that could not be kept is shown unhidden again.
    if (refused) {
      if (content::WebContents* page = Page())
        RunBoostScript(page, "(function(){var z=globalThis.__crescentZap;if(z&&z.sheet)z.sheet.replaceSync('');})()", base::DoNothing());
    }
    if (!dict->FindBool("active").value_or(false)) EndZap();
  }

  Window window_;
  const std::string id_;
  boost::Boost boost_;
  PeekPanelHooks hooks_;
  PrefChangeRegistrar prefs_;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
  base::WeakPtr<content::WebContents> page_;  // the card's page, last time it was asked for (the zap picker is stopped on it)
  base::OneShotTimer save_timer_;
  base::RepeatingTimer poll_;
  bool dirty_ = false;
  bool writing_ = false;
  bool zapping_ = false;
  bool poll_in_flight_ = false;

  raw_ptr<LibraryTextButton> close_ = nullptr;
  raw_ptr<LibraryTextButton> name_ = nullptr;
  raw_ptr<LibraryTextButton> reset_ = nullptr;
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
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Save");
  dialog->SetButtonLabel(ui::mojom::DialogButton::kCancel, u"Cancel");
  CodeView* view = dialog->SetContentsView(std::make_unique<CodeView>(boost_.css, boost_.js));
  dialog->SetAcceptCallbackWithClose(base::BindRepeating(
      [](base::WeakPtr<BoostEditorPanel> panel, CodeView* view) -> bool {
        const std::string css = view->Css(), js = view->Js();
        if (css.size() > boost::kMaxCodeBytes || js.size() > boost::kMaxCodeBytes) {
          view->ShowError(u"The CSS and the JavaScript can each be up to 64 KiB.");
          return false;
        }
        if (panel) panel->SaveCode(css, js);
        return true;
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
  return OpenPeekWithPanel(
      browser, GURL("https://" + found->host + "/"),
      base::BindOnce(
          [](Window window, boost::Boost boost, PeekPanelHooks hooks) -> std::unique_ptr<views::View> {
            if (!window) return nullptr;
            return std::make_unique<BoostEditorPanel>(window.get(), std::move(boost), std::move(hooks));
          },
          browser->GetWeakPtr(), *found));
}

}  // namespace crescent
