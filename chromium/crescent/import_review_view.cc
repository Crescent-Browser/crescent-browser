// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/import_review_view.h"

#include <algorithm>
#include <map>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/themes.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/color/color_id.h"
#include "ui/gfx/font.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/text_constants.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/checkbox.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/separator.h"
#include "ui/views/layout/box_layout.h"

namespace crescent {
namespace {

// Rows listed for a Space before the rest are only counted: a source can hold
// thousands, and a Space (or folder) can still be left out whole.
constexpr size_t kMaxRowsListed = 400;
constexpr int kIndent = 18;
constexpr size_t kPreviewPinned = 12;
constexpr size_t kPreviewToday = 5;
constexpr size_t kNoSpace = static_cast<size_t>(-1);

std::u16string Utf16(std::string_view text) { return base::UTF8ToUTF16(text); }

std::u16string Count(size_t n, const char16_t* one, const char16_t* many) {
  return base::NumberToString16(n) + u" " + (n == 1 ? one : many);
}

// A row's name: its title, or the page's address when it has none.
std::u16string RowName(const ImportReviewRow& row) {
  std::string name = row.title.empty() ? row.url : row.title;
  if (name.empty()) name = "Untitled";
  return Utf16(name);
}

std::u16string RowLabel(const ImportReviewRow& row) {
  std::u16string text = RowName(row);
  if (row.kind == ImportRowKind::kFolder) text = u"▸ " + text;
  if (row.kind == ImportRowKind::kSplit) text = u"▥ " + text;
  switch (row.state) {
    case ImportRowState::kDuplicate: text += u" — already in this Space"; break;
    case ImportRowState::kLeftOutBefore: text += u" — left out last time"; break;
    case ImportRowState::kImported: text += u" — imported before"; break;
    case ImportRowState::kHoldsImported: text += u" — holds pages imported before"; break;
    case ImportRowState::kRemovedEarlier: text += u" — removed in Crescent"; break;
    case ImportRowState::kNew: break;
  }
  if (row.kind == ImportRowKind::kPage && !row.openable && row.state == ImportRowState::kNew)
    text += u" — kept in Imported Pages, not a pin";
  return text;
}

// The name of a colour the review offers ("Tide"), empty for anything else.
std::u16string LookName(const std::string& preset) {
  const ThemePreset* found = FindPreset(Theme::kAfterglow, preset);
  return found ? std::u16string(found->name) : std::u16string();
}

// A Space's look as the review shows it: the colour picked (`picked`, an
// Afterglow preset id); else its own look (a Crescent export's, or an Arc
// Space's: its colours or its preset's); else the colours it came with (a
// source's "#rrggbb", one or two). {0, 0} when none is known. `secondary` is 0
// for a one-colour look.
std::pair<SkColor, SkColor> LookColors(const ImportReviewSpace& space, const std::string& picked) {
  if (const ThemePreset* preset = FindPreset(Theme::kAfterglow, picked))
    return {static_cast<SkColor>(preset->primary), static_cast<SkColor>(preset->secondary)};
  if (!space.look.empty()) {
    base::DictValue holder;
    holder.Set("look", space.look.Clone());
    if (const auto look = SpaceLookSettings(holder, AppearanceMode::kSpectrum)) {
      const ThemePreset* preset = ThemePresets(look->theme).empty() ? nullptr : &ThemePresetInEffect(look->theme, look->preset);
      const PrismColor primary = look->custom1.value_or(preset ? preset->primary : 0);
      // Colours of its own replace its preset's: one of them (an Arc Space of one colour) is a one-colour look.
      const PrismColor secondary = look->custom1 ? look->custom2.value_or(0) : preset ? preset->secondary : 0;
      if (primary) return {static_cast<SkColor>(primary), static_cast<SkColor>(secondary)};
    }
  }
  if (const auto color = themecolor::FromHex(space.color)) {
    const auto second = themecolor::FromHex(space.color2);
    return {static_cast<SkColor>(*color), second ? static_cast<SkColor>(*second) : 0};
  }
  return {0, 0};
}

std::unique_ptr<views::Label> Note(std::u16string text) {
  auto label = std::make_unique<views::Label>(std::move(text));
  label->SetMultiLine(true);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  return label;
}

}  // namespace

ImportReviewPanel::ImportReviewPanel(ImportReview review, ImportChoices choices,
                                     base::RepeatingCallback<void(const ImportChoices&)> changed)
    : review_(std::move(review)), choices_(std::move(choices)), changed_(std::move(changed)) {
  SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                      gfx::Insets::TLBR(4, 16, 4, 0), 12));
  GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
  GetViewAccessibility().SetName(u"Review what comes");
  Build();
}

ImportReviewPanel::~ImportReviewPanel() = default;

void ImportReviewPanel::Build() {
  auto index = [&](const std::vector<ImportReviewRow>& list) {
    for (const auto& row : list) by_id_[row.id] = &row;
  };
  index(review_.favorites);
  for (const auto& space : review_.spaces) {
    index(space.pinned);
    index(space.today);
  }
  auto tree = std::make_unique<views::View>();
  tree->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                            gfx::Insets(), 4));
  tree_ = AddChildView(std::move(tree));
  static_cast<views::BoxLayout*>(GetLayoutManager())->SetFlexForView(tree_, 1);

  if (!review_.favorites.empty()) {
    tree_->AddChildView(Note(u"Favorites — " + Count(review_.favorites.size(), u"page", u"pages")));
    for (const auto& row : review_.favorites) {
      RowView view;
      view.id = row.id;
      view.space = kNoSpace;
      view.fixed = row.state == ImportRowState::kImported || row.state == ImportRowState::kHoldsImported ||
                   row.state == ImportRowState::kRemovedEarlier;
      auto holder = std::make_unique<views::View>();
      holder->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(0, kIndent, 0, 0)));
      const std::string id = row.id;
      view.box = holder->AddChildView(std::make_unique<views::Checkbox>(
          RowLabel(row), base::BindRepeating(&ImportReviewPanel::RowTicked, base::Unretained(this), id)));
      view.holder = tree_->AddChildView(std::move(holder));
      row_views_.push_back(std::move(view));
    }
  }

  spaces_.resize(review_.spaces.size());
  for (size_t i = 0; i < review_.spaces.size(); ++i) {
    const auto& space = review_.spaces[i];
    auto header = std::make_unique<views::View>();
    header->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                                gfx::Insets(), 8));
    std::u16string title = (space.icon.empty() ? u"" : Utf16(space.icon) + u" ") + Utf16(space.name);
    if (space.imported) title += u" — imported before";
    else if (space.left_out_before) title += u" — left out last time";
    auto* box = header->AddChildView(std::make_unique<views::Checkbox>(
        title, base::BindRepeating(&ImportReviewPanel::SpaceTicked, base::Unretained(this), i)));
    box->GetViewAccessibility().SetName(u"Space " + Utf16(space.name));
    spaces_[i].box = box;
    spaces_[i].look = header->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&ImportReviewPanel::ShowLookMenu, base::Unretained(this), i), u"Look: As it came"));
    spaces_[i].look->GetViewAccessibility().SetName(u"Look for " + Utf16(space.name));
    spaces_[i].toggle = header->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&ImportReviewPanel::ToggleSpace, base::Unretained(this), i), u"Show items"));
    tree_->AddChildView(std::move(header));
    auto rows = std::make_unique<views::View>();
    rows->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                              gfx::Insets::TLBR(0, kIndent, 0, 0), 2));
    rows->SetVisible(false);
    spaces_[i].rows = tree_->AddChildView(std::move(rows));
  }

  if (review_.bookmarks) {
    bookmarks_ = tree_->AddChildView(std::make_unique<views::Checkbox>(
        u"Bookmarks — " + Count(review_.bookmarks, u"page", u"pages") +
            (review_.bookmarks_left_out_before ? u" — left out last time" : u""),
        base::BindRepeating(&ImportReviewPanel::BookmarksTicked, base::Unretained(this))));
  }
  if (!review_.left_out.empty()) {
    tree_->AddChildView(std::make_unique<views::Separator>());
    auto heading = Note(u"Stays behind");
    heading->SetFontList(heading->font_list().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
    tree_->AddChildView(std::move(heading));
    for (const auto& sentence : review_.left_out) tree_->AddChildView(Note(Utf16(sentence)));
  }

  auto preview = std::make_unique<views::View>();
  preview->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                               gfx::Insets(8), 2));
  preview->SetBackground(views::CreateSolidBackground(ui::kColorSysSurface));
  preview->SetBorder(views::CreateRoundedRectBorder(1, 6, ui::kColorSeparator));
  preview->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
  preview->GetViewAccessibility().SetName(u"In Crescent");
  preview_ = AddChildView(std::move(preview));
  preview_->SetPreferredSize(gfx::Size(200, 10));

  // The first Space is open to begin with.
  if (!spaces_.empty()) ToggleSpace(0);
  Refresh();
}

void ImportReviewPanel::BuildRows(size_t space) {
  auto* holder = spaces_[space].rows.get();
  std::erase_if(row_views_, [&](const RowView& view) { return view.space == space; });
  holder->RemoveAllChildViews();
  const auto& rows_data = review_.spaces[space];
  size_t listed = 0, hidden = 0;
  auto add = [&](const std::vector<ImportReviewRow>& list, const char16_t* heading) {
    if (list.empty()) return;
    holder->AddChildView(Note(heading));
    for (const auto& row : list) {
      if (listed >= kMaxRowsListed) {
        ++hidden;
        continue;
      }
      ++listed;
      RowView view;
      view.id = row.id;
      view.space = space;
      view.fixed = row.state == ImportRowState::kImported || row.state == ImportRowState::kHoldsImported ||
                   row.state == ImportRowState::kRemovedEarlier;
      auto line = std::make_unique<views::View>();
      line->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(0, kIndent * static_cast<int>(row.depth), 0, 0)));
      const std::string id = row.id;
      view.box = line->AddChildView(std::make_unique<views::Checkbox>(
          RowLabel(row), base::BindRepeating(&ImportReviewPanel::RowTicked, base::Unretained(this), id)));
      view.holder = holder->AddChildView(std::move(line));
      row_views_.push_back(std::move(view));
    }
  };
  add(rows_data.pinned, u"Pinned");
  add(rows_data.today, u"Open tabs");
  if (hidden)
    holder->AddChildView(Note(Count(hidden, u"more item", u"more items") +
                              u" aren’t listed here. Those marked as already there or left out last time stay out; "
                              u"the rest come with this Space. Untick the Space or a folder to leave them out."));
}

void ImportReviewPanel::ToggleSpace(size_t space) {
  if (space >= spaces_.size()) return;
  auto& view = spaces_[space];
  view.open = !view.open;
  if (view.open) {
    BuildRows(space);
    shown_space_ = space;
  }
  view.rows->SetVisible(view.open);
  view.toggle->SetText(view.open ? u"Hide items" : u"Show items");
  Refresh();
  InvalidateLayout();
}

void ImportReviewPanel::ShowLookMenu(size_t space) {
  if (space >= spaces_.size() || !GetWidget()) return;
  menu_space_ = space;
  menu_model_ = std::make_unique<ui::SimpleMenuModel>(this);
  menu_model_->AddCheckItem(0, u"As it came");
  for (size_t i = 0; i < std::size(kImportLookPresets); ++i)
    menu_model_->AddCheckItem(static_cast<int>(i) + 1, LookName(std::string(kImportLookPresets[i])));
  menu_runner_ = std::make_unique<views::MenuRunner>(menu_model_.get(), views::MenuRunner::HAS_MNEMONICS);
  menu_runner_->RunMenuAt(GetWidget(), nullptr, spaces_[space].look->GetBoundsInScreen(),
                          views::MenuAnchorPosition::kTopLeft, ui::mojom::MenuSourceType::kMouse);
}

bool ImportReviewPanel::IsCommandIdChecked(int command_id) const {
  if (menu_space_ >= review_.spaces.size()) return false;
  const auto it = choices_.looks.find(review_.spaces[menu_space_].id);
  if (command_id == 0) return it == choices_.looks.end();
  return it != choices_.looks.end() && command_id >= 1 &&
         static_cast<size_t>(command_id) <= std::size(kImportLookPresets) &&
         it->second == kImportLookPresets[command_id - 1];
}

void ImportReviewPanel::ExecuteCommand(int command_id, int event_flags) {
  if (menu_space_ >= review_.spaces.size() || command_id < 0 ||
      static_cast<size_t>(command_id) > std::size(kImportLookPresets))
    return;
  const std::string& id = review_.spaces[menu_space_].id;
  if (command_id == 0) {
    choices_.looks.erase(id);
  } else {
    choices_.looks[id] = std::string(kImportLookPresets[command_id - 1]);
  }
  // The mini sidebar follows the Space just given a look.
  shown_space_ = menu_space_;
  Changed();
}

void ImportReviewPanel::SpaceTicked(size_t space) {
  const auto& data = review_.spaces[space];
  if (data.imported) {
    spaces_[space].box->SetChecked(true);
    return;
  }
  // The mini sidebar follows the Space that was just brought in; leaving one
  // out doesn't pull it away from the one being looked at.
  if (spaces_[space].box->GetChecked()) {
    choices_.spaces.erase(data.id);
    shown_space_ = space;
  } else {
    choices_.spaces.insert(data.id);
  }
  Changed();
}

void ImportReviewPanel::RowTicked(const std::string& id) {
  for (const auto& view : row_views_) {
    if (view.id != id) continue;
    if (view.fixed) break;
    if (view.box->GetChecked()) choices_.nodes.erase(id);
    else choices_.nodes.insert(id);
    if (view.space != kNoSpace) shown_space_ = view.space;
    break;
  }
  Changed();
}

void ImportReviewPanel::BookmarksTicked() {
  choices_.bookmarks = bookmarks_->GetChecked();
  Changed();
}

void ImportReviewPanel::Changed() {
  Refresh();
  if (changed_) changed_.Run(choices_);
}

void ImportReviewPanel::SetControlsEnabled(bool enabled) {
  enabled_ = enabled;
  Refresh();
}

// Every box from the choices: a row is ticked when it comes, and can't be
// changed when it came earlier, was removed since, or is held by a folder,
// split or Space that is left out.
void ImportReviewPanel::Refresh() {
  const auto comes = ImportRowsThatCome(review_, choices_);
  for (size_t i = 0; i < spaces_.size(); ++i) {
    const auto& data = review_.spaces[i];
    const bool kept = data.imported || !choices_.spaces.contains(data.id);
    spaces_[i].box->SetChecked(kept);
    spaces_[i].box->SetEnabled(enabled_ && !data.imported);
    spaces_[i].toggle->SetEnabled(enabled_);
    // A Space an earlier import made keeps its look (set in the Space's own editor); one left out has none to set.
    const auto picked = choices_.looks.find(data.id);
    const std::u16string name = picked == choices_.looks.end() ? std::u16string() : LookName(picked->second);
    const std::u16string label = u"Look: " + (name.empty() ? u"As it came" : name);
    spaces_[i].look->SetText(label);
    // SetText also names the button: say whose look it is, after it.
    spaces_[i].look->GetViewAccessibility().SetName(label + u" for " + Utf16(data.name));
    spaces_[i].look->SetEnabled(enabled_ && !data.imported && kept);
  }
  for (const auto& view : row_views_) {
    const bool come = comes.contains(view.id);
    view.box->SetChecked(come);
    bool held = false;  // the folder holding it, or its Space, is left out
    if (const auto it = by_id_.find(view.id); it != by_id_.end()) {
      const auto& row = *it->second;
      held = !row.parent_id.empty() && !comes.contains(row.parent_id);
      if (view.space != kNoSpace && !review_.spaces[view.space].imported &&
          choices_.spaces.contains(review_.spaces[view.space].id))
        held = true;
    }
    view.box->SetEnabled(enabled_ && !view.fixed && !held);
  }
  if (bookmarks_) {
    bookmarks_->SetChecked(choices_.bookmarks);
    bookmarks_->SetEnabled(enabled_);
  }
  RebuildPreview(comes);
}

// The sidebar the shown Space becomes: Favorites, its pins (folders open),
// then Today.
void ImportReviewPanel::RebuildPreview(const std::set<std::string>& comes) {
  preview_->RemoveAllChildViews();
  if (review_.spaces.empty()) return;
  const size_t index = std::min(shown_space_, review_.spaces.size() - 1);
  const auto& space = review_.spaces[index];
  auto title = Note(u"In Crescent");
  title->SetFontList(title->font_list().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
  preview_->AddChildView(std::move(title));
  const bool kept = space.imported || !choices_.spaces.contains(space.id);
  const auto picked = choices_.looks.find(space.id);
  const std::u16string look_name = picked == choices_.looks.end() || space.imported ? std::u16string() : LookName(picked->second);
  preview_->AddChildView(Note((space.icon.empty() ? u"" : Utf16(space.icon) + u" ") + Utf16(space.name) +
                              (kept ? u"" : u" — left out") +
                              (kept && !look_name.empty() ? u" — " + look_name + u" look" : u"")));
  if (!kept) return;
  // The Space's colour as a band: the one picked, else the one it came with. A Space an earlier import
  // made is already in Crescent with its own look, so there is nothing to show for it.
  const std::string picked_preset = picked == choices_.looks.end() ? std::string() : picked->second;
  if (const auto [primary, secondary] = LookColors(space, picked_preset); !space.imported && primary != 0) {
    auto band = std::make_unique<views::View>();
    band->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
    for (const SkColor color : {primary, secondary ? secondary : primary}) {
      auto half = std::make_unique<views::View>();
      half->SetBackground(views::CreateSolidBackground(color));
      half->SetPreferredSize(gfx::Size(10, 6));
      band->AddChildView(std::move(half));
      static_cast<views::BoxLayout*>(band->GetLayoutManager())->SetFlexForView(band->children().back(), 1);
    }
    band->GetViewAccessibility().SetIsIgnored(true);
    preview_->AddChildView(std::move(band));
  }
  std::u16string favorites;
  size_t favorite_count = 0;
  for (const auto& row : review_.favorites) {
    if (!comes.contains(row.id)) continue;
    if (++favorite_count > 8) continue;
    favorites += (favorites.empty() ? u"" : u"  ") + (row.emoji.empty() ? RowName(row).substr(0, 1) : Utf16(row.emoji));
  }
  if (favorite_count) {
    preview_->AddChildView(std::make_unique<views::Separator>());
    preview_->AddChildView(Note(u"Favorites  " + favorites + (favorite_count > 8 ? u" …" : u"")));
  }
  preview_->AddChildView(std::make_unique<views::Separator>());
  size_t shown = 0, more = 0;
  for (const auto& row : space.pinned) {
    if (!comes.contains(row.id)) continue;
    if (shown >= kPreviewPinned) {
      ++more;
      continue;
    }
    ++shown;
    auto line = Note(std::u16string(row.depth * 2, u' ') + (row.kind == ImportRowKind::kFolder ? u"▾ " : u"• ") + RowName(row));
    line->SetElideBehavior(gfx::ELIDE_TAIL);
    line->SetMultiLine(false);
    preview_->AddChildView(std::move(line));
  }
  if (!shown) preview_->AddChildView(Note(u"No pinned pages"));
  if (more) preview_->AddChildView(Note(u"+ " + Count(more, u"more", u"more")));
  size_t today = 0, today_more = 0;
  for (const auto& row : space.today) {
    if (!comes.contains(row.id)) continue;
    if (today == 0) {
      preview_->AddChildView(std::make_unique<views::Separator>());
      preview_->AddChildView(Note(u"Today"));
    }
    if (today >= kPreviewToday) {
      ++today_more;
      continue;
    }
    ++today;
    auto line = Note(u"• " + RowName(row));
    line->SetElideBehavior(gfx::ELIDE_TAIL);
    line->SetMultiLine(false);
    preview_->AddChildView(std::move(line));
  }
  if (today_more) preview_->AddChildView(Note(u"+ " + Count(today_more, u"more", u"more")));
  preview_->InvalidateLayout();
}

BEGIN_METADATA(ImportReviewPanel)
END_METADATA

}  // namespace crescent
