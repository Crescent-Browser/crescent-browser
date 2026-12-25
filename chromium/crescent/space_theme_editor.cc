// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/removal_prefs.h"
#include "crescent/space_theme_editor.h"
#include "crescent/space_create_policy.h"
#include "crescent/subtle_scroll.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/rand_util.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_avatar_icon_util.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/views/chrome_typography.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "crescent/command_bar_look.h"
#include "crescent/config_service.h"
#include "crescent/safe_mode.h"
#include "crescent/look_history.h"
#include "crescent/profile_look.h"
#include "crescent/theme_choices.h"
#include "crescent/scroll_hint_policy.h"
#include "crescent/theme_popover_policy.h"
#include "crescent/theme_save.h"
#include "crescent/theme_slots.h"
#include "ui/gfx/text_utils.h"
#include "crescent/page_bar.h"
#include "crescent/prism_views.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/space_icon_policy.h"
#include "crescent/space_menu.h"
#include "crescent/space_operations.h"
#include "crescent/themes.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "ui/gfx/scoped_canvas.h"
#include "base/strings/string_number_conversions.h"
#include "cc/paint/paint_flags.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/base_window.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/slide_animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/views/controls/button/button.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/geometry/size_conversions.h"
#include "ui/native_theme/native_theme.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/window/dialog_delegate.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/controls/webview/webview.h"
#include "base/command_line.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/containers/span.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/strings/stringprintf.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "content/public/browser/web_contents.h"
#include "crescent/start_page.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/event_monitor.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/display/screen.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/layout_provider.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_observer.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;
constexpr int kCreatePanelID = kCreateSpacePanelViewId;
constexpr const char* kDraftKey = kSpaceDraftKey;
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kNewProfileNameField);

// ---------------------------------------------------------------- Model --

const base::DictValue* SpaceRecord(PrefService* prefs, std::string_view id) {
  return FindSpaceRecord(prefs->GetDict(kWorkspaceRegistryPref), id);
}

// Whether the Space keeps its own look (else it follows the Profile's theme).
bool KeepsOwnLook(Profile* profile, std::string_view space) {
  const auto* record = SpaceRecord(profile->GetPrefs(), space);
  return record && SpaceLookSettings(*record, ReadAppearanceMode(profile->GetPrefs())).has_value();
}

// What the Space shows now: its own look, else the Profile's theme (with an
// imported Space colour for Afterglow).
ThemeSettings CurrentLook(Profile* profile, std::string_view space) {
  ThemeSettings profile_look = ReadThemeSettings(profile->GetPrefs());
  const auto* record = SpaceRecord(profile->GetPrefs(), space);
  if (!record) return profile_look;
  if (auto look = SpaceLookSettings(*record, profile_look.prism_mode)) return *look;
  profile_look.space_look = true;
  // Only Afterglow and a palette show grain; starting a look from another theme
  // must not add its default grain to a sidebar that had none.
  if (profile_look.theme.rules != Theme::kAfterglow && profile_look.theme.rules != Theme::kPalette) profile_look.SetGrain(0);
  if (profile_look.theme.rules == Theme::kAfterglow) {
    if (const auto* color = record->FindString("color")) {
      profile_look.custom1 = themecolor::FromHex(*color);
      profile_look.custom3.reset();  // the Profile's third colour goes with the Profile's first
    }
    if (const auto* color = record->FindString("color2")) profile_look.custom2 = themecolor::FromHex(*color);
  }
  return profile_look;
}

std::optional<SkColor> AsSkColor(std::optional<PrismColor> color) {
  return color ? std::optional<SkColor>(SkColor(*color)) : std::nullopt;
}
std::optional<PrismColor> AsPrismColor(std::optional<SkColor> color) {
  return color ? std::optional<PrismColor>(PrismColor(*color)) : std::nullopt;
}

// What is typed in an exact-colour field: "#RRGGBB", with or without the "#".
std::optional<PrismColor> ExactColour(std::u16string_view typed) {
  std::string text = base::UTF16ToUTF8(typed);
  base::TrimWhitespaceASCII(text, base::TRIM_ALL, &text);
  if (!text.empty() && text[0] != '#') text = "#" + text;
  return IsSpaceColor(text) ? themecolor::FromHex(text) : std::nullopt;
}

// The Space record's own colours (crescent/look_history.h).
SpaceColors RecordColors(Profile* profile, std::string_view space) {
  const auto* record = SpaceRecord(profile->GetPrefs(), space);
  return record ? ReadSpaceColors(*record) : SpaceColors();
}

// Saves a Space's look (or, without one, returns the Space to the Profile's
// theme), ends `owner`'s preview (any preview of the Space for kAnyPreviewOwner) and
// applies the saved look once. False when nothing was saved (an unwritable registry,
// or the Space is gone).
bool SaveLook(Window window, std::string space, std::optional<ThemeSettings> look,
              const SpaceColors* restore = nullptr, const base::DictValue* restoring = nullptr,
              PreviewOwner owner = kAnyPreviewOwner) {
  if (!window) return false;
  Profile* profile = window->GetProfile();
  auto* prefs = profile->GetPrefs();
  if (!HasWritableWorkspaceRegistry(prefs)) return false;
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  if (look) look->space_look = false;  // Derived when read, never stored.
  if (!SetSpaceLook(registry, space, SpaceLookToSave(registry, space, look, restoring))) return false;
  // The representative colour (footer, Library) changes with chosen colours,
  // or back to a step's colours on Undo; a texture or preset edit keeps
  // imported Arc colours.
  for (auto& value : *registry.FindList("spaces")) {
    auto& record = value.GetDict();
    if (*record.FindString("id") == space) WriteSpaceColors(record, look, restore);
  }
  prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
  // The preview ends without applying: the one apply below puts the saved look in effect.
  EndSpaceLookPreview(profile->GetOriginalProfile()->GetPath(), space, owner, /*apply=*/false);
  ApplyCrescentTheme(profile, window.get());
  return true;
}

bool SystemDark() {
  return ui::NativeTheme::GetInstanceForNativeUi()->preferred_color_scheme() ==
         ui::NativeTheme::PreferredColorScheme::kDark;
}

// A tile: a theme and one of its shades (crescent/themes.h, in the pickers' order).
using PresetChoice = ThemeSwatch;

bool IsChosen(const ThemeSettings& s, const PresetChoice& choice) {
  if (s.theme.id != choice.theme.id || s.custom1) return false;
  return choice.preset.empty() || ThemePresetInEffect(s.theme, s.preset).id == choice.preset;
}

void StyleLabel(views::Label* label, SkColor color) {
  label->SetSubpixelRenderingEnabled(false);
  label->SetAutoColorReadabilityEnabled(false);
  label->SetEnabledColor(color);
}

// `current` with a preset chosen: the preset's theme and colours, what was set
// of grain, glow, scheme and texture (the rest is the new theme's own), and,
// coming to Afterglow from a theme without grain, Afterglow's own grain rather
// than none. Shared by choosing a preset and by its tile, so the tile shows
// what choosing it makes.
ThemeSettings PresetLook(const ThemeSettings& current, const PresetChoice& choice) {
  ThemeSettings next = current;
  if ((choice.theme.rules == Theme::kAfterglow || choice.theme.rules == Theme::kPalette) &&
      current.theme.rules != choice.theme.rules && next.chosen_grain == 0)
    next.chosen_grain.reset();
  const bool another_theme = next.theme.id != choice.theme.id;
  next.theme = choice.theme;
  if (another_theme) next.DropThemeOwn();
  next.preset = StoredShade(choice.theme, choice.preset);
  next.custom1.reset();
  next.custom2.reset();
  next.custom3.reset();
  return next;
}

class SpaceThemeEditorView;

// What the colour field, the glow wave and the grain dial show and change: the Space theme editor, and a Profile's theme in Settings.
class LookHost {
 public:
  virtual const ThemeSettings& settings() const = 0;
  virtual const ThemeTokens& tokens() const = 0;  // the surface the control is drawn on
  virtual void SetColors(SkColor first, std::optional<SkColor> second, std::optional<SkColor> third,
                         LookSource source = LookSource::kOther) = 0;
  virtual void SetGlow(int value) = 0;
  virtual void SetGrain(int value) = 0;
  // A press on the colour field, slider or dial, until its release.
  virtual void BeginGesture() {}
  virtual void EndGesture() {}

 protected:
  virtual ~LookHost() = default;
};

// ----------------------------------------------------------- Colour field --

// x picks the hue, y runs from vivid (top) to pale (bottom), inside an inset
// so handles stay whole at the edges. Pale pastels (Afterglow presets) fit.
constexpr float kFieldInset = 20;
SkColor ColorAt(const gfx::PointF& point, const gfx::Size& size) {
  const float w = std::max(1.0f, size.width() - 2 * kFieldInset);
  const float h = std::max(1.0f, size.height() - 2 * kFieldInset);
  return SkColor(FieldColor((point.x() - kFieldInset) / w, (point.y() - kFieldInset) / h));
}
gfx::PointF PointFor(SkColor color, const gfx::Size& size) {
  color_utils::HSL hsl;
  color_utils::SkColorToHSL(color, &hsl);
  const double y = std::clamp((hsl.l - 0.45) / 0.45, 0.0, 1.0);
  return gfx::PointF(kFieldInset + static_cast<float>(hsl.h * std::max(1.0f, size.width() - 2 * kFieldInset)),
                     kFieldInset + static_cast<float>(y * std::max(1.0f, size.height() - 2 * kFieldInset)));
}

class ColorField : public views::View {
  METADATA_HEADER(ColorField, views::View)

 public:
  explicit ColorField(LookHost* editor);
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override;
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnMouseCaptureLost() override;
  bool OnKeyPressed(const ui::KeyEvent& event) override;

 private:
  void Move(const gfx::PointF& point);
  raw_ptr<LookHost> editor_;
  int dragging_ = 0;  // 0: colour 1, 1: colour 2, 2: colour 3.
};

// ------------------------------------------------------------ Wave slider --

class WaveSlider : public views::View {
  METADATA_HEADER(WaveSlider, views::View)

 public:
  explicit WaveSlider(LookHost* editor);
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override { Set(event.location_f().x()); return true; }
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnMouseCaptureLost() override;
  bool OnKeyPressed(const ui::KeyEvent& event) override;

 private:
  void Set(float x);
  raw_ptr<LookHost> editor_;
};

// -------------------------------------------------------------- Grain dial --

class GrainDial : public views::View {
  METADATA_HEADER(GrainDial, views::View)

 public:
  explicit GrainDial(LookHost* editor);
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override { Set(event.location_f()); return true; }
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnMouseCaptureLost() override;
  bool OnKeyPressed(const ui::KeyEvent& event) override;

 private:
  void Set(const gfx::PointF& point);
  raw_ptr<LookHost> editor_;
};

// ----------------------------------------------------------- Texture tile --

class TextureTile : public views::Button {
  METADATA_HEADER(TextureTile, views::Button)

 public:
  TextureTile(SpaceThemeEditorView* editor, TextureChoice choice);
  // Named after `look`'s theme, and shown only where `look` is offered this choice (TextureChoices).
  void Follow(const ThemeSettings& look);
  void PaintButtonContents(gfx::Canvas* canvas) override;

 private:
  raw_ptr<SpaceThemeEditorView> editor_;
  TextureChoice choice_;
  gfx::ImageSkia cache_;
  ThemeTokens cache_tokens_;
  gfx::Size cache_size_;
};

// --------------------------------------------------------------- Swatch --

// A preset theme as a miniature of the sidebar it makes: its fill, texture
// and a selected tab in its accent.
class Swatch : public views::Button {
  METADATA_HEADER(Swatch, views::Button)

 public:
  Swatch(SpaceThemeEditorView* editor, size_t index);
  void PaintButtonContents(gfx::Canvas* canvas) override;

 private:
  raw_ptr<SpaceThemeEditorView> editor_;
  size_t index_;
  gfx::ImageSkia cache_;
  ThemeTokens cache_tokens_;
  gfx::Size cache_size_;
};

// ------------------------------------------------------------ Exact colour --

// An exact colour typed in: Apply, or Return, hands it to `apply`; what is not a colour is marked. Controls added after the row's own go to its far end.
class ExactColourRow : public views::View, public views::TextfieldController {
  METADATA_HEADER(ExactColourRow, views::View)

 public:
  explicit ExactColourRow(base::RepeatingCallback<void(PrismColor)> apply) : applied_(std::move(apply)) {
    auto* layout = SetLayoutManager(
        std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    field_ = AddChildView(std::make_unique<views::Textfield>());
    field_->SetPlaceholderText(u"#RRGGBB");
    field_->GetViewAccessibility().SetName(u"Exact colour");
    field_->SetDefaultWidthInChars(8);
    field_->SetBackgroundEnabled(false);
    field_->set_controller(this);
    apply_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&ExactColourRow::Apply, base::Unretained(this)), u"Apply"));
    apply_->SetTextSubpixelRenderingEnabled(false);
    layout->SetFlexForView(AddChildView(std::make_unique<views::View>()), 1);
  }
  ~ExactColourRow() override { field_->set_controller(nullptr); }

  views::Textfield* field() { return field_; }
  views::LabelButton* apply_button() { return apply_; }

  // Follows the look's first colour, except while the field is being typed in.
  void Show(PrismColor colour, SkColor text) {
    if (!field_->HasFocus()) {
      field_->SetText(base::UTF8ToUTF16(themecolor::ToHex(colour)));
      // The field's own ⌘Z undoes typing only, not the editor's updates.
      field_->ClearEditHistory();
      field_->SetInvalid(false);
    }
    field_->SetColor(text);
    apply_->SetEnabledTextColors(text);
  }

  bool HandleKeyEvent(views::Textfield*, const ui::KeyEvent& event) override {
    if (event.type() != ui::EventType::kKeyPressed || event.key_code() != ui::VKEY_RETURN) return false;
    Apply();
    return true;
  }

 private:
  void Apply() {
    const std::optional<PrismColor> colour = ExactColour(field_->GetText());
    field_->SetInvalid(!colour);
    if (colour) applied_.Run(*colour);
  }

  const base::RepeatingCallback<void(PrismColor)> applied_;
  raw_ptr<views::Textfield> field_ = nullptr;
  raw_ptr<views::LabelButton> apply_ = nullptr;
};

BEGIN_METADATA(ExactColourRow)
END_METADATA

// "Save as Theme…", and what the exact colour and it show of a look.
std::unique_ptr<views::LabelButton> MakeSaveThemeButton(base::RepeatingClosure pressed, const std::u16string& description) {
  auto button = std::make_unique<views::LabelButton>(std::move(pressed), u"Save as Theme…");
  button->SetTextSubpixelRenderingEnabled(false);
  button->GetViewAccessibility().SetDescription(description);
  return button;
}
void ShowColourAndSave(ExactColourRow* exact, views::LabelButton* save, const ThemeSettings& look, const ThemeTokens& tokens) {
  exact->Show(PrimaryColor(look), SkColor(tokens.panel_text));
  save->SetEnabledTextColors(SkColor(tokens.panel_text));
  // There is nothing to save from a theme this computer does not have, and safe mode does not write to the config folder.
  const bool safe_mode = SafeModeNow().on;
  save->SetEnabled(!ThemeMissing(look.theme) && !safe_mode);
  save->SetTooltipText(safe_mode ? u"Crescent is in safe mode, so it does not write to your config folder." : std::u16string());
  save->SetTextColor(views::Button::STATE_DISABLED, SkColor(tokens.panel_dim));
}

// ------------------------------------------------------------ Colour slot --

// One colour of the look being edited, named by what it paints; pressing it
// puts its colour in the exact-colour field.
class SlotChip : public views::Button {
  METADATA_HEADER(SlotChip, views::Button)

 public:
  SlotChip(SpaceThemeEditorView* editor, size_t index, const ColourSlot& slot);
  void PaintButtonContents(gfx::Canvas* canvas) override;
  const std::string& name() const { return slot_.name; }
  // The same slot with another colour (the look changed): updated in place,
  // so a chip that has keyboard focus keeps it.
  void SetSlot(const ColourSlot& slot);

 private:
  raw_ptr<SpaceThemeEditorView> editor_;
  ColourSlot slot_;
};

// --------------------------------------------------------- Save as theme --

// What "Save as Theme…" asks: one name. The files are written off the UI
// thread (ConfigService::SaveTheme) while the dialog stays open, and it says
// why where they cannot be.
class SaveThemeView : public views::View, public views::TextfieldController {
  METADATA_HEADER(SaveThemeView, views::View)

 public:
  // `saved` runs with the new theme once it is installed, while the dialog is
  // still there.
  SaveThemeView(ThemeSettings look, base::RepeatingCallback<void(ThemeRef)> saved)
      : look_(std::move(look)), saved_(std::move(saved)) {
    auto* layout = SetLayoutManager(
        std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 8));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    name_ = AddChildView(std::make_unique<views::Textfield>());
    name_->GetViewAccessibility().SetName(u"Theme name");
    name_->SetDefaultWidthInChars(32);
    name_->SetText(base::UTF8ToUTF16(SuggestedThemeName(look_)));
    name_->SelectAll(false);
    name_->set_controller(this);
    // Always there, empty until something is wrong, so the dialog keeps its size.
    error_ = AddChildView(
        std::make_unique<views::Label>(std::u16string(), views::style::CONTEXT_DIALOG_BODY_TEXT, STYLE_RED));
    error_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    error_->SetMultiLine(true);
    error_->SetAllowCharacterBreak(true);  // a path has no spaces to break at
    error_->SizeToFit(320);
  }
  ~SaveThemeView() override { name_->set_controller(nullptr); }

  views::Textfield* name_field() { return name_; }
  bool saving() const { return saving_; }
  base::WeakPtr<SaveThemeView> GetWeakPtr() { return weak_.GetWeakPtr(); }

  // The Save button. The dialog closes itself once the theme is written.
  bool Save() {
    if (saving_) return false;
    const std::string name = base::UTF16ToUTF8(name_->GetText());
    auto* service = ConfigService::Get();
    const std::string problem = !service ? std::string("Themes can't be saved in this window.") : config::ThemeNameProblem(name);
    if (!problem.empty()) {
      Failed(problem);
      return false;
    }
    SetSaving(true);
    service->SaveTheme(MakeSavedTheme(look_, service->themes(), name),
                       base::BindOnce(&SaveThemeView::Finish, weak_.GetWeakPtr(), saved_));
    return false;
  }

  void ContentsChanged(views::Textfield*, const std::u16string&) override {
    SetError(std::u16string());
    name_->SetInvalid(false);
  }

 private:
  static void Finish(base::WeakPtr<SaveThemeView> view, base::RepeatingCallback<void(ThemeRef)> saved,
                     ConfigThemeResult result) {
    if (!result.ok) {
      if (view) {
        view->SetSaving(false);
        view->Failed(result.message);
        view->name_->RequestFocus();
      }
      return;
    }
    // The window went while it was being written: the theme is there, the Space stays. (Installing it painted whatever the re-read changed: theme_apply.cc.)
    if (view) {
      if (const UserTheme* own = FindUserTheme(result.id)) saved.Run(own->Ref());
    }
    if (view && view->GetWidget()) {
      view->GetWidget()->CloseWithReason(views::Widget::ClosedReason::kAcceptButtonClicked);
    }
  }
  // While the files are written there is nothing to change or to cancel.
  void SetSaving(bool saving) {
    saving_ = saving;
    name_->SetEnabled(!saving);
    auto* dialog = GetWidget() ? GetWidget()->widget_delegate()->AsDialogDelegate() : nullptr;
    if (!dialog) return;
    dialog->SetButtonEnabled(ui::mojom::DialogButton::kOk, !saving);
    dialog->SetButtonEnabled(ui::mojom::DialogButton::kCancel, !saving);
  }
  // The dialog takes the height the text needs.
  void SetError(const std::u16string& why) {
    if (error_->GetText() == why) return;
    error_->SetText(why);
    if (views::Widget* widget = GetWidget()) widget->SetSize(widget->GetRootView()->GetPreferredSize({}));
  }
  void Failed(const std::string& why) {
    SetError(base::UTF8ToUTF16(why));
    name_->SetInvalid(true);
    GetViewAccessibility().AnnouncePolitely(base::UTF8ToUTF16(why));
  }

  const ThemeSettings look_;
  const base::RepeatingCallback<void(ThemeRef)> saved_;
  bool saving_ = false;
  raw_ptr<views::Textfield> name_ = nullptr;
  raw_ptr<views::Label> error_ = nullptr;
  base::WeakPtrFactory<SaveThemeView> weak_{this};
};

BEGIN_METADATA(SaveThemeView)
END_METADATA

// Esc and the close button wait for the write, as the Cancel button does.
class SaveThemeDialog : public views::DialogDelegate {
 public:
  explicit SaveThemeDialog(base::WeakPtr<SaveThemeView> view) : view_(std::move(view)) {}
  bool OnCloseRequested(views::Widget::ClosedReason reason) override {
    using Reason = views::Widget::ClosedReason;
    const bool dismissed = reason == Reason::kEscKeyPressed || reason == Reason::kCancelButtonClicked ||
                           reason == Reason::kCloseButtonClicked;
    return !(dismissed && view_ && view_->saving());
  }

 private:
  const base::WeakPtr<SaveThemeView> view_;
};

void ShowSaveThemeDialog(gfx::NativeWindow parent, const ThemeSettings& look,
                         base::RepeatingCallback<void(ThemeRef)> saved, base::OnceClosure closed) {
  auto content = std::make_unique<SaveThemeView>(look, std::move(saved));
  SaveThemeView* view = content.get();
  auto dialog = std::make_unique<SaveThemeDialog>(view->GetWeakPtr());
  dialog->SetTitle(u"Save as Theme");
  dialog->set_margins(views::LayoutProvider::Get()->GetDialogInsetsForContentType(views::DialogContentType::kControl, views::DialogContentType::kControl));
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kOk) | static_cast<int>(ui::mojom::DialogButton::kCancel));
  dialog->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Save");
  dialog->SetInitiallyFocusedView(view->name_field());
  dialog->SetContentsView(std::move(content));
  dialog->SetAcceptCallbackWithClose(base::BindRepeating(&SaveThemeView::Save, base::Unretained(view)));
  dialog->RegisterWindowClosingCallback(std::move(closed));
  constrained_window::CreateBrowserModalDialogViews(std::move(dialog), parent)->Show();
}

// --------------------------------------------------------------- Editor --

// The popover's title, as the header row shows it and VoiceOver names the popover.
constexpr const char16_t* kPopoverTitle = u"Sidebar appearance";

// ------------------------------------------------------ The scroll hint --

// The faint end of the popover's body: its background, fading in from nothing over the lowest rows, so that the chevron has a ground to stand on. It takes no events: the rows under it stay in reach.
class ScrollFade : public views::View {
  METADATA_HEADER(ScrollFade, views::View)

 public:
  explicit ScrollFade(SkColor panel) : panel_(panel) {
    SetCanProcessEventsWithinSubtree(false);
    GetViewAccessibility().SetIsIgnored(true);
    SetPaintToLayer();  // above the scrolling rows, which may be on a layer of their own
    layer()->SetFillsBoundsOpaquely(false);
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const SkPoint points[2] = {{0, 0}, {0, static_cast<float>(height())}};
    const SkColor4f colors[2] = {SkColor4f::FromColor(SkColorSetA(panel_, 0)), SkColor4f::FromColor(SkColorSetA(panel_, 0xFF))};
    const SkScalar stops[2] = {0, 1};
    cc::PaintFlags flags;
    flags.setShader(cc::PaintShader::MakeLinearGradient(points, colors, stops, 2, SkTileMode::kClamp));
    canvas->DrawRect(gfx::RectF(GetLocalBounds()), flags);
  }

 private:
  SkColor panel_;
};
BEGIN_METADATA(ScrollFade)
END_METADATA

// The down chevron: a button ("Show more") that scrolls a page. VoiceOver reaches it while it shows; it takes no Tab stop of its own (the keys scroll the panel as they move the focus).
class ScrollChevron : public views::Button {
  METADATA_HEADER(ScrollChevron, views::Button)

 public:
  ScrollChevron(PressedCallback callback, SkColor ink) : views::Button(std::move(callback)), ink_(ink) {
    SetFocusBehavior(FocusBehavior::ACCESSIBLE_ONLY);
    SetTooltipText(u"Show more");
    GetViewAccessibility().SetRole(ax::mojom::Role::kButton);
    GetViewAccessibility().SetName(u"Show more");
    SetPaintToLayer();  // the nudge moves the layer
    layer()->SetFillsBoundsOpaquely(false);
  }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    if (GetState() == STATE_HOVERED || GetState() == STATE_PRESSED) {
      cc::PaintFlags hover;
      hover.setAntiAlias(true);
      hover.setColor(SkColorSetA(ink_, GetState() == STATE_PRESSED ? 0x26 : 0x18));
      canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), height() / 2.f, hover);
    }
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1.8f);
    flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
    flags.setColor(SkColorSetA(ink_, 0xC0));
    const gfx::PointF centre(width() / 2.f, height() / 2.f);
    canvas->DrawLine(gfx::PointF(centre.x() - 5, centre.y() - 2.5f), gfx::PointF(centre.x(), centre.y() + 2.5f), flags);
    canvas->DrawLine(gfx::PointF(centre.x(), centre.y() + 2.5f), gfx::PointF(centre.x() + 5, centre.y() - 2.5f), flags);
  }
  void StateChanged(ButtonState) override { SchedulePaint(); }

 private:
  SkColor ink_;
};
BEGIN_METADATA(ScrollChevron)
END_METADATA

// The body of the "Sidebar appearance" popover: its scroll view, and over the scroll view's lowest rows the hint that there is more below (crescent/scroll_hint_policy.h, which has every rule): the fade and the
// chevron, shown only while there is more below. A few seconds after the popover opens the chevron bounces, up to three times, until the person scrolls; a click on it scrolls about a page, with a glide
// unless Reduce Motion is on, which also keeps the chevron still.
class HintedScroll : public views::View, public gfx::AnimationDelegate, public views::ViewObserver {
  METADATA_HEADER(HintedScroll, views::View)

 public:
  // `panel` is the popover's background, `ink` its text colour, `rows_shown` the height of what shows of the rows.
  HintedScroll(SkColor panel, SkColor ink, int rows_shown) {
    scroll_ = AddChildView(std::make_unique<views::ScrollView>());
    crescent::UseSubtleScrollBars(scroll_, ink);
    scroll_->SetBackgroundColor(panel);
    // A fixed height, so that the popover keeps its size (and so its place) as the rows come and go.
    scroll_->ClipHeightTo(rows_shown, rows_shown);
    fade_ = AddChildView(std::make_unique<ScrollFade>(panel));
    chevron_ = AddChildView(std::make_unique<ScrollChevron>(base::BindRepeating(&HintedScroll::ScrollDown, base::Unretained(this)), ink));
    fade_->SetVisible(false);
    chevron_->SetVisible(false);
    bounce_.SetTweenType(gfx::Tween::LINEAR);
    glide_.SetTweenType(gfx::Tween::EASE_OUT);
    scrolled_ = scroll_->AddContentsScrolledCallback(base::BindRepeating(&HintedScroll::Scrolled, base::Unretained(this)));
  }

  // The rows, which scroll.
  void SetBody(std::unique_ptr<views::View> body) {
    views::View* rows = body.get();
    scroll_->SetContents(std::move(body));
    contents_observation_.Observe(rows);
  }

  gfx::Size CalculatePreferredSize(const views::SizeBounds& available) const override { return scroll_->GetPreferredSize(available); }
  void Layout(PassKey) override {
    scroll_->SetBoundsRect(GetLocalBounds());
    const int fade = std::min(height(), scroll_hint::kFadeHeight);
    fade_->SetBoundsRect(gfx::Rect(0, height() - fade, width(), fade));
    const int chevron_height = std::min(height(), scroll_hint::kChevronHeight);
    const int chevron_width = std::min(width(), scroll_hint::kChevronWidth);
    chevron_->SetBoundsRect(gfx::Rect((width() - chevron_width) / 2, std::max(0, height() - chevron_height - scroll_hint::kChevronInset), chevron_width, chevron_height));
    Update();
  }
  // The popover is in a window: the first bounce is due a few seconds from now.
  void AddedToWidget() override { ScheduleNudge(); }
  // The wheel over the chevron scrolls the rows, as it does anywhere else in the body.
  bool OnMouseWheel(const ui::MouseWheelEvent& event) override { return scroll_->OnMouseWheel(event); }

  // views::ViewObserver: the rows were laid out again, or moved by a scroll.
  void OnViewBoundsChanged(views::View*) override { Update(); }

  // gfx::AnimationDelegate:
  void AnimationProgressed(const gfx::Animation* animation) override {
    if (animation == &glide_) Glide(gfx::Tween::FloatValueBetween(glide_.GetCurrentValue(), glide_from_, glide_to_));
    else if (animation == &bounce_) PlaceChevron(scroll_hint::NudgeOffset(static_cast<float>(bounce_.GetCurrentValue())));
  }
  void AnimationEnded(const gfx::Animation* animation) override {
    if (animation != &bounce_) return;
    PlaceChevron(0);
    ScheduleNudge();  // none if all went, or the person has scrolled
  }
  void AnimationCanceled(const gfx::Animation* animation) override {
    if (animation == &bounce_) PlaceChevron(0);
  }

 private:
  // More below than shows (scroll_hint::HintVisible): the fade and the chevron come and go with it.
  void Update() {
    views::View* rows = scroll_->contents();
    const bool more = rows && scroll_hint::HintVisible(static_cast<float>(rows->height()), static_cast<float>(scroll_->GetVisibleRect().height()), scroll_->CurrentOffset().y());
    if (more == hint_visible_) return;
    hint_visible_ = more;
    fade_->SetVisible(more);
    chevron_->SetVisible(more);
    if (!more) StopBounce();
  }
  // Something scrolled the rows: the person (wheel, trackpad, bar, a key moving the focus), or this hint's own glide.
  void Scrolled() {
    const float offset = scroll_->CurrentOffset().y();
    if (scroll_hint::ScrolledByUser(offset_, offset, by_hint_)) Engage();
    offset_ = offset;
    Update();
  }
  // The person has used the panel, or the chevron: no more nudges, ever.
  void Engage() {
    engaged_ = true;
    nudge_.Stop();
    StopBounce();
  }
  void ScrollDown() {
    views::View* rows = scroll_->contents();
    if (!rows) return;
    Engage();
    glide_from_ = scroll_->CurrentOffset().y();
    glide_to_ = scroll_hint::PageDownTarget(glide_from_, static_cast<float>(scroll_->GetVisibleRect().height()), static_cast<float>(rows->height()));
    const int ms = scroll_hint::ScrollDurationMs(gfx::Animation::PrefersReducedMotion());
    glide_.Reset(0);
    if (ms == 0 || glide_to_ == glide_from_) {
      Glide(glide_to_);
      return;
    }
    glide_.SetSlideDuration(base::Milliseconds(ms));
    glide_.Show();
  }
  void Glide(float offset) {
    by_hint_ = true;
    scroll_->ScrollToOffset(gfx::PointF(0, offset));
    by_hint_ = false;
  }
  // The nudge: wait for the next bounce (scroll_hint::NudgeDelayMs), then bounce if it is still needed (NudgeGoes).
  void ScheduleNudge() {
    const int delay = scroll_hint::NudgeDelayMs(nudges_, engaged_, gfx::Animation::PrefersReducedMotion());
    if (delay < 0) return;
    nudge_.Start(FROM_HERE, base::Milliseconds(delay), base::BindOnce(&HintedScroll::NudgeDue, base::Unretained(this)));
  }
  void NudgeDue() {
    if (!scroll_hint::NudgeGoes(hint_visible_, engaged_) || gfx::Animation::PrefersReducedMotion()) {
      nudges_ = scroll_hint::kNudges;  // no longer needed: no later one either
      return;
    }
    ++nudges_;
    bounce_.Reset(0);
    bounce_.SetSlideDuration(base::Milliseconds(scroll_hint::kNudgeMs));
    bounce_.Show();
  }
  void StopBounce() {
    bounce_.Reset(0);
    PlaceChevron(0);
  }
  void PlaceChevron(float down) {
    gfx::Transform move;
    move.Translate(0, down);
    chevron_->layer()->SetTransform(move);
  }

  raw_ptr<views::ScrollView> scroll_ = nullptr;
  raw_ptr<ScrollFade> fade_ = nullptr;
  raw_ptr<ScrollChevron> chevron_ = nullptr;
  bool hint_visible_ = false;
  bool engaged_ = false;  // the person scrolled or used the chevron
  bool by_hint_ = false;  // the scroll in progress is the chevron's own
  int nudges_ = 0;
  float offset_ = 0;
  float glide_from_ = 0, glide_to_ = 0;
  base::OneShotTimer nudge_;
  gfx::SlideAnimation bounce_{this};
  gfx::SlideAnimation glide_{this};
  base::CallbackListSubscription scrolled_;
  base::ScopedObservation<views::View, views::ViewObserver> contents_observation_{this};
};
BEGIN_METADATA(HintedScroll)
END_METADATA

// ----------------------------------------------------------- Command bar --

// The colours of the command bar's border or line, each typed in a field of its own: a change shows as soon as it is a colour. With `most` over one, − and + take one
// away and add one.
class BarColoursRow : public views::View, public views::TextfieldController {
  METADATA_HEADER(BarColoursRow, views::View)

 public:
  using Changed = base::RepeatingCallback<void(const BarLineColors&)>;
  BarColoursRow(const std::u16string& name, size_t most, Changed changed) : changed_(std::move(changed)) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    for (size_t i = 0; i < most; ++i) {
      auto* field = AddChildView(std::make_unique<views::Textfield>());
      field->SetPlaceholderText(u"#RRGGBB");
      field->GetViewAccessibility().SetName(most > 1 ? name + u" " + base::NumberToString16(i + 1) : name);
      field->SetDefaultWidthInChars(7);
      field->SetBackgroundEnabled(false);
      field->set_controller(this);
      fields_.push_back(field);
    }
    if (most < 2) return;
    remove_ = AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&BarColoursRow::Step, base::Unretained(this), false), u"−"));
    add_ = AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&BarColoursRow::Step, base::Unretained(this), true), u"+"));
    remove_->GetViewAccessibility().SetName(u"Remove the last colour of the line");
    add_->GetViewAccessibility().SetName(u"Add a colour to the line");
    for (auto* button : {remove_.get(), add_.get()}) {
      button->SetTextSubpixelRenderingEnabled(false);
      button->SetPreferredSize(gfx::Size(24, 24));
      button->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    }
  }
  ~BarColoursRow() override {
    for (views::Textfield* field : fields_) field->set_controller(nullptr);
  }

  // Follows the look, except in the field that is being typed in.
  void Show(const BarLineColors& colours, SkColor ink, SkColor dim) {
    colours_ = colours;
    for (size_t i = 0; i < fields_.size(); ++i) {
      views::Textfield* field = fields_[i];
      field->SetVisible(i < colours.count);
      field->SetColor(ink);
      if (i >= colours.count || field->HasFocus()) continue;
      field->SetText(base::UTF8ToUTF16(themecolor::ToHex(colours.color[i])));
      field->ClearEditHistory();  // its own ⌘Z undoes typing only
      field->SetInvalid(false);
    }
    if (!add_) return;
    remove_->SetEnabled(colours.count > 1);
    add_->SetEnabled(colours.count < fields_.size());
    for (auto* button : {remove_.get(), add_.get()}) {
      button->SetEnabledTextColors(ink);
      button->SetTextColor(views::Button::STATE_DISABLED, dim);
    }
  }
  bool typing() const {
    return std::ranges::any_of(fields_, [](const views::Textfield* field) { return field->HasFocus(); });
  }

  // views::TextfieldController:
  void ContentsChanged(views::Textfield* sender, const std::u16string& text) override {
    const std::optional<PrismColor> colour = ExactColour(text);
    sender->SetInvalid(!colour);
    if (!colour) return;
    BarLineColors next = colours_;
    for (size_t i = 0; i < next.count; ++i)
      if (fields_[i].get() == sender) next.color[i] = *colour;
    changed_.Run(next);
  }

 private:
  void Step(bool more) { changed_.Run(StepBarLineColors(colours_, more)); }

  const Changed changed_;
  BarLineColors colours_;
  std::vector<raw_ptr<views::Textfield>> fields_;
  raw_ptr<views::LabelButton> remove_ = nullptr;
  raw_ptr<views::LabelButton> add_ = nullptr;
};
BEGIN_METADATA(BarColoursRow)
END_METADATA

// A small command bar over the Space's sidebar, as the look being edited draws it.
class BarPreview : public views::View {
  METADATA_HEADER(BarPreview, views::View)

 public:
  BarPreview() {
    SetPreferredSize(gfx::Size(300, 96));
    GetViewAccessibility().SetIsIgnored(true);
  }
  void Show(const ThemeTokens& tokens, AppearanceMode mode) {
    if (tokens_ == tokens && mode_ == mode) return;
    tokens_ = tokens;
    mode_ = mode;
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::RectF bounds(GetLocalBounds());
    {
      gfx::ScopedCanvas clip(canvas);
      canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(bounds), 10, 10)), true);
      PaintSidebarBackdrop(canvas, bounds, tokens_, mode_);
    }
    const CommandBarLook look = CommandBarLookFor(tokens_, mode_);
    gfx::Rect bar = GetLocalBounds();
    bar.Inset(gfx::Insets::VH(12, 16));
    PaintCommandBarPanel(canvas, gfx::RectF(bar), look);
    const gfx::FontList font = gfx::FontList().DeriveWithSizeDelta(-1);
    const auto write = [&](const std::u16string& words, PrismColor colour, int top) {
      canvas->DrawStringRectWithFlags(words, font, SkColor(colour), gfx::Rect(bar.x() + 16, bar.y() + top, bar.width() - 32, 26),
                                      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    };
    write(u"Search or Enter URL…", tokens_.panel_dim, 5);
    // The selected row, as command_bar.cc paints it.
    const gfx::RectF row(bar.x() + 8, bar.y() + 36, bar.width() - 16, 28);
    cc::PaintFlags plate;
    plate.setAntiAlias(true);
    plate.setColor(look.prism ? SkColorSetA(SkColor(tokens_.accent), 0x40) : SkColor(tokens_.panel_selected));
    canvas->DrawRoundRect(row, 7, plate);
    if (look.selection_edge) canvas->FillRect(gfx::Rect(bar.x() + 8, bar.y() + 43, 2, 14), SkColor(tokens_.accent));
    write(u"The selected answer", tokens_.panel_selected_text, 37);
  }

 private:
  ThemeTokens tokens_;
  AppearanceMode mode_ = AppearanceMode::kSpectrum;
};
BEGIN_METADATA(BarPreview)
END_METADATA

// The Space theme editor's "Command bar": the border, the line and where it runs, each the theme's until the Space picks its own, over a preview.
class BarGroup : public views::View {
  METADATA_HEADER(BarGroup, views::View)

 public:
  static constexpr int kInset = 8, kGap = 6;
  // `changed` gets the look with the change made. The group is always `height` high, whatever its rows need (colours that are typed, the reason a border is not drawn):
  // under the preview they scroll, so the bubble keeps its size and its place. `surface` and `ink` are the group's background and text.
  using Changed = base::RepeatingCallback<void(ThemeSettings)>;
  BarGroup(Changed changed, SkColor surface, SkColor ink, int height) : changed_(std::move(changed)) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(kInset), kGap))
        ->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    SetBackground(views::CreateRoundedRectBackground(surface, 14));
    preview_ = AddChildView(std::make_unique<BarPreview>());
    auto* scroll = AddChildView(std::make_unique<HintedScroll>(surface, ink, height - 2 * kInset - kGap - preview_->GetPreferredSize({}).height()));
    auto rows = std::make_unique<views::View>();
    rows->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), kGap))
        ->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    rows_ = rows.get();
    scroll->SetBody(std::move(rows));

    views::View* borders = AddRow(u"Border");
    border_theme_ = AddChoice(borders, u"Theme's", base::BindRepeating(&BarGroup::ChooseBorder, base::Unretained(this), Border::kTheme));
    border_accent_ = AddChoice(borders, u"Accent", base::BindRepeating(&BarGroup::ChooseBorder, base::Unretained(this), Border::kAccent));
    border_colour_ = AddChoice(borders, u"Colour", base::BindRepeating(&BarGroup::ChooseBorder, base::Unretained(this), Border::kColour));
    border_field_ = rows_->AddChildView(std::make_unique<BarColoursRow>(u"The border's colour", 1, base::BindRepeating(&BarGroup::BorderTyped, base::Unretained(this))));
    border_note_ = rows_->AddChildView(std::make_unique<views::Label>());
    border_note_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    border_note_->SetMultiLine(true);
    border_note_->SetMaximumWidth(284);

    views::View* lines = AddRow(u"Line");
    const std::pair<std::optional<BarLine>, const char16_t*> kLines[] = {
        {std::nullopt, u"Theme's"}, {BarLine::kSpectrum, u"Spectrum"}, {BarLine::kAccent, u"Accent"}, {BarLine::kColors, u"Your colours"}, {BarLine::kNone, u"None"}};
    for (const auto& [line, name] : kLines) {
      if (line == BarLine::kColors) lines = AddRow(std::u16string(), u"Line, more choices");  // five do not fit in one row
      line_choices_.push_back({line, AddChoice(lines, name, base::BindRepeating(&BarGroup::ChooseLine, base::Unretained(this), line))});
    }
    line_fields_ = rows_->AddChildView(std::make_unique<BarColoursRow>(u"The line's colour", config::kMaxTokenColors, base::BindRepeating(&BarGroup::LineTyped, base::Unretained(this))));

    views::View* edges = AddRow(u"Where");
    edge_top_ = AddChoice(edges, u"Along the top", base::BindRepeating(&BarGroup::ChooseEdge, base::Unretained(this), BarLineEdge::kTop));
    edge_all_ = AddChoice(edges, u"All round", base::BindRepeating(&BarGroup::ChooseEdge, base::Unretained(this), BarLineEdge::kAll));
  }

  // `painted` is the look as the Space's windows paint it, `ink` and `dim` the text colours of the panel this is on.
  void Show(const ThemeSettings& look, const ThemeTokens& painted, SkColor ink, SkColor dim) {
    look_ = look;
    accent_ = painted.accent;
    preview_->Show(painted, look.prism_mode);
    for (views::Label* caption : captions_) StyleLabel(caption, dim);
    const bool own_border = look.bar_border && *look.bar_border != kBarBorderAccent;
    ShowChoice(border_theme_, !look.bar_border, true, ink, dim);
    ShowChoice(border_accent_, look.bar_border == kBarBorderAccent, true, ink, dim);
    ShowChoice(border_colour_, own_border, true, ink, dim);
    border_field_->SetVisible(own_border);
    border_field_->Show(own_border ? BarLineColors{{*look.bar_border}, 1} : BarLineColors(), ink, dim);
    const std::u16string note = BarBorderNote(look, painted);
    border_note_->SetText(note);
    border_note_->SetVisible(!note.empty());
    StyleLabel(border_note_, dim);
    for (const auto& [line, button] : line_choices_) ShowChoice(button, look.bar_line == line, true, ink, dim);
    line_fields_->SetVisible(look.bar_line == BarLine::kColors);
    line_fields_->Show(look.bar_line_colors, ink, dim);
    // With no line there is nowhere for it to run.
    const bool line_drawn = painted.bar_line != BarLine::kNone;
    ShowChoice(edge_top_, line_drawn && painted.bar_line_edge == BarLineEdge::kTop, line_drawn, ink, dim);
    ShowChoice(edge_all_, line_drawn && painted.bar_line_edge == BarLineEdge::kAll, line_drawn, ink, dim);
  }
  bool typing() const { return border_field_->typing() || line_fields_->typing(); }

 private:
  enum class Border { kTheme, kAccent, kColour };

  views::View* AddRow(const std::u16string& caption, const std::u16string& spoken = std::u16string()) {
    auto* row = rows_->AddChildView(std::make_unique<views::View>());
    auto* layout = row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    row->GetViewAccessibility().SetRole(ax::mojom::Role::kRadioGroup);
    row->GetViewAccessibility().SetName(spoken.empty() ? caption : spoken);
    auto* label = row->AddChildView(std::make_unique<views::Label>(caption));
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    label->SetPreferredSize(gfx::Size(48, 24));
    label->GetViewAccessibility().SetIsIgnored(true);  // the row's name
    captions_.push_back(label);
    return row;
  }
  static views::LabelButton* AddChoice(views::View* row, const std::u16string& name, base::RepeatingClosure chosen) {
    auto* button = row->AddChildView(std::make_unique<views::LabelButton>(std::move(chosen), name));
    button->SetTextSubpixelRenderingEnabled(false);
    button->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    button->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(4, 8)));
    button->GetViewAccessibility().SetRole(ax::mojom::Role::kRadioButton);
    return button;
  }
  static void ShowChoice(views::LabelButton* button, bool chosen, bool enabled, SkColor ink, SkColor dim) {
    button->SetEnabled(enabled);
    button->SetEnabledTextColors(chosen ? ink : dim);
    button->SetTextColor(views::Button::STATE_DISABLED, SkColorSetA(dim, 0x80));
    button->SetBackground(chosen ? views::CreateRoundedRectBackground(SkColorSetA(ink, 0x22), 8) : nullptr);
    button->GetViewAccessibility().SetCheckedState(chosen ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
  }

  void ChooseBorder(Border border) {
    std::optional<PrismColor> next;
    if (border == Border::kAccent) next = kBarBorderAccent;
    if (border == Border::kColour) {
      if (look_.bar_border && *look_.bar_border != kBarBorderAccent) return;
      next = themecolor::WithAlpha(accent_, 0xFF);
    }
    changed_.Run(WithBarBorder(look_, next));
  }
  void BorderTyped(const BarLineColors& colour) { changed_.Run(WithBarBorder(look_, colour.color[0])); }
  void ChooseLine(std::optional<BarLine> line) { changed_.Run(WithBarLine(look_, line, accent_)); }
  void LineTyped(const BarLineColors& colours) { changed_.Run(WithBarLineColors(look_, colours)); }
  void ChooseEdge(BarLineEdge edge) { changed_.Run(WithBarLineEdge(look_, edge)); }

  const Changed changed_;
  ThemeSettings look_;
  PrismColor accent_ = 0;
  raw_ptr<BarPreview> preview_ = nullptr;
  raw_ptr<views::View> rows_ = nullptr;  // what scrolls under it
  std::vector<raw_ptr<views::Label>> captions_;
  raw_ptr<views::LabelButton> border_theme_ = nullptr;
  raw_ptr<views::LabelButton> border_accent_ = nullptr;
  raw_ptr<views::LabelButton> border_colour_ = nullptr;
  raw_ptr<BarColoursRow> border_field_ = nullptr;
  raw_ptr<views::Label> border_note_ = nullptr;
  std::vector<std::pair<std::optional<BarLine>, raw_ptr<views::LabelButton>>> line_choices_;
  raw_ptr<BarColoursRow> line_fields_ = nullptr;
  raw_ptr<views::LabelButton> edge_top_ = nullptr;
  raw_ptr<views::LabelButton> edge_all_ = nullptr;
};
BEGIN_METADATA(BarGroup)
END_METADATA

class SpaceThemeEditorView : public LookHost, public views::View {
  METADATA_HEADER(SpaceThemeEditorView, views::View)

 public:
  static constexpr size_t kSwatchesPerPage = 5;

  // `popover_body` > 0: the editor of Welcome's "Sidebar appearance" popover (ShowProfileThemeEditor, crescent/theme_popover_policy.h): one header row (the title; the
  // light / dark / system switch, Shuffle, Undo; Done) above the rest, which scrolls in a view `popover_body` high. With 0, as in the bubbles beside the sidebar,
  // Shuffle and Undo are a row at the top, the switch is in the colour field's box and everything is in one column.
  SpaceThemeEditorView(Profile* profile, BrowserWindowInterface* window, std::string space, int popover_body = 0)
      : popover_(popover_body > 0),
        window_(window ? window->GetWeakPtr() : nullptr),
        profile_target_(window ? nullptr : profile->GetWeakPtr()),
        profile_path_(profile->GetOriginalProfile()->GetPath()),
        space_(std::move(space)),
        choices_(ThemeSwatches()) {
    settings_ = CurrentLook(profile, space_);
    own_ = profile_target_ || KeepsOwnLook(profile, space_);
    colors_ = RecordColors(profile, space_);
    tokens_ = CurrentThemeTokens(profile);
    for (size_t i = 0; i < choices_.size(); ++i)
      if (IsChosen(settings_, choices_[i])) page_ = i / kSwatchesPerPage;

    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), popover_ ? theme_popover::kRowGap : 10));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);

    // Every row below is added to `host_`: this view, or in the popover the body that scrolls under the header.
    host_ = this;
    if (popover_) {
      BuildHeader();
      // The rows scroll under the header, in a view of a fixed height (so that the popover keeps its size, and so its place, as rows come and go), with a hint at the bottom while there is more below.
      auto* scroll = AddChildView(std::make_unique<HintedScroll>(SkColor(tokens_.panel), SkColor(tokens_.panel_text), popover_body));
      auto body = std::make_unique<views::View>();
      auto* body_layout = body->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(2, 2), 10));
      body_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
      host_ = body.get();
      scroll->SetBody(std::move(body));
    } else {
      // Shuffle and Undo (crescent/look_history.h).
      auto* tools = host_->AddChildView(std::make_unique<views::View>());
      auto* tools_layout = tools->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
      tools_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
      // The command bar's border and line take the colour field's place while this is on: under everything else they would make the bubble taller than a small screen.
      if (window_) {
        bar_toggle_ = tools->AddChildView(std::make_unique<views::LabelButton>(
            base::BindRepeating(&SpaceThemeEditorView::ToggleBarGroup, base::Unretained(this)), u"Command bar"));
        bar_toggle_->SetTooltipText(u"The command bar's border and line in this Space");
        bar_toggle_->SetTextSubpixelRenderingEnabled(false);
        bar_toggle_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(4, 8)));
        bar_toggle_->GetViewAccessibility().SetRole(ax::mojom::Role::kToggleButton);
        tools_layout->SetFlexForView(tools->AddChildView(std::make_unique<views::View>()), 1);
      }
      shuffle_ = tools->AddChildView(std::make_unique<views::LabelButton>(
          base::BindRepeating(&SpaceThemeEditorView::Shuffle, base::Unretained(this)), u"Shuffle"));
      shuffle_->SetTooltipText(u"Suggest a new look");
      undo_ = tools->AddChildView(std::make_unique<views::LabelButton>(
          base::BindRepeating(&SpaceThemeEditorView::Undo, base::Unretained(this)), u"Undo"));
      // The editor's own key (AcceleratorPressed), written for the platform.
      SetShortcutTooltip(undo_, base::BindRepeating([]() -> std::optional<ShortcutTip> {
        return ShortcutTip{.name = u"Undo", .shortcut = ui::Accelerator(ui::VKEY_Z, ui::EF_PLATFORM_ACCELERATOR)};
      }));
      for (auto* button : {shuffle_.get(), undo_.get()}) {
        button->SetTextSubpixelRenderingEnabled(false);
        button->SetHorizontalAlignment(gfx::ALIGN_CENTER);
      }
    }

    // The dotted field: mode toggles, the colour handles, −/+.
    field_box_ = host_->AddChildView(std::make_unique<views::View>());
    auto* box_layout = field_box_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(8, 8), 4));
    box_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    if (!popover_) modes_ = field_box_->AddChildView(BuildModes());
    field_ = field_box_->AddChildView(std::make_unique<ColorField>(this));
    field_->SetPreferredSize(gfx::Size(300, 190));
    steps_ = field_box_->AddChildView(std::make_unique<views::View>());
    auto* steps = steps_.get();
    auto* steps_layout = steps->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 18));
    steps_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
    steps_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    remove_ = steps->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SpaceThemeEditorView::StepColors, base::Unretained(this), false), u"−"));
    add_ = steps->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SpaceThemeEditorView::StepColors, base::Unretained(this), true), u"+"));
    remove_->GetViewAccessibility().SetName(u"Use one colour");
    add_->GetViewAccessibility().SetName(u"Add a second colour");
    for (auto* button : {remove_.get(), add_.get()}) {
      button->SetTextSubpixelRenderingEnabled(false);
      button->SetPreferredSize(gfx::Size(30, 26));
      button->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    }

    if (bar_toggle_) {
      // As high as the colour field's box, whose place it takes.
      bar_group_ = host_->AddChildView(std::make_unique<BarGroup>(base::BindRepeating(&SpaceThemeEditorView::SetBar, base::Unretained(this)),
                                                                  SkColor(themecolor::Mix(tokens_.panel, tokens_.panel_text, 0.06)), SkColor(tokens_.panel_text),
                                                                  field_box_->GetPreferredSize({}).height()));
      bar_group_->SetVisible(false);
    }

    // Preset themes, paged.
    auto* presets = host_->AddChildView(std::make_unique<views::View>());
    auto* presets_layout = presets->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    presets_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    previous_ = presets->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SpaceThemeEditorView::Page, base::Unretained(this), -1), u"‹"));
    swatches_ = presets->AddChildView(std::make_unique<views::View>());
    swatches_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                                   gfx::Insets(), 6));
    presets_layout->SetFlexForView(swatches_, 1);
    next_ = presets->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SpaceThemeEditorView::Page, base::Unretained(this), 1), u"›"));
    previous_->GetViewAccessibility().SetName(u"Previous themes");
    next_->GetViewAccessibility().SetName(u"More themes");
    for (auto* button : {previous_.get(), next_.get()}) {
      button->SetTextSubpixelRenderingEnabled(false);
      button->SetPreferredSize(gfx::Size(22, 30));
    }
    preset_name_ = host_->AddChildView(std::make_unique<views::Label>());
    preset_name_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    // Shown while the look names a theme this computer does not have.
    missing_note_ = host_->AddChildView(std::make_unique<views::Label>());
    // Shown while a theme listed here is standing in with its last good version.
    kept_note_ = host_->AddChildView(std::make_unique<views::Label>());
    themes_note_ = host_->AddChildView(std::make_unique<views::Label>(u"Your own themes come from the config folder's themes folder."));
    for (auto* note : {missing_note_.get(), kept_note_.get(), themes_note_.get()}) {
      note->SetHorizontalAlignment(gfx::ALIGN_CENTER);
      note->SetMultiLine(true);
      note->SetMaximumWidth(300);
    }
    missing_note_->SetVisible(false);
    kept_note_->SetVisible(false);

    // The colours of this look, named by what they paint.
    slots_label_ = host_->AddChildView(std::make_unique<views::Label>(u"Colours in this look"));
    slots_label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    slots_ = host_->AddChildView(std::make_unique<views::View>());
    slots_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                                gfx::Insets(), 4));
    // One line, always there (empty until a chip is pressed), so the editor
    // keeps its size.
    slot_note_ = host_->AddChildView(std::make_unique<views::Label>());
    slot_note_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    slot_note_->SetElideBehavior(gfx::ELIDE_TAIL);
    slot_note_->SetPreferredSize(gfx::Size(300, 16));

    // An exact colour, and the way back to the Profile's theme.
    exact_ = host_->AddChildView(std::make_unique<ExactColourRow>(
        base::BindRepeating(&SpaceThemeEditorView::ApplyColour, base::Unretained(this))));
    use_profile_ = exact_->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SpaceThemeEditorView::UseProfileTheme, base::Unretained(this)), u"Use Profile theme"));
    use_profile_->SetTextSubpixelRenderingEnabled(false);
    use_profile_->SetEnabledTextColors(SkColor(tokens_.panel_text));
    use_profile_->GetViewAccessibility().SetDescription(u"Stop this Space keeping its own look");
    // This look as a theme of one's own, in the config folder.
    auto* keep = host_->AddChildView(std::make_unique<views::View>());
    auto* keep_layout = keep->SetLayoutManager(
        std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
    keep_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
    save_theme_ = keep->AddChildView(MakeSaveThemeButton(
        base::BindRepeating(&SpaceThemeEditorView::AskThemeName, base::Unretained(this)),
        u"Keep this look as a theme of your own"));
    keep->SetVisible(!profile_target_);

    // Intensity (glow) and grain.
    auto* sliders = host_->AddChildView(std::make_unique<views::View>());
    auto* sliders_layout = sliders->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 12));
    sliders_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    wave_ = sliders->AddChildView(std::make_unique<WaveSlider>(this));
    wave_->SetPreferredSize(gfx::Size(210, 64));
    sliders_layout->SetFlexForView(wave_, 1);
    dial_ = sliders->AddChildView(std::make_unique<GrainDial>(this));
    dial_->SetPreferredSize(gfx::Size(76, 76));

    // Crescent's texture panel: the sidebar surface, with live tiles.
    texture_label_ = host_->AddChildView(std::make_unique<views::Label>(u"Texture"));
    texture_label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    auto* textures = host_->AddChildView(std::make_unique<views::View>());
    textures_layout_ = textures->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                                                     gfx::Insets(), 8));
    texture_tiles_.push_back(textures->AddChildView(std::make_unique<TextureTile>(this, std::nullopt)));
    for (SidebarTexture texture : kAllSidebarTextures)
      texture_tiles_.push_back(textures->AddChildView(std::make_unique<TextureTile>(this, texture)));

    AddAccelerator(ui::Accelerator(ui::VKEY_Z, ui::EF_PLATFORM_ACCELERATOR));
    user_themes_ = SubscribeUserThemes(base::BindRepeating(&SpaceThemeEditorView::OnUserThemes, base::Unretained(this)));
    // A theme's file can break, or be fixed, without the list changing.
    if (auto* service = ConfigService::Get())
      config_files_ = service->Subscribe(base::BindRepeating(&SpaceThemeEditorView::OnConfigFiles, base::Unretained(this)));
    if (window_) {
      spaces_.Init(profile->GetPrefs());
      spaces_.Add(kWorkspaceRegistryPref, base::BindRepeating(&SpaceThemeEditorView::OnSpacesChanged, base::Unretained(this)));
    }
    Sync();
  }

  const ThemeSettings& settings() const override { return settings_; }
  const ThemeTokens& tokens() const override { return tokens_; }
  const std::vector<PresetChoice>& choices() const { return choices_; }

  // Any change: record the look it replaces for Undo, keep the controls in
  // step, preview it at once (in memory, no ThemeService or pref writes), and
  // save once the user pauses. `source` groups a drag or quick keyboard steps
  // on one control into one Undo step.
  void Set(ThemeSettings next, LookSource source = LookSource::kOther) {
    // A press that changes nothing (the chosen texture, a thumb clicked in
    // place) neither records a step nor pins the Profile's look to the Space.
    if (next == settings_) return;
    history_.Record(CurrentStep(), source, base::TimeTicks::Now());
    own_ = true;
    colors_ = ColorsWithLook(colors_, next);
    // A change to what an Undo is still to put back is made to that.
    if (restoring_) restoring_ = SpaceLookDict(next, &*restoring_);
    Apply(std::move(next));
  }
  // Picking a colour: themes without custom colours (Prism) become Afterglow.
  void SetColors(SkColor first, std::optional<SkColor> second, std::optional<SkColor> third,
                 LookSource source = LookSource::kOther) override {
    Set(WithColours(settings_, PrismColor(first), AsPrismColor(second), AsPrismColor(third)), source);
  }
  void ChoosePreset(size_t index) {
    if (index >= choices_.size()) return;
    Set(PresetLook(settings_, choices_[index]));
  }
  // The note under the chips for a slot: its exact colour, and whether
  // Apply can use it.
  static std::u16string SlotNote(const ColourSlot& slot) {
    return base::UTF8ToUTF16(slot.name + " " + slot.hex) +
           (slot.sets_space_colour ? u" · Apply makes it the Space colour" : u" · derived from the Space colour");
  }
  // A named colour: its exact value is shown under the row. Where applying
  // it as the Space colour gives that slot back (see ColourSlot) it also goes
  // in the exact-colour field, with Apply focused so ⌘Z still undoes the look
  // rather than the field's text; every other slot is derived from the Space
  // colour and is shown to read only.
  void UseSlot(size_t index) {
    if (index >= built_slots_.size()) return;
    noted_slot_ = index;
    const ColourSlot& slot = built_slots_[index];
    if (slot.sets_space_colour) {
      exact_->field()->SetText(base::UTF8ToUTF16(slot.hex));
      exact_->field()->SetInvalid(false);
      exact_->apply_button()->RequestFocus();
    }
    slot_note_->SetText(SlotNote(slot));
    GetViewAccessibility().AnnouncePolitely(SlotNote(slot));
  }
  void SetBar(ThemeSettings next) { Set(std::move(next)); }
  void SetTexture(TextureChoice choice) { Set(WithTexture(settings_, choice)); }
  void SetGlow(int value) override {
    ThemeSettings next = settings_;
    next.SetGlow(std::clamp(value, 0, 100));
    Set(std::move(next), LookSource::kGlow);
  }
  void SetGrain(int value) override {
    ThemeSettings next = settings_;
    next.SetGrain(std::clamp(value, 0, 100));
    Set(std::move(next), LookSource::kGrain);
  }
  // A press on the colour field, slider or dial: one Undo step until release.
  void BeginGesture() override { history_.BeginGesture(); }
  void EndGesture() override { history_.EndGesture(); }

  // ⌘Z (Ctrl+Z): Undo, except in a colour's field, which keeps its own.
  bool AcceleratorPressed(const ui::Accelerator& accelerator) override {
    if (exact_->field()->HasFocus() || (bar_group_ && bar_group_->typing())) return false;
    Undo();
    return true;
  }

  // Save a change still waiting (the bubble is closing, or the Space is
  // about to be created or moved).
  void Flush() {
    if (!save_.IsRunning()) return;
    save_.Stop();
    Save();
  }
  // The bubble is closing, or is about to: what was picked is saved, and the Profile's Spaces, which the view may outlive, are no longer watched.
  void Closing() {
    spaces_.Reset();
    Flush();
  }
  // Drop a waiting change (the Space is being removed, or has gone).
  void Discard() {
    spaces_.Reset();
    save_.Stop();
    EndPreview();
  }
  ~SpaceThemeEditorView() override {
    // Never leave a preview behind, whether or not the window is still there (a no-op once a save ended it).
    EndPreview();
  }
  base::WeakPtr<SpaceThemeEditorView> GetWeakPtr() { return weak_.GetWeakPtr(); }
  // What the popover focuses when it opens: the colour field.
  views::View* first_focus() { return field_; }
  // The popover's header is one row when it fits in the left half of a window `window_width` wide (theme_popover::HeaderFits, on its measured width). When it does
  // not, the light / dark / system switch moves from the header to the row of − and + under the colour field, so that the header never grows a second row. Call
  // before the popover shows.
  void FitHeader(int window_width) {
    if (!popover_ || compact_ || !modes_ || !header_) return;
    if (theme_popover::HeaderFits(window_width, header_->GetPreferredSize({}).width())) return;
    compact_ = true;
    steps_->AddChildViewAt(header_->RemoveChildViewT(modes_.get()), 0);
    host_->InvalidateLayout();
    header_->InvalidateLayout();
  }

 private:
  // The light / dark / match-the-system switch: three buttons in a row, each named for VoiceOver (Sync keeps its names, tooltips and colours).
  std::unique_ptr<views::View> BuildModes() {
    auto modes = std::make_unique<views::View>();
    auto* modes_layout = modes->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), popover_ ? 2 : 6));
    modes_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
    // U+FE0E: the sun as a plain sign, as the other two are; Windows draws a colour emoji without it.
    const std::pair<ThemeScheme, const char16_t*> kModes[] = {
        {ThemeScheme::kAuto, u"✦"}, {ThemeScheme::kLight, u"☀\uFE0E"}, {ThemeScheme::kDark, u"☾"}};
    for (const auto& [scheme, glyph] : kModes) {
      auto* button = modes->AddChildView(std::make_unique<views::LabelButton>(
          base::BindRepeating(&SpaceThemeEditorView::SetScheme, base::Unretained(this), scheme), glyph));
      button->SetPreferredSize(popover_ ? gfx::Size(theme_popover::kModeButtonWidth, theme_popover::kModeButtonHeight) : gfx::Size(34, 30));
      button->SetHorizontalAlignment(gfx::ALIGN_CENTER);
      button->SetTextSubpixelRenderingEnabled(false);
      button->GetViewAccessibility().SetName(scheme == ThemeScheme::kAuto    ? u"Match the system"
                                             : scheme == ThemeScheme::kLight ? u"Light"
                                                                             : u"Dark");
      mode_buttons_.push_back({scheme, button});
    }
    return modes;
  }
  // The popover's header row, kHeaderHeight high, in the order VoiceOver and Tab go: the title; the light / dark / system switch; Shuffle and Undo (icon buttons
  // with a tooltip and a name); Done, which closes the popover as Escape does (the look is saved as the popover goes).
  void BuildHeader() {
    header_ = AddChildView(std::make_unique<views::View>());
    auto* layout = header_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal,
        gfx::Insets::VH((theme_popover::kHeaderHeight - theme_popover::kToolButtonHeight) / 2, 0), 6));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    title_ = header_->AddChildView(std::make_unique<views::Label>(kPopoverTitle));
    title_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    title_->SetFontList(title_->font_list().Derive(1, gfx::Font::NORMAL, gfx::Font::Weight::SEMIBOLD));
    title_->SetElideBehavior(gfx::ELIDE_TAIL);
    layout->SetFlexForView(title_, 1);
    modes_ = header_->AddChildView(BuildModes());
    shuffle_ = header_->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SpaceThemeEditorView::Shuffle, base::Unretained(this)), u"⇄"));
    shuffle_->SetTooltipText(u"Suggest a new look");
    shuffle_->GetViewAccessibility().SetName(u"Shuffle");
    undo_ = header_->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SpaceThemeEditorView::Undo, base::Unretained(this)), u"↶"));
    undo_->GetViewAccessibility().SetName(u"Undo");
    // The editor's own key (AcceleratorPressed), written for the platform.
    SetShortcutTooltip(undo_, base::BindRepeating([]() -> std::optional<ShortcutTip> {
      return ShortcutTip{.name = u"Undo", .shortcut = ui::Accelerator(ui::VKEY_Z, ui::EF_PLATFORM_ACCELERATOR)};
    }));
    for (auto* button : {shuffle_.get(), undo_.get()}) {
      button->SetTextSubpixelRenderingEnabled(false);
      button->SetHorizontalAlignment(gfx::ALIGN_CENTER);
      button->SetPreferredSize(gfx::Size(theme_popover::kToolButtonWidth, theme_popover::kToolButtonHeight));
    }
    done_ = header_->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SpaceThemeEditorView::Done, base::Unretained(this)), u"Done"));
    done_->SetTextSubpixelRenderingEnabled(false);
    done_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    done_->SetPreferredSize(gfx::Size(theme_popover::kDoneButtonWidth, theme_popover::kDoneButtonHeight));
  }
  // A row came or went: the size of this view, or in the popover of the body that scrolls (whose view keeps its height).
  void RowsChanged() {
    if (host_.get() == static_cast<views::View*>(this)) PreferredSizeChanged();
    else host_->InvalidateLayout();
  }
  void ToggleBarGroup() {
    const bool shown = !bar_group_->GetVisible();
    bar_group_->SetVisible(shown);
    field_box_->SetVisible(!shown);
    Sync();
  }
  // Done: close the popover (the window-closing callback saves the look and tells Welcome).
  void Done() {
    if (views::Widget* widget = GetWidget()) widget->CloseWithReason(views::Widget::ClosedReason::kAcceptButtonClicked);
  }
  // Ends this editor's preview and applies the saved look; another editor's preview of the Space stays.
  void EndPreview() { EndSpaceLookPreview(profile_path_, space_, preview_owner_); }
  void Save() {
    if (profile_target_) {
      if (!WriteThemeSettings(profile_target_->GetPrefs(), settings_)) {
        settings_ = ReadThemeSettings(profile_target_->GetPrefs());
        Sync();
      }
      return;
    }
    const bool saved = SaveLook(window_, space_, settings_, &colors_, restoring_ ? &*restoring_ : nullptr, preview_owner_);
    restoring_.reset();
    if (!saved) ShowStored();
  }
  // The look as it is now (saved or about to be), for Undo.
  LookStep CurrentStep() const {
    LookStep step{settings_, own_, colors_};
    if (own_ && window_) {
      const auto& registry = window_->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref);
      step.stored = base::WriteJson(SpaceLookStep(registry, space_, settings_, restoring_ ? &*restoring_ : nullptr)).value_or(std::string());
    }
    return step;
  }
  // Shows what is stored, with no preview: after following the Profile, or
  // when a save failed (the registry became unwritable, or the Space is gone).
  void ShowStored() {
    if (!window_) return;
    Profile* profile = window_->GetProfile();
    EndPreview();
    restoring_.reset();
    own_ = KeepsOwnLook(profile, space_);
    settings_ = CurrentLook(profile, space_);
    colors_ = RecordColors(profile, space_);
    Sync();
  }

  // What the Space is painted with: the preview of the look being edited, as
  // the window shows it (its light or dark choice, accessibility settings).
  ThemeTokens PaintedTokens() const {
    if (window_) return SpaceThemeTokens(window_->GetProfile(), space_);
    ThemeSettings live = settings_;
    live.space_look = !profile_target_;
    return ResolveTheme(live, SystemDark());
  }
  // The system appearance or the theme changed: the chips follow it.
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    Sync();
  }
  // Shows `look` as the Space's own and saves it after a pause (Set, without
  // recording it for Undo).
  void Apply(ThemeSettings look) {
    settings_ = std::move(look);
    // The preview first: the colours listed are the ones it paints.
    if (window_) PreviewSpaceLook(window_.get(), space_, settings_, preview_owner_);
    Sync();
    save_.Start(FROM_HERE, base::Milliseconds(600),
                base::BindOnce(&SpaceThemeEditorView::Save, base::Unretained(this)));
  }
  // Back to the Profile's theme: the Space stops keeping its own look.
  void UseProfileTheme() {
    if (!own_) return;
    history_.Record(CurrentStep(), LookSource::kOther, base::TimeTicks::Now());
    FollowProfile(colors_);
  }
  // Saves the Space as following the Profile's theme with `colors` (the
  // current ones, or a step's on Undo), then shows what is stored, even if
  // the save failed.
  void FollowProfile(SpaceColors colors) {
    save_.Stop();
    restoring_.reset();
    SaveLook(window_, space_, std::nullopt, &colors, nullptr, preview_owner_);
    ShowStored();
  }
  // Back one step: the look before the last change, or the Profile's theme
  // when the Space followed it then.
  void Undo() {
    // A merged run can end where it began: skip steps that change nothing.
    const LookStep now = CurrentStep();
    std::optional<LookStep> step = history_.Undo();
    while (step && *step == now) step = history_.Undo();
    if (!step) {
      Sync();
      GetViewAccessibility().AnnouncePolitely(u"Nothing to undo");
      return;
    }
    if (step->own) {
      own_ = true;
      colors_ = step->colors;
      // The stored look goes back as it was, not written anew from the settings.
      restoring_ = base::JSONReader::ReadDict(step->stored, base::JSON_PARSE_RFC);
      step->look.theme = ThemeRefNow(step->look);  // the themes may have been read again since
      Apply(std::move(step->look));
    } else {
      FollowProfile(step->colors);
    }
    // Show the chosen preset's page of swatches.
    for (size_t i = 0; i < choices_.size(); ++i)
      if (IsChosen(settings_, choices_[i])) page_ = i / kSwatchesPerPage;
    Sync();
    GetViewAccessibility().AnnouncePolitely(u"Undid the last change. " + std::u16string(preset_name_->GetText()));
  }
  // A new look in one Undo step (ShuffledLook: readable on any colours).
  void Shuffle() {
    Set(ShuffledLook(settings_, base::RandUint64()));
    const bool none = settings_.texture() == SidebarTexture::kTheme && ThemeData(settings_.theme).texture != SidebarTexture::kTheme;
    GetViewAccessibility().AnnouncePolitely(u"New look: " + std::u16string(preset_name_->GetText()) + u", " +
                                            (none ? std::u16string(u"no") : std::u16string(SidebarTextureName(settings_.texture()))) + u" texture");
  }
  void ApplyColour(PrismColor color) {
    SetColors(SkColor(color), AsSkColor(SecondaryColor(settings_)), AsSkColor(TertiaryColor(settings_)));
  }

  void SetScheme(ThemeScheme scheme) {
    ThemeSettings next = settings_;
    next.SetScheme(scheme);
    Set(std::move(next));
  }
  // "+" adds a second colour, then a third; "−" goes back to one.
  void StepColors(bool more) {
    const int count = more ? ColourCount(settings_) + 1 : 1;
    const std::string before = settings_.theme.id;
    // The Profile's own theme (Welcome) leaves what was picked on Afterglow as it is.
    Set(profile_target_ ? ProfileColoursForCount(profile_target_->GetPrefs(), settings_, count)
                        : ColoursForCount(settings_, count));
    if (more && settings_.theme.id != before) GetViewAccessibility().AnnouncePolitely(u"Switched to Afterglow");
  }
  void AskThemeName() {
    if (!window_ || ThemeMissing(settings_.theme)) return;
    Flush();
    // The editor stays open under the dialog: Undo is on it.
    auto* bubble = GetWidget() ? GetWidget()->widget_delegate()->AsBubbleDialogDelegate() : nullptr;
    if (bubble) bubble->set_close_on_deactivate(false);
    ShowSaveThemeDialog(window_->GetWindow()->GetNativeWindow(), settings_,
                        base::BindRepeating(&SpaceThemeEditorView::UseSavedTheme, weak_.GetWeakPtr()),
                        base::BindOnce(
                            [](base::WeakPtr<SpaceThemeEditorView> editor) {
                              // Once the dialog has gone.
                              base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
                                  FROM_HERE, base::BindOnce(&SpaceThemeEditorView::ThemeDialogClosed, editor));
                            },
                            weak_.GetWeakPtr()));
  }
  void ThemeDialogClosed() {
    auto* bubble = GetWidget() ? GetWidget()->widget_delegate()->AsBubbleDialogDelegate() : nullptr;
    if (!bubble) return;
    GetWidget()->Activate();
    bubble->set_close_on_deactivate(true);
  }
  // The Space takes the theme just saved, which looks as it did; Undo goes back.
  void UseSavedTheme(ThemeRef theme) {
    Set(SavedThemeLook(theme, settings_));
    Flush();
    for (size_t i = 0; i < choices_.size(); ++i)
      if (IsChosen(settings_, choices_[i])) page_ = i / kSwatchesPerPage;
    Sync();
  }
  // The person's themes were read again.
  void OnUserThemes() {
    settings_.theme = ThemeRefNow(settings_);
    choices_ = ThemeSwatches();
    built_page_ = static_cast<size_t>(-1);
    page_ = std::min(page_, (std::max<size_t>(choices_.size(), 1) - 1) / kSwatchesPerPage);
    Sync();
  }
  std::u16string KeptLine() const {
    auto* service = ConfigService::Get();
    return service ? base::UTF8ToUTF16(config::KeptThemeLine(service->themes(), settings_.theme.id)) : std::u16string();
  }
  // The Space went while its look was edited (a sync, a move to another Profile, another window): nothing here could be kept, so the editor closes.
  void OnSpacesChanged() {
    if (!window_ || SpaceRecord(window_->GetProfile()->GetPrefs(), space_)) return;
    Discard();
    if (views::Widget* widget = GetWidget()) widget->CloseWithReason(views::Widget::ClosedReason::kUnspecified);
  }
  void OnConfigFiles() {
    const std::u16string line = KeptLine();
    if (line == (kept_note_->GetVisible() ? std::u16string(kept_note_->GetText()) : std::u16string())) return;
    Sync();
  }
  void Page(int delta) {
    const size_t pages = (choices_.size() + kSwatchesPerPage - 1) / kSwatchesPerPage;
    page_ = static_cast<size_t>((static_cast<int>(page_) + delta + static_cast<int>(pages)) %
                                static_cast<int>(pages));
    Sync();
  }

  void Sync() {
    const SkColor text = SkColor(tokens_.panel_text);
    const SkColor dim = SkColor(tokens_.panel_dim);
    field_box_->SetBackground(views::CreateRoundedRectBackground(
        SkColor(themecolor::Mix(tokens_.panel, tokens_.panel_text, 0.06)), 14));
    // The Profile's own theme shows glow and grain only where its rules do.
    const bool glows = settings_.theme.rules == Theme::kAfterglow || settings_.theme.rules == Theme::kPalette;
    wave_->SetEnabled(!profile_target_ || glows);
    dial_->SetEnabled(!profile_target_ || glows);
    const bool schemes = ThemeHasScheme(settings_.theme.rules);
    for (auto& [scheme, button] : mode_buttons_) {
      const bool selected = schemes && settings_.scheme() == scheme;
      button->SetEnabled(schemes);
      button->SetEnabledTextColors(selected ? text : dim);
      button->SetBackground(selected ? views::CreateRoundedRectBackground(SkColorSetA(text, 0x22), 8) : nullptr);
      // A palette's "auto" is the mode it is written in.
      std::u16string name = scheme == ThemeScheme::kAuto    ? (settings_.theme.rules == Theme::kPalette ? u"The theme's own" : u"Match the system")
                            : scheme == ThemeScheme::kLight ? u"Light"
                                                            : u"Dark";
      // The popover's switch is small glyphs: each says what it is (the bubbles beside the sidebar show a tooltip only where it explains a disabled switch).
      button->SetTooltipText(!schemes ? u"This theme has one look" : popover_ ? name : std::u16string());
      if (scheme == ThemeScheme::kAuto) button->GetViewAccessibility().SetName(name);
    }
    const bool two = SecondaryColor(settings_).has_value();
    remove_->SetEnabled(two);
    add_->SetEnabled(!TertiaryColor(settings_).has_value());
    add_->GetViewAccessibility().SetName(two ? u"Add a third colour" : u"Add a second colour");
    if (settings_.theme.rules == Theme::kAfterglow) add_->GetViewAccessibility().RemoveDescription();
    else add_->GetViewAccessibility().SetDescription(u"Uses Afterglow");
    for (auto* button : {remove_.get(), add_.get(), previous_.get(), next_.get(), shuffle_.get(), undo_.get()})
      button->SetEnabledTextColors(text);
    undo_->SetEnabled(history_.CanUndo());
    undo_->SetTextColor(views::Button::STATE_DISABLED, dim);
    if (popover_) {
      StyleLabel(title_, text);
      done_->SetEnabledTextColors(text);
      done_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(text, 0x22), 8));
    }
    use_profile_->SetVisible(!profile_target_);
    use_profile_->SetEnabled(own_);
    use_profile_->SetTextColor(views::Button::STATE_DISABLED, dim);
    ShowColourAndSave(exact_, save_theme_, settings_, tokens_);
    // Swatches are rebuilt only for another page, so the pressed one keeps
    // keyboard focus.
    if (built_page_ != page_) {
      swatches_->RemoveAllChildViews();
      for (size_t i = page_ * kSwatchesPerPage; i < std::min(choices_.size(), (page_ + 1) * kSwatchesPerPage); ++i)
        swatches_->AddChildView(std::make_unique<Swatch>(this, i));
      built_page_ = page_;
    }
    for (views::View* swatch : swatches_->children()) swatch->SchedulePaint();
    std::u16string name = settings_.custom1 ? u"Custom colours" : ThemeName(settings_.theme);
    for (const auto& choice : choices_)
      if (IsChosen(settings_, choice)) name = choice.name;
    if (settings_.custom1) name = ThemeName(settings_.theme) + u" · " + name;
    preset_name_->SetText(name);
    StyleLabel(preset_name_, dim);
    const bool missing = ThemeMissing(settings_.theme);
    if (missing) missing_note_->SetText(ThemeName(settings_.theme) + u" isn't on this computer");
    if (missing_note_->GetVisible() != missing) {
      missing_note_->SetVisible(missing);
      RowsChanged();
    }
    StyleLabel(missing_note_, dim);
    const std::u16string kept = KeptLine();
    kept_note_->SetText(kept);
    if (kept_note_->GetVisible() != !kept.empty()) {
      kept_note_->SetVisible(!kept.empty());
      RowsChanged();
    }
    StyleLabel(kept_note_, dim);
    StyleLabel(themes_note_, dim);
    StyleLabel(texture_label_, dim);
    // A sixth tile, "None", has to fit where five do.
    textures_layout_->set_between_child_spacing(TextureChoices(settings_).size() > kAllSidebarTextures.size() ? 4 : 8);
    for (TextureTile* tile : texture_tiles_) tile->Follow(settings_);
    StyleLabel(slots_label_, dim);
    if (bar_group_) {
      const bool shown = bar_group_->GetVisible();
      bar_toggle_->SetEnabledTextColors(shown ? text : dim);
      bar_toggle_->SetBackground(shown ? views::CreateRoundedRectBackground(SkColorSetA(text, 0x22), 8) : nullptr);
      bar_toggle_->GetViewAccessibility().SetCheckedState(shown ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
      bar_group_->Show(settings_, PaintedTokens(), text, dim);
    }
    // The colours of the look as painted (the Space's tokens, accessibility
    // adjustments included). The chip row is rebuilt only when the slots
    // themselves change (a glow or a second sidebar colour appearing or going);
    // otherwise each chip is updated in place, so a focused one keeps focus and
    // a drag doesn't rebuild views.
    {
      auto slots = NamedColourSlots(PaintedTokens());
      if (!SameSlotNames(slots, built_slots_)) {
        std::string focused;
        for (views::View* row : slots_->children())
          for (views::View* chip : row->children())
            if (chip->HasFocus()) focused = static_cast<SlotChip*>(chip)->name();
        built_slots_ = std::move(slots);
        slots_->RemoveAllChildViews();
        views::View* row = nullptr;
        for (size_t i = 0; i < built_slots_.size(); ++i) {
          if (i % 3 == 0) {
            row = slots_->AddChildView(std::make_unique<views::View>());
            row->SetLayoutManager(std::make_unique<views::BoxLayout>(
                views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
          }
          auto* chip = row->AddChildView(std::make_unique<SlotChip>(this, i, built_slots_[i]));
          if (chip->name() == focused) chip->RequestFocus();
        }
        noted_slot_ = static_cast<size_t>(-1);
      } else {
        built_slots_ = std::move(slots);
        size_t i = 0;
        for (views::View* row : slots_->children())
          for (views::View* chip : row->children())
            static_cast<SlotChip*>(chip)->SetSlot(built_slots_[i++]);
      }
      if (noted_slot_ < built_slots_.size()) {
        // The note under the row follows its slot as the look changes.
        slot_note_->SetText(SlotNote(built_slots_[noted_slot_]));
      } else {
        slot_note_->SetText(std::u16string());
      }
      StyleLabel(slot_note_, dim);
    }
    host_->InvalidateLayout();
    InvalidateLayout();
    SchedulePaint();
    for (views::View* view : {static_cast<views::View*>(field_.get()), static_cast<views::View*>(wave_.get()),
                              static_cast<views::View*>(dial_.get())}) {
      view->SchedulePaint();
    }
  }

  const bool popover_;
  // Welcome's popover: the switch is in the row of − and + (FitHeader), because the header did not fit one row.
  bool compact_ = false;
  // Where the rows go: this view, or in the popover the body under the header (which scrolls).
  raw_ptr<views::View> host_ = nullptr;
  raw_ptr<views::View> header_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::LabelButton> done_ = nullptr;
  raw_ptr<views::View> modes_ = nullptr;
  raw_ptr<views::View> steps_ = nullptr;
  Window window_;
  base::WeakPtr<Profile> profile_target_;
  // Which preview is this editor's, and where: by number and Profile path, never by window (crescent/preview_look_policy.h).
  const base::FilePath profile_path_;
  const PreviewOwner preview_owner_ = NewPreviewOwner();
  std::string space_;
  ThemeSettings settings_;
  ThemeTokens tokens_;
  std::vector<PresetChoice> choices_;
  size_t page_ = 0;
  size_t built_page_ = static_cast<size_t>(-1);
  base::OneShotTimer save_;
  bool own_ = false;  // the Space keeps its own look (else follows the Profile)
  // The Space record's colours as saved, or as the next save writes them.
  SpaceColors colors_;
  // After an Undo: the "look" the waiting save puts back.
  std::optional<base::DictValue> restoring_;
  LookHistory history_;
  raw_ptr<views::LabelButton> shuffle_ = nullptr;
  raw_ptr<views::LabelButton> undo_ = nullptr;
  raw_ptr<views::LabelButton> use_profile_ = nullptr;
  raw_ptr<views::LabelButton> save_theme_ = nullptr;
  base::CallbackListSubscription user_themes_;
  base::CallbackListSubscription config_files_;
  PrefChangeRegistrar spaces_;  // the Profile's Spaces, while one of them is edited
  raw_ptr<ExactColourRow> exact_ = nullptr;
  raw_ptr<views::View> field_box_ = nullptr;
  raw_ptr<ColorField> field_ = nullptr;
  // The command bar's border and line, in the place of field_box_ while bar_toggle_ is on. Neither where a Profile's own theme is edited.
  raw_ptr<views::LabelButton> bar_toggle_ = nullptr;
  raw_ptr<BarGroup> bar_group_ = nullptr;
  std::vector<std::pair<ThemeScheme, raw_ptr<views::LabelButton>>> mode_buttons_;
  raw_ptr<views::LabelButton> remove_ = nullptr;
  raw_ptr<views::LabelButton> add_ = nullptr;
  raw_ptr<views::LabelButton> previous_ = nullptr;
  raw_ptr<views::LabelButton> next_ = nullptr;
  raw_ptr<views::View> swatches_ = nullptr;
  raw_ptr<views::Label> slots_label_ = nullptr;
  raw_ptr<views::View> slots_ = nullptr;
  raw_ptr<views::Label> slot_note_ = nullptr;
  std::vector<ColourSlot> built_slots_;
  size_t noted_slot_ = static_cast<size_t>(-1);
  raw_ptr<views::Label> preset_name_ = nullptr;
  raw_ptr<views::Label> missing_note_ = nullptr;
  raw_ptr<views::Label> kept_note_ = nullptr;
  raw_ptr<views::Label> themes_note_ = nullptr;
  raw_ptr<WaveSlider> wave_ = nullptr;
  raw_ptr<GrainDial> dial_ = nullptr;
  raw_ptr<views::Label> texture_label_ = nullptr;
  raw_ptr<views::BoxLayout> textures_layout_ = nullptr;
  std::vector<raw_ptr<TextureTile>> texture_tiles_;
  base::WeakPtrFactory<SpaceThemeEditorView> weak_{this};
};

BEGIN_METADATA(SpaceThemeEditorView)
END_METADATA

// ------------------------------------------------------------ Definitions --

ColorField::ColorField(LookHost* editor) : editor_(editor) {
  SetFocusBehavior(FocusBehavior::ALWAYS);
  GetViewAccessibility().SetRole(ax::mojom::Role::kColorWell);
  GetViewAccessibility().SetName(u"Space colours: drag to choose; arrow keys move the hue");
}

void ColorField::OnPaint(gfx::Canvas* canvas) {
  const gfx::RectF bounds(GetLocalBounds());
  const SkColor ink = SkColor(editor_->tokens().panel_text);
  // A faint hue band so the field reads as a colour map, then Arc's dots.
  {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    std::array<SkColor4f, 7> hues;
    std::array<SkScalar, 7> positions;
    for (size_t i = 0; i < hues.size(); ++i) {
      color_utils::HSL hsl{static_cast<double>(i) / 6.0 * 0.999, 0.75, 0.6};
      hues.at(i) = SkColor4f::FromColor(SkColorSetA(color_utils::HSLToSkColor(hsl, 0xFF), 0x30));
      positions.at(i) = static_cast<SkScalar>(i) / 6;
    }
    const SkPoint points[2] = {SkPoint::Make(0, 0), SkPoint::Make(bounds.width(), 0)};
    flags.setShader(cc::PaintShader::MakeLinearGradient(points, hues.data(), positions.data(), 7,
                                                        SkTileMode::kClamp));
    canvas->DrawRoundRect(bounds, 10, flags);
  }
  cc::PaintFlags dots;
  dots.setAntiAlias(true);
  dots.setColor(SkColorSetA(ink, 0x30));
  for (float y = 4; y < bounds.height(); y += 8)
    for (float x = 4; x < bounds.width(); x += 8) canvas->DrawCircle(gfx::PointF(x, y), 0.8f, dots);
  // Handles: colour 1 (larger), then colours 2 and 3.
  const ThemeSettings& s = editor_->settings();
  std::vector<SkColor> colors = {SkColor(PrimaryColor(s))};
  if (auto second = SecondaryColor(s)) colors.push_back(SkColor(*second));
  if (auto third = TertiaryColor(s)) colors.push_back(SkColor(*third));
  for (size_t i = colors.size(); i-- > 0;) {
    const gfx::PointF center = PointFor(colors[i], size());
    const float radius = i == 0 ? 17 : 13;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(SK_ColorBLACK, 0x40));
    canvas->DrawCircle(center + gfx::Vector2dF(0, 1.5f), radius + 3, flags);
    flags.setColor(SK_ColorWHITE);
    canvas->DrawCircle(center, radius + 3, flags);
    flags.setColor(colors[i]);
    canvas->DrawCircle(center, radius, flags);
  }
  if (HasFocus()) {
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(2);
    ring.setColor(SkColorSetA(ink, 0x90));
    canvas->DrawRoundRect(gfx::RectF(1, 1, bounds.width() - 2, bounds.height() - 2), 10, ring);
  }
}

bool ColorField::OnMousePressed(const ui::MouseEvent& event) {
  RequestFocus();
  editor_->BeginGesture();
  // The nearest handle moves; colour 1 when only one exists.
  dragging_ = 0;
  float nearest = (PointFor(SkColor(PrimaryColor(editor_->settings())), size()) - event.location_f()).Length();
  int index = 1;
  for (const auto& other : {SecondaryColor(editor_->settings()), TertiaryColor(editor_->settings())}) {
    if (other) {
      const float distance = (PointFor(SkColor(*other), size()) - event.location_f()).Length();
      if (distance < nearest) {
        nearest = distance;
        dragging_ = index;
      }
    }
    ++index;
  }
  Move(event.location_f());
  return true;
}

bool ColorField::OnMouseDragged(const ui::MouseEvent& event) {
  Move(event.location_f());
  return true;
}

void ColorField::OnMouseReleased(const ui::MouseEvent&) {
  editor_->EndGesture();
}

void ColorField::OnMouseCaptureLost() {
  editor_->EndGesture();
}

bool ColorField::OnKeyPressed(const ui::KeyEvent& event) {
  gfx::PointF point = PointFor(SkColor(PrimaryColor(editor_->settings())), size());
  switch (event.key_code()) {
    case ui::VKEY_LEFT: point.Offset(-6, 0); break;
    case ui::VKEY_RIGHT: point.Offset(6, 0); break;
    case ui::VKEY_UP: point.Offset(0, -6); break;
    case ui::VKEY_DOWN: point.Offset(0, 6); break;
    default: return false;
  }
  dragging_ = 0;
  Move(point);
  return true;
}

void ColorField::Move(const gfx::PointF& point) {
  const ThemeSettings& s = editor_->settings();
  const SkColor picked = ColorAt(point, size());
  SkColor first = SkColor(PrimaryColor(s));
  std::optional<SkColor> second = AsSkColor(SecondaryColor(s)), third = AsSkColor(TertiaryColor(s));
  if (dragging_ == 2 && third) third = picked;
  else if (dragging_ == 1 && second) second = picked;
  else first = picked;
  editor_->SetColors(first, second, third, LookSource::kField);
}

BEGIN_METADATA(ColorField)
END_METADATA

WaveSlider::WaveSlider(LookHost* editor) : editor_(editor) {
  SetFocusBehavior(FocusBehavior::ALWAYS);
  GetViewAccessibility().SetRole(ax::mojom::Role::kSlider);
  GetViewAccessibility().SetName(u"Intensity");
  SetTooltipText(u"Intensity");
}

void WaveSlider::OnPaint(gfx::Canvas* canvas) {
  const SkColor ink = SkColor(editor_->tokens().panel_text);
  const float w = width(), mid = height() / 2.0f;
  const float thumb_x = 12 + (w - 24) * editor_->settings().glow() / 100.0f;
  // Stronger intensity, taller waves (Arc's squiggle, with a little life).
  const float amplitude = 4 + 6 * editor_->settings().glow() / 100.0f;
  SkPathBuilder builder;
  builder.moveTo(4, mid);
  for (float x = 4; x <= w - 4; x += 2)
    builder.lineTo(x, mid + amplitude * std::sin((x - 4) * 2 * 3.14159265f / 34));
  const SkPath wave = builder.detach();
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(3);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  {
    gfx::ScopedCanvas scoped(canvas);
    canvas->ClipRect(gfx::RectF(0, 0, thumb_x, height()));
    flags.setColor(SkColorSetA(ink, 0xE6));
    canvas->DrawPath(wave, flags);
  }
  {
    gfx::ScopedCanvas scoped(canvas);
    canvas->ClipRect(gfx::RectF(thumb_x, 0, w - thumb_x, height()));
    flags.setColor(SkColorSetA(ink, 0x50));
    canvas->DrawPath(wave, flags);
  }
  cc::PaintFlags thumb;
  thumb.setAntiAlias(true);
  thumb.setColor(SkColorSetA(SK_ColorBLACK, 0x40));
  canvas->DrawRoundRect(gfx::RectF(thumb_x - 9, mid - 21, 18, 44), 9, thumb);
  thumb.setColor(SK_ColorWHITE);
  canvas->DrawRoundRect(gfx::RectF(thumb_x - 9, mid - 22, 18, 44), 9, thumb);
  if (HasFocus()) {
    thumb.setStyle(cc::PaintFlags::kStroke_Style);
    thumb.setStrokeWidth(2);
    thumb.setColor(SkColor(editor_->tokens().accent));
    canvas->DrawRoundRect(gfx::RectF(thumb_x - 11, mid - 24, 22, 48), 11, thumb);
  }
  GetViewAccessibility().SetValue(base::NumberToString16(editor_->settings().glow()) + u"%");
}

bool WaveSlider::OnMousePressed(const ui::MouseEvent& event) {
  editor_->BeginGesture();
  Set(event.location_f().x());
  return true;
}

void WaveSlider::OnMouseReleased(const ui::MouseEvent&) {
  editor_->EndGesture();
}

void WaveSlider::OnMouseCaptureLost() {
  editor_->EndGesture();
}

bool WaveSlider::OnKeyPressed(const ui::KeyEvent& event) {
  const int step = event.key_code() == ui::VKEY_LEFT ? -5 : event.key_code() == ui::VKEY_RIGHT ? 5 : 0;
  if (!step) return false;
  editor_->SetGlow(editor_->settings().glow() + step);
  return true;
}

void WaveSlider::Set(float x) {
  RequestFocus();
  editor_->SetGlow(static_cast<int>(std::lround((x - 12) * 100 / std::max(1.0f, width() - 24.0f))));
}

BEGIN_METADATA(WaveSlider)
END_METADATA

GrainDial::GrainDial(LookHost* editor) : editor_(editor) {
  SetFocusBehavior(FocusBehavior::ALWAYS);
  GetViewAccessibility().SetRole(ax::mojom::Role::kSlider);
  GetViewAccessibility().SetName(u"Grain");
  SetTooltipText(u"Grain");
}

// The dial turns through 270°, from bottom-left (none) to bottom-right (most).
constexpr float kDialStart = 135, kDialSweep = 270;

void GrainDial::OnPaint(gfx::Canvas* canvas) {
  const SkColor ink = SkColor(editor_->tokens().panel_text);
  const gfx::PointF center(width() / 2.0f, height() / 2.0f);
  const float ring = std::min(width(), height()) / 2.0f - 5;
  const int value = editor_->settings().grain();
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  constexpr int kDots = 24;
  for (int i = 0; i <= kDots; ++i) {
    const float t = static_cast<float>(i) / kDots;
    const float angle = (kDialStart + kDialSweep * t) * 3.14159265f / 180;
    flags.setColor(SkColorSetA(ink, t * 100 <= value ? 0xD0 : 0x40));
    canvas->DrawCircle(center + gfx::Vector2dF(ring * std::cos(angle), ring * std::sin(angle)), 1.6f, flags);
  }
  // The knob, speckled like the grain it adds.
  const float knob = ring - 9;
  flags.setColor(SkColor(themecolor::Mix(editor_->tokens().panel, 0xFF000000u, 0.35)));
  canvas->DrawCircle(center, knob, flags);
  flags.setColor(SkColorSetA(ink, 0x28));
  for (int i = 0; i < 60; ++i) {
    const float a = static_cast<float>(i) * 2.399963f;
    const float r = knob * std::sqrt(static_cast<float>(i) / 60.0f) * 0.92f;
    canvas->DrawCircle(center + gfx::Vector2dF(r * std::cos(a), r * std::sin(a)), 0.7f, flags);
  }
  // The indicator: a short white bar on the ring.
  const float angle = (kDialStart + kDialSweep * value / 100.0f) * 3.14159265f / 180;
  cc::PaintFlags bar;
  bar.setAntiAlias(true);
  bar.setStyle(cc::PaintFlags::kStroke_Style);
  bar.setStrokeCap(cc::PaintFlags::kRound_Cap);
  bar.setStrokeWidth(5);
  bar.setColor(SK_ColorWHITE);
  canvas->DrawLine(center + gfx::Vector2dF((ring - 3) * std::cos(angle), (ring - 3) * std::sin(angle)),
                   center + gfx::Vector2dF((ring + 3) * std::cos(angle), (ring + 3) * std::sin(angle)), bar);
  if (HasFocus()) {
    bar.setStrokeWidth(2);
    bar.setColor(SkColor(editor_->tokens().accent));
    canvas->DrawCircle(center, knob + 2, bar);
  }
  GetViewAccessibility().SetValue(base::NumberToString16(value) + u"%");
}

bool GrainDial::OnMousePressed(const ui::MouseEvent& event) {
  editor_->BeginGesture();
  Set(event.location_f());
  return true;
}

void GrainDial::OnMouseReleased(const ui::MouseEvent&) {
  editor_->EndGesture();
}

void GrainDial::OnMouseCaptureLost() {
  editor_->EndGesture();
}

bool GrainDial::OnKeyPressed(const ui::KeyEvent& event) {
  const auto key = event.key_code();
  const int step = key == ui::VKEY_LEFT || key == ui::VKEY_DOWN ? -5 : key == ui::VKEY_RIGHT || key == ui::VKEY_UP ? 5 : 0;
  if (!step) return false;
  editor_->SetGrain(editor_->settings().grain() + step);
  return true;
}

void GrainDial::Set(const gfx::PointF& point) {
  RequestFocus();
  const gfx::Vector2dF d = point - gfx::PointF(width() / 2.0f, height() / 2.0f);
  float degrees = std::atan2(d.y(), d.x()) * 180 / 3.14159265f;  // -180..180, 0 = right
  degrees = std::fmod(degrees - kDialStart + 720, 360.0f);       // 0 at the start
  if (degrees > kDialSweep) degrees = degrees > kDialSweep + 45 ? 0 : kDialSweep;
  editor_->SetGrain(static_cast<int>(std::lround(degrees * 100 / kDialSweep)));
}

BEGIN_METADATA(GrainDial)
END_METADATA

TextureTile::TextureTile(SpaceThemeEditorView* editor, TextureChoice choice)
    : views::Button(base::BindRepeating(&SpaceThemeEditorView::SetTexture, base::Unretained(editor), choice)),
      editor_(editor),
      choice_(choice) {
  SetPreferredSize(gfx::Size(52, 66));
  GetViewAccessibility().SetName(u"Texture: " + TextureTileName(choice));
  SetTooltipText(TextureTileName(choice));
}

void TextureTile::Follow(const ThemeSettings& look) {
  const std::vector<TextureChoice> offered = TextureChoices(look);
  SetVisible(std::ranges::find(offered, choice_) != offered.end());
  SetPreferredSize(gfx::Size(offered.size() > kAllSidebarTextures.size() ? 46 : 52, 66));
  // "Theme" under the tile; its name says which texture that is, where the theme's file names one.
  const bool named = !choice_ && ThemeData(look.theme).texture != SidebarTexture::kTheme && look.KnowsThemeOwn();
  const std::u16string name = named ? ThemeOwnTextureName(look) : TextureTileName(choice_);
  GetViewAccessibility().SetName(u"Texture: " + name);
  SetTooltipText(name);
  SchedulePaint();
}

void TextureTile::PaintButtonContents(gfx::Canvas* canvas) {
  // A live miniature of the sidebar with this texture, rendered again only
  // when its look changes.
  ThemeSettings s = editor_->settings();
  s.chosen_texture = choice_;
  s.space_look = true;
  const ThemeTokens tokens = ResolveTheme(s, SystemDark());
  const gfx::RectF tile(2, 2, width() - 4, 46);
  if (cache_.isNull() || !(cache_tokens_ == tokens) || cache_size_ != gfx::ToCeiledSize(tile.size())) {
    gfx::Canvas layer(gfx::ToCeiledSize(tile.size()), 1.f, false);
    layer.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
    PaintSidebarBackdrop(&layer, gfx::RectF(tile.size()), tokens, s.prism_mode);
    cache_ = gfx::ImageSkia::CreateFrom1xBitmap(layer.GetBitmap());
    cache_tokens_ = tokens;
    cache_size_ = gfx::ToCeiledSize(tile.size());
  }
  {
    gfx::ScopedCanvas scoped(canvas);
    canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(tile), 10, 10)), true);
    canvas->DrawImageInt(cache_, 2, 2);
  }
  const ThemeSettings& look = editor_->settings();
  const bool selected = TextureChoices(look)[TextureChoiceIndex(look)] == choice_;
  cc::PaintFlags ring;
  ring.setAntiAlias(true);
  ring.setStyle(cc::PaintFlags::kStroke_Style);
  ring.setStrokeWidth(selected ? 2.5f : 1);
  ring.setColor(selected ? SkColor(editor_->tokens().panel_text)
                         : SkColorSetA(SkColor(editor_->tokens().panel_text), HasFocus() ? 0xA0 : 0x30));
  canvas->DrawRoundRect(tile, 10, ring);
  canvas->DrawStringRectWithFlags(TextureTileName(choice_), gfx::FontList().DeriveWithSizeDelta(-2),
                                  SkColor(selected ? editor_->tokens().panel_text : editor_->tokens().panel_dim),
                                  gfx::Rect(0, 50, width(), 16), gfx::Canvas::TEXT_ALIGN_CENTER);
}

BEGIN_METADATA(TextureTile)
END_METADATA

Swatch::Swatch(SpaceThemeEditorView* editor, size_t index)
    : views::Button(base::BindRepeating(&SpaceThemeEditorView::ChoosePreset, base::Unretained(editor), index)),
      editor_(editor),
      index_(index) {
  SetPreferredSize(gfx::Size(44, 46));
  GetViewAccessibility().SetName(editor->choices()[index].name);
  SetTooltipText(editor->choices()[index].name);
}

void Swatch::PaintButtonContents(gfx::Canvas* canvas) {
  const auto& choice = editor_->choices()[index_];
  // The preset as choosing it would make this Space look (its grain too), in
  // the look being edited's light or dark choice and texture. The backdrop is
  // rendered again only when that changes; the tab drawn over it is painted
  // directly so it stays sharp at any scale.
  ThemeSettings s = PresetLook(editor_->settings(), choice);
  s.space_look = true;
  const ThemeTokens tokens = ResolveTheme(s, SystemDark());
  const gfx::RectF tile(2, 2, width() - 4, height() - 4);
  if (cache_.isNull() || !(cache_tokens_ == tokens) || cache_size_ != gfx::ToCeiledSize(tile.size())) {
    gfx::Canvas layer(gfx::ToCeiledSize(tile.size()), 1.f, false);
    layer.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
    PaintSidebarBackdrop(&layer, gfx::RectF(tile.size()), tokens, s.prism_mode);
    cache_ = gfx::ImageSkia::CreateFrom1xBitmap(layer.GetBitmap());
    cache_tokens_ = tokens;
    cache_size_ = gfx::ToCeiledSize(tile.size());
  }
  {
    gfx::ScopedCanvas scoped(canvas);
    canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(tile), 8, 8)), true);
    canvas->DrawImageInt(cache_, 2, 2);
    // A selected tab, as the sidebar shows one.
    cc::PaintFlags pill;
    pill.setAntiAlias(true);
    pill.setColor(SkColor(tokens.tab_selected));
    const gfx::RectF bar(tile.x() + 6, tile.y() + tile.height() * 0.55f, tile.width() - 12, 9);
    canvas->DrawRoundRect(bar, 4.5f, pill);
    pill.setColor(SkColor(tokens.accent));
    canvas->DrawCircle(gfx::PointF(bar.x() + 6, bar.CenterPoint().y()), 2.5f, pill);
    pill.setColor(SkColorSetA(SkColor(tokens.tab_selected_text), 0xB0));
    canvas->DrawRoundRect(gfx::RectF(bar.x() + 12, bar.CenterPoint().y() - 1, bar.width() - 20, 2), 1.f, pill);
  }
  const bool selected = IsChosen(editor_->settings(), choice);
  cc::PaintFlags ring;
  ring.setAntiAlias(true);
  ring.setStyle(cc::PaintFlags::kStroke_Style);
  ring.setStrokeWidth(selected ? 2.5f : 1);
  ring.setColor(selected ? SkColor(editor_->tokens().panel_text)
                         : SkColorSetA(SkColor(editor_->tokens().panel_text), HasFocus() ? 0xA0 : 0x30));
  canvas->DrawRoundRect(tile, 8, ring);
}
SlotChip::SlotChip(SpaceThemeEditorView* editor, size_t index, const ColourSlot& slot)
    : views::Button(base::BindRepeating(&SpaceThemeEditorView::UseSlot, base::Unretained(editor), index)),
      editor_(editor),
      slot_(slot) {
  SetPreferredSize(gfx::Size(
      gfx::GetStringWidth(base::UTF8ToUTF16(slot.name), gfx::FontList().DeriveWithSizeDelta(-1)) + 28, 24));
  SetSlot(slot);
}
void SlotChip::SetSlot(const ColourSlot& slot) {
  slot_ = slot;
  GetViewAccessibility().SetName(base::UTF8ToUTF16(slot.name + " " + slot.hex));
  SetTooltipText(base::UTF8ToUTF16(slot.name + " " + slot.hex +
                                   (slot.sets_space_colour ? ". Press to use it as the Space colour." : "")));
  SchedulePaint();
}
void SlotChip::PaintButtonContents(gfx::Canvas* canvas) {
  const ThemeTokens& tokens = editor_->tokens();
  const gfx::PointF dot(12, height() / 2.0f);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(SkColor(slot_.color));
  canvas->DrawCircle(dot, 6.5f, flags);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1);
  flags.setColor(SkColorSetA(SkColor(tokens.panel_text), 0x59));
  canvas->DrawCircle(dot, 6.5f, flags);
  canvas->DrawStringRectWithFlags(base::UTF8ToUTF16(slot_.name), gfx::FontList().DeriveWithSizeDelta(-1),
                                  SkColor(tokens.panel_dim), gfx::Rect(24, 0, width() - 24, height()),
                                  gfx::Canvas::TEXT_ALIGN_LEFT);
  if (HasFocus()) {
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(1.5f);
    ring.setColor(SkColor(tokens.panel_text));
    canvas->DrawRoundRect(gfx::RectF(0.5f, 0.5f, width() - 1, height() - 1), 8, ring);
  }
}
BEGIN_METADATA(Swatch)
END_METADATA
BEGIN_METADATA(SlotChip)
END_METADATA

// An open editor bubble: its delegate and widget, owned here until it closes
// (the widget must not outlive the delegate, nor the delegate the widget's
// observers).
struct EditorBubble {
  std::unique_ptr<views::BubbleDialogDelegate> delegate;
  std::unique_ptr<views::Widget> widget;
};
std::vector<std::unique_ptr<EditorBubble>>& EditorBubbles() {
  static base::NoDestructor<std::vector<std::unique_ptr<EditorBubble>>> bubbles;
  return *bubbles;
}

// Shows a bubble and keeps it until it closes.
views::Widget* ShowOwnedBubble(std::unique_ptr<EditorBubble> bubble) {
  EditorBubble* raw = bubble.get();
  auto* delegate = bubble->delegate.get();
  bubble->widget = views::BubbleDialogDelegate::CreateBubble(
      delegate, base::BindOnce(
                    [](EditorBubble* closed, views::Widget::ClosedReason) {
                      // Destroy after the close unwinds: widget first, then
                      // its delegate.
                      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
                          FROM_HERE, base::BindOnce(
                                         [](EditorBubble* closed) {
                                           auto& bubbles = EditorBubbles();
                                           auto it = std::ranges::find_if(bubbles, [&](const auto& b) {
                                             return b.get() == closed;
                                           });
                                           if (it == bubbles.end()) return;
                                           auto owned = std::move(*it);
                                           bubbles.erase(it);
                                           owned->widget.reset();
                                           owned->delegate.reset();
                                         },
                                         closed));
                    },
                    raw));
  views::Widget* widget = bubble->widget.get();
  EditorBubbles().push_back(std::move(bubble));
  widget->Show();
  return widget;
}

theme_popover::Box ToBox(const gfx::Rect& rect) { return {rect.x(), rect.y(), rect.width(), rect.height()}; }
gfx::Rect ToRect(const theme_popover::Box& box) { return gfx::Rect(box.x, box.y, box.width, box.height); }

// Welcome's "Sidebar appearance" popover: a bubble with no arrow, over the LEFT half of the window that opened it, vertically centred on that window and inside the
// screen (theme_popover::LeftHalfPlacement). Welcome's right half is a live mock-up of what the popover edits, so the popover never covers it. It is not modal: the look
// shows on the mock-up as it changes, and, like the other editor bubbles, a click elsewhere closes it (saving the look); Done and Escape close it too.
class ThemePopover : public views::BubbleDialogDelegate {
 public:
  explicit ThemePopover(views::View* anchor) : views::BubbleDialogDelegate(anchor, views::BubbleBorder::FLOAT) {
    SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
    set_margins(gfx::Insets(theme_popover::kMargin));
    SetShowCloseButton(false);
    SetShowTitle(false);  // the header row has the title
    SetTitle(kPopoverTitle);
    SetAccessibleTitle(kPopoverTitle);
    set_adjust_if_offscreen(false);  // GetBubbleBounds keeps it on the screen
    set_highlight_button_when_shown(false);
    set_focus_traversable_from_anchor_view(false);
    set_close_on_deactivate(true);
  }

  // The window moving or resizing reaches here through OnAnchorBoundsChanged, so the popover follows the window.
  gfx::Rect GetBubbleBounds() override {
    const gfx::Rect bounds = views::BubbleDialogDelegate::GetBubbleBounds();
    if (!anchor_widget()) return bounds;
    const gfx::Rect window = anchor_widget()->GetWindowBoundsInScreen();
    const gfx::Rect work_area = display::Screen::Get()->GetDisplayMatching(window).work_area();
    return ToRect(theme_popover::LeftHalfPlacement(ToBox(window), ToBox(work_area), bounds.width(), bounds.height()));
  }
};

// The editor in a bubble.
// `fixed_anchor`: the bubble points at where `anchor` is now, not at the view (a page that is built again while the editor is open, as the Spaces page is for every
// preview, would take its anchor from under it), in the window of the anchor.
views::Widget* OpenEditor(BrowserWindowInterface* window, const std::string& space, views::View* anchor,
                          views::BubbleBorder::Arrow arrow, base::OnceClosure on_closed,
                          base::WeakPtr<SpaceThemeEditorView>* view_out = nullptr, bool fixed_anchor = false) {
  auto bubble = std::make_unique<EditorBubble>();
  const gfx::Rect anchor_rect = anchor ? anchor->GetBoundsInScreen() : gfx::Rect();
  views::Widget* anchor_widget = anchor ? anchor->GetWidget() : nullptr;
  fixed_anchor = fixed_anchor && anchor_widget;
  bubble->delegate = std::make_unique<views::BubbleDialogDelegate>(fixed_anchor ? nullptr : anchor, arrow);
  auto* delegate = bubble->delegate.get();
  if (fixed_anchor) {
    delegate->set_parent_window(anchor_widget->GetNativeView());
    delegate->SetAnchorRect(anchor_rect);
  }
  auto content = std::make_unique<SpaceThemeEditorView>(window->GetProfile(), window, space);
  if (view_out) *view_out = content->GetWeakPtr();
  delegate->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  delegate->SetShowCloseButton(false);
  delegate->set_margins(gfx::Insets(12));
  delegate->SetBackgroundColor(SkColor(content->tokens().panel));
  delegate->SetAccessibleTitle(u"Space theme");
  delegate->RegisterWindowClosingCallback(base::BindOnce(
      [](base::WeakPtr<SpaceThemeEditorView> editor) {
        // Closing saves what was picked, by design (Undo is in the editor): the save ends the preview and applies the saved look once.
        if (editor) editor->Closing();
      },
      content->GetWeakPtr()));
  if (on_closed) delegate->RegisterWindowClosingCallback(std::move(on_closed));
  delegate->SetContentsView(std::move(content));
  views::Widget* widget = ShowOwnedBubble(std::move(bubble));
  // Inside the window it points at: a popover level with a row near the bottom of the sidebar would hang below it (crescent/space_create_policy.h ClampPopoverTop). The
  // anchor may be in another window than `window` (a card of the Spaces page, in the window that shows the Library, for a Space of another Profile): that one's frame.
  views::Widget* frame_widget = anchor && anchor->GetWidget() ? anchor->GetWidget()->GetTopLevelWidget() : nullptr;
  if (!frame_widget) {
    auto* browser_view = BrowserView::GetBrowserViewForBrowser(window);
    frame_widget = browser_view ? browser_view->GetWidget() : nullptr;
  }
  if (frame_widget && widget) {
    const gfx::Rect frame = frame_widget->GetWindowBoundsInScreen();
    gfx::Rect bounds = widget->GetWindowBoundsInScreen();
    const int top = ClampPopoverTop(bounds.y(), bounds.height(), frame.y(), frame.bottom());
    const int left = ClampPopoverLeft(bounds.x(), bounds.width(), frame.x(), frame.right());
    if (top != bounds.y() || left != bounds.x()) {
      bounds.set_origin(gfx::Point(left, top));
      widget->SetBounds(bounds);
    }
  }
  return widget;
}

// ------------------------------------------------- A Profile's theme (Settings) --

// The editor's controls on a Profile's theme (crescent/profile_look.h).
class ProfileLook : public LookHost, public ProfileObserver {
 public:
  explicit ProfileLook(Profile* profile)
      : profile_(profile->GetWeakPtr()),
        draft_(profile->GetPrefs(), base::BindRepeating(&ProfileLook::LookChanged, base::Unretained(this))) {
    observed_.Observe(profile);
  }

  const ThemeSettings& settings() const override { return draft_.settings(); }
  void SetColors(SkColor first, std::optional<SkColor> second, std::optional<SkColor> third,
                 LookSource source = LookSource::kOther) override {
    draft_.SetColors(PrismColor(first), AsPrismColor(second), AsPrismColor(third), source);
  }
  void SetGlow(int value) override { draft_.SetGlow(value); }
  void SetGrain(int value) override { draft_.SetGrain(value); }
  void BeginGesture() override { draft_.BeginGesture(); }
  void EndGesture() override { draft_.EndGesture(); }
  // Writes what is waiting and stops following the Profile: its view is closing, and may be destroyed only later.
  void Detach() {
    observed_.Reset();
    draft_.Detach();
  }

  void OnProfileWillBeDestroyed(Profile*) override { Detach(); }

 protected:
  // The look changed: repaint what shows it.
  virtual void LookChanged() = 0;

  base::WeakPtr<Profile> profile_;
  ProfileLookDraft draft_;

 private:
  base::ScopedObservation<Profile, ProfileObserver> observed_{this};
};

// Settings' Grain dial or Glow wave: the editor's controls on a card of Settings.
class ProfileLevelView : public ProfileLook, public views::View {
  METADATA_HEADER(ProfileLevelView, views::View)

 public:
  ProfileLevelView(Profile* profile, bool grain, SkColor ink, SkColor surface, SkColor accent,
                   base::RepeatingCallback<void(bool)> dragging)
      : ProfileLook(profile), dragging_(std::move(dragging)) {
    tokens_.panel_text = PrismColor(ink);
    tokens_.panel = PrismColor(surface);
    tokens_.accent = PrismColor(accent);
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
    if (grain) {
      control_ = AddChildView(std::make_unique<GrainDial>(this));
      control_->SetPreferredSize(gfx::Size(56, 56));
    } else {
      control_ = AddChildView(std::make_unique<WaveSlider>(this));
      control_->SetPreferredSize(gfx::Size(180, 52));
      control_->GetViewAccessibility().SetName(u"Glow");
    }
  }
  ~ProfileLevelView() override {
    Detach();  // writes a step made just before the page was left
    control_ = nullptr;
    RemoveAllChildViews();
  }

  const ThemeTokens& tokens() const override { return tokens_; }
  void BeginGesture() override {
    ProfileLook::BeginGesture();
    if (dragging_) dragging_.Run(true);
  }
  void EndGesture() override {
    ProfileLook::EndGesture();
    if (dragging_) dragging_.Run(false);
  }

 private:
  void LookChanged() override {
    if (control_) control_->SchedulePaint();
  }

  ThemeTokens tokens_;
  const base::RepeatingCallback<void(bool)> dragging_;
  raw_ptr<views::View> control_ = nullptr;
};

BEGIN_METADATA(ProfileLevelView)
END_METADATA

// The colours of a Profile's theme, in a bubble over Settings: the colour field, one to three colours, Shuffle, Undo, glow and grain, an exact colour and
// Save as Theme….
class ProfileColoursView : public ProfileLook, public views::View {
  METADATA_HEADER(ProfileColoursView, views::View)

 public:
  ProfileColoursView(Profile* profile, views::Widget* settings_window, base::OnceCallback<void(bool)> closed,
                     base::RepeatingClosure saved, base::OnceClosure save_dialog_closed)
      : ProfileLook(profile),
        settings_window_(settings_window->GetWeakPtr()),
        tokens_(CurrentThemeTokens(profile)),
        closed_(std::move(closed)),
        saved_(std::move(saved)),
        save_dialog_closed_(std::move(save_dialog_closed)) {
    const SkColor text = SkColor(tokens_.panel_text);
    auto* layout = SetLayoutManager(
        std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 10));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);

    field_ = AddChildView(std::make_unique<ColorField>(this));
    field_->SetPreferredSize(gfx::Size(280, 170));
    field_->GetViewAccessibility().SetName(u"Theme colours: drag to choose; arrow keys move the hue");

    auto row = [this] {
      auto* view = AddChildView(std::make_unique<views::View>());
      auto* row_layout = view->SetLayoutManager(
          std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
      row_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
      return std::pair<views::View*, views::BoxLayout*>(view, row_layout);
    };
    auto button = [&](views::View* parent, const std::u16string& label, base::RepeatingClosure action) {
      auto* made = parent->AddChildView(std::make_unique<views::LabelButton>(std::move(action), label));
      made->SetTextSubpixelRenderingEnabled(false);
      made->SetHorizontalAlignment(gfx::ALIGN_CENTER);
      made->SetEnabledTextColors(text);
      return made;
    };

    auto [counts, counts_layout] = row();
    labels_.push_back(counts->AddChildView(std::make_unique<views::Label>(u"Colours")));
    for (int count = 1; count <= 3; ++count) {
      auto* made = button(counts, base::NumberToString16(count),
                          base::BindRepeating(&ProfileColoursView::SetCount, base::Unretained(this), count));
      made->SetPreferredSize(gfx::Size(30, 26));
      made->GetViewAccessibility().SetRole(ax::mojom::Role::kRadioButton);
      made->GetViewAccessibility().SetName(count == 1 ? u"1 colour" : base::NumberToString16(count) + u" colours");
      count_buttons_.push_back(made);
    }
    counts_layout->SetFlexForView(counts->AddChildView(std::make_unique<views::View>()), 1);
    button(counts, u"Shuffle", base::BindRepeating(&ProfileColoursView::Shuffle, base::Unretained(this)))
        ->SetTooltipText(u"Suggest new colours");
    undo_ = button(counts, u"Undo", base::BindRepeating(&ProfileColoursView::Undo, base::Unretained(this)));
    // The bubble's own key (AcceleratorPressed), written for the platform.
    SetShortcutTooltip(undo_, base::BindRepeating([]() -> std::optional<ShortcutTip> {
      return ShortcutTip{.name = u"Undo", .shortcut = ui::Accelerator(ui::VKEY_Z, ui::EF_PLATFORM_ACCELERATOR)};
    }));

    auto [levels, levels_layout] = row();
    levels_ = levels;
    wave_ = levels->AddChildView(std::make_unique<WaveSlider>(this));
    wave_->SetPreferredSize(gfx::Size(190, 64));
    wave_->GetViewAccessibility().SetName(u"Glow");
    wave_->SetTooltipText(u"Glow");
    levels_layout->SetFlexForView(wave_, 1);
    dial_ = levels->AddChildView(std::make_unique<GrainDial>(this));
    dial_->SetPreferredSize(gfx::Size(76, 76));

    exact_ = AddChildView(std::make_unique<ExactColourRow>(
        base::BindRepeating(&ProfileColoursView::ApplyColour, base::Unretained(this))));
    save_theme_ = exact_->AddChildView(MakeSaveThemeButton(
        base::BindRepeating(&ProfileColoursView::AskThemeName, base::Unretained(this)),
        u"Keep these colours as a theme of your own"));
    AddAccelerator(ui::Accelerator(ui::VKEY_Z, ui::EF_PLATFORM_ACCELERATOR));
    Sync();
  }
  ~ProfileColoursView() override {
    Detach();
    field_ = nullptr;
    wave_ = nullptr;
    dial_ = nullptr;
    exact_ = nullptr;
    save_theme_ = nullptr;
    undo_ = nullptr;
    levels_ = nullptr;
    labels_.clear();
    count_buttons_.clear();
    RemoveAllChildViews();
  }

  const ThemeTokens& tokens() const override { return tokens_; }
  views::View* first_focus() { return field_; }
  base::WeakPtr<ProfileColoursView> GetWeakPtr() { return weak_.GetWeakPtr(); }

  // A colour picked in the field or typed in. On Prism it moves the Profile to Afterglow.
  void SetColors(SkColor first, std::optional<SkColor> second, std::optional<SkColor> third,
                 LookSource source = LookSource::kOther) override {
    const std::string before = settings().theme.id;
    ProfileLook::SetColors(first, second, third, source);
    AnnounceMove(before);
  }
  // Opened from the Custom card: the move to Afterglow, where it makes one, is a step Undo takes back. True where the theme changed.
  bool MoveForCustomCard() {
    const std::string before = settings().theme.id;
    draft_.MoveToPickedRules();
    return settings().theme.id != before;
  }
  void AnnounceMove(const std::string& before) {
    if (settings().theme.id != before) GetViewAccessibility().AnnouncePolitely(u"Switched to Afterglow");
  }
  // The bubble is closing.
  void Closed() {
    Detach();
    if (closed_) std::move(closed_).Run(saving_);
  }

  // ⌘Z (Ctrl+Z): Undo, except in the exact-colour field, which keeps its own.
  bool AcceleratorPressed(const ui::Accelerator&) override {
    if (exact_->field()->HasFocus()) return false;
    Undo();
    return true;
  }

 private:
  void LookChanged() override { Sync(); }

  void SetCount(int count) {
    const std::string before = settings().theme.id;
    draft_.SetColourCount(count);
    AnnounceMove(before);
  }
  void Shuffle() {
    const std::string before = settings().theme.id;
    draft_.Shuffle(base::RandUint64());
    GetViewAccessibility().AnnouncePolitely(settings().theme.id == before ? u"New colours" : u"New colours. Switched to Afterglow");
  }
  void Undo() {
    if (!draft_.Undo()) {
      Sync();
      GetViewAccessibility().AnnouncePolitely(u"Nothing to undo");
      return;
    }
    GetViewAccessibility().AnnouncePolitely(u"Undid the last change. " + ThemeName(settings().theme));
  }
  void ApplyColour(PrismColor color) {
    SetColors(SkColor(color), AsSkColor(SecondaryColor(settings())), AsSkColor(TertiaryColor(settings())));
  }
  // The Space editor's dialog, for the Profile's look. The dialog is shown on the Settings window, and the bubble then closes under it.
  void AskThemeName() {
    draft_.Flush();
    if (!profile_ || !settings_window_ || ThemeMissing(settings().theme)) return;
    saving_ = true;
    ShowSaveThemeDialog(settings_window_->GetNativeWindow(), settings(),
                        base::BindRepeating(
                            [](base::WeakPtr<Profile> profile, base::RepeatingClosure saved, ThemeRef theme) {
                              if (profile && UseSavedThemeForProfile(profile->GetPrefs(), theme) && saved) saved.Run();
                            },
                            profile_, saved_),
                        std::move(save_dialog_closed_));
    if (GetWidget()) GetWidget()->Close();
  }

  void Sync() {
    if (!field_) return;
    const ThemeSettings& look = settings();
    const SkColor text = SkColor(tokens_.panel_text);
    const SkColor dim = SkColor(tokens_.panel_dim);
    const int count = ColourCount(look);
    for (size_t i = 0; i < count_buttons_.size(); ++i) {
      const bool selected = static_cast<int>(i) + 1 == count;
      count_buttons_[i]->SetEnabledTextColors(selected ? text : dim);
      count_buttons_[i]->SetBackground(selected ? views::CreateRoundedRectBackground(SkColorSetA(text, 0x22), 8) : nullptr);
      count_buttons_[i]->GetViewAccessibility().SetCheckedState(selected ? ax::mojom::CheckedState::kTrue
                                                                         : ax::mojom::CheckedState::kFalse);
      // Only Afterglow blends: more than one colour moves the Profile there, and the button says so first.
      const bool moves = i > 0 && look.theme.rules != Theme::kAfterglow;
      count_buttons_[i]->SetTooltipText(moves ? std::u16string(u"Uses Afterglow") : std::u16string());
      if (moves) count_buttons_[i]->GetViewAccessibility().SetDescription(u"Uses Afterglow");
      else count_buttons_[i]->GetViewAccessibility().RemoveDescription();
    }
    for (views::Label* label : labels_) StyleLabel(label, dim);
    undo_->SetEnabledTextColors(text);
    undo_->SetEnabled(draft_.CanUndo());
    undo_->SetTextColor(views::Button::STATE_DISABLED, dim);
    // Glow and grain only where the theme's rules paint them.
    const bool levels = RulesUseGrainAndGlow(look.theme.rules);
    if (levels_->GetVisible() != levels) {
      levels_->SetVisible(levels);
      PreferredSizeChanged();
      if (GetWidget()) {
        if (auto* bubble = GetWidget()->widget_delegate()->AsBubbleDialogDelegate()) bubble->SizeToContents();
      }
    }
    ShowColourAndSave(exact_, save_theme_, look, tokens_);
    field_->SchedulePaint();
    wave_->SchedulePaint();
    dial_->SchedulePaint();
  }

  base::WeakPtr<views::Widget> settings_window_;
  const ThemeTokens tokens_;
  base::OnceCallback<void(bool)> closed_;
  const base::RepeatingClosure saved_;
  base::OnceClosure save_dialog_closed_;
  bool saving_ = false;
  raw_ptr<ColorField> field_ = nullptr;
  raw_ptr<WaveSlider> wave_ = nullptr;
  raw_ptr<GrainDial> dial_ = nullptr;
  raw_ptr<views::View> levels_ = nullptr;
  raw_ptr<ExactColourRow> exact_ = nullptr;
  raw_ptr<views::LabelButton> save_theme_ = nullptr;
  raw_ptr<views::LabelButton> undo_ = nullptr;
  std::vector<raw_ptr<views::Label>> labels_;
  std::vector<raw_ptr<views::LabelButton>> count_buttons_;
  base::WeakPtrFactory<ProfileColoursView> weak_{this};
};

BEGIN_METADATA(ProfileColoursView)
END_METADATA

// ---------------------------------------------------------- Create panel --

// Three tilted cards, the middle one showing the Space's icon.
class SpaceArt : public views::View {
  METADATA_HEADER(SpaceArt, views::View)

 public:
  SpaceArt() { SetPreferredSize(gfx::Size(120, 92)); }
  void SetIcon(std::u16string icon, SkColor tint) {
    icon_ = std::move(icon);
    tint_ = tint;
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::PointF center(width() / 2.0f, height() / 2.0f + 4);
    const std::pair<float, SkColor> cards[] = {
        {-13, SkColorSetRGB(0xE9, 0xF2, 0xE4)}, {13, SkColorSetRGB(0xF4, 0xE6, 0xEE)}, {0, SK_ColorWHITE}};
    for (const auto& [degrees, color] : cards) {
      gfx::ScopedCanvas scoped(canvas);
      canvas->sk_canvas()->translate(center.x(), center.y());
      canvas->sk_canvas()->rotate(degrees);
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(SkColorSetA(SK_ColorBLACK, 0x38));
      canvas->DrawRoundRect(gfx::RectF(-28 + degrees * 1.6f, -34 + 2, 56, 72), 8, flags);
      flags.setColor(color);
      canvas->DrawRoundRect(gfx::RectF(-28 + degrees * 1.6f, -34, 56, 72), 8, flags);
      flags.setColor(SkColorSetA(tint_, degrees == 0 ? 0x55 : 0x35));
      canvas->DrawRoundRect(gfx::RectF(-22 + degrees * 1.6f, -28, 44, 40), 5, flags);
    }
    canvas->DrawStringRectWithFlags(icon_.empty() ? u"✦" : icon_, gfx::FontList().DeriveWithSizeDelta(14),
                                    SkColorSetRGB(0x2B, 0x2E, 0x3B),
                                    gfx::Rect(static_cast<int>(center.x()) - 28, static_cast<int>(center.y()) - 30, 56, 40),
                                    gfx::Canvas::TEXT_ALIGN_CENTER);
  }

 private:
  std::u16string icon_;
  SkColor tint_ = SK_ColorGRAY;
};

BEGIN_METADATA(SpaceArt)
END_METADATA

// The dashed "+" well that chooses the Space's icon (or shows it).
class IconWell : public views::LabelButton {
  METADATA_HEADER(IconWell, views::LabelButton)

 public:
  explicit IconWell(PressedCallback callback) : views::LabelButton(std::move(callback), u"") {
    SetPreferredSize(gfx::Size(30, 30));
    SetHorizontalAlignment(gfx::ALIGN_CENTER);
    SetTextSubpixelRenderingEnabled(false);
    // A button's own padding would leave a wide emoji (Windows') no room but for dots.
    SetBorder(nullptr);
    label()->SetElideBehavior(gfx::NO_ELIDE);
    GetViewAccessibility().SetName(u"Choose Space icon");
  }
  void set_ink(SkColor ink) { ink_ = ink; }
  void SetIcon(const std::u16string& icon) {
    SetText(icon);
    label()->SetFontList(gfx::FontList().DeriveWithSizeDelta(5));
    // The text is the emoji (or nothing); the name says what the button does.
    GetViewAccessibility().SetName(icon.empty() ? u"Choose Space icon" : u"Space icon " + icon + u", change");
  }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    if (!GetText().empty()) return;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1.2f);
    flags.setColor(SkColorSetA(ink_, 0xA0));
    const SkScalar dashes[] = {3, 3};
    flags.setPathEffect(cc::PathEffect::MakeDash(dashes, 2, 0));
    canvas->DrawRoundRect(gfx::RectF(3, 3, width() - 6, height() - 6), 5, flags);
    flags.setPathEffect(nullptr);
    flags.setStrokeWidth(1.6f);
    const float cx = width() / 2.0f, cy = height() / 2.0f;
    canvas->DrawLine(gfx::PointF(cx - 5, cy), gfx::PointF(cx + 5, cy), flags);
    canvas->DrawLine(gfx::PointF(cx, cy - 5), gfx::PointF(cx, cy + 5), flags);
  }

 private:
  SkColor ink_ = SK_ColorWHITE;
};

BEGIN_METADATA(IconWell)
END_METADATA

// Reads a name from a one-field dialog.
class NameDelegate : public ui::DialogModelDelegate {
 public:
  explicit NameDelegate(base::OnceCallback<void(std::u16string)> done) : done_(std::move(done)) {}
  bool Accept() {
    if (done_) std::move(done_).Run(dialog_model()->GetTextfieldByUniqueId(kNewProfileNameField)->text());
    return true;
  }

 private:
  base::OnceCallback<void(std::u16string)> done_;
};

// One line of the QA log (--crescent-panel-hit-qa=<file>), appended on a blocking sequence of its own so that the UI thread never waits on the disk and lines keep their order. The file is made when it is not there:
// base::AppendToFile only appends to an existing one, which is why the first version of this log never wrote a line.
void AppendQaLogLine(const base::FilePath& path, const std::string& line) {
  static base::NoDestructor<scoped_refptr<base::SequencedTaskRunner>> runner(base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN}));
  (*runner)->PostTask(FROM_HERE, base::BindOnce(
                                     [](base::FilePath path, std::string line) {
                                       base::File file(path, base::File::FLAG_OPEN_ALWAYS | base::File::FLAG_APPEND);
                                       if (!file.IsValid()) return;
                                       const std::string text = line + "\n";
                                       file.WriteAtCurrentPos(base::as_byte_span(text));
                                     },
                                     path, line));
}

// The window's key and mouse presses, seen before the views under them take them and only watched (the Create a Space panel's Escape, and
// its QA log of presses).
class PanelWindowEvents : public ui::EventObserver {
 public:
  explicit PanelWindowEvents(base::RepeatingCallback<void(const ui::Event&)> seen) : seen_(std::move(seen)) {}
  void OnEvent(const ui::Event& event) override { seen_.Run(event); }

 private:
  base::RepeatingCallback<void(const ui::Event&)> seen_;
};

class CreateSpacePanel;
// Every Create a Space panel that exists, wherever its view sits: the drafts they are making are not orphans (OpenCreatePanelSpaces).
std::set<CreateSpacePanel*>& LivePanels() {
  static base::NoDestructor<std::set<CreateSpacePanel*>> panels;
  return *panels;
}

class CreateSpacePanel : public views::View,
                         public views::ViewObserver,
                         public views::TextfieldController,
                         public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(CreateSpacePanel, views::View)

 public:
  static constexpr int kBottom = 52;  // The footer (Library, Spaces, +) stays.

  CreateSpacePanel(BrowserWindowInterface* window, std::string space, std::string previous,
                   base::OnceCallback<void(const std::string&)> on_created = {})
      : window_(window->GetWeakPtr()), space_(std::move(space)), previous_(std::move(previous)),
        on_created_(std::move(on_created)),
        profile_(window->GetProfile()->GetPath()), owner_(window->GetProfile()->GetPath()), menu_(this),
        events_(base::BindRepeating(&CreateSpacePanel::WindowEvent, base::Unretained(this))) {
    SetID(kCreatePanelID);
    LivePanels().insert(this);
    if (base::CommandLine::InitializedForCurrentProcess())
      qa_log_ = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath(kPanelHitQaSwitch);
    QaLog("panel opened");  // the file exists from here on, so an empty log means no press reached the monitor, not that nothing could be written
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    // The tab list paints on its own layer; the panel must sit above it.
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(true);
    GetViewAccessibility().SetRole(ax::mojom::Role::kDialog);
    GetViewAccessibility().SetName(u"Create a Space");
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(18, 14, 12, 14), 10));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    art_ = AddChildView(std::make_unique<SpaceArt>());
    title_ = AddChildView(std::make_unique<views::Label>(u"Create a Space"));
    title_->SetFontList(title_->font_list().DeriveWithSizeDelta(5).DeriveWithWeight(gfx::Font::Weight::BOLD));
    subtitle_ = AddChildView(std::make_unique<views::Label>(u"Separate your tabs for life, work, projects, and more."));
    subtitle_->SetMultiLine(true);
    subtitle_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    subtitle_->SetFontList(subtitle_->font_list().DeriveWithSizeDelta(1));
    AddChildView(std::make_unique<views::View>())->SetPreferredSize(gfx::Size(1, 6));

    // Icon and name.
    name_row_ = AddChildView(std::make_unique<views::View>());
    auto* name_layout = name_row_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(6, 8), 8));
    name_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    icon_ = name_row_->AddChildView(std::make_unique<IconWell>(
        base::BindRepeating(&CreateSpacePanel::ChooseIcon, base::Unretained(this))));
    name_ = name_row_->AddChildView(std::make_unique<views::Textfield>());
    name_->SetPlaceholderText(u"Space name");
    name_->GetViewAccessibility().SetName(u"Space name");
    name_->SetBackgroundEnabled(false);
    name_->SetBorder(views::NullBorder());
    name_->SetFontList(name_->GetFontList().DeriveWithSizeDelta(2).DeriveWithWeight(gfx::Font::Weight::MEDIUM));
    name_layout->SetFlexForView(name_, 1);

    // Profile.
    profile_row_ = AddChildView(std::make_unique<views::View>());
    auto* profile_layout = profile_row_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(8, 10), 8));
    profile_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    profile_label_ = profile_row_->AddChildView(std::make_unique<views::Label>(u"Profile"));
    profile_label_->SetFontList(profile_label_->font_list().DeriveWithSizeDelta(2).DeriveWithWeight(gfx::Font::Weight::MEDIUM));
    profile_button_ = profile_row_->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&CreateSpacePanel::ChooseProfile, base::Unretained(this)), u""));
    profile_button_->SetTextSubpixelRenderingEnabled(false);
    profile_button_->GetViewAccessibility().SetName(u"Choose the Profile for this Space");
    auto* spacer = profile_row_->AddChildView(std::make_unique<views::View>());
    profile_layout->SetFlexForView(spacer, 1);
    info_ = profile_row_->AddChildView(std::make_unique<views::Label>(u"ⓘ"));
    info_->SetElideBehavior(gfx::NO_ELIDE);
    info_->SetTooltipText(
        u"Each Profile keeps its own logins, history, extensions and settings. Spaces in the same Profile "
        u"share them.");
    info_->GetViewAccessibility().SetName(u"About Profiles");

    // Choose a Theme.
    theme_button_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&CreateSpacePanel::ChooseTheme, base::Unretained(this)), u"🖌   Choose a Theme"));
    theme_button_->SetTextSubpixelRenderingEnabled(false);
    theme_button_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(10, 12)));

    auto* fill = AddChildView(std::make_unique<views::View>());
    layout->SetFlexForView(fill, 1);
    create_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&CreateSpacePanel::Create, base::Unretained(this)), u"Create Space"));
    create_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    create_->SetTextSubpixelRenderingEnabled(false);
    create_->SetMinSize(gfx::Size(0, 42));
    create_->SetEnabled(false);  // until the name field has a name (UpdateCreate)
    // Not a default button: that would register a window-wide Return
    // shortcut and take Return from the page and the address field.
    cancel_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&CreateSpacePanel::Cancel, base::Unretained(this)), u"Cancel"));
    cancel_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    cancel_->SetTextSubpixelRenderingEnabled(false);
    // Return acts only in the name field: a window-wide shortcut would take it from the page and the address field. Escape leaves from
    // anywhere in the window (WindowEvent).
    name_->set_controller(this);

    registrar_.Init(window->GetProfile()->GetPrefs());
    for (const char* pref : {kWorkspaceRegistryPref, kThemePref, kThemeOptionsPref})
      registrar_.Add(pref, base::BindRepeating(&CreateSpacePanel::Refresh, base::Unretained(this)));
    Refresh();
  }

  ~CreateSpacePanel() override {
    LivePanels().erase(this);
    if (editor_) editor_->CloseWithReason(views::Widget::ClosedReason::kUnspecified);
    if (done_) return;
    // However the panel goes (Create, Cancel, its window closed, the Profile handed over, the sidebar rebuilt), once this event is over the Profile's drafts that no
    // panel holds any more are removed (SweepOrphanDraftsSoon): a draft left behind would show as an ordinary empty "New Space" with no panel.
    SweepOrphanDraftsSoon(owner_);
  }

  // views::TextfieldController:
  bool HandleKeyEvent(views::Textfield*, const ui::KeyEvent& event) override {
    if (event.type() != ui::EventType::kKeyPressed) return false;
    if (event.key_code() == ui::VKEY_RETURN) {
      // Return makes the Space only while the button would (a name is typed).
      if (CreateSpaceEnabled(name_->GetText())) Create();
      return true;
    }
    if (event.key_code() == ui::VKEY_ESCAPE) {
      Cancel();
      return true;
    }
    return false;
  }
  void ContentsChanged(views::Textfield*, const std::u16string&) override { UpdateCreate(); }

  void Focus() { name_->RequestFocus(); }
  // The Space this panel is making, and the Profile it is made in.
  const std::string& space() const { return space_; }
  const base::FilePath& owner() const { return owner_; }

  // views::View:
  void AddedToWidget() override {
    if (parent() && !observation_.IsObservingSource(parent())) {
      observation_.Observe(parent());
      OnViewBoundsChanged(parent());
    }
    if (GetWidget() && GetWidget()->GetNativeWindow()) {
      monitor_ = views::EventMonitor::CreateWindowMonitor(
          &events_, GetWidget()->GetNativeWindow(),
          {ui::EventType::kKeyPressed, ui::EventType::kMousePressed});
    }
  }
  void RemovedFromWidget() override {
    observation_.Reset();
    monitor_.reset();
  }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    Refresh();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    if (!window_ || !parent()) return;
    // The sidebar's own backdrop, aligned with the sidebar, so the panel
    // previews the Space's theme as it changes.
    // Rendered once per look and size (the field's caret repaints often).
    const ThemeTokens tokens = CurrentThemeTokens(window_->GetProfile());
    const AppearanceMode mode = ReadThemeSettings(window_->GetProfile()->GetPrefs()).prism_mode;
    const gfx::Size size(width(), parent()->height());
    if (backdrop_.isNull() || !(backdrop_tokens_ == tokens) || backdrop_size_ != size || backdrop_mode_ != mode) {
      gfx::Canvas layer(size, 1.f, true);
      layer.DrawColor(SkColor(tokens.sidebar_top) | 0xFF000000u);
      PaintSidebarBackdrop(&layer, gfx::RectF(size), tokens, mode);
      backdrop_ = gfx::ImageSkia::CreateFrom1xBitmap(layer.GetBitmap());
      backdrop_tokens_ = tokens;
      backdrop_size_ = size;
      backdrop_mode_ = mode;
    }
    canvas->DrawImageInt(backdrop_, 0, -y());
  }
  bool OnMousePressed(const ui::MouseEvent&) override { return true; }  // Nothing beneath is clickable.

  // views::ViewObserver:
  void OnViewBoundsChanged(views::View* observed) override {
    // Below the sidebar header, which the page bars' height sets.
    const auto* browser_view = window_ ? BrowserView::GetBrowserViewForBrowser(window_.get()) : nullptr;
    const int top = PageBarWindowHeader(browser_view) + 4;
    SetBounds(0, top, observed->width(), std::max(0, observed->height() - top - kBottom));
  }
  void OnViewIsDeleting(views::View*) override { observation_.Reset(); }

  // ui::SimpleMenuModel::Delegate (Profile menu):
  void ExecuteCommand(int command, int) override {
    if (command == kNewProfile) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&CreateSpacePanel::AskNewProfile, weak_.GetWeakPtr()));
      return;
    }
    const size_t index = static_cast<size_t>(command - kProfileBase);
    if (index >= profile_paths_.size()) return;
    profile_ = profile_paths_[index];
    new_profile_.clear();
    Refresh();
  }
  bool IsCommandIdChecked(int command) const override {
    const int index = command - kProfileBase;
    return new_profile_.empty() && index >= 0 && index < static_cast<int>(profile_paths_.size()) &&
           profile_paths_[static_cast<size_t>(index)] == profile_;
  }

  // Leaves without Create Space, and the unfinished Space goes away. Cancel goes back to where the person was; leaving by
  // another Space's icon (or a key) stays where that click chose (crescent/space_create_policy.h).
  void Leave(CreatePanelExit how) {
    if (!window_ || done_) return;
    done_ = true;
    if (editor_view_) editor_view_->Discard();
    if (how == CreatePanelExit::kBackToPrevious && !previous_.empty()) SwitchSpace(window_.get(), previous_);
    RemoveSpaceNow(window_.get(), space_, removals::Why::kDraft, /*only_if_empty=*/false);
    Close();
    // The removal above can be refused (no Archive in the window, ...): the draft then goes with the sweep, after the panel has left.
    SweepOrphanDraftsSoon(owner_);
  }

  // The window may be showing another Space now: the panel leaves once this event is over (the switch is still being
  // made, and the draft's removal would reshuffle its tabs under it).
  void FollowActiveSpace() {
    if (!window_ || !CreatePanelLeaves(space_, ActiveSpace(window_.get()), done_ || leaving_)) return;
    leaving_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce([](base::WeakPtr<CreateSpacePanel> panel) {
                     if (panel) panel->Leave(CreatePanelExit::kStayWhereChosen);
                   },
                   weak_.GetWeakPtr()));
  }

 private:
  enum { kNewProfile = 1, kProfileBase = 100 };

  void Refresh() {
    if (!window_) return;
    Profile* profile = window_->GetProfile();
    const ThemeTokens tokens = CurrentThemeTokens(profile);
    const SkColor text = SkColor(tokens.tab_text), dim = SkColor(tokens.text_dim);
    const auto* record = SpaceRecord(profile->GetPrefs(), space_);
    const std::u16string icon = record ? SpaceIcon(*record) : std::u16string();
    art_->SetIcon(icon, SkColor(tokens.accent));
    icon_->SetIcon(icon);
    icon_->set_ink(text);
    StyleLabel(title_, text);
    StyleLabel(subtitle_, dim);
    StyleLabel(profile_label_, text);
    info_->SetEnabledColor(dim);
    info_->SetSubpixelRenderingEnabled(false);
    info_->SetAutoColorReadabilityEnabled(false);
    name_->SetColor(text);
    const SkColor row = SkColorSetA(text, tokens.dark ? 0x16 : 0x1C);
    for (views::View* view : {name_row_.get(), profile_row_.get(), static_cast<views::View*>(theme_button_.get())})
      view->SetBackground(views::CreateRoundedRectBackground(row, 10));
    theme_button_->SetEnabledTextColors(text);
    // The Profile chip.
    std::u16string profile_name = new_profile_.empty() ? u"Profile" : u"New: " + new_profile_;
    if (new_profile_.empty())
      if (auto* manager = g_browser_process->profile_manager())
        if (auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile_))
          profile_name = entry->GetLocalProfileName();
    profile_button_->SetText(profile_name + u"  ▾");
    profile_button_->SetEnabledTextColors(text);
    profile_button_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(3, 10)));
    profile_button_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(text, 0x22), 12));
    UpdateCreate();
    cancel_->SetEnabledTextColors(dim);
    std::function<void(views::View*)> grayscale = [&](views::View* view) {
      if (auto* label = views::AsViewClass<views::Label>(view)) label->SetSubpixelRenderingEnabled(false);
      for (views::View* child : view->children()) grayscale(child);
    };
    grayscale(this);
    SchedulePaint();
  }

  // The Create Space button: filled with the draft Space's accent while a name is typed (Arc's vivid button), muted and not
  // clickable without one (crescent/space_create_policy.h).
  void UpdateCreate() {
    if (!window_) return;
    const bool enabled = CreateSpaceEnabled(name_->GetText());
    create_->SetEnabled(enabled);
    const ThemeTokens tokens = SpaceThemeTokens(window_->GetProfile(), space_);
    const PrismColor fill = CreateButtonFill(tokens.accent, PrismColor(prism::kSpectrumAccent));
    if (enabled) {
      create_->SetBackground(views::CreateRoundedRectBackground(SkColor(fill), 10));
      create_->SetEnabledTextColors(SkColor(themecolor::InkOn(fill)));
    } else {
      create_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(SkColor(fill), 0x4D), 10));
    }
    create_->SetTextColor(views::Button::STATE_DISABLED, SkColorSetA(SkColor(tokens.tab_text), 0x80));
    create_->GetViewAccessibility().SetName(enabled ? u"Create Space" : u"Create Space, type a name first");
    create_->SchedulePaint();
  }

  // What the window sees before its views do (observed only: nothing here takes or makes a click). Escape leaves from the panel, the
  // sidebar and Crescent's own blank page (EscapeFocus); a text field that is not ours and a site's page keep theirs. A mouse press
  // is only logged, for the QA switch (QaLog).
  void WindowEvent(const ui::Event& event) {
    if (!window_ || done_) return;
    if (event.type() == ui::EventType::kMousePressed) {
      QaPress();
      return;
    }
    if (event.type() != ui::EventType::kKeyPressed) return;
    const auto* key = event.AsKeyEvent();
    if (!key || key->key_code() != ui::VKEY_ESCAPE) return;
    views::View* focused = GetFocusManager() ? GetFocusManager()->GetFocusedView() : nullptr;
    if (focused == name_) return;  // the field's own Escape (HandleKeyEvent) leaves
    if (!EscapeLeavesCreatePanel(FocusForEscape(focused), views::MenuController::GetActiveInstance() != nullptr,
                                 key->is_repeat())) {
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&CreateSpacePanel::Cancel, weak_.GetWeakPtr()));
  }

  EscapeFocus FocusForEscape(views::View* focused) const {
    if (!focused || focused == this || Contains(focused)) return EscapeFocus::kPanel;
    if (views::AsViewClass<views::Textfield>(focused)) return EscapeFocus::kOtherTextField;
    if (views::AsViewClass<views::WebView>(focused)) {
      auto* contents = window_->GetTabStripModel()->GetActiveWebContents();
      const GURL url = contents ? contents->GetVisibleURL() : GURL();
      // Crescent's own empty page, the one this panel shows: an input in it is not a site's. about:blank and any other new tab page keep their own Escape.
      return CreateModeBlankPage(url.scheme(), url.host()) ? EscapeFocus::kBlankPage : EscapeFocus::kOtherPage;
    }
    return EscapeFocus::kElsewhere;
  }

  // The QA log (`--crescent-panel-hit-qa=<file>`, see space_create_policy.h): one line per press in the window while the panel is open,
  // with what the window's hit test and its views make of that point, and one per button handler that runs. Nothing else changes.
  void QaPress() {
    if (qa_log_.empty()) return;
    views::Widget* widget = GetWidget();
    if (!widget) return;
    gfx::Point point = display::Screen::Get()->GetCursorScreenPoint();
    views::View::ConvertPointFromScreen(widget->GetRootView(), &point);
    views::View* target = widget->GetRootView()->GetEventHandlerForPoint(point);
    std::string line = base::StringPrintf("press at %d,%d: nonclient=%d panel=%d target=%s id=%d", point.x(), point.y(),
                                          widget->GetNonClientComponent(point), GetBoundsInScreen().Contains(display::Screen::Get()->GetCursorScreenPoint()),
                                          target ? target->GetClassName() : "none", target ? target->GetID() : 0);
    QaLog(line);
  }
  void QaLog(const std::string& line) const {
    if (!qa_log_.empty()) AppendQaLogLine(qa_log_, line);
  }

  void ChooseIcon() {
    QaLog("handler ChooseIcon");
    if (window_) ShowSpaceIconPicker(window_.get(), space_);
  }

  void ChooseProfile() {
    QaLog("handler ChooseProfile");
    menu_.Clear();
    profile_paths_.clear();
    if (auto* manager = g_browser_process->profile_manager()) {
      for (auto* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
        if (entry->IsOmitted() || entry->IsEphemeral()) continue;
        menu_.AddCheckItem(kProfileBase + static_cast<int>(profile_paths_.size()), entry->GetLocalProfileName());
        profile_paths_.push_back(entry->GetPath());
        if (profile_paths_.size() >= 64) break;
      }
    }
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItem(kNewProfile, u"New Profile…");
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::HAS_MNEMONICS);
    runner_->RunMenuAt(GetWidget(), nullptr, profile_button_->GetBoundsInScreen(),
                       views::MenuAnchorPosition::kTopLeft, ui::mojom::MenuSourceType::kMouse);
  }

  void AskNewProfile() {
    if (!window_) return;
    auto delegate = std::make_unique<NameDelegate>(base::BindOnce(
        [](base::WeakPtr<CreateSpacePanel> panel, std::u16string text) {
          if (!panel) return;
          if (const auto name = NormalizeSpaceName(text)) panel->new_profile_ = *name;
          panel->Refresh();
        },
        weak_.GetWeakPtr()));
    auto* ptr = delegate.get();
    auto model =
        ui::DialogModel::Builder(std::move(delegate))
            .SetTitle(u"New Profile")
            .SetSubtitle(u"The Space is created in a new Profile with its own logins, history and extensions.")
            .AddTextfield(kNewProfileNameField, u"Profile name", new_profile_,
                          ui::DialogModelTextfield::Params().SetAccessibleName(u"Profile name"))
            .AddOkButton(base::BindRepeating(&NameDelegate::Accept, base::Unretained(ptr)),
                         ui::DialogModel::Button::Params().SetLabel(u"Use Profile"))
            .AddCancelButton(base::DoNothing())
            .SetInitiallyFocusedField(kNewProfileNameField)
            .Build();
    constrained_window::ShowBrowserModal(std::move(model), window_->GetWindow()->GetNativeWindow());
  }

  void ChooseTheme() {
    QaLog("handler ChooseTheme");
    if (!window_) return;
    if (editor_) {
      editor_->Activate();
      return;
    }
    // Beside the panel, its top at the panel's top (the row is far down the panel).
    editor_ = OpenEditor(window_.get(), space_, this, views::BubbleBorder::LEFT_TOP, {}, &editor_view_)
                  ->GetWeakPtr();
  }

  void Create() {
    QaLog("handler Create");
    if (!window_ || done_ || !CreateSpaceEnabled(name_->GetText())) return;
    done_ = true;
    // A look change still waiting must land before the Space is renamed or
    // moved (a move copies the record now).
    if (editor_view_) editor_view_->Closing();
    Profile* profile = window_->GetProfile();
    auto* prefs = profile->GetPrefs();
    auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    std::u16string name(name_->GetText());
    if (RenameSpace(registry, space_, name)) {
      for (auto& value : *registry.FindList("spaces"))
        if (*value.GetDict().FindString("id") == space_) value.GetDict().Remove(kDraftKey);
      prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
    }
    RefreshSpaceSwitcher(window_.get());
    RefreshLibrarySpaces(window_.get());
    // Tabs that were sent here ("Move to" > New Space…) follow it.
    if (on_created_) std::move(on_created_).Run(space_);
    const std::u16string new_profile = new_profile_;
    const base::FilePath target = profile_;
    const Window window = window_;
    const std::string space = space_;
    Close();
    if (!new_profile.empty()) {
      // A Space that cannot be moved (a saved page, an imported page never opened) is refused before the Profile is made.
      if (window && NoteIfSpaceCannotMove(window.get(), space)) return;
      ProfileManager::CreateMultiProfileAsync(
          new_profile, profiles::GetPlaceholderAvatarIndex(), /*is_hidden=*/false,
          base::BindOnce(
              [](Window window, std::string space, Profile* created) {
                if (window && created) MoveSpaceToProfile(window.get(), space, created->GetPath());
              },
              window, space));
    } else if (target != profile->GetPath()) {
      MoveSpaceToProfile(window.get(), space, target);
    }
  }

  void Cancel() {
    QaLog("handler Cancel");
    Leave(CreatePanelExitFor(/*cancelled_by_button=*/true));
  }

  void Close() {
    if (editor_) editor_->CloseWithReason(views::Widget::ClosedReason::kUnspecified);
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<CreateSpacePanel> panel) {
                         if (panel && panel->parent()) panel->parent()->RemoveChildViewT(panel.get());
                       },
                       weak_.GetWeakPtr()));
  }

  Window window_;
  std::string space_, previous_;
  base::OnceCallback<void(const std::string&)> on_created_;
  base::FilePath profile_;  // The Profile chosen for the Space.
  base::FilePath owner_;    // The Profile it is being created in.
  std::u16string new_profile_;
  bool done_ = false;
  bool leaving_ = false;  // a switch to another Space has queued the panel's leaving
  ui::SimpleMenuModel menu_;
  std::vector<base::FilePath> profile_paths_;
  std::unique_ptr<views::MenuRunner> runner_;
  base::WeakPtr<views::Widget> editor_;
  base::WeakPtr<SpaceThemeEditorView> editor_view_;
  gfx::ImageSkia backdrop_;
  ThemeTokens backdrop_tokens_;
  gfx::Size backdrop_size_;
  AppearanceMode backdrop_mode_ = AppearanceMode::kSpectrum;
  PrefChangeRegistrar registrar_;
  PanelWindowEvents events_;
  std::unique_ptr<views::EventMonitor> monitor_;
  base::FilePath qa_log_;  // --crescent-panel-hit-qa (empty: no log)
  base::ScopedObservation<views::View, views::ViewObserver> observation_{this};
  raw_ptr<SpaceArt> art_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::Label> subtitle_ = nullptr;
  raw_ptr<views::View> name_row_ = nullptr;
  raw_ptr<IconWell> icon_ = nullptr;
  raw_ptr<views::Textfield> name_ = nullptr;
  raw_ptr<views::View> profile_row_ = nullptr;
  raw_ptr<views::Label> profile_label_ = nullptr;
  raw_ptr<views::LabelButton> profile_button_ = nullptr;
  raw_ptr<views::Label> info_ = nullptr;
  raw_ptr<views::LabelButton> theme_button_ = nullptr;
  raw_ptr<views::LabelButton> create_ = nullptr;
  raw_ptr<views::LabelButton> cancel_ = nullptr;
  base::WeakPtrFactory<CreateSpacePanel> weak_{this};
};

BEGIN_METADATA(CreateSpacePanel)
END_METADATA

}  // namespace

void ShowProfileThemeEditor(Profile* profile, gfx::NativeWindow parent, base::OnceClosure on_closed) {
  views::Widget* window = parent ? views::Widget::GetWidgetForNativeWindow(parent) : nullptr;
  views::View* anchor = window ? window->GetContentsView() : nullptr;
  if (!anchor || !profile || !ThemePrefsWritable(profile->GetPrefs())) {
    if (on_closed) std::move(on_closed).Run();
    return;
  }
  const gfx::Rect frame = window->GetWindowBoundsInScreen();
  const gfx::Rect work_area = display::Screen::Get()->GetDisplayMatching(frame).work_area();
  auto bubble = std::make_unique<EditorBubble>();
  bubble->delegate = std::make_unique<ThemePopover>(anchor);
  auto* delegate = bubble->delegate.get();
  // The body scrolls in a view of a fixed height (the most the screen allows), so the popover keeps its size and so its place.
  auto editor = std::make_unique<SpaceThemeEditorView>(profile, nullptr, std::string(), theme_popover::BodyMax(work_area.height()));
  editor->FitHeader(frame.width());
  const base::WeakPtr<SpaceThemeEditorView> weak = editor->GetWeakPtr();
  delegate->SetBackgroundColor(SkColor(editor->tokens().panel));
  delegate->SetInitiallyFocusedView(editor->first_focus());
  delegate->RegisterWindowClosingCallback(base::BindOnce(
      [](base::WeakPtr<SpaceThemeEditorView> closing, base::OnceClosure closed) {
        // Closing (Done, Escape, a click elsewhere) saves what was picked; then Welcome reads the Profile's look again.
        if (closing) closing->Flush();
        if (closed) std::move(closed).Run();
      },
      weak, std::move(on_closed)));
  delegate->SetContentsView(std::move(editor));
  ShowOwnedBubble(std::move(bubble));
}

void ShowProfileColourPopover(Profile* profile, views::Widget* settings_window, const gfx::Rect& anchor, bool custom_card,
                              base::OnceCallback<void(bool)> closed, base::RepeatingClosure saved,
                              base::OnceClosure save_dialog_closed) {
  if (!profile || !settings_window || !ThemePrefsWritable(profile->GetPrefs())) return;
  auto bubble = std::make_unique<EditorBubble>();
  bubble->delegate = std::make_unique<views::BubbleDialogDelegate>(static_cast<views::View*>(nullptr),
                                                                   views::BubbleBorder::TOP_CENTER);
  auto* delegate = bubble->delegate.get();
  // Anchored to where the dot or card is, not to the view: Settings may draw its section again as the colours change.
  delegate->set_parent_window(settings_window->GetNativeView());
  delegate->SetAnchorRect(anchor);
  auto content = std::make_unique<ProfileColoursView>(profile, settings_window, std::move(closed), std::move(saved),
                                                      std::move(save_dialog_closed));
  const base::WeakPtr<ProfileColoursView> view = content->GetWeakPtr();
  delegate->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  delegate->SetShowCloseButton(false);
  delegate->set_margins(gfx::Insets(12));
  delegate->SetBackgroundColor(SkColor(content->tokens().panel));
  delegate->SetAccessibleTitle(u"Theme colours");
  delegate->SetInitiallyFocusedView(content->first_focus());
  delegate->RegisterWindowClosingCallback(base::BindOnce(
      [](base::WeakPtr<ProfileColoursView> view) {
        if (view) view->Closed();
      },
      view));
  const bool moved = custom_card && content->MoveForCustomCard();
  delegate->SetContentsView(std::move(content));
  ShowOwnedBubble(std::move(bubble));
  if (moved && view) view->GetViewAccessibility().AnnouncePolitely(u"Switched to Afterglow");
}

std::unique_ptr<views::View> CreateProfileThemeLevel(Profile* profile, bool grain, SkColor ink, SkColor surface,
                                                     SkColor accent, base::RepeatingCallback<void(bool)> dragging) {
  return std::make_unique<ProfileLevelView>(profile, grain, ink, surface, accent, std::move(dragging));
}

void ShowSpaceThemeEditor(BrowserWindowInterface* window, const std::string& space_id, views::View* anchor,
                          base::OnceClosure on_closed, bool show_space) {
  if (!window || !SpaceRecord(window->GetProfile()->GetPrefs(), space_id) ||
      !HasWritableWorkspaceRegistry(window->GetProfile()->GetPrefs())) {
    return;
  }
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(window);
  if (!browser_view) return;
  // Edits preview on the window, so show the Space being edited. (Not from the Spaces page: the window stays where it is, and the Space's card shows the preview.)
  if (show_space && CanUseSpaces(window) && ActiveSpace(window) != space_id) SwitchSpace(window, space_id);
  // Beside the sidebar when no anchor is given.
  views::View* sidebar = browser_view->GetViewByID(kSidebarFacetWashViewId);
  if (!anchor) anchor = sidebar && sidebar->IsDrawn() ? sidebar : browser_view;
  OpenEditor(window, space_id, anchor,
             anchor == browser_view ? views::BubbleBorder::FLOAT : views::BubbleBorder::LEFT_TOP,
             std::move(on_closed), nullptr, /*fixed_anchor=*/!show_space);
}

bool SpaceKeepsOwnLook(Profile* profile, const std::string& space_id) {
  return profile && KeepsOwnLook(profile, space_id);
}

void UseProfileThemeForSpace(BrowserWindowInterface* window, const std::string& space_id) {
  if (window) SaveLook(window->GetWeakPtr(), space_id, std::nullopt);
}

bool IsCreateSpacePanelOpen(BrowserWindowInterface* window) {
  auto* browser_view = window ? BrowserView::GetBrowserViewForBrowser(window) : nullptr;
  views::View* sidebar = browser_view ? browser_view->GetViewByID(kSidebarFacetWashViewId) : nullptr;
  return sidebar && sidebar->parent() && sidebar->parent()->GetViewByID(kCreatePanelID);
}

namespace {
CreateSpacePanel* OpenCreatePanel(BrowserWindowInterface* window) {
  auto* browser_view = window ? BrowserView::GetBrowserViewForBrowser(window) : nullptr;
  views::View* sidebar = browser_view ? browser_view->GetViewByID(kSidebarFacetWashViewId) : nullptr;
  return sidebar && sidebar->parent() ? views::AsViewClass<CreateSpacePanel>(sidebar->parent()->GetViewByID(kCreatePanelID))
                                      : nullptr;
}
}  // namespace

void DismissCreateSpacePanel(BrowserWindowInterface* window, bool back) {
  if (auto* panel = OpenCreatePanel(window))
    panel->Leave(back ? CreatePanelExit::kBackToPrevious : CreatePanelExit::kStayWhereChosen);
}

void CreateSpacePanelFollowsActiveSpace(BrowserWindowInterface* window) {
  if (auto* panel = OpenCreatePanel(window)) panel->FollowActiveSpace();
}

bool ShowCreateSpacePanel(BrowserWindowInterface* window, base::OnceCallback<void(const std::string&)> on_created) {
  if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      window->GetProfile()->IsOffTheRecord() || !CanUseSpaces(window)) {
    return false;
  }
  // From the Library's Spaces page (+): that page goes, so that the panel is all the sidebar shows (Arc).
  CloseLibrary(window);
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(window);
  views::View* sidebar = browser_view ? browser_view->GetViewByID(kSidebarFacetWashViewId) : nullptr;
  if (!sidebar || !sidebar->IsDrawn() || !sidebar->parent() || sidebar->parent()->width() < 160) return false;
  views::View* host = sidebar->parent();
  if (auto* open = views::AsViewClass<CreateSpacePanel>(host->GetViewByID(kCreatePanelID))) {
    open->Focus();
    return true;
  }
  auto* prefs = window->GetProfile()->GetPrefs();
  // Cancel removes the draft with its folders: both must be writable.
  if (!HasWritableWorkspaceRegistry(prefs) || !HasWritableSidebarFolders(prefs)) return false;
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  const auto space = CreateSpace(registry, u"New Space");
  if (!space) return false;
  // A draft until Create Space: a crash or quit meanwhile must not leave it.
  for (auto& value : *registry.FindList("spaces"))
    if (*value.GetDict().FindString("id") == *space) value.GetDict().Set(kDraftKey, true);
  const std::string previous = ActiveSpace(window);
  prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
  SwitchSpace(window, *space);
  auto* panel = host->AddChildView(std::make_unique<CreateSpacePanel>(window, *space, previous, std::move(on_created)));
  panel->Focus();
  return true;
}

std::set<std::string> OpenCreatePanelSpaces(Profile* profile) {
  std::set<std::string> open;
  for (CreateSpacePanel* panel : LivePanels())
    if (profile && panel->owner() == profile->GetPath()) open.insert(panel->space());
  return open;
}

namespace {
// A draft taken out of the registry (and its folders) itself, for a Profile no window can remove it through.
void RemoveDraftRecord(Profile* profile, const std::string& id) {
  auto* prefs = profile->GetPrefs();
  if (!HasWritableWorkspaceRegistry(prefs) || !HasWritableSidebarFolders(prefs)) return;
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (!IsDraftSpaceId(registry, id) || !RemoveSpace(registry, folders, id)) return;
  SetSidebarFolders(prefs, std::move(folders), removals::Why::kDraft);
  SetSpaceRegistry(prefs, std::move(registry), removals::Why::kDraft);
}
}  // namespace

void SweepOrphanDrafts(Profile* profile) {
  if (!profile || !profile->IsRegularProfile() || !profile->GetPrefs()->FindPreference(kWorkspaceRegistryPref)) return;
  auto* prefs = profile->GetPrefs();
  const std::set<std::string> open_panels = OpenCreatePanelSpaces(profile);
  // A draft that is the Profile's only record cannot be removed (a Profile keeps a Space) and nothing can finish it: it becomes a real Space.
  if (HasWritableWorkspaceRegistry(prefs)) {
    auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    if (PromoteSoleOrphanDraft(registry, open_panels)) {
      prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
      return;
    }
  }
  const auto orphans = OrphanDraftSpaces(prefs->GetDict(kWorkspaceRegistryPref), open_panels);
  if (orphans.empty()) return;
  // A window of the Profile removes it as any Space is (a window showing it moves to the first real Space); with none, or when it refuses, the record goes by itself.
  BrowserWindowInterface* window = nullptr;
  for (auto* browser : GetAllBrowserWindowInterfaces()) {
    if (browser->GetProfile() == profile && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL) {
      window = browser;
      break;
    }
  }
  for (const auto& id : orphans) {
    if (window) RemoveSpaceNow(window, id, removals::Why::kDraft, /*only_if_empty=*/false);
    if (SpaceRecord(prefs, id)) RemoveDraftRecord(profile, id);
  }
}

void SweepOrphanDraftsSoon(const base::FilePath& profile) {
  static base::NoDestructor<std::set<base::FilePath>> pending;
  if (!pending->insert(profile).second) return;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::FilePath path) {
                       pending->erase(path);
                       auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
                       if (manager) SweepOrphanDrafts(manager->GetProfileByPath(path));
                     },
                     profile));
}

void RemoveDraftSpaces(BrowserWindowInterface* window) {
  if (window) SweepOrphanDraftsSoon(window->GetProfile()->GetPath());
}

namespace {
// The start of the browser, and every Profile loaded later: a draft left by a session that ended with its panel open (a crash, a quit) goes as soon as its Profile
// is loaded. (A Profile that is never loaded is not touched: nothing shows it, and it is swept when it is.)
class OrphanDraftSweeper : public ProfileManagerObserver {
 public:
  static void Start() {
    static base::NoDestructor<OrphanDraftSweeper> sweeper;
    if (sweeper->started_) return;
    sweeper->started_ = true;
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) return;
    sweeper->observation_.Observe(manager);
    for (Profile* profile : manager->GetLoadedProfiles()) SweepOrphanDraftsSoon(profile->GetPath());
  }
  void OnProfileAdded(Profile* profile) override { SweepOrphanDraftsSoon(profile->GetPath()); }
  void OnProfileManagerDestroying() override { observation_.Reset(); }

 private:
  friend class base::NoDestructor<OrphanDraftSweeper>;
  OrphanDraftSweeper() = default;
  bool started_ = false;
  base::ScopedObservation<ProfileManager, ProfileManagerObserver> observation_{this};
};
}  // namespace

void StartOrphanDraftSweeper() { OrphanDraftSweeper::Start(); }

}  // namespace crescent
